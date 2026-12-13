#include "Control/CommandDispatcher.h"
#include "Control/DSDCPSerializer.h"
#include "Params/EngineParamRegistry.h"
#include "Channel/ChannelManager.h"
#include "Output/OutputManager.h"
#include "Routing/RoutingEngine.h"
#include "Channel/AudioChannel.h"
#include "Output/OutputBus.h"
#include "Graph/MixerBusBank.h"
#include "Session/PresetManager.h"
#include "Plugin/PluginRack.h"
#include "Plugin/BuiltInPlugins.h"
#include "Audio/AudioInputSource.h"
#include "Audio/MultiDeviceManager.h"
#include "Audio/WindowAudioCapture.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace dsd::control
{
    thread_local uint32_t CommandDispatcher::activeClientId_{0};
    thread_local uint64_t CommandDispatcher::activeSequence_{0};
    thread_local bool     CommandDispatcher::activeWaitForAudioAck_{true};

    namespace
    {
        std::string toLowerTrimmed(const std::string& s)
        {
            size_t b = 0;
            while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
                ++b;
            size_t e = s.size();
            while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
                --e;
            std::string out;
            out.reserve(e - b);
            for (size_t i = b; i < e; ++i)
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[i]))));
            return out;
        }

        bool parseEngineeringFloat(const ParamDescriptor& desc,
                                   const juce::var& valVar,
                                   float& outVal,
                                   ErrorCode& outCode,
                                   juce::String& outMsg)
        {
            if (desc.type == ParamType::Bool)
            {
                if (!valVar.isBool())
                {
                    outCode = ErrorCode::InvalidParameterType;
                    outMsg = "Parameter '" + juce::String(desc.id) + "' expects a boolean";
                    return false;
                }
                outVal = static_cast<bool>(valVar) ? 1.0f : 0.0f;
                return true;
            }

            if (desc.type == ParamType::Int)
            {
                if (!valVar.isInt() && !valVar.isInt64())
                {
                    outCode = ErrorCode::InvalidParameterType;
                    outMsg = "Parameter '" + juce::String(desc.id) + "' expects an integer";
                    return false;
                }
                const float iv = static_cast<float>(static_cast<juce::int64>(valVar));
                if (iv < desc.minValue || iv > desc.maxValue)
                {
                    outCode = ErrorCode::ParameterOutOfRange;
                    outMsg = "Parameter '" + juce::String(desc.id) + "' out of range";
                    return false;
                }
                outVal = std::round(iv);
                return true;
            }

            if (valVar.isString())
            {
                const std::string low = toLowerTrimmed(valVar.toString().toStdString());
                if (desc.taper == ParamTaper::Fader && (low == "-inf" || low == "-inf db"))
                {
                    outVal = desc.minValue;
                    return true;
                }
                outCode = ErrorCode::InvalidParameterType;
                outMsg = "Parameter '" + juce::String(desc.id) + "' expects a number";
                return false;
            }

            if (!valVar.isDouble() && !valVar.isInt() && !valVar.isInt64())
            {
                outCode = ErrorCode::InvalidParameterType;
                outMsg = "Parameter '" + juce::String(desc.id) + "' expects a number";
                return false;
            }

            const double dv = static_cast<double>(valVar);
            if (std::isinf(dv) && dv < 0.0 && desc.taper == ParamTaper::Fader)
            {
                outVal = desc.minValue;
                return true;
            }
            if (!std::isfinite(dv))
            {
                outCode = ErrorCode::ParameterOutOfRange;
                outMsg = "Parameter '" + juce::String(desc.id) + "' must be finite";
                return false;
            }

            const float fv = static_cast<float>(dv);
            if (fv < desc.minValue || fv > desc.maxValue)
            {
                outCode = ErrorCode::ParameterOutOfRange;
                outMsg = "Parameter '" + juce::String(desc.id) + "' out of range ["
                       + juce::String(desc.minValue) + ", " + juce::String(desc.maxValue) + "]";
                return false;
            }
            outVal = fv;
            return true;
        }

        bool parseOneBasedTargetIndex(const juce::var& v, const char* expectedPrefix, int& out1Based)
        {
            if (v.isInt() || v.isInt64())
            {
                out1Based = static_cast<int>(v);
                return true;
            }
            if (!v.isString())
                return false;

            const std::string s = toLowerTrimmed(v.toString().toStdString());
            const std::string pfx = std::string(expectedPrefix) + ".";
            if (s.rfind(pfx, 0) != 0 || s.size() <= pfx.size())
                return false;

            try
            {
                size_t consumed = 0;
                const int parsed = std::stoi(s.substr(pfx.size()), &consumed);
                if (consumed != s.size() - pfx.size())
                    return false;
                out1Based = parsed;
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        std::optional<std::string> resolveBusParamPrefix(const AudioEngine& engine,
                                                         const juce::var& busVar,
                                                         OutputBus** outOutputBus = nullptr,
                                                         MixBusNode** outMixBus = nullptr,
                                                         AudioChannel** outChannel = nullptr,
                                                         bool allowChannels = false)
        {
            if (!busVar.isString() && !busVar.isInt() && !busVar.isInt64())
                return std::nullopt;

            if (outOutputBus != nullptr) *outOutputBus = nullptr;
            if (outMixBus != nullptr) *outMixBus = nullptr;
            if (outChannel != nullptr) *outChannel = nullptr;

            if (busVar.isInt() || busVar.isInt64())
            {
                const int idx1 = static_cast<int>(busVar);
                auto& outMgr = const_cast<OutputManager&>(engine.getOutputManager());
                if (idx1 >= 1 && idx1 <= outMgr.getNumOutputs())
                {
                    if (outOutputBus != nullptr) *outOutputBus = outMgr.getOutput(idx1 - 1);
                    return "out." + std::to_string(idx1);
                }
                return std::nullopt;
            }

            const std::string raw = toLowerTrimmed(busVar.toString().toStdString());
            if (raw == "master" || raw == "master.1")
            {
                auto& bank = const_cast<MixerBusBank&>(engine.getBusBank());
                if (auto* mst = bank.getMaster(0))
                {
                    if (outMixBus != nullptr) *outMixBus = mst;
                    return "master";
                }
                return std::nullopt;
            }

            int outIdx1 = 0;
            if (parseOneBasedTargetIndex(busVar, "out", outIdx1))
            {
                auto& outMgr = const_cast<OutputManager&>(engine.getOutputManager());
                if (outIdx1 >= 1 && outIdx1 <= outMgr.getNumOutputs())
                {
                    if (outOutputBus != nullptr) *outOutputBus = outMgr.getOutput(outIdx1 - 1);
                    return "out." + std::to_string(outIdx1);
                }
                return std::nullopt;
            }

            int mtxIdx1 = 0;
            if (parseOneBasedTargetIndex(busVar, "mtx", mtxIdx1))
            {
                auto& bank = const_cast<MixerBusBank&>(engine.getBusBank());
                if (mtxIdx1 >= 1 && mtxIdx1 <= bank.getNumMatrices())
                {
                    if (outMixBus != nullptr) *outMixBus = bank.getMatrix(mtxIdx1 - 1);
                    return "mtx." + std::to_string(mtxIdx1);
                }
                return std::nullopt;
            }

            if (allowChannels)
            {
                int chIdx1 = 0;
                if (parseOneBasedTargetIndex(busVar, "ch", chIdx1))
                {
                    auto& chMgr = const_cast<ChannelManager&>(engine.getChannelManager());
                    if (chIdx1 >= 1 && chIdx1 <= chMgr.getNumChannels())
                    {
                        if (outChannel != nullptr) *outChannel = chMgr.getChannel(chIdx1 - 1);
                        return "ch." + std::to_string(chIdx1);
                    }
                    return std::nullopt;
                }
            }

            return std::nullopt;
        }

        std::string slugifyPresetId(const std::string& name)
        {
            std::string slug = "user.";
            bool prevUnderscore = false;
            for (const char ch : name)
            {
                const unsigned char uc = static_cast<unsigned char>(ch);
                if (std::isalnum(uc))
                {
                    slug.push_back(static_cast<char>(std::tolower(uc)));
                    prevUnderscore = false;
                }
                else if (!prevUnderscore && slug.size() > 5)
                {
                    slug.push_back('_');
                    prevUnderscore = true;
                }
            }
            while (!slug.empty() && slug.back() == '_')
                slug.pop_back();
            if (slug == "user.")
                slug = "user.preset";
            return slug;
        }

        juce::var makeScopeVar(const PresetScope& s)
        {
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty("mix", s.includeMix);
            obj->setProperty("processing", s.includeProcessing);
            obj->setProperty("routing", s.includeRouting);
            obj->setProperty("system", s.includeSystem);
            return juce::var(obj.release());
        }
    } // namespace

    CommandDispatcher::CommandDispatcher(AudioEngine& engine) noexcept
        : engine_(engine)
    {
    }

    // =========================================================================
    // Main dispatch
    // =========================================================================

    DSDCPResponse CommandDispatcher::execute(const DSDCPCommand& command,
                                             uint32_t clientId,
                                             uint64_t sequence,
                                             bool waitForAudioAck)
    {
        activeClientId_ = clientId;
        activeSequence_ = (sequence != 0)
                              ? sequence
                              : (command.seq.has_value() ? static_cast<uint64_t>(*command.seq) : 0ull);
        activeWaitForAudioAck_ = waitForAudioAck;
        DSDCPResponse resp = DSDCPResponse::forCommandFail(command, ErrorCode::UnknownMethod, "Unknown command method");
        if (!isAllowedWhenSurfaceLocked(command))
        {
            resp = DSDCPResponse::forCommandFail(
                command,
                ErrorCode::SurfaceLocked,
                "Surface is locked (4230); only presets, mute, talkback, delay.dump, unlock, and reads are permitted");
            return finalizeResponse(command, std::move(resp), 0);
        }

        switch (command.method)
        {
            // --- v1 Channel ---
            case CommandMethod::ChannelMute:    resp = doChannelMute   (command); break;
            case CommandMethod::ChannelGain:    resp = doChannelGain   (command); break;
            case CommandMethod::ChannelFader:   resp = doChannelFader  (command); break;
            case CommandMethod::ChannelPan:     resp = doChannelPan    (command); break;
            case CommandMethod::ChannelPfl:     resp = doChannelPfl    (command); break;
            case CommandMethod::ChannelAfl:     resp = doChannelAfl    (command); break;
            case CommandMethod::ChannelDm:      resp = doChannelDm     (command); break;
            case CommandMethod::ChannelSolo:    resp = doChannelSolo   (command); break;
            case CommandMethod::ChannelOn:      resp = doChannelOn     (command); break;
            case CommandMethod::ChannelPhase:   resp = doChannelPhase  (command); break;
            case CommandMethod::ChannelMono:    resp = doChannelMono   (command); break;
            case CommandMethod::ChannelHpf:     resp = doChannelHpf    (command); break;
            case CommandMethod::ChannelPad:     resp = doChannelPad    (command); break;
            case CommandMethod::ChannelName:    resp = doChannelName   (command); break;

            // --- v1 Output ---
            case CommandMethod::OutputMute:     resp = doOutputMute    (command); break;
            case CommandMethod::OutputFader:    resp = doOutputFader   (command); break;
            case CommandMethod::OutputMonitor:  resp = doOutputMonitor (command); break;
            case CommandMethod::OutputName:     resp = doOutputName    (command); break;

            // --- v1 Route ---
            case CommandMethod::RouteEnable:    resp = doRouteEnable   (command); break;
            case CommandMethod::RouteGain:      resp = doRouteGain     (command); break;
            case CommandMethod::RoutePan:       resp = doRoutePan      (command); break;

            // --- Utility ---
            case CommandMethod::SyncRequest:    resp = doSyncRequest   (command); break;

            // --- DSDCP v2 (CTRL 4.4) ---
            case CommandMethod::ParamSet:       resp = doParamSet      (command); break;
            case CommandMethod::ParamSetMany:   resp = doParamSetMany  (command); break;
            case CommandMethod::ParamGet:       resp = doParamGet      (command); break;
            case CommandMethod::ParamSafe:      resp = doParamSafe     (command); break;
            case CommandMethod::PresetList:     resp = doPresetList    (command); break;
            case CommandMethod::PresetRecall:   resp = doPresetRecall  (command); break;
            case CommandMethod::PresetStore:    resp = doPresetStore   (command); break;
            case CommandMethod::PresetDelete:   resp = doPresetDelete  (command); break;
            case CommandMethod::SourceList:     resp = doSourceList    (command); break;
            case CommandMethod::SourceAssign:   resp = doSourceAssign  (command); break;
            case CommandMethod::PluginList:     resp = doPluginList    (command); break;
            case CommandMethod::PluginBypass:   resp = doPluginBypass  (command); break;
            case CommandMethod::PluginParam:    resp = doPluginParam   (command); break;
            case CommandMethod::RouteSet:       resp = doRouteSet      (command); break;
            case CommandMethod::LoudnessReset:   resp = doLoudnessReset  (command); break;
            case CommandMethod::LoudnessTarget:  resp = doLoudnessTarget (command); break;
            case CommandMethod::LoudnessControl: resp = doLoudnessControl(command); break;
            case CommandMethod::LimiterSet:      resp = doLimiterSet     (command); break;
            case CommandMethod::MeterModeSet:    resp = doMeterModeSet   (command); break;
            case CommandMethod::MixMinusSet:     resp = doMixMinusSet    (command); break;
            case CommandMethod::DuckRuleSet:     resp = doDuckRuleSet    (command); break;
            case CommandMethod::RecStart:       resp = doRecStart      (command); break;
            case CommandMethod::RecStop:        resp = doRecStop       (command); break;
            case CommandMethod::RecMarker:      resp = doRecMarker     (command); break;
            case CommandMethod::DelayDump:      resp = doDelayDump     (command); break;
            case CommandMethod::DelaySet:       resp = doDelaySet      (command); break;
            case CommandMethod::TalkbackSet:    resp = doTalkbackSet   (command); break;
            case CommandMethod::MonitorSet:     resp = doMonitorSet    (command); break;
            case CommandMethod::OscillatorSet:  resp = doOscillatorSet (command); break;
            case CommandMethod::SurfaceLock:    resp = doSurfaceLock   (command); break;
            case CommandMethod::HistoryUndo:    resp = doHistoryUndo   (command); break;
            case CommandMethod::HistoryRedo:    resp = doHistoryRedo   (command); break;
            case CommandMethod::ChannelAb:      resp = doChannelAb     (command); break;
            case CommandMethod::PluginAb:       resp = doPluginAb      (command); break;
            case CommandMethod::SystemInfo:     resp = doSystemInfo    (command); break;

            case CommandMethod::Unknown:
            default:
                break;
        }

        if (command.protocolVersion >= DSDCP_VERSION_V2 && !resp.hasLatencyMs)
            return finalizeResponse(command, std::move(resp), 0);
        return resp;
    }

    // =========================================================================
    // Pointer & response helpers
    // =========================================================================

    AudioChannel* CommandDispatcher::resolveChannel(int idx,
                                                    const juce::String& cmdId,
                                                    DSDCPResponse& outErr)
    {
        AudioChannel* ch = engine_.getChannelManager().getChannel(idx);
        if (ch == nullptr)
        {
            outErr = DSDCPResponse::fail(cmdId, ErrorCode::InternalError,
                                         juce::String("Channel ") + juce::String(idx) + " not available");
        }
        return ch;
    }

    OutputBus* CommandDispatcher::resolveOutput(int idx,
                                                const juce::String& cmdId,
                                                DSDCPResponse& outErr)
    {
        OutputBus* out = engine_.getOutputManager().getOutput(idx);
        if (out == nullptr)
        {
            outErr = DSDCPResponse::fail(cmdId, ErrorCode::InternalError,
                                         juce::String("Output ") + juce::String(idx) + " not available");
        }
        return out;
    }

    bool CommandDispatcher::writeNumericParam(const std::optional<std::string>& paramId,
                                              float value,
                                              uint32_t clientId,
                                              uint64_t sequence,
                                              float rampMs,
                                              uint64_t* outAckToken) noexcept
    {
        if (!paramId.has_value())
            return false;

        auto& store = engine_.getParamStore();
        const auto idxOpt = store.findIndex(*paramId);
        if (!idxOpt.has_value())
            return false;

        const bool trackUndo = !engine_.getUndoManager().isSuppressed()
            && *paramId != "sys.surface.locked"
            && *paramId != "sys.live"
            && !(paramId->size() >= 3 && paramId->compare(paramId->size() - 3, 3, ".ab") == 0);
        const float oldVal = trackUndo ? store.getFloat(*idxOpt) : 0.0f;

        bool ok = false;
        if (engine_.isAudioCallbackActive())
        {
            ok = engine_.getSnapshotEngine().enqueueParamWrite(
                *idxOpt, value, rampMs, clientId, sequence, ParamWriteSource::Network, outAckToken);
        }
        else if (rampMs > 0.0f && store.hasSampleAccurateRamp(*idxOpt))
        {
            const bool dbDom = (store.getTaperFast(*idxOpt) == ParamTaper::Fader);
            ok = store.setFloatWithRamp(*idxOpt, value, rampMs, dbDom, ParamWriteSource::Network, sequence);
        }
        else
        {
            ok = store.setFloat(*idxOpt, value, ParamWriteSource::Network, sequence);
        }

        if (ok && trackUndo)
            engine_.getUndoManager().recordSingleParamChange(*idxOpt, *paramId, oldVal, value, juce::Time::currentTimeMillis());

        return ok;
    }

    DSDCPResponse CommandDispatcher::enqueueAtomicBatch(const DSDCPCommand& cmd,
                                                        PresetDefinition& batchDef,
                                                        juce::var resultData)
    {
        batchDef.scope.includeMix = true;
        batchDef.scope.includeProcessing = true;
        batchDef.scope.includeRouting = true;
        batchDef.scope.includeSystem = true;
        auto& store = engine_.getParamStore();

        UndoStep undoStep;
        const bool trackUndo = !engine_.getUndoManager().isSuppressed() && !batchDef.entries.empty();
        if (trackUndo)
        {
            undoStep.label = batchDef.name.empty() ? "Batch Edit" : batchDef.name;
            undoStep.timestampMs = juce::Time::currentTimeMillis();
            undoStep.paramDeltas.reserve(batchDef.entries.size());
            for (const auto& e : batchDef.entries)
            {
                const float cur = store.getFloat(e.paramIndex);
                if (std::abs(cur - e.targetValue) > 1.0e-6f)
                    undoStep.paramDeltas.push_back(UndoParamDelta{ e.paramIndex, cur, e.targetValue });
            }
        }

        auto compiled = engine_.getSnapshotEngine().compile(batchDef, store);
        if (compiled == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InternalError, "Failed to compile atomic param batch");

        const int64_t tStart = juce::Time::getHighResolutionTicks();
        uint64_t ackToken = 0;
        if (!engine_.getSnapshotEngine().enqueueSnapshot(
                std::move(compiled), activeClientId_, activeSequence_, ParamWriteSource::Network, &ackToken))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InternalError, "CommandRing full");

        if (!engine_.isAudioCallbackActive())
        {
            engine_.getSnapshotEngine().applyAtBlockStart(
                engine_, DEFAULT_BUFFER_SIZE, engine_.getProcessedSampleCount(), tStart);
            engine_.getSnapshotEngine().drainEventsNonRt();
        }

        if (trackUndo && !undoStep.paramDeltas.empty())
            engine_.getUndoManager().recordStep(std::move(undoStep));

        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, resultData), ackToken);
    }

    DSDCPResponse CommandDispatcher::finalizeResponse(const DSDCPCommand& cmd,
                                                      DSDCPResponse resp,
                                                      uint64_t ackToken) const
    {
        resp.seq = cmd.seq;
        resp.protocolVersion = cmd.protocolVersion;
        resp.sourceTag = "network";

        if (cmd.protocolVersion >= DSDCP_VERSION_V2 && resp.success)
        {
            EngineAckEvent ack;
            const int ackTimeoutMs = (activeWaitForAudioAck_ && engine_.isAudioCallbackActive()) ? 25 : 0;
            if (ackToken != 0 && engine_.getSnapshotEngine().waitForAckNonRt(
                    ackToken, ackTimeoutMs, ack))
            {
                resp.hasAppliedSample = true;
                resp.appliedAtSample = ack.appliedAtSample;
                resp.hasLatencyMs = true;
                resp.latencyMs = ack.latencyMs;
                if (ack.kind == EngineAckEvent::Kind::SnapshotAck)
                    resp.budgetExceeded = ack.budgetExceeded;
            }
            else
            {
                resp.hasAppliedSample = true;
                resp.appliedAtSample = engine_.getProcessedSampleCount();
                resp.hasLatencyMs = true;
                resp.latencyMs = 0.0;
            }
        }
        return resp;
    }

    // =========================================================================
    // Channel command handlers
    // =========================================================================

    DSDCPResponse CommandDispatcher::doChannelMute(const DSDCPCommand& cmd)
    {
        int  idx  = 0;
        bool val  = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx))  return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val))  return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setMute(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelGain(const DSDCPCommand& cmd)
    {
        int   idx = 0;
        float val = 0.0f;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx))                       return *e;
        if (auto e = requireFloatValue  (cmd.params, cmd.id, MIN_GAIN_DB, MAX_GAIN_DB, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val, activeClientId_, activeSequence_))
            ch->setGainDb(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelFader(const DSDCPCommand& cmd)
    {
        int   idx = 0;
        float val = 0.0f;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx))                         return *e;
        if (auto e = requireFloatValue  (cmd.params, cmd.id, MIN_FADER_DB, MAX_FADER_DB, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val, activeClientId_, activeSequence_))
            ch->setFaderDb(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelPan(const DSDCPCommand& cmd)
    {
        int   idx = 0;
        float val = 0.0f;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx))               return *e;
        if (auto e = requireFloatValue  (cmd.params, cmd.id, -1.0f, 1.0f, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val, activeClientId_, activeSequence_))
            ch->setPan(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelPfl(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setPfl(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelDm(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setDirectMonitor(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelAfl(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setAfl(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelSolo(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setSolo(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelOn(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setDisableOutput(!val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelPhase(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setPhaseInvert(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelMono(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setForceMono(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelHpf(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setHpfEnabled(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelPad(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue   (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, idx, 0), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            ch->setPadEnabled(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doChannelName(const DSDCPCommand& cmd)
    {
        int          idx = 0;
        juce::String val;
        if (auto e = requireChannelIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireStringValue (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* ch = resolveChannel(idx, cmd.id, err);
        if (!ch) return err;

        if (const auto pid = paramIdForV1Command(cmd.method, idx, 0))
        {
            const std::string oldStr = engine_.getParamStore().getStringById(*pid);
            const std::string newStr = val.toStdString();
            engine_.getParamStore().setStringById(*pid, newStr, ParamWriteSource::Network);
            if (!engine_.getUndoManager().isSuppressed() && oldStr != newStr)
            {
                UndoStep st;
                st.label = "Rename " + *pid;
                st.timestampMs = juce::Time::currentTimeMillis();
                st.stringDeltas.push_back(UndoStringDelta{ *pid, oldStr, newStr });
                engine_.getUndoManager().recordStep(std::move(st));
            }
        }
        else
            ch->setName(val.toStdString());
        return DSDCPResponse::ok(cmd.id);
    }

    // =========================================================================
    // Output command handlers
    // =========================================================================

    DSDCPResponse CommandDispatcher::doOutputMute(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireOutputIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue  (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* out = resolveOutput(idx, cmd.id, err);
        if (!out) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, 0, idx), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            out->setMute(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doOutputFader(const DSDCPCommand& cmd)
    {
        int   idx = 0;
        float val = 0.0f;
        if (auto e = requireOutputIndex(cmd.params, cmd.id, idx))                          return *e;
        if (auto e = requireFloatValue (cmd.params, cmd.id, MIN_FADER_DB, MAX_FADER_DB, val)) return *e;

        DSDCPResponse err;
        auto* out = resolveOutput(idx, cmd.id, err);
        if (!out) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, 0, idx), val, activeClientId_, activeSequence_))
            out->setFaderDb(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doOutputMonitor(const DSDCPCommand& cmd)
    {
        int  idx = 0;
        bool val = false;
        if (auto e = requireOutputIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireBoolValue  (cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* out = resolveOutput(idx, cmd.id, err);
        if (!out) return err;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, 0, idx), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            out->setMonitor(val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doOutputName(const DSDCPCommand& cmd)
    {
        int          idx = 0;
        juce::String val;
        if (auto e = requireOutputIndex(cmd.params, cmd.id, idx)) return *e;
        if (auto e = requireStringValue(cmd.params, cmd.id, val)) return *e;

        DSDCPResponse err;
        auto* out = resolveOutput(idx, cmd.id, err);
        if (!out) return err;

        if (const auto pid = paramIdForV1Command(cmd.method, 0, idx))
            engine_.getParamStore().setStringById(*pid, val.toStdString(), ParamWriteSource::Network);
        else
            out->setName(val.toStdString());
        return DSDCPResponse::ok(cmd.id);
    }

    // =========================================================================
    // Route command handlers
    // =========================================================================

    // Helper: extract validated channel + output indices for route commands.
    // Returns true if both are valid; false and fills outErr otherwise.
    static bool requireRouteIndices(const juce::var& params, const juce::String& cmdId,
                                    int& outCh, int& outOut, DSDCPResponse& outErr)
    {
        if (auto e = requireChannelIndex(params, cmdId, outCh)) { outErr = *e; return false; }

        // Route commands use "output" for the bus index.
        if (auto e = requireOutputIndex(params, cmdId, outOut))  { outErr = *e; return false; }

        return true;
    }

    DSDCPResponse CommandDispatcher::doRouteEnable(const DSDCPCommand& cmd)
    {
        int  ch = 0, out = 0;
        bool val = false;
        DSDCPResponse err;
        if (!requireRouteIndices(cmd.params, cmd.id, ch, out, err)) return err;
        if (auto e = requireBoolValue(cmd.params, cmd.id, val))     return *e;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, ch, out), val ? 1.0f : 0.0f, activeClientId_, activeSequence_))
            engine_.getRoutingEngine().setRouteEnabled(ch, out, val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doRouteGain(const DSDCPCommand& cmd)
    {
        int   ch = 0, out = 0;
        float val = 0.0f;
        DSDCPResponse err;
        if (!requireRouteIndices(cmd.params, cmd.id, ch, out, err))                       return err;
        if (auto e = requireFloatValue(cmd.params, cmd.id, MIN_GAIN_DB, MAX_GAIN_DB, val)) return *e;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, ch, out), val, activeClientId_, activeSequence_))
            engine_.getRoutingEngine().setRouteGainDb(ch, out, val);
        return DSDCPResponse::ok(cmd.id);
    }

    DSDCPResponse CommandDispatcher::doRoutePan(const DSDCPCommand& cmd)
    {
        int   ch = 0, out = 0;
        float val = 0.0f;
        DSDCPResponse err;
        if (!requireRouteIndices(cmd.params, cmd.id, ch, out, err))               return err;
        if (auto e = requireFloatValue(cmd.params, cmd.id, -1.0f, 1.0f, val))    return *e;

        if (!writeNumericParam(paramIdForV1Command(cmd.method, ch, out), val, activeClientId_, activeSequence_))
            engine_.getRoutingEngine().setRoutePan(ch, out, val);
        return DSDCPResponse::ok(cmd.id);
    }

    // =========================================================================
    // Utility
    // =========================================================================

    DSDCPResponse CommandDispatcher::doSyncRequest(const DSDCPCommand& cmd)
    {
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
    }

    // =========================================================================
    // DSDCP v2 Command Handlers (CTRL 4.4)
    // =========================================================================

    DSDCPResponse CommandDispatcher::doParamSet(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("id") || !cmd.params["id"].isString())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required string parameter: id");
        if (!cmd.params.hasProperty("value"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: value");

        float rampMs = -1.0f;
        if (cmd.params.hasProperty("rampMs"))
        {
            const auto& rVar = cmd.params["rampMs"];
            if (!rVar.isDouble() && !rVar.isInt() && !rVar.isInt64())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'rampMs' must be numeric");
            rampMs = static_cast<float>(static_cast<double>(rVar));
            if (rampMs < 0.0f)
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Parameter 'rampMs' must be >= 0");
        }

        const std::string paramId = cmd.params["id"].toString().toStdString();
        auto& store = engine_.getParamStore();

        if (const auto idxOpt = store.findIndex(paramId); idxOpt.has_value())
        {
            const auto descOpt = store.getDescriptor(*idxOpt);
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Parameter descriptor not found");

            if (descOpt->type == ParamType::String)
            {
                const auto& vVar = cmd.params["value"];
                if (!vVar.isString())
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "String parameter expects a string value");
                const std::string oldStr = store.getStringById(paramId);
                const std::string newStr = vVar.toString().toStdString();
                store.setStringById(paramId, newStr, ParamWriteSource::Network, activeSequence_);
                if (!engine_.getUndoManager().isSuppressed() && oldStr != newStr)
                {
                    UndoStep st;
                    st.label = paramId;
                    st.timestampMs = juce::Time::currentTimeMillis();
                    st.stringDeltas.push_back(UndoStringDelta{ paramId, oldStr, newStr });
                    engine_.getUndoManager().recordStep(std::move(st));
                }
                return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
            }

            float numericVal = 0.0f;
            ErrorCode errCode = ErrorCode::InvalidParameterType;
            juce::String errMsg;
            if (!parseEngineeringFloat(*descOpt, cmd.params["value"], numericVal, errCode, errMsg))
                return DSDCPResponse::forCommandFail(cmd, errCode, errMsg);

            uint64_t ackToken = 0;
            writeNumericParam(paramId, numericVal, activeClientId_, activeSequence_, rampMs, &ackToken);
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd), ackToken);
        }

        if (store.getStringParamExact(paramId).has_value())
        {
            const auto& vVar = cmd.params["value"];
            if (!vVar.isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "String parameter expects a string value");
            const std::string oldStr = store.getStringById(paramId);
            const std::string newStr = vVar.toString().toStdString();
            store.setStringById(paramId, newStr, ParamWriteSource::Network, activeSequence_);
            if (!engine_.getUndoManager().isSuppressed() && oldStr != newStr)
            {
                UndoStep st;
                st.label = paramId;
                st.timestampMs = juce::Time::currentTimeMillis();
                st.stringDeltas.push_back(UndoStringDelta{ paramId, oldStr, newStr });
                engine_.getUndoManager().recordStep(std::move(st));
            }
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
        }

        return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown parameter id: " + juce::String(paramId));
    }

    DSDCPResponse CommandDispatcher::doParamSetMany(const DSDCPCommand& cmd)
    {
        juce::var itemsVar;
        if (cmd.params.hasProperty("items"))
            itemsVar = cmd.params["items"];
        else if (cmd.params.hasProperty("params"))
            itemsVar = cmd.params["params"];
        else
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required array parameter: items");

        if (!itemsVar.isArray() || itemsVar.getArray() == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'items' must be an array");

        float rampMs = -1.0f;
        if (cmd.params.hasProperty("rampMs"))
        {
            const auto& rVar = cmd.params["rampMs"];
            if (!rVar.isDouble() && !rVar.isInt() && !rVar.isInt64())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'rampMs' must be numeric");
            rampMs = static_cast<float>(static_cast<double>(rVar));
            if (rampMs < 0.0f)
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Parameter 'rampMs' must be >= 0");
        }

        auto& store = engine_.getParamStore();
        PresetDefinition batchDef;
        batchDef.id = "cmd.setMany";
        batchDef.name = "cmd.setMany";
        batchDef.fadeMs = (rampMs >= 0.0f) ? static_cast<double>(rampMs) : 0.0;
        batchDef.ignoreRecallSafe = true;

        std::vector<std::pair<std::string, std::string>> stringUpdates;
        int totalCount = 0;

        for (const auto& item : *itemsVar.getArray())
        {
            if (!item.isObject() || !item.hasProperty("id") || !item.hasProperty("value") || !item["id"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Each item must contain string 'id' and 'value'");

            const std::string id = item["id"].toString().toStdString();
            if (const auto idxOpt = store.findIndex(id); idxOpt.has_value())
            {
                const auto descOpt = store.getDescriptor(*idxOpt);
                if (!descOpt.has_value())
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Parameter descriptor not found");
                if (descOpt->type == ParamType::String)
                {
                    if (!item["value"].isString())
                        return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "String parameter expects string 'value'");
                    stringUpdates.emplace_back(id, item["value"].toString().toStdString());
                    ++totalCount;
                    continue;
                }
                float val = 0.0f;
                ErrorCode code = ErrorCode::InvalidParameterType;
                juce::String msg;
                if (!parseEngineeringFloat(*descOpt, item["value"], val, code, msg))
                    return DSDCPResponse::forCommandFail(cmd, code, msg);

                const float itemRamp = (rampMs >= 0.0f) ? rampMs : 0.0f;
                SnapshotEngine::appendEntryById(batchDef, store, id, val, itemRamp);
                ++totalCount;
            }
            else if (store.getStringParamExact(id).has_value())
            {
                if (!item["value"].isString())
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "String parameter expects string 'value'");
                stringUpdates.emplace_back(id, item["value"].toString().toStdString());
                ++totalCount;
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown parameter id: " + juce::String(id));
            }
        }

        uint64_t ackToken = 0;
        DSDCPResponse resp = DSDCPResponse::forCommandOk(cmd);
        if (!batchDef.entries.empty())
        {
            auto resObj = std::make_unique<juce::DynamicObject>();
            resObj->setProperty("appliedCount", totalCount);
            resp = enqueueAtomicBatch(cmd, batchDef, juce::var(resObj.release()));
            if (!resp.success)
                return resp;
        }
        else
        {
            auto resObj = std::make_unique<juce::DynamicObject>();
            resObj->setProperty("appliedCount", totalCount);
            resp = finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())), ackToken);
        }

        for (const auto& [sid, sval] : stringUpdates)
            store.setStringById(sid, sval, ParamWriteSource::Network, activeSequence_);

        return resp;
    }

    DSDCPResponse CommandDispatcher::doParamGet(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("id") || !cmd.params["id"].isString())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required string parameter: id");

        const std::string pattern = cmd.params["id"].toString().toStdString();
        const bool isGlob = (pattern.find('*') != std::string::npos || pattern.find('?') != std::string::npos);
        const auto& store = engine_.getParamStore();

        auto valsObj = std::make_unique<juce::DynamicObject>();
        int count = 0;

        if (!isGlob)
        {
            if (const auto idxOpt = store.findIndex(pattern); idxOpt.has_value())
            {
                const auto descOpt = store.getDescriptor(*idxOpt);
                if (descOpt.has_value() && descOpt->type == ParamType::String)
                {
                    valsObj->setProperty(juce::String(pattern), juce::String(store.getStringById(pattern)));
                }
                else
                {
                    const float fv = store.getFloat(*idxOpt);
                    if (descOpt.has_value() && descOpt->type == ParamType::Bool)
                        valsObj->setProperty(juce::String(pattern), fv >= 0.5f);
                    else if (descOpt.has_value() && descOpt->type == ParamType::Int)
                        valsObj->setProperty(juce::String(pattern), static_cast<int>(std::llround(fv)));
                    else
                        valsObj->setProperty(juce::String(pattern), fv);
                }
                count = 1;
            }
            else if (const auto strOpt = store.getStringParamExact(pattern); strOpt.has_value())
            {
                valsObj->setProperty(juce::String(pattern), juce::String(*strOpt));
                count = 1;
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown parameter id: " + juce::String(pattern));
            }
        }
        else
        {
            for (const auto& d : store.listDescriptorsMatching(pattern))
            {
                if (d.type == ParamType::String)
                    continue;
                const float fv = store.getFloat(d.index);
                if (d.type == ParamType::Bool)
                    valsObj->setProperty(juce::String(d.id), fv >= 0.5f);
                else if (d.type == ParamType::Int)
                    valsObj->setProperty(juce::String(d.id), static_cast<int>(std::llround(fv)));
                else
                    valsObj->setProperty(juce::String(d.id), fv);
                ++count;
            }
            for (const auto& sid : store.listStringParamIdsMatching(pattern))
            {
                valsObj->setProperty(juce::String(sid), juce::String(store.getStringById(sid)));
                ++count;
            }
        }

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("values", juce::var(valsObj.release()));
        resObj->setProperty("count", count);
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doParamSafe(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("id") || !cmd.params["id"].isString())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required string parameter: id");
        if (!cmd.params.hasProperty("safe") || !cmd.params["safe"].isBool())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Missing or invalid boolean parameter: safe");

        const std::string id = cmd.params["id"].toString().toStdString();
        const bool safe = static_cast<bool>(cmd.params["safe"]);
        auto& pm = engine_.getPresetManager();

        int ch1 = 0;
        if (parseOneBasedTargetIndex(cmd.params["id"], "ch", ch1))
        {
            if (ch1 < 1 || ch1 > PresetManager::kMaxRolesChannels)
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of recall-safe range");
            pm.setChannelSafe(ch1, safe);
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
        }

        if (!engine_.getParamStore().hasId(id))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown parameter id for recall-safe: " + juce::String(id));

        pm.setParamSafe(id, safe);
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
    }

    DSDCPResponse CommandDispatcher::doPresetList(const DSDCPCommand& cmd)
    {
        const auto& pm = engine_.getPresetManager();
        const std::string activeId = pm.getActivePresetId();
        const bool activeMod = pm.isActivePresetModified();

        juce::Array<juce::var> arr;
        for (const auto& p : pm.listPresets())
        {
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty("id", juce::String(p.id));
            obj->setProperty("name", juce::String(p.name));
            obj->setProperty("isBuiltInMode", p.isBuiltInMode);
            obj->setProperty("globalLibrary", p.globalLibrary);
            obj->setProperty("fadeMs", p.fadeMs);
            obj->setProperty("scope", makeScopeVar(p.scope));
            const bool isAct = (p.id == activeId);
            obj->setProperty("active", isAct);
            obj->setProperty("modified", isAct && activeMod);
            arr.add(juce::var(obj.release()));
        }

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("presets", arr);
        resObj->setProperty("activeId", juce::String(activeId));
        resObj->setProperty("activeName", juce::String(pm.getActivePresetName()));
        resObj->setProperty("activeModified", activeMod);
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doPresetRecall(const DSDCPCommand& cmd)
    {
        const bool hasId = cmd.params.hasProperty("id") && cmd.params["id"].isString();
        const bool hasName = cmd.params.hasProperty("name") && cmd.params["name"].isString();
        if (!hasId && !hasName)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required preset 'id' or 'name'");

        std::optional<double> transMs;
        if (cmd.params.hasProperty("transitionMs"))
        {
            const auto& tv = cmd.params["transitionMs"];
            if (!tv.isDouble() && !tv.isInt() && !tv.isInt64())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'transitionMs' must be numeric");
            const double val = static_cast<double>(tv);
            if (val < 0.0)
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Parameter 'transitionMs' must be >= 0");
            transMs = val;
        }

        auto& pm = engine_.getPresetManager();
        std::optional<PresetRecord> recOpt;
        if (hasId)
            recOpt = pm.findPresetById(cmd.params["id"].toString().toStdString());
        else
            recOpt = pm.findPresetByName(cmd.params["name"].toString().toStdString());

        if (!recOpt.has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Preset not found");

        uint64_t ackToken = 0;
        if (!pm.recallPresetById(recOpt->id, activeClientId_, activeSequence_, ParamWriteSource::Snapshot, transMs, &ackToken, true))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InternalError, "Failed to enqueue preset recall");

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("id", juce::String(recOpt->id));
        resObj->setProperty("name", juce::String(recOpt->name));
        DSDCPResponse resp = finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())), ackToken);
        resp.hasRecallTiming = true;
        resp.recallMs = resp.latencyMs;
        resp.budgetExceeded = resp.budgetExceeded || (resp.recallMs >= 10.0);
        return resp;
    }

    DSDCPResponse CommandDispatcher::doPresetStore(const DSDCPCommand& cmd)
    {
        const bool hasId = cmd.params.hasProperty("id") && cmd.params["id"].isString();
        const bool hasName = cmd.params.hasProperty("name") && cmd.params["name"].isString();
        if (!hasId && !hasName)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required preset 'name' or 'id'");

        std::string name = hasName ? cmd.params["name"].toString().toStdString() : cmd.params["id"].toString().toStdString();
        std::string id = hasId ? cmd.params["id"].toString().toStdString() : slugifyPresetId(name);

        PresetScope scope;
        if (cmd.params.hasProperty("scope") && cmd.params["scope"].isObject())
        {
            const auto& sc = cmd.params["scope"];
            if (sc.hasProperty("mix"))        scope.includeMix        = static_cast<bool>(sc["mix"]);
            if (sc.hasProperty("processing")) scope.includeProcessing = static_cast<bool>(sc["processing"]);
            if (sc.hasProperty("routing"))    scope.includeRouting    = static_cast<bool>(sc["routing"]);
            if (sc.hasProperty("system"))     scope.includeSystem     = static_cast<bool>(sc["system"]);
        }

        double fadeMs = 3.0;
        if (cmd.params.hasProperty("fadeMs") && (cmd.params["fadeMs"].isDouble() || cmd.params["fadeMs"].isInt()))
            fadeMs = std::max(0.0, static_cast<double>(cmd.params["fadeMs"]));

        bool globalLib = false;
        if (cmd.params.hasProperty("globalLibrary") && cmd.params["globalLibrary"].isBool())
            globalLib = static_cast<bool>(cmd.params["globalLibrary"]);

        if (!engine_.getPresetManager().captureCurrentAsPreset(id, name, scope, fadeMs, globalLib))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InternalError, "Failed to store preset");

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("id", juce::String(id));
        resObj->setProperty("name", juce::String(name));
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doPresetDelete(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("id") || !cmd.params["id"].isString())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required string parameter: id");

        const std::string id = cmd.params["id"].toString().toStdString();
        auto& pm = engine_.getPresetManager();
        if (id == PresetManager::kModeSingingId || id == PresetManager::kModeChatId
            || id == PresetManager::kModeNarratorId || id == PresetManager::kModeRadioId)
        {
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::Conflict, "Built-in modes cannot be deleted");
        }

        if (!pm.deleteUserPreset(id))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Preset not found: " + juce::String(id));

        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
    }

    DSDCPResponse CommandDispatcher::doSourceList(const DSDCPCommand& cmd)
    {
        const auto& chMgr = engine_.getChannelManager();
        const int numCh = chMgr.getNumChannels();

        int filterIdx = -1;
        if (cmd.params.hasProperty("ch"))
        {
            int ch1 = 0;
            if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1))
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'ch' must be a 1-based channel integer or 'ch.N'");
            if (ch1 < 1 || ch1 > numCh)
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");
            filterIdx = ch1 - 1;
        }

        juce::Array<juce::var> channelsArr;
        for (int i = 0; i < numCh; ++i)
        {
            if (filterIdx >= 0 && i != filterIdx)
                continue;
            const auto* ch = chMgr.getChannel(i);
            if (ch == nullptr)
                continue;

            auto srcObj = std::make_unique<juce::DynamicObject>();
            const auto* rawSrc = ch->getInputSource();
            if (dynamic_cast<const SineGeneratorSource*>(rawSrc) != nullptr)
                srcObj->setProperty("kind", "generator.sine");
            else if (dynamic_cast<const NoiseGeneratorSource*>(rawSrc) != nullptr)
                srcObj->setProperty("kind", "generator.noise");
            else if (dynamic_cast<const WindowAudioCapture*>(rawSrc) != nullptr || !ch->getPendingAppCaptureExe().empty())
            {
                srcObj->setProperty("kind", "app");
                srcObj->setProperty("exe", juce::String(ch->getPendingAppCaptureExe()));
            }
            else if (dynamic_cast<const HardwareInputSource*>(rawSrc) != nullptr)
            {
                srcObj->setProperty("kind", "device");
                srcObj->setProperty("deviceName", juce::String(ch->getInputDeviceName()));
                srcObj->setProperty("inputChannel", ch->getInputChannelIndex());
            }
            else
            {
                srcObj->setProperty("kind", "none");
            }

            auto entryObj = std::make_unique<juce::DynamicObject>();
            entryObj->setProperty("ch", i + 1);
            entryObj->setProperty("name", juce::String(ch->getName()));
            entryObj->setProperty("source", juce::var(srcObj.release()));
            channelsArr.add(juce::var(entryObj.release()));
        }

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("channels", channelsArr);
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doSourceAssign(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("ch"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: ch");
        if (!cmd.params.hasProperty("source") || !cmd.params["source"].isObject())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required object parameter: source");

        int ch1 = 0;
        if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'ch' must be 1-based channel index");

        auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
        if (ch == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");

        const auto& src = cmd.params["source"];
        if (!src.hasProperty("kind") || !src["kind"].isString())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Source descriptor missing string field: kind");

        const std::string kind = toLowerTrimmed(src["kind"].toString().toStdString());
        if (kind == "player")
            return doNotImplemented(cmd, "M7-06");
        if (kind == "virtual")
            return doNotImplemented(cmd, "M9-01");

        if (kind == "none" || kind == "null")
        {
            ch->setPendingAppCaptureExe("");
            ch->setInputDeviceName("None");
            ch->setInputChannelIndex(-1);
            ch->setInputSource(std::make_unique<NullInputSource>());
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
        }

        if (kind == "sine" || kind == "generator" || kind == "generator.sine" || kind == "noise" || kind == "generator.noise")
        {
            const std::string sub = (src.hasProperty("type") && src["type"].isString())
                                        ? toLowerTrimmed(src["type"].toString().toStdString())
                                        : kind;
            if (sub == "noise" || sub == "generator.noise")
            {
                const float amp = src.hasProperty("amplitude")
                                      ? std::clamp(static_cast<float>(static_cast<double>(src["amplitude"])), 0.0f, 1.0f)
                                      : 0.125f;
                ch->setPendingAppCaptureExe("");
                ch->setInputDeviceName("Noise Generator");
                ch->setInputChannelIndex(-1);
                ch->setInputSource(std::make_unique<NoiseGeneratorSource>(amp));
                return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
            }

            const float freq = src.hasProperty("frequencyHz")
                                   ? std::clamp(static_cast<float>(static_cast<double>(src["frequencyHz"])), 20.0f, 20000.0f)
                                   : 1000.0f;
            const float amp = src.hasProperty("amplitude")
                                  ? std::clamp(static_cast<float>(static_cast<double>(src["amplitude"])), 0.0f, 1.0f)
                                  : 0.25f;
            auto sine = std::make_unique<SineGeneratorSource>(freq, amp);
            sine->setEnabled(true);
            ch->setPendingAppCaptureExe("");
            ch->setInputDeviceName("Sine Wave (1 kHz)");
            ch->setInputChannelIndex(-1);
            ch->setInputSource(std::move(sine));
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
        }

        if (kind == "device" || kind == "hardware")
        {
            const bool isSecondaryDevice = !src.hasProperty("left") && src.hasProperty("deviceName") && src["deviceName"].isString();
            if (isSecondaryDevice)
            {
                const juce::String devName = src["deviceName"].toString();
                const WasapiBackendMode mode = (src.hasProperty("mode") && src["mode"].isString())
                    ? wasapiBackendModeFromString(src["mode"].toString().toStdString())
                    : MultiDeviceManager::getInstance().getDefaultSecondaryBackendMode();
                const int prefBuf = src.hasProperty("bufferSize") ? static_cast<int>(src["bufferSize"]) : 0;
                const bool allowFallback = src.hasProperty("allowFallback") ? static_cast<bool>(src["allowFallback"]) : true;
                auto secSrc = MultiDeviceManager::getInstance().createInputSourceFor(devName, mode, prefBuf, allowFallback);
                ch->setPendingAppCaptureExe("");
                ch->setInputDeviceName(devName.toStdString());
                ch->setInputChannelIndex(-1);
                ch->setInputSource(std::move(secSrc));
                return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
            }

            const int left = src.hasProperty("left") ? static_cast<int>(src["left"]) : 0;
            const int right = src.hasProperty("right") ? static_cast<int>(src["right"]) : (left + 1);
            const std::string devName = (src.hasProperty("deviceName") && src["deviceName"].isString())
                                            ? src["deviceName"].toString().toStdString()
                                            : "Device Input";
            ch->setPendingAppCaptureExe("");
            ch->setInputDeviceName(devName);
            ch->setInputChannelIndex(left);
            ch->setInputSource(std::make_unique<HardwareInputSource>(left, right));
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
        }

        if (kind == "app")
        {
            if (!src.hasProperty("exe") || !src["exe"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "App source missing string field: exe");
            const juce::String exe = src["exe"].toString();
            ch->setPendingAppCaptureExe(exe.toStdString());
            ch->setInputDeviceName(exe.toStdString());
            const juce::uint32 pid = WindowAudioCapture::findProcessIdByExeName(exe);
            if (pid != 0)
                ch->setInputSource(std::make_unique<WindowAudioCapture>(pid, exe));
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
        }

        return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Unknown source kind: " + juce::String(kind));
    }

    DSDCPResponse CommandDispatcher::doPluginList(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("ch"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: ch");
        int ch1 = 0;
        if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'ch' must be 1-based channel index");

        const auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
        if (ch == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");

        const auto& rack = ch->getPluginRack();
        juce::Array<juce::var> slotsArr;
        const int n = rack.getNumPlugins();
        for (int i = 0; i < n; ++i)
        {
            const auto* slot = rack.getSlot(i);
            if (slot == nullptr)
                continue;
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty("slot", i + 1);
            obj->setProperty("instanceId", static_cast<juce::int64>(slot->instanceId));
            obj->setProperty("name", slot->name);
            obj->setProperty("bypassed", slot->bypassed.load(std::memory_order_relaxed));
            obj->setProperty("latencySamples", slot->latencySamples.load(std::memory_order_relaxed));
            obj->setProperty("paramCount", slot->instance != nullptr ? slot->instance->getParameters().size() : 0);
            slotsArr.add(juce::var(obj.release()));
        }

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("ch", ch1);
        resObj->setProperty("plugins", slotsArr);
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doPluginBypass(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("ch") || !cmd.params.hasProperty("slot"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameters: ch and slot");
        if (!cmd.params.hasProperty("bypassed") || !cmd.params["bypassed"].isBool())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Missing or invalid boolean: bypassed");

        int ch1 = 0, slot1 = 0;
        if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1)
            || !parseOneBasedTargetIndex(cmd.params["slot"], "slot", slot1))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameters 'ch' and 'slot' must be integers");

        auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
        if (ch == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");

        auto& rack = ch->getPluginRack();
        if (slot1 < 1 || slot1 > rack.getNumPlugins())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Plugin slot not found");

        rack.setBypass(slot1 - 1, static_cast<bool>(cmd.params["bypassed"]));
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
    }

    DSDCPResponse CommandDispatcher::doPluginParam(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("ch") || !cmd.params.hasProperty("slot")
            || !cmd.params.hasProperty("index") || !cmd.params.hasProperty("value"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required plugin.param fields");

        int ch1 = 0, slot1 = 0;
        if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1)
            || !parseOneBasedTargetIndex(cmd.params["slot"], "slot", slot1)
            || (!cmd.params["index"].isInt() && !cmd.params["index"].isInt64()))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Invalid ch/slot/index type");

        const int paramIdx = static_cast<int>(cmd.params["index"]);
        const auto& valVar = cmd.params["value"];
        if (!valVar.isDouble() && !valVar.isInt() && !valVar.isInt64())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'value' must be numeric");

        const float val = static_cast<float>(static_cast<double>(valVar));
        if (val < 0.0f || val > 1.0f)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Plugin parameter 'value' must be in [0.0, 1.0]");

        auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
        if (ch == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");

        auto* slot = ch->getPluginRack().getSlot(slot1 - 1);
        if (slot == nullptr || slot->instance == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Plugin slot not found");

        const auto& params = slot->instance->getParameters();
        if (paramIdx < 0 || paramIdx >= params.size() || params[paramIdx] == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Plugin parameter index not found");

        params[paramIdx]->setValueNotifyingHost(val);
        auto& store = engine_.getParamStore();
        const uint32_t storeIdx = store.ensurePluginParam(ch1, slot1, paramIdx, 0.0f, 1.0f, val);
        if (storeIdx != UINT32_MAX)
            store.setFloat(storeIdx, val, ParamWriteSource::Network, activeSequence_);

        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
    }

    DSDCPResponse CommandDispatcher::doRouteSet(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("from") || !cmd.params.hasProperty("to"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameters: from and to");

        int ch1 = 0, out1 = 0;
        if (!parseOneBasedTargetIndex(cmd.params["from"], "ch", ch1)
            || !parseOneBasedTargetIndex(cmd.params["to"], "out", out1))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Expected 'from' as 'ch.N' and 'to' as 'out.M'");

        const int ch0 = ch1 - 1;
        const int out0 = out1 - 1;
        if (ch0 < 0 || ch0 >= engine_.getChannelManager().getNumChannels()
            || out0 < 0 || out0 >= engine_.getOutputManager().getNumOutputs())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Route source or destination index out of range");

        const std::string base = "out." + std::to_string(out1) + ".send.ch." + std::to_string(ch1) + ".";
        PresetDefinition batchDef;
        batchDef.id = "route.set";
        batchDef.name = "route.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;

        auto& store = engine_.getParamStore();
        auto queueField = [&](const char* key, const std::string& suffix, const juce::var& v) -> std::optional<DSDCPResponse>
        {
            const std::string pid = base + suffix;
            const auto idxOpt = store.findIndex(pid);
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Route parameter not registered: " + juce::String(key));
            float parsed = 0.0f;
            ErrorCode code = ErrorCode::InvalidParameterType;
            juce::String msg;
            if (!parseEngineeringFloat(*descOpt, v, parsed, code, msg))
                return DSDCPResponse::forCommandFail(cmd, code, msg);
            SnapshotEngine::appendEntryById(batchDef, store, pid, parsed, 0.0f);
            return std::nullopt;
        };

        if (cmd.params.hasProperty("enabled"))
            if (auto err = queueField("enabled", "enabled", cmd.params["enabled"])) return *err;
        if (cmd.params.hasProperty("level"))
            if (auto err = queueField("level", "level", cmd.params["level"])) return *err;
        if (cmd.params.hasProperty("pre"))
            if (auto err = queueField("pre", "pre", cmd.params["pre"])) return *err;
        if (cmd.params.hasProperty("pan"))
            if (auto err = queueField("pan", "pan", cmd.params["pan"])) return *err;

        if (batchDef.entries.empty())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "At least one of enabled, level, pre, or pan must be provided");

        return enqueueAtomicBatch(cmd, batchDef);
    }

    DSDCPResponse CommandDispatcher::doLoudnessReset(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("bus"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: bus");

        OutputBus* outBus = nullptr;
        MixBusNode* mixBus = nullptr;
        AudioChannel* channel = nullptr;
        if (!resolveBusParamPrefix(engine_, cmd.params["bus"], &outBus, &mixBus, &channel, true).has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown loudness bus");

        if (outBus != nullptr)
            outBus->getLoudnessMeter().requestReset();
        else if (mixBus != nullptr)
            mixBus->getLoudnessMeter().requestReset();
        else if (channel != nullptr)
            channel->getLoudnessMeter().requestReset();

        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd));
    }

    DSDCPResponse CommandDispatcher::doLoudnessTarget(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("bus") || !cmd.params.hasProperty("target"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameters: bus and target");

        const auto pfxOpt = resolveBusParamPrefix(engine_, cmd.params["bus"], nullptr, nullptr, nullptr, true);
        if (!pfxOpt.has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown loudness bus");

        const std::string paramId = *pfxOpt + ".loudness.target";
        const auto idxOpt = engine_.getParamStore().findIndex(paramId);
        const auto descOpt = idxOpt.has_value() ? engine_.getParamStore().getDescriptor(*idxOpt) : std::nullopt;
        if (!descOpt.has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Loudness target parameter not registered for bus");

        float targetLufs = 0.0f;
        ErrorCode errCode = ErrorCode::InvalidParameterType;
        juce::String errMsg;
        if (!parseEngineeringFloat(*descOpt, cmd.params["target"], targetLufs, errCode, errMsg))
            return DSDCPResponse::forCommandFail(cmd, errCode, errMsg);

        uint64_t ackToken = 0;
        writeNumericParam(paramId, targetLufs, activeClientId_, activeSequence_, -1.0f, &ackToken);
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd), ackToken);
    }

    DSDCPResponse CommandDispatcher::doLoudnessControl(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("bus"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: bus");

        OutputBus* outBus = nullptr;
        MixBusNode* mixBus = nullptr;
        AudioChannel* channel = nullptr;
        const auto pfxOpt = resolveBusParamPrefix(engine_, cmd.params["bus"], &outBus, &mixBus, &channel, true);
        if (!pfxOpt.has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown loudness bus");

        LoudnessMeter* lm = outBus != nullptr ? &outBus->getLoudnessMeter()
                          : (mixBus != nullptr ? &mixBus->getLoudnessMeter()
                          : (channel != nullptr ? &channel->getLoudnessMeter() : nullptr));
        if (lm == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Loudness meter not available for bus");

        const bool hasAction   = cmd.params.hasProperty("action");
        const bool hasScale    = cmd.params.hasProperty("scale");
        const bool hasRelative = cmd.params.hasProperty("relative");
        const bool hasEnabled  = cmd.params.hasProperty("enabled");
        if (!hasAction && !hasScale && !hasRelative && !hasEnabled)
        {
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter,
                "At least one of action, scale, relative, or enabled is required");
        }

        uint64_t ackToken = 0;
        if (hasEnabled)
        {
            if (channel == nullptr)
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::CommandFailed,
                    "Only channels support dynamic loudness metering enable/disable");
            }
            if (!cmd.params["enabled"].isBool())
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType,
                    "Parameter 'enabled' expects a boolean");
            }
            writeNumericParam(*pfxOpt + ".loudness.enabled",
                              static_cast<bool>(cmd.params["enabled"]) ? 1.0f : 0.0f,
                              activeClientId_, activeSequence_, -1.0f, &ackToken);
        }

        if (hasAction)
        {
            if (!cmd.params["action"].isString())
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType,
                    "Parameter 'action' expects a string (start|pause|reset)");
            }
            const std::string action = toLowerTrimmed(cmd.params["action"].toString().toStdString());
            if (action == "start")
            {
                lm->startMeasurement();
                if (channel != nullptr && !hasEnabled && !channel->isLoudnessEnabled())
                {
                    writeNumericParam(*pfxOpt + ".loudness.enabled", 1.0f,
                                      activeClientId_, activeSequence_, -1.0f, &ackToken);
                }
            }
            else if (action == "pause")
            {
                lm->pauseMeasurement();
            }
            else if (action == "reset")
            {
                lm->requestReset();
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange,
                    "Invalid loudness action; expected start, pause, or reset");
            }
        }

        if (hasScale)
        {
            if (!cmd.params["scale"].isString())
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType,
                    "Parameter 'scale' expects a string (plus9|plus18)");
            }
            const std::string sc = toLowerTrimmed(cmd.params["scale"].toString().toStdString());
            if (sc == "plus9" || sc == "+9")
                lm->setEbuScale(EbuScale::Plus9);
            else if (sc == "plus18" || sc == "+18")
                lm->setEbuScale(EbuScale::Plus18);
            else
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange,
                    "Invalid scale; expected plus9 or plus18");
        }

        if (hasRelative)
        {
            if (!cmd.params["relative"].isBool())
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType,
                    "Parameter 'relative' expects a boolean");
            }
            lm->setRelativeMode(static_cast<bool>(cmd.params["relative"]));
        }

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("bus", juce::String(*pfxOpt));
        resObj->setProperty("gateState", juce::String(toString(lm->getGateState())));
        resObj->setProperty("paused", lm->isPaused());
        resObj->setProperty("scale", juce::String(toString(lm->getEbuScale())));
        resObj->setProperty("relative", lm->isRelativeMode());
        resObj->setProperty("lraLu", lm->getLoudnessRangeLu());
        if (channel != nullptr)
            resObj->setProperty("enabled", hasEnabled ? static_cast<bool>(cmd.params["enabled"]) : channel->isLoudnessEnabled());

        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())), ackToken);
    }

    DSDCPResponse CommandDispatcher::doMeterModeSet(const DSDCPCommand& cmd)
    {
        const bool hasMode  = cmd.params.hasProperty("mode");
        const bool hasVuRef = cmd.params.hasProperty("vuRefDbfs");
        if (!hasMode && !hasVuRef)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "At least one of mode or vuRefDbfs is required");

        std::string targetKey = "global";
        std::string paramId = "sys.meter.mode";
        bool isGlobalTarget = true;

        if (cmd.params.hasProperty("target"))
        {
            if (!cmd.params["target"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'target' expects a string");
            const std::string raw = toLowerTrimmed(cmd.params["target"].toString().toStdString());
            if (raw == "global" || raw == "all" || raw == "system")
            {
                targetKey = "global";
                paramId = "sys.meter.mode";
                isGlobalTarget = true;
            }
            else if (raw == "mon" || raw == "monitor")
            {
                targetKey = "mon";
                paramId = "mon.meter.mode";
                isGlobalTarget = false;
            }
            else if (const auto busPfx = resolveBusParamPrefix(engine_, cmd.params["target"], nullptr, nullptr, nullptr, true); busPfx.has_value())
            {
                targetKey = *busPfx;
                paramId = *busPfx + ".meter.mode";
                isGlobalTarget = false;
            }
            else
            {
                auto& bank = engine_.getBusBank();
                int idx1 = 0;
                if (parseOneBasedTargetIndex(cmd.params["target"], "grp", idx1) && idx1 >= 1 && idx1 <= bank.getNumGroups())
                {
                    targetKey = "grp." + std::to_string(idx1);
                    paramId = targetKey + ".meter.mode";
                    isGlobalTarget = false;
                }
                else if (parseOneBasedTargetIndex(cmd.params["target"], "aux", idx1) && idx1 >= 1 && idx1 <= bank.getNumAux())
                {
                    targetKey = "aux." + std::to_string(idx1);
                    paramId = targetKey + ".meter.mode";
                    isGlobalTarget = false;
                }
                else
                {
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown meter target");
                }
            }
        }

        uint64_t ackToken = 0;
        int storedModeInt = engine_.getGlobalMeterModeInt();
        bool inherited = false;

        if (hasMode)
        {
            const auto& modeVar = cmd.params["mode"];
            int parsedModeInt = 0;
            if (modeVar.isString())
            {
                const std::string ms = toLowerTrimmed(modeVar.toString().toStdString());
                if (ms == "inherit" || ms == "default" || ms == "global")
                {
                    if (isGlobalTarget)
                        return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Global meter mode cannot be 'inherit'");
                    parsedModeInt = -1;
                    inherited = true;
                }
                else if (const auto parsed = parseMeterMode(ms); parsed.has_value())
                {
                    parsedModeInt = static_cast<int>(*parsed);
                }
                else
                {
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Unknown meter mode");
                }
            }
            else if (modeVar.isInt() || modeVar.isInt64())
            {
                parsedModeInt = static_cast<int>(modeVar);
                const int minAllowed = isGlobalTarget ? kMinMeterModeInt : -1;
                if (parsedModeInt < minAllowed || parsedModeInt > kMaxMeterModeInt)
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Meter mode index out of range");
                inherited = (parsedModeInt < 0);
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'mode' expects a string or integer");
            }

            storedModeInt = parsedModeInt;
            writeNumericParam(paramId, static_cast<float>(parsedModeInt), activeClientId_, activeSequence_, -1.0f, &ackToken);
        }

        if (hasVuRef)
        {
            const auto idxOpt = engine_.getParamStore().findIndex("sys.meter.vu_ref");
            const auto descOpt = idxOpt.has_value() ? engine_.getParamStore().getDescriptor(*idxOpt) : std::nullopt;
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "sys.meter.vu_ref parameter not registered");

            float vuRef = -18.0f;
            ErrorCode errCode = ErrorCode::InvalidParameterType;
            juce::String errMsg;
            if (!parseEngineeringFloat(*descOpt, cmd.params["vuRefDbfs"], vuRef, errCode, errMsg))
                return DSDCPResponse::forCommandFail(cmd, errCode, errMsg);
            writeNumericParam("sys.meter.vu_ref", vuRef, activeClientId_, activeSequence_, -1.0f, &ackToken);
        }

        const MeterMode effectiveMode = (storedModeInt >= 0)
            ? static_cast<MeterMode>(std::clamp(storedModeInt, kMinMeterModeInt, kMaxMeterModeInt))
            : engine_.getGlobalMeterMode();

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("target", juce::String(targetKey));
        resObj->setProperty("mode", inherited ? juce::String("inherit") : juce::String(toString(effectiveMode)));
        resObj->setProperty("effectiveMode", juce::String(toString(effectiveMode)));
        resObj->setProperty("vuRefDbfs", engine_.getVuReferenceDb());
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())), ackToken);
    }

    DSDCPResponse CommandDispatcher::doMixMinusSet(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("ch"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: ch");

        int ch1 = 0;
        if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'ch' expects channel index or 'ch.N'");

        auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
        if (ch == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");

        const std::string base = "ch." + std::to_string(ch1) + ".";
        PresetDefinition batchDef;
        batchDef.id = "mixminus.set";
        batchDef.name = "mixminus.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;

        auto& store = engine_.getParamStore();
        auto addFloatEntry = [&](const std::string& pid, float v)
        {
            SnapshotEngine::appendEntryById(batchDef, store, pid, v, 0.0f);
        };

        auto queueBoolField = [&](const char* prop, const std::string& pid) -> std::optional<DSDCPResponse>
        {
            if (!cmd.params.hasProperty(prop))
                return std::nullopt;
            if (!cmd.params[prop].isBool())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType,
                    "Parameter '" + juce::String(prop) + "' expects a boolean");
            addFloatEntry(pid, static_cast<bool>(cmd.params[prop]) ? 1.0f : 0.0f);
            return std::nullopt;
        };

        if (auto err = queueBoolField("guest",        base + "guest"))                   return *err;
        if (auto err = queueBoolField("music",        base + "music"))                   return *err;
        if (auto err = queueBoolField("excludeMusic", base + "mix_minus.exclude_music")) return *err;
        if (auto err = queueBoolField("mute",         base + "mix_minus.mute"))          return *err;
        if (auto err = queueBoolField("talkback",     base + "mix_minus.talkback"))      return *err;

        if (cmd.params.hasProperty("level"))
        {
            const std::string pid = base + "mix_minus.level";
            const auto idxOpt = store.findIndex(pid);
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (descOpt.has_value())
            {
                float lvl = 0.0f;
                ErrorCode errCode = ErrorCode::InvalidParameterType;
                juce::String errMsg;
                if (!parseEngineeringFloat(*descOpt, cmd.params["level"], lvl, errCode, errMsg))
                    return DSDCPResponse::forCommandFail(cmd, errCode, errMsg);
                addFloatEntry(pid, lvl);
            }
        }

        if (cmd.params.hasProperty("sourceBus"))
        {
            if (!cmd.params["sourceBus"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'sourceBus' expects a string");
            const std::string sb = toLowerTrimmed(cmd.params["sourceBus"].toString().toStdString());
            int kind = 0, idx0 = 0, idx1 = 0;
            if (sb == "master" || sb == "master.1")
            {
                kind = 0;
                idx0 = 0;
            }
            else if (parseOneBasedTargetIndex(cmd.params["sourceBus"], "aux", idx1) && idx1 >= 1 && idx1 <= engine_.getBusBank().getNumAux())
            {
                kind = 1;
                idx0 = idx1 - 1;
            }
            else if (parseOneBasedTargetIndex(cmd.params["sourceBus"], "grp", idx1) && idx1 >= 1 && idx1 <= engine_.getBusBank().getNumGroups())
            {
                kind = 2;
                idx0 = idx1 - 1;
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Unknown mix-minus sourceBus (expected master, aux.N, or grp.N)");
            }
            addFloatEntry(base + "mix_minus.source_kind",  static_cast<float>(kind));
            addFloatEntry(base + "mix_minus.source_index", static_cast<float>(idx0));
        }

        if (cmd.params.hasProperty("output"))
        {
            const auto& ov = cmd.params["output"];
            int resolvedOutIdx0 = -1;
            if (ov.isInt() || ov.isInt64())
            {
                const int rawInt = static_cast<int>(ov);
                if (rawInt == -1 || rawInt == 0)
                    resolvedOutIdx0 = -1;
                else if (rawInt >= 1 && rawInt <= engine_.getOutputManager().getNumOutputs())
                    resolvedOutIdx0 = rawInt - 1;
                else
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Output index out of range");
            }
            else if (ov.isString())
            {
                const std::string os = toLowerTrimmed(ov.toString().toStdString());
                int out1 = 0;
                if (os.empty() || os == "none" || os == "off")
                {
                    resolvedOutIdx0 = -1;
                }
                else if (parseOneBasedTargetIndex(ov, "out", out1) && out1 >= 1 && out1 <= engine_.getOutputManager().getNumOutputs())
                {
                    resolvedOutIdx0 = out1 - 1;
                }
                else
                {
                    bool matched = false;
                    const auto& outMgr = engine_.getOutputManager();
                    for (int o = 0; o < outMgr.getNumOutputs(); ++o)
                    {
                        if (const auto* bus = outMgr.getOutput(o))
                        {
                            if (toLowerTrimmed(bus->getName()) == os || toLowerTrimmed(bus->getOutputDeviceName()) == os)
                            {
                                resolvedOutIdx0 = o;
                                matched = true;
                                break;
                            }
                        }
                    }
                    if (!matched)
                        return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown mix-minus return output");
                }
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'output' expects out.M, integer, or device/bus name");
            }
            addFloatEntry(base + "mix_minus.output", static_cast<float>(resolvedOutIdx0));
        }

        if (batchDef.entries.empty())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "No mix-minus parameters specified");

        return enqueueAtomicBatch(cmd, batchDef);
    }

    DSDCPResponse CommandDispatcher::doTalkbackSet(const DSDCPCommand& cmd)
    {
        const bool hasOnField = cmd.params.hasProperty("on");
        const bool hasEnabledField = cmd.params.hasProperty("enabled");
        const bool hasOn   = hasOnField || hasEnabledField;
        const bool hasDest = cmd.params.hasProperty("destination");
        const bool hasLat  = cmd.params.hasProperty("latch");
        const bool hasLvl  = cmd.params.hasProperty("levelDb");
        const bool hasMic  = cmd.params.hasProperty("micCh");
        if (!hasOn && !hasDest && !hasLat && !hasLvl && !hasMic)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing talkback parameters");

        auto& store = engine_.getParamStore();
        PresetDefinition batchDef;
        batchDef.id = "talkback.set";
        batchDef.name = "talkback.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;

        if (hasOn)
        {
            const auto& onVal = hasOnField ? cmd.params["on"] : cmd.params["enabled"];
            if (!onVal.isBool())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'on' expects a boolean");
            SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.on", static_cast<bool>(onVal) ? 1.0f : 0.0f, 0.0f);
        }
        if (hasLat)
        {
            if (!cmd.params["latch"].isBool())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'latch' expects a boolean");
            SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.momentary", static_cast<bool>(cmd.params["latch"]) ? 0.0f : 1.0f, 0.0f);
        }
        if (hasLvl)
        {
            const auto idxOpt = store.findIndex("sys.talkback.level");
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (descOpt.has_value())
            {
                float lvl = 0.0f;
                ErrorCode code = ErrorCode::InvalidParameterType;
                juce::String msg;
                if (!parseEngineeringFloat(*descOpt, cmd.params["levelDb"], lvl, code, msg))
                    return DSDCPResponse::forCommandFail(cmd, code, msg);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.level", lvl, 0.0f);
            }
        }
        if (hasMic)
        {
            int ch1 = 0;
            if (!parseOneBasedTargetIndex(cmd.params["micCh"], "ch", ch1) || ch1 < 1 || ch1 > engine_.getChannelManager().getNumChannels())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Talkback micCh out of range");
            SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.mic_ch", static_cast<float>(ch1 - 1), 0.0f);
        }
        if (hasDest)
        {
            if (!cmd.params["destination"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'destination' expects a string");
            const std::string dst = toLowerTrimmed(cmd.params["destination"].toString().toStdString());
            int idx1 = 0;
            if (dst == "none" || dst == "off")
            {
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_guests", 0.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_aux_mask", 0.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_record", 0.0f, 0.0f);
            }
            else if (dst == "guests" || dst == "guest")
            {
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_guests", 1.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.guest_ch", -1.0f, 0.0f);
            }
            else if (dst == "all")
            {
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_guests", 1.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.guest_ch", -1.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_aux_mask", 255.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_record", 1.0f, 0.0f);
            }
            else if (dst == "record" || dst == "rec")
            {
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_record", 1.0f, 0.0f);
            }
            else if (parseOneBasedTargetIndex(cmd.params["destination"], "guest", idx1)
                     || parseOneBasedTargetIndex(cmd.params["destination"], "ch", idx1))
            {
                if (idx1 < 1 || idx1 > engine_.getChannelManager().getNumChannels())
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Guest channel index out of range");
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_guests", 1.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.guest_ch", static_cast<float>(idx1 - 1), 0.0f);
            }
            else if (parseOneBasedTargetIndex(cmd.params["destination"], "aux", idx1))
            {
                if (idx1 < 1 || idx1 > engine_.getBusBank().getNumAux())
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Aux destination index out of range");
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_guests", 0.0f, 0.0f);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.talkback.to_aux_mask",
                                                static_cast<float>(1u << static_cast<unsigned>(idx1 - 1)), 0.0f);
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Unknown talkback destination");
            }
        }

        return enqueueAtomicBatch(cmd, batchDef);
    }

    DSDCPResponse CommandDispatcher::doMonitorSet(const DSDCPCommand& cmd)
    {
        auto& store = engine_.getParamStore();
        PresetDefinition batchDef;
        batchDef.id = "monitor.set";
        batchDef.name = "monitor.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;

        auto queueMonParam = [&](const char* key, const std::string& pid) -> std::optional<DSDCPResponse>
        {
            if (!cmd.params.hasProperty(key))
                return std::nullopt;
            const auto idxOpt = store.findIndex(pid);
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Monitor parameter missing");
            float parsed = 0.0f;
            ErrorCode code = ErrorCode::InvalidParameterType;
            juce::String msg;
            if (!parseEngineeringFloat(*descOpt, cmd.params[key], parsed, code, msg))
                return DSDCPResponse::forCommandFail(cmd, code, msg);
            SnapshotEngine::appendEntryById(batchDef, store, pid, parsed, 0.0f);
            return std::nullopt;
        };

        if (cmd.params.hasProperty("source"))
        {
            if (!cmd.params["source"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'source' expects a string");
            const std::string src = toLowerTrimmed(cmd.params["source"].toString().toStdString());
            int kind = 0, idx0 = 0, idx1 = 0;
            if (src == "master" || src == "master.1")
            {
                kind = 0;
            }
            else if (src == "ext" || src == "external")
            {
                kind = 3;
            }
            else if (parseOneBasedTargetIndex(cmd.params["source"], "mtx", idx1) && idx1 >= 1 && idx1 <= engine_.getBusBank().getNumMatrices())
            {
                kind = 1;
                idx0 = idx1 - 1;
            }
            else if (parseOneBasedTargetIndex(cmd.params["source"], "aux", idx1) && idx1 >= 1 && idx1 <= engine_.getBusBank().getNumAux())
            {
                kind = 2;
                idx0 = idx1 - 1;
            }
            else if (parseOneBasedTargetIndex(cmd.params["source"], "ext", idx1) && idx1 >= 1 && idx1 <= 16)
            {
                kind = 3;
                SnapshotEngine::appendEntryById(batchDef, store, "mon.ext_input", static_cast<float>(idx1 - 1), 0.0f);
            }
            else
            {
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Unknown monitor source");
            }
            SnapshotEngine::appendEntryById(batchDef, store, "mon.source_kind", static_cast<float>(kind), 0.0f);
            if (kind == 1 || kind == 2)
                SnapshotEngine::appendEntryById(batchDef, store, "mon.source_index", static_cast<float>(idx0), 0.0f);
        }

        if (auto e = queueMonParam("levelDb",          "mon.level"))            return *e;
        if (auto e = queueMonParam("dim",              "mon.dim"))              return *e;
        if (auto e = queueMonParam("dimDb",            "mon.dim_db"))           return *e;
        if (auto e = queueMonParam("mute",             "mon.mute"))             return *e;
        if (auto e = queueMonParam("mono",             "mon.mono"))             return *e;
        if (auto e = queueMonParam("phaseCheck",       "mon.phase_check"))      return *e;
        if (auto e = queueMonParam("pflLevelDb",       "mon.pfl_level"))        return *e;
        if (auto e = queueMonParam("pflDim",           "mon.pfl_dim"))          return *e;
        if (auto e = queueMonParam("limiterEnabled",   "mon.limiter.enabled"))  return *e;
        if (auto e = queueMonParam("limiterCeilingDb", "mon.limiter.ceiling"))  return *e;
        if (auto e = queueMonParam("sipAllowed",       "sys.solo.sip_allowed")) return *e;

        if (batchDef.entries.empty())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Provide at least one monitor field");

        return enqueueAtomicBatch(cmd, batchDef);
    }

    DSDCPResponse CommandDispatcher::doOscillatorSet(const DSDCPCommand& cmd)
    {
        auto& store = engine_.getParamStore();
        PresetDefinition batchDef;
        batchDef.id = "oscillator.set";
        batchDef.name = "oscillator.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;

        if (cmd.params.hasProperty("mode"))
        {
            if (!cmd.params["mode"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'mode' expects a string");
            const std::string m = toLowerTrimmed(cmd.params["mode"].toString().toStdString());
            int mInt = 0;
            if (m == "off") mInt = 0;
            else if (m == "sine") mInt = 1;
            else if (m == "pink" || m == "pink_noise") mInt = 2;
            else if (m == "slate") mInt = 3;
            else return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Unknown oscillator mode (expected off, sine, pink, slate)");
            SnapshotEngine::appendEntryById(batchDef, store, "sys.osc.mode", static_cast<float>(mInt), 0.0f);
        }
        if (cmd.params.hasProperty("slate"))
        {
            if (!cmd.params["slate"].isBool())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'slate' expects a boolean");
            SnapshotEngine::appendEntryById(batchDef, store, "sys.osc.mode", static_cast<bool>(cmd.params["slate"]) ? 3.0f : 0.0f, 0.0f);
        }
        if (cmd.params.hasProperty("dest"))
        {
            if (!cmd.params["dest"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'dest' expects a string");
            const std::string d = toLowerTrimmed(cmd.params["dest"].toString().toStdString());
            int dInt = 0;
            if (d == "monitor" || d == "mon") dInt = 0;
            else if (d == "master") dInt = 1;
            else if (d == "all") dInt = 2;
            else return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Unknown oscillator dest (expected monitor, master, all)");
            SnapshotEngine::appendEntryById(batchDef, store, "sys.osc.dest", static_cast<float>(dInt), 0.0f);
        }
        if (cmd.params.hasProperty("freqHz"))
        {
            const auto idxOpt = store.findIndex("sys.osc.freq");
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (descOpt.has_value())
            {
                float f = 1000.0f;
                ErrorCode code = ErrorCode::InvalidParameterType;
                juce::String msg;
                if (!parseEngineeringFloat(*descOpt, cmd.params["freqHz"], f, code, msg))
                    return DSDCPResponse::forCommandFail(cmd, code, msg);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.osc.freq", f, 0.0f);
            }
        }
        if (cmd.params.hasProperty("levelDb"))
        {
            const auto idxOpt = store.findIndex("sys.osc.level");
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (descOpt.has_value())
            {
                float lvl = -18.0f;
                ErrorCode code = ErrorCode::InvalidParameterType;
                juce::String msg;
                if (!parseEngineeringFloat(*descOpt, cmd.params["levelDb"], lvl, code, msg))
                    return DSDCPResponse::forCommandFail(cmd, code, msg);
                SnapshotEngine::appendEntryById(batchDef, store, "sys.osc.level", lvl, 0.0f);
            }
        }

        if (batchDef.entries.empty())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Provide at least one oscillator field");

        return enqueueAtomicBatch(cmd, batchDef);
    }

    DSDCPResponse CommandDispatcher::doLimiterSet(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("bus"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: bus");

        const auto pfxOpt = resolveBusParamPrefix(engine_, cmd.params["bus"]);
        if (!pfxOpt.has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown limiter bus");

        PresetDefinition batchDef;
        batchDef.id = "limiter.set";
        batchDef.name = "limiter.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;

        auto& store = engine_.getParamStore();
        auto addLimField = [&](const char* key, const std::string& suffix, const juce::var& v) -> std::optional<DSDCPResponse>
        {
            const std::string pid = *pfxOpt + "." + suffix;
            const auto idxOpt = store.findIndex(pid);
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Limiter parameter not supported for bus: " + juce::String(key));
            float parsed = 0.0f;
            ErrorCode code = ErrorCode::InvalidParameterType;
            juce::String msg;
            if (!parseEngineeringFloat(*descOpt, v, parsed, code, msg))
                return DSDCPResponse::forCommandFail(cmd, code, msg);
            SnapshotEngine::appendEntryById(batchDef, store, pid, parsed, 0.0f);
            return std::nullopt;
        };

        if (cmd.params.hasProperty("enabled"))
            if (auto err = addLimField("enabled", "limiter.enabled", cmd.params["enabled"])) return *err;
        if (cmd.params.hasProperty("ceiling"))
            if (auto err = addLimField("ceiling", "limiter.ceiling", cmd.params["ceiling"])) return *err;
        if (cmd.params.hasProperty("release"))
            if (auto err = addLimField("release", "limiter.release", cmd.params["release"])) return *err;

        if (batchDef.entries.empty())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Provide at least one of enabled, ceiling, or release");

        return enqueueAtomicBatch(cmd, batchDef);
    }

    DSDCPResponse CommandDispatcher::doDuckRuleSet(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("rule"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: rule");
        if (!cmd.params["rule"].isInt() && !cmd.params["rule"].isInt64())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'rule' must be an integer [1..4]");

        const int rule1 = static_cast<int>(cmd.params["rule"]);
        if (rule1 < 1 || rule1 > AutoDucker::kMaxRules)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Duck rule out of range [1..4]");

        const std::string pfx = "sys.duck." + std::to_string(rule1) + ".";
        PresetDefinition batchDef;
        batchDef.id = "duck.rule.set";
        batchDef.name = "duck.rule.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;
        auto& store = engine_.getParamStore();

        auto addDuckField = [&](const std::string& suffix, const juce::var& v) -> std::optional<DSDCPResponse>
        {
            const std::string pid = pfx + suffix;
            const auto idxOpt = store.findIndex(pid);
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Missing duck rule param");
            float parsed = 0.0f;
            ErrorCode code = ErrorCode::InvalidParameterType;
            juce::String msg;
            if (!parseEngineeringFloat(*descOpt, v, parsed, code, msg))
                return DSDCPResponse::forCommandFail(cmd, code, msg);
            SnapshotEngine::appendEntryById(batchDef, store, pid, parsed, 0.0f);
            return std::nullopt;
        };

        if (cmd.params.hasProperty("enabled"))     if (auto e = addDuckField("enabled", cmd.params["enabled"])) return *e;
        if (cmd.params.hasProperty("trigger"))
        {
            const auto& tv = cmd.params["trigger"];
            if (tv.isString())
            {
                const std::string raw = toLowerTrimmed(tv.toString().toStdString());
                int resolved0 = -1;
                int ch1 = 0;
                if (parseOneBasedTargetIndex(tv, "ch", ch1) && ch1 >= 1 && ch1 <= engine_.getChannelManager().getNumChannels())
                    resolved0 = ch1 - 1;
                else
                {
                    const int numCh = engine_.getChannelManager().getNumChannels();
                    for (int c = 0; c < numCh; ++c)
                    {
                        if (const auto* ch = engine_.getChannelManager().getChannel(c))
                        {
                            if (toLowerTrimmed(ch->getName()) == raw)
                            {
                                resolved0 = c;
                                break;
                            }
                        }
                    }
                }
                if (resolved0 < 0)
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown trigger channel name: " + tv.toString());
                if (auto e = addDuckField("trigger", juce::var(resolved0))) return *e;
            }
            else if (auto e = addDuckField("trigger", tv)) return *e;
        }
        if (cmd.params.hasProperty("useVad"))
            if (auto e = addDuckField("use_vad", cmd.params["useVad"])) return *e;
        if (cmd.params.hasProperty("triggerMode"))
        {
            if (!cmd.params["triggerMode"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'triggerMode' expects 'vad' or 'level'");
            const std::string tm = toLowerTrimmed(cmd.params["triggerMode"].toString().toStdString());
            if (tm != "vad" && tm != "level")
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Parameter 'triggerMode' must be 'vad' or 'level'");
            if (auto e = addDuckField("use_vad", juce::var(tm == "vad"))) return *e;
        }
        if (cmd.params.hasProperty("targetMask"))  if (auto e = addDuckField("target_mask", cmd.params["targetMask"])) return *e;
        if (cmd.params.hasProperty("targets") && cmd.params["targets"].isArray() && cmd.params["targets"].getArray() != nullptr)
        {
            juce::int64 mask = 0;
            const int numCh = engine_.getChannelManager().getNumChannels();
            for (const auto& t : *cmd.params["targets"].getArray())
            {
                if (t.isString())
                {
                    const std::string raw = toLowerTrimmed(t.toString().toStdString());
                    int matched1 = 0;
                    int ch1 = 0;
                    if (parseOneBasedTargetIndex(t, "ch", ch1) && ch1 >= 1 && ch1 <= std::min(16, numCh))
                        matched1 = ch1;
                    else
                    {
                        for (int c = 0; c < std::min(16, numCh); ++c)
                        {
                            if (const auto* ch = engine_.getChannelManager().getChannel(c))
                            {
                                if (toLowerTrimmed(ch->getName()) == raw)
                                {
                                    matched1 = c + 1;
                                    break;
                                }
                            }
                        }
                    }
                    if (matched1 <= 0)
                        return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Unknown target channel name: " + t.toString());
                    mask |= (1ll << (matched1 - 1));
                }
                else
                {
                    const int c1 = static_cast<int>(t);
                    if (c1 < 1 || c1 > 16)
                        return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Target channel index out of range [1..16]");
                    mask |= (1ll << (c1 - 1));
                }
            }
            if (auto e = addDuckField("target_mask", juce::var(mask))) return *e;
        }
        if (cmd.params.hasProperty("thresholdDb")) if (auto e = addDuckField("threshold", cmd.params["thresholdDb"])) return *e;
        if (cmd.params.hasProperty("depthDb"))     if (auto e = addDuckField("depth", cmd.params["depthDb"])) return *e;
        if (cmd.params.hasProperty("attackMs"))    if (auto e = addDuckField("attack", cmd.params["attackMs"])) return *e;
        if (cmd.params.hasProperty("holdMs"))      if (auto e = addDuckField("hold", cmd.params["holdMs"])) return *e;
        if (cmd.params.hasProperty("releaseMs"))   if (auto e = addDuckField("release", cmd.params["releaseMs"])) return *e;

        if (batchDef.entries.empty())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Provide at least one duck rule field");

        return enqueueAtomicBatch(cmd, batchDef);
    }

    namespace
    {
        std::optional<int> resolveDelayMatrixIndex(const AudioEngine& engine, const juce::var& params)
        {
            if (!params.hasProperty("bus"))
                return 0; // Default: Stream / Matrix 1 (SPEC_BROADCAST 7)
            const auto& bv = params["bus"];
            if (bv.isInt() || bv.isInt64())
            {
                const int idx1 = static_cast<int>(bv);
                if (idx1 >= 1 && idx1 <= engine.getBusBank().getNumMatrices())
                    return idx1 - 1;
                return std::nullopt;
            }
            if (!bv.isString())
                return std::nullopt;

            const std::string s = toLowerTrimmed(bv.toString().toStdString());
            if (s == "stream" || s == "mtx.1")
                return 0;
            int idx1 = 0;
            if (parseOneBasedTargetIndex(bv, "mtx", idx1) && idx1 >= 1 && idx1 <= engine.getBusBank().getNumMatrices())
                return idx1 - 1;
            return std::nullopt;
        }

        juce::var makeDelayStatusVar(const MixBusNode& mtx, int idx0)
        {
            const auto& dl = mtx.getBroadcastDelay();
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty("bus", juce::String("mtx.") + juce::String(idx0 + 1));
            obj->setProperty("name", juce::String(mtx.getName()));
            obj->setProperty("targetSec", dl.getTargetSeconds());
            obj->setProperty("currentSec", dl.getCurrentDelaySeconds());
            obj->setProperty("dumpSec", dl.getDefaultDumpSeconds());
            obj->setProperty("catchingUp", dl.isCatchingUp());
            return juce::var(obj.release());
        }
    } // namespace

    DSDCPResponse CommandDispatcher::doDelaySet(const DSDCPCommand& cmd)
    {
        const auto mtxOpt = resolveDelayMatrixIndex(engine_, cmd.params);
        if (!mtxOpt.has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Broadcast delay applies only to Matrix buses (stream, mtx.1..mtx.8)");

        auto* mtx = engine_.getBusBank().getMatrix(*mtxOpt);
        if (mtx == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Matrix bus not available");

        const bool hasSec  = cmd.params.hasProperty("seconds");
        const bool hasDump = cmd.params.hasProperty("dumpSeconds");
        if (!hasSec && !hasDump)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required delay field: seconds or dumpSeconds");

        auto& store = engine_.getParamStore();
        PresetDefinition batchDef;
        batchDef.id = "delay.set";
        batchDef.name = "delay.set";
        batchDef.fadeMs = 0.0;
        batchDef.ignoreRecallSafe = true;

        const std::string base = "mtx." + std::to_string(*mtxOpt + 1) + ".delay.";
        float nextTarget = mtx->getBroadcastDelay().getTargetSeconds();
        float nextDump = mtx->getBroadcastDelay().getDefaultDumpSeconds();

        if (hasSec)
        {
            const auto idxOpt = store.findIndex(base + "target_sec");
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Delay target parameter missing");
            ErrorCode code = ErrorCode::InvalidParameterType;
            juce::String msg;
            if (!parseEngineeringFloat(*descOpt, cmd.params["seconds"], nextTarget, code, msg))
                return DSDCPResponse::forCommandFail(cmd, code, msg);
            SnapshotEngine::appendEntryById(batchDef, store, base + "target_sec", nextTarget, 0.0f);
        }

        if (hasDump)
        {
            const auto idxOpt = store.findIndex(base + "dump_sec");
            const auto descOpt = idxOpt.has_value() ? store.getDescriptor(*idxOpt) : std::nullopt;
            if (!descOpt.has_value())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Delay dump parameter missing");
            ErrorCode code = ErrorCode::InvalidParameterType;
            juce::String msg;
            if (!parseEngineeringFloat(*descOpt, cmd.params["dumpSeconds"], nextDump, code, msg))
                return DSDCPResponse::forCommandFail(cmd, code, msg);
            SnapshotEngine::appendEntryById(batchDef, store, base + "dump_sec", nextDump, 0.0f);
        }

        auto resp = enqueueAtomicBatch(cmd, batchDef);
        if (resp.success)
        {
            auto resObj = std::make_unique<juce::DynamicObject>();
            resObj->setProperty("bus", juce::String("mtx.") + juce::String(*mtxOpt + 1));
            resObj->setProperty("targetSec", nextTarget);
            resObj->setProperty("currentSec", engine_.isAudioCallbackActive() ? mtx->getBroadcastDelay().getCurrentDelaySeconds() : nextTarget);
            resObj->setProperty("dumpSec", nextDump);
            resObj->setProperty("catchingUp", mtx->getBroadcastDelay().isCatchingUp());
            resp.data = juce::var(resObj.release());
        }
        return resp;
    }

    DSDCPResponse CommandDispatcher::doDelayDump(const DSDCPCommand& cmd)
    {
        const auto mtxOpt = resolveDelayMatrixIndex(engine_, cmd.params);
        if (!mtxOpt.has_value())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Broadcast delay applies only to Matrix buses (stream, mtx.1..mtx.8)");

        auto* mtx = engine_.getBusBank().getMatrix(*mtxOpt);
        if (mtx == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Matrix bus not available");

        float dumpSec = -1.0f;
        if (cmd.params.hasProperty("seconds"))
        {
            const auto& v = cmd.params["seconds"];
            if (!v.isDouble() && !v.isInt() && !v.isInt64())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'seconds' must be numeric");
            const double d = static_cast<double>(v);
            if (!std::isfinite(d) || d < BroadcastDelay::kMinDumpSeconds || d > BroadcastDelay::kMaxDelaySeconds)
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Dump seconds out of range [0.5, 30.0]");
            dumpSec = static_cast<float>(d);
        }

        mtx->getBroadcastDelay().triggerDump(dumpSec);
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, makeDelayStatusVar(*mtx, *mtxOpt)));
    }

    namespace
    {
        bool parseRecordTrackString(const std::string& raw, const AudioEngine& engine, RecordTrackSpec& out)
        {
            const std::string s = toLowerTrimmed(raw);
            if (s == "master" || s == "pgm")
            {
                out = RecordTrackSpec{ RecordTrackSourceKind::Master, 0, "PGM Master" };
                return true;
            }
            if (s.rfind("ch.", 0) == 0)
            {
                int ch1 = 0;
                const bool postGain = (s.find("post_gain") != std::string::npos || s.find("postgain") != std::string::npos);
                const size_t dot2 = s.find('.', 3);
                const std::string numPart = (dot2 == std::string::npos) ? s.substr(3) : s.substr(3, dot2 - 3);
                try
                {
                    ch1 = std::stoi(numPart);
                }
                catch (...) { return false; }
                if (ch1 < 1 || ch1 > engine.getChannelManager().getNumChannels())
                    return false;
                out.kind = postGain ? RecordTrackSourceKind::ChannelPostGain : RecordTrackSourceKind::ChannelPostFader;
                out.index0 = ch1 - 1;
                out.label = "CH " + std::to_string(ch1) + (postGain ? " Post-Gain" : " Post-Fader");
                return true;
            }
            auto tryBus = [&](const char* pfx, RecordTrackSourceKind kind, int maxCount, const char* labelPfx) -> bool
            {
                const std::string p(pfx);
                if (s.rfind(p, 0) != 0)
                    return false;
                int idx1 = 0;
                try { idx1 = std::stoi(s.substr(p.size())); } catch (...) { return false; }
                if (idx1 < 1 || idx1 > maxCount)
                    return false;
                out.kind = kind;
                out.index0 = idx1 - 1;
                out.label = std::string(labelPfx) + " " + std::to_string(idx1);
                return true;
            };
            if (tryBus("mtx.", RecordTrackSourceKind::Matrix, engine.getBusBank().getNumMatrices(), "Matrix")) return true;
            if (tryBus("aux.", RecordTrackSourceKind::Aux, engine.getBusBank().getNumAux(), "Aux")) return true;
            if (tryBus("grp.", RecordTrackSourceKind::Group, engine.getBusBank().getNumGroups(), "Group")) return true;
            if (tryBus("out.", RecordTrackSourceKind::Output, engine.getOutputManager().getNumOutputs(), "Out")) return true;
            return false;
        }

        juce::var makeRecordingStatusVar(const RecordingStatusSnapshot& st)
        {
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty("recording", st.recording);
            obj->setProperty("replayEnabled", st.replayEnabled);
            obj->setProperty("replaySeconds", st.replaySeconds);
            obj->setProperty("replayBufferedFrames", static_cast<juce::int64>(st.replayBufferedFrames));
            obj->setProperty("diskSlowAlarm", st.diskSlowAlarm);
            obj->setProperty("format", juce::String(toString(st.format)));
            obj->setProperty("framesWritten", static_cast<juce::int64>(st.framesWritten));
            obj->setProperty("ringOverruns", static_cast<juce::int64>(st.ringOverruns));
            obj->setProperty("isRf64", st.isRf64);
            obj->setProperty("channelCount", st.channelCount);
            obj->setProperty("wavPath", juce::String(st.wavPath));
            obj->setProperty("csvPath", juce::String(st.csvPath));
            obj->setProperty("markerCount", static_cast<int>(st.markers.size()));
            if (!st.markers.empty())
            {
                const auto& m = st.markers.back();
                auto mo = std::make_unique<juce::DynamicObject>();
                mo->setProperty("sampleOffset", static_cast<juce::int64>(m.sampleOffset));
                mo->setProperty("timecode", juce::String(m.timestampStr));
                mo->setProperty("label", juce::String(m.label));
                mo->setProperty("source", juce::String(m.source));
                obj->setProperty("lastMarker", juce::var(mo.release()));
            }
            return juce::var(obj.release());
        }
    } // namespace

    DSDCPResponse CommandDispatcher::doRecStart(const DSDCPCommand& cmd)
    {
        auto& rec = engine_.getRecorder();
        RecordSampleFormat fmt = rec.getSampleFormat();
        if (cmd.params.hasProperty("format"))
        {
            if (!cmd.params["format"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'format' expects a string");
            const std::string f = toLowerTrimmed(cmd.params["format"].toString().toStdString());
            if (f == "pcm24" || f == "24" || f == "int24")
                fmt = RecordSampleFormat::Pcm24;
            else if (f == "float32" || f == "32" || f == "f32")
                fmt = RecordSampleFormat::Float32;
            else
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Unknown recording format (expected float32 or pcm24)");
            rec.setSampleFormat(fmt);
        }

        if (cmd.params.hasProperty("tracks"))
        {
            if (!cmd.params["tracks"].isArray() || cmd.params["tracks"].getArray() == nullptr)
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'tracks' expects an array of strings");
            std::vector<RecordTrackSpec> tracks;
            for (const auto& item : *cmd.params["tracks"].getArray())
            {
                RecordTrackSpec spec;
                if (!item.isString() || !parseRecordTrackString(item.toString().toStdString(), engine_, spec))
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Invalid recording track descriptor");
                tracks.push_back(std::move(spec));
            }
            rec.setTracks(std::move(tracks));
        }

        if (cmd.params.hasProperty("replayEnabled"))
        {
            if (!cmd.params["replayEnabled"].isBool())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'replayEnabled' expects a boolean");
            const bool en = static_cast<bool>(cmd.params["replayEnabled"]);
            int rSec = rec.getStatusSnapshot().replaySeconds;
            if (cmd.params.hasProperty("replaySeconds"))
            {
                if (!cmd.params["replaySeconds"].isInt() && !cmd.params["replaySeconds"].isInt64() && !cmd.params["replaySeconds"].isDouble())
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'replaySeconds' must be numeric");
                rSec = static_cast<int>(std::llround(static_cast<double>(cmd.params["replaySeconds"])));
                if (rSec < MultitrackRecorder::kMinReplaySeconds || rSec > MultitrackRecorder::kMaxReplaySeconds)
                    return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "replaySeconds must be in [30, 600]");
            }
            rec.setReplayBufferEnabled(en, rSec);
        }

        juce::File targetFile;
        if (cmd.params.hasProperty("path"))
        {
            if (!cmd.params["path"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'path' expects a string");
            const juce::String p = cmd.params["path"].toString().trim();
            if (p.isNotEmpty())
                targetFile = juce::File(p);
        }

        if (cmd.params.hasProperty("saveReplay") && static_cast<bool>(cmd.params["saveReplay"]))
        {
            if (!rec.saveReplayBuffer(targetFile, fmt))
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::CommandFailed, "Replay buffer is not active or failed to save");
            return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, makeRecordingStatusVar(rec.getStatusSnapshot())));
        }

        if (!rec.startRecording(targetFile, fmt))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::CommandFailed, "Failed to start recording");

        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, makeRecordingStatusVar(rec.getStatusSnapshot())));
    }

    DSDCPResponse CommandDispatcher::doRecStop(const DSDCPCommand& cmd)
    {
        auto& rec = engine_.getRecorder();
        rec.stopRecording();
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, makeRecordingStatusVar(rec.getStatusSnapshot())));
    }

    DSDCPResponse CommandDispatcher::doRecMarker(const DSDCPCommand& cmd)
    {
        std::string label;
        if (cmd.params.hasProperty("label"))
        {
            if (!cmd.params["label"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'label' expects a string");
            label = cmd.params["label"].toString().toStdString();
        }
        std::string src = "remote";
        if (cmd.params.hasProperty("source") && cmd.params["source"].isString())
            src = cmd.params["source"].toString().toStdString();

        const auto marker = engine_.getRecorder().addMarker(label, src);
        const auto st = engine_.getRecorder().getStatusSnapshot();
        auto resObj = makeRecordingStatusVar(st);
        if (auto* obj = resObj.getDynamicObject())
        {
            obj->setProperty("sampleOffset", static_cast<juce::int64>(marker.sampleOffset));
            obj->setProperty("timecode", juce::String(marker.timestampStr));
            obj->setProperty("label", juce::String(marker.label));
            obj->setProperty("source", juce::String(marker.source));
        }
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, resObj));
    }

    DSDCPResponse CommandDispatcher::doSystemInfo(const DSDCPCommand& cmd)
    {
        engine_.getSnapshotEngine().drainEventsNonRt();
        const auto& stats = engine_.getPerformanceStats();
        const auto recallStats = engine_.getSnapshotEngine().getRecallLatencySummary();
        const auto commandStats = engine_.getSnapshotEngine().getCommandLatencySummary();
        const double sr = engine_.getCurrentSampleRate();
        const auto latencySummary = engine_.getConsoleLatencySummary();

        auto busesObj = std::make_unique<juce::DynamicObject>();
        busesObj->setProperty("channels", engine_.getChannelManager().getNumChannels());
        busesObj->setProperty("outputs", engine_.getOutputManager().getNumOutputs());
        busesObj->setProperty("groups", engine_.getBusBank().getNumGroups());
        busesObj->setProperty("aux", engine_.getBusBank().getNumAux());
        busesObj->setProperty("vcas", engine_.getBusBank().getNumVcas());
        busesObj->setProperty("masters", engine_.getBusBank().getNumMasters());
        busesObj->setProperty("matrices", engine_.getBusBank().getNumMatrices());
        busesObj->setProperty("monitors", engine_.getBusBank().getNumMonitors());

        auto infoObj = std::make_unique<juce::DynamicObject>();
        infoObj->setProperty("version", "2.0.0");
        infoObj->setProperty("sampleRate", sr);
        infoObj->setProperty("blockSize", engine_.getCurrentBlockSize());
        infoObj->setProperty("dspLoadPercent", static_cast<double>(stats.currentLoadPercent.load(std::memory_order_relaxed)));
        infoObj->setProperty("xrunCount", static_cast<juce::int64>(stats.deadlineMissCount.load(std::memory_order_relaxed)));
        infoObj->setProperty("pdcEnabled", engine_.isPluginDelayCompensationEnabled());
        infoObj->setProperty("processedSamples", static_cast<juce::int64>(engine_.getProcessedSampleCount()));
        infoObj->setProperty("latency", serialiseLatencyReportVar(latencySummary));
        infoObj->setProperty("buses", juce::var(busesObj.release()));
        juce::Array<juce::var> delayArr;
        for (int m = 0; m < engine_.getBusBank().getNumMatrices(); ++m)
        {
            if (const auto* mtx = engine_.getBusBank().getMatrix(m))
                delayArr.add(makeDelayStatusVar(*mtx, m));
        }
        infoObj->setProperty("broadcastDelay", juce::var(delayArr));

        juce::Array<juce::var> activeAlarmsArr;
        for (const auto& id : AlarmMonitor::maskToIds(engine_.getAlarmMonitor().getActiveMask()))
            activeAlarmsArr.add(juce::String(id));
        infoObj->setProperty("activeAlarms", activeAlarmsArr);
        infoObj->setProperty("alarmBeepEnabled", engine_.getAlarmMonitor().isMonitorBeepEnabled());

        juce::Array<juce::var> alarmLogArr;
        for (const auto& ev : engine_.getAlarmMonitor().getEventLog())
        {
            auto eObj = std::make_unique<juce::DynamicObject>();
            eObj->setProperty("kind", juce::String(alarmKindId(ev.kind)));
            eObj->setProperty("label", juce::String(alarmKindLabel(ev.kind)));
            eObj->setProperty("active", ev.active);
            eObj->setProperty("message", juce::String(ev.message));
            eObj->setProperty("timestampMs", static_cast<juce::int64>(ev.timestampMs));
            alarmLogArr.add(juce::var(eObj.release()));
        }
        infoObj->setProperty("alarmLog", alarmLogArr);
        infoObj->setProperty("recording", makeRecordingStatusVar(engine_.getRecorder().getStatusSnapshot()));
        infoObj->setProperty("ducking", serializeDuckingStatusVar(engine_));

        const auto undoSt = engine_.getUndoManager().getStatus();
        infoObj->setProperty("surfaceLocked", engine_.isSurfaceLocked());
        infoObj->setProperty("liveState", engine_.isLiveState());
        infoObj->setProperty("canUndo", undoSt.canUndo);
        infoObj->setProperty("canRedo", undoSt.canRedo);
        infoObj->setProperty("undoCount", undoSt.undoCount);
        infoObj->setProperty("redoCount", undoSt.redoCount);
        infoObj->setProperty("undoLabel", juce::String(undoSt.undoLabel));
        infoObj->setProperty("redoLabel", juce::String(undoSt.redoLabel));

        infoObj->setProperty("recallHistogram", serialiseLatencyHistogramVar(recallStats));
        infoObj->setProperty("commandHistogram", serialiseLatencyHistogramVar(commandStats));

        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(infoObj.release())));
    }

    bool CommandDispatcher::isAllowedWhenSurfaceLocked(const DSDCPCommand& cmd) const
    {
        if (!engine_.isSurfaceLocked())
            return true;

        auto isAllowedLockParamId = [](const std::string& pid) -> bool
        {
            if (pid == "sys.surface.locked" || pid == "sys.talkback.on")
                return true;
            return pid.size() >= 5 && pid.compare(pid.size() - 5, 5, ".mute") == 0;
        };

        switch (cmd.method)
        {
            case CommandMethod::SurfaceLock:
            case CommandMethod::PresetList:
            case CommandMethod::PresetRecall:
            case CommandMethod::ChannelMute:
            case CommandMethod::OutputMute:
            case CommandMethod::TalkbackSet:
            case CommandMethod::DelayDump:
            case CommandMethod::SyncRequest:
            case CommandMethod::SystemInfo:
            case CommandMethod::ParamGet:
            case CommandMethod::SourceList:
            case CommandMethod::PluginList:
                return true;

            case CommandMethod::ParamSet:
                return cmd.params.hasProperty("id") && cmd.params["id"].isString()
                    && isAllowedLockParamId(cmd.params["id"].toString().toStdString());

            case CommandMethod::ParamSetMany:
            {
                const auto itemsVar = cmd.params.hasProperty("items") ? cmd.params["items"] : cmd.params["params"];
                if (!itemsVar.isArray() || itemsVar.getArray() == nullptr || itemsVar.getArray()->isEmpty())
                    return false;
                for (const auto& item : *itemsVar.getArray())
                {
                    if (!item.isObject() || !item.hasProperty("id") || !item["id"].isString())
                        return false;
                    if (!isAllowedLockParamId(item["id"].toString().toStdString()))
                        return false;
                }
                return true;
            }

            default:
                return false;
        }
    }

    DSDCPResponse CommandDispatcher::doSurfaceLock(const DSDCPCommand& cmd)
    {
        if (!cmd.params.hasProperty("locked"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required boolean parameter: locked");
        if (!cmd.params["locked"].isBool())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'locked' expects a boolean");

        const bool locked = static_cast<bool>(cmd.params["locked"]);
        engine_.getParamStore().setBoolById("sys.surface.locked", locked, ParamWriteSource::Network, activeSequence_);

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("locked", engine_.isSurfaceLocked());
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doHistoryUndo(const DSDCPCommand& cmd)
    {
        std::string label;
        const bool applied = engine_.undo(label);
        const auto st = engine_.getUndoManager().getStatus();
        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("applied", applied);
        resObj->setProperty("label", juce::String(label));
        resObj->setProperty("canUndo", st.canUndo);
        resObj->setProperty("canRedo", st.canRedo);
        resObj->setProperty("undoCount", st.undoCount);
        resObj->setProperty("redoCount", st.redoCount);
        resObj->setProperty("undoLabel", juce::String(st.undoLabel));
        resObj->setProperty("redoLabel", juce::String(st.redoLabel));
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doHistoryRedo(const DSDCPCommand& cmd)
    {
        std::string label;
        const bool applied = engine_.redo(label);
        const auto st = engine_.getUndoManager().getStatus();
        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("applied", applied);
        resObj->setProperty("label", juce::String(label));
        resObj->setProperty("canUndo", st.canUndo);
        resObj->setProperty("canRedo", st.canRedo);
        resObj->setProperty("undoCount", st.undoCount);
        resObj->setProperty("redoCount", st.redoCount);
        resObj->setProperty("undoLabel", juce::String(st.undoLabel));
        resObj->setProperty("redoLabel", juce::String(st.redoLabel));
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doChannelAb(const DSDCPCommand& cmd)
    {
        int ch1 = 0;
        if (!cmd.params.hasProperty("ch"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: ch");
        if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'ch' expects a 1-based channel integer or 'ch.N'");
        if (ch1 < 1 || ch1 > engine_.getChannelManager().getNumChannels())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");

        auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
        if (ch == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Channel not found");

        std::optional<bool> setB;
        if (cmd.params.hasProperty("bank"))
        {
            if (!cmd.params["bank"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'bank' expects 'a', 'b', or 'toggle'");
            const std::string b = toLowerTrimmed(cmd.params["bank"].toString().toStdString());
            if (b == "a") setB = false;
            else if (b == "b") setB = true;
            else if (b == "toggle") setB = std::nullopt;
            else return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Parameter 'bank' must be 'a', 'b', or 'toggle'");
        }

        if (!ch->toggleProcessingAb(setB))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::CommandFailed, "Failed to switch channel A/B bank");

        syncParamStoreFromEngine(engine_.getParamStore(), engine_);

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("ch", ch1);
        resObj->setProperty("bank", juce::String(ch->isProcessingBankB() ? "b" : "a"));
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doPluginAb(const DSDCPCommand& cmd)
    {
        int ch1 = 0;
        if (!cmd.params.hasProperty("ch"))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required parameter: ch");
        if (!parseOneBasedTargetIndex(cmd.params["ch"], "ch", ch1))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'ch' expects a 1-based channel integer or 'ch.N'");
        if (ch1 < 1 || ch1 > engine_.getChannelManager().getNumChannels())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Channel index out of range");

        if (!cmd.params.hasProperty("slot") || (!cmd.params["slot"].isInt() && !cmd.params["slot"].isInt64()))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::MissingParameter, "Missing required 1-based integer parameter: slot");
        const int slot1 = static_cast<int>(cmd.params["slot"]);

        auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
        if (ch == nullptr)
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Channel not found");

        auto& rack = ch->getPluginRack();
        if (slot1 < 1 || slot1 > rack.getNumPlugins())
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Plugin slot not found");

        std::optional<bool> setB;
        if (cmd.params.hasProperty("bank"))
        {
            if (!cmd.params["bank"].isString())
                return DSDCPResponse::forCommandFail(cmd, ErrorCode::InvalidParameterType, "Parameter 'bank' expects 'a', 'b', or 'toggle'");
            const std::string b = toLowerTrimmed(cmd.params["bank"].toString().toStdString());
            if (b == "a") setB = false;
            else if (b == "b") setB = true;
            else if (b == "toggle") setB = std::nullopt;
            else return DSDCPResponse::forCommandFail(cmd, ErrorCode::ParameterOutOfRange, "Parameter 'bank' must be 'a', 'b', or 'toggle'");
        }

        if (!rack.togglePluginAb(slot1 - 1, setB))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::NotFound, "Plugin slot could not toggle A/B");

        auto resObj = std::make_unique<juce::DynamicObject>();
        resObj->setProperty("ch", ch1);
        resObj->setProperty("slot", slot1);
        resObj->setProperty("bank", juce::String(rack.isPluginSlotB(slot1 - 1) ? "b" : "a"));
        return finalizeResponse(cmd, DSDCPResponse::forCommandOk(cmd, juce::var(resObj.release())));
    }

    DSDCPResponse CommandDispatcher::doNotImplemented(const DSDCPCommand& cmd, const char* owningTask)
    {
        return DSDCPResponse::forCommandFail(
            cmd,
            ErrorCode::NotImplemented,
            toString(cmd.method) + " is not implemented yet (owning task: " + juce::String(owningTask) + ")");
    }

} // namespace dsd::control

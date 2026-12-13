#include "Params/EngineParamRegistry.h"
#include "Audio/AudioEngine.h"
#include "Audio/AudioTypes.h"
#include "Channel/AudioChannel.h"
#include "Output/OutputBus.h"
#include "Plugin/BuiltInPlugins.h"
#include "Routing/AutoDucker.h"
#include "Routing/RoutingEngine.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace dsd
{
    namespace
    {
        // Stateless target appliers for wait-free atomic / lock-free updates from ParamStore.
        void applyChGain(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setGainDb(v); }
        void applyChGainRamp(void* p, float v, float ms, bool dbDom) noexcept { static_cast<AudioChannel*>(p)->setGainDbWithRamp(v, ms, dbDom); }
        void applyChFader(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setFaderDb(v); }
        void applyChFaderRamp(void* p, float v, float ms, bool dbDom) noexcept { static_cast<AudioChannel*>(p)->setFaderDbWithRamp(v, ms, dbDom); }
        void applyChPan(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPan(v); }
        void applyChMute(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setMute(v >= 0.5f); }
        void applyChSolo(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setSolo(v >= 0.5f); }
        void applyChPfl(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPfl(v >= 0.5f); }
        void applyChDm(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setDirectMonitor(v >= 0.5f); }
        void applyChOn(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setDisableOutput(v < 0.5f); }
        void applyChPhase(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPhaseInvert(v >= 0.5f); }
        void applyChMono(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setForceMono(v >= 0.5f); }
        void applyChHpf(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setHpfEnabled(v >= 0.5f); }
        void applyChHpfFreq(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setHpfFrequencyHz(v); }
        void applyChHpfSlope(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setHpfSlopeDbPerOct(static_cast<int>(std::llround(v))); }
        void applyChDelay(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setDelayMs(v); }
        void applyChPad(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPadEnabled(v >= 0.5f); }
        void applyChLoudnessEn(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setLoudnessEnabled(v >= 0.5f); }
        void applyChLoudnessTarget(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setLoudnessTargetLufs(v); }
        void applyChName(void* p, const std::string& v) { static_cast<AudioChannel*>(p)->setName(v); }

        void applyOutFader(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setFaderDb(v); }
        void applyOutFaderRamp(void* p, float v, float ms, bool dbDom) noexcept { static_cast<OutputBus*>(p)->setFaderDbWithRamp(v, ms, dbDom); }
        void applyOutMute(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setMute(v >= 0.5f); }
        void applyOutMonitor(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setMonitor(v >= 0.5f); }
        void applyOutLimiterEn(void* p, float v) noexcept { static_cast<OutputBus*>(p)->getLimiter().setEnabled(v >= 0.5f); }
        void applyOutLimiterCeil(void* p, float v) noexcept { static_cast<OutputBus*>(p)->getLimiter().setCeilingDb(v); }
        void applyOutLimiterRel(void* p, float v) noexcept { static_cast<OutputBus*>(p)->getLimiter().setReleaseMs(v); }
        void applyOutLoudTarget(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setLoudnessTargetLufs(v); }
        void applyOutName(void* p, const std::string& v) { static_cast<OutputBus*>(p)->setName(v); }

        void applyRouteEn(void* p, float v) noexcept { if (p) static_cast<RouteMatrixCell*>(p)->enabled.store(v >= 0.5f, std::memory_order_relaxed); }
        void applyRouteGain(void* p, float v) noexcept { if (p) static_cast<RouteMatrixCell*>(p)->sendGainDb.store(v, std::memory_order_relaxed); }
        void applyRoutePre(void* p, float v) noexcept { if (p) static_cast<RouteMatrixCell*>(p)->preFader.store(v >= 0.5f, std::memory_order_relaxed); }
        void applyRoutePan(void* p, float v) noexcept { if (p) static_cast<RouteMatrixCell*>(p)->sendPan.store(v, std::memory_order_relaxed); }

        void applyBusFader(void* p, float v) noexcept { if (p) static_cast<MixBusNode*>(p)->setFaderDb(v); }
        void applyBusFaderRamp(void* p, float v, float ms, bool dbDom) noexcept { if (p) static_cast<MixBusNode*>(p)->setFaderDbWithRamp(v, ms, dbDom); }
        void applyBusMute(void* p, float v) noexcept { if (p) static_cast<MixBusNode*>(p)->setMute(v >= 0.5f); }
        void applyBusLimiterEn(void* p, float v) noexcept { if (p) static_cast<MixBusNode*>(p)->getLimiter().setEnabled(v >= 0.5f); }
        void applyBusLimiterCeil(void* p, float v) noexcept { if (p) static_cast<MixBusNode*>(p)->getLimiter().setCeilingDb(v); }
        void applyBusLimiterRel(void* p, float v) noexcept { if (p) static_cast<MixBusNode*>(p)->getLimiter().setReleaseMs(v); }
        void applyBusLoudTarget(void* p, float v) noexcept { if (p) static_cast<MixBusNode*>(p)->setLoudnessTargetLufs(v); }
        void applyBusDelayTarget(void* p, float v) noexcept
        {
            if (p) static_cast<MixBusNode*>(p)->getBroadcastDelay().setTargetSeconds(v);
        }
        void applyBusDelayDump(void* p, float v) noexcept
        {
            if (p) static_cast<MixBusNode*>(p)->getBroadcastDelay().setDefaultDumpSeconds(v);
        }
        void applyBusName(void* p, const std::string& v) { if (p) static_cast<MixBusNode*>(p)->setName(v); }

        void applyVcaFader(void* p, float v) noexcept { if (p) static_cast<VcaBusNode*>(p)->setFaderDb(v); }
        void applyVcaMute(void* p, float v) noexcept { if (p) static_cast<VcaBusNode*>(p)->setMute(v >= 0.5f); }
        void applyVcaName(void* p, const std::string& v) { if (p) static_cast<VcaBusNode*>(p)->setName(v); }

        void applyMonLevel(void* p, float v) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setLevelDb(v); }
        void applyMonLevelRamp(void* p, float v, float ms, bool dbDom) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setLevelDbWithRamp(v, ms, dbDom); }
        void applyMonDim(void* p, float v) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setDimEnabled(v >= 0.5f); }
        void applyMonDimDb(void* p, float v) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setDimDb(v); }
        void applyMonMute(void* p, float v) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setMute(v >= 0.5f); }
        void applyMonMono(void* p, float v) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setMono(v >= 0.5f); }
        void applyMonPhase(void* p, float v) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setPhaseCheck(v >= 0.5f); }
        void applyMonPflLevel(void* p, float v) noexcept { if (p) static_cast<MonitorBusNode*>(p)->setPflLevelDb(v); }
        void applyMonSrcKind(void* p, float v) noexcept
        {
            if (p)
            {
                const int k = std::clamp(static_cast<int>(std::llround(v)), 0, 3);
                static_cast<MonitorBusNode*>(p)->setSourceKind(static_cast<MonitorBusNode::SourceKind>(k));
            }
        }
        void applyMonSrcIdx(void* p, float v) noexcept
        {
            if (p)
                static_cast<MonitorBusNode*>(p)->setSourceIndex(static_cast<int>(std::llround(v)));
        }

        void applyDuckEn(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->enabled.store(v >= 0.5f, std::memory_order_relaxed); }
        void applyDuckTrig(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->triggerChannel.store(static_cast<int>(std::llround(v)), std::memory_order_relaxed); }
        void applyDuckUseVad(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->useVadTrigger.store(v >= 0.5f, std::memory_order_relaxed); }
        void applyDuckMask(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->targetMask.store(static_cast<uint32_t>(std::max(0.0f, std::round(v))), std::memory_order_relaxed); }
        void applyDuckThresh(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->thresholdDb.store(v, std::memory_order_relaxed); }
        void applyDuckDepth(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->depthDb.store(v, std::memory_order_relaxed); }
        void applyDuckAttack(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->attackMs.store(v, std::memory_order_relaxed); }
        void applyDuckHold(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->holdMs.store(v, std::memory_order_relaxed); }
        void applyDuckRelease(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->releaseMs.store(v, std::memory_order_relaxed); }

        void applySysPdcEn(void* p, float v) noexcept
        {
            static_cast<AudioEngine*>(p)->setPluginDelayCompensationEnabled(v >= 0.5f);
        }
        void applySysMeterMode(void* p, float v) noexcept
        {
            const int idx = std::clamp(static_cast<int>(std::lround(v)), kMinMeterModeInt, kMaxMeterModeInt);
            static_cast<AudioEngine*>(p)->setGlobalMeterMode(static_cast<MeterMode>(idx));
        }
        void applySysMeterVuRef(void* p, float v) noexcept { static_cast<AudioEngine*>(p)->setVuReferenceDb(v); }
        void applyChMeterMode(void* p, float v) noexcept  { static_cast<AudioChannel*>(p)->setMeterModeOverride(static_cast<int>(std::lround(v))); }
        void applyOutMeterMode(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setMeterModeOverride(static_cast<int>(std::lround(v))); }
        void applyBusMeterMode(void* p, float v) noexcept { static_cast<MixBusNode*>(p)->setMeterModeOverride(static_cast<int>(std::lround(v))); }
        void applyMonMeterMode(void* p, float v) noexcept { static_cast<MonitorBusNode*>(p)->setMeterModeOverride(static_cast<int>(std::lround(v))); }

        void applyChGuest(void* p, float v) noexcept          { static_cast<AudioChannel*>(p)->setGuest(v >= 0.5f); }
        void applyChMusic(void* p, float v) noexcept          { static_cast<AudioChannel*>(p)->setMusic(v >= 0.5f); }
        void applyChMmExclMusic(void* p, float v) noexcept    { static_cast<AudioChannel*>(p)->setMixMinusExcludeMusic(v >= 0.5f); }
        void applyChMmSrcKind(void* p, float v) noexcept      { static_cast<AudioChannel*>(p)->setMixMinusSourceKind(static_cast<int>(std::lround(v))); }
        void applyChMmSrcIdx(void* p, float v) noexcept       { static_cast<AudioChannel*>(p)->setMixMinusSourceIndex(static_cast<int>(std::lround(v))); }
        void applyChMmOutput(void* p, float v) noexcept       { static_cast<AudioChannel*>(p)->setMixMinusOutputIndex(static_cast<int>(std::lround(v))); }
        void applyChMmLevel(void* p, float v) noexcept        { static_cast<AudioChannel*>(p)->setMixMinusLevelDb(v); }
        void applyChMmMute(void* p, float v) noexcept         { static_cast<AudioChannel*>(p)->setMixMinusMute(v >= 0.5f); }
        void applyChMmTalkback(void* p, float v) noexcept     { static_cast<AudioChannel*>(p)->setMixMinusTalkbackEnabled(v >= 0.5f); }
        void applyChAfl(void* p, float v) noexcept            { static_cast<AudioChannel*>(p)->setAfl(v >= 0.5f); }
        void applyChAb(void* p, float v) noexcept             { static_cast<AudioChannel*>(p)->toggleProcessingAb(v >= 0.5f); }

        void applyMonExtInput(void* p, float v) noexcept      { if (p) static_cast<MonitorBusNode*>(p)->setExternalInputPair(static_cast<int>(std::lround(v))); }
        void applyMonPflDim(void* p, float v) noexcept        { if (p) static_cast<MonitorBusNode*>(p)->setPflDimEnabled(v >= 0.5f); }
        void applyMonLimEn(void* p, float v) noexcept         { if (p) static_cast<MonitorBusNode*>(p)->getLimiter().setEnabled(v >= 0.5f); }
        void applyMonLimCeil(void* p, float v) noexcept       { if (p) static_cast<MonitorBusNode*>(p)->getLimiter().setCeilingDb(v); }
        void applyMonLimRel(void* p, float v) noexcept        { if (p) static_cast<MonitorBusNode*>(p)->getLimiter().setReleaseMs(v); }

        void applySysSipAllowed(void* p, float v) noexcept    { static_cast<AudioEngine*>(p)->setSipAllowed(v >= 0.5f); }
        void applySysLive(void* p, float v) noexcept          { static_cast<AudioEngine*>(p)->setLiveState(v >= 0.5f); }
        void applySysSurfaceLocked(void* p, float v) noexcept { static_cast<AudioEngine*>(p)->setSurfaceLocked(v >= 0.5f); }
        void applyTbOn(void* p, float v) noexcept             { static_cast<MixerBusBank*>(p)->setTalkbackEnabled(v >= 0.5f); }
        void applyTbMom(void* p, float v) noexcept            { static_cast<MixerBusBank*>(p)->setTalkbackMomentary(v >= 0.5f); }
        void applyTbMicCh(void* p, float v) noexcept          { static_cast<MixerBusBank*>(p)->setTalkbackMicChannel(static_cast<int>(std::lround(v))); }
        void applyTbLevel(void* p, float v) noexcept          { static_cast<MixerBusBank*>(p)->setTalkbackLevelDb(v); }
        void applyTbToGuests(void* p, float v) noexcept       { static_cast<MixerBusBank*>(p)->setTalkbackToGuests(v >= 0.5f); }
        void applyTbGuestCh(void* p, float v) noexcept        { static_cast<MixerBusBank*>(p)->setTalkbackTargetGuestChannel(static_cast<int>(std::lround(v))); }
        void applyTbAuxMask(void* p, float v) noexcept        { static_cast<MixerBusBank*>(p)->setTalkbackToAuxMask(static_cast<uint32_t>(std::max(0.0f, std::round(v)))); }
        void applyTbToRec(void* p, float v) noexcept          { static_cast<MixerBusBank*>(p)->setTalkbackToRecord(v >= 0.5f); }
        void applyOscMode(void* p, float v) noexcept          { static_cast<MixerBusBank*>(p)->setOscillatorMode(static_cast<int>(std::lround(v))); }
        void applyOscFreq(void* p, float v) noexcept          { static_cast<MixerBusBank*>(p)->setOscillatorFreqHz(v); }
        void applyOscLevel(void* p, float v) noexcept         { static_cast<MixerBusBank*>(p)->setOscillatorLevelDb(v); }
        void applyOscDest(void* p, float v) noexcept          { static_cast<MixerBusBank*>(p)->setOscillatorDest(static_cast<int>(std::lround(v))); }

        void applyAlarmDeadAirDb(void* p, float v) noexcept      { static_cast<AlarmMonitor*>(p)->setDeadAirThresholdDb(v); }
        void applyAlarmDeadAirSec(void* p, float v) noexcept     { static_cast<AlarmMonitor*>(p)->setDeadAirDurationSec(v); }
        void applyAlarmLoudOverLu(void* p, float v) noexcept     { static_cast<AlarmMonitor*>(p)->setLoudnessOverLu(v); }
        void applyAlarmLoudOverSec(void* p, float v) noexcept    { static_cast<AlarmMonitor*>(p)->setLoudnessDurationSec(v); }
        void applyAlarmOverloadDbTp(void* p, float v) noexcept   { static_cast<AlarmMonitor*>(p)->setOverloadMaxDbTp(v); }
        void applyAlarmXrunCount(void* p, float v) noexcept      { static_cast<AlarmMonitor*>(p)->setXrunBurstThreshold(static_cast<int>(std::lround(v))); }
        void applyAlarmXrunWinSec(void* p, float v) noexcept     { static_cast<AlarmMonitor*>(p)->setXrunWindowSec(v); }
        void applyAlarmBeep(void* p, float v) noexcept           { static_cast<AlarmMonitor*>(p)->setMonitorBeepEnabled(v >= 0.5f); }

        enum class BuiltInParamKind
        {
            GateThresh = 0, GateRange, GateAttack, GateHold, GateRelease,
            EqHpfOn, EqHpfFreq, EqLowFreq, EqLowGain, EqMid1Freq, EqMid1Gain, EqMid1Q,
            EqMid2Freq, EqMid2Gain, EqMid2Q, EqHighFreq, EqHighGain, EqOutput,
            CompThresh, CompRatio, CompAttack, CompRelease, CompKnee, CompMakeup
        };

        void setBuiltInOnChannel(void* chPtr, BuiltInParamKind kind, float value) noexcept
        {
            auto* ch = static_cast<AudioChannel*>(chPtr);
            if (ch == nullptr)
                return;

            const char* targetName = nullptr;
            const char* apvtsId = nullptr;
            switch (kind)
            {
                case BuiltInParamKind::GateThresh:  targetName = "DSD Gate"; apvtsId = "threshold"; break;
                case BuiltInParamKind::GateRange:   targetName = "DSD Gate"; apvtsId = "range"; break;
                case BuiltInParamKind::GateAttack:  targetName = "DSD Gate"; apvtsId = "attack"; break;
                case BuiltInParamKind::GateHold:    targetName = "DSD Gate"; apvtsId = "hold"; break;
                case BuiltInParamKind::GateRelease: targetName = "DSD Gate"; apvtsId = "release"; break;
                case BuiltInParamKind::EqHpfOn:     targetName = "DSD EQ";   apvtsId = "hpfOn"; break;
                case BuiltInParamKind::EqHpfFreq:   targetName = "DSD EQ";   apvtsId = "hpfFreq"; break;
                case BuiltInParamKind::EqLowFreq:   targetName = "DSD EQ";   apvtsId = "lowFreq"; break;
                case BuiltInParamKind::EqLowGain:   targetName = "DSD EQ";   apvtsId = "lowGain"; break;
                case BuiltInParamKind::EqMid1Freq:  targetName = "DSD EQ";   apvtsId = "mid1Freq"; break;
                case BuiltInParamKind::EqMid1Gain:  targetName = "DSD EQ";   apvtsId = "mid1Gain"; break;
                case BuiltInParamKind::EqMid1Q:     targetName = "DSD EQ";   apvtsId = "mid1Q"; break;
                case BuiltInParamKind::EqMid2Freq:  targetName = "DSD EQ";   apvtsId = "mid2Freq"; break;
                case BuiltInParamKind::EqMid2Gain:  targetName = "DSD EQ";   apvtsId = "mid2Gain"; break;
                case BuiltInParamKind::EqMid2Q:     targetName = "DSD EQ";   apvtsId = "mid2Q"; break;
                case BuiltInParamKind::EqHighFreq:  targetName = "DSD EQ";   apvtsId = "highFreq"; break;
                case BuiltInParamKind::EqHighGain:  targetName = "DSD EQ";   apvtsId = "highGain"; break;
                case BuiltInParamKind::EqOutput:    targetName = "DSD EQ";   apvtsId = "output"; break;
                case BuiltInParamKind::CompThresh:  targetName = "DSD Compressor"; apvtsId = "threshold"; break;
                case BuiltInParamKind::CompRatio:   targetName = "DSD Compressor"; apvtsId = "ratio"; break;
                case BuiltInParamKind::CompAttack:  targetName = "DSD Compressor"; apvtsId = "attack"; break;
                case BuiltInParamKind::CompRelease: targetName = "DSD Compressor"; apvtsId = "release"; break;
                case BuiltInParamKind::CompKnee:    targetName = "DSD Compressor"; apvtsId = "knee"; break;
                case BuiltInParamKind::CompMakeup:  targetName = "DSD Compressor"; apvtsId = "makeup"; break;
            }

            if (targetName == nullptr || apvtsId == nullptr)
                return;

            const bool onAudioThread = isAudioProcessingThread();
            auto& rack = ch->getPluginRack();
            const int n = rack.getNumPlugins();
            for (int i = 0; i < n; ++i)
            {
                auto* slot = rack.getSlot(i);
                if (slot != nullptr && slot->instance != nullptr && std::strcmp(slot->name.toRawUTF8(), targetName) == 0)
                {
                    if (auto* bp = dynamic_cast<BuiltInProcessorBase*>(slot->instance.get()))
                    {
                        if (onAudioThread)
                            bp->setRawParameterAtomic(apvtsId, value);
                        else
                            bp->setParameterValue(apvtsId, value);
                    }
                }
            }
        }

        template <BuiltInParamKind K>
        void applyBuiltIn(void* p, float v) noexcept
        {
            setBuiltInOnChannel(p, K, v);
        }

        ParamDescriptor makeDesc(std::string id,
                                 ParamType type,
                                 float minVal,
                                 float maxVal,
                                 float defVal,
                                 std::string unit,
                                 ParamTaper taper,
                                 float rampMs,
                                 RecallClass rc,
                                 void* target,
                                 ParamApplyFn fn,
                                 ParamRampApplyFn rampFn = nullptr)
        {
            ParamDescriptor d;
            d.id = std::move(id);
            d.type = type;
            d.minValue = minVal;
            d.maxValue = maxVal;
            d.defaultValue = defVal;
            d.unit = std::move(unit);
            d.taper = taper;
            d.defaultRampMs = rampMs;
            d.recallClass = rc;
            d.applyTarget = target;
            d.applyFn = fn;
            d.rampApplyFn = rampFn;
            return d;
        }
    } // namespace

    void registerEngineParameters(ParamStore& store, AudioEngine& engine)
    {
        auto& chMgr = engine.getChannelManager();
        auto& outMgr = engine.getOutputManager();
        auto& routing = engine.getRoutingEngine();
        auto& ducker = engine.getAutoDucker();

        const int numCh = chMgr.getNumChannels();
        const int numOut = outMgr.getNumOutputs();

        for (int c = 0; c < numCh; ++c)
        {
            AudioChannel* ch = chMgr.getChannel(c);
            const std::string prefix = "ch." + std::to_string(c + 1) + ".";

            store.registerParam(makeDesc(prefix + "gain",  ParamType::Float, MIN_GAIN_DB,  MAX_GAIN_DB,  0.0f, "dB",   ParamTaper::Linear, 5.0f, RecallClass::Mix, ch, &applyChGain,  &applyChGainRamp));
            store.registerParam(makeDesc(prefix + "fader", ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix, ch, &applyChFader, &applyChFaderRamp));
            store.registerParam(makeDesc(prefix + "pan",   ParamType::Float, -1.0f,        1.0f,         0.0f, "pan",  ParamTaper::Linear, 5.0f, RecallClass::Mix, ch, &applyChPan));
            store.registerParam(makeDesc(prefix + "mute",  ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix, ch, &applyChMute));
            store.registerParam(makeDesc(prefix + "solo",  ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Mix, ch, &applyChSolo));
            const uint32_t pflIdx = store.registerParam(makeDesc(prefix + "pfl", ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChPfl));
            const uint32_t dmIdx  = store.registerParam(makeDesc(prefix + "dm",  ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChDm));
            store.linkExclusiveBoolPair(pflIdx, dmIdx);

            store.registerParam(makeDesc(prefix + "on",     ParamType::Bool, 0.0f, 1.0f, 1.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,        ch, &applyChOn));
            store.registerParam(makeDesc(prefix + "phase",  ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Processing, ch, &applyChPhase));
            store.registerParam(makeDesc(prefix + "mono",   ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Processing, ch, &applyChMono));
            store.registerParam(makeDesc(prefix + "hpf.on",    ParamType::Bool,  0.0f,  1.0f,   0.0f,  "bool",   ParamTaper::Linear,  3.0f, RecallClass::Processing, ch, &applyChHpf));
            store.registerParam(makeDesc(prefix + "hpf.freq",  ParamType::Float, 20.0f, 400.0f, 80.0f, "Hz",     ParamTaper::LogFreq, 5.0f, RecallClass::Processing, ch, &applyChHpfFreq));
            store.registerParam(makeDesc(prefix + "hpf.slope", ParamType::Int,   6.0f,  24.0f,  12.0f, "dB/oct", ParamTaper::Linear,  0.0f, RecallClass::Processing, ch, &applyChHpfSlope));
            store.registerParam(makeDesc(prefix + "delay",     ParamType::Float, 0.0f,  500.0f, 0.0f,  "ms",     ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyChDelay));
            store.registerParam(makeDesc(prefix + "pad",       ParamType::Bool,  0.0f,  1.0f,   0.0f,  "bool",   ParamTaper::Linear,  3.0f, RecallClass::Processing, ch, &applyChPad));
            store.registerParam(makeDesc(prefix + "loudness.enabled", ParamType::Bool, 0.0f, 1.0f, (c == 0) ? 1.0f : 0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::System, ch, &applyChLoudnessEn));
            store.registerParam(makeDesc(prefix + "loudness.target",  ParamType::Float, -36.0f, -6.0f, -16.0f, "LUFS", ParamTaper::Linear, 0.0f, RecallClass::System, ch, &applyChLoudnessTarget));
            store.registerStringParam(prefix + "name", RecallClass::System, ch ? ch->getName() : "", ch, &applyChName);

            // Built-in Gate / EQ / Compressor parameters (ARCH 6 P-5)
            store.registerParam(makeDesc(prefix + "gate.threshold", ParamType::Float, -80.0f, 0.0f,    -50.0f, "dB", ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::GateThresh>));
            store.registerParam(makeDesc(prefix + "gate.range",     ParamType::Float, -80.0f, 0.0f,    -80.0f, "dB", ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::GateRange>));
            store.registerParam(makeDesc(prefix + "gate.attack",    ParamType::Float, 0.1f,   50.0f,   1.0f,   "ms", ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::GateAttack>));
            store.registerParam(makeDesc(prefix + "gate.hold",      ParamType::Float, 0.0f,   500.0f,  50.0f,  "ms", ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::GateHold>));
            store.registerParam(makeDesc(prefix + "gate.release",   ParamType::Float, 5.0f,   2000.0f, 150.0f, "ms", ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::GateRelease>));

            store.registerParam(makeDesc(prefix + "eq.hpf.on",    ParamType::Bool,  0.0f,    1.0f,     0.0f,    "bool", ParamTaper::Linear,  3.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqHpfOn>));
            store.registerParam(makeDesc(prefix + "eq.hpf.freq",  ParamType::Float, 20.0f,   400.0f,   80.0f,   "Hz",   ParamTaper::LogFreq, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqHpfFreq>));
            store.registerParam(makeDesc(prefix + "eq.low.freq",  ParamType::Float, 30.0f,   500.0f,   120.0f,  "Hz",   ParamTaper::LogFreq, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqLowFreq>));
            store.registerParam(makeDesc(prefix + "eq.low.gain",  ParamType::Float, -18.0f,  18.0f,    0.0f,    "dB",   ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqLowGain>));
            store.registerParam(makeDesc(prefix + "eq.mid1.freq", ParamType::Float, 100.0f,  2000.0f,  400.0f,  "Hz",   ParamTaper::LogFreq, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqMid1Freq>));
            store.registerParam(makeDesc(prefix + "eq.mid1.gain", ParamType::Float, -18.0f,  18.0f,    0.0f,    "dB",   ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqMid1Gain>));
            store.registerParam(makeDesc(prefix + "eq.mid1.q",    ParamType::Float, 0.3f,    8.0f,     1.0f,    "",     ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqMid1Q>));
            store.registerParam(makeDesc(prefix + "eq.mid2.freq", ParamType::Float, 800.0f,  12000.0f, 3000.0f, "Hz",   ParamTaper::LogFreq, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqMid2Freq>));
            store.registerParam(makeDesc(prefix + "eq.mid2.gain", ParamType::Float, -18.0f,  18.0f,    0.0f,    "dB",   ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqMid2Gain>));
            store.registerParam(makeDesc(prefix + "eq.mid2.q",    ParamType::Float, 0.3f,    8.0f,     1.0f,    "",     ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqMid2Q>));
            store.registerParam(makeDesc(prefix + "eq.high.freq", ParamType::Float, 2000.0f, 16000.0f, 8000.0f, "Hz",   ParamTaper::LogFreq, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqHighFreq>));
            store.registerParam(makeDesc(prefix + "eq.high.gain", ParamType::Float, -18.0f,  18.0f,    0.0f,    "dB",   ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqHighGain>));
            store.registerParam(makeDesc(prefix + "eq.output",    ParamType::Float, -18.0f,  18.0f,    0.0f,    "dB",   ParamTaper::Linear,  5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::EqOutput>));

            store.registerParam(makeDesc(prefix + "comp.threshold", ParamType::Float, -60.0f, 0.0f,    -18.0f, "dB", ParamTaper::Linear, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::CompThresh>));
            store.registerParam(makeDesc(prefix + "comp.ratio",     ParamType::Float, 1.0f,   20.0f,   3.0f,   ":1", ParamTaper::Linear, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::CompRatio>));
            store.registerParam(makeDesc(prefix + "comp.attack",    ParamType::Float, 0.1f,   100.0f,  10.0f,  "ms", ParamTaper::Linear, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::CompAttack>));
            store.registerParam(makeDesc(prefix + "comp.release",   ParamType::Float, 10.0f,  2000.0f, 150.0f, "ms", ParamTaper::Linear, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::CompRelease>));
            store.registerParam(makeDesc(prefix + "comp.knee",      ParamType::Float, 0.0f,   12.0f,   6.0f,   "dB", ParamTaper::Linear, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::CompKnee>));
            store.registerParam(makeDesc(prefix + "comp.makeup",    ParamType::Float, 0.0f,   24.0f,   0.0f,   "dB", ParamTaper::Linear, 5.0f, RecallClass::Processing, ch, &applyBuiltIn<BuiltInParamKind::CompMakeup>));
            store.registerParam(makeDesc(prefix + "meter.mode",              ParamType::Int,   -1.0f,  static_cast<float>(kMaxMeterModeInt), -1.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, ch, &applyChMeterMode));
            store.registerParam(makeDesc(prefix + "guest",                   ParamType::Bool,   0.0f,  1.0f,  0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChGuest));
            store.registerParam(makeDesc(prefix + "music",                   ParamType::Bool,   0.0f,  1.0f,  0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChMusic));
            store.registerParam(makeDesc(prefix + "mix_minus.exclude_music", ParamType::Bool,   0.0f,  1.0f,  0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChMmExclMusic));
            store.registerParam(makeDesc(prefix + "mix_minus.source_kind",   ParamType::Int,    0.0f,  2.0f,  0.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChMmSrcKind));
            store.registerParam(makeDesc(prefix + "mix_minus.source_index",  ParamType::Int,    0.0f, 15.0f,  0.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChMmSrcIdx));
            store.registerParam(makeDesc(prefix + "mix_minus.output",        ParamType::Int,   -1.0f,  7.0f, -1.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChMmOutput));
            store.registerParam(makeDesc(prefix + "mix_minus.level",         ParamType::Float,  MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB", ParamTaper::Fader, 5.0f, RecallClass::Mix, ch, &applyChMmLevel));
            store.registerParam(makeDesc(prefix + "mix_minus.mute",          ParamType::Bool,   0.0f,  1.0f,  0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix, ch, &applyChMmMute));
            store.registerParam(makeDesc(prefix + "mix_minus.talkback",      ParamType::Bool,   0.0f,  1.0f,  1.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChMmTalkback));
            store.registerParam(makeDesc(prefix + "afl",                     ParamType::Bool,   0.0f,  1.0f,  0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Mix, ch, &applyChAfl));
            store.registerParam(makeDesc(prefix + "ab",                      ParamType::Bool,   0.0f,  1.0f,  0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, ch, &applyChAb));
        }

        for (int o = 0; o < numOut; ++o)
        {
            OutputBus* bus = outMgr.getOutput(o);
            const std::string prefix = "out." + std::to_string(o + 1) + ".";

            store.registerParam(makeDesc(prefix + "fader",           ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,        bus, &applyOutFader, &applyOutFaderRamp));
            store.registerParam(makeDesc(prefix + "mute",            ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,        bus, &applyOutMute));
            store.registerParam(makeDesc(prefix + "monitor",         ParamType::Bool,  0.0f,         1.0f,         (o < 2 ? 1.0f : 0.0f), "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, bus, &applyOutMonitor));
            store.registerParam(makeDesc(prefix + "limiter.enabled", ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, bus, &applyOutLimiterEn));
            store.registerParam(makeDesc(prefix + "limiter.ceiling", ParamType::Float, -12.0f,       0.0f,        -1.0f, "dBTP", ParamTaper::Linear, 5.0f, RecallClass::Processing, bus, &applyOutLimiterCeil));
            store.registerParam(makeDesc(prefix + "limiter.release", ParamType::Float, 5.0f,         1000.0f,    100.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, bus, &applyOutLimiterRel));
            store.registerParam(makeDesc(prefix + "loudness.target", ParamType::Float, -36.0f,       -6.0f,      -14.0f, "LUFS", ParamTaper::Linear, 0.0f, RecallClass::System,     bus, &applyOutLoudTarget));
            store.registerParam(makeDesc(prefix + "meter.mode",      ParamType::Int,   -1.0f,        static_cast<float>(kMaxMeterModeInt), -1.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, bus, &applyOutMeterMode));
            store.registerStringParam(prefix + "name", RecallClass::System, bus ? bus->getName() : "", bus, &applyOutName);

            for (int c = 0; c < numCh; ++c)
            {
                RouteMatrixCell* cell = routing.getRouteCellPtr(c, o);
                if (cell == nullptr)
                    continue;
                const std::string rPrefix = prefix + "send.ch." + std::to_string(c + 1) + ".";

                store.registerParam(makeDesc(rPrefix + "enabled", ParamType::Bool,  0.0f,         1.0f,         (o == 0 ? 1.0f : 0.0f), "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, cell, &applyRouteEn));
                store.registerParam(makeDesc(rPrefix + "level",   ParamType::Float, MIN_FADER_DB, MAX_GAIN_DB,  0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Routing, cell, &applyRouteGain));
                store.registerParam(makeDesc(rPrefix + "pre",     ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Routing, cell, &applyRoutePre));
                store.registerParam(makeDesc(rPrefix + "pan",     ParamType::Float, -1.0f,        1.0f,         0.0f, "pan",  ParamTaper::Linear, 5.0f, RecallClass::Routing, cell, &applyRoutePan));
            }
        }

        auto& busBank = engine.getBusBank();
        auto& alarmMon = engine.getAlarmMonitor();
        for (int g = 0; g < busBank.getNumGroups(); ++g)
        {
            MixBusNode* grp = busBank.getGroup(g);
            const std::string prefix = "grp." + std::to_string(g + 1) + ".";
            store.registerParam(makeDesc(prefix + "fader",      ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,    grp, &applyBusFader, &applyBusFaderRamp));
            store.registerParam(makeDesc(prefix + "mute",       ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,    grp, &applyBusMute));
            store.registerParam(makeDesc(prefix + "meter.mode", ParamType::Int,  -1.0f,         static_cast<float>(kMaxMeterModeInt), -1.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, grp, &applyBusMeterMode));
            store.registerStringParam(prefix + "name", RecallClass::System, grp ? grp->getName() : "", grp, &applyBusName);
        }

        for (int v = 0; v < busBank.getNumVcas(); ++v)
        {
            VcaBusNode* vca = busBank.getVca(v);
            const std::string prefix = "vca." + std::to_string(v + 1) + ".";
            store.registerParam(makeDesc(prefix + "fader", ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,    vca, &applyVcaFader));
            store.registerParam(makeDesc(prefix + "mute",  ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,    vca, &applyVcaMute));
            store.registerStringParam(prefix + "name", RecallClass::System, vca ? vca->getName() : "", vca, &applyVcaName);
        }

        for (int a = 0; a < busBank.getNumAux(); ++a)
        {
            MixBusNode* aux = busBank.getAux(a);
            const std::string prefix = "aux." + std::to_string(a + 1) + ".";
            store.registerParam(makeDesc(prefix + "fader",      ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,    aux, &applyBusFader, &applyBusFaderRamp));
            store.registerParam(makeDesc(prefix + "mute",       ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,    aux, &applyBusMute));
            store.registerParam(makeDesc(prefix + "meter.mode", ParamType::Int,  -1.0f,         static_cast<float>(kMaxMeterModeInt), -1.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, aux, &applyBusMeterMode));
            store.registerStringParam(prefix + "name", RecallClass::System, aux ? aux->getName() : "", aux, &applyBusName);
        }

        if (MixBusNode* mst = busBank.getMaster(0))
        {
            const std::string prefix = "master.";
            store.registerParam(makeDesc(prefix + "fader",           ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f,  "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,        mst, &applyBusFader, &applyBusFaderRamp));
            store.registerParam(makeDesc(prefix + "mute",            ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,        mst, &applyBusMute));
            store.registerParam(makeDesc(prefix + "limiter.enabled", ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, mst, &applyBusLimiterEn));
            store.registerParam(makeDesc(prefix + "limiter.ceiling", ParamType::Float, -12.0f,       0.0f,        -1.0f,  "dBTP", ParamTaper::Linear, 5.0f, RecallClass::Processing, mst, &applyBusLimiterCeil));
            store.registerParam(makeDesc(prefix + "limiter.release", ParamType::Float, 5.0f,         1000.0f,    100.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, mst, &applyBusLimiterRel));
            store.registerParam(makeDesc(prefix + "loudness.target", ParamType::Float, -36.0f,       -6.0f,      -14.0f, "LUFS", ParamTaper::Linear, 0.0f, RecallClass::System,     mst, &applyBusLoudTarget));
            store.registerParam(makeDesc(prefix + "meter.mode",      ParamType::Int,   -1.0f,        static_cast<float>(kMaxMeterModeInt), -1.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, mst, &applyBusMeterMode));
            store.registerStringParam(prefix + "name", RecallClass::System, mst->getName(), mst, &applyBusName);
        }

        for (int x = 0; x < busBank.getNumMatrices(); ++x)
        {
            MixBusNode* mtx = busBank.getMatrix(x);
            const std::string prefix = "mtx." + std::to_string(x + 1) + ".";
            store.registerParam(makeDesc(prefix + "fader",           ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f,  "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,        mtx, &applyBusFader, &applyBusFaderRamp));
            store.registerParam(makeDesc(prefix + "mute",            ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,        mtx, &applyBusMute));
            store.registerParam(makeDesc(prefix + "limiter.enabled", ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, mtx, &applyBusLimiterEn));
            store.registerParam(makeDesc(prefix + "limiter.ceiling", ParamType::Float, -12.0f,       0.0f,        -1.0f,  "dBTP", ParamTaper::Linear, 5.0f, RecallClass::Processing, mtx, &applyBusLimiterCeil));
            store.registerParam(makeDesc(prefix + "limiter.release", ParamType::Float, 5.0f,         1000.0f,    100.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, mtx, &applyBusLimiterRel));
            store.registerParam(makeDesc(prefix + "loudness.target", ParamType::Float, -36.0f,       -6.0f,      -14.0f, "LUFS", ParamTaper::Linear, 0.0f, RecallClass::System,     mtx, &applyBusLoudTarget));
            store.registerParam(makeDesc(prefix + "meter.mode",      ParamType::Int,   -1.0f,        static_cast<float>(kMaxMeterModeInt), -1.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, mtx, &applyBusMeterMode));
            store.registerParam(makeDesc(prefix + "delay.target_sec", ParamType::Float, 0.0f,        static_cast<float>(BroadcastDelay::kMaxDelaySeconds), 0.0f, "s", ParamTaper::Linear, 0.0f, RecallClass::System, mtx, &applyBusDelayTarget));
            store.registerParam(makeDesc(prefix + "delay.dump_sec",   ParamType::Float, static_cast<float>(BroadcastDelay::kMinDumpSeconds), static_cast<float>(BroadcastDelay::kMaxDelaySeconds), static_cast<float>(BroadcastDelay::kDefaultDumpSec), "s", ParamTaper::Linear, 0.0f, RecallClass::System, mtx, &applyBusDelayDump));
            store.registerStringParam(prefix + "name", RecallClass::System, mtx ? mtx->getName() : "", mtx, &applyBusName);
        }

        if (MonitorBusNode* mon = busBank.getMonitor(0))
        {
            const std::string prefix = "mon.";
            store.registerParam(makeDesc(prefix + "level",        ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f,  "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,     mon, &applyMonLevel, &applyMonLevelRamp));
            store.registerParam(makeDesc(prefix + "dim",          ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,     mon, &applyMonDim));
            store.registerParam(makeDesc(prefix + "dim_db",       ParamType::Float, -40.0f,       0.0f,        -20.0f, "dB",   ParamTaper::Linear, 3.0f, RecallClass::System,  mon, &applyMonDimDb));
            store.registerParam(makeDesc(prefix + "mute",         ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,     mon, &applyMonMute));
            store.registerParam(makeDesc(prefix + "mono",         ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,     mon, &applyMonMono));
            store.registerParam(makeDesc(prefix + "phase_check",  ParamType::Bool,  0.0f,         1.0f,         0.0f,  "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,     mon, &applyMonPhase));
            store.registerParam(makeDesc(prefix + "pfl_level",    ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f,  "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,     mon, &applyMonPflLevel));
            store.registerParam(makeDesc(prefix + "source_kind",     ParamType::Int,   0.0f,    3.0f,    0.0f,   "",     ParamTaper::Linear, 0.0f, RecallClass::Routing,    mon, &applyMonSrcKind));
            store.registerParam(makeDesc(prefix + "source_index",    ParamType::Int,   0.0f,   15.0f,    0.0f,   "",     ParamTaper::Linear, 0.0f, RecallClass::Routing,    mon, &applyMonSrcIdx));
            store.registerParam(makeDesc(prefix + "ext_input",       ParamType::Int,   0.0f,   15.0f,    0.0f,   "",     ParamTaper::Linear, 0.0f, RecallClass::Routing,    mon, &applyMonExtInput));
            store.registerParam(makeDesc(prefix + "pfl_dim",         ParamType::Bool,  0.0f,    1.0f,    0.0f,   "bool", ParamTaper::Linear, 0.0f, RecallClass::System,     mon, &applyMonPflDim));
            store.registerParam(makeDesc(prefix + "limiter.enabled", ParamType::Bool,  0.0f,    1.0f,    1.0f,   "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, mon, &applyMonLimEn));
            store.registerParam(makeDesc(prefix + "limiter.ceiling", ParamType::Float, -12.0f,  0.0f,   -6.0f,   "dBTP", ParamTaper::Linear, 5.0f, RecallClass::Processing, mon, &applyMonLimCeil));
            store.registerParam(makeDesc(prefix + "limiter.release", ParamType::Float,  10.0f, 1000.0f, 100.0f,  "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, mon, &applyMonLimRel));
            store.registerParam(makeDesc(prefix + "meter.mode",      ParamType::Int,  -1.0f,   static_cast<float>(kMaxMeterModeInt), -1.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, mon, &applyMonMeterMode));
        }

        for (int r = 0; r < AutoDucker::kMaxRules; ++r)
        {
            AutoDucker::Rule* rule = &ducker.getRule(r);
            const std::string dPrefix = "sys.duck." + std::to_string(r + 1) + ".";

            store.registerParam(makeDesc(dPrefix + "enabled",     ParamType::Bool,  0.0f,    1.0f,      0.0f,   "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, rule, &applyDuckEn));
            store.registerParam(makeDesc(dPrefix + "trigger",     ParamType::Int,  -1.0f,    31.0f,    -1.0f,   "",     ParamTaper::Linear, 0.0f, RecallClass::Processing, rule, &applyDuckTrig));
            store.registerParam(makeDesc(dPrefix + "use_vad",     ParamType::Bool,  0.0f,    1.0f,      0.0f,   "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, rule, &applyDuckUseVad));
            store.registerParam(makeDesc(dPrefix + "target_mask", ParamType::Int,   0.0f,    65535.0f,  0.0f,   "",     ParamTaper::Linear, 0.0f, RecallClass::Processing, rule, &applyDuckMask));
            store.registerParam(makeDesc(dPrefix + "threshold",   ParamType::Float, -60.0f,  0.0f,     -35.0f,  "dB",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckThresh));
            store.registerParam(makeDesc(dPrefix + "depth",       ParamType::Float, -40.0f,  0.0f,     -12.0f,  "dB",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckDepth));
            store.registerParam(makeDesc(dPrefix + "attack",      ParamType::Float, 1.0f,    200.0f,    15.0f,  "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckAttack));
            store.registerParam(makeDesc(dPrefix + "hold",        ParamType::Float, 0.0f,    2000.0f,   250.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckHold));
            store.registerParam(makeDesc(dPrefix + "release",     ParamType::Float, 20.0f,   3000.0f,   500.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckRelease));
        }

        store.registerParam(makeDesc("sys.pdc.enabled",  ParamType::Bool,  0.0f, 1.0f,  0.0f,   "bool", ParamTaper::Linear, 0.0f, RecallClass::System, &engine, &applySysPdcEn));
        store.registerParam(makeDesc("sys.meter.mode",   ParamType::Int,   0.0f, static_cast<float>(kMaxMeterModeInt), 0.0f, "", ParamTaper::Linear, 0.0f, RecallClass::System, &engine, &applySysMeterMode));
        store.registerParam(makeDesc("sys.meter.vu_ref",       ParamType::Float, -24.0f,  -12.0f, -18.0f, "dBFS", ParamTaper::Linear, 0.0f, RecallClass::System, &engine,  &applySysMeterVuRef));
        store.registerParam(makeDesc("sys.solo.sip_allowed", ParamType::Bool,    0.0f,    1.0f,   0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::System, &engine,  &applySysSipAllowed));
        store.registerParam(makeDesc("sys.live",             ParamType::Bool,    0.0f,    1.0f,   0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::System, &engine,  &applySysLive));
        store.registerParam(makeDesc("sys.surface.locked",   ParamType::Bool,    0.0f,    1.0f,   0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::System, &engine,  &applySysSurfaceLocked));

        store.registerParam(makeDesc("sys.talkback.on",          ParamType::Bool,   0.0f,     1.0f,    0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Mix,     &busBank, &applyTbOn));
        store.registerParam(makeDesc("sys.talkback.momentary",   ParamType::Bool,   0.0f,     1.0f,    0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::System,  &busBank, &applyTbMom));
        store.registerParam(makeDesc("sys.talkback.mic_ch",      ParamType::Int,    0.0f,    31.0f,    0.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::Routing, &busBank, &applyTbMicCh));
        store.registerParam(makeDesc("sys.talkback.level",       ParamType::Float,  MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB", ParamTaper::Fader, 5.0f, RecallClass::Mix, &busBank, &applyTbLevel));
        store.registerParam(makeDesc("sys.talkback.to_guests",   ParamType::Bool,   0.0f,     1.0f,    1.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, &busBank, &applyTbToGuests));
        store.registerParam(makeDesc("sys.talkback.guest_ch",    ParamType::Int,   -1.0f,    31.0f,   -1.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::Routing, &busBank, &applyTbGuestCh));
        store.registerParam(makeDesc("sys.talkback.to_aux_mask", ParamType::Int,    0.0f,   255.0f,    0.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::Routing, &busBank, &applyTbAuxMask));
        store.registerParam(makeDesc("sys.talkback.to_record",   ParamType::Bool,   0.0f,     1.0f,    0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, &busBank, &applyTbToRec));

        store.registerParam(makeDesc("sys.osc.mode",  ParamType::Int,    0.0f,     3.0f,     0.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::System, &busBank, &applyOscMode));
        store.registerParam(makeDesc("sys.osc.freq",  ParamType::Float, 20.0f, 20000.0f,  1000.0f, "Hz",   ParamTaper::LogFreq, 0.0f, RecallClass::System, &busBank, &applyOscFreq));
        store.registerParam(makeDesc("sys.osc.level", ParamType::Float, MIN_FADER_DB, 0.0f, -18.0f, "dBFS", ParamTaper::Linear, 0.0f, RecallClass::System, &busBank, &applyOscLevel));
        store.registerParam(makeDesc("sys.osc.dest",  ParamType::Int,    0.0f,     2.0f,     0.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::System, &busBank, &applyOscDest));

        store.registerParam(makeDesc("sys.alarm.dead_air_db",      ParamType::Float, -80.0f, -20.0f, -50.0f, "dBFS", ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmDeadAirDb));
        store.registerParam(makeDesc("sys.alarm.dead_air_sec",     ParamType::Float,   1.0f,  60.0f,  10.0f, "s",    ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmDeadAirSec));
        store.registerParam(makeDesc("sys.alarm.loudness_over_lu", ParamType::Float,   0.5f,  12.0f,   3.0f, "LU",   ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmLoudOverLu));
        store.registerParam(makeDesc("sys.alarm.loudness_over_sec",ParamType::Float,   1.0f,  60.0f,  10.0f, "s",    ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmLoudOverSec));
        store.registerParam(makeDesc("sys.alarm.overload_dbtp",    ParamType::Float,  -6.0f,   0.0f,  -1.0f, "dBTP", ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmOverloadDbTp));
        store.registerParam(makeDesc("sys.alarm.xrun_count",       ParamType::Int,     1.0f,  20.0f,   3.0f, "",     ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmXrunCount));
        store.registerParam(makeDesc("sys.alarm.xrun_window_sec",  ParamType::Float,   1.0f,  60.0f,  10.0f, "s",    ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmXrunWinSec));
        store.registerParam(makeDesc("sys.alarm.beep_enabled",     ParamType::Bool,    0.0f,   1.0f,   0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::System, &alarmMon, &applyAlarmBeep));
    }

    void syncParamStoreFromEngine(ParamStore& store, const AudioEngine& engine)
    {
        const auto& chMgr = engine.getChannelManager();
        const auto& outMgr = engine.getOutputManager();
        const auto& routing = engine.getRoutingEngine();
        const auto& ducker = engine.getAutoDucker();

        auto syncNum = [&store](const std::string& id, float val)
        {
            if (const auto idx = store.findIndex(id))
                store.syncValueWithoutApply(*idx, val, ParamWriteSource::Session);
        };

        for (int c = 0; c < chMgr.getNumChannels(); ++c)
        {
            const auto* ch = chMgr.getChannel(c);
            if (ch == nullptr)
                continue;
            const std::string prefix = "ch." + std::to_string(c + 1) + ".";
            syncNum(prefix + "gain",   ch->getGainDb());
            syncNum(prefix + "fader",  ch->getFaderDb());
            syncNum(prefix + "pan",    ch->getPan());
            syncNum(prefix + "mute",   ch->getMute() ? 1.0f : 0.0f);
            syncNum(prefix + "solo",   ch->getSolo() ? 1.0f : 0.0f);
            syncNum(prefix + "pfl",    ch->getPfl() ? 1.0f : 0.0f);
            syncNum(prefix + "dm",     ch->getDirectMonitor() ? 1.0f : 0.0f);
            syncNum(prefix + "on",     ch->getDisableOutput() ? 0.0f : 1.0f);
            syncNum(prefix + "phase",  ch->getPhaseInvert() ? 1.0f : 0.0f);
            syncNum(prefix + "mono",   ch->getForceMono() ? 1.0f : 0.0f);
            syncNum(prefix + "hpf.on",    ch->getHpfEnabled() ? 1.0f : 0.0f);
            syncNum(prefix + "hpf.freq",  ch->getHpfFrequencyHz());
            syncNum(prefix + "hpf.slope", static_cast<float>(ch->getHpfSlopeDbPerOct()));
            syncNum(prefix + "delay",     ch->getDelayMs());
            syncNum(prefix + "pad",       ch->getPadEnabled() ? 1.0f : 0.0f);
            syncNum(prefix + "loudness.enabled", ch->isLoudnessEnabled() ? 1.0f : 0.0f);
            syncNum(prefix + "loudness.target",  ch->getLoudnessTargetLufs());
            syncNum(prefix + "meter.mode",              static_cast<float>(ch->getMeterModeOverride()));
            syncNum(prefix + "guest",                   ch->isGuest() ? 1.0f : 0.0f);
            syncNum(prefix + "music",                   ch->isMusic() ? 1.0f : 0.0f);
            syncNum(prefix + "mix_minus.exclude_music", ch->getMixMinusExcludeMusic() ? 1.0f : 0.0f);
            syncNum(prefix + "mix_minus.source_kind",   static_cast<float>(ch->getMixMinusSourceKind()));
            syncNum(prefix + "mix_minus.source_index",  static_cast<float>(ch->getMixMinusSourceIndex()));
            syncNum(prefix + "mix_minus.output",        static_cast<float>(ch->getMixMinusOutputIndex()));
            syncNum(prefix + "mix_minus.level",         ch->getMixMinusLevelDb());
            syncNum(prefix + "mix_minus.mute",          ch->getMixMinusMute() ? 1.0f : 0.0f);
            syncNum(prefix + "mix_minus.talkback",      ch->getMixMinusTalkbackEnabled() ? 1.0f : 0.0f);
            syncNum(prefix + "afl",                     ch->getAfl() ? 1.0f : 0.0f);
            syncNum(prefix + "ab",                      ch->isProcessingBankB() ? 1.0f : 0.0f);
            store.syncStringWithoutApply(prefix + "name", ch->getName(), ParamWriteSource::Session);
        }

        for (int o = 0; o < outMgr.getNumOutputs(); ++o)
        {
            const auto* bus = outMgr.getOutput(o);
            if (bus == nullptr)
                continue;
            const std::string prefix = "out." + std::to_string(o + 1) + ".";
            syncNum(prefix + "fader",           bus->getFaderDb());
            syncNum(prefix + "mute",            bus->getMute() ? 1.0f : 0.0f);
            syncNum(prefix + "monitor",         bus->getMonitor() ? 1.0f : 0.0f);
            syncNum(prefix + "meter.mode",      static_cast<float>(bus->getMeterModeOverride()));
            syncNum(prefix + "limiter.enabled", bus->getLimiter().isEnabled() ? 1.0f : 0.0f);
            syncNum(prefix + "limiter.ceiling", bus->getLimiter().getCeilingDb());
            syncNum(prefix + "limiter.release", bus->getLimiter().getReleaseMs());
            syncNum(prefix + "loudness.target", bus->getLoudnessTargetLufs());
            store.syncStringWithoutApply(prefix + "name", bus->getName(), ParamWriteSource::Session);

            for (int c = 0; c < chMgr.getNumChannels(); ++c)
            {
                if (routing.getRouteCellPtr(c, o) == nullptr)
                    continue;
                const std::string rPrefix = prefix + "send.ch." + std::to_string(c + 1) + ".";
                syncNum(rPrefix + "enabled", routing.isRouteEnabled(c, o) ? 1.0f : 0.0f);
                syncNum(rPrefix + "level",   routing.getRouteGainDb(c, o));
                syncNum(rPrefix + "pre",     routing.isRoutePreFader(c, o) ? 1.0f : 0.0f);
                syncNum(rPrefix + "pan",     routing.getRoutePan(c, o));
            }
        }

        const auto& busBank = engine.getBusBank();
        for (int g = 0; g < busBank.getNumGroups(); ++g)
        {
            if (const auto* grp = busBank.getGroup(g))
            {
                const std::string prefix = "grp." + std::to_string(g + 1) + ".";
                syncNum(prefix + "fader",      grp->getFaderDb());
                syncNum(prefix + "mute",       grp->getMute() ? 1.0f : 0.0f);
                syncNum(prefix + "meter.mode", static_cast<float>(grp->getMeterModeOverride()));
                store.syncStringWithoutApply(prefix + "name", grp->getName(), ParamWriteSource::Session);
            }
        }
        for (int v = 0; v < busBank.getNumVcas(); ++v)
        {
            if (const auto* vca = busBank.getVca(v))
            {
                const std::string prefix = "vca." + std::to_string(v + 1) + ".";
                syncNum(prefix + "fader", vca->getFaderDb());
                syncNum(prefix + "mute",  vca->getMute() ? 1.0f : 0.0f);
                store.syncStringWithoutApply(prefix + "name", vca->getName(), ParamWriteSource::Session);
            }
        }
        for (int a = 0; a < busBank.getNumAux(); ++a)
        {
            if (const auto* aux = busBank.getAux(a))
            {
                const std::string prefix = "aux." + std::to_string(a + 1) + ".";
                syncNum(prefix + "fader",      aux->getFaderDb());
                syncNum(prefix + "mute",       aux->getMute() ? 1.0f : 0.0f);
                syncNum(prefix + "meter.mode", static_cast<float>(aux->getMeterModeOverride()));
                store.syncStringWithoutApply(prefix + "name", aux->getName(), ParamWriteSource::Session);
            }
        }
        if (const auto* mst = busBank.getMaster(0))
        {
            syncNum("master.fader",           mst->getFaderDb());
            syncNum("master.mute",            mst->getMute() ? 1.0f : 0.0f);
            syncNum("master.limiter.enabled", mst->getLimiter().isEnabled() ? 1.0f : 0.0f);
            syncNum("master.limiter.ceiling", mst->getLimiter().getCeilingDb());
            syncNum("master.limiter.release", mst->getLimiter().getReleaseMs());
            syncNum("master.loudness.target", mst->getLoudnessTargetLufs());
            syncNum("master.meter.mode",      static_cast<float>(mst->getMeterModeOverride()));
            store.syncStringWithoutApply("master.name", mst->getName(), ParamWriteSource::Session);
        }
        for (int x = 0; x < busBank.getNumMatrices(); ++x)
        {
            if (const auto* mtx = busBank.getMatrix(x))
            {
                const std::string prefix = "mtx." + std::to_string(x + 1) + ".";
                syncNum(prefix + "fader",           mtx->getFaderDb());
                syncNum(prefix + "mute",            mtx->getMute() ? 1.0f : 0.0f);
                syncNum(prefix + "limiter.enabled", mtx->getLimiter().isEnabled() ? 1.0f : 0.0f);
                syncNum(prefix + "limiter.ceiling", mtx->getLimiter().getCeilingDb());
                syncNum(prefix + "limiter.release", mtx->getLimiter().getReleaseMs());
                syncNum(prefix + "loudness.target", mtx->getLoudnessTargetLufs());
                syncNum(prefix + "meter.mode",      static_cast<float>(mtx->getMeterModeOverride()));
                syncNum(prefix + "delay.target_sec", mtx->getBroadcastDelay().getTargetSeconds());
                syncNum(prefix + "delay.dump_sec",   mtx->getBroadcastDelay().getDefaultDumpSeconds());
                store.syncStringWithoutApply(prefix + "name", mtx->getName(), ParamWriteSource::Session);
            }
        }
        if (const auto* mon = busBank.getMonitor(0))
        {
            syncNum("mon.level",        mon->getLevelDb());
            syncNum("mon.dim",          mon->getDimEnabled() ? 1.0f : 0.0f);
            syncNum("mon.dim_db",       mon->getDimDb());
            syncNum("mon.mute",         mon->getMute() ? 1.0f : 0.0f);
            syncNum("mon.mono",         mon->getMono() ? 1.0f : 0.0f);
            syncNum("mon.phase_check",  mon->getPhaseCheck() ? 1.0f : 0.0f);
            syncNum("mon.pfl_level",    mon->getPflLevelDb());
            syncNum("mon.source_kind",  static_cast<float>(mon->getSourceKind()));
            syncNum("mon.source_index",    static_cast<float>(mon->getSourceIndex()));
            syncNum("mon.ext_input",       static_cast<float>(mon->getExternalInputPair()));
            syncNum("mon.pfl_dim",         mon->getPflDimEnabled() ? 1.0f : 0.0f);
            syncNum("mon.limiter.enabled", mon->getLimiter().isEnabled() ? 1.0f : 0.0f);
            syncNum("mon.limiter.ceiling", mon->getLimiter().getCeilingDb());
            syncNum("mon.limiter.release", mon->getLimiter().getReleaseMs());
            syncNum("mon.meter.mode",      static_cast<float>(mon->getMeterModeOverride()));
        }

        for (int r = 0; r < AutoDucker::kMaxRules; ++r)
        {
            const auto& rule = ducker.getRule(r);
            const std::string dPrefix = "sys.duck." + std::to_string(r + 1) + ".";
            syncNum(dPrefix + "enabled",     rule.enabled.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
            syncNum(dPrefix + "trigger",     static_cast<float>(rule.triggerChannel.load(std::memory_order_relaxed)));
            syncNum(dPrefix + "use_vad",     rule.useVadTrigger.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
            syncNum(dPrefix + "target_mask", static_cast<float>(rule.targetMask.load(std::memory_order_relaxed)));
            syncNum(dPrefix + "threshold",   rule.thresholdDb.load(std::memory_order_relaxed));
            syncNum(dPrefix + "depth",       rule.depthDb.load(std::memory_order_relaxed));
            syncNum(dPrefix + "attack",      rule.attackMs.load(std::memory_order_relaxed));
            syncNum(dPrefix + "hold",        rule.holdMs.load(std::memory_order_relaxed));
            syncNum(dPrefix + "release",     rule.releaseMs.load(std::memory_order_relaxed));
        }

        syncNum("sys.pdc.enabled",         engine.isPluginDelayCompensationEnabled() ? 1.0f : 0.0f);
        syncNum("sys.meter.mode",          static_cast<float>(engine.getGlobalMeterModeInt()));
        syncNum("sys.meter.vu_ref",        engine.getVuReferenceDb());
        syncNum("sys.solo.sip_allowed",    engine.isSipAllowed() ? 1.0f : 0.0f);
        syncNum("sys.live",                engine.isLiveState() ? 1.0f : 0.0f);
        syncNum("sys.surface.locked",      engine.isSurfaceLocked() ? 1.0f : 0.0f);
        syncNum("sys.talkback.on",         busBank.isTalkbackEnabled() ? 1.0f : 0.0f);
        syncNum("sys.talkback.momentary",  busBank.isTalkbackMomentary() ? 1.0f : 0.0f);
        syncNum("sys.talkback.mic_ch",     static_cast<float>(busBank.getTalkbackMicChannel()));
        syncNum("sys.talkback.level",      busBank.getTalkbackLevelDb());
        syncNum("sys.talkback.to_guests",  busBank.getTalkbackToGuests() ? 1.0f : 0.0f);
        syncNum("sys.talkback.guest_ch",   static_cast<float>(busBank.getTalkbackTargetGuestChannel()));
        syncNum("sys.talkback.to_aux_mask", static_cast<float>(busBank.getTalkbackToAuxMask()));
        syncNum("sys.talkback.to_record",  busBank.getTalkbackToRecord() ? 1.0f : 0.0f);
        syncNum("sys.osc.mode",            static_cast<float>(busBank.getOscillatorMode()));
        syncNum("sys.osc.freq",            busBank.getOscillatorFreqHz());
        syncNum("sys.osc.level",           busBank.getOscillatorLevelDb());
        syncNum("sys.osc.dest",            static_cast<float>(busBank.getOscillatorDest()));

        const auto& alarmMon = engine.getAlarmMonitor();
        syncNum("sys.alarm.dead_air_db",       alarmMon.getDeadAirThresholdDb());
        syncNum("sys.alarm.dead_air_sec",      alarmMon.getDeadAirDurationSec());
        syncNum("sys.alarm.loudness_over_lu",  alarmMon.getLoudnessOverLu());
        syncNum("sys.alarm.loudness_over_sec", alarmMon.getLoudnessDurationSec());
        syncNum("sys.alarm.overload_dbtp",     alarmMon.getOverloadMaxDbTp());
        syncNum("sys.alarm.xrun_count",        static_cast<float>(alarmMon.getXrunBurstThreshold()));
        syncNum("sys.alarm.xrun_window_sec",   alarmMon.getXrunWindowSec());
        syncNum("sys.alarm.beep_enabled",      alarmMon.isMonitorBeepEnabled() ? 1.0f : 0.0f);
    }

    std::optional<std::string> paramIdForV1Command(dsd::control::CommandMethod method,
                                                   int channelIdx0,
                                                   int outputIdx0)
    {
        using CM = dsd::control::CommandMethod;
        const std::string chPfx  = "ch." + std::to_string(channelIdx0 + 1) + ".";
        const std::string outPfx = "out." + std::to_string(outputIdx0 + 1) + ".";

        switch (method)
        {
            case CM::ChannelMute:   return chPfx + "mute";
            case CM::ChannelGain:   return chPfx + "gain";
            case CM::ChannelFader:  return chPfx + "fader";
            case CM::ChannelPan:    return chPfx + "pan";
            case CM::ChannelPfl:    return chPfx + "pfl";
            case CM::ChannelAfl:    return chPfx + "afl";
            case CM::ChannelDm:     return chPfx + "dm";
            case CM::ChannelSolo:   return chPfx + "solo";
            case CM::ChannelOn:     return chPfx + "on";
            case CM::ChannelPhase:  return chPfx + "phase";
            case CM::ChannelMono:   return chPfx + "mono";
            case CM::ChannelHpf:    return chPfx + "hpf.on";
            case CM::ChannelPad:    return chPfx + "pad";
            case CM::ChannelName:   return chPfx + "name";

            case CM::OutputMute:    return outPfx + "mute";
            case CM::OutputFader:   return outPfx + "fader";
            case CM::OutputMonitor: return outPfx + "monitor";
            case CM::OutputName:    return outPfx + "name";

            case CM::RouteEnable:   return outPfx + "send.ch." + std::to_string(channelIdx0 + 1) + ".enabled";
            case CM::RouteGain:     return outPfx + "send.ch." + std::to_string(channelIdx0 + 1) + ".level";
            case CM::RoutePan:      return outPfx + "send.ch." + std::to_string(channelIdx0 + 1) + ".pan";

            case CM::SyncRequest:
            case CM::Unknown:
            default:
                return std::nullopt;
        }
    }

    juce::var serializeDuckingStatusVar(const AudioEngine& engine)
    {
        const auto& ducker = engine.getAutoDucker();
        const auto& chMgr = engine.getChannelManager();
        const int numCh = chMgr.getNumChannels();

        juce::Array<juce::var> rulesArr;
        for (int r = 0; r < AutoDucker::kMaxRules; ++r)
        {
            const auto& rule = ducker.getRule(r);
            const int trigIdx0 = rule.triggerChannel.load(std::memory_order_relaxed);
            const uint32_t mask = rule.targetMask.load(std::memory_order_relaxed);

            std::string trigName = "Unassigned";
            if (trigIdx0 >= 0 && trigIdx0 < numCh)
            {
                if (const auto* tch = chMgr.getChannel(trigIdx0))
                    trigName = "CH " + std::to_string(trigIdx0 + 1) + " " + tch->getName();
            }

            auto rObj = std::make_unique<juce::DynamicObject>();
            rObj->setProperty("rule", r + 1);
            rObj->setProperty("enabled", rule.enabled.load(std::memory_order_relaxed));
            rObj->setProperty("triggerChannel", trigIdx0);
            rObj->setProperty("triggerChannelName", juce::String(trigName));
            rObj->setProperty("useVad", rule.useVadTrigger.load(std::memory_order_relaxed));
            rObj->setProperty("triggered", rule.triggered.load(std::memory_order_relaxed));
            rObj->setProperty("currentGainDb", static_cast<double>(rule.currentGainDb.load(std::memory_order_relaxed)));
            rObj->setProperty("targetMask", static_cast<juce::int64>(mask));
            rObj->setProperty("thresholdDb", static_cast<double>(rule.thresholdDb.load(std::memory_order_relaxed)));
            rObj->setProperty("depthDb", static_cast<double>(rule.depthDb.load(std::memory_order_relaxed)));
            rObj->setProperty("attackMs", static_cast<double>(rule.attackMs.load(std::memory_order_relaxed)));
            rObj->setProperty("holdMs", static_cast<double>(rule.holdMs.load(std::memory_order_relaxed)));
            rObj->setProperty("releaseMs", static_cast<double>(rule.releaseMs.load(std::memory_order_relaxed)));

            juce::Array<juce::var> tgtsArr;
            for (int c = 0; c < numCh && c < 32; ++c)
            {
                if (((mask >> c) & 1u) != 0u && c != trigIdx0)
                {
                    if (const auto* ch = chMgr.getChannel(c))
                    {
                        auto tObj = std::make_unique<juce::DynamicObject>();
                        tObj->setProperty("ch", c + 1);
                        tObj->setProperty("name", juce::String(ch->getName()));
                        tObj->setProperty("gainReductionDb", static_cast<double>(ducker.getChannelDuckDb(c)));
                        tgtsArr.add(juce::var(tObj.release()));
                    }
                }
            }
            rObj->setProperty("targets", juce::var(tgtsArr));
            rulesArr.add(juce::var(rObj.release()));
        }
        return juce::var(rulesArr);
    }
} // namespace dsd

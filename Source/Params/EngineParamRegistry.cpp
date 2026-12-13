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
        void applyChFader(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setFaderDb(v); }
        void applyChPan(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPan(v); }
        void applyChMute(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setMute(v >= 0.5f); }
        void applyChSolo(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setSolo(v >= 0.5f); }
        void applyChPfl(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPfl(v >= 0.5f); }
        void applyChDm(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setDirectMonitor(v >= 0.5f); }
        void applyChOn(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setDisableOutput(v < 0.5f); }
        void applyChPhase(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPhaseInvert(v >= 0.5f); }
        void applyChMono(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setForceMono(v >= 0.5f); }
        void applyChHpf(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setHpfEnabled(v >= 0.5f); }
        void applyChPad(void* p, float v) noexcept { static_cast<AudioChannel*>(p)->setPadEnabled(v >= 0.5f); }
        void applyChName(void* p, const std::string& v) { static_cast<AudioChannel*>(p)->setName(v); }

        void applyOutFader(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setFaderDb(v); }
        void applyOutMute(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setMute(v >= 0.5f); }
        void applyOutMonitor(void* p, float v) noexcept { static_cast<OutputBus*>(p)->setMonitor(v >= 0.5f); }
        void applyOutLimiterEn(void* p, float v) noexcept { static_cast<OutputBus*>(p)->getLimiter().setEnabled(v >= 0.5f); }
        void applyOutLimiterCeil(void* p, float v) noexcept { static_cast<OutputBus*>(p)->getLimiter().setCeilingDb(v); }
        void applyOutLimiterRel(void* p, float v) noexcept { static_cast<OutputBus*>(p)->getLimiter().setReleaseMs(v); }
        void applyOutName(void* p, const std::string& v) { static_cast<OutputBus*>(p)->setName(v); }

        void applyRouteEn(void* p, float v) noexcept { static_cast<RouteMatrixCell*>(p)->enabled.store(v >= 0.5f, std::memory_order_relaxed); }
        void applyRouteGain(void* p, float v) noexcept { static_cast<RouteMatrixCell*>(p)->sendGainDb.store(v, std::memory_order_relaxed); }
        void applyRoutePre(void* p, float v) noexcept { static_cast<RouteMatrixCell*>(p)->preFader.store(v >= 0.5f, std::memory_order_relaxed); }
        void applyRoutePan(void* p, float v) noexcept { static_cast<RouteMatrixCell*>(p)->sendPan.store(v, std::memory_order_relaxed); }

        void applyDuckEn(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->enabled.store(v >= 0.5f, std::memory_order_relaxed); }
        void applyDuckTrig(void* p, float v) noexcept { static_cast<AutoDucker::Rule*>(p)->triggerChannel.store(static_cast<int>(std::llround(v)), std::memory_order_relaxed); }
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

            auto& rack = ch->getPluginRack();
            const int n = rack.getNumPlugins();
            for (int i = 0; i < n; ++i)
            {
                auto* slot = rack.getSlot(i);
                if (slot != nullptr && slot->instance != nullptr && slot->name == targetName)
                {
                    if (auto* bp = dynamic_cast<BuiltInProcessorBase*>(slot->instance.get()))
                        bp->setParameterValue(apvtsId, value);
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
                                 ParamApplyFn fn)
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

            store.registerParam(makeDesc(prefix + "gain",  ParamType::Float, MIN_GAIN_DB,  MAX_GAIN_DB,  0.0f, "dB",   ParamTaper::Linear, 5.0f, RecallClass::Mix, ch, &applyChGain));
            store.registerParam(makeDesc(prefix + "fader", ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix, ch, &applyChFader));
            store.registerParam(makeDesc(prefix + "pan",   ParamType::Float, -1.0f,        1.0f,         0.0f, "pan",  ParamTaper::Linear, 5.0f, RecallClass::Mix, ch, &applyChPan));
            store.registerParam(makeDesc(prefix + "mute",  ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix, ch, &applyChMute));
            store.registerParam(makeDesc(prefix + "solo",  ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Mix, ch, &applyChSolo));
            const uint32_t pflIdx = store.registerParam(makeDesc(prefix + "pfl", ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChPfl));
            const uint32_t dmIdx  = store.registerParam(makeDesc(prefix + "dm",  ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, ch, &applyChDm));
            store.linkExclusiveBoolPair(pflIdx, dmIdx);

            store.registerParam(makeDesc(prefix + "on",     ParamType::Bool, 0.0f, 1.0f, 1.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,        ch, &applyChOn));
            store.registerParam(makeDesc(prefix + "phase",  ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Processing, ch, &applyChPhase));
            store.registerParam(makeDesc(prefix + "mono",   ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Processing, ch, &applyChMono));
            store.registerParam(makeDesc(prefix + "hpf.on", ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Processing, ch, &applyChHpf));
            store.registerParam(makeDesc(prefix + "pad",    ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Processing, ch, &applyChPad));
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
        }

        for (int o = 0; o < numOut; ++o)
        {
            OutputBus* bus = outMgr.getOutput(o);
            const std::string prefix = "out." + std::to_string(o + 1) + ".";

            store.registerParam(makeDesc(prefix + "fader",           ParamType::Float, MIN_FADER_DB, MAX_FADER_DB, 0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Mix,        bus, &applyOutFader));
            store.registerParam(makeDesc(prefix + "mute",            ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Mix,        bus, &applyOutMute));
            store.registerParam(makeDesc(prefix + "monitor",         ParamType::Bool,  0.0f,         1.0f,         (o < 2 ? 1.0f : 0.0f), "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, bus, &applyOutMonitor));
            store.registerParam(makeDesc(prefix + "limiter.enabled", ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, bus, &applyOutLimiterEn));
            store.registerParam(makeDesc(prefix + "limiter.ceiling", ParamType::Float, -12.0f,       0.0f,        -1.0f, "dBTP", ParamTaper::Linear, 5.0f, RecallClass::Processing, bus, &applyOutLimiterCeil));
            store.registerParam(makeDesc(prefix + "limiter.release", ParamType::Float, 5.0f,         1000.0f,    100.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, bus, &applyOutLimiterRel));
            store.registerStringParam(prefix + "name", RecallClass::System, bus ? bus->getName() : "", bus, &applyOutName);

            for (int c = 0; c < numCh; ++c)
            {
                RouteMatrixCell* cell = routing.getRouteCellPtr(c, o);
                const std::string rPrefix = prefix + "send.ch." + std::to_string(c + 1) + ".";

                store.registerParam(makeDesc(rPrefix + "enabled", ParamType::Bool,  0.0f,         1.0f,         (o == 0 ? 1.0f : 0.0f), "bool", ParamTaper::Linear, 0.0f, RecallClass::Routing, cell, &applyRouteEn));
                store.registerParam(makeDesc(rPrefix + "level",   ParamType::Float, MIN_FADER_DB, MAX_GAIN_DB,  0.0f, "dB",   ParamTaper::Fader,  5.0f, RecallClass::Routing, cell, &applyRouteGain));
                store.registerParam(makeDesc(rPrefix + "pre",     ParamType::Bool,  0.0f,         1.0f,         0.0f, "bool", ParamTaper::Linear, 3.0f, RecallClass::Routing, cell, &applyRoutePre));
                store.registerParam(makeDesc(rPrefix + "pan",     ParamType::Float, -1.0f,        1.0f,         0.0f, "pan",  ParamTaper::Linear, 5.0f, RecallClass::Routing, cell, &applyRoutePan));
            }
        }

        for (int r = 0; r < AutoDucker::kMaxRules; ++r)
        {
            AutoDucker::Rule* rule = &ducker.getRule(r);
            const std::string dPrefix = "sys.duck." + std::to_string(r + 1) + ".";

            store.registerParam(makeDesc(dPrefix + "enabled",     ParamType::Bool,  0.0f,    1.0f,      0.0f,   "bool", ParamTaper::Linear, 0.0f, RecallClass::Processing, rule, &applyDuckEn));
            store.registerParam(makeDesc(dPrefix + "trigger",     ParamType::Int,  -1.0f,    31.0f,    -1.0f,   "",     ParamTaper::Linear, 0.0f, RecallClass::Processing, rule, &applyDuckTrig));
            store.registerParam(makeDesc(dPrefix + "target_mask", ParamType::Int,   0.0f,    65535.0f,  0.0f,   "",     ParamTaper::Linear, 0.0f, RecallClass::Processing, rule, &applyDuckMask));
            store.registerParam(makeDesc(dPrefix + "threshold",   ParamType::Float, -60.0f,  0.0f,     -35.0f,  "dB",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckThresh));
            store.registerParam(makeDesc(dPrefix + "depth",       ParamType::Float, -40.0f,  0.0f,     -12.0f,  "dB",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckDepth));
            store.registerParam(makeDesc(dPrefix + "attack",      ParamType::Float, 1.0f,    200.0f,    15.0f,  "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckAttack));
            store.registerParam(makeDesc(dPrefix + "hold",        ParamType::Float, 0.0f,    2000.0f,   250.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckHold));
            store.registerParam(makeDesc(dPrefix + "release",     ParamType::Float, 20.0f,   3000.0f,   500.0f, "ms",   ParamTaper::Linear, 5.0f, RecallClass::Processing, rule, &applyDuckRelease));
        }

        store.registerParam(makeDesc("sys.pdc.enabled", ParamType::Bool, 0.0f, 1.0f, 0.0f, "bool", ParamTaper::Linear, 0.0f, RecallClass::System, &engine, &applySysPdcEn));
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
            syncNum(prefix + "hpf.on", ch->getHpfEnabled() ? 1.0f : 0.0f);
            syncNum(prefix + "pad",    ch->getPadEnabled() ? 1.0f : 0.0f);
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
            syncNum(prefix + "limiter.enabled", bus->getLimiter().isEnabled() ? 1.0f : 0.0f);
            syncNum(prefix + "limiter.ceiling", bus->getLimiter().getCeilingDb());
            syncNum(prefix + "limiter.release", bus->getLimiter().getReleaseMs());
            store.syncStringWithoutApply(prefix + "name", bus->getName(), ParamWriteSource::Session);

            for (int c = 0; c < chMgr.getNumChannels(); ++c)
            {
                const std::string rPrefix = prefix + "send.ch." + std::to_string(c + 1) + ".";
                syncNum(rPrefix + "enabled", routing.isRouteEnabled(c, o) ? 1.0f : 0.0f);
                syncNum(rPrefix + "level",   routing.getRouteGainDb(c, o));
                syncNum(rPrefix + "pre",     routing.isRoutePreFader(c, o) ? 1.0f : 0.0f);
                syncNum(rPrefix + "pan",     routing.getRoutePan(c, o));
            }
        }

        for (int r = 0; r < AutoDucker::kMaxRules; ++r)
        {
            const auto& rule = ducker.getRule(r);
            const std::string dPrefix = "sys.duck." + std::to_string(r + 1) + ".";
            syncNum(dPrefix + "enabled",     rule.enabled.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
            syncNum(dPrefix + "trigger",     static_cast<float>(rule.triggerChannel.load(std::memory_order_relaxed)));
            syncNum(dPrefix + "target_mask", static_cast<float>(rule.targetMask.load(std::memory_order_relaxed)));
            syncNum(dPrefix + "threshold",   rule.thresholdDb.load(std::memory_order_relaxed));
            syncNum(dPrefix + "depth",       rule.depthDb.load(std::memory_order_relaxed));
            syncNum(dPrefix + "attack",      rule.attackMs.load(std::memory_order_relaxed));
            syncNum(dPrefix + "hold",        rule.holdMs.load(std::memory_order_relaxed));
            syncNum(dPrefix + "release",     rule.releaseMs.load(std::memory_order_relaxed));
        }

        syncNum("sys.pdc.enabled", engine.isPluginDelayCompensationEnabled() ? 1.0f : 0.0f);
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
} // namespace dsd

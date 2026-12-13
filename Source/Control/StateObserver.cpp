#include "Control/StateObserver.h"
#include "Control/DSDCPSerializer.h"
#include "Audio/AudioEngine.h"
#include "Params/EngineParamRegistry.h"
#include "Session/PresetManager.h"
#include "Output/OutputManager.h"
#include "Output/OutputBus.h"
#include "Channel/ChannelManager.h"
#include "Channel/AudioChannel.h"
#include "Graph/MixerBusBank.h"
#include <chrono>
#include <unordered_map>

namespace dsd::control
{
    namespace
    {
        const char* sourceTagString(ParamWriteSource s) noexcept
        {
            switch (s)
            {
                case ParamWriteSource::UI:         return "ui";
                case ParamWriteSource::Network:    return "network";
                case ParamWriteSource::Snapshot:   return "snapshot";
                case ParamWriteSource::Automation: return "automation";
                case ParamWriteSource::Session:    return "session";
                case ParamWriteSource::Internal:
                default:                           return "internal";
            }
        }
    }

    StateObserver::StateObserver(AudioEngine& engine, int timerHz)
        : engine_(engine), timerHz_(std::max(1, timerHz))
    {
        lastSnapshot_ = captureSnapshot(engine_);
        lastPresetEpoch_ = engine_.getPresetManager().getPresetChangeEpoch();
        engine_.getParamStore().addListener(this);
    }

    StateObserver::~StateObserver()
    {
        stop();
        engine_.getParamStore().removeListener(this);
    }

    void StateObserver::start()
    {
        std::lock_guard<std::mutex> lock(threadMutex_);
        if (running_)
            return;

        if (observerThread_.joinable())
            observerThread_.join();

        running_ = true;
        immediatePollRequested_ = false;
        observerThread_ = std::thread([this] { runLoop(); });
    }

    void StateObserver::stop()
    {
        {
            std::lock_guard<std::mutex> lock(threadMutex_);
            running_ = false;
            wakeCv_.notify_all();
        }

        if (observerThread_.joinable() && observerThread_.get_id() != std::this_thread::get_id())
            observerThread_.join();
    }

    void StateObserver::notifyPollNow()
    {
        std::lock_guard<std::mutex> lock(threadMutex_);
        if (running_)
        {
            immediatePollRequested_ = true;
            wakeCv_.notify_one();
        }
    }

    void StateObserver::setTimerHz(int hz)
    {
        timerHz_.store(std::max(1, hz), std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(threadMutex_);
        if (running_)
            wakeCv_.notify_one();
    }

    void StateObserver::addListener(Listener* l)
    {
        std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
        if (l != nullptr && std::find(listeners_.begin(), listeners_.end(), l) == listeners_.end())
            listeners_.push_back(l);
    }

    void StateObserver::removeListener(Listener* l)
    {
        std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
        listeners_.erase(std::remove(listeners_.begin(), listeners_.end(), l), listeners_.end());
    }

    std::vector<juce::String> StateObserver::pollState()
    {
        auto current = captureSnapshot(engine_);
        std::vector<juce::String> events;

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            events = diffSnapshots(lastSnapshot_, current);
            if (!events.empty())
                lastSnapshot_ = std::move(current);
        }

        if (!events.empty())
        {
            std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
            for (auto* l : listeners_)
            {
                if (l != nullptr)
                    l->onStateEvents(events);
            }
        }

        return events;
    }

    void StateObserver::setSystemTelemetryProvider(std::function<juce::var()> provider)
    {
        std::lock_guard<std::mutex> lock(v2Mutex_);
        systemTelemetryProvider_ = std::move(provider);
    }

    void StateObserver::onParamsChanged(const std::vector<ParamChangeEvent>& changes)
    {
        if (changes.empty())
            return;
        std::lock_guard<std::mutex> lock(v2Mutex_);
        if (pendingParamChanges_.size() > 8192)
            pendingParamChanges_.erase(pendingParamChanges_.begin(),
                                         pendingParamChanges_.begin() + 4096);
        pendingParamChanges_.insert(pendingParamChanges_.end(), changes.begin(), changes.end());
    }

    std::vector<juce::String> StateObserver::pollV2Events(bool forcePeriodic)
    {
        engine_.getParamStore().flushDirtyNotifications();
        std::vector<juce::String> v2Events;

        // 1. Coalesced "param" event with source tags (CTRL 4.5)
        std::vector<ParamChangeEvent> batch;
        std::function<juce::var()> extraProvider;
        {
            std::lock_guard<std::mutex> lock(v2Mutex_);
            batch.swap(pendingParamChanges_);
            extraProvider = systemTelemetryProvider_;
        }

        if (!batch.empty())
        {
            // Keep latest value/source per parameter ID within the 60 Hz coalesce window.
            std::vector<ParamChangeEvent> coalesced;
            std::unordered_map<std::string, size_t> posMap;
            coalesced.reserve(batch.size());
            for (const auto& ev : batch)
            {
                auto it = posMap.find(ev.id);
                if (it != posMap.end())
                    coalesced[it->second] = ev;
                else
                {
                    posMap.emplace(ev.id, coalesced.size());
                    coalesced.push_back(ev);
                }
            }

            juce::Array<juce::var> changesArr;
            ParamWriteSource batchSource = coalesced.back().source;
            const auto& store = engine_.getParamStore();
            for (const auto& ev : coalesced)
            {
                auto item = std::make_unique<juce::DynamicObject>();
                item->setProperty("id", juce::String(ev.id));
                const auto descOpt = store.getDescriptor(ev.index);
                if (descOpt.has_value() && descOpt->type == ParamType::Bool)
                    item->setProperty("value", ev.value >= 0.5f);
                else if (descOpt.has_value() && descOpt->type == ParamType::Int)
                    item->setProperty("value", static_cast<int>(std::llround(ev.value)));
                else
                    item->setProperty("value", ev.value);
                item->setProperty("source", juce::String(sourceTagString(ev.source)));
                changesArr.add(juce::var(item.release()));
            }

            auto payload = std::make_unique<juce::DynamicObject>();
            payload->setProperty("changes", changesArr);
            v2Events.push_back(serialiseV2Event("param", sourceTagString(batchSource), juce::var(payload.release())));
        }

        // 2. "preset" event on change
        const uint64_t curPresetEpoch = engine_.getPresetManager().getPresetChangeEpoch();
        bool presetChanged = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (curPresetEpoch != lastPresetEpoch_)
            {
                lastPresetEpoch_ = curPresetEpoch;
                presetChanged = true;
            }
        }
        if (presetChanged)
        {
            const auto& pm = engine_.getPresetManager();
            auto payload = std::make_unique<juce::DynamicObject>();
            payload->setProperty("activeId", juce::String(pm.getActivePresetId()));
            payload->setProperty("activeName", juce::String(pm.getActivePresetName()));
            payload->setProperty("modified", pm.isActivePresetModified());
            v2Events.push_back(serialiseV2Event("preset", "snapshot", juce::var(payload.release())));
        }

        const auto nowMs = juce::Time::getMillisecondCounter();

        // 3. "loudness" periodic telemetry
        if (forcePeriodic || loudnessTelemetryEnabled_.load(std::memory_order_relaxed))
        {
            bool due = forcePeriodic;
            if (!due)
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                if (nowMs - lastLoudnessTimeMs_ >= 500u)
                {
                    lastLoudnessTimeMs_ = nowMs;
                    due = true;
                }
            }
            if (due)
            {
                auto busesObj = std::make_unique<juce::DynamicObject>();
                auto addLoudness = [&](const juce::String& name, const LoudnessMeter& lm, float targetLufs)
                {
                    auto bObj = std::make_unique<juce::DynamicObject>();
                    bObj->setProperty("momentaryLufs", lm.getMomentaryLufs());
                    bObj->setProperty("shortTermLufs", lm.getShortTermLufs());
                    bObj->setProperty("integratedLufs", lm.getIntegratedLufs());
                    bObj->setProperty("lraLu", lm.getLoudnessRangeLu());
                    bObj->setProperty("truePeakDb", lm.getTruePeakMaxDb());
                    bObj->setProperty("targetLufs", targetLufs);
                    bObj->setProperty("gateState", juce::String(toString(lm.getGateState())));
                    bObj->setProperty("paused", lm.isPaused());
                    bObj->setProperty("scale", juce::String(toString(lm.getEbuScale())));
                    bObj->setProperty("relative", lm.isRelativeMode());
                    busesObj->setProperty(name, juce::var(bObj.release()));
                };

                const auto& outMgr = engine_.getOutputManager();
                for (int o = 0; o < outMgr.getNumOutputs(); ++o)
                {
                    if (const auto* bus = outMgr.getOutput(o))
                        addLoudness("out." + juce::String(o + 1), bus->getLoudnessMeter(), bus->getLoudnessTargetLufs());
                }
                const auto& busBank = engine_.getBusBank();
                if (const auto* mst = busBank.getMaster(0))
                    addLoudness("master", mst->getLoudnessMeter(), mst->getLoudnessTargetLufs());
                for (int m = 0; m < busBank.getNumMatrices(); ++m)
                {
                    if (const auto* mtx = busBank.getMatrix(m))
                        addLoudness("mtx." + juce::String(m + 1), mtx->getLoudnessMeter(), mtx->getLoudnessTargetLufs());
                }
                const auto& chMgr = engine_.getChannelManager();
                for (int c = 0; c < chMgr.getNumChannels(); ++c)
                {
                    if (const auto* ch = chMgr.getChannel(c); ch != nullptr && ch->isLoudnessEnabled())
                        addLoudness("ch." + juce::String(c + 1), ch->getLoudnessMeter(), ch->getLoudnessTargetLufs());
                }

                auto payload = std::make_unique<juce::DynamicObject>();
                payload->setProperty("buses", juce::var(busesObj.release()));
                v2Events.push_back(serialiseV2Event("loudness", "internal", juce::var(payload.release())));
            }
        }

        // 4. "system" telemetry every 1 s or on lock/undo change (CTRL 4.6, BCAST 10)
        if (forcePeriodic || systemTelemetryEnabled_.load(std::memory_order_relaxed))
        {
            const uint64_t curLockEpoch = engine_.getSurfaceLockEpoch();
            const uint64_t curUndoEpoch = engine_.getUndoManager().getEpoch();
            bool due = forcePeriodic;
            if (!due)
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                if ((nowMs - lastSystemTimeMs_ >= 1000u)
                    || curLockEpoch != lastLockEpoch_
                    || curUndoEpoch != lastUndoEpoch_)
                {
                    lastSystemTimeMs_ = nowMs;
                    lastLockEpoch_ = curLockEpoch;
                    lastUndoEpoch_ = curUndoEpoch;
                    due = true;
                }
            }
            if (due)
            {
                engine_.getSnapshotEngine().drainEventsNonRt();
                const auto& stats = engine_.getPerformanceStats();
                const auto recallStats = engine_.getSnapshotEngine().getRecallLatencySummary();
                const auto commandStats = engine_.getSnapshotEngine().getCommandLatencySummary();
                const double sr = engine_.getCurrentSampleRate();
                const auto latencySummary = engine_.getConsoleLatencySummary();
                const auto undoSt = engine_.getUndoManager().getStatus();

                auto sysObj = std::make_unique<juce::DynamicObject>();
                sysObj->setProperty("sampleRate", sr);
                sysObj->setProperty("blockSize", engine_.getCurrentBlockSize());
                sysObj->setProperty("dspLoadPercent", static_cast<double>(stats.currentLoadPercent.load(std::memory_order_relaxed)));
                sysObj->setProperty("xrunCount", static_cast<juce::int64>(stats.deadlineMissCount.load(std::memory_order_relaxed)));
                sysObj->setProperty("surfaceLocked", engine_.isSurfaceLocked());
                sysObj->setProperty("liveState", engine_.isLiveState());
                sysObj->setProperty("canUndo", undoSt.canUndo);
                sysObj->setProperty("canRedo", undoSt.canRedo);
                sysObj->setProperty("undoCount", undoSt.undoCount);
                sysObj->setProperty("redoCount", undoSt.redoCount);
                sysObj->setProperty("undoLabel", juce::String(undoSt.undoLabel));
                sysObj->setProperty("redoLabel", juce::String(undoSt.redoLabel));
                sysObj->setProperty("latency", serialiseLatencyReportVar(latencySummary));
                sysObj->setProperty("recallHistogram", serialiseLatencyHistogramVar(recallStats));
                sysObj->setProperty("commandHistogram", serialiseLatencyHistogramVar(commandStats));

                juce::Array<juce::var> delayArr;
                const auto& busBank = engine_.getBusBank();
                for (int m = 0; m < busBank.getNumMatrices(); ++m)
                {
                    if (const auto* mtx = busBank.getMatrix(m))
                    {
                        auto dObj = std::make_unique<juce::DynamicObject>();
                        dObj->setProperty("bus", juce::String("mtx.") + juce::String(m + 1));
                        dObj->setProperty("name", juce::String(mtx->getName()));
                        dObj->setProperty("targetSec", mtx->getBroadcastDelay().getTargetSeconds());
                        dObj->setProperty("currentSec", mtx->getBroadcastDelay().getCurrentDelaySeconds());
                        dObj->setProperty("dumpSec", mtx->getBroadcastDelay().getDefaultDumpSeconds());
                        dObj->setProperty("catchingUp", mtx->getBroadcastDelay().isCatchingUp());
                        delayArr.add(juce::var(dObj.release()));
                    }
                }
                sysObj->setProperty("broadcastDelay", juce::var(delayArr));
                sysObj->setProperty("ducking", serializeDuckingStatusVar(engine_));

                juce::Array<juce::var> activeAlarmsArr;
                for (const auto& id : AlarmMonitor::maskToIds(engine_.getAlarmMonitor().getActiveMask()))
                    activeAlarmsArr.add(juce::String(id));
                sysObj->setProperty("activeAlarms", activeAlarmsArr);
                sysObj->setProperty("alarmBeepEnabled", engine_.getAlarmMonitor().isMonitorBeepEnabled());
                {
                    const auto rst = engine_.getRecorder().getStatusSnapshot();
                    auto recObj = std::make_unique<juce::DynamicObject>();
                    recObj->setProperty("recording", rst.recording);
                    recObj->setProperty("replayEnabled", rst.replayEnabled);
                    recObj->setProperty("replaySeconds", rst.replaySeconds);
                    recObj->setProperty("replayBufferedFrames", static_cast<juce::int64>(rst.replayBufferedFrames));
                    recObj->setProperty("diskSlowAlarm", rst.diskSlowAlarm);
                    recObj->setProperty("format", juce::String(toString(rst.format)));
                    recObj->setProperty("framesWritten", static_cast<juce::int64>(rst.framesWritten));
                    recObj->setProperty("ringOverruns", static_cast<juce::int64>(rst.ringOverruns));
                    recObj->setProperty("isRf64", rst.isRf64);
                    recObj->setProperty("wavPath", juce::String(rst.wavPath));
                    recObj->setProperty("csvPath", juce::String(rst.csvPath));
                    recObj->setProperty("markerCount", static_cast<int>(rst.markers.size()));
                    sysObj->setProperty("recording", juce::var(recObj.release()));
                }

                if (extraProvider)
                {
                    const auto extra = extraProvider();
                    if (auto* eObj = extra.getDynamicObject())
                    {
                        for (const auto& prop : eObj->getProperties())
                            sysObj->setProperty(prop.name, prop.value);
                    }
                }

                v2Events.push_back(serialiseV2Event("system", "internal", juce::var(sysObj.release())));
            }
        }

        // 5. "alarm" event on transitions (SPEC_BROADCAST 8, M6-06)
        {
            uint32_t alarmMask = 0u;
            std::vector<AlarmEventEntry> transitions;
            const auto wallMs = static_cast<int64_t>(juce::Time::currentTimeMillis());
            if (engine_.getAlarmMonitor().pollTransitionsNonRt(wallMs, alarmMask, transitions))
            {
                juce::Array<juce::var> activeArr;
                for (const auto& id : AlarmMonitor::maskToIds(alarmMask))
                    activeArr.add(juce::String(id));

                juce::Array<juce::var> transArr;
                for (const auto& tr : transitions)
                {
                    auto tObj = std::make_unique<juce::DynamicObject>();
                    tObj->setProperty("kind", juce::String(alarmKindId(tr.kind)));
                    tObj->setProperty("label", juce::String(alarmKindLabel(tr.kind)));
                    tObj->setProperty("active", tr.active);
                    tObj->setProperty("message", juce::String(tr.message));
                    tObj->setProperty("timestampMs", static_cast<juce::int64>(tr.timestampMs));
                    transArr.add(juce::var(tObj.release()));
                }

                auto aPayload = std::make_unique<juce::DynamicObject>();
                aPayload->setProperty("active", alarmMask != 0u);
                aPayload->setProperty("activeAlarms", activeArr);
                aPayload->setProperty("transitions", transArr);
                aPayload->setProperty("beepEnabled", engine_.getAlarmMonitor().isMonitorBeepEnabled());
                v2Events.push_back(serialiseV2Event("alarm", "internal", juce::var(aPayload.release())));
            }
        }

        // 6. "rec" event on recording/replay/marker epoch change (SPEC_BROADCAST 9, M6-07)
        {
            const uint64_t curRecEpoch = engine_.getRecorder().getStateEpoch();
            bool recChanged = false;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                if (curRecEpoch != lastRecEpoch_)
                {
                    lastRecEpoch_ = curRecEpoch;
                    recChanged = true;
                }
            }
            if (recChanged || forcePeriodic)
            {
                const auto rst = engine_.getRecorder().getStatusSnapshot();
                auto recObj = std::make_unique<juce::DynamicObject>();
                recObj->setProperty("recording", rst.recording);
                recObj->setProperty("replayEnabled", rst.replayEnabled);
                recObj->setProperty("replaySeconds", rst.replaySeconds);
                recObj->setProperty("replayBufferedFrames", static_cast<juce::int64>(rst.replayBufferedFrames));
                recObj->setProperty("diskSlowAlarm", rst.diskSlowAlarm);
                recObj->setProperty("format", juce::String(toString(rst.format)));
                recObj->setProperty("framesWritten", static_cast<juce::int64>(rst.framesWritten));
                recObj->setProperty("ringOverruns", static_cast<juce::int64>(rst.ringOverruns));
                recObj->setProperty("isRf64", rst.isRf64);
                recObj->setProperty("wavPath", juce::String(rst.wavPath));
                recObj->setProperty("csvPath", juce::String(rst.csvPath));
                recObj->setProperty("markerCount", static_cast<int>(rst.markers.size()));
                if (!rst.markers.empty())
                    recObj->setProperty("lastMarker", juce::String(rst.markers.back().label));
                v2Events.push_back(serialiseV2Event("rec", "internal", juce::var(recObj.release())));
            }
        }

        if (!v2Events.empty())
        {
            std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
            for (auto* l : listeners_)
            {
                if (l != nullptr)
                    l->onV2Events(v2Events);
            }
        }

        return v2Events;
    }

    juce::String StateObserver::pollMeters()
    {
        auto metersJson = makeMetersEventJson(engine_);
        std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
        for (auto* l : listeners_)
        {
            if (l != nullptr)
                l->onMeterEvent(metersJson);
        }
        return metersJson;
    }

    juce::String StateObserver::getFullSyncJson() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return makeSyncJson(lastSnapshot_);
    }

    juce::var StateObserver::getFullSyncVar() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return makeSyncVar(lastSnapshot_);
    }

    MixerStateSnapshot StateObserver::getLastSnapshot() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return lastSnapshot_;
    }

    void StateObserver::runLoop()
    {
        for (;;)
        {
            pollState();
            pollV2Events(false);

            if (meteringEnabled_.load(std::memory_order_relaxed))
            {
                const auto now = juce::Time::getMillisecondCounter();
                const auto intervalMs = static_cast<juce::uint32>(
                    std::max(DSDCP_METER_MIN_INTERVAL_MS, meterIntervalMs_.load(std::memory_order_relaxed)));

                bool due = false;
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    if (now - lastMeterTimeMs_ >= intervalMs)
                    {
                        lastMeterTimeMs_ = now;
                        due = true;
                    }
                }
                if (due)
                    pollMeters();
            }

            std::unique_lock<std::mutex> lock(threadMutex_);
            if (!running_)
                break;

            const int hz = std::max(1, timerHz_.load(std::memory_order_relaxed));
            const auto period = std::chrono::milliseconds(std::max(1, 1000 / hz));
            wakeCv_.wait_for(lock, period, [this]()
            {
                return !running_ || immediatePollRequested_;
            });
            immediatePollRequested_ = false;
            if (!running_)
                break;
        }
    }

} // namespace dsd::control

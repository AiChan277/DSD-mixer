#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "Audio/AudioTypes.h"
#include "Audio/AlarmMonitor.h"
#include "Audio/MultitrackRecorder.h"
#include "Audio/EpochReclaimer.h"
#include "Session/UndoManager.h"
#include "Channel/ChannelManager.h"
#include "Scheduler/DSPScheduler.h"
#include "Routing/RoutingEngine.h"
#include "Routing/AutoDucker.h"
#include "Output/OutputManager.h"
#include "Graph/GraphCompiler.h"
#include "Graph/MixerBusBank.h"
#include "Params/ParamStore.h"
#include "Params/SnapshotEngine.h"
#include "Audio/WindowAudioCapture.h"
#include "Audio/BlockTimingHistogram.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace dsd
{
    struct PathLatencyBreakdown
    {
        int channelIndex{0};
        int outputIndex{0};
        double sampleRate{DEFAULT_SAMPLE_RATE};

        int deviceInputLatencySamples{0};
        int captureFifoSamples{0};
        int blockSamples{0};
        int pluginLatencySamples{0};
        int pdcLatencySamples{0};
        int limiterLookAheadSamples{0};
        int outputFifoSamples{0};
        int deviceOutputLatencySamples{0};
        int userDelaySamples{0};

        bool isRouted{false};
        bool hasSecondaryInputBridge{false};
        bool hasSecondaryOutputBridge{false};
        bool hasAppCapture{false};

        int totalSamples() const noexcept
        {
            return deviceInputLatencySamples
                 + captureFifoSamples
                 + blockSamples
                 + pluginLatencySamples
                 + pdcLatencySamples
                 + limiterLookAheadSamples
                 + outputFifoSamples
                 + deviceOutputLatencySamples
                 + userDelaySamples;
        }

        double samplesToMs(int samples) const noexcept
        {
            return (sampleRate > 0.0) ? (static_cast<double>(samples) * 1000.0 / sampleRate) : 0.0;
        }

        double totalMs() const noexcept { return samplesToMs(totalSamples()); }
        double deviceInputLatencyMs() const noexcept { return samplesToMs(deviceInputLatencySamples); }
        double captureFifoMs() const noexcept { return samplesToMs(captureFifoSamples); }
        double blockMs() const noexcept { return samplesToMs(blockSamples); }
        double pluginLatencyMs() const noexcept { return samplesToMs(pluginLatencySamples); }
        double pdcLatencyMs() const noexcept { return samplesToMs(pdcLatencySamples); }
        double limiterLookAheadMs() const noexcept { return samplesToMs(limiterLookAheadSamples); }
        double outputFifoMs() const noexcept { return samplesToMs(outputFifoSamples); }
        double deviceOutputLatencyMs() const noexcept { return samplesToMs(deviceOutputLatencySamples); }
        double userDelayMs() const noexcept { return samplesToMs(userDelaySamples); }
    };

    struct ConsoleLatencySummary
    {
        PathLatencyBreakdown headlinePath;
        std::vector<PathLatencyBreakdown> paths;
        int minTotalSamples{0};
        int maxTotalSamples{0};
        bool hasActiveRoutes{false};
    };

    class PresetManager;

    class AudioEngine : public juce::AudioIODeviceCallback
    {
    public:
        AudioEngine();
        ~AudioEngine() override;

        void prepare(double sampleRate, int maxBlockSize, int numInputs = 2);
        void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
        void audioDeviceStopped() override;
        void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                              int numInputChannels,
                                              float* const* outputChannelData,
                                              int numOutputChannels,
                                              int numSamples,
                                              const juce::AudioIODeviceCallbackContext& context) override;

        ChannelManager& getChannelManager() noexcept { return channelManager; }
        const ChannelManager& getChannelManager() const noexcept { return channelManager; }

        DSPScheduler& getScheduler() noexcept { return dspScheduler; }
        const DSPScheduler& getScheduler() const noexcept { return dspScheduler; }

        RoutingEngine& getRoutingEngine() noexcept { return routingEngine; }
        const RoutingEngine& getRoutingEngine() const noexcept { return routingEngine; }

        AutoDucker& getAutoDucker() noexcept { return autoDucker; }
        const AutoDucker& getAutoDucker() const noexcept { return autoDucker; }

        OutputManager& getOutputManager() noexcept { return outputManager; }
        const OutputManager& getOutputManager() const noexcept { return outputManager; }

        MixerBusBank& getBusBank() noexcept { return busBank; }
        const MixerBusBank& getBusBank() const noexcept { return busBank; }

        AlarmMonitor& getAlarmMonitor() noexcept { return alarmMonitor; }
        const AlarmMonitor& getAlarmMonitor() const noexcept { return alarmMonitor; }

        MultitrackRecorder& getRecorder() noexcept { return recorder; }
        const MultitrackRecorder& getRecorder() const noexcept { return recorder; }

        ParamStore& getParamStore() noexcept { return paramStore; }
        const ParamStore& getParamStore() const noexcept { return paramStore; }

        SnapshotEngine& getSnapshotEngine() noexcept { return snapshotEngine; }
        const SnapshotEngine& getSnapshotEngine() const noexcept { return snapshotEngine; }

        PresetManager& getPresetManager() noexcept { return *presetManager; }
        const PresetManager& getPresetManager() const noexcept { return *presetManager; }

        UndoManager& getUndoManager() noexcept { return undoManager; }
        const UndoManager& getUndoManager() const noexcept { return undoManager; }
        bool undo(std::string& outLabel) { return undoManager.undo(*this, outLabel); }
        bool redo(std::string& outLabel) { return undoManager.redo(*this, outLabel); }

        uint64_t getProcessedSampleCount() const noexcept { return processedSamplePos.load(std::memory_order_acquire); }

        EnginePerformanceStats& getPerformanceStats() noexcept { return perfStats; }

        // Distribution of callback processing time vs. deadline (p95 / p99).
        const BlockTimingHistogram& getBlockTimingHistogram() const noexcept { return blockTimingHistogram; }
        const EnginePerformanceStats& getPerformanceStats() const noexcept { return perfStats; }

        double getCurrentSampleRate() const noexcept { return currentSampleRate; }
        int getCurrentBlockSize() const noexcept { return currentBlockSize; }
        int getPreparedInputBufferSamples() const noexcept { return tempInputBuffer.getNumSamples(); }

        void setAudioCallbackActive(bool active) noexcept { audioCallbackActive.store(active, std::memory_order_release); }
        bool isAudioCallbackActive() const noexcept { return audioCallbackActive.load(std::memory_order_acquire); }

        std::vector<CaptureDiagnostics> getActiveCaptureDiagnostics() const;
        double getEstimatedOutputLatencyMs() const noexcept;
        double getDspBlockMs() const noexcept;
        void setPrimaryDeviceLatencies(int inputLatencySamples, int outputLatencySamples) noexcept;
        int getPrimaryDeviceInputLatencySamples() const noexcept { return primaryDeviceInputLatencySamples.load(std::memory_order_relaxed); }
        int getPrimaryDeviceOutputLatencySamples() const noexcept { return primaryDeviceOutputLatencySamples.load(std::memory_order_relaxed); }
        PathLatencyBreakdown getPathLatencyBreakdown(int channelIndex, int outputIndex) const;
        ConsoleLatencySummary getConsoleLatencySummary() const;
        double getDspExecutionTimeMs() const noexcept { return perfStats.processingTimeMs.load(std::memory_order_relaxed); }

        // Plugin delay compensation across all channels (off by default: it
        // adds the largest plugin latency to every channel).
        void setPluginDelayCompensationEnabled(bool enabled);
        bool isPluginDelayCompensationEnabled() const noexcept { return pdcEnabled.load(std::memory_order_relaxed); }
        int getCompensatedLatencySamples() const noexcept { return pdcLatencySamples.load(std::memory_order_relaxed); }

        // Solo-In-Place setup guard & LIVE interlock (D6: SIP off by default, never active when LIVE).
        void setSipAllowed(bool allowed) noexcept { sipAllowed.store(allowed, std::memory_order_relaxed); }
        bool isSipAllowed() const noexcept { return sipAllowed.load(std::memory_order_relaxed); }
        void setLiveState(bool live) noexcept { liveState.store(live, std::memory_order_relaxed); }
        bool isLiveState() const noexcept { return liveState.load(std::memory_order_relaxed); }
        void setSurfaceLocked(bool locked) noexcept
        {
            const bool prev = surfaceLocked.exchange(locked, std::memory_order_acq_rel);
            if (prev != locked)
                surfaceLockEpoch.fetch_add(1, std::memory_order_release);
        }
        bool isSurfaceLocked() const noexcept { return surfaceLocked.load(std::memory_order_acquire); }
        uint64_t getSurfaceLockEpoch() const noexcept { return surfaceLockEpoch.load(std::memory_order_acquire); }
        bool isEffectiveSipEnabled() const noexcept
        {
            return sipAllowed.load(std::memory_order_relaxed) && !liveState.load(std::memory_order_relaxed);
        }

        // Global meter ballistics mode & 0 VU reference (BCAST 4.3).
        void setGlobalMeterMode(MeterMode mode) noexcept
        {
            globalMeterModeInt.store(std::clamp(static_cast<int>(mode), kMinMeterModeInt, kMaxMeterModeInt),
                                     std::memory_order_relaxed);
            forEachMeterTarget([mode](auto* target) { target->setGlobalMeterMode(mode); });
        }
        MeterMode getGlobalMeterMode() const noexcept
        {
            return static_cast<MeterMode>(std::clamp(globalMeterModeInt.load(std::memory_order_relaxed),
                                                     kMinMeterModeInt, kMaxMeterModeInt));
        }
        int getGlobalMeterModeInt() const noexcept { return globalMeterModeInt.load(std::memory_order_relaxed); }
        void setVuReferenceDb(float refDbfs) noexcept
        {
            const float clamped = std::clamp(refDbfs, -24.0f, -12.0f);
            vuReferenceDbfs.store(clamped, std::memory_order_relaxed);
            forEachMeterTarget([clamped](auto* target) { target->setVuReferenceDb(clamped); });
        }
        float getVuReferenceDb() const noexcept { return vuReferenceDbfs.load(std::memory_order_relaxed); }

        // Signal graph compilation & RCU plan publishing (ARCH 5.2, RT-2)
        GraphCompileResult publishSignalGraph(const SignalGraph& graph);
        bool rebuildAndPublishMixerGraph();
        void initializeV2Defaults();
        bool isV2GraphActive() const noexcept { return v2GraphActive.load(std::memory_order_relaxed); }
        uint64_t getActivePlanVersion() const noexcept { return activePlanVersion.load(std::memory_order_acquire); }
        size_t getRetiredPlanCount() const { return planReclaimer.getRetiredCount(); }

        uint64_t allocateNextPlanVersion() noexcept { return nextPlanVersion.fetch_add(1, std::memory_order_relaxed); }
        ExecutionPlan* swapExecutionPlanFromAudioThread(ExecutionPlan* newPlan) noexcept;
        void retireOldExecutionPlanNonRt(ExecutionPlan* oldPlan);

        template <typename Fn>
        void withActiveExecutionPlan(Fn&& fn) const
        {
            EpochReclaimer::ReaderGuard guard(planReclaimer);
            fn(activePlan.load(std::memory_order_acquire));
        }

        void setCaptureLatencyMode(CaptureLatencyMode mode);
        CaptureLatencyMode getCaptureLatencyMode() const noexcept;

        int getActiveWorkerCount() const noexcept { return dspScheduler.getActiveWorkerCount(); }
        int getMaxWorkerCount() const noexcept { return dspScheduler.getMaxWorkers(); }
        float getSchedulerEmaLoad() const noexcept { return dspScheduler.getEmaLoadRatio(); }

        void resetPerformanceMetrics() noexcept
        {
            perfStats.resetMetrics();
            blockTimingHistogram.reset();
        }

        void reclaimRetiredResources()
        {
            std::lock_guard<std::mutex> lock(reclaimMutex);
            outputManager.reclaimRetiredSinks();
            channelManager.reclaimRetiredSources();
            snapshotEngine.drainEventsNonRt();
            snapshotEngine.reclaimRetiredSnapshots(*this);
            planReclaimer.reclaimReady();
            pollAppCaptureRebindIfDue(500);
            pollAssignedDeviceHealth();
        }

        // Rebind any channel waiting for a delayed/restarted application capture target (M1-09, B10)
        int pollAppCaptureRebind();
        int pollAppCaptureRebindIfDue(juce::uint32 minIntervalMs = 500);
        void pollAssignedDeviceHealth();

        // UI layout state persisted in session for local UI link (CTRL 4.7, M5-03)
        void setUiLayoutJson(const std::string& json)
        {
            std::lock_guard<std::mutex> lock(uiLayoutMutex);
            uiLayoutJson = json.empty() ? std::string("{}") : json;
        }
        std::string getUiLayoutJson() const
        {
            std::lock_guard<std::mutex> lock(uiLayoutMutex);
            return uiLayoutJson;
        }

    private:
        mutable EpochReclaimer planReclaimer;
        std::atomic<ExecutionPlan*> activePlan{nullptr};
        std::mutex graphControlMutex;
        std::atomic<uint64_t> nextPlanVersion{1};
        std::atomic<uint64_t> activePlanVersion{0};

        ChannelManager channelManager;
        DSPScheduler   dspScheduler;
        RoutingEngine  routingEngine;
        AutoDucker     autoDucker;
        OutputManager      outputManager;
        MixerBusBank       busBank;
        AlarmMonitor       alarmMonitor;
        MultitrackRecorder recorder;
        ParamStore         paramStore;
        SnapshotEngine snapshotEngine;
        std::unique_ptr<PresetManager> presetManager;
        UndoManager undoManager;
        std::atomic<bool> v2GraphActive{false};
        std::atomic<bool> audioCallbackActive{false};
        std::atomic<uint64_t> processedSamplePos{0};

        EnginePerformanceStats perfStats;
        std::atomic<bool> pdcEnabled{false};
        std::atomic<int> pdcLatencySamples{0};
        std::atomic<int> primaryDeviceInputLatencySamples{0};
        std::atomic<int> primaryDeviceOutputLatencySamples{0};
        std::atomic<bool> sipAllowed{false};
        std::atomic<bool> liveState{false};
        std::atomic<bool> surfaceLocked{false};
        std::atomic<uint64_t> surfaceLockEpoch{1};
        std::atomic<int> globalMeterModeInt{0};
        std::atomic<float> vuReferenceDbfs{-18.0f};

        template <typename Fn>
        void forEachMeterTarget(Fn&& fn) noexcept
        {
            for (int c = 0; c < channelManager.getNumChannels(); ++c)
                if (auto* ch = channelManager.getChannel(c)) fn(ch);
            for (int o = 0; o < outputManager.getNumOutputs(); ++o)
                if (auto* out = outputManager.getOutput(o)) fn(out);
            for (int g = 0; g < busBank.getNumGroups(); ++g)
                if (auto* grp = busBank.getGroup(g)) fn(grp);
            for (int a = 0; a < busBank.getNumAux(); ++a)
                if (auto* aux = busBank.getAux(a)) fn(aux);
            for (int x = 0; x < busBank.getNumMatrices(); ++x)
                if (auto* mtx = busBank.getMatrix(x)) fn(mtx);
            if (auto* mst = busBank.getMaster(0)) fn(mst);
            if (auto* mon = busBank.getMonitor(0)) fn(mon);
        }

        void updateDelayCompensation(const ExecutionPlan* plan) noexcept;
        void processAudioChunk(const float* const* inputChannelData,
                               int numInputChannels,
                               float* const* outputChannelData,
                               int numOutputChannels,
                               int sampleOffset,
                               int chunkSamples,
                               bool isFirstChunk,
                               int64_t startTicks);
        void evaluateAudioAlarmsRT(int numSamples) noexcept;
        void startHousekeepingThread();
        void stopHousekeepingThread() noexcept;

        BlockTimingHistogram blockTimingHistogram;
        std::atomic<juce::uint32> lastRebindPollMs{0};
        std::atomic<bool> hasPolledRebindOnce{false};
        mutable std::mutex reclaimMutex;
        mutable std::mutex uiLayoutMutex;
        std::string uiLayoutJson{"{}"};
        std::mutex housekeepingMutex;
        std::condition_variable housekeepingCv;
        bool housekeepingStop{false};
        std::thread housekeepingThread;

        double currentSampleRate{DEFAULT_SAMPLE_RATE};
        int currentBlockSize{DEFAULT_BUFFER_SIZE};

        juce::AudioBuffer<float> tempInputBuffer;
    };
} // namespace dsd

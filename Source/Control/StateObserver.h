#pragma once

// DSD Control Protocol — State Observer (Stage B)
//
// Periodically polls the AudioEngine's atomic mixer parameters on an independent
// background worker thread (never blocked by the JUCE message thread), detects state
// changes using dirty-checking diffs, and publishes delta events to registered listeners.
//
// Also provides:
//   - Full state snapshot on demand (for sync messages)
//   - Optional opt-in metering polling with rate limiting (min 50ms interval)
//   - Manual pollState() for deterministic testing without timer dependency

#include <juce_core/juce_core.h>
#include "Control/DSDCPTypes.h"
#include "Control/MixerStateSnapshot.h"
#include "Params/ParamStore.h"
#include <vector>
#include <algorithm>
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>

namespace dsd
{
    class AudioEngine;
}

namespace dsd::control
{
    class StateObserver : public ParamStore::Listener
    {
    public:
        class Listener
        {
        public:
            virtual ~Listener() = default;
            // Called from the StateObserver worker or command thread (never assumed to be the message thread).
            virtual void onStateEvents(const std::vector<juce::String>& events) = 0;
            // Called from the StateObserver worker thread with metering readings if metering is enabled.
            virtual void onMeterEvent(const juce::String& meterJson) {}
            // Called from the StateObserver worker or command thread with DSDCP v2 topic events (CTRL 4.5, 4.6).
            virtual void onV2Events(const std::vector<juce::String>& v2Events) { (void) v2Events; }
        };

        explicit StateObserver(AudioEngine& engine, int timerHz = 60);
        ~StateObserver() override;

        // Worker loop lifecycle (independent of JUCE message thread)
        void start();
        void stop();
        void notifyPollNow();
        void setTimerHz(int hz);
        int getTimerHz() const noexcept { return timerHz_.load(std::memory_order_relaxed); }

        // Listener management (thread-safe)
        void addListener(Listener* l);
        void removeListener(Listener* l);

        // Manual polling (thread-safe; detects v1 parameter changes and triggers onStateEvents)
        std::vector<juce::String> pollState();

        // Manual v2 topic polling (param, preset, loudness, system)
        std::vector<juce::String> pollV2Events(bool forcePeriodic = false);

        // Manual meter polling (generates meters event and triggers onMeterEvent)
        juce::String pollMeters();

        // Telemetry configuration
        void setMeteringEnabled(bool enabled) noexcept { meteringEnabled_.store(enabled, std::memory_order_relaxed); }
        bool isMeteringEnabled() const noexcept { return meteringEnabled_.load(std::memory_order_relaxed); }
        void setLoudnessTelemetryEnabled(bool enabled) noexcept { loudnessTelemetryEnabled_.store(enabled, std::memory_order_relaxed); }
        void setSystemTelemetryEnabled(bool enabled) noexcept { systemTelemetryEnabled_.store(enabled, std::memory_order_relaxed); }
        void setSystemTelemetryProvider(std::function<juce::var()> provider);

        void setMeterIntervalMs(int intervalMs) noexcept
        {
            meterIntervalMs_.store(std::max(DSDCP_METER_MIN_INTERVAL_MS, intervalMs), std::memory_order_relaxed);
        }
        int getMeterIntervalMs() const noexcept { return meterIntervalMs_.load(std::memory_order_relaxed); }

        // ParamStore::Listener
        void onParamsChanged(const std::vector<ParamChangeEvent>& changes) override;

        // Full state snapshot (e.g. for handshake "sync" message)
        juce::String getFullSyncJson() const;
        juce::var getFullSyncVar() const;

        MixerStateSnapshot getLastSnapshot() const;

    private:
        void runLoop();

        AudioEngine& engine_;
        std::atomic<int> timerHz_ { 60 };

        mutable std::mutex stateMutex_;
        MixerStateSnapshot lastSnapshot_;
        juce::uint32 lastMeterTimeMs_ { 0 };
        juce::uint32 lastLoudnessTimeMs_ { 0 };
        juce::uint32 lastSystemTimeMs_ { 0 };
        uint64_t lastPresetEpoch_ { 0 };
        uint64_t lastRecEpoch_ { 0 };
        uint64_t lastLockEpoch_ { 0 };
        uint64_t lastUndoEpoch_ { 0 };

        mutable std::mutex v2Mutex_;
        std::vector<ParamChangeEvent> pendingParamChanges_;
        std::function<juce::var()> systemTelemetryProvider_;

        mutable std::recursive_mutex listenersMutex_;
        std::vector<Listener*> listeners_;

        std::atomic<bool> meteringEnabled_ { false };
        std::atomic<bool> loudnessTelemetryEnabled_ { false };
        std::atomic<bool> systemTelemetryEnabled_ { false };
        std::atomic<int> meterIntervalMs_ { 100 }; // default 100ms

        std::mutex threadMutex_;
        std::condition_variable wakeCv_;
        bool running_ { false };
        bool immediatePollRequested_ { false };
        std::thread observerThread_;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StateObserver)
    };

} // namespace dsd::control

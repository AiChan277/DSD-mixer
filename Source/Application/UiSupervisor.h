#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dsd
{
    struct UiSupervisorConfig
    {
        juce::File uiExecutable;
        juce::StringArray extraArgs;
        std::array<int, 3> backoffMs { 1000, 5000, 30000 };
        int crashLimitCount { 3 };
        int crashWindowMs { 60000 };
        int gracefulStopWaitMs { 500 };
    };

    struct UiSupervisorEvent
    {
        juce::int64 timestampMs { 0 };
        std::string kind;    // "ui.start", "ui.crash", "ui.restart", "ui.remote_only", "ui.version_mismatch", "ui.stop"
        uint32_t exitCode { 0 };
        std::string message;
    };

    /**
     * Supervises the external Rust UI process (`dsd-mixer-ui.exe`, ARCHITECTURE 12.3/12.4, UI TR-0).
     *
     * Responsibilities:
     *   - Launches `dsd-mixer-ui.exe` inside a Win32 Job Object (`KILL_ON_JOB_CLOSE`).
     *   - Watches the child process handle on a background thread (never touches the audio thread).
     *   - On unexpected exit: logs a crash event, waits {1s, 5s, 30s} back-off and restarts.
     *   - After 3 crashes within 60 s: stops restarting and enters RemoteOnlyFallback state.
     *   - On local protocol 4032 mismatch: stops restarting and enters VersionMismatch state for tray display.
     *   - Supports manual `requestOpenUi()` and hot-binary `requestRestartUi()` without stopping audio.
     */
    class UiSupervisor
    {
    public:
        enum class State
        {
            Stopped = 0,
            Starting,
            Running,
            BackoffWaiting,
            RemoteOnlyFallback,
            VersionMismatch
        };

        using StateCallback = std::function<void(State newState)>;
        using EventCallback = std::function<void(const UiSupervisorEvent& event)>;

        UiSupervisor();
        ~UiSupervisor();

        UiSupervisor(const UiSupervisor&) = delete;
        UiSupervisor& operator=(const UiSupervisor&) = delete;

        void configure(const UiSupervisorConfig& cfg);
        UiSupervisorConfig getConfig() const;

        // Starts supervision. If `launchImmediately` is true, spawns the UI right away.
        // If false (e.g. --remote-only or standby), starts in Stopped/RemoteOnly ready for `requestOpenUi()`.
        bool start(bool launchImmediately);
        void stop();

        // Manual UI actions (from tray menu or tests)
        bool requestOpenUi();
        bool requestRestartUi();
        void resetCircuitBreaker();

        // Called by LocalLinkServer when UI fails handshake with 4032.
        void notifyProtocolVersionMismatch(int receivedVersion, const std::string& protocol);

        State getState() const noexcept { return state_.load(std::memory_order_acquire); }
        bool isUiRunning() const noexcept;
        bool isSupervisingRustUi() const noexcept;
        uint32_t getCurrentChildPid() const noexcept { return currentPid_.load(std::memory_order_acquire); }
        uint64_t getLaunchCount() const noexcept { return launchCount_.load(std::memory_order_acquire); }
        uint64_t getCrashCount() const noexcept { return totalCrashCount_.load(std::memory_order_acquire); }
        int getRecentCrashCount() const;
        std::vector<UiSupervisorEvent> getEventLog() const;

        void setStateCallback(StateCallback cb);
        void setEventCallback(EventCallback cb);

        static juce::File resolveDefaultUiExecutable();

    private:
        enum class Action
        {
            None = 0,
            OpenOrRestartNow,
            Stop
        };

        void supervisorLoop(bool initialLaunch);
        bool spawnChildProcess();
        void terminateChildLocked(bool plannedExit);
        void closeChildHandlesLocked();
        void setState(State next);
        void pushEvent(const std::string& kind, uint32_t exitCode, const std::string& message);

        mutable std::mutex configMutex_;
        UiSupervisorConfig config_;

        mutable std::mutex callbackMutex_;
        StateCallback stateCallback_;
        EventCallback eventCallback_;

        mutable std::mutex stateMutex_;
        std::deque<std::chrono::steady_clock::time_point> recentCrashes_;
        std::vector<UiSupervisorEvent> eventLog_;
        Action pendingAction_ { Action::None };
        bool plannedTerminate_ { false };
        bool versionMismatchLatched_ { false };

        std::atomic<State> state_ { State::Stopped };
        std::atomic<bool> threadRunning_ { false };
        std::atomic<bool> stopRequested_ { false };
        std::atomic<uint32_t> currentPid_ { 0 };
        std::atomic<uint64_t> launchCount_ { 0 };
        std::atomic<uint64_t> totalCrashCount_ { 0 };

        void* jobHandle_ { nullptr };
        void* childProcessHandle_ { nullptr };
        void* wakeEvent_ { nullptr };
        std::thread watcherThread_;
    };
} // namespace dsd

#include "Application/UiSupervisor.h"

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

#include <algorithm>

namespace dsd
{
    namespace
    {
        std::wstring buildCommandLine(const juce::File& exe, const juce::StringArray& args)
        {
            juce::String cmd = "\"" + exe.getFullPathName() + "\"";
            for (const auto& arg : args)
            {
                if (arg.isEmpty())
                    continue;
                if (arg.containsAnyOf(" \t\"") && !(arg.startsWithChar('"') && arg.endsWithChar('"')))
                    cmd << " \"" << arg << "\"";
                else
                    cmd << " " << arg;
            }
            return cmd.toWideCharPointer();
        }
    } // namespace

    UiSupervisor::UiSupervisor() = default;

    UiSupervisor::~UiSupervisor()
    {
        stop();
    }

    juce::File UiSupervisor::resolveDefaultUiExecutable()
    {
        const auto self = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
        return self.getParentDirectory().getChildFile("dsd-mixer-ui.exe");
    }

    void UiSupervisor::configure(const UiSupervisorConfig& cfg)
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        config_ = cfg;
        if (config_.crashLimitCount < 1)
            config_.crashLimitCount = 1;
        if (config_.crashWindowMs < 100)
            config_.crashWindowMs = 100;
        if (config_.gracefulStopWaitMs < 0)
            config_.gracefulStopWaitMs = 0;
    }

    UiSupervisorConfig UiSupervisor::getConfig() const
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        return config_;
    }

    void UiSupervisor::setStateCallback(StateCallback cb)
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        stateCallback_ = std::move(cb);
    }

    void UiSupervisor::setEventCallback(EventCallback cb)
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        eventCallback_ = std::move(cb);
    }

    void UiSupervisor::setState(State next)
    {
        const State prev = state_.exchange(next, std::memory_order_acq_rel);
        if (prev != next)
        {
            StateCallback cb;
            {
                std::lock_guard<std::mutex> lock(callbackMutex_);
                cb = stateCallback_;
            }
            if (cb)
                cb(next);
        }
    }

    void UiSupervisor::pushEvent(const std::string& kind, uint32_t exitCode, const std::string& message)
    {
        UiSupervisorEvent ev;
        ev.timestampMs = juce::Time::currentTimeMillis();
        ev.kind = kind;
        ev.exitCode = exitCode;
        ev.message = message;

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            eventLog_.push_back(ev);
            if (eventLog_.size() > 512)
                eventLog_.erase(eventLog_.begin());
        }

        EventCallback cb;
        {
            std::lock_guard<std::mutex> lock(callbackMutex_);
            cb = eventCallback_;
        }
        if (cb)
            cb(ev);
    }

    bool UiSupervisor::isUiRunning() const noexcept
    {
        const auto s = getState();
        return s == State::Starting || s == State::Running;
    }

    bool UiSupervisor::isSupervisingRustUi() const noexcept
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        return config_.uiExecutable.existsAsFile();
    }

    int UiSupervisor::getRecentCrashCount() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return static_cast<int>(recentCrashes_.size());
    }

    std::vector<UiSupervisorEvent> UiSupervisor::getEventLog() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return eventLog_;
    }

    bool UiSupervisor::start(bool launchImmediately)
    {
#ifndef _WIN32
        juce::ignoreUnused(launchImmediately);
        return false;
#else
        if (threadRunning_.load(std::memory_order_acquire))
            return true;

        if (wakeEvent_ == nullptr)
        {
            HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ev == nullptr)
                return false;
            wakeEvent_ = ev;
        }
        else
        {
            ResetEvent(static_cast<HANDLE>(wakeEvent_));
        }

        if (jobHandle_ == nullptr)
        {
            HANDLE job = CreateJobObjectW(nullptr, nullptr);
            if (job != nullptr)
            {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
                jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
                jobHandle_ = job;
            }
        }

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            stopRequested_.store(false, std::memory_order_release);
            plannedTerminate_ = false;
            versionMismatchLatched_ = false;
            pendingAction_ = Action::None;
            recentCrashes_.clear();
        }

        threadRunning_.store(true, std::memory_order_release);
        if (watcherThread_.joinable())
            watcherThread_.join();
        watcherThread_ = std::thread([this, launchImmediately] {
            supervisorLoop(launchImmediately);
        });
        return true;
#endif
    }

    void UiSupervisor::stop()
    {
#ifdef _WIN32
        stopRequested_.store(true, std::memory_order_release);

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            plannedTerminate_ = true;
            pendingAction_ = Action::Stop;
            terminateChildLocked(true);
        }

        if (wakeEvent_ != nullptr)
            SetEvent(static_cast<HANDLE>(wakeEvent_));

        if (watcherThread_.joinable() && watcherThread_.get_id() != std::this_thread::get_id())
            watcherThread_.join();

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            closeChildHandlesLocked();
        }

        threadRunning_.store(false, std::memory_order_release);
        setState(State::Stopped);

        if (jobHandle_ != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(jobHandle_));
            jobHandle_ = nullptr;
        }
        if (wakeEvent_ != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(wakeEvent_));
            wakeEvent_ = nullptr;
        }
#else
        setState(State::Stopped);
#endif
    }

    void UiSupervisor::resetCircuitBreaker()
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        recentCrashes_.clear();
        versionMismatchLatched_ = false;
    }

    bool UiSupervisor::requestOpenUi()
    {
        if (!isSupervisingRustUi())
            return false;

        if (!threadRunning_.load(std::memory_order_acquire))
            start(true);

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            recentCrashes_.clear();
            versionMismatchLatched_ = false;
            if (childProcessHandle_ != nullptr)
                return true;
            pendingAction_ = Action::OpenOrRestartNow;
        }

#ifdef _WIN32
        if (wakeEvent_ != nullptr)
            SetEvent(static_cast<HANDLE>(wakeEvent_));
#endif
        return true;
    }

    bool UiSupervisor::requestRestartUi()
    {
        if (!isSupervisingRustUi())
            return false;

        if (!threadRunning_.load(std::memory_order_acquire))
            return start(true);

#ifdef _WIN32
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            recentCrashes_.clear();
            versionMismatchLatched_ = false;
            plannedTerminate_ = true;
            pendingAction_ = Action::OpenOrRestartNow;
            terminateChildLocked(true);
        }
        pushEvent("ui.restart", 0, "Hot UI restart requested");
        if (wakeEvent_ != nullptr)
            SetEvent(static_cast<HANDLE>(wakeEvent_));
#endif
        return true;
    }

    void UiSupervisor::notifyProtocolVersionMismatch(int receivedVersion, const std::string& protocol)
    {
#ifdef _WIN32
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            versionMismatchLatched_ = true;
            plannedTerminate_ = true;
            terminateChildLocked(true);
        }
#endif
        setState(State::VersionMismatch);
        pushEvent("ui.version_mismatch",
                  4032u,
                  "UI version mismatch (protocol=" + protocol + ", version=" + std::to_string(receivedVersion) + ")");
#ifdef _WIN32
        if (wakeEvent_ != nullptr)
            SetEvent(static_cast<HANDLE>(wakeEvent_));
#endif
    }

#ifdef _WIN32
    void UiSupervisor::closeChildHandlesLocked()
    {
        if (childProcessHandle_ != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(childProcessHandle_));
            childProcessHandle_ = nullptr;
        }
        currentPid_.store(0, std::memory_order_release);
    }

    void UiSupervisor::terminateChildLocked(bool plannedExit)
    {
        HANDLE proc = static_cast<HANDLE>(childProcessHandle_);
        if (proc == nullptr)
            return;

        if (plannedExit)
            plannedTerminate_ = true;

        // Ask top-level windows owned by this UI PID to close first if wait budget allows,
        // then enforce clean process termination so hot-restart unlocks the EXE file on disk.
        DWORD waitMs = 150;
        {
            std::lock_guard<std::mutex> clock(configMutex_);
            waitMs = static_cast<DWORD>(config_.gracefulStopWaitMs);
        }
        const DWORD pid = currentPid_.load(std::memory_order_acquire);
        if (pid != 0 && waitMs > 0)
        {
            EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
                DWORD wndPid = 0;
                GetWindowThreadProcessId(hwnd, &wndPid);
                if (wndPid == static_cast<DWORD>(lp))
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return TRUE;
            }, static_cast<LPARAM>(pid));
        }

        if (WaitForSingleObject(proc, waitMs) == WAIT_TIMEOUT)
            TerminateProcess(proc, plannedExit ? 0u : 1u);
    }

    bool UiSupervisor::spawnChildProcess()
    {
        UiSupervisorConfig cfg = getConfig();
        if (!cfg.uiExecutable.existsAsFile())
        {
            pushEvent("ui.remote_only", 0, "UI executable not found: " + cfg.uiExecutable.getFullPathName().toStdString());
            setState(State::RemoteOnlyFallback);
            return false;
        }

        setState(State::Starting);
        std::wstring cmdLine = buildCommandLine(cfg.uiExecutable, cfg.extraArgs);
        const std::wstring workDir = cfg.uiExecutable.getParentDirectory().getFullPathName().toWideCharPointer();

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};

        const BOOL ok = CreateProcessW(
            cfg.uiExecutable.getFullPathName().toWideCharPointer(),
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_SUSPENDED,
            nullptr,
            workDir.c_str(),
            &si,
            &pi);

        if (!ok)
        {
            const DWORD err = GetLastError();
            pushEvent("ui.crash", err, "Failed to launch UI executable (Win32 error " + std::to_string(err) + ")");
            return false;
        }

        if (jobHandle_ != nullptr)
            AssignProcessToJobObject(static_cast<HANDLE>(jobHandle_), pi.hProcess);

        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            plannedTerminate_ = false;
            childProcessHandle_ = pi.hProcess;
            currentPid_.store(static_cast<uint32_t>(pi.dwProcessId), std::memory_order_release);
        }
        launchCount_.fetch_add(1, std::memory_order_acq_rel);
        setState(State::Running);
        pushEvent("ui.start", 0, "Launched UI pid=" + std::to_string(pi.dwProcessId));
        return true;
    }

    void UiSupervisor::supervisorLoop(bool initialLaunch)
    {
        bool shouldLaunch = initialLaunch;

        while (!stopRequested_.load(std::memory_order_acquire))
        {
            if (shouldLaunch)
            {
                shouldLaunch = false;
                if (!spawnChildProcess())
                {
                    if (getState() != State::RemoteOnlyFallback)
                    {
                        setState(State::RemoteOnlyFallback);
                    }
                }
            }

            HANDLE proc = nullptr;
            bool isMismatch = false;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                proc = static_cast<HANDLE>(childProcessHandle_);
                isMismatch = versionMismatchLatched_;
            }

            if (proc != nullptr)
            {
                HANDLE handles[2] = { static_cast<HANDLE>(wakeEvent_), proc };
                const DWORD wr = WaitForMultipleObjects(2, handles, FALSE, INFINITE);

                if (stopRequested_.load(std::memory_order_acquire))
                    break;

                if (wr == WAIT_OBJECT_0)
                {
                    ResetEvent(static_cast<HANDLE>(wakeEvent_));
                    Action act = Action::None;
                    {
                        std::lock_guard<std::mutex> lock(stateMutex_);
                        act = pendingAction_;
                        pendingAction_ = Action::None;
                        if (act == Action::OpenOrRestartNow)
                            proc = static_cast<HANDLE>(childProcessHandle_);
                    }
                    if (act == Action::Stop)
                        break;
                    if (act == Action::OpenOrRestartNow)
                    {
                        // Wait briefly if terminateChildLocked was just triggered by requestRestartUi
                        if (proc != nullptr)
                        {
                            WaitForSingleObject(proc, 1000);
                            std::lock_guard<std::mutex> lock(stateMutex_);
                            closeChildHandlesLocked();
                        }
                        shouldLaunch = true;
                        continue;
                    }
                    continue;
                }

                // Child exited!
                DWORD exitCode = 0;
                GetExitCodeProcess(proc, &exitCode);

                bool planned = false;
                bool mismatch = false;
                int limitCount = 3;
                int windowMs = 60000;
                std::array<int, 3> backoffs { 1000, 5000, 30000 };
                {
                    std::lock_guard<std::mutex> clock(configMutex_);
                    limitCount = config_.crashLimitCount;
                    windowMs = config_.crashWindowMs;
                    backoffs = config_.backoffMs;
                }

                int recentCount = 0;
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    planned = plannedTerminate_;
                    mismatch = versionMismatchLatched_;
                    plannedTerminate_ = false;
                    closeChildHandlesLocked();

                    if (!planned && !mismatch)
                    {
                        const auto now = std::chrono::steady_clock::now();
                        while (!recentCrashes_.empty()
                               && std::chrono::duration_cast<std::chrono::milliseconds>(now - recentCrashes_.front()).count() > windowMs)
                        {
                            recentCrashes_.pop_front();
                        }
                        recentCrashes_.push_back(now);
                        recentCount = static_cast<int>(recentCrashes_.size());
                    }
                }

                if (mismatch)
                {
                    setState(State::VersionMismatch);
                    continue;
                }

                if (planned)
                {
                    ResetEvent(static_cast<HANDLE>(wakeEvent_));
                    Action act = Action::None;
                    {
                        std::lock_guard<std::mutex> lock(stateMutex_);
                        act = pendingAction_;
                        pendingAction_ = Action::None;
                    }
                    if (act == Action::OpenOrRestartNow)
                    {
                        shouldLaunch = true;
                        continue;
                    }
                    if (getState() != State::Stopped)
                        setState(State::Stopped);
                    continue;
                }

                // Unexpected crash / exit
                totalCrashCount_.fetch_add(1, std::memory_order_acq_rel);
                pushEvent("ui.crash",
                          static_cast<uint32_t>(exitCode),
                          "UI exited unexpectedly (exitCode=" + std::to_string(exitCode)
                              + ", recentCrashes=" + std::to_string(recentCount) + ")");

                if (recentCount >= limitCount)
                {
                    setState(State::RemoteOnlyFallback);
                    pushEvent("ui.remote_only",
                              static_cast<uint32_t>(exitCode),
                              "UI crashed " + std::to_string(recentCount)
                                  + " times in " + std::to_string(windowMs / 1000)
                                  + " s; entering remote-only mode");
                    continue;
                }

                const size_t idx = std::min(static_cast<size_t>(std::max(0, recentCount - 1)), backoffs.size() - 1);
                const int delayMs = std::max(0, backoffs[idx]);
                setState(State::BackoffWaiting);

                if (delayMs > 0)
                {
                    const DWORD waitRes = WaitForSingleObject(static_cast<HANDLE>(wakeEvent_), static_cast<DWORD>(delayMs));
                    if (stopRequested_.load(std::memory_order_acquire))
                        break;
                    if (waitRes == WAIT_OBJECT_0)
                    {
                        ResetEvent(static_cast<HANDLE>(wakeEvent_));
                        std::lock_guard<std::mutex> lock(stateMutex_);
                        const Action act = pendingAction_;
                        pendingAction_ = Action::None;
                        if (act == Action::Stop)
                            break;
                    }
                }

                if (!versionMismatchLatched_)
                    shouldLaunch = true;
                continue;
            }

            // Idle: either RemoteOnlyFallback, VersionMismatch, or Stopped standby
            if (!isMismatch && getState() == State::Starting)
                setState(State::Stopped);

            const DWORD wr = WaitForSingleObject(static_cast<HANDLE>(wakeEvent_), INFINITE);
            if (stopRequested_.load(std::memory_order_acquire))
                break;
            if (wr == WAIT_OBJECT_0)
            {
                ResetEvent(static_cast<HANDLE>(wakeEvent_));
                std::lock_guard<std::mutex> lock(stateMutex_);
                const Action act = pendingAction_;
                pendingAction_ = Action::None;
                if (act == Action::Stop)
                    break;
                if (act == Action::OpenOrRestartNow)
                    shouldLaunch = true;
            }
        }
    }
#endif
} // namespace dsd

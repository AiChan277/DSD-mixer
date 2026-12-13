#pragma once

#include "Control/DSDCPTypes.h"
#include "Control/DSDCPSerializer.h"
#include "Control/LocalSecurityWin32.h"
#include "Control/StateObserver.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace dsd
{
    class AudioEngine;
}

namespace dsd::control
{
    class CommandDispatcher;
    class TelemetryShmWriter;

    /**
     * Local UI named-pipe server (`\\.\pipe\dsdmixer-<user SID>-ui`, ARCHITECTURE 12.2, CTRL 4.7).
     * - Enforces current-user-only DACL via UserOnlySecurityDescriptor (no PIN).
     * - 4-byte little-endian unsigned length prefix + UTF-8 JSON body (max 1 MiB).
     * - Version check: protocol == "DSDCP", version == 2 (else error 4032).
     * - Single active UI session: second concurrent client receives error 4031 and closes.
     * - Never transmits meter topics over the pipe; telemetry arrives via TelemetryShmWriter.
     */
    class LocalLinkServer : public StateObserver::Listener
    {
    public:
        using QuitCallback            = std::function<void()>;
        using ProtocolMismatchCallback = std::function<void(int receivedVersion, const std::string& protocol)>;
        using ConnectionChangedCallback = std::function<void(bool connected)>;

        LocalLinkServer(AudioEngine& engine,
                        CommandDispatcher& commandDispatcher,
                        StateObserver& stateObserver,
                        TelemetryShmWriter& telemetryWriter,
                        const std::string& pipeNameOverride = {});
        ~LocalLinkServer() override;

        LocalLinkServer(const LocalLinkServer&) = delete;
        LocalLinkServer& operator=(const LocalLinkServer&) = delete;

        bool start();
        void stop();
        bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
        bool hasActiveUiConnection() const noexcept { return activeConnected_.load(std::memory_order_acquire); }

        const std::string& getPipeName() const noexcept { return pipeName_; }
        bool isLastCreatedDaclStrictlyCurrentUser() const noexcept { return firstPipeDaclOk_.load(std::memory_order_acquire); }

        void setQuitCallback(QuitCallback cb);
        void setProtocolMismatchCallback(ProtocolMismatchCallback cb);
        void setConnectionChangedCallback(ConnectionChangedCallback cb);

        // StateObserver::Listener
        void onStateEvents(const std::vector<juce::String>& events) override;
        void onMeterEvent(const juce::String& /*meterJson*/) override {} // CTRL 4.7: meter data never travels over pipe
        void onV2Events(const std::vector<juce::String>& v2Events) override;

    private:
        struct WorkerEntry
        {
            std::thread thread;
            std::shared_ptr<std::atomic<bool>> done;
        };

        void acceptorLoop(void* initialPipe);
        void handleClientPipe(void* pipeHandle, const std::shared_ptr<std::atomic<bool>>& doneFlag);
        void reapFinishedWorkersLocked();

        void* createPipeInstance(bool firstInstance);
        bool readExactOverlapped(void* pipe, void* dst, uint32_t bytes, uint32_t timeoutMs);
        bool writeExactOverlapped(void* pipe, const void* src, uint32_t bytes);

        enum class FrameStatus
        {
            Ok = 0,
            Disconnected,
            Timeout,
            ProtocolError
        };

        FrameStatus readFramedMessage(void* pipe, std::string& outJson, uint32_t timeoutMs, std::string& outErr);
        bool writeFramedMessage(void* pipe, const std::string& json);
        void closeRejectedPipe(void* pipe, ErrorCode code, const juce::String& message);
        void closeAllPluginEditorsAsync();

        juce::String handleLocalOrDispatcherCommand(const ParseResult& frame, bool& outRequestSync, bool& outQuitAfterReply);
        bool isSubscribedTopic(const std::string& topic) const;

        AudioEngine& engine_;
        CommandDispatcher& commandDispatcher_;
        StateObserver& stateObserver_;
        TelemetryShmWriter& telemetryWriter_;
        std::string pipeName_;

        UserOnlySecurityDescriptor securityDesc_;
        std::atomic<bool> running_{false};
        std::atomic<bool> activeConnected_{false};
        std::atomic<bool> firstPipeDaclOk_{false};
        std::atomic<uint64_t> clientSeqGen_{0};

        void* stopEvent_{nullptr};
        void* activePipe_{nullptr};

        mutable std::mutex activeSessionMutex_;
        mutable std::mutex writeMutex_;
        mutable std::mutex callbackMutex_;
        mutable std::mutex subscriptionMutex_;
        std::unordered_set<std::string> subscribedTopics_;

        QuitCallback quitCallback_;
        ProtocolMismatchCallback mismatchCallback_;
        ConnectionChangedCallback connectionCallback_;

        std::thread acceptorThread_;
        std::mutex workersMutex_;
        std::vector<WorkerEntry> workers_;
        std::shared_ptr<std::atomic<bool>> aliveFlag_{std::make_shared<std::atomic<bool>>(true)};
    };
} // namespace dsd::control

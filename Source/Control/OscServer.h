#pragma once

// OSC 1.0 Server (SPEC_CONTROL_PROTOCOLS section 5)
//
// Listens on UDP (default 9000) and TCP with SLIP framing (default 9001).
// Off by default (CP-4). Parses & validates packets on its own I/O thread
// and enqueues directly into the engine's lock-free CommandRing / ParamStore (CP-2).
// Optional parameter & 10 Hz meter feedback to last client or configured host/port.

#include "Control/OscCodec.h"
#include "Params/ParamStore.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dsd
{
    class AudioEngine;
}

namespace dsd::control
{
    class OscServer : public ParamStore::Listener
    {
    public:
        explicit OscServer(AudioEngine& engine);
        ~OscServer() override;

        OscServer(const OscServer&) = delete;
        OscServer& operator=(const OscServer&) = delete;

        // Pass udpPort = 0 or tcpPort = 0 for ephemeral test port; -1 disables that transport.
        bool start(int udpPort = OSC_DEFAULT_UDP_PORT,
                   int tcpPort = OSC_DEFAULT_TCP_PORT,
                   const std::string& bindHost = "127.0.0.1");
        void stop();
        bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }

        int getUdpPort() const noexcept { return boundUdpPort_.load(std::memory_order_acquire); }
        int getTcpPort() const noexcept { return boundTcpPort_.load(std::memory_order_acquire); }
        std::string getBindHost() const;

        // Allowlist (CTRL 5: localhost by default; LAN only with IP allowlist)
        void setClientAllowlist(std::vector<std::string> allowedIps);
        std::vector<std::string> getClientAllowlist() const;
        bool isClientIpAllowed(const std::string& ip) const;

        // Optional feedback (changed param values & 10 Hz meters on /dsd/meter/<bus>)
        void setFeedbackEnabled(bool enabled) noexcept { feedbackEnabled_.store(enabled, std::memory_order_relaxed); }
        bool isFeedbackEnabled() const noexcept { return feedbackEnabled_.load(std::memory_order_relaxed); }
        void setFeedbackTarget(const std::string& host, int port);
        void setMeterFeedbackEnabled(bool enabled) noexcept { meterFeedbackEnabled_.store(enabled, std::memory_order_relaxed); }
        bool isMeterFeedbackEnabled() const noexcept { return meterFeedbackEnabled_.load(std::memory_order_relaxed); }

        // Parse and dispatch a raw OSC packet directly (CP-2 thread-safe).
        bool processRawPacket(const uint8_t* data, size_t size);
        bool dispatchMessage(const OscMessage& msg);

        // ParamStore::Listener for optional feedback emission
        void onParamsChanged(const std::vector<ParamChangeEvent>& changes) override;

        // Diagnostics & counters
        uint64_t getPacketsReceived() const noexcept { return packetsReceived_.load(std::memory_order_relaxed); }
        uint64_t getMessagesApplied() const noexcept { return messagesApplied_.load(std::memory_order_relaxed); }
        uint64_t getMalformedRejected() const noexcept { return malformedRejected_.load(std::memory_order_relaxed); }
        uint64_t getAllowlistBlocked() const noexcept { return allowlistBlocked_.load(std::memory_order_relaxed); }
        uint64_t getFeedbackSent() const noexcept { return feedbackSent_.load(std::memory_order_relaxed); }
        std::string getLastError() const;

    private:
        struct TcpClientState;

        void ioLoop();
        void flushFeedback();
        void emitMeterFeedback();
        void sendOscFeedbackMessage(const OscMessage& msg);
        static std::string oscAddressFromParamId(const std::string& id);
        static std::string paramIdFromOscAddress(const std::string& address);

        AudioEngine& engine_;
        std::atomic<bool> running_ { false };
        std::atomic<int> boundUdpPort_ { 0 };
        std::atomic<int> boundTcpPort_ { 0 };

        mutable std::mutex configMutex_;
        std::string bindHost_ { "127.0.0.1" };
        std::vector<std::string> clientAllowlist_;
        std::string feedbackHost_;
        int feedbackPort_ { 0 };
        bool hasLastUdpPeer_ { false };
        std::string lastUdpPeerHost_;
        int lastUdpPeerPort_ { 0 };
        std::string lastError_;

        std::atomic<bool> feedbackEnabled_ { false };
        std::atomic<bool> meterFeedbackEnabled_ { false };
        std::atomic<uint64_t> sequenceGen_ { 1 };

        std::atomic<uint64_t> packetsReceived_ { 0 };
        std::atomic<uint64_t> messagesApplied_ { 0 };
        std::atomic<uint64_t> malformedRejected_ { 0 };
        std::atomic<uint64_t> allowlistBlocked_ { 0 };
        std::atomic<uint64_t> feedbackSent_ { 0 };

        std::mutex feedbackMutex_;
        std::vector<ParamChangeEvent> pendingFeedback_;

        struct SocketHandles;
        std::unique_ptr<SocketHandles> sockets_;
        std::thread ioThread_;
    };

} // namespace dsd::control

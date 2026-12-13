#pragma once

// DSD Control Protocol — Client Manager (Stage C)
//
// Manages connected remote clients:
//   - Connection registration and lifecycle
//   - 6-digit PIN authentication
//   - Client capability and subscription management
//   - Thread-safe tracking of client WebSocket instances

#include <juce_core/juce_core.h>
#include <chrono>
#include <deque>
#include <map>
#include <string>
#include <vector>
#include <set>
#include <memory>
#include <mutex>

namespace ix
{
    class WebSocket;
}

namespace dsd::control
{
    struct FailedAuthEntry
    {
        std::string address;
        std::string timestampUtc;
        std::string reason; // "invalid_pin" or "locked_out"
        int consecutiveFailures{0};
        int lockoutSeconds{0};
    };

    enum class AuthAttemptStatus
    {
        Success = 0,
        InvalidPin,
        LockedOut
    };

    struct AuthAttemptResult
    {
        AuthAttemptStatus status{AuthAttemptStatus::InvalidPin};
        int retryAfterSeconds{0};
        int consecutiveFailures{0};
    };

    struct ClientSession
    {
        std::string connectionId;
        std::string clientId;       // Assigned server ID e.g. "c_1"
        std::string name;           // e.g. "Samsung A9"
        std::string type;           // e.g. "control_surface"
        int protocolVersion { 1 };
        bool authenticated { false };
        std::set<std::string> subscriptions; // e.g. {"channel.state", "output.state", "route.state"}
        bool meteringSubscribed { false };
        int meterIntervalMs { 100 };
        std::weak_ptr<ix::WebSocket> webSocket;

        bool isSubscribedTo(const std::string& eventType) const
        {
            return subscriptions.find(eventType) != subscriptions.end();
        }
    };

    class ClientManager
    {
    public:
        using Clock = std::chrono::steady_clock;

        static constexpr size_t kMinPinLength = 6;
        static constexpr size_t kMaxPinLength = 12;
        static constexpr int kLockoutThreshold = 5;
        static constexpr int kMaxLockoutSeconds = 900; // 15 minutes (CTRL SEC-5)
        static constexpr size_t kMaxFailedLogEntries = 100;

        ClientManager();
        ~ClientManager() = default;

        // PIN validation, generation & constant-time compare (CTRL SEC-4)
        static bool isValidPin(const std::string& pin) noexcept;
        static bool constantTimeEquals(const std::string& a, const std::string& b) noexcept;
        static std::string generateRandomPin(size_t length = kMinPinLength);

        // PIN pairing
        bool setPin(const std::string& pin);
        std::string getPin() const;
        bool verifyPin(const std::string& pin) const;

        // Authenticated handshake check with per-address exponential lockout & audit log (CTRL SEC-5)
        AuthAttemptResult authenticateAddress(const std::string& remoteAddress,
                                              const std::string& pin,
                                              Clock::time_point now = Clock::now());
        std::vector<FailedAuthEntry> getFailedAuthLog() const;
        void clearFailedAuthLog();
        int getLockedOutAddressCount(Clock::time_point now = Clock::now()) const;

        // Client registration
        std::shared_ptr<ClientSession> registerClient(const std::string& connectionId,
                                                      std::shared_ptr<ix::WebSocket> ws,
                                                      const std::string& name,
                                                      const std::string& type,
                                                      const std::string& pin,
                                                      int protocolVersion = 1);

        void unregisterClient(const std::string& connectionId);

        std::shared_ptr<ClientSession> getClient(const std::string& connectionId) const;

        // Subscriptions
        void updateSubscriptions(const std::string& connectionId,
                                 const std::vector<std::string>& eventCategories,
                                 bool meteringEnabled,
                                 int meterIntervalMs);

        // Queries
        std::vector<std::shared_ptr<ClientSession>> getAuthenticatedClients() const;
        std::vector<std::shared_ptr<ClientSession>> getAllClients() const;
        int getConnectedCount() const;
        int getAuthenticatedCount() const;
        bool hasAnyMeteringSubscriber() const;
        bool hasAnyTopicSubscriber(const std::string& topic) const;

        void clear();

    private:
        struct AddressAuthState
        {
            int consecutiveFailures{0};
            Clock::time_point lockedUntil{Clock::time_point::min()};
        };

        void recordFailedAttemptLocked(const std::string& address,
                                       const std::string& reason,
                                       int consecutiveFailures,
                                       int lockoutSeconds);

        mutable std::mutex mutex_;
        std::string currentPin_;
        uint64_t nextClientId_ { 1 };
        std::vector<std::shared_ptr<ClientSession>> clients_;
        std::map<std::string, AddressAuthState> addressStates_;
        std::deque<FailedAuthEntry> failedLog_;
    };

} // namespace dsd::control

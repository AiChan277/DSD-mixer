#pragma once

// DSD Control Protocol — Client Manager (Stage C)
//
// Manages connected remote clients:
//   - Connection registration and lifecycle
//   - 6-digit PIN authentication
//   - Client capability and subscription management
//   - Thread-safe tracking of client WebSocket instances

#include <juce_core/juce_core.h>
#include "Control/DSDCPTypes.h"
#include <chrono>
#include <deque>
#include <map>
#include <optional>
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

    struct PairedDeviceRecord
    {
        std::string deviceId;
        std::string name;
        std::string tokenSha256;
        ClientRole role { ClientRole::Control };
        juce::int64 pairedAtEpochMs { 0 };
        bool revoked { false };
    };

    struct PairedAuthOutcome
    {
        AuthAttemptStatus status { AuthAttemptStatus::InvalidPin };
        int retryAfterSeconds { 0 };
        int consecutiveFailures { 0 };
        ClientRole assignedRole { ClientRole::Control };
        std::string deviceId;
        std::string issuedDeviceToken; // non-empty ONLY on fresh pairing-code redemption
    };

    struct ClientSession
    {
        std::string connectionId;
        std::string clientId;       // Assigned server ID e.g. "c_1"
        std::string deviceId;       // Paired device ID (if paired via code/token)
        std::string name;           // e.g. "Samsung A9"
        std::string type;           // e.g. "control_surface"
        int protocolVersion { 1 };
        ClientRole role { ClientRole::Control };
        bool authenticated { false };
        std::set<std::string> subscriptions; // e.g. {"channel.state", "output.state", "route.state"}
        bool meteringSubscribed { false };
        int meterIntervalMs { 100 };
        std::weak_ptr<ix::WebSocket> webSocket;
        std::deque<std::chrono::steady_clock::time_point> commandWindow;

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
        static constexpr int kRateLimitCmdsPerSec = 500; // CTRL SEC-7
        static constexpr size_t kTokenBytes = 32;        // 256-bit random token (CTRL SEC-3)

        ClientManager();
        ~ClientManager() = default;

        // PIN & CSPRNG helpers (CTRL SEC-3, SEC-4)
        static bool isValidPin(const std::string& pin) noexcept;
        static bool constantTimeEquals(const std::string& a, const std::string& b) noexcept;
        static std::string generateRandomPin(size_t length = kMinPinLength);
        static std::string generateRandomToken256Bit();
        static std::string sha256Hex(const std::string& input);

        // PIN pairing
        bool setPin(const std::string& pin);
        std::string getPin() const;
        bool verifyPin(const std::string& pin) const;

        // One-time pairing codes & paired device tokens (CTRL SEC-3, SEC-6)
        std::string generateOneTimePairingCode(ClientRole defaultRole = ClientRole::Control,
                                               int ttlSeconds = 300);
        std::string getOrCreateActivePairingCode(ClientRole defaultRole = ClientRole::Control,
                                                 int ttlSeconds = 300);
        void setActivePairingCodeForSnapshot(const std::string& fixedCode);
        void setPairedDevicesFile(const juce::File& file, bool loadNow = true);
        std::vector<PairedDeviceRecord> getPairedDevices() const;
        bool setPairedDeviceRole(const std::string& deviceId, ClientRole newRole);
        bool revokePairedDevice(const std::string& deviceId);

        // Role enforcement (CTRL SEC-6) & per-client rate limiting (CTRL SEC-7)
        static bool isCommandAllowedForRole(ClientRole role,
                                            const DSDCPCommand& cmd,
                                            std::string& outDenialReason);
        bool checkAndConsumeCommandQuota(const std::string& connectionId,
                                         Clock::time_point now = Clock::now());

        // Authenticated handshake check with per-address exponential lockout & audit log (CTRL SEC-5)
        AuthAttemptResult authenticateAddress(const std::string& remoteAddress,
                                              const std::string& pin,
                                              Clock::time_point now = Clock::now());
        PairedAuthOutcome authenticateCredentials(const std::string& remoteAddress,
                                                  const std::string& pin,
                                                  const std::string& pairingCode,
                                                  const std::string& deviceToken,
                                                  const std::string& deviceName,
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
                                                      int protocolVersion = 1,
                                                      bool preAuthenticated = false,
                                                      ClientRole role = ClientRole::Control,
                                                      const std::string& deviceId = {});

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
        uint64_t nextDeviceId_ { 1 };
        std::vector<std::shared_ptr<ClientSession>> clients_;
        std::map<std::string, AddressAuthState> addressStates_;
        std::deque<FailedAuthEntry> failedLog_;

        std::string activePairingCode_;
        ClientRole activePairingRole_ { ClientRole::Control };
        Clock::time_point pairingCodeExpiresAt_ { Clock::time_point::min() };
        bool hasActivePairingCode_ { false };

        juce::File pairedDevicesFile_;
        std::vector<PairedDeviceRecord> pairedDevices_;

        void savePairedDevicesLocked() const;
        void loadPairedDevicesLocked();
    };

} // namespace dsd::control

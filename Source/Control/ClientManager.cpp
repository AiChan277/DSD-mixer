#include "Control/ClientManager.h"
#include "Control/DSDCPTypes.h"
#include <algorithm>
#include <random>

namespace dsd::control
{
    ClientManager::ClientManager()
        : currentPin_(generateRandomPin(kMinPinLength))
    {
    }

    bool ClientManager::isValidPin(const std::string& pin) noexcept
    {
        if (pin.size() < kMinPinLength || pin.size() > kMaxPinLength)
            return false;

        for (unsigned char c : pin)
        {
            if (c < '0' || c > '9')
                return false;
        }

        // Reject all-same digits (e.g. "000000", "77777777")
        bool allSame = true;
        for (size_t i = 1; i < pin.size(); ++i)
        {
            if (pin[i] != pin[0])
            {
                allSame = false;
                break;
            }
        }
        if (allSame)
            return false;

        // Reject strictly sequential ascending or descending digits (e.g. "123456", "654321", "789012")
        bool allAsc = true;
        bool allDesc = true;
        for (size_t i = 1; i < pin.size(); ++i)
        {
            const int prev = pin[i - 1] - '0';
            const int cur  = pin[i] - '0';
            if ((cur - prev + 10) % 10 != 1)
                allAsc = false;
            if ((prev - cur + 10) % 10 != 1)
                allDesc = false;
        }
        if (allAsc || allDesc)
            return false;

        return true;
    }

    bool ClientManager::constantTimeEquals(const std::string& a, const std::string& b) noexcept
    {
        const size_t maxLen = std::max(a.size(), b.size());
        volatile unsigned char diff = static_cast<unsigned char>(a.size() ^ b.size());
        for (size_t i = 0; i < maxLen; ++i)
        {
            const unsigned char ca = (i < a.size()) ? static_cast<unsigned char>(a[i]) : 0u;
            const unsigned char cb = (i < b.size()) ? static_cast<unsigned char>(b[i]) : 0u;
            diff = static_cast<unsigned char>(diff | (ca ^ cb));
        }
        return diff == 0u;
    }

    std::string ClientManager::generateRandomPin(size_t length)
    {
        const size_t clampedLen = std::clamp(length, kMinPinLength, kMaxPinLength);
        std::random_device rd;
        std::mt19937_64 gen((static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd()));
        std::uniform_int_distribution<int> digitDist(0, 9);

        std::string candidate(clampedLen, '0');
        for (;;)
        {
            for (size_t i = 0; i < clampedLen; ++i)
                candidate[i] = static_cast<char>('0' + digitDist(gen));

            if (isValidPin(candidate))
                return candidate;
        }
    }

    bool ClientManager::setPin(const std::string& pin)
    {
        if (!isValidPin(pin))
            return false;

        std::lock_guard<std::mutex> lock(mutex_);
        currentPin_ = pin;
        return true;
    }

    std::string ClientManager::getPin() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return currentPin_;
    }

    bool ClientManager::verifyPin(const std::string& pin) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!isValidPin(currentPin_))
            return false;
        return constantTimeEquals(pin, currentPin_);
    }

    void ClientManager::recordFailedAttemptLocked(const std::string& address,
                                                  const std::string& reason,
                                                  int consecutiveFailures,
                                                  int lockoutSeconds)
    {
        FailedAuthEntry entry;
        entry.address = address;
        entry.timestampUtc = juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S").toStdString();
        entry.reason = reason;
        entry.consecutiveFailures = consecutiveFailures;
        entry.lockoutSeconds = lockoutSeconds;

        failedLog_.push_back(entry);
        while (failedLog_.size() > kMaxFailedLogEntries)
            failedLog_.pop_front();

        juce::Logger::writeToLog("[Security] Remote auth failure (" + juce::String(reason)
                                 + ") from " + juce::String(address)
                                 + " failures=" + juce::String(consecutiveFailures)
                                 + " lockout=" + juce::String(lockoutSeconds) + "s");
    }

    AuthAttemptResult ClientManager::authenticateAddress(const std::string& remoteAddress,
                                                           const std::string& pin,
                                                           Clock::time_point now)
    {
        const std::string addr = remoteAddress.empty() ? "unknown" : remoteAddress;
        std::lock_guard<std::mutex> lock(mutex_);

        auto& state = addressStates_[addr];
        if (state.lockedUntil > now)
        {
            const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(state.lockedUntil - now).count();
            const int retrySec = static_cast<int>(std::max<int64_t>(1, (remainingMs + 999) / 1000));
            recordFailedAttemptLocked(addr, "locked_out", state.consecutiveFailures, retrySec);
            return { AuthAttemptStatus::LockedOut, retrySec, state.consecutiveFailures };
        }

        const bool matched = isValidPin(currentPin_) && constantTimeEquals(pin, currentPin_);
        if (matched)
        {
            state.consecutiveFailures = 0;
            state.lockedUntil = Clock::time_point::min();
            return { AuthAttemptStatus::Success, 0, 0 };
        }

        ++state.consecutiveFailures;
        int lockoutSec = 0;
        if (state.consecutiveFailures >= kLockoutThreshold)
        {
            const int exponent = std::min(state.consecutiveFailures - kLockoutThreshold, 10);
            lockoutSec = std::min(kMaxLockoutSeconds, 1 << exponent);
            state.lockedUntil = now + std::chrono::seconds(lockoutSec);
        }

        recordFailedAttemptLocked(addr, "invalid_pin", state.consecutiveFailures, lockoutSec);
        return { AuthAttemptStatus::InvalidPin, lockoutSec, state.consecutiveFailures };
    }

    std::vector<FailedAuthEntry> ClientManager::getFailedAuthLog() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return { failedLog_.begin(), failedLog_.end() };
    }

    void ClientManager::clearFailedAuthLog()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        failedLog_.clear();
        addressStates_.clear();
    }

    int ClientManager::getLockedOutAddressCount(Clock::time_point now) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        int count = 0;
        for (const auto& kv : addressStates_)
        {
            if (kv.second.lockedUntil > now)
                ++count;
        }
        return count;
    }

    std::shared_ptr<ClientSession> ClientManager::registerClient(const std::string& connectionId,
                                                                  std::shared_ptr<ix::WebSocket> ws,
                                                                  const std::string& name,
                                                                  const std::string& type,
                                                                  const std::string& pin,
                                                                  int protocolVersion)
    {
        std::lock_guard<std::mutex> lock(mutex_);

        const bool authOk = isValidPin(currentPin_) && constantTimeEquals(pin, currentPin_);

        // Check if already registered
        for (auto& c : clients_)
        {
            if (c->connectionId == connectionId)
            {
                c->name = name;
                c->type = type;
                c->protocolVersion = (protocolVersion >= 2) ? 2 : 1;
                c->authenticated = authOk;
                c->webSocket = ws;
                return c;
            }
        }

        auto session = std::make_shared<ClientSession>();
        session->connectionId = connectionId;
        session->clientId = "c_" + std::to_string(nextClientId_++);
        session->name = name.empty() ? "Remote Client" : name;
        session->type = type.empty() ? "control_surface" : type;
        session->protocolVersion = (protocolVersion >= 2) ? 2 : 1;
        session->authenticated = authOk;
        session->webSocket = ws;

        // Default subscriptions
        if (session->protocolVersion >= 2)
        {
            session->subscriptions.insert("param");
            session->subscriptions.insert("preset");
        }
        else
        {
            session->subscriptions.insert("channel.state");
            session->subscriptions.insert("output.state");
            session->subscriptions.insert("route.state");
        }
        session->meteringSubscribed = false;
        session->meterIntervalMs = 100;

        clients_.push_back(session);
        return session;
    }

    void ClientManager::unregisterClient(const std::string& connectionId)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        clients_.erase(std::remove_if(clients_.begin(), clients_.end(),
            [&](const std::shared_ptr<ClientSession>& c) {
                return c->connectionId == connectionId;
            }), clients_.end());
    }

    std::shared_ptr<ClientSession> ClientManager::getClient(const std::string& connectionId) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& c : clients_)
        {
            if (c->connectionId == connectionId)
                return c;
        }
        return nullptr;
    }

    void ClientManager::updateSubscriptions(const std::string& connectionId,
                                            const std::vector<std::string>& eventCategories,
                                            bool meteringEnabled,
                                            int meterIntervalMs)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& c : clients_)
        {
            if (c->connectionId == connectionId)
            {
                if (!eventCategories.empty())
                {
                    c->subscriptions.clear();
                    for (const auto& cat : eventCategories)
                        c->subscriptions.insert(cat);
                }
                c->meteringSubscribed = meteringEnabled;
                c->meterIntervalMs = std::max(DSDCP_METER_MIN_INTERVAL_MS, meterIntervalMs);
                break;
            }
        }
    }

    std::vector<std::shared_ptr<ClientSession>> ClientManager::getAuthenticatedClients() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::shared_ptr<ClientSession>> result;
        for (const auto& c : clients_)
        {
            if (c->authenticated)
                result.push_back(c);
        }
        return result;
    }

    std::vector<std::shared_ptr<ClientSession>> ClientManager::getAllClients() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return clients_;
    }

    int ClientManager::getConnectedCount() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return static_cast<int>(clients_.size());
    }

    int ClientManager::getAuthenticatedCount() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        int count = 0;
        for (const auto& c : clients_)
        {
            if (c->authenticated)
                ++count;
        }
        return count;
    }

    bool ClientManager::hasAnyMeteringSubscriber() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& c : clients_)
        {
            if (c->authenticated && c->meteringSubscribed)
                return true;
        }
        return false;
    }

    bool ClientManager::hasAnyTopicSubscriber(const std::string& topic) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& c : clients_)
        {
            if (c->authenticated && c->protocolVersion >= 2 && c->isSubscribedTo(topic))
                return true;
        }
        return false;
    }

    void ClientManager::clear()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        clients_.clear();
    }

} // namespace dsd::control

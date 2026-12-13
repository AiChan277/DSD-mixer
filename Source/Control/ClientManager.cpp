#include "Control/ClientManager.h"
#include "Control/DSDCPTypes.h"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/sha256.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <random>

namespace dsd::control
{
    namespace
    {
        void fillCryptoRandomBytes(uint8_t* out, size_t len)
        {
            mbedtls_ctr_drbg_context drbg;
            mbedtls_entropy_context ent;
            mbedtls_ctr_drbg_init(&drbg);
            mbedtls_entropy_init(&ent);
            const char* pers = "DSDMixer_TokenRng";
            if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent,
                                      reinterpret_cast<const unsigned char*>(pers), std::strlen(pers)) == 0
                && mbedtls_ctr_drbg_random(&drbg, out, len) == 0)
            {
                mbedtls_ctr_drbg_free(&drbg);
                mbedtls_entropy_free(&ent);
                return;
            }
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&ent);

            std::random_device rd;
            std::mt19937_64 gen((static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd()));
            for (size_t i = 0; i < len; ++i)
                out[i] = static_cast<uint8_t>(gen() & 0xFFu);
        }

        std::string bytesToHexLower(const uint8_t* bytes, size_t len)
        {
            static constexpr char kHex[] = "0123456789abcdef";
            std::string out;
            out.reserve(len * 2u);
            for (size_t i = 0; i < len; ++i)
            {
                out.push_back(kHex[(bytes[i] >> 4) & 0x0Fu]);
                out.push_back(kHex[bytes[i] & 0x0Fu]);
            }
            return out;
        }

        bool isParamAllowedForOperator(const std::string& id)
        {
            auto endsWith = [&](const char* sfx)
            {
                const size_t n = std::strlen(sfx);
                return id.size() >= n && id.compare(id.size() - n, n, sfx) == 0;
            };
            // Presets/mutes/faders + basic strip/output monitor level only;
            // no routing (send), gain, DSP/EQ/limiter, or sys.* settings (SEC-6).
            if (id.find(".send.") != std::string::npos)
                return false;
            if (id.rfind("sys.", 0) == 0)
                return false;
            return endsWith(".fader") || endsWith(".mute") || endsWith(".pan")
                || endsWith(".solo") || endsWith(".on") || endsWith(".pfl") || endsWith(".dm")
                || id == "mon.level" || id == "mon.mute" || id == "mon.dim";
        }
    } // namespace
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

    std::string ClientManager::generateRandomToken256Bit()
    {
        std::array<uint8_t, kTokenBytes> raw{};
        fillCryptoRandomBytes(raw.data(), raw.size());
        return bytesToHexLower(raw.data(), raw.size());
    }

    std::string ClientManager::sha256Hex(const std::string& input)
    {
        uint8_t digest[32]{};
        mbedtls_sha256(reinterpret_cast<const unsigned char*>(input.data()), input.size(), digest, 0);
        return bytesToHexLower(digest, sizeof(digest));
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

    std::string ClientManager::generateOneTimePairingCode(ClientRole defaultRole, int ttlSeconds)
    {
        static constexpr char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; // unambiguous chars
        uint8_t raw[12]{};
        fillCryptoRandomBytes(raw, sizeof(raw));

        std::string code;
        code.reserve(12);
        for (size_t i = 0; i < 12; ++i)
            code.push_back(kAlphabet[raw[i] % (sizeof(kAlphabet) - 1)]);

        std::lock_guard<std::mutex> lock(mutex_);
        activePairingCode_ = code;
        activePairingRole_ = defaultRole;
        pairingCodeExpiresAt_ = Clock::now() + std::chrono::seconds(std::max(10, ttlSeconds));
        hasActivePairingCode_ = true;
        return code;
    }

    std::string ClientManager::getOrCreateActivePairingCode(ClientRole defaultRole, int ttlSeconds)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto now = Clock::now();
            if (hasActivePairingCode_ && pairingCodeExpiresAt_ > now && !activePairingCode_.empty())
                return activePairingCode_;
        }
        return generateOneTimePairingCode(defaultRole, ttlSeconds);
    }

    void ClientManager::setActivePairingCodeForSnapshot(const std::string& fixedCode)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        activePairingCode_ = fixedCode.empty() ? std::string("SNAPSHOT-01") : fixedCode;
        activePairingRole_ = ClientRole::Control;
        pairingCodeExpiresAt_ = Clock::now() + std::chrono::hours(1);
        hasActivePairingCode_ = true;
    }

    void ClientManager::setPairedDevicesFile(const juce::File& file, bool loadNow)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pairedDevicesFile_ = file;
        if (loadNow)
            loadPairedDevicesLocked();
    }

    void ClientManager::savePairedDevicesLocked() const
    {
        if (pairedDevicesFile_ == juce::File{})
            return;

        juce::Array<juce::var> arr;
        for (const auto& d : pairedDevices_)
        {
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty("deviceId", juce::String(d.deviceId));
            obj->setProperty("name", juce::String(d.name));
            obj->setProperty("tokenSha256", juce::String(d.tokenSha256));
            obj->setProperty("role", roleToString(d.role));
            obj->setProperty("pairedAtEpochMs", d.pairedAtEpochMs);
            obj->setProperty("revoked", d.revoked);
            arr.add(juce::var(obj.release()));
        }

        auto root = std::make_unique<juce::DynamicObject>();
        root->setProperty("version", 1);
        root->setProperty("devices", arr);
        pairedDevicesFile_.getParentDirectory().createDirectory();
        pairedDevicesFile_.replaceWithText(juce::JSON::toString(juce::var(root.release()), false));
    }

    void ClientManager::loadPairedDevicesLocked()
    {
        if (pairedDevicesFile_ == juce::File{} || !pairedDevicesFile_.existsAsFile())
            return;
        const auto v = juce::JSON::parse(pairedDevicesFile_.loadFileAsString());
        if (!v.isObject() || !v["devices"].isArray() || v["devices"].getArray() == nullptr)
            return;

        pairedDevices_.clear();
        for (const auto& item : *v["devices"].getArray())
        {
            if (!item.isObject())
                continue;
            PairedDeviceRecord rec;
            rec.deviceId = item["deviceId"].toString().toStdString();
            rec.name = item["name"].toString().toStdString();
            rec.tokenSha256 = item["tokenSha256"].toString().toStdString();
            rec.role = roleFromString(item["role"].toString()).value_or(ClientRole::Operator);
            rec.pairedAtEpochMs = static_cast<juce::int64>(item["pairedAtEpochMs"]);
            rec.revoked = static_cast<bool>(item["revoked"]);
            if (!rec.deviceId.empty() && !rec.tokenSha256.empty())
                pairedDevices_.push_back(std::move(rec));
        }
    }

    std::vector<PairedDeviceRecord> ClientManager::getPairedDevices() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return pairedDevices_;
    }

    bool ClientManager::setPairedDeviceRole(const std::string& deviceId, ClientRole newRole)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool found = false;
        for (auto& d : pairedDevices_)
        {
            if (d.deviceId == deviceId)
            {
                d.role = newRole;
                found = true;
                break;
            }
        }
        if (found)
        {
            for (auto& c : clients_)
            {
                if (c->deviceId == deviceId)
                    c->role = newRole;
            }
            savePairedDevicesLocked();
        }
        return found;
    }

    bool ClientManager::revokePairedDevice(const std::string& deviceId)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool found = false;
        for (auto& d : pairedDevices_)
        {
            if (d.deviceId == deviceId)
            {
                d.revoked = true;
                found = true;
                break;
            }
        }
        if (found)
        {
            for (auto& c : clients_)
            {
                if (c->deviceId == deviceId)
                    c->authenticated = false;
            }
            savePairedDevicesLocked();
        }
        return found;
    }

    PairedAuthOutcome ClientManager::authenticateCredentials(const std::string& remoteAddress,
                                                           const std::string& pin,
                                                           const std::string& pairingCode,
                                                           const std::string& deviceToken,
                                                           const std::string& deviceName,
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
            return { AuthAttemptStatus::LockedOut, retrySec, state.consecutiveFailures, ClientRole::Control, {}, {} };
        }

        // Path 1: 256-bit persistent device token
        if (!deviceToken.empty())
        {
            const std::string presentedHash = sha256Hex(deviceToken);
            for (const auto& rec : pairedDevices_)
            {
                if (!rec.revoked && constantTimeEquals(presentedHash, rec.tokenSha256))
                {
                    state.consecutiveFailures = 0;
                    state.lockedUntil = Clock::time_point::min();
                    return { AuthAttemptStatus::Success, 0, 0, rec.role, rec.deviceId, {} };
                }
            }
            ++state.consecutiveFailures;
            int lockoutSec = 0;
            if (state.consecutiveFailures >= kLockoutThreshold)
            {
                const int exponent = std::min(state.consecutiveFailures - kLockoutThreshold, 10);
                lockoutSec = std::min(kMaxLockoutSeconds, 1 << exponent);
                state.lockedUntil = now + std::chrono::seconds(lockoutSec);
            }
            recordFailedAttemptLocked(addr, "invalid_token", state.consecutiveFailures, lockoutSec);
            return { AuthAttemptStatus::InvalidPin, lockoutSec, state.consecutiveFailures, ClientRole::Control, {}, {} };
        }

        // Path 2: One-time pairing code -> mints fresh 256-bit random token once
        if (!pairingCode.empty())
        {
            const bool codeOk = hasActivePairingCode_
                             && pairingCodeExpiresAt_ > now
                             && constantTimeEquals(pairingCode, activePairingCode_);
            if (codeOk)
            {
                hasActivePairingCode_ = false; // consume one-time code immediately
                activePairingCode_.clear();

                const std::string newToken = generateRandomToken256Bit();
                PairedDeviceRecord rec;
                rec.deviceId = "dev_" + std::to_string(nextDeviceId_++);
                rec.name = deviceName.empty() ? "Paired Device" : deviceName;
                rec.tokenSha256 = sha256Hex(newToken);
                rec.role = activePairingRole_;
                rec.pairedAtEpochMs = juce::Time::currentTimeMillis();
                rec.revoked = false;
                pairedDevices_.push_back(rec);
                savePairedDevicesLocked();

                state.consecutiveFailures = 0;
                state.lockedUntil = Clock::time_point::min();
                return { AuthAttemptStatus::Success, 0, 0, rec.role, rec.deviceId, newToken };
            }

            ++state.consecutiveFailures;
            int lockoutSec = 0;
            if (state.consecutiveFailures >= kLockoutThreshold)
            {
                const int exponent = std::min(state.consecutiveFailures - kLockoutThreshold, 10);
                lockoutSec = std::min(kMaxLockoutSeconds, 1 << exponent);
                state.lockedUntil = now + std::chrono::seconds(lockoutSec);
            }
            recordFailedAttemptLocked(addr, "invalid_pairing_code", state.consecutiveFailures, lockoutSec);
            return { AuthAttemptStatus::InvalidPin, lockoutSec, state.consecutiveFailures, ClientRole::Control, {}, {} };
        }

        // Path 3: PIN pairing fallback (CTRL SEC-4)
        const bool matched = isValidPin(currentPin_) && constantTimeEquals(pin, currentPin_);
        if (matched)
        {
            state.consecutiveFailures = 0;
            state.lockedUntil = Clock::time_point::min();
            return { AuthAttemptStatus::Success, 0, 0, ClientRole::Control, {}, {} };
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
        return { AuthAttemptStatus::InvalidPin, lockoutSec, state.consecutiveFailures, ClientRole::Control, {}, {} };
    }

    bool ClientManager::isCommandAllowedForRole(ClientRole role,
                                                const DSDCPCommand& cmd,
                                                std::string& outDenialReason)
    {
        if (role == ClientRole::Control)
            return true;

        if (role == ClientRole::View)
        {
            switch (cmd.method)
            {
                case CommandMethod::ParamGet:
                case CommandMethod::PresetList:
                case CommandMethod::SourceList:
                case CommandMethod::PluginList:
                case CommandMethod::SyncRequest:
                case CommandMethod::SystemInfo:
                    return true;
                default:
                    outDenialReason = "Role 'view' permits read-only telemetry queries only";
                    return false;
            }
        }

        // Role == ClientRole::Operator (presets recall, mutes, faders; no routing/devices/server settings)
        switch (cmd.method)
        {
            case CommandMethod::ChannelMute:
            case CommandMethod::ChannelFader:
            case CommandMethod::ChannelPan:
            case CommandMethod::ChannelSolo:
            case CommandMethod::ChannelOn:
            case CommandMethod::ChannelPfl:
            case CommandMethod::ChannelAfl:
            case CommandMethod::ChannelDm:
            case CommandMethod::OutputMute:
            case CommandMethod::OutputFader:
            case CommandMethod::ParamGet:
            case CommandMethod::PresetList:
            case CommandMethod::PresetRecall:
            case CommandMethod::SourceList:
            case CommandMethod::PluginList:
            case CommandMethod::LoudnessReset:
            case CommandMethod::RecStart:
            case CommandMethod::RecStop:
            case CommandMethod::RecMarker:
            case CommandMethod::TalkbackSet:
            case CommandMethod::MonitorSet:
            case CommandMethod::DelayDump:
            case CommandMethod::SyncRequest:
            case CommandMethod::SystemInfo:
                return true;

            case CommandMethod::ParamSet:
            {
                const std::string id = cmd.params["id"].toString().toStdString();
                if (isParamAllowedForOperator(id))
                    return true;
                outDenialReason = "Role 'operator' cannot modify parameter '" + id + "'";
                return false;
            }

            case CommandMethod::ParamSetMany:
            {
                const auto itemsVar = cmd.params.hasProperty("items") ? cmd.params["items"] : cmd.params["params"];
                if (itemsVar.isArray() && itemsVar.getArray() != nullptr)
                {
                    for (const auto& item : *itemsVar.getArray())
                    {
                        const std::string id = item["id"].toString().toStdString();
                        if (!isParamAllowedForOperator(id))
                        {
                            outDenialReason = "Role 'operator' cannot modify parameter '" + id + "'";
                            return false;
                        }
                    }
                }
                return true;
            }

            default:
                outDenialReason = "Method '" + toString(cmd.method).toStdString()
                                + "' requires role 'control' (denied for 'operator')";
                return false;
        }
    }

    bool ClientManager::checkAndConsumeCommandQuota(const std::string& connectionId, Clock::time_point now)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& c : clients_)
        {
            if (c->connectionId == connectionId)
            {
                const auto cutoff = now - std::chrono::seconds(1);
                while (!c->commandWindow.empty() && c->commandWindow.front() < cutoff)
                    c->commandWindow.pop_front();
                if (static_cast<int>(c->commandWindow.size()) >= kRateLimitCmdsPerSec)
                    return false;
                c->commandWindow.push_back(now);
                return true;
            }
        }
        return true;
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
                                                                  int protocolVersion,
                                                                  bool preAuthenticated,
                                                                  ClientRole role,
                                                                  const std::string& deviceId)
    {
        std::lock_guard<std::mutex> lock(mutex_);

        const bool authOk = preAuthenticated || (isValidPin(currentPin_) && constantTimeEquals(pin, currentPin_));

        // Check if already registered
        for (auto& c : clients_)
        {
            if (c->connectionId == connectionId)
            {
                c->name = name;
                c->type = type;
                c->protocolVersion = (protocolVersion >= 2) ? 2 : 1;
                c->role = role;
                c->deviceId = deviceId;
                c->authenticated = authOk;
                c->webSocket = ws;
                return c;
            }
        }

        auto session = std::make_shared<ClientSession>();
        session->connectionId = connectionId;
        session->clientId = "c_" + std::to_string(nextClientId_++);
        session->deviceId = deviceId;
        session->name = name.empty() ? "Remote Client" : name;
        session->type = type.empty() ? "control_surface" : type;
        session->protocolVersion = (protocolVersion >= 2) ? 2 : 1;
        session->role = role;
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

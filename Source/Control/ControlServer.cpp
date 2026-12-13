#include "Control/ControlServer.h"
#include "Audio/AudioEngine.h"

namespace dsd::control
{
    ControlServer::ControlServer(AudioEngine& engine, int port)
        : engine_(engine)
        , port_(port)
        , commandDispatcher_(engine)
        , stateObserver_(engine, 60)
        , oscServer_(engine)
    {
        stateObserver_.setSystemTelemetryProvider([this]()
        {
            auto sysExtra = std::make_unique<juce::DynamicObject>();
            sysExtra->setProperty("connectedClients", clientManager_.getConnectedCount());
            sysExtra->setProperty("authenticatedClients", clientManager_.getAuthenticatedCount());

            auto dsdcpObj = std::make_unique<juce::DynamicObject>();
            dsdcpObj->setProperty("running", webSocketServer_.isRunning());
            dsdcpObj->setProperty("host", juce::String(webSocketServer_.getHost()));
            dsdcpObj->setProperty("port", webSocketServer_.getPort());
            dsdcpObj->setProperty("tls", webSocketServer_.isTlsEnabled());

            auto oscObj = std::make_unique<juce::DynamicObject>();
            oscObj->setProperty("running", oscServer_.isRunning());
            oscObj->setProperty("udpPort", oscServer_.getUdpPort());
            oscObj->setProperty("tcpPort", oscServer_.getTcpPort());

            auto serversObj = std::make_unique<juce::DynamicObject>();
            serversObj->setProperty("dsdcp", juce::var(dsdcpObj.release()));
            serversObj->setProperty("osc", juce::var(oscObj.release()));
            sysExtra->setProperty("serverStates", juce::var(serversObj.release()));
            return juce::var(sysExtra.release());
        });
        stateObserver_.addListener(this);

        webSocketServer_.setMessageCallback(
            [this](std::shared_ptr<ix::ConnectionState> state,
                   ix::WebSocket& ws,
                   const ix::WebSocketMessagePtr& msg)
            {
                onClientMessage(state, ws, msg);
            });
    }

    ControlServer::~ControlServer()
    {
        stop();
        stateObserver_.removeListener(this);
    }

    bool ControlServer::isPrivateLanIPv4(const juce::IPAddress& ip) noexcept
    {
        if (ip.isIPv6)
            return false;

        const uint8_t b0 = ip.address[0];
        const uint8_t b1 = ip.address[1];
        const uint8_t b3 = ip.address[3];

        if (b0 == 0 || b0 == 127 || b0 >= 224 || b3 == 255)
            return false;
        if (b0 == 169 && b1 == 254)
            return false;

        return (b0 == 10)
            || (b0 == 172 && b1 >= 16 && b1 <= 31)
            || (b0 == 192 && b1 == 168);
    }

    std::vector<std::string> ControlServer::getPrivateLanIPv4Addresses()
    {
        std::vector<std::string> result;
        const auto ips = juce::IPAddress::getAllAddresses(false);
        for (const auto& ip : ips)
        {
            if (isPrivateLanIPv4(ip))
                result.push_back(ip.toString().toStdString());
        }
        return result;
    }

    std::string ControlServer::getDefaultLanBindAddress()
    {
        const auto lans = getPrivateLanIPv4Addresses();
        if (!lans.empty())
            return lans.front();
        return "127.0.0.1";
    }

    std::string ControlServer::sanitizeBindInterface(const std::string& host)
    {
        if (host == "0.0.0.0" || host == "127.0.0.1")
            return host;

        if (!host.empty())
        {
            const auto lans = getPrivateLanIPv4Addresses();
            for (const auto& lan : lans)
            {
                if (lan == host)
                    return host;
            }
        }
        return getDefaultLanBindAddress();
    }

    bool ControlServer::ensureTlsIdentity(const juce::File& tlsDir, const std::string& commonHost)
    {
        const std::string host = commonHost.empty() ? getDefaultLanBindAddress() : commonHost;
        return TlsIdentityManager::ensureSelfSignedIdentity(
            tlsDir, host, getPrivateLanIPv4Addresses(), tlsIdentity_, lastTlsError_);
    }

    bool ControlServer::start(int port, const std::string& host, bool useTls)
    {
        port_ = port;
        const std::string bindHost = host.empty() ? std::string("127.0.0.1") : host;
        if (useTls)
        {
            if (tlsIdentity_.certPath.empty() || tlsIdentity_.keyPath.empty())
            {
                if (!ensureTlsIdentity(TlsIdentityManager::getDefaultTlsDirectory(), bindHost))
                    return false;
            }
            webSocketServer_.setTlsConfig(true, tlsIdentity_.certPath, tlsIdentity_.keyPath);
        }
        else
        {
            webSocketServer_.setTlsConfig(false, {}, {});
        }

        if (!webSocketServer_.start(port_, bindHost))
            return false;

        if (telemetryShmWriter_ != nullptr)
            telemetryShmWriter_->setRemoteServerRunning(true);

        stateObserver_.start();
        return true;
    }

    bool ControlServer::startWithTls(const juce::File& tlsDir, int port, const std::string& host)
    {
        const std::string bindHost = host.empty() ? std::string("127.0.0.1") : host;
        if (!ensureTlsIdentity(tlsDir, bindHost))
            return false;
        return start(port, bindHost, true);
    }

    void ControlServer::stop()
    {
        stopLocalLink();
        oscServer_.stop();
        stateObserver_.stop();
        webSocketServer_.stop();
        clientManager_.clear();
    }

    bool ControlServer::startLocalLink(const std::string& pipeNameOverride,
                                       const std::string& shmNameOverride)
    {
        if (localLinkServer_ != nullptr && localLinkServer_->isRunning())
            return true;

        telemetryShmWriter_ = std::make_unique<TelemetryShmWriter>(engine_, shmNameOverride, 60);
        telemetryShmWriter_->setRemoteServerRunning(webSocketServer_.isRunning());
        if (!telemetryShmWriter_->start())
        {
            telemetryShmWriter_.reset();
            return false;
        }

        localLinkServer_ = std::make_unique<LocalLinkServer>(
            engine_, commandDispatcher_, stateObserver_, *telemetryShmWriter_, pipeNameOverride);
        if (!localLinkServer_->start())
        {
            localLinkServer_.reset();
            telemetryShmWriter_->stop();
            telemetryShmWriter_.reset();
            return false;
        }

        stateObserver_.start();
        return true;
    }

    void ControlServer::stopLocalLink()
    {
        if (localLinkServer_ != nullptr)
        {
            localLinkServer_->stop();
            localLinkServer_.reset();
        }
        if (telemetryShmWriter_ != nullptr)
        {
            telemetryShmWriter_->stop();
            telemetryShmWriter_.reset();
        }
    }

    bool ControlServer::isLocalLinkRunning() const noexcept
    {
        return localLinkServer_ != nullptr && localLinkServer_->isRunning();
    }

    bool ControlServer::isRunning() const
    {
        return webSocketServer_.isRunning();
    }

    int ControlServer::getPort() const
    {
        return webSocketServer_.getPort();
    }

    std::string ControlServer::getBoundHost() const
    {
        return webSocketServer_.getHost();
    }

    bool ControlServer::setPin(const juce::String& pin)
    {
        return clientManager_.setPin(pin.toStdString());
    }

    juce::String ControlServer::getPin() const
    {
        return juce::String(clientManager_.getPin());
    }

    std::string ControlServer::generateOneTimePairingCode(ClientRole role, int ttlSeconds)
    {
        return clientManager_.generateOneTimePairingCode(role, ttlSeconds);
    }

    juce::String ControlServer::getPairingQrPayload(const std::string& hostOverride)
    {
        std::string effectiveHost = hostOverride;
        if (effectiveHost.empty())
        {
            effectiveHost = getBoundHost();
            if (effectiveHost.empty() || effectiveHost == "0.0.0.0")
                effectiveHost = getDefaultLanBindAddress();
        }

        const int port = (getPort() > 0) ? getPort() : port_;
        const std::string code = clientManager_.getOrCreateActivePairingCode(ClientRole::Control, 300);

        auto obj = std::make_unique<juce::DynamicObject>();
        obj->setProperty("url", "wss://" + juce::String(effectiveHost) + ":" + juce::String(port));
        obj->setProperty("fingerprint", juce::String(tlsIdentity_.sha256Fingerprint));
        obj->setProperty("code", juce::String(code));
        return juce::JSON::toString(juce::var(obj.release()), false);
    }

    int ControlServer::getConnectedClientCount() const
    {
        return clientManager_.getConnectedCount();
    }

    int ControlServer::getAuthenticatedClientCount() const
    {
        return clientManager_.getAuthenticatedCount();
    }

    void ControlServer::onClientMessage(std::shared_ptr<ix::ConnectionState> connectionState,
                                         ix::WebSocket& webSocket,
                                         const ix::WebSocketMessagePtr& msg)
    {
        if (!connectionState)
            return;

        const std::string connId = connectionState->getId();

        if (msg->type == ix::WebSocketMessageType::Open)
        {
            // Client connected; waiting for hello handshake
            return;
        }
        else if (msg->type == ix::WebSocketMessageType::Close)
        {
            clientManager_.unregisterClient(connId);
            return;
        }
        else if (msg->type == ix::WebSocketMessageType::Message)
        {
            SnapshotEngine::ScopedReceiveTimestamp rxGuard;
            if (msg->str.size() > DSDCP_MAX_MESSAGE_BYTES)
            {
                webSocketServer_.sendText(webSocket,
                    serialiseError(ErrorCode::UnknownMethod, "Message exceeds 64 KiB DSDCP limit").toStdString());
                return;
            }
            auto frame = parseFrame(juce::String::fromUTF8(msg->str.data(), static_cast<int>(msg->str.size())));
            if (frame.type == MessageType::Unknown)
            {
                webSocketServer_.sendText(webSocket,
                    serialiseError(ErrorCode::UnknownMethod,
                                   frame.parseError.isNotEmpty() ? frame.parseError : "Invalid DSDCP message").toStdString());
                return;
            }

            switch (frame.type)
            {
                case MessageType::Hello:
                    handleHello(connId, connectionState->getRemoteIp(), webSocket, frame);
                    break;
                case MessageType::Subscribe:
                    handleSubscribe(connId, webSocket, frame);
                    break;
                case MessageType::Command:
                    handleCommand(connId, webSocket, frame);
                    break;
                case MessageType::Ping:
                    handlePing(webSocket, frame);
                    break;
                case MessageType::Goodbye:
                    handleGoodbye(connId, webSocket, frame);
                    break;
                default:
                    webSocketServer_.sendText(webSocket,
                        serialiseError(ErrorCode::UnknownMethod, "Unsupported message type").toStdString());
                    break;
            }
        }
    }

    void ControlServer::handleHello(const std::string& connectionId,
                                    const std::string& remoteIp,
                                    ix::WebSocket& ws,
                                    const ParseResult& frame)
    {
        // Protocol name & version check
        if (!frame.root.hasProperty("protocol") || frame.root["protocol"].toString() != "DSDCP")
        {
            webSocketServer_.sendText(ws,
                serialiseError(ErrorCode::VersionMismatch, "Invalid protocol; expected 'DSDCP'").toStdString());
            return;
        }

        if (!frame.root.hasProperty("version"))
        {
            webSocketServer_.sendText(ws,
                serialiseError(ErrorCode::VersionMismatch, "Unsupported protocol version").toStdString());
            return;
        }
        const int clientVersion = static_cast<int>(frame.root["version"]);
        if (clientVersion != DSDCP_VERSION_V1 && clientVersion != DSDCP_VERSION_V2)
        {
            webSocketServer_.sendText(ws,
                serialiseError(ErrorCode::VersionMismatch, "Unsupported protocol version").toStdString());
            return;
        }

        // Extract client info
        std::string clientName = "Remote Client";
        std::string clientType = "control_surface";
        if (frame.root.hasProperty("client") && frame.root["client"].isObject())
        {
            const auto& c = frame.root["client"];
            if (c.hasProperty("name")) clientName = c["name"].toString().toStdString();
            if (c.hasProperty("type")) clientType = c["type"].toString().toStdString();
        }

        // Check authentication credentials: 256-bit device token, one-time pairing code, or PIN
        std::string pin, pairingCode, deviceToken;
        if (frame.root.hasProperty("auth") && frame.root["auth"].isObject())
        {
            const auto& a = frame.root["auth"];
            if (a.hasProperty("pin"))   pin         = a["pin"].toString().toStdString();
            if (a.hasProperty("code"))  pairingCode = a["code"].toString().toStdString();
            if (a.hasProperty("token")) deviceToken = a["token"].toString().toStdString();
        }

        const auto authResult = clientManager_.authenticateCredentials(
            remoteIp, pin, pairingCode, deviceToken, clientName);
        engine_.getAlarmMonitor().setRemoteIntrusionActive(clientManager_.getLockedOutAddressCount() > 0);
        if (authResult.status == AuthAttemptStatus::LockedOut)
        {
            stateObserver_.pollV2Events(false);
            webSocketServer_.sendText(ws,
                serialiseError(ErrorCode::LockedOut,
                               "Too many failed authentication attempts; locked out for "
                               + juce::String(authResult.retryAfterSeconds) + " s").toStdString());
            return;
        }
        if (authResult.status == AuthAttemptStatus::InvalidPin)
        {
            if (clientManager_.getLockedOutAddressCount() > 0)
                stateObserver_.pollV2Events(false);
            webSocketServer_.sendText(ws,
                serialiseError(ErrorCode::NotAuthenticated, "Invalid credentials (PIN, pairing code, or device token)").toStdString());
            return;
        }

        // Locate std::shared_ptr<ix::WebSocket> from active clients set
        std::shared_ptr<ix::WebSocket> wsPtr;
        for (const auto& c : webSocketServer_.getClients())
        {
            if (c.get() == &ws)
            {
                wsPtr = c;
                break;
            }
        }

        auto session = clientManager_.registerClient(
            connectionId, wsPtr, clientName, clientType, pin, clientVersion,
            true, authResult.assignedRole, authResult.deviceId);

        // Send welcome
        auto capObj = std::make_unique<juce::DynamicObject>();
        capObj->setProperty("channels", NUM_CHANNELS_LEVEL1);
        capObj->setProperty("outputs",  NUM_OUTPUT_BUSES_LEVEL1);
        capObj->setProperty("protocolVersion", session->protocolVersion);

        juce::Array<juce::var> matrixDim;
        matrixDim.add(NUM_CHANNELS_LEVEL1);
        matrixDim.add(NUM_OUTPUT_BUSES_LEVEL1);
        capObj->setProperty("routingMatrix", matrixDim);

        auto welcomeJson = serialiseWelcome(
            session->clientId,
            juce::var(capObj.release()),
            session->protocolVersion,
            roleToString(session->role),
            juce::String(authResult.issuedDeviceToken),
            juce::String(authResult.deviceId));
        webSocketServer_.sendText(ws, welcomeJson.toStdString());

        // Immediately push initial full sync snapshot
        auto syncJson = stateObserver_.getFullSyncJson();
        webSocketServer_.sendText(ws, syncJson.toStdString());
    }

    void ControlServer::handleSubscribe(const std::string& connectionId,
                                        ix::WebSocket& ws,
                                        const ParseResult& frame)
    {
        auto client = clientManager_.getClient(connectionId);
        if (!client || !client->authenticated)
        {
            webSocketServer_.sendText(ws,
                serialiseError(ErrorCode::NotAuthenticated, "Client not authenticated").toStdString());
            return;
        }

        std::vector<std::string> categories;
        const auto extractArr = [&](const juce::var& arrVar)
        {
            if (arrVar.isArray() && arrVar.getArray() != nullptr)
            {
                for (const auto& item : *arrVar.getArray())
                    categories.push_back(item.toString().toStdString());
            }
        };
        if (frame.root.hasProperty("topics"))
            extractArr(frame.root["topics"]);
        if (frame.root.hasProperty("events"))
            extractArr(frame.root["events"]);

        bool metering = client->meteringSubscribed;
        int meterInterval = client->meterIntervalMs;
        if (std::find(categories.begin(), categories.end(), "meter") != categories.end())
            metering = true;

        if (frame.root.hasProperty("meters") && frame.root["meters"].isObject())
        {
            const auto& m = frame.root["meters"];
            if (m.hasProperty("enabled"))
                metering = static_cast<bool>(m["enabled"]);
            if (m.hasProperty("intervalMs"))
                meterInterval = static_cast<int>(m["intervalMs"]);
        }

        clientManager_.updateSubscriptions(connectionId, categories, metering, meterInterval);

        // Enable or disable StateObserver telemetry streams based on collective subscriber interest
        stateObserver_.setMeteringEnabled(clientManager_.hasAnyMeteringSubscriber());
        stateObserver_.setLoudnessTelemetryEnabled(clientManager_.hasAnyTopicSubscriber("loudness"));
        stateObserver_.setSystemTelemetryEnabled(clientManager_.hasAnyTopicSubscriber("system"));
    }

    void ControlServer::handleCommand(const std::string& connectionId,
                                      ix::WebSocket& ws,
                                      const ParseResult& frame)
    {
        auto client = clientManager_.getClient(connectionId);
        if (!client || !client->authenticated)
        {
            webSocketServer_.sendText(ws,
                serialiseError(ErrorCode::NotAuthenticated, "Client not authenticated").toStdString());
            return;
        }

        // v1 restriction: remote session.load / session.save are NOT allowed.
        // Checked before parsing so clients get PermissionDenied rather than a
        // generic unknown-method error.
        if (frame.root.hasProperty("method"))
        {
            const auto m = frame.root["method"].toString();
            if (m == "session.load" || m == "session.save")
            {
                webSocketServer_.sendText(ws,
                    serialiseResponse(DSDCPResponse::fail(frame.root["id"].toString(), ErrorCode::PermissionDenied,
                                                         "Remote session load/save is not allowed in v1")).toStdString());
                return;
            }
        }

        DSDCPCommand cmd;
        auto extractErr = extractCommand(frame, cmd, client->protocolVersion);
        if (extractErr.has_value())
        {
            webSocketServer_.sendText(ws, serialiseResponse(*extractErr).toStdString());
            return;
        }

        // SEC-7: per-client rate limit (500 cmds/sec)
        if (!clientManager_.checkAndConsumeCommandQuota(connectionId))
        {
            webSocketServer_.sendText(ws,
                serialiseResponse(DSDCPResponse::forCommandFail(
                    cmd, ErrorCode::RateLimitExceeded, "Rate limit exceeded (max 500 commands/s)")).toStdString());
            return;
        }

        // SEC-6: enforce client role (control, operator, view)
        std::string roleErr;
        if (!ClientManager::isCommandAllowedForRole(client->role, cmd, roleErr))
        {
            webSocketServer_.sendText(ws,
                serialiseResponse(DSDCPResponse::forCommandFail(
                    cmd, ErrorCode::PermissionDenied, juce::String(roleErr))).toStdString());
            return;
        }

        // M3-03 (B9 / CP-2): Execute directly on the calling network thread (no
        // MessageManager::callAsync). Numeric writes enqueue onto the lock-free
        // CommandRing when audio is active or write wait-free to ParamStore offline.
        std::uint64_t clientNumId = 0;
        if (!client->clientId.empty())
            clientNumId = static_cast<std::uint64_t>(std::hash<std::string>{}(client->clientId));
        std::uint64_t seq = cmd.seq.has_value() ? static_cast<std::uint64_t>(*cmd.seq) : 0ull;

        const auto resp = commandDispatcher_.execute(cmd, static_cast<uint32_t>(clientNumId), seq);
        const auto respJson = serialiseResponse(resp).toStdString();

        if (auto c = clientManager_.getClient(connectionId))
        {
            if (auto wsLocked = c->webSocket.lock())
            {
                webSocketServer_.sendText(wsLocked, respJson);
                if (cmd.method == CommandMethod::SyncRequest && resp.success)
                    webSocketServer_.sendText(wsLocked, stateObserver_.getFullSyncJson().toStdString());
            }
        }

        // Immediately poll when offline (or notify observer thread when audio
        // thread will drain CommandRing on the next block).
        if (engine_.isAudioCallbackActive())
            stateObserver_.notifyPollNow();
        else
        {
            stateObserver_.pollState();
            stateObserver_.pollV2Events(false);
        }
    }

    void ControlServer::handlePing(ix::WebSocket& ws, const ParseResult& frame)
    {
        juce::int64 ts = 0;
        if (frame.root.hasProperty("timestamp"))
            ts = static_cast<juce::int64>(frame.root["timestamp"]);

        webSocketServer_.sendText(ws, serialisePong(ts).toStdString());
    }

    void ControlServer::handleGoodbye(const std::string& connectionId,
                                      ix::WebSocket& ws,
                                      const ParseResult& /*frame*/)
    {
        clientManager_.unregisterClient(connectionId);
        ws.close();
    }

    void ControlServer::broadcastEvent(const juce::String& eventJson, const std::string& category)
    {
        const std::string text = eventJson.toStdString();
        auto authClients = clientManager_.getAuthenticatedClients();

        for (const auto& c : authClients)
        {
            if (category.empty() || c->isSubscribedTo(category))
            {
                if (auto ws = c->webSocket.lock())
                {
                    webSocketServer_.sendText(ws, text);
                }
            }
        }
    }

    void ControlServer::onStateEvents(const std::vector<juce::String>& events)
    {
        for (const auto& ev : events)
        {
            std::string cat = "channel.state";
            if (ev.contains("\"output.state\""))
                cat = "output.state";
            else if (ev.contains("\"route.state\""))
                cat = "route.state";

            broadcastEvent(ev, cat);
        }
    }

    void ControlServer::onMeterEvent(const juce::String& meterJson)
    {
        const std::string text = meterJson.toStdString();
        auto authClients = clientManager_.getAuthenticatedClients();

        for (const auto& c : authClients)
        {
            if (!c->meteringSubscribed && !(c->protocolVersion >= 2 && c->isSubscribedTo("meter")))
                continue;

            if (auto ws = c->webSocket.lock())
            {
                if (webSocketServer_.getBufferedAmount(ws) < 32768)
                {
                    if (c->protocolVersion >= 2 && c->isSubscribedTo("meter"))
                    {
                        auto v = juce::JSON::parse(meterJson);
                        if (auto* obj = v.getDynamicObject())
                        {
                            obj->setProperty("event", "meter");
                            obj->setProperty("source", "internal");
                            webSocketServer_.sendText(ws, juce::JSON::toString(v, false).toStdString());
                        }
                        else
                        {
                            webSocketServer_.sendText(ws, text);
                        }
                    }
                    else
                    {
                        webSocketServer_.sendText(ws, text);
                    }
                }
            }
        }
    }

    void ControlServer::onV2Events(const std::vector<juce::String>& v2Events)
    {
        auto authClients = clientManager_.getAuthenticatedClients();
        for (const auto& ev : v2Events)
        {
            const auto parsed = juce::JSON::parse(ev);
            const std::string topic = parsed["event"].toString().toStdString();
            if (topic.empty())
                continue;

            const std::string text = ev.toStdString();
            for (const auto& c : authClients)
            {
                if (c->protocolVersion >= 2 && c->isSubscribedTo(topic))
                {
                    if (auto ws = c->webSocket.lock())
                    {
                        if (webSocketServer_.getBufferedAmount(ws) < 65536)
                            webSocketServer_.sendText(ws, text);
                    }
                }
            }
        }
    }

} // namespace dsd::control

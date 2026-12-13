#pragma once

// DSD Control Protocol — Control Server (Stage C)
//
// The central coordinator for remote control surfaces:
//   - Owns and manages WebSocketServer and ClientManager
//   - Connects CommandDispatcher for inbound command execution
//   - Listens to StateObserver to broadcast state deltas and metering
//   - Executes remote commands directly on the network thread via lock-free CommandRing / ParamStore
//   - Manages client authentication, protocol handshakes, and full sync

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include "Control/DSDCPTypes.h"
#include "Control/DSDCPSerializer.h"
#include "Control/CommandDispatcher.h"
#include "Control/StateObserver.h"
#include "Control/ClientManager.h"
#include "Control/WebSocketServer.h"
#include "Control/TlsIdentity.h"
#include "Control/OscServer.h"
#include "Control/TelemetryShmWriter.h"
#include "Control/LocalLinkServer.h"
#include <memory>

namespace dsd
{
    class AudioEngine;
}

namespace dsd::control
{
    class ControlServer : public StateObserver::Listener
    {
    public:
        // engine: the underlying audio engine (sole source of truth)
        explicit ControlServer(AudioEngine& engine, int port = DSDCP_DEFAULT_PORT);
        ~ControlServer() override;

        // Server lifecycle & interface selection (CTRL SEC-1, SEC-2)
        bool start(int port = DSDCP_DEFAULT_PORT, const std::string& host = "127.0.0.1", bool useTls = false);
        bool startWithTls(const juce::File& tlsDir,
                          int port = DSDCP_DEFAULT_PORT,
                          const std::string& host = "127.0.0.1");
        bool ensureTlsIdentity(const juce::File& tlsDir, const std::string& commonHost = "");
        bool isTlsEnabled() const noexcept { return webSocketServer_.isTlsEnabled(); }
        TlsCertificateIdentity getTlsIdentity() const { return tlsIdentity_; }
        std::string getTlsFingerprint() const { return tlsIdentity_.sha256Fingerprint; }
        void stop();
        bool isRunning() const;

        // Local UI IPC + shared-memory telemetry (ARCH 12.2, CTRL 4.7, M5-03)
        bool startLocalLink(const std::string& pipeNameOverride = {},
                            const std::string& shmNameOverride = {});
        void stopLocalLink();
        bool isLocalLinkRunning() const noexcept;
        TelemetryShmWriter* getTelemetryShmWriter() noexcept { return telemetryShmWriter_.get(); }
        LocalLinkServer* getLocalLinkServer() noexcept { return localLinkServer_.get(); }
        int getPort() const;
        std::string getBoundHost() const;

        static bool isPrivateLanIPv4(const juce::IPAddress& ip) noexcept;
        static std::vector<std::string> getPrivateLanIPv4Addresses();
        static std::string getDefaultLanBindAddress();
        static std::string sanitizeBindInterface(const std::string& host);

        // PIN & QR / token pairing (CTRL SEC-3, SEC-4, SEC-6)
        bool setPin(const juce::String& pin);
        juce::String getPin() const;
        std::string generateOneTimePairingCode(ClientRole role = ClientRole::Control, int ttlSeconds = 300);
        juce::String getPairingQrPayload(const std::string& hostOverride = "");

        // Client metrics
        int getConnectedClientCount() const;
        int getAuthenticatedClientCount() const;
        std::vector<std::shared_ptr<ClientSession>> getAllClients() const { return clientManager_.getAllClients(); }

        // Accessors to subsystems
        ClientManager& getClientManager() noexcept { return clientManager_; }
        StateObserver& getStateObserver() noexcept { return stateObserver_; }
        CommandDispatcher& getCommandDispatcher() noexcept { return commandDispatcher_; }
        WebSocketServer& getWebSocketServer() noexcept { return webSocketServer_; }
        OscServer& getOscServer() noexcept { return oscServer_; }
        const OscServer& getOscServer() const noexcept { return oscServer_; }

        // StateObserver::Listener implementation
        void onStateEvents(const std::vector<juce::String>& events) override;
        void onMeterEvent(const juce::String& meterJson) override;
        void onV2Events(const std::vector<juce::String>& v2Events) override;

    private:
        void onClientMessage(std::shared_ptr<ix::ConnectionState> connectionState,
                             ix::WebSocket& webSocket,
                             const ix::WebSocketMessagePtr& msg);

        void handleHello(const std::string& connectionId,
                         const std::string& remoteIp,
                         ix::WebSocket& ws,
                         const ParseResult& frame);

        void handleSubscribe(const std::string& connectionId,
                             ix::WebSocket& ws,
                             const ParseResult& frame);

        void handleCommand(const std::string& connectionId,
                           ix::WebSocket& ws,
                           const ParseResult& frame);

        void handlePing(ix::WebSocket& ws,
                        const ParseResult& frame);

        void handleGoodbye(const std::string& connectionId,
                           ix::WebSocket& ws,
                           const ParseResult& frame);

        void broadcastEvent(const juce::String& eventJson, const std::string& category);

        AudioEngine& engine_;
        int port_ { DSDCP_DEFAULT_PORT };

        CommandDispatcher commandDispatcher_;
        StateObserver stateObserver_;
        ClientManager clientManager_;
        WebSocketServer webSocketServer_;
        TlsCertificateIdentity tlsIdentity_;
        std::string lastTlsError_;
        OscServer oscServer_;
        std::unique_ptr<TelemetryShmWriter> telemetryShmWriter_;
        std::unique_ptr<LocalLinkServer> localLinkServer_;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ControlServer)
    };

} // namespace dsd::control

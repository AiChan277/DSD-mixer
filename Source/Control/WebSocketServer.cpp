#include "Control/WebSocketServer.h"
#include <ixwebsocket/IXNetSystem.h>
#include <psa/crypto.h>
#include <iostream>

namespace dsd::control
{
    WebSocketServer::WebSocketServer()
    {
        ix::initNetSystem();
        psa_crypto_init();
    }

    WebSocketServer::~WebSocketServer()
    {
        stop();
        ix::uninitNetSystem();
    }

    void WebSocketServer::setTlsConfig(bool enabled, const std::string& certPath, const std::string& keyPath)
    {
        tlsEnabled_.store(enabled);
        certPath_ = certPath;
        keyPath_ = keyPath;
    }

    bool WebSocketServer::start(int port, const std::string& host)
    {
        stop();

        port_ = port;
        host_ = host.empty() ? "127.0.0.1" : host;
        server_ = std::make_unique<ix::WebSocketServer>(
            port_,
            host_,
            ix::SocketServer::kDefaultTcpBacklog,
            ix::SocketServer::kDefaultMaxConnections,
            ix::WebSocketServer::kDefaultHandShakeTimeoutSecs,
            AF_INET,
            5); // Keepalive ping prevents indefinite WSA_INFINITE blocking on orphaned peer closes
        server_->disablePerMessageDeflate();

        if (tlsEnabled_.load())
        {
            ix::SocketTLSOptions tlsOpts;
            tlsOpts.tls = true;
            tlsOpts.certFile = certPath_;
            tlsOpts.keyFile = keyPath_;
            tlsOpts.caFile = "NONE";
            if (!tlsOpts.isValid())
            {
                server_.reset();
                isRunning_.store(false);
                return false;
            }
            server_->setTLSOptions(tlsOpts);
        }

        if (messageCallback_)
        {
            server_->setOnClientMessageCallback(messageCallback_);
        }

        auto res = server_->listen();
        if (!res.first)
        {
            server_.reset();
            isRunning_.store(false);
            return false;
        }

        server_->start();
        isRunning_.store(true);
        return true;
    }

    void WebSocketServer::stop()
    {
        if (server_)
        {
            for (const auto& c : server_->getClients())
            {
                if (c)
                    c->close(1001, "Server shutting down");
            }
            server_->stop();
            server_.reset();
        }
        isRunning_.store(false);
    }

    void WebSocketServer::setMessageCallback(MessageCallback cb)
    {
        messageCallback_ = std::move(cb);
        if (server_)
        {
            server_->setOnClientMessageCallback(messageCallback_);
        }
    }

    bool WebSocketServer::sendText(ix::WebSocket& ws, const std::string& text)
    {
        auto info = ws.sendText(text);
        return info.success;
    }

    bool WebSocketServer::sendText(const std::shared_ptr<ix::WebSocket>& ws, const std::string& text)
    {
        if (ws && ws->getReadyState() == ix::ReadyState::Open)
        {
            auto info = ws->sendText(text);
            return info.success;
        }
        return false;
    }

    size_t WebSocketServer::getBufferedAmount(const std::shared_ptr<ix::WebSocket>& ws)
    {
        if (ws)
            return ws->bufferedAmount();
        return 0;
    }

    void WebSocketServer::broadcast(const std::vector<std::shared_ptr<ix::WebSocket>>& clients, const std::string& text)
    {
        for (const auto& ws : clients)
        {
            sendText(ws, text);
        }
    }

    std::set<std::shared_ptr<ix::WebSocket>> WebSocketServer::getClients()
    {
        if (server_)
        {
            return server_->getClients();
        }
        return {};
    }

} // namespace dsd::control

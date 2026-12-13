#include "Control/OscServer.h"
#include "Audio/AudioEngine.h"
#include "Audio/AudioTypes.h"
#include "Channel/ChannelManager.h"
#include "Channel/AudioChannel.h"
#include "Output/OutputManager.h"
#include "Output/OutputBus.h"
#include "Graph/MixerBusBank.h"
#include "Session/PresetManager.h"

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace dsd::control
{
    struct OscServer::SocketHandles
    {
        SOCKET udpSock { INVALID_SOCKET };
        SOCKET tcpListenSock { INVALID_SOCKET };

        struct TcpPeer
        {
            SOCKET sock { INVALID_SOCKET };
            std::string remoteIp;
            SlipDecoder slip;
        };
        std::vector<TcpPeer> tcpPeers;
    };

    namespace
    {
        bool isLoopbackIp(const std::string& ip) noexcept
        {
            return ip == "127.0.0.1" || ip == "::1" || ip == "localhost";
        }

        void closeSocketSafe(SOCKET& s) noexcept
        {
            if (s != INVALID_SOCKET)
            {
                closesocket(s);
                s = INVALID_SOCKET;
            }
        }

        std::string sockAddrToIpString(const sockaddr_in& addr)
        {
            char buf[INET_ADDRSTRLEN]{};
            inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf));
            return std::string(buf);
        }

        bool setNonBlocking(SOCKET s) noexcept
        {
            u_long mode = 1;
            return ioctlsocket(s, FIONBIO, &mode) == 0;
        }
    } // namespace

    OscServer::OscServer(AudioEngine& engine)
        : engine_(engine)
        , sockets_(std::make_unique<SocketHandles>())
    {
        engine_.getParamStore().addListener(this);
    }

    OscServer::~OscServer()
    {
        stop();
        engine_.getParamStore().removeListener(this);
    }

    bool OscServer::start(int udpPort, int tcpPort, const std::string& bindHost)
    {
        stop();

        WSADATA wsaData{};
        WSAStartup(MAKEWORD(2, 2), &wsaData);

        const std::string effectiveHost = bindHost.empty() ? std::string("127.0.0.1") : bindHost;
        sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        if (effectiveHost == "0.0.0.0")
            bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
        else if (inet_pton(AF_INET, effectiveHost.c_str(), &bindAddr.sin_addr) != 1)
            return false;

        if (udpPort >= 0)
        {
            SOCKET u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (u == INVALID_SOCKET)
                return false;

            bindAddr.sin_port = htons(static_cast<uint16_t>(udpPort));
            if (::bind(u, reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) == SOCKET_ERROR)
            {
                closeSocketSafe(u);
                return false;
            }
            sockaddr_in actual{};
            int actualLen = sizeof(actual);
            if (getsockname(u, reinterpret_cast<sockaddr*>(&actual), &actualLen) == 0)
                boundUdpPort_.store(static_cast<int>(ntohs(actual.sin_port)), std::memory_order_release);
            setNonBlocking(u);
            sockets_->udpSock = u;
        }
        else
        {
            boundUdpPort_.store(0, std::memory_order_release);
        }

        if (tcpPort >= 0)
        {
            SOCKET t = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (t == INVALID_SOCKET)
            {
                closeSocketSafe(sockets_->udpSock);
                return false;
            }

            BOOL reuse = TRUE;
            setsockopt(t, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

            bindAddr.sin_port = htons(static_cast<uint16_t>(tcpPort));
            if (::bind(t, reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) == SOCKET_ERROR
                || ::listen(t, 16) == SOCKET_ERROR)
            {
                closeSocketSafe(t);
                closeSocketSafe(sockets_->udpSock);
                return false;
            }
            sockaddr_in actual{};
            int actualLen = sizeof(actual);
            if (getsockname(t, reinterpret_cast<sockaddr*>(&actual), &actualLen) == 0)
                boundTcpPort_.store(static_cast<int>(ntohs(actual.sin_port)), std::memory_order_release);
            setNonBlocking(t);
            sockets_->tcpListenSock = t;
        }
        else
        {
            boundTcpPort_.store(0, std::memory_order_release);
        }

        {
            std::lock_guard<std::mutex> lock(configMutex_);
            bindHost_ = effectiveHost;
        }

        running_.store(true, std::memory_order_release);
        ioThread_ = std::thread([this]() { ioLoop(); });
        return true;
    }

    void OscServer::stop()
    {
        running_.store(false, std::memory_order_release);
        if (ioThread_.joinable() && ioThread_.get_id() != std::this_thread::get_id())
            ioThread_.join();

        if (sockets_ != nullptr)
        {
            closeSocketSafe(sockets_->udpSock);
            closeSocketSafe(sockets_->tcpListenSock);
            for (auto& p : sockets_->tcpPeers)
                closeSocketSafe(p.sock);
            sockets_->tcpPeers.clear();
        }
        boundUdpPort_.store(0, std::memory_order_release);
        boundTcpPort_.store(0, std::memory_order_release);
    }

    std::string OscServer::getBindHost() const
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        return bindHost_;
    }

    void OscServer::setClientAllowlist(std::vector<std::string> allowedIps)
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        clientAllowlist_ = std::move(allowedIps);
    }

    std::vector<std::string> OscServer::getClientAllowlist() const
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        return clientAllowlist_;
    }

    bool OscServer::isClientIpAllowed(const std::string& ip) const
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        if (isLoopbackIp(ip))
            return true;
        if (clientAllowlist_.empty())
            return false;
        return std::find(clientAllowlist_.begin(), clientAllowlist_.end(), ip) != clientAllowlist_.end();
    }

    void OscServer::setFeedbackTarget(const std::string& host, int port)
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        feedbackHost_ = host;
        feedbackPort_ = port;
    }

    std::string OscServer::getLastError() const
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        return lastError_;
    }

    std::string OscServer::oscAddressFromParamId(const std::string& id)
    {
        std::string addr = "/dsd/";
        addr.reserve(5 + id.size());
        for (char c : id)
            addr.push_back(c == '.' ? '/' : c);
        return addr;
    }

    std::string OscServer::paramIdFromOscAddress(const std::string& address)
    {
        constexpr const char* kPrefix = "/dsd/";
        if (address.rfind(kPrefix, 0) != 0)
            return {};
        std::string id = address.substr(5);
        for (char& c : id)
        {
            if (c == '/')
                c = '.';
        }
        return id;
    }

    bool OscServer::processRawPacket(const uint8_t* data, size_t size)
    {
        SnapshotEngine::ScopedReceiveTimestamp rxGuard;
        packetsReceived_.fetch_add(1, std::memory_order_relaxed);
        std::vector<OscMessage> msgs;
        std::string err;
        if (!parseOscPacket(data, size, msgs, err))
        {
            malformedRejected_.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(configMutex_);
            lastError_ = err;
            return false;
        }

        bool anyOk = false;
        for (const auto& m : msgs)
        {
            if (dispatchMessage(m))
                anyOk = true;
        }
        return anyOk;
    }

    bool OscServer::dispatchMessage(const OscMessage& msg)
    {
        if (msg.address.rfind("/dsd/", 0) != 0)
        {
            malformedRejected_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        if (engine_.isSurfaceLocked())
        {
            const bool endsWithMute = (msg.address.size() >= 5
                && msg.address.compare(msg.address.size() - 5, 5, "/mute") == 0);
            const bool allowed = (msg.address.rfind("/dsd/preset/recall", 0) == 0)
                || (msg.address == "/dsd/talkback")
                || (msg.address == "/dsd/delay/dump")
                || (msg.address == "/dsd/surface/lock")
                || endsWithMute;
            if (!allowed)
            {
                std::lock_guard<std::mutex> lock(configMutex_);
                lastError_ = "Surface locked (4230)";
                return false;
            }
        }

        const uint64_t seq = sequenceGen_.fetch_add(1, std::memory_order_relaxed);
        const bool syncOffline = !engine_.isAudioCallbackActive();

        // Preset recall commands (CTRL 5)
        if (msg.address == "/dsd/preset/recall")
        {
            if (msg.args.empty())
                return false;
            const auto& arg0 = msg.args[0];
            bool ok = false;
            if (arg0.type == OscArg::Type::Int32)
            {
                const int idx1 = arg0.i;
                const auto presets = engine_.getPresetManager().listPresets();
                if (idx1 >= 1 && idx1 <= static_cast<int>(presets.size()))
                    ok = engine_.getPresetManager().recallPresetById(
                        presets[static_cast<size_t>(idx1 - 1)].id, 0, seq, ParamWriteSource::Network, std::nullopt, nullptr, syncOffline);
            }
            else if (arg0.type == OscArg::Type::Float32 || arg0.type == OscArg::Type::Float64)
            {
                const int idx1 = static_cast<int>(std::llround(arg0.type == OscArg::Type::Float32 ? static_cast<double>(arg0.f) : arg0.d));
                const auto presets = engine_.getPresetManager().listPresets();
                if (idx1 >= 1 && idx1 <= static_cast<int>(presets.size()))
                    ok = engine_.getPresetManager().recallPresetById(
                        presets[static_cast<size_t>(idx1 - 1)].id, 0, seq, ParamWriteSource::Network, std::nullopt, nullptr, syncOffline);
            }
            else if (arg0.type == OscArg::Type::String)
            {
                ok = engine_.getPresetManager().recallPresetByName(
                    arg0.s, 0, seq, ParamWriteSource::Network, std::nullopt, nullptr, syncOffline);
                if (!ok)
                    ok = engine_.getPresetManager().recallPresetById(
                        arg0.s, 0, seq, ParamWriteSource::Network, std::nullopt, nullptr, syncOffline);
            }
            if (ok)
                messagesApplied_.fetch_add(1, std::memory_order_relaxed);
            return ok;
        }

        if (msg.address == "/dsd/preset/recall/name" && !msg.args.empty() && msg.args[0].type == OscArg::Type::String)
        {
            if (engine_.getPresetManager().recallPresetByName(
                    msg.args[0].s, 0, seq, ParamWriteSource::Network, std::nullopt, nullptr, syncOffline))
            {
                messagesApplied_.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
            return false;
        }

        if (msg.address == "/dsd/preset/recall/id" && !msg.args.empty() && msg.args[0].type == OscArg::Type::String)
        {
            if (engine_.getPresetManager().recallPresetById(
                    msg.args[0].s, 0, seq, ParamWriteSource::Network, std::nullopt, nullptr, syncOffline))
            {
                messagesApplied_.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
            return false;
        }

        if (msg.address == "/dsd/rec/start")
        {
            bool start = true;
            if (!msg.args.empty())
            {
                const auto& a = msg.args[0];
                if (a.type == OscArg::Type::BoolFalse || (a.type == OscArg::Type::Int32 && a.i == 0)
                    || (a.type == OscArg::Type::Float32 && a.f < 0.5f))
                    start = false;
            }
            const bool ok = start ? engine_.getRecorder().startRecording() : engine_.getRecorder().stopRecording();
            if (ok)
                messagesApplied_.fetch_add(1, std::memory_order_relaxed);
            return ok;
        }
        if (msg.address == "/dsd/rec/stop")
        {
            engine_.getRecorder().stopRecording();
            messagesApplied_.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        if (msg.address == "/dsd/rec/marker")
        {
            std::string label;
            if (!msg.args.empty() && msg.args[0].type == OscArg::Type::String)
                label = msg.args[0].s;
            engine_.getRecorder().addMarker(label, "osc");
            messagesApplied_.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        if (msg.address == "/dsd/talkback" && !msg.args.empty())
        {
            bool on = false;
            const auto& arg0 = msg.args[0];
            if (arg0.type == OscArg::Type::BoolTrue) on = true;
            else if (arg0.type == OscArg::Type::BoolFalse) on = false;
            else if (arg0.type == OscArg::Type::Int32) on = (arg0.i != 0);
            else if (arg0.type == OscArg::Type::Float32) on = (arg0.f >= 0.5f);
            else return false;

            if (engine_.getParamStore().setBoolById("sys.talkback.on", on, ParamWriteSource::Network, seq))
            {
                messagesApplied_.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
            return false;
        }

        // Standard ParamStore parameter mapping (/dsd/ch/3/fader -> ch.3.fader)
        const std::string paramId = paramIdFromOscAddress(msg.address);
        if (paramId.empty() || msg.args.empty())
            return false;

        auto& store = engine_.getParamStore();
        if (const auto idxOpt = store.findIndex(paramId); idxOpt.has_value())
        {
            const auto descOpt = store.getDescriptor(*idxOpt);
            if (!descOpt.has_value())
                return false;

            const auto& arg0 = msg.args[0];
            if (descOpt->type == ParamType::String)
            {
                if (arg0.type != OscArg::Type::String)
                    return false;
                if (store.setStringById(paramId, arg0.s, ParamWriteSource::Network, seq))
                {
                    messagesApplied_.fetch_add(1, std::memory_order_relaxed);
                    return true;
                }
                return false;
            }

            float parsedVal = 0.0f;
            if (descOpt->type == ParamType::Bool)
            {
                if (arg0.type == OscArg::Type::BoolTrue) parsedVal = 1.0f;
                else if (arg0.type == OscArg::Type::BoolFalse) parsedVal = 0.0f;
                else if (arg0.type == OscArg::Type::Int32) parsedVal = (arg0.i != 0) ? 1.0f : 0.0f;
                else if (arg0.type == OscArg::Type::Float32 && !std::isnan(arg0.f)) parsedVal = (arg0.f >= 0.5f) ? 1.0f : 0.0f;
                else if (arg0.type == OscArg::Type::Float64 && !std::isnan(arg0.d)) parsedVal = (arg0.d >= 0.5) ? 1.0f : 0.0f;
                else return false;
            }
            else if (descOpt->type == ParamType::Int)
            {
                double rawD = 0.0;
                if (arg0.type == OscArg::Type::Int32) rawD = static_cast<double>(arg0.i);
                else if (arg0.type == OscArg::Type::Float32 && std::isfinite(arg0.f)) rawD = static_cast<double>(arg0.f);
                else if (arg0.type == OscArg::Type::Float64 && std::isfinite(arg0.d)) rawD = arg0.d;
                else return false;
                parsedVal = static_cast<float>(std::clamp(std::round(rawD),
                                                          static_cast<double>(descOpt->minValue),
                                                          static_cast<double>(descOpt->maxValue)));
            }
            else
            {
                double rawD = 0.0;
                if (arg0.type == OscArg::Type::Float32) rawD = static_cast<double>(arg0.f);
                else if (arg0.type == OscArg::Type::Float64) rawD = arg0.d;
                else if (arg0.type == OscArg::Type::Int32) rawD = static_cast<double>(arg0.i);
                else return false;

                if (std::isinf(rawD) && rawD < 0.0 && descOpt->taper == ParamTaper::Fader)
                    parsedVal = descOpt->minValue;
                else if (!std::isfinite(rawD))
                    return false;
                else
                    parsedVal = static_cast<float>(std::clamp(rawD,
                                                              static_cast<double>(descOpt->minValue),
                                                              static_cast<double>(descOpt->maxValue)));
            }

            bool ok = false;
            if (engine_.isAudioCallbackActive())
                ok = engine_.getSnapshotEngine().enqueueParamWrite(
                    *idxOpt, parsedVal, -1.0f, 0, seq, ParamWriteSource::Network);
            else
                ok = store.setFloat(*idxOpt, parsedVal, ParamWriteSource::Network, seq);

            if (ok)
                messagesApplied_.fetch_add(1, std::memory_order_relaxed);
            return ok;
        }

        if (store.getStringParamExact(paramId).has_value() && msg.args[0].type == OscArg::Type::String)
        {
            if (store.setStringById(paramId, msg.args[0].s, ParamWriteSource::Network, seq))
            {
                messagesApplied_.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
        }

        return false;
    }

    void OscServer::onParamsChanged(const std::vector<ParamChangeEvent>& changes)
    {
        if (!running_.load(std::memory_order_relaxed) || !feedbackEnabled_.load(std::memory_order_relaxed))
            return;
        std::lock_guard<std::mutex> lock(feedbackMutex_);
        if (pendingFeedback_.size() > 4096)
            pendingFeedback_.erase(pendingFeedback_.begin(), pendingFeedback_.begin() + 2048);
        pendingFeedback_.insert(pendingFeedback_.end(), changes.begin(), changes.end());
    }

    void OscServer::sendOscFeedbackMessage(const OscMessage& msg)
    {
        std::vector<uint8_t> packet;
        if (!encodeOscMessage(msg, packet))
            return;

        std::string targetHost;
        int targetPort = 0;
        {
            std::lock_guard<std::mutex> lock(configMutex_);
            if (!feedbackHost_.empty() && feedbackPort_ > 0)
            {
                targetHost = feedbackHost_;
                targetPort = feedbackPort_;
            }
            else if (hasLastUdpPeer_ && lastUdpPeerPort_ > 0)
            {
                targetHost = lastUdpPeerHost_;
                targetPort = lastUdpPeerPort_;
            }
        }

        if (sockets_->udpSock != INVALID_SOCKET && !targetHost.empty() && targetPort > 0)
        {
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(static_cast<uint16_t>(targetPort));
            if (inet_pton(AF_INET, targetHost.c_str(), &dst.sin_addr) == 1)
            {
                if (::sendto(sockets_->udpSock,
                             reinterpret_cast<const char*>(packet.data()),
                             static_cast<int>(packet.size()),
                             0,
                             reinterpret_cast<const sockaddr*>(&dst),
                             sizeof(dst)) >= 0)
                {
                    feedbackSent_.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }

        if (!sockets_->tcpPeers.empty())
        {
            const auto slipPkt = slipEncode(packet.data(), packet.size());
            for (const auto& peer : sockets_->tcpPeers)
            {
                if (peer.sock != INVALID_SOCKET)
                {
                    if (::send(peer.sock,
                               reinterpret_cast<const char*>(slipPkt.data()),
                               static_cast<int>(slipPkt.size()),
                               0) >= 0)
                    {
                        feedbackSent_.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        }
    }

    void OscServer::flushFeedback()
    {
        if (!feedbackEnabled_.load(std::memory_order_relaxed))
            return;

        std::vector<ParamChangeEvent> batch;
        {
            std::lock_guard<std::mutex> lock(feedbackMutex_);
            batch.swap(pendingFeedback_);
        }
        const auto& store = engine_.getParamStore();
        for (const auto& ev : batch)
        {
            const auto descOpt = store.getDescriptor(ev.index);
            if (!descOpt.has_value())
                continue;

            OscMessage m;
            m.address = oscAddressFromParamId(ev.id);
            if (descOpt->type == ParamType::Bool)
                m.args.push_back(OscArg::makeBool(ev.value >= 0.5f));
            else if (descOpt->type == ParamType::Int)
                m.args.push_back(OscArg::makeInt(static_cast<int32_t>(std::llround(ev.value))));
            else if (descOpt->type == ParamType::String)
                m.args.push_back(OscArg::makeString(store.getStringById(ev.id)));
            else
                m.args.push_back(OscArg::makeFloat(ev.value));

            sendOscFeedbackMessage(m);
        }
    }

    void OscServer::emitMeterFeedback()
    {
        if (!meterFeedbackEnabled_.load(std::memory_order_relaxed))
            return;

        const auto& chMgr = engine_.getChannelManager();
        for (int c = 0; c < chMgr.getNumChannels(); ++c)
        {
            if (const auto* ch = chMgr.getChannel(c))
            {
                const auto& mv = ch->getMeter(MeterStage::PostFader);
                OscMessage m;
                m.address = "/dsd/meter/ch/" + std::to_string(c + 1);
                m.args.push_back(OscArg::makeFloat(mv.peakL.load(std::memory_order_relaxed)));
                m.args.push_back(OscArg::makeFloat(mv.peakR.load(std::memory_order_relaxed)));
                sendOscFeedbackMessage(m);
            }
        }

        const auto& outMgr = engine_.getOutputManager();
        for (int o = 0; o < outMgr.getNumOutputs(); ++o)
        {
            if (const auto* bus = outMgr.getOutput(o))
            {
                const auto& mv = bus->getMeterValues();
                OscMessage m;
                m.address = "/dsd/meter/out/" + std::to_string(o + 1);
                m.args.push_back(OscArg::makeFloat(mv.peakL.load(std::memory_order_relaxed)));
                m.args.push_back(OscArg::makeFloat(mv.peakR.load(std::memory_order_relaxed)));
                sendOscFeedbackMessage(m);
            }
        }

        if (const auto* mst = engine_.getBusBank().getMaster(0))
        {
            const auto& mv = mst->getMeterValues();
            OscMessage m;
            m.address = "/dsd/meter/master";
            m.args.push_back(OscArg::makeFloat(mv.peakL.load(std::memory_order_relaxed)));
            m.args.push_back(OscArg::makeFloat(mv.peakR.load(std::memory_order_relaxed)));
            sendOscFeedbackMessage(m);
        }
    }

    void OscServer::ioLoop()
    {
        auto lastMeterTick = std::chrono::steady_clock::now();
        std::vector<uint8_t> rxBuf(16384);

        while (running_.load(std::memory_order_acquire))
        {
            fd_set readSet;
            FD_ZERO(&readSet);
            if (sockets_->udpSock != INVALID_SOCKET)
                FD_SET(sockets_->udpSock, &readSet);
            if (sockets_->tcpListenSock != INVALID_SOCKET)
                FD_SET(sockets_->tcpListenSock, &readSet);
            for (const auto& peer : sockets_->tcpPeers)
            {
                if (peer.sock != INVALID_SOCKET)
                    FD_SET(peer.sock, &readSet);
            }

            timeval tv{ 0, 20000 }; // 20 ms
            const int ready = ::select(0, &readSet, nullptr, nullptr, &tv);

            if (ready > 0)
            {
                // 1. UDP datagrams
                if (sockets_->udpSock != INVALID_SOCKET && FD_ISSET(sockets_->udpSock, &readSet))
                {
                    for (;;)
                    {
                        sockaddr_in peerAddr{};
                        int peerLen = sizeof(peerAddr);
                        const int n = ::recvfrom(sockets_->udpSock,
                                                 reinterpret_cast<char*>(rxBuf.data()),
                                                 static_cast<int>(rxBuf.size()),
                                                 0,
                                                 reinterpret_cast<sockaddr*>(&peerAddr),
                                                 &peerLen);
                        if (n <= 0)
                            break;

                        const std::string ip = sockAddrToIpString(peerAddr);
                        if (!isClientIpAllowed(ip))
                        {
                            allowlistBlocked_.fetch_add(1, std::memory_order_relaxed);
                            continue;
                        }

                        {
                            std::lock_guard<std::mutex> lock(configMutex_);
                            hasLastUdpPeer_ = true;
                            lastUdpPeerHost_ = ip;
                            lastUdpPeerPort_ = static_cast<int>(ntohs(peerAddr.sin_port));
                        }

                        processRawPacket(rxBuf.data(), static_cast<size_t>(n));
                    }
                }

                // 2. TCP/SLIP accepts
                if (sockets_->tcpListenSock != INVALID_SOCKET && FD_ISSET(sockets_->tcpListenSock, &readSet))
                {
                    for (;;)
                    {
                        sockaddr_in peerAddr{};
                        int peerLen = sizeof(peerAddr);
                        SOCKET client = ::accept(sockets_->tcpListenSock,
                                                 reinterpret_cast<sockaddr*>(&peerAddr),
                                                 &peerLen);
                        if (client == INVALID_SOCKET)
                            break;

                        const std::string ip = sockAddrToIpString(peerAddr);
                        if (!isClientIpAllowed(ip))
                        {
                            allowlistBlocked_.fetch_add(1, std::memory_order_relaxed);
                            closeSocketSafe(client);
                            continue;
                        }
                        setNonBlocking(client);
                        SocketHandles::TcpPeer peer;
                        peer.sock = client;
                        peer.remoteIp = ip;
                        sockets_->tcpPeers.push_back(std::move(peer));
                    }
                }

                // 3. Existing TCP/SLIP streams
                for (size_t i = 0; i < sockets_->tcpPeers.size();)
                {
                    auto& peer = sockets_->tcpPeers[i];
                    if (peer.sock != INVALID_SOCKET && FD_ISSET(peer.sock, &readSet))
                    {
                        bool disconnected = false;
                        for (;;)
                        {
                            const int n = ::recv(peer.sock,
                                                 reinterpret_cast<char*>(rxBuf.data()),
                                                 static_cast<int>(rxBuf.size()),
                                                 0);
                            if (n > 0)
                            {
                                peer.slip.feed(rxBuf.data(), static_cast<size_t>(n),
                                               [this](const uint8_t* pkt, size_t len)
                                               {
                                                   processRawPacket(pkt, len);
                                               });
                            }
                            else if (n == 0)
                            {
                                disconnected = true;
                                break;
                            }
                            else
                            {
                                const int err = WSAGetLastError();
                                if (err != WSAEWOULDBLOCK)
                                    disconnected = true;
                                break;
                            }
                        }

                        if (disconnected)
                        {
                            closeSocketSafe(peer.sock);
                            sockets_->tcpPeers.erase(sockets_->tcpPeers.begin() + static_cast<std::ptrdiff_t>(i));
                            continue;
                        }
                    }
                    ++i;
                }
            }

            if (feedbackEnabled_.load(std::memory_order_relaxed))
            {
                engine_.getParamStore().flushDirtyNotifications();
                flushFeedback();
            }

            const auto now = std::chrono::steady_clock::now();
            if (now - lastMeterTick >= std::chrono::milliseconds(100)) // 10 Hz meter feedback (CTRL 5)
            {
                lastMeterTick = now;
                emitMeterFeedback();
            }
        }
    }

} // namespace dsd::control

#include "Control/LocalLinkServer.h"
#include "Control/CommandDispatcher.h"
#include "Control/TelemetryShmWriter.h"
#include "Audio/AudioEngine.h"
#include "Channel/AudioChannel.h"
#include "Channel/ChannelManager.h"
#include "Plugin/BuiltInPlugins.h"
#include "Plugin/PluginRack.h"

#include <juce_events/juce_events.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace dsd::control
{
    namespace
    {
        inline constexpr uint32_t kLocalUiNumericClientId = 0x55490001u;

        std::wstring utf8ToWide(const std::string& s)
        {
            if (s.empty())
                return {};
#ifdef _WIN32
            const int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
            if (needed <= 0)
                return {};
            std::wstring out(static_cast<size_t>(needed), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed);
            return out;
#else
            return std::wstring(s.begin(), s.end());
#endif
        }

        bool parseOneBasedInt(const juce::var& v, int& outVal) noexcept
        {
            if (!v.isInt() && !v.isInt64())
                return false;
            const auto iv = static_cast<juce::int64>(v);
            if (iv < 1 || iv > std::numeric_limits<int>::max())
                return false;
            outVal = static_cast<int>(iv);
            return true;
        }
    } // namespace

    LocalLinkServer::LocalLinkServer(AudioEngine& engine,
                                     CommandDispatcher& commandDispatcher,
                                     StateObserver& stateObserver,
                                     TelemetryShmWriter& telemetryWriter,
                                     const std::string& pipeNameOverride)
        : engine_(engine),
          commandDispatcher_(commandDispatcher),
          stateObserver_(stateObserver),
          telemetryWriter_(telemetryWriter),
          pipeName_(pipeNameOverride.empty() ? buildCanonicalLocalPipeNameUtf8() : pipeNameOverride)
    {
        subscribedTopics_ = {
            "param",
            "preset",
            "routing",
            "loudness",
            "system",
            "channel.state",
            "output.state",
            "route.state"
        };
    }

    LocalLinkServer::~LocalLinkServer()
    {
        aliveFlag_->store(false, std::memory_order_release);
        stop();
    }

    void LocalLinkServer::setQuitCallback(QuitCallback cb)
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        quitCallback_ = std::move(cb);
    }

    void LocalLinkServer::setProtocolMismatchCallback(ProtocolMismatchCallback cb)
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        mismatchCallback_ = std::move(cb);
    }

    void LocalLinkServer::setConnectionChangedCallback(ConnectionChangedCallback cb)
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        connectionCallback_ = std::move(cb);
    }

    bool LocalLinkServer::start()
    {
#ifndef _WIN32
        return false;
#else
        if (running_.load(std::memory_order_acquire))
            return true;

        if (!securityDesc_.isValid())
            return false;

        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (stopEvent_ == nullptr)
            return false;

        HANDLE initialPipe = createPipeInstance(true);
        if (initialPipe == INVALID_HANDLE_VALUE || initialPipe == nullptr)
        {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
            return false;
        }

        firstPipeDaclOk_.store(verifyHandleHasStrictlyCurrentUserDacl(initialPipe), std::memory_order_release);

        running_.store(true, std::memory_order_release);
        stateObserver_.addListener(this);

        acceptorThread_ = std::thread([this, initialPipe] {
            acceptorLoop(initialPipe);
        });
        return true;
#endif
    }

    void LocalLinkServer::stop()
    {
#ifdef _WIN32
        const bool wasRunning = running_.exchange(false, std::memory_order_acq_rel);
        if (!wasRunning && stopEvent_ == nullptr)
            return;

        if (stopEvent_ != nullptr)
            SetEvent(stopEvent_);

        {
            std::lock_guard<std::mutex> lock(activeSessionMutex_);
            if (activePipe_ != nullptr && activePipe_ != INVALID_HANDLE_VALUE)
                CancelIoEx(activePipe_, nullptr);
        }

        if (acceptorThread_.joinable() && acceptorThread_.get_id() != std::this_thread::get_id())
            acceptorThread_.join();

        stateObserver_.removeListener(this);

        std::vector<WorkerEntry> remaining;
        {
            std::lock_guard<std::mutex> lock(workersMutex_);
            remaining = std::move(workers_);
            workers_.clear();
        }
        for (auto& w : remaining)
        {
            if (w.thread.joinable() && w.thread.get_id() != std::this_thread::get_id())
                w.thread.join();
        }

        activeConnected_.store(false, std::memory_order_release);
        if (stopEvent_ != nullptr)
        {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
#else
        running_.store(false, std::memory_order_release);
#endif
    }

    void LocalLinkServer::reapFinishedWorkersLocked()
    {
        for (auto it = workers_.begin(); it != workers_.end();)
        {
            if (it->done != nullptr && it->done->load(std::memory_order_acquire))
            {
                if (it->thread.joinable() && it->thread.get_id() != std::this_thread::get_id())
                    it->thread.join();
                it = workers_.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

#ifdef _WIN32
    void* LocalLinkServer::createPipeInstance(bool firstInstance)
    {
        const std::wstring wideName = utf8ToWide(pipeName_);
        if (wideName.empty())
            return INVALID_HANDLE_VALUE;

        DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
        if (firstInstance)
            openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;

        return CreateNamedPipeW(
            wideName.c_str(),
            openMode,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES,
            65536,
            65536,
            0,
            static_cast<SECURITY_ATTRIBUTES*>(securityDesc_.getRawSecurityAttributes()));
    }

    void LocalLinkServer::acceptorLoop(void* initialPipeVoid)
    {
        HANDLE listenPipe = static_cast<HANDLE>(initialPipeVoid);

        while (running_.load(std::memory_order_acquire))
        {
            if (listenPipe == INVALID_HANDLE_VALUE)
            {
                listenPipe = createPipeInstance(false);
                if (listenPipe == INVALID_HANDLE_VALUE)
                {
                    if (WaitForSingleObject(stopEvent_, 20) == WAIT_OBJECT_0)
                        break;
                    continue;
                }
            }

            HANDLE ovEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ovEvent == nullptr)
            {
                CloseHandle(listenPipe);
                listenPipe = INVALID_HANDLE_VALUE;
                break;
            }

            OVERLAPPED ov{};
            ov.hEvent = ovEvent;

            const BOOL ok = ConnectNamedPipe(listenPipe, &ov);
            bool connected = false;

            if (ok)
            {
                connected = true;
            }
            else
            {
                const DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED)
                {
                    connected = true;
                }
                else if (err == ERROR_IO_PENDING)
                {
                    HANDLE waits[2] = { stopEvent_, ovEvent };
                    const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                    if (wr == WAIT_OBJECT_0 + 1)
                    {
                        DWORD dummy = 0;
                        connected = (GetOverlappedResult(listenPipe, &ov, &dummy, FALSE) != FALSE);
                    }
                    else
                    {
                        CancelIoEx(listenPipe, &ov);
                        DWORD dummy = 0;
                        GetOverlappedResult(listenPipe, &ov, &dummy, FALSE);
                        CloseHandle(ovEvent);
                        CloseHandle(listenPipe);
                        listenPipe = INVALID_HANDLE_VALUE;
                        break;
                    }
                }
            }

            CloseHandle(ovEvent);

            if (!connected || !running_.load(std::memory_order_acquire))
            {
                CloseHandle(listenPipe);
                listenPipe = INVALID_HANDLE_VALUE;
                continue;
            }

            HANDLE accepted = listenPipe;
            listenPipe = INVALID_HANDLE_VALUE;

            // Pre-arm the next listening instance immediately so simultaneous callers
            // connect cleanly and receive 4031 instead of hitting ERROR_PIPE_BUSY.
            listenPipe = createPipeInstance(false);

            auto doneFlag = std::make_shared<std::atomic<bool>>(false);
            {
                std::lock_guard<std::mutex> wlock(workersMutex_);
                reapFinishedWorkersLocked();
                workers_.push_back(WorkerEntry {
                    std::thread([this, accepted, doneFlag] {
                        handleClientPipe(accepted, doneFlag);
                    }),
                    doneFlag
                });
            }
        }

        if (listenPipe != INVALID_HANDLE_VALUE)
            CloseHandle(listenPipe);
    }

    bool LocalLinkServer::readExactOverlapped(void* pipeVoid, void* dst, uint32_t bytes, uint32_t timeoutMs)
    {
        HANDLE pipe = static_cast<HANDLE>(pipeVoid);
        auto* out = static_cast<uint8_t*>(dst);
        uint32_t done = 0;

        while (done < bytes)
        {
            if (!running_.load(std::memory_order_acquire))
                return false;

            HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ev == nullptr)
                return false;

            OVERLAPPED ov{};
            ov.hEvent = ev;

            DWORD got = 0;
            const BOOL ok = ReadFile(pipe, out + done, bytes - done, &got, &ov);
            if (ok)
            {
                CloseHandle(ev);
                if (got == 0)
                    return false;
                done += got;
                continue;
            }

            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING)
            {
                CloseHandle(ev);
                return false;
            }

            HANDLE waits[2] = { stopEvent_, ev };
            const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, timeoutMs);
            if (wr == WAIT_OBJECT_0 + 1)
            {
                const BOOL ovOk = GetOverlappedResult(pipe, &ov, &got, FALSE);
                CloseHandle(ev);
                if (!ovOk || got == 0)
                    return false;
                done += got;
            }
            else
            {
                CancelIoEx(pipe, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(pipe, &ov, &dummy, FALSE);
                CloseHandle(ev);
                return false;
            }
        }

        return true;
    }

    bool LocalLinkServer::writeExactOverlapped(void* pipeVoid, const void* src, uint32_t bytes)
    {
        HANDLE pipe = static_cast<HANDLE>(pipeVoid);
        const auto* ptr = static_cast<const uint8_t*>(src);
        uint32_t sent = 0;

        while (sent < bytes)
        {
            if (!running_.load(std::memory_order_acquire))
                return false;

            HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ev == nullptr)
                return false;

            OVERLAPPED ov{};
            ov.hEvent = ev;

            DWORD written = 0;
            const BOOL ok = WriteFile(pipe, ptr + sent, bytes - sent, &written, &ov);
            if (ok)
            {
                CloseHandle(ev);
                if (written == 0)
                    return false;
                sent += written;
                continue;
            }

            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING)
            {
                CloseHandle(ev);
                return false;
            }

            HANDLE waits[2] = { stopEvent_, ev };
            const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 5000);
            if (wr == WAIT_OBJECT_0 + 1)
            {
                const BOOL ovOk = GetOverlappedResult(pipe, &ov, &written, FALSE);
                CloseHandle(ev);
                if (!ovOk || written == 0)
                    return false;
                sent += written;
            }
            else
            {
                CancelIoEx(pipe, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(pipe, &ov, &dummy, FALSE);
                CloseHandle(ev);
                return false;
            }
        }

        return true;
    }

    LocalLinkServer::FrameStatus LocalLinkServer::readFramedMessage(
        void* pipe, std::string& outJson, uint32_t timeoutMs, std::string& outErr)
    {
        outJson.clear();
        outErr.clear();

        std::array<uint8_t, 4> hdr{};
        if (!readExactOverlapped(pipe, hdr.data(), 4, timeoutMs))
            return FrameStatus::Disconnected;

        const uint32_t len = static_cast<uint32_t>(hdr[0])
                           | (static_cast<uint32_t>(hdr[1]) << 8)
                           | (static_cast<uint32_t>(hdr[2]) << 16)
                           | (static_cast<uint32_t>(hdr[3]) << 24);

        if (len == 0)
        {
            outErr = "Empty frame not allowed (length must be 1..1048576 bytes)";
            return FrameStatus::ProtocolError;
        }

        if (len > DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES)
        {
            outErr = "Frame size exceeds 1 MiB limit";
            return FrameStatus::ProtocolError;
        }

        outJson.resize(len);
        if (!readExactOverlapped(pipe, outJson.data(), len, timeoutMs))
            return FrameStatus::Disconnected;

        return FrameStatus::Ok;
    }

    bool LocalLinkServer::writeFramedMessage(void* pipe, const std::string& json)
    {
        if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE || json.empty() || json.size() > DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES)
            return false;

        const uint32_t len = static_cast<uint32_t>(json.size());
        std::string buf;
        buf.resize(4 + len);
        buf[0] = static_cast<char>(len & 0xFFu);
        buf[1] = static_cast<char>((len >> 8) & 0xFFu);
        buf[2] = static_cast<char>((len >> 16) & 0xFFu);
        buf[3] = static_cast<char>((len >> 24) & 0xFFu);
        std::memcpy(buf.data() + 4, json.data(), len);

        return writeExactOverlapped(pipe, buf.data(), static_cast<uint32_t>(buf.size()));
    }

    void LocalLinkServer::closeRejectedPipe(void* pipeVoid, ErrorCode code, const juce::String& message)
    {
        HANDLE pipe = static_cast<HANDLE>(pipeVoid);
        if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE)
            return;

        const std::string errJson = serialiseError(code, message).toStdString();
        writeFramedMessage(pipe, errJson);
        FlushFileBuffers(pipe);
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }

    void LocalLinkServer::handleClientPipe(void* pipeHandleVoid, const std::shared_ptr<std::atomic<bool>>& doneFlag)
    {
        HANDLE pipeHandle = static_cast<HANDLE>(pipeHandleVoid);
        struct DoneGuard
        {
            std::shared_ptr<std::atomic<bool>> flag;
            ~DoneGuard()
            {
                if (flag != nullptr)
                    flag->store(true, std::memory_order_release);
            }
        } guard{doneFlag};

        std::string helloRaw;
        std::string frameErr;
        const FrameStatus st = readFramedMessage(pipeHandle, helloRaw, 5000, frameErr);
        if (st == FrameStatus::ProtocolError)
        {
            closeRejectedPipe(pipeHandle, ErrorCode::InvalidParameterType, juce::String(frameErr));
            return;
        }
        if (st != FrameStatus::Ok)
        {
            DisconnectNamedPipe(pipeHandle);
            CloseHandle(pipeHandle);
            return;
        }

        const auto frame = parseFrame(juce::String::fromUTF8(helloRaw.data(), static_cast<int>(helloRaw.size())),
                                      DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES);
        if (frame.type != MessageType::Hello)
        {
            closeRejectedPipe(pipeHandle, ErrorCode::InvalidParameterType, "First message must be hello");
            return;
        }

        const juce::String proto = frame.root.hasProperty("protocol") ? frame.root["protocol"].toString() : juce::String();
        const auto verVar = frame.root["version"];
        const int version = (verVar.isInt() || verVar.isInt64()) ? static_cast<int>(verVar) : -1;

        if (proto != "DSDCP" || version != DSDCP_VERSION_V2)
        {
            {
                std::lock_guard<std::mutex> lock(callbackMutex_);
                if (mismatchCallback_)
                    mismatchCallback_(version, proto.toStdString());
            }
            closeRejectedPipe(pipeHandle, ErrorCode::ProtocolVersionMismatch, "protocol version mismatch");
            return;
        }

        // Reject any second concurrent UI client with 4031 while leaving the primary UI session intact.
        {
            std::unique_lock<std::mutex> slock(activeSessionMutex_);
            if (activeConnected_.load(std::memory_order_acquire))
            {
                slock.unlock();
                closeRejectedPipe(pipeHandle, ErrorCode::UiAlreadyConnected, "UI already connected");
                return;
            }

            std::lock_guard<std::mutex> wlock(writeMutex_);
            activePipe_ = pipeHandle;
            activeConnected_.store(true, std::memory_order_release);
        }

        const auto clientId = "local-ui-" + std::to_string(++clientSeqGen_);

        {
            std::lock_guard<std::mutex> lock(callbackMutex_);
            if (connectionCallback_)
                connectionCallback_(true);
        }

        // Build welcome & sync frames
        auto capObj = std::make_unique<juce::DynamicObject>();
        capObj->setProperty("channels", engine_.getChannelManager().getNumChannels());
        capObj->setProperty("outputs", engine_.getOutputManager().getNumOutputs());
        capObj->setProperty("protocolVersion", DSDCP_VERSION_V2);
        capObj->setProperty("localLink", true);
        capObj->setProperty("telemetryShm", juce::String(telemetryWriter_.getShmName()));
        capObj->setProperty("telemetryVersion", static_cast<int>(telemetryWriter_.getVersion()));

        const auto welcomeJson = serialiseWelcome(
            juce::String(clientId),
            juce::var(capObj.release()),
            DSDCP_VERSION_V2,
            "admin").toStdString();
        const auto syncJson = stateObserver_.getFullSyncJson().toStdString();

        bool ioOk = true;
        {
            std::lock_guard<std::mutex> wlock(writeMutex_);
            if (activePipe_ == pipeHandle)
                ioOk = writeFramedMessage(pipeHandle, welcomeJson) && writeFramedMessage(pipeHandle, syncJson);
        }

        // Main command loop for active UI session
        while (ioOk && running_.load(std::memory_order_acquire))
        {
            std::string rawMsg;
            std::string errMsg;
            const FrameStatus fStatus = readFramedMessage(pipeHandle, rawMsg, INFINITE, errMsg);
            if (fStatus == FrameStatus::ProtocolError)
            {
                std::lock_guard<std::mutex> wlock(writeMutex_);
                if (activePipe_ == pipeHandle)
                    writeFramedMessage(pipeHandle, serialiseError(ErrorCode::InvalidParameterType, juce::String(errMsg)).toStdString());
                break;
            }
            if (fStatus != FrameStatus::Ok)
                break;

            const auto msgFrame = parseFrame(juce::String::fromUTF8(rawMsg.data(), static_cast<int>(rawMsg.size())),
                                             DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES);
            if (msgFrame.type == MessageType::Unknown)
            {
                std::lock_guard<std::mutex> wlock(writeMutex_);
                if (activePipe_ == pipeHandle)
                {
                    const auto errJson = serialiseError(
                        ErrorCode::InvalidParameterType,
                        msgFrame.parseError.isNotEmpty() ? msgFrame.parseError : "Invalid DSDCP message").toStdString();
                    ioOk = writeFramedMessage(pipeHandle, errJson);
                }
                continue;
            }

            if (msgFrame.type == MessageType::Ping)
            {
                const juce::int64 ts = msgFrame.root.hasProperty("timestamp")
                                           ? static_cast<juce::int64>(msgFrame.root["timestamp"])
                                           : 0;
                std::lock_guard<std::mutex> wlock(writeMutex_);
                if (activePipe_ == pipeHandle)
                    ioOk = writeFramedMessage(pipeHandle, serialisePong(ts).toStdString());
                continue;
            }

            if (msgFrame.type == MessageType::Goodbye)
                break;

            if (msgFrame.type == MessageType::Subscribe)
            {
                std::unordered_set<std::string> nextTopics;
                const auto extractArr = [&](const juce::var& arrVar) {
                    if (arrVar.isArray() && arrVar.getArray() != nullptr)
                    {
                        for (const auto& item : *arrVar.getArray())
                        {
                            const std::string topic = item.toString().toStdString();
                            if (!topic.empty() && topic != "meter")
                                nextTopics.insert(topic);
                        }
                    }
                };
                if (msgFrame.root.hasProperty("topics"))
                    extractArr(msgFrame.root["topics"]);
                if (msgFrame.root.hasProperty("events"))
                    extractArr(msgFrame.root["events"]);

                if (!nextTopics.empty())
                {
                    const bool wantLoudness = nextTopics.count("loudness") > 0;
                    const bool wantSystem   = nextTopics.count("system") > 0;
                    {
                        std::lock_guard<std::mutex> slock(subscriptionMutex_);
                        subscribedTopics_ = std::move(nextTopics);
                    }
                    if (wantLoudness)
                        stateObserver_.setLoudnessTelemetryEnabled(true);
                    if (wantSystem)
                        stateObserver_.setSystemTelemetryEnabled(true);
                }
                continue;
            }

            if (msgFrame.type == MessageType::Command)
            {
                bool requestSync = false;
                bool quitAfterReply = false;
                const auto replyJson = handleLocalOrDispatcherCommand(msgFrame, requestSync, quitAfterReply).toStdString();

                {
                    std::lock_guard<std::mutex> wlock(writeMutex_);
                    if (activePipe_ == pipeHandle)
                    {
                        ioOk = writeFramedMessage(pipeHandle, replyJson);
                        if (ioOk && requestSync)
                            ioOk = writeFramedMessage(pipeHandle, stateObserver_.getFullSyncJson().toStdString());
                    }
                }

                if (engine_.isAudioCallbackActive())
                    stateObserver_.notifyPollNow();
                else
                {
                    stateObserver_.pollState();
                    stateObserver_.pollV2Events(false);
                }

                if (quitAfterReply)
                {
                    QuitCallback cb;
                    {
                        std::lock_guard<std::mutex> clock(callbackMutex_);
                        cb = quitCallback_;
                    }
                    if (cb)
                        cb();
                    break;
                }
            }
        }

        {
            std::lock_guard<std::mutex> slock(activeSessionMutex_);
            std::lock_guard<std::mutex> wlock(writeMutex_);
            if (activePipe_ == pipeHandle)
                activePipe_ = INVALID_HANDLE_VALUE;
            activeConnected_.store(false, std::memory_order_release);
        }

        FlushFileBuffers(pipeHandle);
        DisconnectNamedPipe(pipeHandle);
        CloseHandle(pipeHandle);

        closeAllPluginEditorsAsync();

        {
            std::lock_guard<std::mutex> lock(callbackMutex_);
            if (connectionCallback_)
                connectionCallback_(false);
        }
    }
#endif

    void LocalLinkServer::closeAllPluginEditorsAsync()
    {
        if (auto* mm = juce::MessageManager::getInstanceWithoutCreating())
        {
            juce::ignoreUnused(mm);
            auto alive = aliveFlag_;
            juce::MessageManager::callAsync([this, alive]() {
                if (!alive->load(std::memory_order_acquire))
                    return;
                auto& chMgr = engine_.getChannelManager();
                const int n = chMgr.getNumChannels();
                for (int i = 0; i < n; ++i)
                {
                    if (auto* ch = chMgr.getChannel(i))
                        ch->getPluginRack().closeAllPluginEditors();
                }
            });
        }
    }

    juce::String LocalLinkServer::handleLocalOrDispatcherCommand(
        const ParseResult& frame, bool& outRequestSync, bool& outQuitAfterReply)
    {
        outRequestSync = false;
        outQuitAfterReply = false;

        const juce::String cmdId = frame.root.hasProperty("id") ? frame.root["id"].toString() : juce::String();
        std::optional<juce::int64> cmdSeq;
        if (frame.root.hasProperty("seq") && (frame.root["seq"].isInt() || frame.root["seq"].isInt64()))
            cmdSeq = static_cast<juce::int64>(frame.root["seq"]);

        auto makeOk = [&](juce::var data = {}) -> juce::String {
            DSDCPResponse resp = DSDCPResponse::ok(cmdId);
            resp.seq = cmdSeq;
            resp.protocolVersion = DSDCP_VERSION_V2;
            resp.data = std::move(data);
            return serialiseResponse(resp);
        };

        auto makeFail = [&](ErrorCode code, const juce::String& msg) -> juce::String {
            DSDCPResponse resp = DSDCPResponse::fail(cmdId, code, msg);
            resp.seq = cmdSeq;
            resp.protocolVersion = DSDCP_VERSION_V2;
            return serialiseResponse(resp);
        };

        if (!frame.root.hasProperty("method"))
            return makeFail(ErrorCode::MissingParameter, "Command message missing 'method' field");

        const juce::String methodStr = frame.root["method"].toString();
        const juce::var params = frame.root.hasProperty("params") ? frame.root["params"] : juce::var();

        if (methodStr == "telemetry.map")
        {
            auto dataObj = std::make_unique<juce::DynamicObject>();
            dataObj->setProperty("name", juce::String(telemetryWriter_.getShmName()));
            dataObj->setProperty("version", static_cast<int>(telemetryWriter_.getVersion()));
            dataObj->setProperty("sizeBytes", static_cast<int>(telemetryWriter_.getSizeBytes()));
            dataObj->setProperty("channelSlots", static_cast<int>(DSD_TELEMETRY_MAX_CHANNELS));
            dataObj->setProperty("busSlots", static_cast<int>(DSD_TELEMETRY_MAX_BUSES));
            dataObj->setProperty("outputSlots", static_cast<int>(DSD_TELEMETRY_MAX_OUTPUTS));
            dataObj->setProperty("loudnessSlots", static_cast<int>(DSD_TELEMETRY_MAX_LOUDNESS));
            return makeOk(juce::var(dataObj.release()));
        }

        if (methodStr == "ui.layout.get")
        {
            const auto storedJson = engine_.getUiLayoutJson();
            auto parsed = juce::JSON::parse(juce::String(storedJson));
            if (!parsed.isObject())
                parsed = juce::var(new juce::DynamicObject());

            auto dataObj = std::make_unique<juce::DynamicObject>();
            dataObj->setProperty("layout", parsed);
            return makeOk(juce::var(dataObj.release()));
        }

        if (methodStr == "ui.layout.set")
        {
            const juce::var layoutVar = (params.isObject() && params.hasProperty("layout"))
                                            ? params["layout"]
                                            : frame.root["layout"];
            if (!layoutVar.isObject())
                return makeFail(ErrorCode::InvalidParameterType, "Parameter 'layout' must be a JSON object");

            engine_.setUiLayoutJson(juce::JSON::toString(layoutVar, false).toStdString());
            auto dataObj = std::make_unique<juce::DynamicObject>();
            dataObj->setProperty("layout", layoutVar);
            return makeOk(juce::var(dataObj.release()));
        }

        if (methodStr == "plugin.editor.open" || methodStr == "plugin.editor.close")
        {
            const juce::var srcParams = params.isObject() ? params : frame.root;
            int ch1 = 0;
            int slot1 = 0;
            if (!srcParams.hasProperty("ch") || !srcParams.hasProperty("slot"))
                return makeFail(ErrorCode::MissingParameter, "Missing required parameters: ch and slot");
            if (!parseOneBasedInt(srcParams["ch"], ch1) || !parseOneBasedInt(srcParams["slot"], slot1))
                return makeFail(ErrorCode::InvalidParameterType, "Parameters 'ch' and 'slot' must be positive integers");

            auto* ch = engine_.getChannelManager().getChannel(ch1 - 1);
            if (ch == nullptr)
                return makeFail(ErrorCode::ParameterOutOfRange, "Channel index out of range");

            auto& rack = ch->getPluginRack();
            const auto* slotPtr = rack.getSlot(slot1 - 1);
            if (slotPtr == nullptr || slotPtr->instance == nullptr)
                return makeFail(ErrorCode::NotFound, "Plugin slot not found");

            const auto instanceId = slotPtr->instanceId;

            if (methodStr == "plugin.editor.open")
            {
                if (dynamic_cast<const BuiltInProcessorBase*>(slotPtr->instance.get()) != nullptr)
                    return makeFail(ErrorCode::CommandFailed, "Built-in processor has no JUCE editor; UI draws from parameters");
                if (!slotPtr->instance->hasEditor())
                    return makeFail(ErrorCode::CommandFailed, "Plugin does not provide a native editor");

                uint64_t ownerHwnd = 0;
                if (srcParams.hasProperty("ownerHwnd")
                    && (srcParams["ownerHwnd"].isInt() || srcParams["ownerHwnd"].isInt64()))
                {
                    const auto rawHwnd = static_cast<juce::int64>(srcParams["ownerHwnd"]);
                    if (rawHwnd > 0)
                        ownerHwnd = static_cast<uint64_t>(rawHwnd);
                }

                juce::Rectangle<int> bounds;
                if (srcParams.hasProperty("bounds") && srcParams["bounds"].isObject())
                {
                    const auto& b = srcParams["bounds"];
                    bounds.setBounds(static_cast<int>(b.getProperty("x", 0)),
                                     static_cast<int>(b.getProperty("y", 0)),
                                     static_cast<int>(b.getProperty("width", 0)),
                                     static_cast<int>(b.getProperty("height", 0)));
                }

                if (auto* mm = juce::MessageManager::getInstanceWithoutCreating())
                {
                    juce::ignoreUnused(mm);
                    auto alive = aliveFlag_;
                    juce::MessageManager::callAsync([this, alive, ch1, instanceId, ownerHwnd, bounds]() {
                        if (!alive->load(std::memory_order_acquire))
                            return;
                        if (auto* chObj = engine_.getChannelManager().getChannel(ch1 - 1))
                            chObj->getPluginRack().openPluginEditorById(instanceId, ownerHwnd, bounds);
                    });
                }

                auto dataObj = std::make_unique<juce::DynamicObject>();
                dataObj->setProperty("opened", true);
                dataObj->setProperty("ch", ch1);
                dataObj->setProperty("slot", slot1);
                dataObj->setProperty("instanceId", static_cast<juce::int64>(instanceId));
                return makeOk(juce::var(dataObj.release()));
            }
            else
            {
                if (auto* mm = juce::MessageManager::getInstanceWithoutCreating())
                {
                    juce::ignoreUnused(mm);
                    auto alive = aliveFlag_;
                    juce::MessageManager::callAsync([this, alive, ch1, instanceId]() {
                        if (!alive->load(std::memory_order_acquire))
                            return;
                        if (auto* chObj = engine_.getChannelManager().getChannel(ch1 - 1))
                            chObj->getPluginRack().closePluginEditorById(instanceId);
                    });
                }

                auto dataObj = std::make_unique<juce::DynamicObject>();
                dataObj->setProperty("closed", true);
                dataObj->setProperty("ch", ch1);
                dataObj->setProperty("slot", slot1);
                dataObj->setProperty("instanceId", static_cast<juce::int64>(instanceId));
                return makeOk(juce::var(dataObj.release()));
            }
        }

        if (methodStr == "engine.quit")
        {
            outQuitAfterReply = true;
            auto dataObj = std::make_unique<juce::DynamicObject>();
            dataObj->setProperty("quitting", true);
            return makeOk(juce::var(dataObj.release()));
        }

        // Standard DSDCP v2 / v1 command routed directly to CommandDispatcher -> CommandRing / ParamStore.
        DSDCPCommand cmd;
        if (auto extractErr = extractCommand(frame, cmd, DSDCP_VERSION_V2); extractErr.has_value())
            return serialiseResponse(*extractErr);

        const uint64_t seq = cmd.seq.has_value() ? static_cast<uint64_t>(*cmd.seq) : 0ull;
        const bool awaitAck = frame.root.hasProperty("awaitAck") && static_cast<bool>(frame.root["awaitAck"]);
        const auto resp = commandDispatcher_.execute(cmd, kLocalUiNumericClientId, seq, awaitAck);
        if (cmd.method == CommandMethod::SyncRequest && resp.success)
            outRequestSync = true;
        return serialiseResponse(resp);
    }

    bool LocalLinkServer::isSubscribedTopic(const std::string& topic) const
    {
        if (topic.empty() || topic == "meter")
            return false;
        std::lock_guard<std::mutex> lock(subscriptionMutex_);
        return subscribedTopics_.count(topic) > 0;
    }

    void LocalLinkServer::onStateEvents(const std::vector<juce::String>& events)
    {
#ifdef _WIN32
        if (!activeConnected_.load(std::memory_order_acquire))
            return;

        for (const auto& ev : events)
        {
            std::string cat = "channel.state";
            if (ev.contains("\"output.state\""))
                cat = "output.state";
            else if (ev.contains("\"route.state\""))
                cat = "route.state";

            if (!isSubscribedTopic(cat))
                continue;

            std::lock_guard<std::mutex> wlock(writeMutex_);
            if (activePipe_ != nullptr && activePipe_ != INVALID_HANDLE_VALUE)
                writeFramedMessage(activePipe_, ev.toStdString());
        }
#else
        juce::ignoreUnused(events);
#endif
    }

    void LocalLinkServer::onV2Events(const std::vector<juce::String>& v2Events)
    {
#ifdef _WIN32
        if (!activeConnected_.load(std::memory_order_acquire))
            return;

        for (const auto& ev : v2Events)
        {
            const auto parsed = juce::JSON::parse(ev);
            const std::string topic = parsed["event"].toString().toStdString();
            if (!isSubscribedTopic(topic))
                continue;

            std::lock_guard<std::mutex> wlock(writeMutex_);
            if (activePipe_ != nullptr && activePipe_ != INVALID_HANDLE_VALUE)
                writeFramedMessage(activePipe_, ev.toStdString());
        }
#else
        juce::ignoreUnused(v2Events);
#endif
    }
} // namespace dsd::control

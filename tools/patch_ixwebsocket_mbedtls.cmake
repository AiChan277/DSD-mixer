# IXWebSocket v11.4.6 fixes:
# 1. Mbed TLS 3.6 LTS: keep psa_crypto_init() process-wide across concurrent TLS sockets.
# 2. IXWebSocketTransport::poll(): on Error or CloseRequest while OPEN, return AbnormalClose
#    so WebSocket::run() closes cleanly instead of spinning in a 0-ns loop with _sockfd == -1.
# 3. IXWebSocketTransport::dispatch(): break out of the frame loop rather than returning early
#    so post-loop AbnormalClose/CannotFlushSendBuffer state transition to CLOSED always runs.
# 4. IXSocketServer::runGC(): yield/sleep briefly during _stopGc instead of 100% CPU busy spin.
# 5. IXWebSocketServer::stop() & handleUpgrade(): avoid accept-vs-getClients() shutdown race.

if (NOT DEFINED IX_SRC_DIR)
    message(FATAL_ERROR "IX_SRC_DIR must be passed to patch_ixwebsocket_mbedtls.cmake")
endif()

set(_mbed_cpp "${IX_SRC_DIR}/ixwebsocket/IXSocketMbedTLS.cpp")
if (EXISTS "${_mbed_cpp}")
    file(READ "${_mbed_cpp}" _content)
    string(FIND "${_content}" "mbedtls_psa_crypto_free();" _pos)
    if (NOT _pos EQUAL -1)
        string(REPLACE
            "mbedtls_psa_crypto_free();"
            "// patched by DSD Mixer (M3-06): keep PSA crypto alive across concurrent TLS sockets"
            _patched
            "${_content}")
        file(WRITE "${_mbed_cpp}" "${_patched}")
        message(STATUS "Patched IXSocketMbedTLS.cpp to keep Mbed TLS 3.6 PSA crypto state process-wide.")
    endif()
endif()

set(_transport_cpp "${IX_SRC_DIR}/ixwebsocket/IXWebSocketTransport.cpp")
if (EXISTS "${_transport_cpp}")
    file(READ "${_transport_cpp}" _content)
    set(_changed FALSE)

    string(FIND "${_content}" "DSD_PATCH_POLL_ERROR_CLOSE" _has_poll_patch)
    if (_has_poll_patch EQUAL -1)
        string(REPLACE
            "        else if (pollResult == PollResultType::Error)\n        {\n            closeSocket();\n        }\n        else if (pollResult == PollResultType::CloseRequest)\n        {\n            closeSocket();\n        }"
            "        else if (pollResult == PollResultType::Error)\n        {\n            // DSD_PATCH_POLL_ERROR_CLOSE: never return Succeeded on a dead/error socket while OPEN/CLOSING\n            closeSocket();\n            return PollResult::AbnormalClose;\n        }\n        else if (pollResult == PollResultType::CloseRequest)\n        {\n            closeSocket();\n            return PollResult::AbnormalClose;\n        }"
            _content
            "${_content}")
        # Handle CRLF line endings if present
        string(REPLACE
            "        else if (pollResult == PollResultType::Error)\r\n        {\r\n            closeSocket();\r\n        }\r\n        else if (pollResult == PollResultType::CloseRequest)\r\n        {\r\n            closeSocket();\r\n        }"
            "        else if (pollResult == PollResultType::Error)\r\n        {\r\n            // DSD_PATCH_POLL_ERROR_CLOSE: never return Succeeded on a dead/error socket while OPEN/CLOSING\r\n            closeSocket();\r\n            return PollResult::AbnormalClose;\r\n        }\r\n        else if (pollResult == PollResultType::CloseRequest)\r\n        {\r\n            closeSocket();\r\n            return PollResult::AbnormalClose;\r\n        }"
            _content
            "${_content}")
        set(_changed TRUE)
    endif()

    string(FIND "${_content}" "DSD_PATCH_DISPATCH_BREAK" _has_disp_patch)
    if (_has_disp_patch EQUAL -1)
        string(REPLACE
            "            if (_rxbuf.size() < ws.header_size + ws.N)\n            {\n                _rxbufWanted = ws.header_size + ws.N;\n                return; /* Need: ws.header_size+ws.N - _rxbuf.size() */\n            }"
            "            // DSD_PATCH_DISPATCH_BREAK: break instead of return so post-loop pollResult cleanup executes\n            if (_rxbuf.size() < ws.header_size + ws.N)\n            {\n                _rxbufWanted = ws.header_size + ws.N;\n                break; /* Need: ws.header_size+ws.N - _rxbuf.size() */\n            }"
            _content
            "${_content}")
        string(REPLACE
            "            if (_rxbuf.size() < ws.header_size + ws.N)\r\n            {\r\n                _rxbufWanted = ws.header_size + ws.N;\r\n                return; /* Need: ws.header_size+ws.N - _rxbuf.size() */\r\n            }"
            "            // DSD_PATCH_DISPATCH_BREAK: break instead of return so post-loop pollResult cleanup executes\r\n            if (_rxbuf.size() < ws.header_size + ws.N)\r\n            {\r\n                _rxbufWanted = ws.header_size + ws.N;\r\n                break; /* Need: ws.header_size+ws.N - _rxbuf.size() */\r\n            }"
            _content
            "${_content}")
        set(_changed TRUE)
    endif()

    if (_changed)
        file(WRITE "${_transport_cpp}" "${_content}")
        message(STATUS "Patched IXWebSocketTransport.cpp to prevent infinite Error/AbnormalClose spin.")
    endif()
endif()

set(_socket_srv_cpp "${IX_SRC_DIR}/ixwebsocket/IXSocketServer.cpp")
if (EXISTS "${_socket_srv_cpp}")
    file(READ "${_socket_srv_cpp}" _content)
    string(FIND "${_content}" "DSD_PATCH_RUNGC_BACKOFF" _has_gc_patch)
    if (_has_gc_patch EQUAL -1)
        string(REPLACE
            "            if (!_stopGc)\n            {\n                std::unique_lock<std::mutex> lock(_conditionVariableMutexGC);\n                if(!_canContinueGC) {\n                    _conditionVariableGC.wait(lock, [this]{ return _canContinueGC; });\n                }\n                _canContinueGC = false;\n            }"
            "            if (!_stopGc)\n            {\n                std::unique_lock<std::mutex> lock(_conditionVariableMutexGC);\n                if(!_canContinueGC) {\n                    _conditionVariableGC.wait(lock, [this]{ return _canContinueGC; });\n                }\n                _canContinueGC = false;\n            }\n            else\n            {\n                // DSD_PATCH_RUNGC_BACKOFF: avoid 100% CPU busy spin while waiting for active connection threads\n                std::this_thread::sleep_for(std::chrono::milliseconds(1));\n            }"
            _content
            "${_content}")
        string(REPLACE
            "            if (!_stopGc)\r\n            {\r\n                std::unique_lock<std::mutex> lock(_conditionVariableMutexGC);\r\n                if(!_canContinueGC) {\r\n                    _conditionVariableGC.wait(lock, [this]{ return _canContinueGC; });\r\n                }\r\n                _canContinueGC = false;\r\n            }"
            "            if (!_stopGc)\r\n            {\r\n                std::unique_lock<std::mutex> lock(_conditionVariableMutexGC);\r\n                if(!_canContinueGC) {\r\n                    _conditionVariableGC.wait(lock, [this]{ return _canContinueGC; });\r\n                }\r\n                _canContinueGC = false;\r\n            }\r\n            else\r\n            {\r\n                // DSD_PATCH_RUNGC_BACKOFF: avoid 100% CPU busy spin while waiting for active connection threads\r\n                std::this_thread::sleep_for(std::chrono::milliseconds(1));\r\n            }"
            _content
            "${_content}")
        file(WRITE "${_socket_srv_cpp}" "${_content}")
        message(STATUS "Patched IXSocketServer.cpp runGC() to avoid 100% CPU spin during stop().")
    endif()
endif()

set(_ws_srv_cpp "${IX_SRC_DIR}/ixwebsocket/IXWebSocketServer.cpp")
if (EXISTS "${_ws_srv_cpp}")
    file(READ "${_ws_srv_cpp}" _content)
    set(_changed FALSE)

    # Revert earlier private _stop check if already applied
    string(REPLACE
        "        if (status.success && !_stop)\n        {\n            // DSD_PATCH_WS_SERVER_STOP: skip run() if server is already stopping\n            webSocket->run();\n        }"
        "        if (status.success)\n        {\n            webSocket->run();\n        }"
        _content
        "${_content}")
    string(REPLACE
        "        if (status.success && !_stop)\r\n        {\r\n            // DSD_PATCH_WS_SERVER_STOP: skip run() if server is already stopping\r\n            webSocket->run();\r\n        }"
        "        if (status.success)\r\n        {\r\n            webSocket->run();\r\n        }"
        _content
        "${_content}")

    string(FIND "${_content}" "DSD_PATCH_WS_SERVER_STOP_DRAIN" _has_ws_srv_patch)
    if (_has_ws_srv_patch EQUAL -1)
        string(REPLACE
            "        stopAcceptingConnections();\n\n        auto clients = getClients();"
            "        stopAcceptingConnections();\n        // DSD_PATCH_WS_SERVER_STOP_DRAIN: let 10ms Windows accept poll finish before snapshotting clients\n        std::this_thread::sleep_for(std::chrono::milliseconds(15));\n\n        auto clients = getClients();"
            _content
            "${_content}")
        string(REPLACE
            "        stopAcceptingConnections();\r\n\r\n        auto clients = getClients();"
            "        stopAcceptingConnections();\r\n        // DSD_PATCH_WS_SERVER_STOP_DRAIN: let 10ms Windows accept poll finish before snapshotting clients\r\n        std::this_thread::sleep_for(std::chrono::milliseconds(15));\r\n\r\n        auto clients = getClients();"
            _content
            "${_content}")
        set(_changed TRUE)
    endif()

    if (_changed)
        file(WRITE "${_ws_srv_cpp}" "${_content}")
        message(STATUS "Patched IXWebSocketServer.cpp to drain accept poll before closing clients in stop().")
    endif()
endif()

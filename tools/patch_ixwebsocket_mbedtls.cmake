# IXWebSocket v11.4.6 + Mbed TLS 3.6 LTS fix:
# SocketMbedTLS::close() calls mbedtls_psa_crypto_free() globally on every socket
# close, which destroys Mbed TLS 3.6's global PSA keystore while other active TLS
# server/client sockets are executing handshakes or ECDSA operations.
# Keep psa_crypto_init() in initMBedTLS() and remove the per-socket free.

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

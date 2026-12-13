#pragma once

// Self-signed X.509 certificate + SHA-256 fingerprint pinning via Mbed TLS 3.6 LTS
// (SPEC_CONTROL_PROTOCOLS section 4.2 SEC-2, R-11).
//
// Certificates and private keys live ONLY in the application data TLS folder
// (%APPDATA%\DSDMixer\tls by default, or caller-supplied dir in tests) and are
// NEVER checked into or created inside the repository.

#include <juce_core/juce_core.h>
#include <string>
#include <vector>

namespace dsd::control
{
    struct TlsCertificateIdentity
    {
        std::string certPath;
        std::string keyPath;
        std::string sha256Fingerprint;      // lowercase hex with colons ("aa:bb:...")
        std::string sha256FingerprintCompact; // 64-char lowercase hex ("aabb...")
    };

    class TlsIdentityManager
    {
    public:
        static juce::File getDefaultTlsDirectory();

        // Ensures server.crt.pem and server.key.pem exist in tlsDir, generating a
        // new ECDSA P-256 self-signed X.509 v3 certificate on first start with SANs
        // for localhost, 127.0.0.1, commonHost, and any extraIps.
        static bool ensureSelfSignedIdentity(const juce::File& tlsDir,
                                             const std::string& commonHost,
                                             const std::vector<std::string>& extraIps,
                                             TlsCertificateIdentity& outIdentity,
                                             std::string& outError);

        // Computes lowercase colon-hex and 64-hex SHA-256 of a PEM/DER certificate file.
        static bool computeCertFileFingerprint(const std::string& certPath,
                                               std::string& outColonHex,
                                               std::string& outCompactHex,
                                               std::string& outError);

        // Performs a real Mbed TLS client handshake to host:port and verifies the peer
        // certificate DER SHA-256 fingerprint matches expectedFingerprint (in constant time).
        static bool handshakeAndVerifyPinnedFingerprint(const std::string& host,
                                                        int port,
                                                        const std::string& expectedFingerprint,
                                                        std::string& outActualFingerprint,
                                                        std::string& outError);

        static std::string normalizeFingerprintHex(const std::string& raw);
    };

} // namespace dsd::control

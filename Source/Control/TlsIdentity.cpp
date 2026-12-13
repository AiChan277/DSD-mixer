#include "Control/TlsIdentity.h"
#include "Control/ClientManager.h"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>

namespace dsd::control
{
    namespace
    {
        std::string mbedErrStr(int code)
        {
            char buf[256]{};
            mbedtls_strerror(code, buf, sizeof(buf));
            return std::string(buf);
        }

        void formatSha256(const uint8_t* rawDer,
                          size_t rawLen,
                          std::string& outColonHex,
                          std::string& outCompactHex)
        {
            uint8_t digest[32]{};
            mbedtls_sha256(rawDer, rawLen, digest, 0);

            static constexpr char kHex[] = "0123456789abcdef";
            outColonHex.clear();
            outColonHex.reserve(95);
            outCompactHex.clear();
            outCompactHex.reserve(64);
            for (int i = 0; i < 32; ++i)
            {
                const char hi = kHex[(digest[i] >> 4) & 0x0F];
                const char lo = kHex[digest[i] & 0x0F];
                outCompactHex.push_back(hi);
                outCompactHex.push_back(lo);
                if (i > 0)
                    outColonHex.push_back(':');
                outColonHex.push_back(hi);
                outColonHex.push_back(lo);
            }
        }

        void appendDerLength(std::vector<uint8_t>& out, size_t len)
        {
            if (len < 128u)
            {
                out.push_back(static_cast<uint8_t>(len));
            }
            else if (len < 256u)
            {
                out.push_back(0x81u);
                out.push_back(static_cast<uint8_t>(len));
            }
            else
            {
                out.push_back(0x82u);
                out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
                out.push_back(static_cast<uint8_t>(len & 0xFFu));
            }
        }

        std::vector<uint8_t> buildSanExtensionDer(const std::vector<std::string>& dnsNames,
                                                  const std::vector<std::string>& ipv4Addrs)
        {
            std::vector<uint8_t> inner;
            for (const auto& d : dnsNames)
            {
                if (d.empty() || d.size() > 250)
                    continue;
                inner.push_back(0x82u); // [2] IMPLICIT IA5String (dNSName)
                appendDerLength(inner, d.size());
                inner.insert(inner.end(), d.begin(), d.end());
            }
            for (const auto& ip : ipv4Addrs)
            {
                sockaddr_in sa{};
                if (inet_pton(AF_INET, ip.c_str(), &sa.sin_addr) == 1)
                {
                    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&sa.sin_addr);
                    inner.push_back(0x87u); // [7] IMPLICIT OCTET STRING (iPAddress IPv4)
                    inner.push_back(4u);
                    inner.insert(inner.end(), raw, raw + 4);
                }
            }
            std::vector<uint8_t> seq;
            seq.push_back(0x30u); // SEQUENCE
            appendDerLength(seq, inner.size());
            seq.insert(seq.end(), inner.begin(), inner.end());
            return seq;
        }
    } // namespace

    juce::File TlsIdentityManager::getDefaultTlsDirectory()
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("DSDMixer")
            .getChildFile("tls");
    }

    std::string TlsIdentityManager::normalizeFingerprintHex(const std::string& raw)
    {
        std::string norm;
        norm.reserve(raw.size());
        for (const char ch : raw)
        {
            const unsigned char uc = static_cast<unsigned char>(ch);
            if (std::isxdigit(uc))
                norm.push_back(static_cast<char>(std::tolower(uc)));
        }
        return norm;
    }

    bool TlsIdentityManager::computeCertFileFingerprint(const std::string& certPath,
                                                          std::string& outColonHex,
                                                          std::string& outCompactHex,
                                                          std::string& outError)
    {
        psa_crypto_init();
        mbedtls_x509_crt crt;
        mbedtls_x509_crt_init(&crt);

        const int ret = mbedtls_x509_crt_parse_file(&crt, certPath.c_str());
        if (ret != 0)
        {
            outError = "Failed to parse cert file '" + certPath + "': " + mbedErrStr(ret);
            mbedtls_x509_crt_free(&crt);
            return false;
        }

        formatSha256(crt.raw.p, crt.raw.len, outColonHex, outCompactHex);
        mbedtls_x509_crt_free(&crt);
        return true;
    }

    bool TlsIdentityManager::ensureSelfSignedIdentity(const juce::File& tlsDir,
                                                        const std::string& commonHost,
                                                        const std::vector<std::string>& extraIps,
                                                        TlsCertificateIdentity& outIdentity,
                                                        std::string& outError)
    {
        if (tlsDir == juce::File{})
        {
            outError = "TLS directory path is empty";
            return false;
        }
        if (!tlsDir.createDirectory())
        {
            outError = "Failed to create TLS directory: " + tlsDir.getFullPathName().toStdString();
            return false;
        }

        const juce::File certFile = tlsDir.getChildFile("server.crt.pem");
        const juce::File keyFile = tlsDir.getChildFile("server.key.pem");
        const std::string certPath = certFile.getFullPathName().toStdString();
        const std::string keyPath = keyFile.getFullPathName().toStdString();

        psa_crypto_init();

        // Reuse existing valid cert+key pair on subsequent startups
        if (certFile.existsAsFile() && keyFile.existsAsFile())
        {
            mbedtls_x509_crt crt;
            mbedtls_pk_context pk;
            mbedtls_ctr_drbg_context drbg;
            mbedtls_entropy_context ent;
            mbedtls_x509_crt_init(&crt);
            mbedtls_pk_init(&pk);
            mbedtls_ctr_drbg_init(&drbg);
            mbedtls_entropy_init(&ent);

            const char* pers = "DSDMixer_TLS_Load";
            bool valid = (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent,
                                                reinterpret_cast<const unsigned char*>(pers),
                                                std::strlen(pers)) == 0);
            if (valid && mbedtls_x509_crt_parse_file(&crt, certPath.c_str()) != 0)
                valid = false;
            if (valid && mbedtls_pk_parse_keyfile(&pk, keyPath.c_str(), "", mbedtls_ctr_drbg_random, &drbg) != 0)
                valid = false;
            if (valid && mbedtls_x509_time_is_past(&crt.valid_to) != 0)
                valid = false;

            if (valid)
            {
                outIdentity.certPath = certPath;
                outIdentity.keyPath = keyPath;
                formatSha256(crt.raw.p, crt.raw.len,
                             outIdentity.sha256Fingerprint,
                             outIdentity.sha256FingerprintCompact);
            }

            mbedtls_x509_crt_free(&crt);
            mbedtls_pk_free(&pk);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&ent);

            if (valid)
                return true;
        }

        // First-start generation (ECDSA P-256 self-signed X.509 v3 certificate)
        mbedtls_pk_context key;
        mbedtls_x509write_cert crt;
        mbedtls_ctr_drbg_context ctrDrbg;
        mbedtls_entropy_context entropy;

        mbedtls_pk_init(&key);
        mbedtls_x509write_crt_init(&crt);
        mbedtls_ctr_drbg_init(&ctrDrbg);
        mbedtls_entropy_init(&entropy);

        auto cleanup = [&]()
        {
            mbedtls_x509write_crt_free(&crt);
            mbedtls_pk_free(&key);
            mbedtls_ctr_drbg_free(&ctrDrbg);
            mbedtls_entropy_free(&entropy);
        };

        const char* pers = "DSDMixer_SelfSigned_Gen";
        int rc = mbedtls_ctr_drbg_seed(&ctrDrbg, mbedtls_entropy_func, &entropy,
                                       reinterpret_cast<const unsigned char*>(pers), std::strlen(pers));
        if (rc != 0)
        {
            outError = "ctr_drbg_seed failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        rc = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
        if (rc != 0)
        {
            outError = "pk_setup failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,
                                 mbedtls_pk_ec(key),
                                 mbedtls_ctr_drbg_random,
                                 &ctrDrbg);
        if (rc != 0)
        {
            outError = "ecp_gen_key failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        uint8_t serialBytes[16]{};
        mbedtls_ctr_drbg_random(&ctrDrbg, serialBytes, sizeof(serialBytes));
        serialBytes[0] = static_cast<uint8_t>((serialBytes[0] & 0x7Fu) | 0x01u);

        mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&crt, &key);
        mbedtls_x509write_crt_set_issuer_key(&crt, &key);

        const auto now = juce::Time::getCurrentTime();
        const auto expiry = now + juce::RelativeTime::days(825);
        const auto notBeforeStr = (now - juce::RelativeTime::days(1)).formatted("%Y%m%d000000").toStdString();
        const auto notAfterStr = expiry.formatted("%Y%m%d235959").toStdString();

        const std::string cn = commonHost.empty() ? std::string("localhost") : commonHost;
        const std::string subject = "CN=" + cn + ",O=DSD Audio";
        if ((rc = mbedtls_x509write_crt_set_subject_name(&crt, subject.c_str())) != 0
            || (rc = mbedtls_x509write_crt_set_issuer_name(&crt, subject.c_str())) != 0
            || (rc = mbedtls_x509write_crt_set_serial_raw(&crt, serialBytes, sizeof(serialBytes))) != 0
            || (rc = mbedtls_x509write_crt_set_validity(&crt, notBeforeStr.c_str(), notAfterStr.c_str())) != 0
            || (rc = mbedtls_x509write_crt_set_basic_constraints(&crt, 1, 0)) != 0
            || (rc = mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_KEY_CERT_SIGN)) != 0)
        {
            outError = "x509write setup failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        std::vector<std::string> dnsSans { "localhost" };
        std::vector<std::string> ipSans { "127.0.0.1" };
        if (!commonHost.empty())
        {
            sockaddr_in saTest{};
            if (inet_pton(AF_INET, commonHost.c_str(), &saTest.sin_addr) == 1)
                ipSans.push_back(commonHost);
            else
                dnsSans.push_back(commonHost);
        }
        for (const auto& ip : extraIps)
            ipSans.push_back(ip);

        const auto sanDer = buildSanExtensionDer(dnsSans, ipSans);
        rc = mbedtls_x509write_crt_set_extension(&crt,
                                                 MBEDTLS_OID_SUBJECT_ALT_NAME,
                                                 MBEDTLS_OID_SIZE(MBEDTLS_OID_SUBJECT_ALT_NAME),
                                                 0,
                                                 sanDer.data(),
                                                 sanDer.size());
        if (rc != 0)
        {
            outError = "x509 SAN extension failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        std::array<unsigned char, 4096> keyPem{};
        std::array<unsigned char, 4096> crtPem{};
        if ((rc = mbedtls_pk_write_key_pem(&key, keyPem.data(), keyPem.size())) != 0)
        {
            outError = "pk_write_key_pem failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }
        if ((rc = mbedtls_x509write_crt_pem(&crt, crtPem.data(), crtPem.size(),
                                            mbedtls_ctr_drbg_random, &ctrDrbg)) != 0)
        {
            outError = "x509write_crt_pem failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        const bool wroteKey = keyFile.replaceWithText(reinterpret_cast<const char*>(keyPem.data()));
        const bool wroteCrt = certFile.replaceWithText(reinterpret_cast<const char*>(crtPem.data()));
        cleanup();

        if (!wroteKey || !wroteCrt)
        {
            outError = "Failed writing PEM identity files into " + tlsDir.getFullPathName().toStdString();
            return false;
        }

        outIdentity.certPath = certPath;
        outIdentity.keyPath = keyPath;
        return computeCertFileFingerprint(certPath,
                                          outIdentity.sha256Fingerprint,
                                          outIdentity.sha256FingerprintCompact,
                                          outError);
    }

    bool TlsIdentityManager::handshakeAndVerifyPinnedFingerprint(const std::string& host,
                                                                   int port,
                                                                   const std::string& expectedFingerprint,
                                                                   std::string& outActualFingerprint,
                                                                   std::string& outError)
    {
        psa_crypto_init();

        mbedtls_net_context net;
        mbedtls_ssl_context ssl;
        mbedtls_ssl_config conf;
        mbedtls_ctr_drbg_context drbg;
        mbedtls_entropy_context ent;

        mbedtls_net_init(&net);
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&conf);
        mbedtls_ctr_drbg_init(&drbg);
        mbedtls_entropy_init(&ent);

        auto cleanup = [&]()
        {
            mbedtls_ssl_close_notify(&ssl);
            mbedtls_net_free(&net);
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&ent);
        };

        const char* pers = "DSDMixer_PinCheck";
        int rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent,
                                       reinterpret_cast<const unsigned char*>(pers), std::strlen(pers));
        if (rc != 0)
        {
            outError = "drbg seed failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        const std::string portStr = std::to_string(port);
        rc = mbedtls_net_connect(&net, host.c_str(), portStr.c_str(), MBEDTLS_NET_PROTO_TCP);
        if (rc != 0)
        {
            outError = "TCP connect failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        if ((rc = mbedtls_ssl_config_defaults(&conf,
                                              MBEDTLS_SSL_IS_CLIENT,
                                              MBEDTLS_SSL_TRANSPORT_STREAM,
                                              MBEDTLS_SSL_PRESET_DEFAULT)) != 0)
        {
            outError = "ssl_config_defaults failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
        mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);

        if ((rc = mbedtls_ssl_setup(&ssl, &conf)) != 0)
        {
            outError = "ssl_setup failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        if (!host.empty())
            mbedtls_ssl_set_hostname(&ssl, host.c_str());

        mbedtls_ssl_set_bio(&ssl, &net, mbedtls_net_send, mbedtls_net_recv, nullptr);

        do
        {
            rc = mbedtls_ssl_handshake(&ssl);
        } while (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE);

        if (rc != 0)
        {
            outError = "TLS handshake failed: " + mbedErrStr(rc);
            cleanup();
            return false;
        }

        const mbedtls_x509_crt* peerCert = mbedtls_ssl_get_peer_cert(&ssl);
        if (peerCert == nullptr || peerCert->raw.p == nullptr || peerCert->raw.len == 0)
        {
            outError = "Peer did not present an X.509 certificate";
            cleanup();
            return false;
        }

        std::string compactActual;
        formatSha256(peerCert->raw.p, peerCert->raw.len, outActualFingerprint, compactActual);
        const std::string expectedCompact = normalizeFingerprintHex(expectedFingerprint);

        cleanup();

        if (expectedCompact.size() != 64u || !ClientManager::constantTimeEquals(compactActual, expectedCompact))
        {
            outError = "Pinned TLS SHA-256 fingerprint mismatch (actual=" + outActualFingerprint + ")";
            return false;
        }

        return true;
    }

} // namespace dsd::control

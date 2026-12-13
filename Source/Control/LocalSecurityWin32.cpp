#include "Control/LocalSecurityWin32.h"

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <aclapi.h>
 #include <sddl.h>
 #include <vector>

namespace dsd::control
{
    namespace
    {
        bool queryCurrentTokenUser(std::vector<BYTE>& outBuf, PSID* outSid)
        {
            HANDLE hToken = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
                return false;

            DWORD needed = 0;
            GetTokenInformation(hToken, TokenUser, nullptr, 0, &needed);
            if (needed == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            {
                CloseHandle(hToken);
                return false;
            }

            outBuf.resize(needed);
            if (!GetTokenInformation(hToken, TokenUser, outBuf.data(), needed, &needed))
            {
                CloseHandle(hToken);
                outBuf.clear();
                return false;
            }

            CloseHandle(hToken);
            auto* tu = reinterpret_cast<TOKEN_USER*>(outBuf.data());
            if (tu->User.Sid == nullptr || !IsValidSid(tu->User.Sid))
                return false;

            *outSid = tu->User.Sid;
            return true;
        }
    } // namespace

    struct UserOnlySecurityDescriptor::Impl
    {
        bool valid{false};
        std::vector<BYTE> tokenUserBuf;
        SECURITY_DESCRIPTOR sd{};
        PACL dacl{nullptr};
        SECURITY_ATTRIBUTES sa{};
    };

    UserOnlySecurityDescriptor::UserOnlySecurityDescriptor()
        : impl_(std::make_unique<Impl>())
    {
        PSID userSid = nullptr;
        if (!queryCurrentTokenUser(impl_->tokenUserBuf, &userSid))
            return;

        if (!InitializeSecurityDescriptor(&impl_->sd, SECURITY_DESCRIPTOR_REVISION))
            return;

        EXPLICIT_ACCESSW ea{};
        ea.grfAccessPermissions = GENERIC_ALL;
        ea.grfAccessMode        = SET_ACCESS;
        ea.grfInheritance       = NO_INHERITANCE;
        ea.Trustee.TrusteeForm  = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType  = TRUSTEE_IS_USER;
        ea.Trustee.ptstrName    = reinterpret_cast<LPWSTR>(userSid);

        if (SetEntriesInAclW(1, &ea, nullptr, &impl_->dacl) != ERROR_SUCCESS || impl_->dacl == nullptr)
            return;

        if (!SetSecurityDescriptorOwner(&impl_->sd, userSid, FALSE))
            return;
        if (!SetSecurityDescriptorGroup(&impl_->sd, userSid, FALSE))
            return;
        if (!SetSecurityDescriptorDacl(&impl_->sd, TRUE, impl_->dacl, FALSE))
            return;

        impl_->sa.nLength              = sizeof(SECURITY_ATTRIBUTES);
        impl_->sa.lpSecurityDescriptor = &impl_->sd;
        impl_->sa.bInheritHandle       = FALSE;
        impl_->valid                   = true;
    }

    UserOnlySecurityDescriptor::~UserOnlySecurityDescriptor()
    {
        if (impl_ != nullptr && impl_->dacl != nullptr)
        {
            LocalFree(impl_->dacl);
            impl_->dacl = nullptr;
        }
    }

    bool UserOnlySecurityDescriptor::isValid() const noexcept
    {
        return impl_ != nullptr && impl_->valid;
    }

    void* UserOnlySecurityDescriptor::getRawSecurityAttributes() noexcept
    {
        return (impl_ != nullptr && impl_->valid) ? static_cast<void*>(&impl_->sa) : nullptr;
    }

    std::wstring getCurrentUserSidWide()
    {
        std::vector<BYTE> buf;
        PSID sid = nullptr;
        if (!queryCurrentTokenUser(buf, &sid))
            return L"UNKNOWN";

        LPWSTR rawStr = nullptr;
        if (!ConvertSidToStringSidW(sid, &rawStr) || rawStr == nullptr)
            return L"UNKNOWN";

        std::wstring result(rawStr);
        LocalFree(rawStr);
        return result;
    }

    std::string getCurrentUserSidUtf8()
    {
        const std::wstring w = getCurrentUserSidWide();
        if (w.empty())
            return {};
        const int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (needed <= 0)
            return {};
        std::string out(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
        return out;
    }

    unsigned long getCurrentWindowsSessionId() noexcept
    {
        DWORD sessionId = 0;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &sessionId))
            return 0;
        return static_cast<unsigned long>(sessionId);
    }

    std::wstring buildCanonicalLocalPipeNameWide(const std::wstring& suffix)
    {
        std::wstring name = L"\\\\.\\pipe\\dsdmixer-" + getCurrentUserSidWide() + L"-ui";
        if (!suffix.empty())
            name += suffix;
        return name;
    }

    std::string buildCanonicalLocalPipeNameUtf8(const std::string& suffix)
    {
        std::string name = "\\\\.\\pipe\\dsdmixer-" + getCurrentUserSidUtf8() + "-ui";
        if (!suffix.empty())
            name += suffix;
        return name;
    }

    std::wstring buildCanonicalTelemetryShmNameWide(const std::wstring& suffix)
    {
        std::wstring name = L"Local\\DSDMixer-telemetry-" + std::to_wstring(getCurrentWindowsSessionId());
        if (!suffix.empty())
            name += suffix;
        return name;
    }

    std::string buildCanonicalTelemetryShmNameUtf8(const std::string& suffix)
    {
        std::string name = "Local\\DSDMixer-telemetry-" + std::to_string(getCurrentWindowsSessionId());
        if (!suffix.empty())
            name += suffix;
        return name;
    }

    bool verifyHandleHasStrictlyCurrentUserDacl(void* rawHandle) noexcept
    {
        HANDLE handle = static_cast<HANDLE>(rawHandle);
        if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
            return false;

        std::vector<BYTE> userBuf;
        PSID currentUserSid = nullptr;
        if (!queryCurrentTokenUser(userBuf, &currentUserSid))
            return false;

        PACL dacl = nullptr;
        PSECURITY_DESCRIPTOR pSd = nullptr;
        const DWORD rc = GetSecurityInfo(handle,
                                         SE_KERNEL_OBJECT,
                                         DACL_SECURITY_INFORMATION,
                                         nullptr,
                                         nullptr,
                                         &dacl,
                                         nullptr,
                                         &pSd);
        if (rc != ERROR_SUCCESS || pSd == nullptr)
        {
            if (pSd != nullptr)
                LocalFree(pSd);
            return false;
        }

        bool ok = false;
        if (dacl != nullptr)
        {
            ACL_SIZE_INFORMATION sizeInfo{};
            if (GetAclInformation(dacl, &sizeInfo, sizeof(sizeInfo), AclSizeInformation)
                && sizeInfo.AceCount == 1)
            {
                LPVOID rawAce = nullptr;
                if (GetAce(dacl, 0, &rawAce) && rawAce != nullptr)
                {
                    auto* header = static_cast<PACE_HEADER>(rawAce);
                    if (header->AceType == ACCESS_ALLOWED_ACE_TYPE)
                    {
                        auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(rawAce);
                        PSID aceSid = reinterpret_cast<PSID>(&allowed->SidStart);
                        ok = IsValidSid(aceSid) && EqualSid(aceSid, currentUserSid);
                    }
                }
            }
        }

        LocalFree(pSd);
        return ok;
    }
} // namespace dsd::control
#else
namespace dsd::control
{
    struct UserOnlySecurityDescriptor::Impl {};
    UserOnlySecurityDescriptor::UserOnlySecurityDescriptor() = default;
    UserOnlySecurityDescriptor::~UserOnlySecurityDescriptor() = default;
    bool UserOnlySecurityDescriptor::isValid() const noexcept { return false; }
    void* UserOnlySecurityDescriptor::getRawSecurityAttributes() noexcept { return nullptr; }
    std::wstring getCurrentUserSidWide() { return L"POSIX"; }
    std::string getCurrentUserSidUtf8() { return "POSIX"; }
    unsigned long getCurrentWindowsSessionId() noexcept { return 0; }
    std::wstring buildCanonicalLocalPipeNameWide(const std::wstring& s) { return L"dsdmixer-POSIX-ui" + s; }
    std::string buildCanonicalLocalPipeNameUtf8(const std::string& s) { return "dsdmixer-POSIX-ui" + s; }
    std::wstring buildCanonicalTelemetryShmNameWide(const std::wstring& s) { return L"DSDMixer-telemetry-0" + s; }
    std::string buildCanonicalTelemetryShmNameUtf8(const std::string& s) { return "DSDMixer-telemetry-0" + s; }
    bool verifyHandleHasStrictlyCurrentUserDacl(void*) noexcept { return false; }
} // namespace dsd::control
#endif

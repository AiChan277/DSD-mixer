#pragma once

#include <memory>
#include <string>

namespace dsd::control
{
    /**
     * Current-user SID, Windows session ID, canonical local link pipe / shared-memory
     * paths, and strict current-user-only DACL construction & inspection helpers.
     *
     * Note: Win32 headers are isolated in the .cpp file so JUCE headers never suffer macro pollution.
     */
    struct UserOnlySecurityDescriptor
    {
        UserOnlySecurityDescriptor();
        ~UserOnlySecurityDescriptor();

        UserOnlySecurityDescriptor(const UserOnlySecurityDescriptor&) = delete;
        UserOnlySecurityDescriptor& operator=(const UserOnlySecurityDescriptor&) = delete;

        bool isValid() const noexcept;
        void* getRawSecurityAttributes() noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    std::wstring getCurrentUserSidWide();
    std::string getCurrentUserSidUtf8();
    unsigned long getCurrentWindowsSessionId() noexcept;

    std::wstring buildCanonicalLocalPipeNameWide(const std::wstring& suffix = {});
    std::string buildCanonicalLocalPipeNameUtf8(const std::string& suffix = {});

    std::wstring buildCanonicalTelemetryShmNameWide(const std::wstring& suffix = {});
    std::string buildCanonicalTelemetryShmNameUtf8(const std::string& suffix = {});

    /**
     * Inspects a Win32 kernel object's DACL (named pipe, file mapping, etc.) and returns
     * true iff it contains a present non-null DACL with strictly 1 ACCESS_ALLOWED_ACE
     * belonging to the current process's user SID.
     */
    bool verifyHandleHasStrictlyCurrentUserDacl(void* handle) noexcept;
} // namespace dsd::control

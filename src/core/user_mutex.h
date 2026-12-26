#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#include <string>

namespace core {

// Same name in x86/x64 and across logon sessions, but not across user profiles.
inline const std::wstring& UserMutexPrefix() {
    static const auto prefix = []() -> std::wstring {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
        alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
        DWORD size = 0;
        const auto ok = ::GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size);
        ::CloseHandle(token);
        LPWSTR sid = nullptr;
        if (!ok || !::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &sid)) return {};
        auto name = std::wstring(L"Global\\mlaunch.") + sid + L".";
        ::LocalFree(sid);
        return name;
    }();
    return prefix;
}

// Recursive on the owning thread: initial Load and import also call SaveData/SaveSettings.
class ProfileLock {
public:
    ProfileLock() {
        const auto& prefix = UserMutexPrefix();
        if (prefix.empty()) return;
        handle_ = ::CreateMutexW(nullptr, FALSE, (prefix + L"ProfileWrite").c_str());
        if (!handle_) return;
        const auto result = ::WaitForSingleObject(handle_, 2000);
        acquired_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    }
    ProfileLock(const ProfileLock&) = delete;
    ProfileLock& operator=(const ProfileLock&) = delete;
    ~ProfileLock() {
        if (acquired_) ::ReleaseMutex(handle_);
        if (handle_) ::CloseHandle(handle_);
    }
    bool Acquired(std::string* error) const {
        if (!acquired_ && error) *error = "无法锁定启动器数据，请稍后重试。";
        return acquired_;
    }
private:
    HANDLE handle_ = nullptr;
    bool acquired_ = false;
};

} // namespace core

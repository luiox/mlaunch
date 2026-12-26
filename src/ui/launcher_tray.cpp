#include "launcher_tray.h"

#include <shellapi.h>
#include <strsafe.h>

namespace {
constexpr UINT kTrayMessage = WM_APP + 0x321;
constexpr UINT kTrayId = 1;
constexpr UINT kShow = 1;
constexpr UINT kSettings = 2;
constexpr UINT kExit = 3;
constexpr UINT kPause = 4;

NOTIFYICONDATAW IconData(HWND owner) {
    NOTIFYICONDATAW data{};
#ifdef MLAUNCH_XP
    // XP Shell 6.0 predates hBalloonIcon. Use the same size for add, update and delete.
    data.cbSize = NOTIFYICONDATAW_V3_SIZE;
#else
    data.cbSize = sizeof(data);
#endif
    data.hWnd = owner;
    data.uID = kTrayId;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = kTrayMessage;
    data.hIcon = reinterpret_cast<HICON>(::SendMessageW(owner, WM_GETICON, ICON_SMALL, 0));
    if (!data.hIcon) data.hIcon = reinterpret_cast<HICON>(::GetClassLongPtrW(owner, GCLP_HICONSM));
    if (!data.hIcon) data.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
    ::StringCchCopyW(data.szTip, ARRAYSIZE(data.szTip), L"MLaunch · 左键打开，右键选择退出");
    return data;
}
}

bool LauncherTray::Sync(HWND owner, bool enabled) {
    if (owner_ && owner_ != owner) Remove();
    owner_ = owner;
    enabled_ = enabled;
    if (!taskbar_created_) taskbar_created_ = ::RegisterWindowMessageW(L"TaskbarCreated");
    if (!enabled_) {
        Remove();
        return false;
    }
    if (!owner_ || available_) return available_;
    auto data = IconData(owner_);
    available_ = ::Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    return available_;
}

bool LauncherTray::EnsureAvailable(HWND owner) {
    // Explorer may have discarded the icon before TaskbarCreated arrives.
    // Confirm that the callback still exists before removing the taskbar entry.
    if (available_ && owner == owner_) {
        auto data = IconData(owner);
        if (::Shell_NotifyIconW(NIM_MODIFY, &data)) return true;
        available_ = false;
    }
    return Sync(owner, true);
}

void LauncherTray::RefreshIcon() {
    if (!owner_ || !available_) return;
    auto data = IconData(owner_);
    data.uFlags = NIF_ICON;
    ::Shell_NotifyIconW(NIM_MODIFY, &data);
}

void LauncherTray::Remove() {
    if (owner_ && available_) {
        auto data = IconData(owner_);
        ::Shell_NotifyIconW(NIM_DELETE, &data);
    }
    available_ = false;
    enabled_ = false;
    paused_ = false;
}

bool LauncherTray::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam, bool auto_hide, Action* action) {
    if (action) *action = Action::None;
    if (taskbar_created_ && message == taskbar_created_) {
        available_ = false;
        if (enabled_) Sync(owner_, true);
        return true;
    }
    if (message != kTrayMessage || wparam != kTrayId) return false;
    if (!available_) return true;
    if (lparam == WM_LBUTTONUP || lparam == WM_LBUTTONDBLCLK) {
        if (action) *action = Action::Show;
    } else if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
        HMENU menu = ::CreatePopupMenu();
        if (!menu) return true;
        ::AppendMenuW(menu, MF_STRING, kShow, L"打开启动器");
        if (auto_hide) ::AppendMenuW(menu, MF_STRING | (paused_ ? MF_CHECKED : 0), kPause, L"暂停失焦隐藏");
        ::AppendMenuW(menu, MF_STRING, kSettings, L"设置");
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(menu, MF_STRING, kExit, L"退出");
        POINT point{};
        ::GetCursorPos(&point);
        ::SetForegroundWindow(owner_);
        const UINT command = ::TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                               point.x, point.y, 0, owner_, nullptr);
        ::DestroyMenu(menu);
        ::PostMessageW(owner_, WM_NULL, 0, 0);
        if (command == kPause) paused_ = !paused_;
        if (action && command == kShow) *action = Action::Show;
        if (action && command == kSettings) *action = Action::Settings;
        if (action && command == kExit) *action = Action::Exit;
    }
    return true;
}

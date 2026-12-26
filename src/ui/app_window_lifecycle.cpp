#include "app_window.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "app_window_internal.h"
#include "constants.h"
#include "logger.h"
#include "utils/string_util.h"

#include "dpi_helper.h"
#include "window_layout.h"

using namespace DuiLib;

void AppWindow::RestoreUiState() {
    const auto path = appwin::GetUiStatePath();
    const auto read = [&](const wchar_t* key, int& value) {
        return appwin::ReadIniInt(path, L"window", key, &value);
    };
    using namespace launcher::constants::layout;
    int panel = static_cast<int>(backend_.CurrentSettings().group_panel_width);
    appwin::ReadIniInt(path, L"layout", L"splitter_width", &panel);
    preferred_panel_width_ = std::clamp(panel, kMinGroupPanelWidth, kMaxGroupPanelWidth);

    int left, top, width, height, maximized = 0;
    if (!read(L"left", left) || !read(L"top", top) ||
        left < -1000000 || left > 1000000 || top < -1000000 || top > 1000000) return;
    if (!read(L"width", width) || !read(L"height", height)) {
        int right, bottom;
        if (!read(L"right", right) || !read(L"bottom", bottom) ||
            right < left || right > left + 65535 || bottom < top || bottom > top + 65535) return;
        width = right - left;
        height = bottom - top;
    }
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535) return;
    read(L"maximized", maximized);
    int mx, my, dx, dy;
    const bool anchored = read(L"monitor_x", mx) && read(L"monitor_y", my) &&
                          read(L"offset_x", dx) && read(L"offset_y", dy);
    // 旧版 INI 将整个虚拟桌面坐标缩放。新格式只缩放相对工作区的位置和尺寸。
    const POINT hint = anchored ? POINT{mx, my} : POINT{left + width / 2, top + height / 2};
    const auto monitor = ::MonitorFromPoint(hint, MONITOR_DEFAULTTONEAREST);
    const auto info = appui::MonitorInfo(monitor);
    const auto& work = info.rcWork;
    const int dpi = appui::QueryMonitorDpi(monitor);
    appui::SetPaintManagerDpi(m_pm, dpi);
    const int x = anchored ? work.left + ::MulDiv(std::clamp(dx, 0, 65535), dpi, 96)
                           : ::MulDiv(left, dpi, 96) + work.left - info.rcMonitor.left;
    const int y = anchored ? work.top + ::MulDiv(std::clamp(dy, 0, 65535), dpi, 96)
                           : ::MulDiv(top, dpi, 96) + work.top - info.rcMonitor.top;
    const auto r = appui::FitWindow(work, x, y, ::MulDiv((std::max)(width, kMinWindowWidth), dpi, 96),
                                     ::MulDiv((std::max)(height, kMinWindowHeight), dpi, 96),
                                     !::PtInRect(&info.rcMonitor, hint));
    has_restored_window_ = ::SetWindowPos(m_hWnd, nullptr, r.left, r.top, r.right - r.left,
                                         r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    start_maximized_ = has_restored_window_ && maximized != 0;
}

void AppWindow::FitToWorkArea() {
    RECT rc{};
    if (restoring_ || ::IsIconic(m_hWnd) || !::GetWindowRect(m_hWnd, &rc)) return;
    const auto monitor = ::MonitorFromWindow(m_hWnd, MONITOR_DEFAULTTONEAREST);
    const auto work = appui::MonitorInfo(monitor).rcWork;
    const auto r = ::IsZoomed(m_hWnd) ? work : appui::FitWindow(work, rc.left, rc.top,
        rc.right - rc.left, rc.bottom - rc.top, !::MonitorFromRect(&rc, MONITOR_DEFAULTTONULL));
    if (!::EqualRect(&r, &rc)) {
        ::SetWindowPos(m_hWnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                       SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void AppWindow::SaveUiState() {
    if (secondary_) return; // Additional windows do not replace the primary layout.
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (!::GetWindowPlacement(m_hWnd, &placement)) return;
    // 普通窗口直接读屏幕坐标。最大化/最小化时 rcNormalPosition 是工作区坐标。
    RECT rc = placement.rcNormalPosition;
    if (!::IsZoomed(m_hWnd) && !::IsIconic(m_hWnd)) {
        if (!::GetWindowRect(m_hWnd, &rc)) return;
    } else {
        const auto info = appui::MonitorInfo(::MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST));
        ::OffsetRect(&rc, info.rcWork.left - info.rcMonitor.left, info.rcWork.top - info.rcMonitor.top);
    }
    const auto monitor = ::MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
    const auto info = appui::MonitorInfo(monitor);
    const int dpi = appui::QueryMonitorDpi(monitor);
    appwin::UiStateSnapshot snapshot{};
    snapshot.splitter_width = preferred_panel_width_;
    snapshot.monitor_x = info.rcMonitor.left;
    snapshot.monitor_y = info.rcMonitor.top;
    snapshot.offset_x = ::MulDiv(rc.left - info.rcWork.left, 96, dpi);
    snapshot.offset_y = ::MulDiv(rc.top - info.rcWork.top, 96, dpi);
    snapshot.width = ::MulDiv(rc.right - rc.left, 96, dpi);
    snapshot.height = ::MulDiv(rc.bottom - rc.top, 96, dpi);
    snapshot.left = ::MulDiv(placement.rcNormalPosition.left, 96, dpi);
    snapshot.top = ::MulDiv(placement.rcNormalPosition.top, 96, dpi);
    snapshot.right = snapshot.left + snapshot.width;
    snapshot.bottom = snapshot.top + snapshot.height;
    snapshot.maximized = ::IsZoomed(m_hWnd) || (::IsIconic(m_hWnd) && (placement.flags & WPF_RESTORETOMAXIMIZED));
    ui_state_dirty_ = !appwin::WriteUiStateAtomically(appwin::GetUiStatePath(), snapshot);
    if (ui_state_dirty_) ScheduleUiStateSave();
}

void AppWindow::ScheduleUiStateSave() {
    if (ui_state_timer_active_) {
        ::KillTimer(m_hWnd, launcher::constants::timer::kUiStateSave);
    }
    ::SetTimer(m_hWnd, launcher::constants::timer::kUiStateSave, launcher::constants::kUiStateSaveDelayMs, nullptr);
    ui_state_timer_active_ = true;
}

void AppWindow::MarkUiStateDirty() {
    // 状态变更后采用延迟写盘，避免频繁 IO。
    ui_state_dirty_ = true;
    ScheduleUiStateSave();
}

void AppWindow::FlushUiStateIfDirty() {
    if (!ui_state_dirty_) {
        return;
    }
    SaveUiState();
}

bool AppWindow::ParseHotkeyString(const std::string& text, UINT* modifiers, UINT* virtual_key) {
    if (modifiers == nullptr || virtual_key == nullptr) {
        return false;
    }
    *modifiers = 0;
    *virtual_key = 0;

    // 按 '+' 切分；最后一个 token 是主键，其余必须是修饰键。
    std::vector<std::string> tokens;
    std::string current;
    for (const char ch : text) {
        if (ch == '+') {
            tokens.push_back(current);
            current.clear();
            continue;
        }
        if (ch != ' ' && ch != '\t') {
            current.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
        }
    }
    tokens.push_back(current);
    if (tokens.size() < 2 || tokens.back().empty()) {
        // 至少一个修饰键 + 主键，避免把普通字母注册成全局热键。
        return false;
    }

    UINT mods = 0;
    for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
        const std::string& token = tokens[i];
        if (token == "CTRL" || token == "CONTROL") {
            mods |= MOD_CONTROL;
        } else if (token == "ALT") {
            mods |= MOD_ALT;
        } else if (token == "SHIFT") {
            mods |= MOD_SHIFT;
        } else if (token == "WIN" || token == "WINDOWS") {
            mods |= MOD_WIN;
        } else {
            return false;
        }
    }

    static const std::map<std::string, UINT> kNamedKeys = {
        {"SPACE", VK_SPACE}, {"TAB", VK_TAB}, {"ESC", VK_ESCAPE}, {"ESCAPE", VK_ESCAPE},
        {"ENTER", VK_RETURN}, {"RETURN", VK_RETURN}, {"BACK", VK_BACK}, {"BACKSPACE", VK_BACK},
        {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT},
        {"PGUP", VK_PRIOR}, {"PGDN", VK_NEXT}, {"HOME", VK_HOME}, {"END", VK_END},
        {"INS", VK_INSERT}, {"INSERT", VK_INSERT}, {"DEL", VK_DELETE}, {"DELETE", VK_DELETE},
        {"PAUSE", VK_PAUSE}, {"CAPSLOCK", VK_CAPITAL}, {"NUMLOCK", VK_NUMLOCK},
        {"SCROLLLOCK", VK_SCROLL}, {"PRINTSCREEN", VK_SNAPSHOT},
        {"`", VK_OEM_3}, {"~", VK_OEM_3}, {"-", VK_OEM_MINUS}, {"=", VK_OEM_PLUS},
        {"[", VK_OEM_4}, {"]", VK_OEM_6}, {"\\", VK_OEM_5}, {";", VK_OEM_1},
        {"'", VK_OEM_7}, {",", VK_OEM_COMMA}, {".", VK_OEM_PERIOD}, {"/", VK_OEM_2},
    };

    const std::string key = tokens.back();
    UINT vk = 0;
    if (key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z') {
        vk = key[0];
    } else if (key.size() == 1 && key[0] >= '0' && key[0] <= '9') {
        vk = key[0];
    } else if (key.size() >= 2 && key[0] == 'F' &&
               key.substr(1).find_first_not_of("0123456789") == std::string::npos) {
        const int fn = std::atoi(key.c_str() + 1);
        if (fn >= 1 && fn <= 24) {
            vk = static_cast<UINT>(VK_F1 + fn - 1);
        }
    } else if (const auto it = kNamedKeys.find(key); it != kNamedKeys.end()) {
        vk = it->second;
    }
    if (vk == 0) {
        return false;
    }

    *modifiers = mods;
    *virtual_key = vk;
    return true;
}

void AppWindow::RegisterConfiguredHotkey() {
    if (hotkey_registered_) return;
    int id = 0;
    std::string error;
    if (!PrepareHotkey(backend_.CurrentSettings().hotkey, &id, &error)) {
        launcher::log::Warn(error);
        status_.Error(error);
    } else if (id) {
        hotkey_id_ = id;
        hotkey_registered_ = true;
    }
}

bool AppWindow::PrepareHotkey(const std::string& hotkey, int* staged_id, std::string* error) {
    *staged_id = 0;
    if (hotkey.empty()) return true;

    UINT mods = 0, vk = 0;
    if (!ParseHotkeyString(hotkey, &mods, &vk)) {
        *error = "全局热键格式无效：" + hotkey;
        return false;
    }
    // Different spellings of the same registered combination need no new registration.
    UINT old_mods = 0, old_vk = 0;
    if (hotkey_registered_ && ParseHotkeyString(backend_.CurrentSettings().hotkey, &old_mods, &old_vk) &&
        mods == old_mods && vk == old_vk) return true;

    const int id = hotkey_registered_ && hotkey_id_ == launcher::constants::kAppHotkeyId
        ? launcher::constants::kAppHotkeyId + 1 : launcher::constants::kAppHotkeyId;
    // Older Windows versions do not support MOD_NOREPEAT.
    if (!::RegisterHotKey(m_hWnd, id, mods | MOD_NOREPEAT, vk) &&
        !::RegisterHotKey(m_hWnd, id, mods, vk)) {
        *error = "无法注册全局热键，可能已被占用：" + hotkey;
        return false;
    }
    *staged_id = id;
    return true;
}

void AppWindow::RequestExit() {
    // Only explicit Exit commands bypass close-to-tray. Defer destruction until
    // the menu callback unwinds, just like an ordinary click on the close button.
    if (!exit_requested_) exit_requested_ = ::PostMessageW(m_hWnd, WM_CLOSE, 0, 0) != FALSE;
}

void AppWindow::SyncTray() {
    if (!backend_.CurrentSettings().auto_hide) tray_.ResumeAutoHide();
    tray_.Sync(m_hWnd, backend_.CurrentSettings().tray_icon);
    if (backend_.CurrentSettings().tray_icon && !tray_.IsAvailable())
        status_.Error("系统托盘图标注册失败");
    if (!creating_window_ && !tray_.IsAvailable() && !hotkey_registered_ && !::IsWindowVisible(m_hWnd)) {
        ShowMainWindow();
    }
}

void AppWindow::RemoveTray() {
    tray_.Remove();
}

bool AppWindow::HandleTrayMessage(UINT message, WPARAM wparam, LPARAM lparam) {
    LauncherTray::Action action = LauncherTray::Action::None;
    if (!tray_.HandleMessage(message, wparam, lparam, auto_hide_, &action)) return false;
    if ((backend_.CurrentSettings().tray_icon || hidden_to_tray_) && !tray_.IsAvailable())
        status_.Error("系统托盘图标注册失败");
    if (action == LauncherTray::Action::Show) {
        ShowMainWindow();
    } else if (action == LauncherTray::Action::Settings) {
        ShowMainWindow();
        OpenSettingsDialog();
    } else if (action == LauncherTray::Action::Exit) {
        RequestExit();
    }
    // Both close and launch can promise a tray icon. Recover even if a hotkey exists.
    if (!creating_window_ && !tray_.IsAvailable() && (hidden_to_tray_ || !hotkey_registered_) &&
        !::IsWindowVisible(m_hWnd)) {
        ShowMainWindow();
    }
    return true;
}

void AppWindow::HideOrMinimize() {
    if (tray_.IsAvailable() || hotkey_registered_) {
        ::ShowWindow(m_hWnd, SW_HIDE);
    } else {
        ::ShowWindow(m_hWnd, SW_MINIMIZE);
    }
}

void AppWindow::ShowMainWindow() {
    const bool initial_maximized = first_show_pending_ && start_maximized_;
    if (backend_.CurrentSettings().follow_cursor && !backend_.CurrentSettings().lock_position) {
        POINT cursor{};
        RECT rect{};
        if (::GetCursorPos(&cursor) && ::GetWindowRect(m_hWnd, &rect)) {
            const auto target = ::MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
            const auto source = ::MonitorFromWindow(m_hWnd, MONITOR_DEFAULTTONEAREST);
            const bool maximized = initial_maximized || ::IsZoomed(m_hWnd) ||
                (::IsIconic(m_hWnd) && [] (HWND hwnd) {
                    WINDOWPLACEMENT p{sizeof(p)};
                    return ::GetWindowPlacement(hwnd, &p) && (p.flags & WPF_RESTORETOMAXIMIZED);
                }(m_hWnd));
            if (::IsIconic(m_hWnd) || ::IsZoomed(m_hWnd)) {
                ::ShowWindow(m_hWnd, SW_RESTORE);
                ::GetWindowRect(m_hWnd, &rect);
            }
            const auto work = appui::MonitorInfo(target).rcWork;
            const int source_dpi = appui::QueryMonitorDpi(source);
            const int target_dpi = appui::QueryMonitorDpi(target);
            const int width = ::MulDiv(rect.right - rect.left, target_dpi, source_dpi);
            const int height = ::MulDiv(rect.bottom - rect.top, target_dpi, source_dpi);
            const auto fit = appui::FitWindow(work, cursor.x - width / 2, cursor.y - height / 2,
                                               width, height);
            ::SetWindowPos(m_hWnd, nullptr, fit.left, fit.top, fit.right - fit.left,
                           fit.bottom - fit.top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (maximized) ::ShowWindow(m_hWnd, SW_MAXIMIZE);
        }
    }
    if (initial_maximized) ::ShowWindow(m_hWnd, SW_SHOWMAXIMIZED);
    else if (::IsIconic(m_hWnd)) ::ShowWindow(m_hWnd, SW_RESTORE);
    else ::ShowWindow(m_hWnd, SW_SHOW);
    ::SetForegroundWindow(m_hWnd);
}

void AppWindow::ToggleMainWindowVisibility() {
    if (::IsIconic(m_hWnd) || !::IsWindowVisible(m_hWnd)) {
        ShowMainWindow();
    } else {
        HideOrMinimize();
    }
}

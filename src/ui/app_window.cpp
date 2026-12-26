#include "app_window.h"
#include "portable_path.h"
#include "dpi_helper.h"

#include <Windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <string>

#include "app_window_internal.h"
#include "constants.h"
#include "dialog_manager.h"
#include "list_controller.h"
#include "logger.h"
#include "search_controller.h"
#include "ui_builder.h"
#include "utils/string_util.h"

#include "window_layout.h"
#include "popup_window.h"
#include "preview_ids.h"

using namespace DuiLib;

namespace {
constexpr UINT_PTR kLockSubclassId = 0x4d4c4f43;

LRESULT CALLBACK LockWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                UINT_PTR id, DWORD_PTR reference) {
    auto* backend = reinterpret_cast<core::LauncherBackend*>(reference);
    if (message == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, LockWindowProc, id);
    } else if (backend) {
        const auto& settings = backend->CurrentSettings();
        if (message == WM_SYSCOMMAND) {
            const auto command = wparam & 0xfff0;
            if ((settings.lock_position && command == SC_MOVE) ||
                (settings.lock_size && (command == SC_SIZE || command == SC_MAXIMIZE))) {
                return 0;
            }
        } else if (message == WM_NCLBUTTONDBLCLK && wparam == HTCAPTION &&
                   settings.lock_size && !::IsZoomed(hwnd)) {
            return 0;
        } else if (message == WM_MOVING && settings.lock_position && lparam) {
            RECT current{};
            if (::GetWindowRect(hwnd, &current)) {
                auto& proposed = *reinterpret_cast<RECT*>(lparam);
                ::OffsetRect(&proposed, current.left - proposed.left, current.top - proposed.top);
                return TRUE;
            }
        } else if (message == WM_MOVING && settings.snap_edges && lparam && !::IsZoomed(hwnd)) {
            auto& proposed = *reinterpret_cast<RECT*>(lparam);
            const auto monitor = ::MonitorFromRect(&proposed, MONITOR_DEFAULTTONEAREST);
            proposed = appui::SnapWindow(proposed, appui::MonitorInfo(monitor).rcWork,
                                         ::MulDiv(10, appui::QueryWindowDpi(hwnd), 96));
            return TRUE;
        } else if (message == WM_SIZING && settings.lock_position && lparam) {
            // Allow a size change while keeping the top-left corner fixed.
            RECT current{};
            if (::GetWindowRect(hwnd, &current)) {
                auto& proposed = *reinterpret_cast<RECT*>(lparam);
                proposed.left = current.left;
                proposed.top = current.top;
                if (proposed.right < proposed.left) proposed.right = proposed.left;
                if (proposed.bottom < proposed.top) proposed.bottom = proposed.top;
                return TRUE;
            }
        }
    }
    return ::DefSubclassProc(hwnd, message, wparam, lparam);
}
} // namespace

AppWindow::AppWindow(std::filesystem::path legacy_root, bool secondary)
    : launch_executor_(),
      shortcut_resolver_(),
      backend_(appwin::GetAppBaseDir(), std::move(legacy_root), &launch_executor_, &shortcut_resolver_),
      secondary_(secondary),
      list_controller_(*this),
      search_controller_(*this),
      dialog_manager_(*this) {
    backend_.SetAppDir(core::portable_path::ExecutableDirectory());
    m_vctStaticName.push_back(_T("apptitlebar"));
}

std::string AppWindow::BasenameNoExt(const std::string& path) {
    std::error_code ec;
    const auto file_name = std::filesystem::path(path).filename().replace_extension("").string();
    if (!ec && !file_name.empty()) {
        return file_name;
    }
    return path;
}

std::string AppWindow::ToLowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

bool AppWindow::ContainsCaseInsensitive(const std::string& text, const std::string& keyword) const {
    return ToLowerAscii(text).find(ToLowerAscii(keyword)) != std::string::npos;
}

bool AppWindow::IsSearchMode() const {
    return search_controller_.IsSearchMode();
}

void AppWindow::UpdateSearchUi() {
    search_controller_.UpdateSearchUi();
}

bool AppWindow::LoadBackendData() {
    launcher::log::Info("loading backend data");
    std::string error;
    if (!backend_.Load(&error)) {
        launcher::log::Error("backend load failed: " + error);
        const auto message = L"无法加载数据或设置，启动已停止。请检查文件和目录权限。\n\n" +
                             launcher::util::Utf8ToWide(error);
        ::MessageBoxW(nullptr, message.c_str(), L"mlaunch", MB_OK | MB_ICONERROR);
        return false;
    }

    return true;
}

void AppWindow::RenderLoadedData() {
    RenderGroups();
    if (!group_ids_.empty()) {
        int selected = 0;
        if (const auto& saved = backend_.CurrentSettings().current_group; saved) {
            auto found = std::find(group_ids_.begin(), group_ids_.end(), *saved);
            // Old cfg files can store names or numbers. Do not assume a tab index base.
            if (found == group_ids_.end()) {
                for (const auto& group : backend_.Data().groups) {
                    if (!group.hidden && group.name == *saved) {
                        found = std::find(group_ids_.begin(), group_ids_.end(), group.id);
                        break;
                    }
                }
            }
            if (found != group_ids_.end() && !backend_.IsRecycleBinId(*found))
                selected = static_cast<int>(found - group_ids_.begin());
        }
        SelectGroupByIndex(selected);
    }
    launcher::log::Info("backend data loaded");
    status_.Info("就绪");

    if (backend_.ConsumeLastLoadCorrupted()) ShowBackupRecoveryMenu();
}

void AppWindow::RenderGroups() {
    list_controller_.RenderGroups();
}

void AppWindow::RenderItems() {
    list_controller_.RenderItems();
}

void AppWindow::SelectGroupByIndex(int index) {
    list_controller_.SelectGroupByIndex(index);
}

void AppWindow::LaunchSelectedItem() {
    if (selected_item_id_.empty()) {
        status_.Warn("未选中条目");
        return;
    }

    if (selected_item_id_.rfind(launcher::constants::kSearchCmdPrefix, 0) == 0) {
        ExecuteSearchCommand(selected_item_id_);
        return;
    }

    // 分隔条只做选中，不触发启动，避免单击时弹出错误提示。
    const core::LaunchItem* clicked = FindSelectedItem();
    if (clicked != nullptr && clicked->item_type == "separator") {
        return;
    }

    // 回收站内的条目已删除，单击只选中，不启动。
    if (!selected_item_group_id_.empty() && backend_.IsRecycleBinId(selected_item_group_id_)) {
        return;
    }

    const std::string group_id = !selected_item_group_id_.empty() ? selected_item_group_id_ : active_group_id_;
    if (group_id.empty()) {
        status_.Warn("未选中分组");
        return;
    }

    std::string error;
    const auto result = backend_.Launch(group_id, selected_item_id_, &error);
    if (!result.ok) {
        status_.Error(error.empty() ? result.message : ("启动失败：" + error));
        return;
    }

    if (!error.empty()) status_.Error("程序已启动，但使用记录保存失败");
    else status_.Info(result.message);
    // Only search ranking and recent items can change after a launch. Rebuilding
    // normal rows here also discards the selection inside the click handler.
    if (search_mode_ && error.empty()) search_controller_.HandleInputChanged();

    const auto& settings = backend_.CurrentSettings();
    if (settings.execute_hide) MinimizeWindow(settings.execute_to_tray);
}

void AppWindow::DeleteSelectedItem() {
    if (selected_item_id_.empty()) {
        status_.Warn("请先选择条目");
        return;
    }

    const std::string group_id = !selected_item_group_id_.empty() ? selected_item_group_id_ : active_group_id_;
    if (group_id.empty()) {
        status_.Warn("未选中分组");
        return;
    }

    const bool permanent = backend_.IsRecycleBinId(group_id);
    if (permanent) {
        const int confirmed = MessageBoxW(m_hWnd,
            L"彻底删除该条目？此后仅可通过备份找回。",
            L"彻底删除",
            MB_ICONWARNING | MB_YESNO);
        if (confirmed != IDYES) {
            status_.Warn("已取消删除");
            return;
        }
    }

    std::string error;
    if (!backend_.DeleteItem(group_id, selected_item_id_, &error)) {
        status_.Error("删除条目失败：" + error);
        return;
    }

    selected_item_id_.clear();
    selected_item_group_id_.clear();
    RenderGroups();
    RenderItems();
    status_.Info(permanent ? "已彻底删除" : "已删除 · Ctrl+Z 撤销");
}

void AppWindow::ToggleSelectedItemEnabled() {
    const core::LaunchItem* item = FindSelectedItem();
    if (item == nullptr) {
        status_.Warn("请先选择条目");
        return;
    }
    const std::string group_id = !selected_item_group_id_.empty() ? selected_item_group_id_ : active_group_id_;
    if (group_id.empty()) {
        status_.Warn("未选中分组");
        return;
    }
    const bool next_enabled = !item->enabled;
    std::string error;
    if (!backend_.SetItemEnabled(group_id, item->id, next_enabled, &error)) {
        status_.Error("切换失败：" + error);
        return;
    }
    RenderItems();
    status_.Info(next_enabled ? "已启用条目" : "已禁用条目（置灰，不可启动）");
}

void AppWindow::UndoLastDelete() {
    std::string error;
    if (!backend_.UndoLastDelete(&error)) {
        if (error.empty() || error == "no deletion to undo") status_.Warn("没有可撤销的删除");
        else status_.Error("撤销失败：" + error);
        return;
    }
    RenderGroups();
    RenderItems();
    status_.Info("已恢复原位置");
}

bool AppWindow::IsActiveGroupRecycleBin() const {
    return backend_.IsRecycleBinId(active_group_id_);
}

CControlUI* AppWindow::BuildRootUi() {
    return UiBuilder::BuildRootUi();
}

LRESULT AppWindow::OnCreate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    if (!::SetWindowSubclass(m_hWnd, LockWindowProc, kLockSubclassId, reinterpret_cast<DWORD_PTR>(&backend_))) {
        launcher::log::Warn("failed to install window lock message filter");
    }
    // 必须先于 __InitWindow：布局属性读取、字体构建、shell 图标取材都依赖
    // PaintManager 缩放；晚了列表图标会按 100% 取 16px 小图再被放大发虚。
    appui::SetPaintManagerDpi(m_pm, appui::QueryWindowDpi(m_hWnd));
    LONG styleValue = ::GetWindowLong(*this, GWL_STYLE);
    styleValue &= ~WS_CAPTION;
    ::SetWindowLong(*this, GWL_STYLE, styleValue | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);

    m_pm.Init(m_hWnd, GetManagerName(), this);
    // 原生 EDIT 子窗口内的键盘消息（如搜索框 ESC）在这层拦截（见 TranslateAccelerator）。
    m_pm.AddTranslateAccelerator(this);
    appui::SetInterfaceFont(m_pm, 14);

    CControlUI* root = BuildRootUi();
    if (root == nullptr) {
        MessageBox(nullptr, _T("创建界面失败"), _T("DuiLib"), MB_OK | MB_ICONERROR);
        ExitProcess(1);
        return 0;
    }

    m_pm.AttachDialog(root);
    m_pm.AddNotifier(this);

    RECT rc_caption{0, 0, 0, 35};
    m_pm.SetCaptionRect(rc_caption);

    groups_list_ = static_cast<CListUI*>(m_pm.FindControl(_T("groups_list")));
    items_list_ = static_cast<appui::ItemListUI*>(m_pm.FindControl(_T("items_list")));
    status_line_ = static_cast<CLabelUI*>(m_pm.FindControl(_T("status_line")));
    search_bar_ = m_pm.FindControl(_T("search_bar"));
    search_button_ = static_cast<appui::IconButtonUI*>(m_pm.FindControl(_T("searchbtn")));
    group_panel_ = static_cast<CVerticalLayoutUI*>(m_pm.FindControl(_T("group_panel")));
    panel_splitter_ = m_pm.FindControl(_T("panel_splitter"));
    search_input_ = static_cast<CEditUI*>(m_pm.FindControl(_T("search_input")));
    group_dialog_ = static_cast<CVerticalLayoutUI*>(m_pm.FindControl(_T("group_dialog")));
    group_dialog_title_ = static_cast<CLabelUI*>(m_pm.FindControl(_T("group_dialog_title")));
    group_dialog_input_ = static_cast<CEditUI*>(m_pm.FindControl(_T("group_dialog_input")));
    group_rename_edit_ = static_cast<CEditUI*>(m_pm.FindControl(_T("group_rename_edit")));
    status_.Bind(status_line_, m_hWnd, launcher::constants::timer::kStatusToast);

    DragAcceptFiles(m_hWnd, TRUE);

    // 数据已在创建窗口前加载；先应用提示偏好，再显示初始状态。
    status_.SetEnabled(backend_.CurrentSettings().show_notifications);
    RenderLoadedData();
    ApplyAppearance(nullptr);
    ApplyPanelSide();
    RestoreUiState();
    UpdateWindowIcons(appui::QueryWindowDpi(m_hWnd));
    if (!secondary_) RegisterConfiguredHotkey();
    SyncTray();
    // 自动隐藏开关随设置生效。
    auto_hide_ = backend_.CurrentSettings().auto_hide;
    // 开机自启注册表每次启动按设置对齐（exe 挪位后修正路径/清残留）。
    if (!secondary_ && !ApplyAutorunRegistry(backend_.CurrentSettings().autorun))
        status_.Error("同步开机自启失败，请检查系统权限");

    __InitWindow();
    appui::EnableWindowShadow(m_hWnd);
    creating_window_ = false;

    bHandled = TRUE;
    return 0;
}

void AppWindow::UpdateWindowIcons(UINT dpi) {
    if (icon_dpi_ == dpi && small_icon_ && large_icon_) return;
    // The fork's SetIcon loads both handles at the large system size. Load the
    // appropriate ICO frames independently, including fractional scaling.
    auto replace = [&](HICON& owned, WPARAM slot, int logical) {
        int size = ::MulDiv(logical, dpi, 96);
#ifdef MLAUNCH_XP
        // The largest uncompressed frame is 56 px; XP cannot load PNG icons.
        size = (std::min)(size, 56);
#endif
        auto icon = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_MLAUNCH),
                                                   IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
        if (!icon) return false;
        ::SendMessageW(m_hWnd, WM_SETICON, slot, reinterpret_cast<LPARAM>(icon));
        if (owned) ::DestroyIcon(owned);
        owned = icon;
        return true;
    };
    const bool small_loaded = replace(small_icon_, ICON_SMALL, 16);
    const bool large_loaded = replace(large_icon_, ICON_BIG, 32);
    if (small_loaded) tray_.RefreshIcon();
    icon_dpi_ = small_loaded && large_loaded ? dpi : 0;
}

void AppWindow::OnFinalMessage(HWND hwnd) {
    if (small_icon_) ::DestroyIcon(small_icon_);
    if (large_icon_) ::DestroyIcon(large_icon_);
    small_icon_ = large_icon_ = nullptr;
    WindowImplBase::OnFinalMessage(hwnd);
}

void AppWindow::AlignDpi() {
    restoring_ = false;
    const UINT dpi = appui::QueryWindowDpi(m_hWnd);
    appui::SetPaintManagerDpi(m_pm, dpi);
    UpdateWindowIcons(dpi);
    UpdateResponsiveLayout();
}

void AppWindow::UpdateResponsiveLayout() {
    if (!group_panel_ || ::IsIconic(m_hWnd)) return;
    RECT client{};
    if (!::GetClientRect(m_hWnd, &client) || client.right <= 0) return;
    auto* dpi = m_pm.GetDPIObj();
    // WinImplBase 的 caption 读取时会缩放，sizebox 则直接按物理像素命中。
    const int edge = dpi->ScaleInt(5);
    // Keep the visible scrollbar and the resize handle from competing for the same pixels.
    m_pm.SetSizeBox(RECT{edge, edge, dpi->ScaleInt(3), edge});
    const int width = dpi->ScaleIntBack(client.right);
    const auto fit = [dpi](CControlUI* control, int logical) {
        if (control && control->GetFixedWidth() != dpi->ScaleInt(logical)) control->SetFixedWidth(logical);
    };
    fit(group_panel_, appui::PanelWidth(preferred_panel_width_, width));
    fit(group_dialog_, std::clamp(width - 16, 1, 360));
    fit(status_line_, std::clamp(width - 16, 1, 460));
}

LRESULT AppWindow::OnGetMinMaxInfo(UINT, WPARAM, LPARAM lp, BOOL& handled) {
    auto& limits = *reinterpret_cast<MINMAXINFO*>(lp);
    const auto info = appui::MonitorInfo(::MonitorFromWindow(m_hWnd, MONITOR_DEFAULTTONEAREST));
    const auto& work = info.rcWork;
    limits.ptMaxPosition = {work.left - info.rcMonitor.left, work.top - info.rcMonitor.top};
    limits.ptMaxSize = {work.right - work.left, work.bottom - work.top};
    auto* dpi = m_pm.GetDPIObj();
    using namespace launcher::constants::layout;
    limits.ptMinTrackSize = {(std::min<LONG>)(limits.ptMaxSize.x, dpi->ScaleInt(kMinWindowWidth)),
                             (std::min<LONG>)(limits.ptMaxSize.y, dpi->ScaleInt(kMinWindowHeight))};
    handled = TRUE;
    return 0;
}

LRESULT AppWindow::OnSize(UINT, WPARAM type, LPARAM, BOOL& handled) {
    // 主窗没有圆角，不在每次拖动时重建窗口区域。保留 manager 的 WM_SIZE 重排。
    if (type != SIZE_MINIMIZED) status_.ResumeError();
    if (type != SIZE_MINIMIZED && !restoring_) {
        UpdateResponsiveLayout();
        MarkUiStateDirty();
    }
    handled = FALSE;
    return 0;
}

LRESULT AppWindow::TranslateAccelerator(MSG* pMsg) {
    if (HandleLauncherKey(pMsg)) return S_OK;
    if (group_dialog_ && group_dialog_->IsVisible() && pMsg && pMsg->hwnd &&
        ::GetAncestor(pMsg->hwnd, GA_ROOT) == m_hWnd) {
        if (pMsg->message == WM_MOUSEWHEEL) return S_OK;
        if (pMsg->message == WM_KEYDOWN && pMsg->wParam == VK_RETURN) {
            ConfirmGroupDialog();
            return S_OK;
        }
        return S_FALSE;
    }
    // 原生 EDIT 子窗口内的键盘消息只到 EDIT（Win32 机制），在 fork 消息循环
    // 派发前拦截；键位→业务动作属宿主职责，不下沉进 DuiLib。
    // 返回约定见头文件：S_OK 吞掉、S_FALSE 放行。
    if (group_rename_active_ && pMsg != nullptr && pMsg->message == WM_KEYDOWN
        && pMsg->hwnd != nullptr && pMsg->hwnd != m_hWnd
        && ::GetAncestor(pMsg->hwnd, GA_ROOT) == m_hWnd) {
        if (pMsg->wParam == VK_ESCAPE) {
            CancelGroupRename();
            return S_OK;
        }
    }

    if (search_mode_ && pMsg != nullptr && pMsg->message == WM_KEYDOWN
        && pMsg->hwnd != nullptr && pMsg->hwnd != m_hWnd
        && ::GetAncestor(pMsg->hwnd, GA_ROOT) == m_hWnd) {
        if (pMsg->wParam == VK_ESCAPE) {
            search_controller_.ToggleSearchMode();
            return S_OK;
        }
        if (pMsg->wParam == VK_UP || pMsg->wParam == VK_DOWN) {
            search_controller_.MoveSearchSelection(pMsg->wParam == VK_UP ? -1 : 1);
            return S_OK;
        }
    }

    // 分组面板 Ctrl+滚轮或分隔条上的滚轮 = 调整分组栏宽度（ui_state 持久化）。
    // 必须在消息循环层拦截：fork 的 OnMouseWheel 会先把事件发给命中控件
    // （分组列表滚走），HandleCustomMessage 阶段已无法撤回。尺寸锁定时禁用。
    if (pMsg != nullptr && pMsg->message == WM_MOUSEWHEEL && pMsg->hwnd == m_hWnd
        && !backend_.CurrentSettings().lock_size && !search_mode_
        && group_panel_ != nullptr && panel_splitter_ != nullptr) {
        POINT client{GET_X_LPARAM(pMsg->lParam), GET_Y_LPARAM(pMsg->lParam)};
        ::ScreenToClient(m_hWnd, &client);
        const RECT panel_rect = group_panel_->GetPos();
        const RECT splitter_rect = panel_splitter_->GetPos();
        if ((::PtInRect(&panel_rect, client) && (::GetKeyState(VK_CONTROL) & 0x8000)) || ::PtInRect(&splitter_rect, client)) {
            const int delta = (static_cast<short>(HIWORD(pMsg->wParam)) > 0) ? 8 : -8;
            // GetFixedWidth 返回的是缩放后的物理值，SetFixedWidth 存逻辑值；
            // 读-改-写必须先反算回逻辑值，否则非 100% 缩放下每滚一次都翻倍。
            int width = m_pm.GetDPIObj()->ScaleIntBack(group_panel_->GetFixedWidth()) + delta;
            width = std::clamp(width, launcher::constants::layout::kMinGroupPanelWidth,
                               launcher::constants::layout::kMaxGroupPanelWidth);
            RECT client_rect{};
            ::GetClientRect(m_hWnd, &client_rect);
            preferred_panel_width_ = appui::PanelWidth(width, m_pm.GetDPIObj()->ScaleIntBack(client_rect.right));
            UpdateResponsiveLayout();
            MarkUiStateDirty();
            return S_OK;
        }
    }
    return S_FALSE;
}

void AppWindow::SelectItemByIndex(int index) {
    if (items_list_ == nullptr || index < 0 || index >= items_list_->GetCount()) {
        return;
    }
    if (index >= static_cast<int>(item_ids_.size()) || item_ids_[index].empty()) {
        return; // 搜索空输入的提示占位行不可选。
    }
    selected_item_id_ = item_ids_[index];
    selected_item_group_id_ = index < static_cast<int>(item_group_ids_.size())
                                  ? item_group_ids_[index]
                                  : std::string();
    items_list_->SelectItem(index, false); // DuiLib already calls EnsureVisible.
}

void AppWindow::Notify(TNotifyUI& msg) {
    if (group_dialog_ && group_dialog_->IsVisible()) {
        if (!msg.pSender) return;
        const auto name = msg.pSender->GetName();
        if (msg.sType == DUI_MSGTYPE_CLICK) {
            if (name == _T("group_dialog_ok")) ConfirmGroupDialog();
            else if (name == _T("group_dialog_cancel") || name == _T("group_dialog_close")) CloseGroupDialog();
        } else if (msg.sType == DUI_MSGTYPE_RETURN && msg.pSender == group_dialog_input_) {
            ConfirmGroupDialog();
        }
        return;
    }
    if (_tcscmp(msg.sType, DUI_MSGTYPE_CLICK) == 0) {
        if (msg.pSender != nullptr && msg.pSender->GetName() == _T("closebtn")) {
            // Use the same close policy as Alt+F4 and the taskbar.
            ::PostMessageW(m_hWnd, WM_CLOSE, 0, 0);
            return;
        }
        if (msg.pSender != nullptr && msg.pSender->GetName() == _T("searchbtn")) {
            search_controller_.ToggleSearchMode();
            return;
        }
        if (msg.pSender != nullptr && msg.pSender->GetName() == _T("menubtn")) {
            // 对齐原版：菜单贴在 ☰ 按钮正下方（按钮右缘对齐），不弹到窗口左侧。
            POINT menu_point{0, 0};
            if (msg.pSender != nullptr) {
                const RECT btn_rc = msg.pSender->GetPos();
                POINT client_pt{btn_rc.right, btn_rc.bottom};
                ::ClientToScreen(m_hWnd, &client_pt);
                menu_point = client_pt;
            }
            ShowMainContextMenu(menu_point, true);
            return;
        }
    }

    if (_tcscmp(msg.sType, DUI_MSGTYPE_TEXTCHANGED) == 0 && msg.pSender != nullptr && msg.pSender->GetName() == _T("search_input")) {
        search_controller_.HandleInputChanged();
        return;
    }

    // 搜索框持有焦点时，回车由原生 EDIT 转成通知送到这里（fork 基线行为）。
    if (msg.pSender != nullptr && msg.pSender->GetName() == _T("search_input")) {
        if (_tcscmp(msg.sType, DUI_MSGTYPE_RETURN) == 0) {
            if (search_mode_) {
                LaunchSelectedItem();
            }
            return;
        }
    }

    // 分组原地重命名：回车提交；失焦（点击别处）也提交，ESC 走 TranslateAccelerator 取消。
    if (msg.pSender != nullptr && msg.pSender->GetName() == _T("group_rename_edit")) {
        if (_tcscmp(msg.sType, DUI_MSGTYPE_RETURN) == 0) {
            CommitGroupRename();
            return;
        }
        if (_tcscmp(msg.sType, DUI_MSGTYPE_KILLFOCUS) == 0 && group_rename_active_) {
            CommitGroupRename();
            return;
        }
    }

    if (_tcscmp(msg.sType, DUI_MSGTYPE_ITEMCLICK) == 0 && msg.pSender != nullptr) {
        if (groups_list_ != nullptr && appwin::IsSenderFromList(msg.pSender, groups_list_)) {
            const int index = groups_list_->GetCurSel();
            if (index >= 0 && index < static_cast<int>(group_ids_.size()) && group_ids_[index] != active_group_id_)
                SelectGroupByIndex(index);
            return;
        }
        if (items_list_ != nullptr && appwin::IsSenderFromList(msg.pSender, items_list_)) {
            const int index = items_list_->GetCurSel();
            if (index >= 0 && index < static_cast<int>(item_ids_.size())) {
                selected_item_id_ = item_ids_[index];
                if (index < static_cast<int>(item_group_ids_.size())) {
                    selected_item_group_id_ = item_group_ids_[index];
                }
                // 对齐 VB6 行为：左键单击即启动（拖拽重排不会触发 ITEMCLICK）；
                // 双击启动模式下单击仅选中，启动走 ITEMACTIVATE。
                if (!backend_.CurrentSettings().double_click_launch) {
                    LaunchSelectedItem();
                }
            }
            return;
        }
    }

    // 双击启动模式：列表条目双击（ITEMACTIVATE）才触发启动。
    if (_tcscmp(msg.sType, DUI_MSGTYPE_ITEMACTIVATE) == 0 && msg.pSender != nullptr) {
        if (items_list_ != nullptr && appwin::IsSenderFromList(msg.pSender, items_list_)) {
            if (backend_.CurrentSettings().double_click_launch) {
                LaunchSelectedItem();
            }
            return;
        }
    }

    WindowImplBase::Notify(msg);
}

void AppWindow::OpenGroupDialog(bool rename_mode, const std::string& group_id) {
    dialog_manager_.OpenGroupDialog(rename_mode, group_id);
}

void AppWindow::CloseGroupDialog() {
    dialog_manager_.CloseGroupDialog();
}

void AppWindow::ConfirmGroupDialog() {
    dialog_manager_.ConfirmGroupDialog();
}

void AppWindow::StartGroupRename(const std::string& group_id) {
    if (group_rename_edit_ == nullptr || groups_list_ == nullptr) {
        return;
    }
    if (backend_.IsRecycleBinId(group_id)) {
        status_.Info("回收站由系统自动管理");
        return;
    }

    const core::Group* group = nullptr;
    for (const auto& candidate : backend_.Data().groups) {
        if (candidate.id == group_id) {
            group = &candidate;
            break;
        }
    }
    if (group == nullptr) {
        status_.Warn("分组不存在");
        return;
    }

    int index = -1;
    for (int i = 0; i < static_cast<int>(group_ids_.size()); ++i) {
        if (group_ids_[i] == group_id) {
            index = i;
            break;
        }
    }
    CControlUI* row = index >= 0 ? groups_list_->GetItemAt(index) : nullptr;
    if (row == nullptr) {
        status_.Warn("分组不存在");
        return;
    }

    // float 控件的 rect 由布局的 SetFloatPos 按 FixedXY + FixedWidth/Height 每次
    // 重算（96 基准逻辑值，Get 时按 DPI 缩放），手动 SetPos 会在下一次布局被
    // 重置成 (0,0) 零尺寸——必须走 Fixed 值才能稳定盖在分组行上。
    auto* dpi = m_pm.GetDPIObj();
    const RECT row_rect = row->GetPos();
    group_rename_edit_->SetFixedXY(CDuiSize(dpi->ScaleIntBack(row_rect.left),
                                            dpi->ScaleIntBack(row_rect.top)));
    group_rename_edit_->SetFixedWidth(dpi->ScaleIntBack(row_rect.right - row_rect.left));
    group_rename_edit_->SetFixedHeight(dpi->ScaleIntBack(row_rect.bottom - row_rect.top));
    group_rename_edit_->SetText(launcher::util::Utf8ToWide(group->name).c_str());
    group_rename_edit_->SetVisible(true);
    group_rename_group_id_ = group_id;
    group_rename_active_ = true;
    m_pm.NeedUpdate();
    // 与搜索框同套路：等重排把 rect 摆好后再创建原生 EDIT（同步 SetFocus 会以
    // 旧/0 rect 创建且之后不再跟随重排）。
    ::PostMessage(m_pm.GetPaintWindow(), launcher::constants::kFocusGroupRenameMsg, 0, 0);
}

void AppWindow::CommitGroupRename() {
    if (!group_rename_active_ || group_rename_edit_ == nullptr) {
        return;
    }
    group_rename_active_ = false;
    // 先把焦点还给主窗：关闭仍打开的原生 EDIT，避免焦点落在即将隐藏的控件上。
    ::SetFocus(m_hWnd);

    std::string trimmed = launcher::util::WideToUtf8(group_rename_edit_->GetText().GetData());
    trimmed.erase(trimmed.begin(), std::find_if(trimmed.begin(), trimmed.end(),
        [](unsigned char ch) { return !std::isspace(ch); }));
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
        trimmed.pop_back();
    }

    const std::string group_id = group_rename_group_id_;
    group_rename_group_id_.clear();
    group_rename_edit_->SetVisible(false);

    if (trimmed.empty()) {
        status_.Warn("分组名不能为空");
        return;
    }

    // Leaving an unchanged name must not rewrite the data or rebuild the list.
    for (const auto& group : backend_.Data().groups) {
        if (group.id == group_id && group.name == trimmed) return;
    }

    std::string error;
    if (!backend_.RenameGroup(group_id, trimmed, &error)) {
        status_.Error("重命名分组失败：" + error);
        return;
    }
    status_.Info("分组已重命名");
    RenderGroups();
    for (int i = 0; i < static_cast<int>(group_ids_.size()); ++i) {
        if (group_ids_[i] == group_id) {
            SelectGroupByIndex(i);
            break;
        }
    }
}

void AppWindow::CancelGroupRename() {
    if (!group_rename_active_ || group_rename_edit_ == nullptr) {
        return;
    }
    group_rename_active_ = false;
    ::SetFocus(m_hWnd);
    group_rename_group_id_.clear();
    group_rename_edit_->SetVisible(false);
}

void AppWindow::OpenSettingsDialog() {
    dialog_manager_.OpenSettingsDialog();
}

void AppWindow::CloseSettingsDialog() {
    dialog_manager_.CloseSettingsDialog();
}

void AppWindow::OpenItemDialog(bool edit_mode) {
    if (edit_mode) {
        const std::string group_id = !selected_item_group_id_.empty() ? selected_item_group_id_ : active_group_id_;
        if (group_id.empty() || selected_item_id_.empty()) {
            status_.Warn("请先选择条目");
            return;
        }
        dialog_manager_.OpenItemDialog(true, group_id, selected_item_id_);
    } else {
        if (active_group_id_.empty()) {
            status_.Warn("请先选择分组");
            return;
        }
        if (backend_.IsRecycleBinId(active_group_id_)) {
            status_.Warn("回收站内不能添加项目");
            return;
        }
        dialog_manager_.OpenItemDialog(false, active_group_id_, std::string());
    }
}

void AppWindow::CloseItemDialog() {
    dialog_manager_.CloseItemDialog();
}

void AppWindow::ApplyAppearance(const core::Settings* previous) {
    const auto& s = backend_.CurrentSettings();
    if (!previous || previous->close_minimize != s.close_minimize) {
        m_pm.FindControl(_T("closebtn"))->SetToolTip(s.close_minimize ? L"收至系统托盘" : L"退出启动器");
    }
    if (!previous || previous->window_title != s.window_title) {
        const auto title = launcher::util::Utf8ToWide(s.window_title);
        m_pm.FindControl(_T("main_window_title"))->SetText(title.c_str());
        ::SetWindowTextW(m_hWnd, title.c_str());
    }
    if (s.font_size != (previous ? previous->font_size : 14)) {
        appui::SetInterfaceFont(m_pm, s.font_size);
        for (auto* edit : {search_input_, group_rename_edit_}) edit->UpdateNativeWindowPosition();
    }
    if (!previous || previous->theme != s.theme) {
        const auto& colors = appui::Colors(s.theme);
        m_pm.FindControl(_T("top_bar"))->SetBkColor(colors.panel);
        m_pm.FindControl(_T("group_dialog_bar"))->SetBkColor(colors.panel);
        appui::StylePrimaryButton(static_cast<appui::ButtonUI*>(m_pm.FindControl(_T("group_dialog_ok"))), s.theme);
        group_panel_->SetBkColor(colors.panel);
        groups_list_->SetBkColor(colors.panel);
        groups_list_->GetListInfo()->SetSelectedItemBkColor(colors.group_selected);
        groups_list_->GetListInfo()->SetHotItemBkColor(colors.group_hot);
        items_list_->GetListInfo()->SetSelectedItemBkColor(colors.item_selected);
        items_list_->GetListInfo()->SetHotItemBkColor(colors.item_hot);
        appui::StyleScrollbars(groups_list_, colors.panel);
        search_bar_->SetBkColor(colors.group_selected);
        for (auto name : {_T("searchbtn"), _T("menubtn"), _T("closebtn")}) {
            auto* button = static_cast<appui::IconButtonUI*>(m_pm.FindControl(name));
            button->SetStateColors(0, s.theme ? colors.group_hot : 0xFFD0D0D0,
                                   s.theme ? colors.group_selected : 0xFFC4C4C4);
        }
    }
    if (s.opacity_percent != (previous ? previous->opacity_percent : 100)) {
        // Fully opaque windows should not pay the cost of layered composition.
        if (s.opacity_percent < 100) {
            m_pm.SetOpacity(static_cast<BYTE>(::MulDiv(s.opacity_percent, 255, 100)));
        } else {
            m_pm.SetOpacity(255);
            ::SetWindowLongW(m_hWnd, GWL_EXSTYLE, ::GetWindowLongW(m_hWnd, GWL_EXSTYLE) & ~WS_EX_LAYERED);
            appui::EnableWindowShadow(m_hWnd);
        }
    }
    m_pm.GetRoot()->NeedUpdate();
    m_pm.Invalidate();
}

void AppWindow::ApplySettings(const core::Settings& previous) {
    status_.SetEnabled(backend_.CurrentSettings().show_notifications);
    if (!secondary_ && !hotkey_registered_ && !backend_.CurrentSettings().hotkey.empty())
        RegisterConfiguredHotkey();
    SyncTray();
    if ((!secondary_ || previous.autorun != backend_.CurrentSettings().autorun) &&
        !ApplyAutorunRegistry(backend_.CurrentSettings().autorun))
        status_.Error("同步开机自启失败，请检查系统权限");

    auto_hide_ = backend_.CurrentSettings().auto_hide;

    const auto& next = backend_.CurrentSettings();
    // Locks can be enabled while a mouse capture is in progress.
    if (next.lock_order && (list_drag_prepared_ || list_dragging_)) {
        ResetListDragState();
        if (::GetCapture() == m_hWnd) ::ReleaseCapture();
    }
    if ((next.lock_size || previous.groups_on_right != next.groups_on_right) && splitter_dragging_) {
        splitter_dragging_ = false;
        splitter_pending_width_ = -1;
        if (::GetCapture() == m_hWnd) ::ReleaseCapture();
    }
    CancelGroupHover();
    if (previous.groups_on_right != next.groups_on_right) ApplyPanelSide();
    if (search_mode_ && (previous.command_mode != next.command_mode || previous.search_engine != next.search_engine))
        search_controller_.HandleInputChanged();
    ApplyAppearance(&previous);
    const bool restyle = previous.icon_size != next.icon_size || previous.list_density != next.list_density ||
                         previous.font_size != next.font_size || previous.theme != next.theme;
    const bool leave_bin = !next.show_recycle_bin && backend_.IsRecycleBinId(active_group_id_);
    if (restyle || previous.show_recycle_bin != next.show_recycle_bin) RenderGroups();
    if (leave_bin) {
        // Change the return group even during search, without discarding the search results.
        active_group_id_ = group_ids_.empty() ? std::string{} : group_ids_.front();
        if (!group_ids_.empty()) groups_list_->SelectItem(0, false);
        if (!search_mode_) items_list_->ScrollAfterLayout(0);
        ::PostMessageW(m_hWnd, launcher::constants::kRevealGroupMsg, 0, 0);
    }
    if (restyle || (leave_bin && !search_mode_)) {
        const auto selected_id = selected_item_id_;
        const auto selected_group = selected_item_group_id_;
        RenderItems();
        for (std::size_t i = 0; search_mode_ && i < item_ids_.size() && i < item_group_ids_.size(); ++i) {
            if (!selected_id.empty() && item_ids_[i] == selected_id && item_group_ids_[i] == selected_group) {
                if (items_list_) items_list_->SelectItem(static_cast<int>(i), false);
                selected_item_id_ = selected_id;
                selected_item_group_id_ = selected_group;
                break;
            }
        }
    }
    if (previous.main_window_width != next.main_window_width || previous.main_window_height != next.main_window_height) {
        if (::IsZoomed(m_hWnd)) ::ShowWindow(m_hWnd, SW_RESTORE);
        ApplyDefaultWindowSize(false);
        MarkUiStateDirty();
    }
    if (group_panel_ && preferred_panel_width_ != next.group_panel_width) {
        int panel_width = static_cast<int>(backend_.CurrentSettings().group_panel_width);
        panel_width = std::clamp(panel_width, launcher::constants::layout::kMinGroupPanelWidth,
                                 launcher::constants::layout::kMaxGroupPanelWidth);
        preferred_panel_width_ = panel_width;
        UpdateResponsiveLayout();
        MarkUiStateDirty();
    }
    m_pm.NeedUpdate();
}

bool AppWindow::ApplyAutorunRegistry(bool enabled) {
    // 开机自启 = HKCU Run 键注册表项；每次启动按设置同步（exe 挪位后自愈路径）。
    HKEY key = nullptr;
    const LSTATUS open_status = ::RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                          0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (open_status != ERROR_SUCCESS) {
        launcher::log::Warn("autorun: open Run key failed err=" + std::to_string(open_status));
        return false;
    }
    if (enabled) {
        wchar_t exe_path[MAX_PATH] = {};
        const DWORD path_len = ::GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        if (path_len == 0 || path_len == MAX_PATH) {
            launcher::log::Warn("autorun: GetModuleFileName failed err=" + std::to_string(::GetLastError()));
            ::RegCloseKey(key);
            return false;
        }
        const std::wstring value = L"\"" + std::wstring(exe_path, path_len) + L"\"";
        const LSTATUS status = ::RegSetValueExW(key, L"mlaunch", 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                                                 static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        if (status != ERROR_SUCCESS) {
            launcher::log::Warn("autorun: RegSetValueEx failed err=" + std::to_string(status));
            ::RegCloseKey(key);
            return false;
        }
    } else {
        // 关闭/默认态都删除，顺带清掉历史遗留项。
        const LSTATUS status = ::RegDeleteValueW(key, L"mlaunch");
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
            launcher::log::Warn("autorun: RegDeleteValue failed err=" + std::to_string(status));
            ::RegCloseKey(key);
            return false;
        }
    }
    ::RegCloseKey(key);
    return true;
}

LRESULT AppWindow::OnNcHitTest(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    const LRESULT hit = WindowImplBase::OnNcHitTest(uMsg, wParam, lParam, bHandled);
    if (!bHandled || !backend_.CurrentSettings().lock_size) return hit;
    switch (hit) {
    case HTLEFT:
    case HTRIGHT:
    case HTTOP:
    case HTTOPLEFT:
    case HTTOPRIGHT:
    case HTBOTTOM:
    case HTBOTTOMLEFT:
    case HTBOTTOMRIGHT:
        return HTCLIENT;
    default:
        return hit;
    }
}

bool AppWindow::ShouldStartHidden() const {
    return !secondary_ && backend_.CurrentSettings().start_hidden && (hotkey_registered_ || tray_.IsAvailable());
}

void AppWindow::ApplyDefaultWindowSize(bool center) {
    int width = static_cast<int>(backend_.CurrentSettings().main_window_width);
    int height = static_cast<int>(backend_.CurrentSettings().main_window_height);
    const auto work = appui::MonitorInfo(::MonitorFromWindow(m_hWnd, MONITOR_DEFAULTTONEAREST)).rcWork;
    const int dpi = appui::QueryWindowDpi(m_hWnd);
    using namespace launcher::constants::layout;
    RECT current{};
    ::GetWindowRect(m_hWnd, &current);
    const auto rc = appui::FitWindow(work, current.left, current.top,
        ::MulDiv(std::clamp(width, kMinWindowWidth, kMaxWindowWidth), dpi, 96),
        ::MulDiv(std::clamp(height, kMinWindowHeight, kMaxWindowHeight), dpi, 96), center);
    ::SetWindowPos(m_hWnd, nullptr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
}

std::string AppWindow::IconSourceForItem(const core::LaunchItem& item) const {
    const std::string& raw = item.icon_location.empty() ? item.target_path : item.icon_location;
    static const auto app_dir = core::portable_path::ExecutableDirectory();
    // A comma is legal in a file name. Only strip a numeric icon resource suffix.
    auto comma = raw.rfind(',');
    if (comma != std::string::npos) {
        auto start = comma + 1;
        if (start < raw.size() && raw[start] == '-') ++start;
        if (start == raw.size() || raw.find_first_not_of("0123456789", start) != std::string::npos)
            comma = std::string::npos;
    }
    return core::portable_path::Expand(raw.substr(0, comma), app_dir);
}

std::string AppWindow::GenerateNewGroupName() const {
    int index = 1;
    while (true) {
        const std::string candidate = (index == 1) ? "新建分组" : ("新建分组 " + std::to_string(index));
        bool exists = false;
        for (const auto& group : backend_.Data().groups) {
            if (group.name == candidate) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            return candidate;
        }
        ++index;
    }
}

const core::Group* AppWindow::FindActiveGroup() const {
    for (const auto& group : backend_.Data().groups) {
        if (group.id == active_group_id_) {
            return &group;
        }
    }
    return nullptr;
}

const core::LaunchItem* AppWindow::FindSelectedItem() const {
    const std::string group_id = !selected_item_group_id_.empty() ? selected_item_group_id_ : active_group_id_;
    const core::Group* group = nullptr;
    for (const auto& candidate : backend_.Data().groups) {
        if (candidate.id == group_id) {
            group = &candidate;
            break;
        }
    }
    if (group == nullptr) {
        return nullptr;
    }
    for (const auto& item : group->items) {
        if (item.id == selected_item_id_) {
            return &item;
        }
    }
    return nullptr;
}

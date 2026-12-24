#include "app_window.h"

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "constants.h"
#include "dpi_helper.h"
#include "window_layout.h"
#include "utils/string_util.h"

using namespace DuiLib;

namespace {

constexpr int kListDragStartThreshold = 4;

} // namespace

// Called by TranslateAccelerator before its existing handlers. S_OK is returned
// by the caller only when this method returns true.
bool AppWindow::HandleLauncherKey(MSG* msg) {
    if (msg == nullptr || (msg->message != WM_KEYDOWN && msg->message != WM_CHAR) || msg->hwnd == nullptr ||
        (msg->hwnd != m_hWnd && !::IsChild(m_hWnd, msg->hwnd)) ||
        ::GetActiveWindow() != m_hWnd || msg->hwnd != ::GetFocus()) {
        return false;
    }
    const bool main_focus = msg->hwnd == m_hWnd;
    const bool group_dialog_visible = group_dialog_ != nullptr && group_dialog_->IsVisible();
    if (msg->message == WM_KEYDOWN && msg->wParam == VK_ESCAPE) {
        if (group_dialog_visible) {
            CloseGroupDialog();
            return true;
        }
        if (group_rename_active_) {
            CancelGroupRename();
            return true;
        }
        if (search_mode_ && (main_focus || m_pm.GetFocus() == search_input_)) {
            search_controller_.ToggleSearchMode();
            ::SetFocus(m_hWnd);
            return true;
        }
        if (main_focus && !search_mode_) {
            HideOrMinimize();
            return true;
        }
        return false;
    }
    if (!main_focus || group_dialog_visible || group_rename_active_) return false;

    if (msg->message == WM_KEYDOWN && msg->wParam == VK_TAB && !search_mode_ &&
        !(::GetKeyState(VK_MENU) & 0x8000) && !(::GetKeyState(VK_SHIFT) & 0x8000)) {
        if (!group_ids_.empty()) {
            const auto it = std::find(group_ids_.begin(), group_ids_.end(), active_group_id_);
            const int count = static_cast<int>(group_ids_.size());
            const int current = it == group_ids_.end() ? -1 : static_cast<int>(it - group_ids_.begin());
            const bool previous = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const int next = current < 0 ? (previous ? count - 1 : 0)
                                         : (current + (previous ? count - 1 : 1)) % count;
            SelectGroupByIndex(next);
        }
        return true;
    }

    if (search_input_ == nullptr ||
        (::GetKeyState(VK_CONTROL) & 0x8000) || (::GetKeyState(VK_MENU) & 0x8000)) return false;

    // Start IME composition on the real EDIT, before the IME processes the key.
    // Ordinary printable input arrives as WM_CHAR, preserving the keyboard layout.
    const bool ime_key = msg->message == WM_KEYDOWN && msg->wParam == VK_PROCESSKEY;
    const bool printable = msg->message == WM_CHAR && msg->wParam >= 0x20 && msg->wParam != 0x7f;
    if (!ime_key && !printable) return false;
    if (!search_mode_) search_controller_.ToggleSearchMode();
    // UpdateSearchUi posts a focus request; consume it before focusing now so it
    // cannot later reset the selection during an active IME composition.
    MSG pending{};
    while (::PeekMessage(&pending, m_hWnd, launcher::constants::kFocusSearchMsg,
                         launcher::constants::kFocusSearchMsg, PM_REMOVE)) {}
    ::SendMessage(m_hWnd, launcher::constants::kFocusSearchMsg, 0, 0);
    const HWND edit = ::GetFocus();
    if (edit != nullptr && edit != m_hWnd && ::IsChild(m_hWnd, edit)) {
        if (printable) {
            ::SendMessageW(edit, WM_CHAR, msg->wParam, msg->lParam);
            return true;
        }
        msg->hwnd = edit;
    }
    return false;
}

int AppWindow::HitTestListIndex(CListUI* list, const POINT& client_point) const {
    if (list == nullptr) {
        return -1;
    }
    if (auto* bar = list->GetVerticalScrollBar(); bar && bar->IsVisible()) {
        const RECT thumb_area = bar->GetPos();
        if (::PtInRect(&thumb_area, client_point)) return -1;
    }
    const RECT list_rect = list->GetPos();
    if (!PtInRect(&list_rect, client_point)) {
        return -1;
    }

    for (int i = 0; i < list->GetCount(); ++i) {
        CControlUI* item = list->GetItemAt(i);
        if (item == nullptr || !item->IsVisible()) {
            continue;
        }
        const RECT row_rect = item->GetPos();
        if (PtInRect(&row_rect, client_point)) {
            return i;
        }
    }
    return -1;
}

void AppWindow::ResetListDragState() {
    if (list_drag_polling_) {
        ::KillTimer(m_hWnd, launcher::constants::timer::kListDragPoll);
        list_drag_polling_ = false;
    }
    drag_list_kind_ = DragListKind::None;
    list_drag_prepared_ = false;
    list_dragging_ = false;
    list_drag_from_index_ = -1;
    list_drag_hover_index_ = -1;
    list_drag_down_point_.x = 0;
    list_drag_down_point_.y = 0;
}

bool AppWindow::CommitListDragReorder() {
    if (backend_.CurrentSettings().lock_order) return false;
    if (list_drag_from_index_ < 0 || list_drag_hover_index_ < 0 || list_drag_from_index_ == list_drag_hover_index_) {
        return false;
    }

    std::string error;
    if (drag_list_kind_ == DragListKind::Groups) {
        if (list_drag_from_index_ >= static_cast<int>(group_ids_.size()) || list_drag_hover_index_ >= static_cast<int>(group_ids_.size())) {
            return false;
        }

        const std::string dragged_group_id = group_ids_[list_drag_from_index_];
        const std::string hover_group_id = group_ids_[list_drag_hover_index_];
        if (backend_.IsRecycleBinId(dragged_group_id) || backend_.IsRecycleBinId(hover_group_id)) {
            status_.Warn("回收站位置固定，不可拖动");
            return false;
        }

        if (!backend_.ReorderGroup(dragged_group_id, list_drag_hover_index_, &error)) {
            status_.Error("分组排序失败：" + error);
            return false;
        }

        RenderGroups();
        SelectGroupByIndex(list_drag_hover_index_);
        m_pm.NeedUpdate();
        status_.Info("分组已调整顺序");
        return true;
    }

    if (drag_list_kind_ == DragListKind::Items) {
        if (search_mode_) {
            status_.Warn("搜索模式下不可调整条目顺序");
            return false;
        }
        if (list_drag_from_index_ >= static_cast<int>(item_ids_.size()) || list_drag_hover_index_ >= static_cast<int>(item_ids_.size())) {
            return false;
        }
        if (active_group_id_.empty()) {
            return false;
        }

        const std::string dragged_item_id = item_ids_[list_drag_from_index_];
        if (!backend_.ReorderItemInGroup(active_group_id_, dragged_item_id, list_drag_hover_index_, &error)) {
            status_.Error("条目排序失败：" + error);
            return false;
        }

        RenderItems();
        m_pm.NeedUpdate();
        if (items_list_ != nullptr) {
            items_list_->SelectItem(list_drag_hover_index_, false);
        }
        if (list_drag_hover_index_ >= 0 && list_drag_hover_index_ < static_cast<int>(item_ids_.size())) {
            selected_item_id_ = item_ids_[list_drag_hover_index_];
            if (list_drag_hover_index_ < static_cast<int>(item_group_ids_.size())) {
                selected_item_group_id_ = item_group_ids_[list_drag_hover_index_];
            }
        }
        status_.Info("条目已调整顺序");
        return true;
    }

    return false;
}

void AppWindow::HandleFileDrop(HDROP drop_handle) {
    const UINT count = DragQueryFileW(drop_handle, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::string> files;
    files.reserve(count);
    for (UINT index = 0; index < count; ++index) {
        const UINT len = DragQueryFileW(drop_handle, index, nullptr, 0);
        std::wstring path(len + 1, L'\0');
        DragQueryFileW(drop_handle, index, path.data(), len + 1);
        path.resize(len);
        files.push_back(launcher::util::WideToUtf8(path));
    }
    DragFinish(drop_handle);

    if (active_group_id_.empty() && !group_ids_.empty()) {
        active_group_id_ = group_ids_.front();
    }

    if (backend_.IsRecycleBinId(active_group_id_)) {
        status_.Warn("不能拖入回收站");
        return;
    }

    std::string error;
    const auto created = backend_.CreateItemsFromDroppedPaths(active_group_id_, files, &error);
    if (!error.empty()) {
        status_.Error("拖入导入失败：" + error);
    } else if (created > 0) {
        RenderItems();
        status_.Info("已导入条目：" + std::to_string(created));
    } else {
        status_.Warn("没有有效的拖入条目");
    }
}

LRESULT AppWindow::HandleCustomMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    auto normalize_point = [&](int x, int y) {
        POINT pt{x, y};
        RECT client{};
        ::GetClientRect(m_hWnd, &client);
        if (!PtInRect(&client, pt)) {
            POINT screen_pt{x, y};
            ::ScreenToClient(m_hWnd, &screen_pt);
            if (PtInRect(&client, screen_pt)) {
                pt = screen_pt;
            }
        }
        return pt;
    };

    if (uMsg == WM_DWMCOMPOSITIONCHANGED) appui::EnableWindowShadow(m_hWnd);
    if (uMsg == WM_SHOWWINDOW && wParam) first_show_pending_ = false;
    if (HandleTrayMessage(uMsg, wParam, lParam)) {
        bHandled = TRUE;
        return 0;
    }

    // A lock can also be changed by the menu while a drag is active.
    if (backend_.CurrentSettings().lock_order && (list_drag_prepared_ || list_dragging_)) {
        ResetListDragState();
        if (::GetCapture() == m_hWnd) ::ReleaseCapture();
    }
    if (backend_.CurrentSettings().lock_size && splitter_dragging_) {
        splitter_dragging_ = false;
        splitter_pending_width_ = -1;
        if (::GetCapture() == m_hWnd) ::ReleaseCapture();
    }

    if (uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE && auto_hide_ && !tray_.AutoHidePaused()
        && (hotkey_registered_ || tray_.IsAvailable())
        && ::IsWindowVisible(m_hWnd) && !::IsIconic(m_hWnd)) {
        // 失焦自动隐藏：新激活窗口属于本线程（设置/编辑弹窗、确认框、
        // 原生菜单、文件对话框）时不隐藏，否则交给热键或托盘唤回。
        const HWND activating = reinterpret_cast<HWND>(lParam);
        const DWORD activating_tid = activating != nullptr ? ::GetWindowThreadProcessId(activating, nullptr) : 0;
        if (activating_tid != ::GetCurrentThreadId()) {
            HideOrMinimize();
        }
    }

    if (uMsg == WM_HOTKEY && wParam == launcher::constants::kAppHotkeyId) {
        ToggleMainWindowVisibility();
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == launcher::constants::kFocusSearchMsg) {
        // 布局完成后再聚焦搜索输入框（见 kFocusSearchMsg 注释）。
        // PostMessage 排在 WM_PAINT 之前被处理（WM_PAINT 优先级最低），
        // 到这里 rect 可能仍是 0,0,0,0——先 UpdateWindow 同步走一次
        // OnPaint 全量重排（root 已被 NeedUpdate 标记），再创建原生 EDIT。
        ::UpdateWindow(m_hWnd);
        if (search_mode_ && search_input_ != nullptr) {
            search_input_->SetFocus();
            const int text_len = search_input_->GetText().GetLength();
            search_input_->SetSel(text_len, text_len);
        }
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == launcher::constants::kFocusGroupDialogMsg) {
        // 分组对话框输入框延迟聚焦：先 UpdateWindow 让对话框 rect 算出来
        //（float 控件靠重排定位），再创建原生 EDIT，见 kFocusGroupDialogMsg 注释。
        ::UpdateWindow(m_hWnd);
        if (group_dialog_ != nullptr && group_dialog_->IsVisible() && group_dialog_input_ != nullptr) {
            group_dialog_input_->SetFocus();
            const int text_len = group_dialog_input_->GetText().GetLength();
            group_dialog_input_->SetSel(text_len, text_len);
        }
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == launcher::constants::kFocusGroupRenameMsg) {
        // 分组原地重命名编辑框延迟聚焦：等行 rect 摆好后再创建原生 EDIT。
        ::UpdateWindow(m_hWnd);
        if (group_rename_active_ && group_rename_edit_ != nullptr) {
            group_rename_edit_->SetFocus();
            // 兼容未实现 SetSel 的旧版 DuiLib，直接发送 EM_SETSEL，
            // 直接输入即覆盖（对齐常规重命名交互）。
            const HWND focused = ::GetFocus();
            if (focused != nullptr) {
                ::SendMessageW(focused, EM_SETSEL, 0, -1);
            }
        }
        bHandled = TRUE;
        return 0;
    }

    // WinImplBase 在这里分派窗口消息；MessageHandler 是可选的消息过滤器，不是窗口过程。
    if (uMsg == WM_DPICHANGED && lParam && LOWORD(wParam)) {
        if (!restoring_) {
            const RECT suggested = *reinterpret_cast<const RECT*>(lParam);
            const auto work = appui::MonitorInfo(::MonitorFromRect(&suggested, MONITOR_DEFAULTTONEAREST)).rcWork;
            appui::SetPaintManagerDpi(m_pm, LOWORD(wParam));
            const auto r = ::IsZoomed(m_hWnd) ? work : appui::FitWindow(work, suggested.left, suggested.top,
                suggested.right - suggested.left, suggested.bottom - suggested.top);
            ::SetWindowPos(m_hWnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                           SWP_NOZORDER | SWP_NOACTIVATE);
            UpdateResponsiveLayout();
        }
        bHandled = TRUE;
        return 0;
    }
    if (uMsg == WM_DISPLAYCHANGE || (uMsg == WM_SETTINGCHANGE && wParam == SPI_SETWORKAREA)) {
        FitToWorkArea();
    }

    // 分隔条是透明窄条，悬停时给出左右调整光标作为可拖拽的提示。
    if (uMsg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT
        && !backend_.CurrentSettings().lock_size && !search_mode_ && panel_splitter_ != nullptr) {
        const DWORD cursor_pos = ::GetMessagePos();
        POINT pt{static_cast<short>(LOWORD(cursor_pos)), static_cast<short>(HIWORD(cursor_pos))};
        ::ScreenToClient(m_hWnd, &pt);
        RECT rc = panel_splitter_->GetPos();
        auto* group_bar = groups_list_ ? groups_list_->GetVerticalScrollBar() : nullptr;
        if (!group_bar || !group_bar->IsVisible()) rc.left -= m_pm.GetDPIObj()->ScaleInt(3);
        rc.right += m_pm.GetDPIObj()->ScaleInt(3);
        if (::PtInRect(&rc, pt)) {
            ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEWE));
            bHandled = TRUE;
            return TRUE;
        }
    }

    if (uMsg == WM_LBUTTONDOWN) {
        const int x = static_cast<short>(LOWORD(lParam));
        const int y = static_cast<short>(HIWORD(lParam));
        const POINT pt = normalize_point(x, y);

        // 先初始化拖拽状态，再根据鼠标命中区域决定是否进入列表拖拽准备态。
        ResetListDragState();
        // 顺序锁定时禁用列表拖拽重排（分组/条目）。
        if (!backend_.CurrentSettings().lock_order && !search_mode_) {
            const int group_index = HitTestListIndex(groups_list_, pt);
            if (group_index >= 0) {
                drag_list_kind_ = DragListKind::Groups;
                list_drag_prepared_ = true;
                list_drag_down_point_ = pt;
                list_drag_from_index_ = group_index;
                list_drag_hover_index_ = group_index;
                SetCapture(m_hWnd);
                ::SetTimer(m_hWnd, launcher::constants::timer::kListDragPoll, 16, nullptr);
                list_drag_polling_ = true;
            } else {
                const int item_index = HitTestListIndex(items_list_, pt);
                if (item_index >= 0) {
                    drag_list_kind_ = DragListKind::Items;
                    list_drag_prepared_ = true;
                    list_drag_down_point_ = pt;
                    list_drag_from_index_ = item_index;
                    list_drag_hover_index_ = item_index;
                    SetCapture(m_hWnd);
                    ::SetTimer(m_hWnd, launcher::constants::timer::kListDragPoll, 16, nullptr);
                    list_drag_polling_ = true;
                }
            }
        }

        // 优先命中分隔条，避免与列表拖拽冲突；尺寸锁定时禁用分隔条拖动。
        if (!backend_.CurrentSettings().lock_size && !search_mode_ && panel_splitter_ != nullptr && group_panel_ != nullptr) {
            RECT rc = panel_splitter_->GetPos();
            auto* group_bar = groups_list_ ? groups_list_->GetVerticalScrollBar() : nullptr;
            if (!group_bar || !group_bar->IsVisible()) rc.left -= m_pm.GetDPIObj()->ScaleInt(3);
            rc.right += m_pm.GetDPIObj()->ScaleInt(3);
            if (PtInRect(&rc, pt)) {
                ResetListDragState();
                splitter_dragging_ = true;
                splitter_drag_start_x_ = x;
                // GetFixedWidth 是缩放后的物理值，反算回逻辑值再参与拖拽运算，
                // SetFixedWidth 存逻辑值，直接混用会在非 100% 缩放下翻倍。
                splitter_start_width_ = m_pm.GetDPIObj()->ScaleIntBack(group_panel_->GetFixedWidth());
                splitter_pending_width_ = splitter_start_width_;
                splitter_last_update_tick_ = ::GetTickCount();
                SetCapture(m_hWnd);
                bHandled = TRUE;
                return 0;
            }
        }
    }

    if (uMsg == WM_MOUSEMOVE && list_drag_prepared_ && !list_dragging_) {
        const int x = static_cast<short>(LOWORD(lParam));
        const int y = static_cast<short>(HIWORD(lParam));
        const POINT pt = normalize_point(x, y);
        const int dx = std::abs(pt.x - list_drag_down_point_.x);
        const int dy = std::abs(pt.y - list_drag_down_point_.y);
        if ((wParam & MK_LBUTTON) == 0) {
            ResetListDragState();
            if (::GetCapture() == m_hWnd) ::ReleaseCapture();
            bHandled = TRUE;
            return 0;
        }
        if ((std::max)(dx, dy) >= m_pm.GetDPIObj()->ScaleInt(kListDragStartThreshold)) {
            list_dragging_ = true;
        }
    }

    if (uMsg == WM_MOUSEMOVE && list_dragging_) {
        const POINT pt = normalize_point(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        CListUI* target_list = nullptr;
        if (drag_list_kind_ == DragListKind::Groups) {
            target_list = groups_list_;
        } else if (drag_list_kind_ == DragListKind::Items) {
            target_list = items_list_;
        }

        const int hover_index = HitTestListIndex(target_list, pt);
        if (hover_index >= 0 && hover_index != list_drag_hover_index_) {
            list_drag_hover_index_ = hover_index;
            if (target_list != nullptr) {
                target_list->SelectItem(hover_index, false);
            }
        }
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_MOUSEMOVE && splitter_dragging_ && group_panel_ != nullptr) {
        const int x = static_cast<short>(LOWORD(lParam));
        auto* dpi = m_pm.GetDPIObj();
        int next_width = splitter_start_width_ + dpi->ScaleIntBack(x - splitter_drag_start_x_);

        RECT client{};
        ::GetClientRect(m_hWnd, &client);
        const int total_width = dpi->ScaleIntBack(client.right - client.left);
        next_width = appui::PanelWidth(next_width, total_width);

        if (splitter_pending_width_ != next_width) {
            splitter_pending_width_ = next_width;
        }

        // 宽度更新做节流，减少高频拖动导致的重绘压力。
        const DWORD now = ::GetTickCount();
        const bool time_ready = (now - splitter_last_update_tick_) >= 12;
        const int current_width = m_pm.GetDPIObj()->ScaleIntBack(group_panel_->GetFixedWidth());
        const bool delta_large = std::abs(current_width - splitter_pending_width_) >= 3;
        if ((time_ready || delta_large) && current_width != splitter_pending_width_) {
            preferred_panel_width_ = splitter_pending_width_;
            UpdateResponsiveLayout();
            splitter_last_update_tick_ = now;
        }
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_LBUTTONUP && splitter_dragging_) {
        splitter_dragging_ = false;
        ReleaseCapture();
        if (group_panel_ != nullptr && splitter_pending_width_ >= 0
            && m_pm.GetDPIObj()->ScaleIntBack(group_panel_->GetFixedWidth()) != splitter_pending_width_) {
            preferred_panel_width_ = splitter_pending_width_;
            UpdateResponsiveLayout();
        }
        MarkUiStateDirty();
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_LBUTTONUP && list_dragging_) {
        // ReleaseCapture synchronously sends WM_CAPTURECHANGED: clear the drag first.
        CommitListDragReorder();
        ResetListDragState();
        if (::GetCapture() == m_hWnd) ::ReleaseCapture();
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_LBUTTONUP && list_drag_prepared_) {
        ResetListDragState();
        if (::GetCapture() == m_hWnd) ::ReleaseCapture();
    }

    if (uMsg == WM_CAPTURECHANGED && splitter_dragging_) {
        splitter_dragging_ = false;
        if (group_panel_ != nullptr && splitter_pending_width_ >= 0
            && m_pm.GetDPIObj()->ScaleIntBack(group_panel_->GetFixedWidth()) != splitter_pending_width_) {
            preferred_panel_width_ = splitter_pending_width_;
            UpdateResponsiveLayout();
        }
        MarkUiStateDirty();
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_CAPTURECHANGED && (list_dragging_ || list_drag_prepared_)) {
        const bool left_down = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (!left_down) {
            if (list_dragging_) {
                CommitListDragReorder();
            }
            ResetListDragState();
            bHandled = TRUE;
            return 0;
        }
    }

    // 拖动期间沿用 DuiLib 的双缓冲绘制。仅移动不重排，缩放由 OnSize 处理。
    if (uMsg == WM_MOVE && !restoring_ && !::IsIconic(m_hWnd)) MarkUiStateDirty();

    if (uMsg == WM_TIMER && wParam == launcher::constants::timer::kStatusToast) {
        status_.Hide();
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == launcher::constants::timer::kUiStateSave) {
        ::KillTimer(m_hWnd, launcher::constants::timer::kUiStateSave);
        ui_state_timer_active_ = false;
        FlushUiStateIfDirty();
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == launcher::constants::timer::kListDragPoll) {
        if (!(list_drag_prepared_ || list_dragging_)) {
            ::KillTimer(m_hWnd, launcher::constants::timer::kListDragPoll);
            list_drag_polling_ = false;
            bHandled = TRUE;
            return 0;
        }

        POINT pt_screen{};
        ::GetCursorPos(&pt_screen);
        POINT pt = pt_screen;
        ::ScreenToClient(m_hWnd, &pt);

        const bool left_down = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (!left_down) {
            if (list_dragging_) {
                CommitListDragReorder();
            }
            ResetListDragState();
            if (::GetCapture() == m_hWnd) ::ReleaseCapture();
            bHandled = TRUE;
            return 0;
        }

        if (list_drag_prepared_ && !list_dragging_) {
            const int dx = std::abs(pt.x - list_drag_down_point_.x);
            const int dy = std::abs(pt.y - list_drag_down_point_.y);
            if ((std::max)(dx, dy) >= m_pm.GetDPIObj()->ScaleInt(kListDragStartThreshold)) {
                list_dragging_ = true;
            }
        }

        if (list_dragging_) {
            CListUI* target_list = nullptr;
            if (drag_list_kind_ == DragListKind::Groups) {
                target_list = groups_list_;
            } else if (drag_list_kind_ == DragListKind::Items) {
                target_list = items_list_;
            }

            const int hover_index = HitTestListIndex(target_list, pt);
            if (hover_index >= 0 && hover_index != list_drag_hover_index_) {
                list_drag_hover_index_ = hover_index;
                if (target_list != nullptr) {
                    target_list->SelectItem(hover_index, false);
                }
            }
        }

        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_LBUTTONDBLCLK && !search_mode_ && !group_rename_active_ &&
        (group_dialog_ == nullptr || !group_dialog_->IsVisible()) && groups_list_ != nullptr) {
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT viewport = groups_list_->GetPos();
        if (auto* bar = groups_list_->GetVerticalScrollBar(); bar && bar->IsVisible())
            viewport.right -= bar->GetFixedWidth();
        if (auto* bar = groups_list_->GetHorizontalScrollBar(); bar && bar->IsVisible())
            viewport.bottom -= bar->GetFixedHeight();
        if (::PtInRect(&viewport, point)) {
            const int index = HitTestListIndex(groups_list_, point);
            if (index >= 0 && index < static_cast<int>(group_ids_.size())) {
                StartGroupRename(group_ids_[index]);
            } else if (index < 0) {
                OpenGroupDialog(false, std::string());
            } else {
                return 0;
            }
            bHandled = TRUE;
            return 0;
        }
    }

    if (uMsg == WM_CONTEXTMENU) {
        POINT screen_point{};
        if (lParam == static_cast<LPARAM>(-1)) {
            GetCursorPos(&screen_point);
        } else {
            screen_point.x = GET_X_LPARAM(lParam);
            screen_point.y = GET_Y_LPARAM(lParam);
        }
        POINT client_point = screen_point;
        ScreenToClient(m_hWnd, &client_point);

        const bool over_group = !search_mode_ && SelectListRowFromPoint(groups_list_, group_ids_, client_point, &active_group_id_);
        if (over_group) {
            RenderItems();
            ShowGroupContextMenu(screen_point);
            bHandled = TRUE;
            return 0;
        }

        if (search_mode_) {
            // 非结果行（标题、提示、命令、空白）不应操作上一个选中项目。
            const int index = HitTestListIndex(items_list_, client_point);
            if (index >= 0 && index < static_cast<int>(item_group_ids_.size()) && !item_group_ids_[index].empty()) {
                SelectItemByIndex(index);
                ShowItemContextMenu(screen_point);
            } else {
                ShowMainContextMenu(screen_point);
            }
            bHandled = TRUE;
            return 0;
        }

        const bool over_item = SelectListRowFromPoint(items_list_, item_ids_, client_point, &selected_item_id_);
        if (over_item) {
            const int index = items_list_ != nullptr ? items_list_->GetCurSel() : -1;
            if (index >= 0 && index < static_cast<int>(item_group_ids_.size())) {
                selected_item_group_id_ = item_group_ids_[index];
            }
            ShowItemContextMenu(screen_point);
            bHandled = TRUE;
            return 0;
        }

        // 非列表区域（标题栏/空白处）：打开主菜单。
        ShowMainContextMenu(screen_point);
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_KEYDOWN) {
        if (wParam == VK_APPS ||
            (wParam == 'M' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0)) {
            // 键盘菜单入口：与右键同一条路由（光标处命中分组/条目/主菜单）。
            // 部分 DuiLib fork 会吞掉 Shift+F10 的 DefWindowProc 转换，这里主动补发。
            ::PostMessage(m_hWnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(m_hWnd), static_cast<LPARAM>(-1));
            bHandled = TRUE;
            return 0;
        }
        if (group_dialog_ != nullptr && group_dialog_->IsVisible()) {
            if (wParam == VK_RETURN) {
                ConfirmGroupDialog();
                bHandled = TRUE;
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                CloseGroupDialog();
                bHandled = TRUE;
                return 0;
            }
        }
        if (wParam == VK_RETURN) {
            LaunchSelectedItem();
            bHandled = TRUE;
            return 0;
        }
        if (wParam == 'Z' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            UndoLastDelete();
            bHandled = TRUE;
            return 0;
        }
        if (wParam == VK_DELETE) {
            DeleteSelectedItem();
            bHandled = TRUE;
            return 0;
        }
        if (wParam == VK_ESCAPE && search_mode_) {
            search_controller_.ToggleSearchMode();
            bHandled = TRUE;
            return 0;
        }
        // 主窗自身持焦时的搜索导航（EDIT 持焦路径走 TranslateAccelerator 拦截）。
        if (search_mode_ && (wParam == VK_UP || wParam == VK_DOWN)) {
            search_controller_.MoveSearchSelection(wParam == VK_UP ? -1 : 1);
            bHandled = TRUE;
            return 0;
        }
    }

    if (uMsg == WM_DROPFILES) {
        HandleFileDrop(reinterpret_cast<HDROP>(wParam));
        bHandled = TRUE;
        return 0;
    }

    bHandled = FALSE;
    return 0;
}

LRESULT AppWindow::OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    auto_hide_ = false;
    RemoveTray();
    m_pm.RemoveTranslateAccelerator(this);
    if (splitter_dragging_) {
        splitter_dragging_ = false;
        ReleaseCapture();
    }
    if (hotkey_registered_) {
        ::UnregisterHotKey(m_hWnd, launcher::constants::kAppHotkeyId);
        hotkey_registered_ = false;
    }
    if (ui_state_timer_active_) {
        ::KillTimer(m_hWnd, launcher::constants::timer::kUiStateSave);
        ui_state_timer_active_ = false;
    }
    ::KillTimer(m_hWnd, launcher::constants::timer::kStatusToast);
    CloseSettingsDialog();
    CloseItemDialog();
    SaveUiState();
    PostQuitMessage(0);
    bHandled = FALSE;
    return 0;
}

#include "app_window.h"

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "constants.h"
#include "auto_hide.h"
#include "dpi_helper.h"
#include "window_layout.h"
#include "utils/string_util.h"

using namespace DuiLib;

namespace {

constexpr int kListDragStartThreshold = 4;
constexpr UINT_PTR kGroupHoverTimer = 0x4E56;
constexpr UINT_PTR kFocusLossTimer = 0x4E57;
constexpr UINT kFocusLossDelayMs = 180;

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
        if (list_drag_prepared_) {
            discard_drag_release_ = true;
            FinishListDrag(-1);
            return true;
        }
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
    const HWND edit = search_input_->GetNativeEditWindow();
    if (edit != nullptr && ::GetFocus() == edit) {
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
    drag_list_kind_ = DragListKind::None;
    list_drag_prepared_ = false;
    list_dragging_ = false;
    list_drag_from_index_ = -1;
    list_drag_hover_index_ = -1;
    list_drag_down_point_.x = 0;
    list_drag_down_point_.y = 0;
}

bool AppWindow::ConfirmReorder(const std::wstring& prompt) const {
    if (backend_.CurrentSettings().lock_order) return false;
    return !backend_.CurrentSettings().confirm_reorder ||
        ::MessageBoxW(m_hWnd, prompt.c_str(), L"确认调整顺序",
                      MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES;
}

void AppWindow::FinishListDrag(int target) {
    const bool groups = drag_list_kind_ == DragListKind::Groups;
    const int from = list_drag_from_index_;
    // ReleaseCapture and the modal dialog both dispatch messages synchronously.
    // End the gesture before either can cause a second commit.
    ResetListDragState();
    if (::GetCapture() == m_hWnd) ::ReleaseCapture();

    auto* list = groups ? groups_list_ : items_list_;
    const auto& ids = groups ? group_ids_ : item_ids_;
    const auto& previous = groups ? active_group_id_ : selected_item_id_;
    const auto old = std::find(ids.begin(), ids.end(), previous);
    if (list) list->SelectItem(old == ids.end() ? -1 : static_cast<int>(old - ids.begin()), false);
    const int count = static_cast<int>(ids.size());
    if (search_mode_ || from < 0 || from >= count || target < 0 || target >= count || from == target) return;
    const auto id = ids[from];
    const auto group_id = active_group_id_;
    std::wstring label;
    if (groups) {
        if (backend_.IsRecycleBinId(id) || backend_.IsRecycleBinId(ids[target])) return;
        const auto& all = backend_.Data().groups;
        const auto it = std::find_if(all.begin(), all.end(), [&](const auto& group) { return group.id == id; });
        if (it == all.end()) return;
        label = L"分组「" + launcher::util::Utf8ToWide(it->name) + L"」";
    } else {
        const auto* group = FindActiveGroup();
        if (!group || group->hidden || from >= static_cast<int>(group->items.size())) return;
        const auto& item = group->items[from];
        if (item.id != id) return;
        label = item.name.empty() ? L"空白项" : L"条目「" + launcher::util::Utf8ToWide(item.name) + L"」";
    }
    if (!ConfirmReorder(L"将" + label + L"从第 " + std::to_wstring(from + 1) + L" 位移到第 " +
                        std::to_wstring(target + 1) + L" 位吗？")) return;
    std::string error;
    if (groups) {
        if (!backend_.ReorderGroup(id, target, &error)) {
            status_.Error("分组排序失败：" + error);
            return;
        }
        RenderGroups();
        SelectGroupByIndex(target);
        status_.Info("分组已调整顺序");
    } else {
        if (!backend_.ReorderItemInGroup(group_id, id, target, &error)) {
            status_.Error("条目排序失败：" + error);
            return;
        }
        RenderItems();
        SelectItemByIndex(target);
        status_.Info("条目已调整顺序");
    }
    m_pm.NeedUpdate();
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

void AppWindow::ApplyPanelSide() {
    auto* body = static_cast<CHorizontalLayoutUI*>(m_pm.FindControl(_T("body_layout")));
    if (!body || !group_panel_ || !panel_splitter_) return;
    const bool right = backend_.CurrentSettings().groups_on_right;
    if (body->GetItemIndex(group_panel_) == (right ? 2 : 0)) return;
    body->SetItemIndex(group_panel_, right ? 2 : 0);
    body->SetItemIndex(panel_splitter_, 1);
    groups_list_->SetAttribute(_T("inset"), right ? _T("1,0,0,0") : _T("0,0,1,0"));
    m_pm.GetRoot()->NeedUpdate();
    m_pm.NeedUpdate();
}

RECT AppWindow::SplitterHitRect() {
    RECT rc = panel_splitter_->GetPos();
    // The list to the left of the splitter owns the whole scrollbar hit area.
    auto* left = backend_.CurrentSettings().groups_on_right ? items_list_ : groups_list_;
    auto* bar = left ? left->GetVerticalScrollBar() : nullptr;
    const int padding = m_pm.GetDPIObj()->ScaleInt(3);
    if (!bar || !bar->IsVisible()) rc.left -= padding;
    rc.right += padding;
    return rc;
}

void AppWindow::CancelGroupHover() {
    if (hover_group_id_.empty()) return;
    ::KillTimer(m_hWnd, kGroupHoverTimer);
    hover_group_id_.clear();
}

int AppWindow::HoverGroupAt(POINT pt) const {
    if (search_mode_ || group_rename_active_ || (group_dialog_ && group_dialog_->IsVisible()) ||
        list_drag_prepared_ || list_dragging_ || splitter_dragging_ || ::GetCapture() ||
        !::IsWindowEnabled(m_hWnd) || ::GetActiveWindow() != m_hWnd) return -1;
    const int i = HitTestListIndex(groups_list_, pt);
    return i >= 0 && i < static_cast<int>(group_ids_.size()) && group_ids_[i] != active_group_id_ ? i : -1;
}

LRESULT AppWindow::HandleCustomMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    if (uMsg == launcher::constants::kActivateInstanceMsg) {
        bHandled = TRUE;
        if (!exit_requested_) {
            ShowMainWindow();
            const auto popup = ::GetLastActivePopup(m_hWnd);
            if (popup != m_hWnd && ::IsWindowVisible(popup)) ::SetForegroundWindow(popup);
        }
        return 0;
    }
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

    if (uMsg == WM_TIMER && wParam == kGroupHoverTimer) {
        bHandled = TRUE;
        const int delay = backend_.CurrentSettings().hover_delay_ms;
        // A queued tick from a previous row must not switch the new row early.
        if (!hover_group_id_.empty() && ::GetTickCount() - hover_started_ < static_cast<DWORD>(delay)) return 0;
        POINT pt{};
        int i = -1;
        if (delay && ::GetCursorPos(&pt) && ::WindowFromPoint(pt) == m_hWnd && ::ScreenToClient(m_hWnd, &pt))
            i = HoverGroupAt(pt);
        const bool select = i >= 0 && group_ids_[i] == hover_group_id_;
        CancelGroupHover();
        if (select) SelectGroupByIndex(i);
        return 0;
    }
    if (uMsg == WM_MOUSEMOVE && backend_.CurrentSettings().hover_delay_ms) {
        const int i = (wParam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)) ? -1 :
            HoverGroupAt({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        if (i < 0 || hover_group_id_ != group_ids_[i]) {
            CancelGroupHover();
            if (i >= 0 && ::SetTimer(m_hWnd, kGroupHoverTimer, backend_.CurrentSettings().hover_delay_ms, nullptr)) {
                hover_group_id_ = group_ids_[i];
                hover_started_ = ::GetTickCount();
            }
        }
    } else if (uMsg == WM_MOUSELEAVE || uMsg == WM_MOUSEWHEEL || uMsg == WM_LBUTTONDOWN ||
               uMsg == WM_RBUTTONDOWN || uMsg == WM_KEYDOWN || uMsg == WM_ACTIVATE || uMsg == WM_SHOWWINDOW ||
               uMsg == WM_ENTERMENULOOP || uMsg == WM_CANCELMODE || uMsg == WM_DESTROY) {
        CancelGroupHover();
    }

    if (uMsg == WM_DWMCOMPOSITIONCHANGED) appui::EnableWindowShadow(m_hWnd);
    if (uMsg == WM_WINDOWPOSCHANGED && hidden_to_tray_ && lParam &&
        (reinterpret_cast<const WINDOWPOS*>(lParam)->flags & SWP_SHOWWINDOW)) {
        // Includes restores by hotkey and by starting a second instance.
        hidden_to_tray_ = false;
        if (!backend_.CurrentSettings().tray_icon) RemoveTray();
    }
    if (uMsg == WM_SHOWWINDOW && wParam) status_.ResumeError();
    if (uMsg == WM_SHOWWINDOW && wParam && first_show_pending_) {
        first_show_pending_ = false;
        ::PostMessageW(m_hWnd, launcher::constants::kRevealGroupMsg, 0, 0);
    }
    if (uMsg == launcher::constants::kRevealGroupMsg) {
        ::UpdateWindow(m_hWnd);
        if (groups_list_ && groups_list_->IsVisible() && groups_list_->GetCurSel() >= 0)
            groups_list_->EnsureVisible(groups_list_->GetCurSel());
        bHandled = TRUE;
        return 0;
    }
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

    // Explorer takes focus on mouse-down, before it starts dragging. WM_ACTIVATE
    // may not even name the new foreground window across input queues.
    if (uMsg == WM_ACTIVATE || uMsg == WM_SHOWWINDOW || uMsg == WM_DROPFILES || uMsg == WM_DESTROY) {
        if (hide_pending_) ::KillTimer(m_hWnd, kFocusLossTimer);
        hide_pending_ = false;
        if (uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE && auto_hide_ &&
            !tray_.AutoHidePaused() && (hotkey_registered_ || tray_.IsAvailable()) && !HIWORD(wParam)) {
            hide_started_ = ::GetTickCount();
            hide_pending_ = ::SetTimer(m_hWnd, kFocusLossTimer, kFocusLossDelayMs, nullptr) != 0;
        }
    }
    if (uMsg == WM_TIMER && wParam == kFocusLossTimer) {
        bHandled = TRUE;
        if (!hide_pending_ || ::GetTickCount() - hide_started_ < kFocusLossDelayMs) return 0;
        ::KillTimer(m_hWnd, kFocusLossTimer);
        hide_pending_ = false;
        if (!auto_hide_ || tray_.AutoHidePaused() || (!hotkey_registered_ && !tray_.IsAvailable()) ||
            !::IsWindowVisible(m_hWnd) || ::IsIconic(m_hWnd) || !::IsWindowEnabled(m_hWnd)) return 0;
        HWND foreground = ::GetForegroundWindow();
        if (!foreground || ::GetWindowThreadProcessId(foreground, nullptr) == ::GetCurrentThreadId()) return 0;
        wchar_t name[256]{};
        if (!::GetClassNameW(foreground, name, ARRAYSIZE(name))) return 0;
        // A held mouse button may be a drag from another file manager. Do not
        // retry on release: WM_DROPFILES can arrive after the button goes up.
        const bool pressed = ((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
        if (appui::HideAfterFocusLoss(name, pressed)) HideOrMinimize();
        return 0;
    }

    if (uMsg == WM_HOTKEY && hotkey_registered_ && wParam == static_cast<WPARAM>(hotkey_id_)) {
        ToggleMainWindowVisibility();
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == launcher::constants::kFocusSearchMsg || uMsg == launcher::constants::kFocusGroupDialogMsg ||
        uMsg == launcher::constants::kFocusGroupRenameMsg) {
        // Posted messages can precede WM_PAINT. Lay out the native edit first,
        // then consume DuiLib's deferred initial tab stop. Otherwise the next
        // paint can steal focus and immediately commit an inline rename.
        ::UpdateWindow(m_hWnd);
        if (m_pm.IsFocusNeeded()) m_pm.SetNextTabControl();
        CEditUI* input = nullptr;
        if (uMsg == launcher::constants::kFocusSearchMsg && search_mode_) input = search_input_;
        if (uMsg == launcher::constants::kFocusGroupDialogMsg && group_dialog_ && group_dialog_->IsVisible())
            input = group_dialog_input_;
        if (uMsg == launcher::constants::kFocusGroupRenameMsg && group_rename_active_) input = group_rename_edit_;
        if (input) {
            input->SetFocus();
            if (input == group_rename_edit_) {
                input->SetSelAll();
            } else {
                const int end = input->GetText().GetLength();
                input->SetSel(end, end);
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
            UpdateWindowIcons(LOWORD(wParam));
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

    // The group form is modal within the launcher. Do not let the splitter,
    // context menu or list shortcuts behind the overlay act on the selection.
    if (group_dialog_ && group_dialog_->IsVisible()) {
        if (uMsg == WM_CONTEXTMENU || uMsg == WM_KEYDOWN || uMsg == WM_DROPFILES) {
            if (uMsg == WM_DROPFILES) ::DragFinish(reinterpret_cast<HDROP>(wParam));
            if (uMsg == WM_KEYDOWN && wParam == VK_RETURN) ConfirmGroupDialog();
            if (uMsg == WM_KEYDOWN && wParam == VK_ESCAPE) CloseGroupDialog();
            bHandled = TRUE;
            return 0;
        }
        if (uMsg == WM_SETCURSOR || (uMsg >= WM_MOUSEFIRST && uMsg <= WM_MOUSELAST)) {
            bHandled = FALSE;
            return 0;
        }
    }

    // 分隔条是透明窄条，悬停时给出左右调整光标作为可拖拽的提示。
    if (uMsg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT
        && !backend_.CurrentSettings().lock_size && !search_mode_ && panel_splitter_ != nullptr) {
        const DWORD cursor_pos = ::GetMessagePos();
        POINT pt{static_cast<short>(LOWORD(cursor_pos)), static_cast<short>(HIWORD(cursor_pos))};
        ::ScreenToClient(m_hWnd, &pt);
        const RECT rc = SplitterHitRect();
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
        discard_drag_release_ = false;
        // 顺序锁定时禁用列表拖拽重排（分组/条目）。
        if (!backend_.CurrentSettings().lock_order && !search_mode_ && (!group_dialog_ || !group_dialog_->IsVisible())) {
            const int group_index = HitTestListIndex(groups_list_, pt);
            if (group_index >= 0) {
                drag_list_kind_ = DragListKind::Groups;
                list_drag_prepared_ = true;
                list_drag_down_point_ = pt;
                list_drag_from_index_ = group_index;
                list_drag_hover_index_ = group_index;
                SetCapture(m_hWnd);
            } else {
                const int item_index = HitTestListIndex(items_list_, pt);
                if (item_index >= 0) {
                    drag_list_kind_ = DragListKind::Items;
                    list_drag_prepared_ = true;
                    list_drag_down_point_ = pt;
                    list_drag_from_index_ = item_index;
                    list_drag_hover_index_ = item_index;
                    SetCapture(m_hWnd);
                }
            }
        }

        // 优先命中分隔条，避免与列表拖拽冲突；尺寸锁定时禁用分隔条拖动。
        if (!backend_.CurrentSettings().lock_size && !search_mode_ && panel_splitter_ != nullptr && group_panel_ != nullptr) {
            const RECT rc = SplitterHitRect();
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
            discard_drag_release_ = true;
            FinishListDrag(-1);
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
        const int delta = dpi->ScaleIntBack(x - splitter_drag_start_x_);
        int next_width = splitter_start_width_ + (backend_.CurrentSettings().groups_on_right ? -delta : delta);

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

    if (uMsg == WM_LBUTTONUP && discard_drag_release_) {
        discard_drag_release_ = false;
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_LBUTTONUP && list_dragging_) {
        const POINT drop{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        auto* list = drag_list_kind_ == DragListKind::Groups ? groups_list_ : items_list_;
        FinishListDrag(HitTestListIndex(list, drop));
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

    // Losing capture is not a drop. Only an actual mouse-up on a row can reorder.
    if ((uMsg == WM_CAPTURECHANGED || uMsg == WM_CANCELMODE) && list_drag_prepared_) {
        discard_drag_release_ = true;
        FinishListDrag(-1);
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
                // Always consume the second click on a row, even when editing is disabled.
                if (backend_.CurrentSettings().double_click_rename_group) {
                    StartGroupRename(group_ids_[index]);
                }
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

        if (!search_mode_ && groups_list_) {
            const RECT bounds = groups_list_->GetPos();
            if (::PtInRect(&bounds, client_point)) {
                const int index = HitTestListIndex(groups_list_, client_point);
                if (index >= 0 && index < static_cast<int>(group_ids_.size()) && group_ids_[index] != active_group_id_)
                    SelectGroupByIndex(index);
                ShowGroupContextMenu(screen_point);
                bHandled = TRUE;
                return 0;
            }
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

        if (items_list_) {
            const RECT bounds = items_list_->GetPos();
            if (::PtInRect(&bounds, client_point)) {
                const int index = HitTestListIndex(items_list_, client_point);
                if (index >= 0) SelectItemByIndex(index);
                else {
                    // An empty-area click must not target a previously selected row.
                    items_list_->SelectItem(-1, false);
                    selected_item_id_.clear();
                    selected_item_group_id_.clear();
                }
                ShowItemContextMenu(screen_point);
                bHandled = TRUE;
                return 0;
            }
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

void AppWindow::MinimizeWindow(bool to_tray) {
    hidden_to_tray_ = appui::CanHideToTray(to_tray, [this] { return tray_.EnsureAvailable(m_hWnd); });
    if (hidden_to_tray_) {
        ::ShowWindow(m_hWnd, SW_HIDE);
        return;
    }
    if (to_tray) {
        if (!backend_.CurrentSettings().tray_icon) RemoveTray();
        status_.Error("托盘图标不可用，已改为最小化到任务栏");
    }
    ::ShowWindow(m_hWnd, ::IsWindowVisible(m_hWnd) ? SW_MINIMIZE : SW_SHOWMINNOACTIVE);
}

LRESULT AppWindow::OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    if (appui::ShouldCloseToTray(backend_.CurrentSettings().close_minimize, exit_requested_)) {
        bHandled = TRUE;
        MinimizeWindow(true);
        return 0;
    }
    auto_hide_ = false;
    RemoveTray();
    m_pm.RemoveTranslateAccelerator(this);
    if (splitter_dragging_) {
        splitter_dragging_ = false;
        ReleaseCapture();
    }
    if (hotkey_registered_) {
        ::UnregisterHotKey(m_hWnd, hotkey_id_);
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
    // Persist once on exit, not on every hover or keyboard selection.
    auto saved = backend_.CurrentSettings();
    if (!secondary_ && !active_group_id_.empty() && !backend_.IsRecycleBinId(active_group_id_) &&
        saved.current_group != active_group_id_ &&
        std::find(group_ids_.begin(), group_ids_.end(), active_group_id_) != group_ids_.end()) {
        saved.current_group = active_group_id_;
        backend_.UpdateSettings(saved);
    }
    PostQuitMessage(0);
    bHandled = FALSE;
    return 0;
}

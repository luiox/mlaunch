#include "app_window.h"

#include <Windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <string>

#include "app_window_internal.h"
#include "constants.h"
#include "list_controller.h"
#include "logger.h"
#include "portable_path.h"
#include "preview_ids.h"
#include "search_controller.h"
#include "utils/string_util.h"

using namespace DuiLib;

namespace {
// Dialog units are converted by Windows using the dialog's current font and DPI.
int DialogX(HWND dialog, int value) {
    RECT r{0, 0, value, 0};
    ::MapDialogRect(dialog, &r);
    return r.right;
}
int DialogY(HWND dialog, int value) {
    RECT r{0, 0, 0, value};
    ::MapDialogRect(dialog, &r);
    return r.bottom;
}
void PlaceNativeDialog(HWND dialog) {
    const HWND owner = ::GetWindow(dialog, GW_OWNER);
    MONITORINFO monitor{sizeof(monitor)};
    if (!::GetMonitorInfoW(::MonitorFromWindow(owner ? owner : dialog, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    RECT anchor = monitor.rcWork, bounds{};
    if (owner && !::IsIconic(owner)) ::GetWindowRect(owner, &anchor);
    // Move to the owner's monitor first, allowing Windows to apply its native DPI handling.
    ::SetWindowPos(dialog, nullptr, anchor.left, anchor.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ::GetWindowRect(dialog, &bounds);
    const int width = (std::min)(bounds.right - bounds.left, monitor.rcWork.right - monitor.rcWork.left);
    const int height = (std::min)(bounds.bottom - bounds.top, monitor.rcWork.bottom - monitor.rcWork.top);
    const int x = (std::clamp)(anchor.left + (anchor.right - anchor.left - width) / 2,
                               monitor.rcWork.left, monitor.rcWork.right - width);
    const int y = (std::clamp)(anchor.top + (anchor.bottom - anchor.top - height) / 2,
                               monitor.rcWork.top, monitor.rcWork.bottom - height);
    ::SetWindowPos(dialog, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
}
void MoveDialogItem(HWND dialog, int id, int x, int y, int width, int height) {
    ::MoveWindow(::GetDlgItem(dialog, id), x, y, (std::max)(1, width), (std::max)(1, height), TRUE);
}
int SummaryHeight(HWND dialog, int width, int max_height) {
    HWND summary = ::GetDlgItem(dialog, IDC_SUMMARY);
    std::wstring text(::GetWindowTextLengthW(summary) + 1, L'\0');
    text.resize(::GetWindowTextW(summary, text.data(), static_cast<int>(text.size())));
    HDC dc = ::GetDC(summary);
    HFONT font = reinterpret_cast<HFONT>(::SendMessageW(summary, WM_GETFONT, 0, 0));
    HGDIOBJ old = font ? ::SelectObject(dc, font) : nullptr;
    RECT rect{0, 0, (std::max)(1, width - DialogX(dialog, 12)), 0};
    ::DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect,
                DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    if (old) ::SelectObject(dc, old);
    ::ReleaseDC(summary, dc);
    const int needed = (std::max)(DialogY(dialog, 12), static_cast<int>(rect.bottom + DialogY(dialog, 4)));
    ::ShowScrollBar(summary, SB_VERT, needed > max_height);
    return (std::min)(needed, max_height);
}

// Keep buttons visible even when a narrow work area requires a vertical stack.
int LayoutDialogButtons(HWND dialog, int client_width, int client_height, bool alternative, bool preview) {
    const int margin = DialogX(dialog, 8), gap_x = DialogX(dialog, 6), gap_y = DialogY(dialog, 5);
    const int button_width = DialogX(dialog, preview ? 67 : 56), button_height = DialogY(dialog, 18);
    const int available = (std::max)(1, client_width - 2 * margin);
    const int count = alternative ? 3 : 2;
    const bool stacked = count * button_width + (count - 1) * gap_x > available;
    const int row_height = stacked ? count * button_height + (count - 1) * gap_y : button_height;
    const int top = (std::max)(0, client_height - DialogY(dialog, 7) - row_height);
    const int ids[] = {IDOK, IDC_SECONDARY, IDCANCEL};
    int position = 0;
    for (int id : ids) {
        if (id == IDC_SECONDARY && !alternative) continue;
        const int w = (std::min)(button_width, available);
        const int x = stacked ? client_width - margin - w :
            client_width - margin - count * button_width - (count - 1) * gap_x + position * (button_width + gap_x);
        const int y = top + (stacked ? position * (button_height + gap_y) : 0);
        MoveDialogItem(dialog, id, x, y, w, button_height);
        ++position;
    }
    return top;
}

struct SeparatorDialog {
    std::wstring title;
    bool edit;
    bool insert;

    static bool Wrapped(const std::wstring& text) {
        return text.size() >= 8 && text.compare(0, 4, L"----") == 0 &&
               text.compare(text.size() - 4, 4, L"----") == 0;
    }
    static std::wstring Read(HWND dialog) {
        const HWND input = ::GetDlgItem(dialog, IDC_SEPARATOR_NAME);
        std::wstring text(::GetWindowTextLengthW(input) + 1, L'\0');
        text.resize(::GetWindowTextW(input, text.data(), static_cast<int>(text.size())));
        const auto start = text.find_first_not_of(L" \t\r\n");
        if (start == std::wstring::npos) return {};
        text = text.substr(start, text.find_last_not_of(L" \t\r\n") - start + 1);
        if (::IsDlgButtonChecked(dialog, IDC_SEPARATOR_DASHES) == BST_CHECKED && !Wrapped(text))
            return L"----" + text + L"----";
        return text;
    }
    static void Preview(HWND dialog) {
        const auto value = Read(dialog);
        ::SetDlgItemTextW(dialog, IDC_SEPARATOR_PREVIEW, value.empty() ? L"（空白行）" : value.c_str());
    }
    static void Layout(HWND dialog) {
        RECT client{};
        ::GetClientRect(dialog, &client);
        const int width = client.right, height = client.bottom;
        const int margin = DialogX(dialog, 10), gap = DialogY(dialog, 4);
        const int content_width = (std::max)(1, width - 2 * margin);
        const int buttons_top = LayoutDialogButtons(dialog, width, height, false, false);
        const int input_height = DialogY(dialog, 16), check_height = DialogY(dialog, 13);
        const int preview_height = DialogY(dialog, 14);
        const int room = (std::max)(1, buttons_top - DialogY(dialog, 8) - 4 * gap - input_height - check_height - preview_height);
        const int summary_height = SummaryHeight(dialog, content_width, room);
        int y = gap;
        MoveDialogItem(dialog, IDC_SUMMARY, margin, y, content_width, summary_height);
        y += summary_height + gap;
        MoveDialogItem(dialog, IDC_SEPARATOR_NAME, margin, y, content_width, input_height);
        y += input_height + gap;
        MoveDialogItem(dialog, IDC_SEPARATOR_DASHES, margin, y, content_width, check_height);
        y += check_height + gap;
        MoveDialogItem(dialog, IDC_SEPARATOR_PREVIEW, margin, y, content_width, preview_height);
    }
    static INT_PTR CALLBACK Proc(HWND dialog, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_INITDIALOG) {
            auto& view = *reinterpret_cast<SeparatorDialog*>(lp);
            ::SetWindowLongPtrW(dialog, DWLP_USER, lp);
            ::SetWindowTextW(dialog, view.edit ? L"编辑空白项" : L"新建空白项");
            ::SetDlgItemTextW(dialog, IDC_SUMMARY, view.edit ? L"分隔标题（可留空）" :
                (view.insert ? L"在当前项上方插入 · 分隔标题可留空" : L"添加到分组末尾 · 分隔标题可留空"));
            ::SetDlgItemTextW(dialog, IDC_SEPARATOR_DASHES, L"自动在标题两侧添加 ----");
            ::SetDlgItemTextW(dialog, IDOK, L"确定");
            ::SetDlgItemTextW(dialog, IDCANCEL, L"取消");
            const bool wrapped = Wrapped(view.title) && view.title.size() > 8;
            ::CheckDlgButton(dialog, IDC_SEPARATOR_DASHES, !view.edit || wrapped ? BST_CHECKED : BST_UNCHECKED);
            const auto text = wrapped ? view.title.substr(4, view.title.size() - 8) : view.title;
            ::SetDlgItemTextW(dialog, IDC_SEPARATOR_NAME, text.c_str());
            Preview(dialog);
            PlaceNativeDialog(dialog);
            Layout(dialog);
            ::SetFocus(::GetDlgItem(dialog, IDC_SEPARATOR_NAME));
            ::SendDlgItemMessageW(dialog, IDC_SEPARATOR_NAME, EM_SETSEL, 0, -1);
            return FALSE;
        }
        if (msg != WM_COMMAND) return FALSE;
        switch (LOWORD(wp)) {
        case IDC_SEPARATOR_NAME:
            if (HIWORD(wp) == EN_CHANGE) Preview(dialog);
            return TRUE;
        case IDC_SEPARATOR_DASHES:
            Preview(dialog);
            return TRUE;
        case IDOK:
            reinterpret_cast<SeparatorDialog*>(::GetWindowLongPtrW(dialog, DWLP_USER))->title = Read(dialog);
            ::EndDialog(dialog, IDOK);
            return TRUE;
        case IDCANCEL:
            ::EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    }
};

struct PreviewDialog {
    const wchar_t* title;
    std::wstring summary, details;
    const wchar_t* confirm;
    const wchar_t* alternative = nullptr;

    static void Layout(HWND dialog, bool alternative) {
        RECT client{};
        ::GetClientRect(dialog, &client);
        const int width = client.right, height = client.bottom;
        const int margin = DialogX(dialog, 8), gap = DialogY(dialog, 5);
        const int content_width = (std::max)(1, width - 2 * margin);
        const int buttons_top = LayoutDialogButtons(dialog, width, height, alternative, true);
        const int summary_limit = (std::max)(1, buttons_top - 3 * gap - DialogY(dialog, 28));
        const int summary_height = SummaryHeight(dialog, content_width, summary_limit);
        MoveDialogItem(dialog, IDC_SUMMARY, margin, gap, content_width, summary_height);
        const int details_top = gap + summary_height + gap;
        MoveDialogItem(dialog, IDC_DETAILS, margin, details_top, content_width,
                       (std::max)(1, buttons_top - gap - details_top));
    }

    static INT_PTR CALLBACK Proc(HWND dialog, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_INITDIALOG) {
            auto& view = *reinterpret_cast<const PreviewDialog*>(lp);
            ::SetWindowTextW(dialog, view.title);
            ::SetDlgItemTextW(dialog, IDC_SUMMARY, view.summary.c_str());
            ::SetDlgItemTextW(dialog, IDC_DETAILS, view.details.c_str());
            ::SetDlgItemTextW(dialog, IDOK, view.confirm);
            ::SetDlgItemTextW(dialog, IDCANCEL, L"取消");
            if (view.alternative) ::SetDlgItemTextW(dialog, IDC_SECONDARY, view.alternative);
            else ::ShowWindow(::GetDlgItem(dialog, IDC_SECONDARY), SW_HIDE);
            PlaceNativeDialog(dialog);
            Layout(dialog, view.alternative != nullptr);
            ::SetFocus(::GetDlgItem(dialog, IDCANCEL));
            return FALSE;
        }
        if (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDC_SECONDARY || LOWORD(wp) == IDCANCEL)) {
            ::EndDialog(dialog, LOWORD(wp));
            return TRUE;
        }
        return FALSE;
    }
    INT_PTR Show(HWND owner) const {
        return ::DialogBoxParamW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PREVIEW), owner,
                                 Proc, reinterpret_cast<LPARAM>(this));
    }
};
} // namespace

void AppWindow::ShowBackupRecoveryMenu() {
    const auto backups = backend_.ListBackups();
    if (backups.empty()) {
        status_.Error("数据损坏且无可用备份");
        return;
    }

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_DISABLED, 0, L"数据文件已损坏，请选择备份恢复：");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    UINT added = 0;
    for (const auto& backup : backups) {
        if (added >= launcher::constants::command::kBackupRestoreMax) {
            break;
        }
        AppendMenuW(menu, MF_STRING,
            launcher::constants::command::kBackupRestoreBase + added,
            launcher::util::Utf8ToWide(backup.name).c_str());
        ++added;
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kBackupStartFresh, L"使用全新数据启动");

    RECT rc{};
    ::GetWindowRect(m_hWnd, &rc);
    POINT menu_point{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
    SetForegroundWindow(m_hWnd);
    const UINT command_id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, menu_point.x, menu_point.y, 0, m_hWnd, nullptr);
    DestroyMenu(menu);

    // Restore the file actually shown, even if the directory changed while the menu was open.
    if (command_id == launcher::constants::command::kBackupStartFresh) {
        status_.Warn("已保留全新数据；原备份仍在 backups/ 目录");
        return;
    }
    if (command_id < launcher::constants::command::kBackupRestoreBase) {
        return;
    }

    const auto index = static_cast<int>(command_id - launcher::constants::command::kBackupRestoreBase);
    if (index < 0 || index >= static_cast<int>(added)) {
        status_.Error("备份项已不可用");
        return;
    }

    std::string error;
    if (!backend_.RestoreFromBackup(backups[index].path, &error)) {
        status_.Error("恢复失败：" + error);
        return;
    }

    RenderGroups();
    if (!group_ids_.empty()) {
        SelectGroupByIndex(0);
    }
    status_.Info("已从 " + backups[index].name + " 恢复");
}

void AppWindow::ShowGroupContextMenu(const POINT& screen_point) {
    if (IsActiveGroupRecycleBin()) {
        status_.Info("回收站由系统自动管理");
        return;
    }

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kGroupAdd, L"新建分组");
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kGroupRename, L"重命名分组");
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kMainNewEmpty, L"新建空白项…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kGroupDelete, L"删除分组");

    SetForegroundWindow(m_hWnd);
    const UINT command_id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen_point.x, screen_point.y, 0, m_hWnd, nullptr);
    DestroyMenu(menu);

    if (command_id != 0) {
        ExecuteGroupCommand(command_id);
    }
}

void AppWindow::ShowItemContextMenu(const POINT& screen_point) {
    HMENU menu = CreatePopupMenu();
    const auto& source_group = selected_item_group_id_.empty() ? active_group_id_ : selected_item_group_id_;
    const auto* selected_item = FindSelectedItem();
    const bool restoring = backend_.IsRecycleBinId(source_group);
    if (!selected_item) {
        if (restoring) { DestroyMenu(menu); return; }
        AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemAdd, L"添加项目");
        AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemNewSeparator, L"新建空白项…");
    } else if (!restoring) {
        const bool separator = selected_item->item_type == "separator";
        if (!separator) {
            AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemRunAs, L"以管理员身份运行");
            AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemOpenFolder, L"打开所在位置");
            AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemShellMenu, L"资源管理器菜单");
            AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemCopyPath, L"复制完整路径");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemAdd, L"添加项目");
        AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemNewSeparator, L"新建空白项…");
        AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemEdit, separator ? L"编辑空白项…" : L"编辑项目");
        if (!separator) {
            AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemTogglePin,
                        selected_item->pinned ? L"取消固定" : L"固定到常用");
            AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemToggleEnabled,
                        selected_item->enabled ? L"禁用条目" : L"启用条目");
        }
        AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemDelete, L"删除项目");
    }

    if (selected_item) {
        HMENU move_menu = CreatePopupMenu();
        for (int i = 0; i < static_cast<int>(group_ids_.size()); ++i) {
            if (group_ids_[i] == source_group) {
                continue;
            }
            const core::Group* group = nullptr;
            for (const auto& candidate : backend_.Data().groups) {
                if (candidate.id == group_ids_[i]) {
                    group = &candidate;
                    break;
                }
            }
            if (group != nullptr && !group->hidden) {
                auto label = launcher::util::Utf8ToWide(group->name);
                // A literal ampersand is not a menu mnemonic (e.g. R&D).
                for (std::size_t pos = 0; (pos = label.find(L'&', pos)) != std::wstring::npos; pos += 2)
                    label.insert(pos, 1, L'&');
                AppendMenuW(move_menu, MF_STRING, launcher::constants::command::kItemMoveBase + static_cast<UINT>(i), label.c_str());
            }
        }
        if (GetMenuItemCount(move_menu) > 0) {
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(move_menu), restoring ? L"恢复到" : L"移动到分组");
            if (restoring) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        } else {
            DestroyMenu(move_menu);
        }
        if (restoring) AppendMenuW(menu, MF_STRING, launcher::constants::command::kItemDelete, L"彻底删除…");
    }

    SetForegroundWindow(m_hWnd);
    const UINT command_id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen_point.x, screen_point.y, 0, m_hWnd, nullptr);
    DestroyMenu(menu);

    if (command_id != 0) {
        ExecuteItemCommand(command_id);
    }
}

void AppWindow::ShowMainContextMenu(const POINT& screen_point, bool right_align) {
    HMENU menu = CreatePopupMenu();
    HMENU new_menu = CreatePopupMenu();

    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewCustom, L"自定义项目…");
    AppendMenuW(new_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewEmpty, L"空白项…");
    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewComputer, L"计算机");
    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewControlPanel, L"控制面板");
    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewRecycleBin, L"回收站");
    AppendMenuW(new_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewLogoff, L"注销");
    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewShutdown, L"关机");
    AppendMenuW(new_menu, MF_STRING, launcher::constants::command::kMainNewReboot, L"重启");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(new_menu), L"新建项目");
    const auto& settings = backend_.CurrentSettings();
    const UINT sort_flags = MF_STRING | (settings.lock_order ? MF_GRAYED : 0);
    AppendMenuW(menu, sort_flags, launcher::constants::command::kMainSortByName, L"按名称排序");
    AppendMenuW(menu, sort_flags, launcher::constants::command::kMainSortByCount, L"按使用频率排序");
    AppendMenuW(menu, MF_STRING | (settings.locked ? MF_CHECKED : 0), launcher::constants::command::kMainToggleLock,
                settings.locked ? L"解除全部锁定" : L"锁定全部布局和顺序");
    AppendMenuW(menu, MF_STRING | (auto_hide_ ? MF_CHECKED : 0), launcher::constants::command::kMainToggleAutoHide, L"失去焦点时隐藏");

    HMENU convert_menu = CreatePopupMenu();
    AppendMenuW(convert_menu, MF_STRING, launcher::constants::command::kMainConvertRelative, L"自动分析并转为相对路径…");
    AppendMenuW(convert_menu, MF_STRING, launcher::constants::command::kMainConvertAbsolute, L"转为绝对路径…");
    AppendMenuW(convert_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(convert_menu, MF_STRING | (backend_.CurrentSettings().auto_relative_paths ? MF_CHECKED : 0),
                launcher::constants::command::kMainAutoRelative, L"新增、编辑或拖入时自动转相对路径");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(convert_menu), L"路径转换");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kMainImportData, L"导入数据");
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kMainExportData, L"导出数据");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kMainClearRecent, L"清空最近使用…");
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kMainSettings, L"设置");
    AppendMenuW(menu, MF_STRING, launcher::constants::command::kMainExit, L"退出");

    SetForegroundWindow(m_hWnd);
    const UINT flags = TPM_RETURNCMD | TPM_RIGHTBUTTON | (right_align ? TPM_RIGHTALIGN : 0);
    const UINT command_id = TrackPopupMenu(menu, flags, screen_point.x, screen_point.y, 0, m_hWnd, nullptr);
    DestroyMenu(menu);

    if (command_id != 0) {
        ExecuteMainCommand(command_id);
    }
}

void AppWindow::ExecuteMainCommand(UINT command_id) {
    switch (command_id) {
    case launcher::constants::command::kMainNewCustom:
        OpenItemDialog(false);
        return;
    case launcher::constants::command::kMainNewEmpty:
        EditSeparator(active_group_id_);
        return;
    case launcher::constants::command::kMainNewComputer:
    case launcher::constants::command::kMainNewControlPanel:
    case launcher::constants::command::kMainNewRecycleBin:
    case launcher::constants::command::kMainNewLogoff:
    case launcher::constants::command::kMainNewShutdown:
    case launcher::constants::command::kMainNewReboot:
        AddPresetSystemItem(command_id);
        return;
    case launcher::constants::command::kMainToggleLock:
        ToggleLayoutLock();
        return;
    case launcher::constants::command::kMainToggleAutoHide:
        ToggleAutoHide();
        return;
    case launcher::constants::command::kMainAutoRelative: {
        auto next = backend_.CurrentSettings();
        next.auto_relative_paths = !next.auto_relative_paths;
        std::string error;
        if (!backend_.UpdateSettings(next, &error)) status_.Error("保存设置失败：" + error);
        else status_.Info(next.auto_relative_paths ? "自动相对路径已开启，已有条目不变" : "自动相对路径已关闭");
        return;
    }
    case launcher::constants::command::kMainConvertRelative:
        ConvertItemPathsMenu(true);
        return;
    case launcher::constants::command::kMainConvertAbsolute:
        ConvertItemPathsMenu(false);
        return;
    case launcher::constants::command::kMainSortByName:
    case launcher::constants::command::kMainSortByCount: {
        const core::Group* group = FindActiveGroup();
        if (!group || group->hidden || group->items.size() < 2) return;
        const bool by_name = command_id == launcher::constants::command::kMainSortByName;
        const auto id = group->id;
        if (!ConfirmReorder(L"将分组「" + launcher::util::Utf8ToWide(group->name) + L"」按" +
                            (by_name ? L"名称" : L"使用频率") + L"排序吗？")) return;
        std::string error;
        const bool ok = by_name ? backend_.SortGroupItemsByName(id, &error)
                                : backend_.SortGroupItemsByLaunchCount(id, &error);
        if (!ok) {
            status_.Error("排序失败：" + error);
            return;
        }
        RenderItems();
        status_.Info(by_name ? "已按名称排序" : "已按使用频率排序");
        return;
    }
    case launcher::constants::command::kMainImportData: {
        const auto path = PickJsonFilePath();
        if (path.empty()) {
            return;
        }
        ImportPonerFile(std::filesystem::path(path));
        return;
    }
    case launcher::constants::command::kMainExportData: {
        const auto path = PickSaveJsonFilePath();
        if (path.empty()) {
            return;
        }
        std::string error;
        if (!backend_.ExportData(std::filesystem::path(path), &error)) {
            status_.Error("导出失败：" + error);
            return;
        }
        status_.Info("已导出到 " + launcher::util::WideToUtf8(std::filesystem::path(path).filename().wstring()));
        return;
    }
    case launcher::constants::command::kMainClearRecent: {
        if (::MessageBoxW(m_hWnd, L"清空所有条目的最近使用记录？项目、固定状态和启动次数将保留。",
                          L"清空最近使用", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) return;
        std::string error;
        if (!backend_.ClearRecent(&error)) {
            status_.Error("清空最近使用失败：" + error);
            return;
        }
        if (search_mode_) RenderItems();
        status_.Info("已清空最近使用");
        return;
    }
    case launcher::constants::command::kMainSettings:
        OpenSettingsDialog();
        return;
    case launcher::constants::command::kMainExit:
        RequestExit();
        return;
    default:
        return;
    }
}

void AppWindow::ExecuteGroupCommand(UINT command_id) {
    if (command_id == launcher::constants::command::kMainNewEmpty) {
        EditSeparator(active_group_id_);
        return;
    }
    if (command_id == launcher::constants::command::kGroupAdd) {
        // 对齐 VB6 原版：新建分组不弹窗，按当前可见分组数+1 直接创建“分组N”。
        std::size_t visible_count = 0;
        for (const auto& group : backend_.Data().groups) {
            if (!group.hidden) {
                ++visible_count;
            }
        }
        std::string created_id;
        std::string error;
        std::string name;
        for (std::size_t suffix = visible_count + 1; suffix <= visible_count + 64; ++suffix) {
            name = "分组" + std::to_string(suffix);
            created_id = backend_.AddGroup(name, &error);
            if (!created_id.empty()) {
                break;
            }
            error.clear();
        }
        if (created_id.empty()) {
            status_.Error("新建分组失败：" + error);
            return;
        }
        active_group_id_ = created_id;
        RenderGroups();
        for (int i = 0; i < static_cast<int>(group_ids_.size()); ++i) {
            if (group_ids_[i] == created_id) {
                SelectGroupByIndex(i);
                break;
            }
        }
        status_.Info("已创建分组 " + name);
        return;
    }

    if (command_id == launcher::constants::command::kGroupRename) {
        const core::Group* group = FindActiveGroup();
        if (group == nullptr) {
            status_.Warn("请先选择分组");
            return;
        }
        // 对齐原版：重命名直接在分组行上原地编辑，不再弹对话框。
        StartGroupRename(group->id);
        return;
    }

    if (command_id == launcher::constants::command::kGroupDelete) {
        DeleteActiveGroup();
    }
}

void AppWindow::ExecuteItemCommand(UINT command_id) {
    if (command_id == launcher::constants::command::kItemRunAs) {
        RunSelectedItemAsAdmin();
        return;
    }
    if (command_id == launcher::constants::command::kItemOpenFolder) {
        OpenSelectedItemFolder();
        return;
    }
    if (command_id == launcher::constants::command::kItemShellMenu) {
        ShowSelectedItemShellMenu();
        return;
    }
    if (command_id == launcher::constants::command::kItemCopyPath) {
        CopySelectedItemPath();
        return;
    }
    if (command_id == launcher::constants::command::kItemAdd) {
        OpenItemDialog(false);
        return;
    }
    if (command_id == launcher::constants::command::kItemNewSeparator) {
        EditSeparator(selected_item_group_id_.empty() ? active_group_id_ : selected_item_group_id_, selected_item_id_);
        return;
    }
    if (command_id == launcher::constants::command::kItemEdit) {
        const auto* item = FindSelectedItem();
        if (item && item->item_type == "separator")
            EditSeparator(selected_item_group_id_.empty() ? active_group_id_ : selected_item_group_id_, item->id, true);
        else OpenItemDialog(true);
        return;
    }
    if (command_id == launcher::constants::command::kItemTogglePin) {
        const auto* item = FindSelectedItem();
        if (!item || item->item_type == "separator") return;
        const bool pin = !item->pinned;
        const auto& group = selected_item_group_id_.empty() ? active_group_id_ : selected_item_group_id_;
        std::string error;
        if (!backend_.SetItemPinned(group, selected_item_id_, pin, &error)) {
            status_.Error("更新固定状态失败：" + error);
            return;
        }
        RenderItems();
        status_.Info(pin ? "已固定到常用，点击放大镜查看" : "已取消固定");
        return;
    }
    if (command_id == launcher::constants::command::kItemToggleEnabled) {
        ToggleSelectedItemEnabled();
        return;
    }
    if (command_id == launcher::constants::command::kItemDelete) {
        DeleteSelectedItem();
        return;
    }
    if (command_id >= launcher::constants::command::kItemMoveBase) {
        const int group_index = static_cast<int>(command_id - launcher::constants::command::kItemMoveBase);
        if (group_index < 0 || group_index >= static_cast<int>(group_ids_.size())) {
            status_.Warn("目标分组无效");
            return;
        }
        MoveSelectedItemToGroup(group_ids_[group_index]);
    }
}

std::wstring AppWindow::PickJsonFilePath() const {
    wchar_t file_path[MAX_PATH] = {0};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hWnd;
    ofn.lpstrFilter = L"JSON 数据与文本备份 (*.json;*.rdj)\0*.json;*.rdj\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file_path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) {
        return {};
    }
    return file_path;
}

std::wstring AppWindow::PickSaveJsonFilePath() const {
    wchar_t file_path[MAX_PATH] = {0};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hWnd;
    ofn.lpstrFilter = L"JSON 数据 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrDefExt = L"json";
    ofn.lpstrFile = file_path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) {
        return {};
    }
    return file_path;
}

bool AppWindow::ImportPonerFile(const std::filesystem::path& path) {
    std::string error;
    const auto plan = backend_.PreviewImport(path, &error);
    if (!plan) {
        if (_wcsicmp(path.extension().c_str(), L".rdj") == 0) {
            ::MessageBoxW(m_hWnd, L"无法读取这份 RDJ。当前只支持内容为 Poner 或 mlaunch JSON 的文本备份。"
                          L"\n请改选原版目录中的 Data.json。现有数据未修改。", L"无法导入备份", MB_OK | MB_ICONWARNING);
            return false;
        }
        status_.Error("导入失败：" + error);
        return false;
    }
    PreviewDialog view{plan->legacy ? L"导入 Poner 数据" : L"导入 mlaunch v2 数据",
        L"共 " + std::to_wstring(plan->total) + L" 个条目。合并将新增 " + std::to_wstring(plan->added) +
        L" 个，匹配 " + std::to_wstring(plan->matched) + L" 个。\r\n" +
        (plan->legacy ? L"匹配项更新名称和启动次数。覆盖将替换全部分组。" : L"合并保留本机匹配项。覆盖将替换全部分组。"),
        path.wstring() + L"\r\n\r\n", L"合并", L"覆盖恢复…"};
    for (const auto& group : plan->incoming.groups) {
        view.details += launcher::util::Utf8ToWide(group.name) + L"  ·  " + std::to_wstring(group.items.size()) + L" 个条目\r\n";
    }
    view.details += L"\r\n操作前将备份当前数据到 backups\\before-import.json。";
    const auto choice = view.Show(m_hWnd);
    if (choice != IDOK && choice != IDC_SECONDARY) return false;
    const bool replace = choice == IDC_SECONDARY;
    if (replace && ::MessageBoxW(m_hWnd, L"仅保留导入文件中的分组和条目，替换当前所有分组（包括回收站）。确定覆盖吗？",
            L"确认覆盖恢复", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES) return false;
    if (!backend_.ApplyImport(*plan, replace, &error)) {
        status_.Error("导入失败：" + error);
        return false;
    }
    if (IsSearchMode()) search_controller_.ToggleSearchMode();
    RenderGroups();
    if (!group_ids_.empty()) SelectGroupByIndex(0);
    else RenderItems();
    status_.Info(replace ? "已恢复 " + std::to_string(plan->total) + " 个条目" :
        "合并完成：新增 " + std::to_string(plan->added) + " 个，匹配 " + std::to_string(plan->matched) + " 个");
    return true;
}

bool AppWindow::DeleteActiveGroup() {
    const core::Group* active_group = FindActiveGroup();
    if (active_group == nullptr) {
        status_.Warn("请先选择分组");
        return false;
    }

    std::string target_group_id;
    for (const auto& group_id : group_ids_) {
        if (group_id != active_group->id) {
            target_group_id = group_id;
            break;
        }
    }
    if (target_group_id.empty()) {
        status_.Warn("至少保留一个分组");
        return false;
    }

    const int confirmed = MessageBoxW(m_hWnd,
        L"该分组将被删除，其中的条目会移入其他分组。确定删除？",
        L"删除分组",
        MB_ICONQUESTION | MB_YESNO);
    if (confirmed != IDYES) {
        status_.Warn("已取消删除");
        return false;
    }

    std::string error;
    if (!backend_.DeleteGroup(active_group->id, target_group_id, &error)) {
        status_.Error("删除分组失败：" + error);
        return false;
    }

    active_group_id_ = target_group_id;
    selected_item_id_.clear();
    selected_item_group_id_.clear();
    RenderGroups();
    for (int i = 0; i < static_cast<int>(group_ids_.size()); ++i) {
        if (group_ids_[i] == active_group_id_) {
            SelectGroupByIndex(i);
            break;
        }
    }
    status_.Info("分组已删除");
    return true;
}

namespace {
std::wstring ExpandItemTargetPath(AppWindow& window, const std::string& raw_utf8) {
    return launcher::util::Utf8ToWide(core::portable_path::Expand(raw_utf8, window.backend().AppDir()));
}
} // namespace

bool AppWindow::RunSelectedItemAsAdmin() {
    const core::LaunchItem* item = FindSelectedItem();
    if (item == nullptr) {
        status_.Warn("请先选择条目");
        return false;
    }
    if (item->item_type == "separator") {
        status_.Warn("分隔条目无法启动");
        return false;
    }

    const std::wstring target_w = ExpandItemTargetPath(*this, item->target_path);
    const std::wstring args_w = ExpandItemTargetPath(*this, item->arguments);
    const std::wstring workdir_w = ExpandItemTargetPath(*this, item->working_dir);
    HINSTANCE instance = ShellExecuteW(
        m_hWnd,
        L"runas",
        target_w.c_str(),
        args_w.empty() ? nullptr : args_w.c_str(),
        workdir_w.empty() ? nullptr : workdir_w.c_str(),
        SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(instance) <= 32) {
        status_.Error("管理员方式启动失败");
        return false;
    }

    status_.Info("已以管理员身份启动");
    return true;
}

bool AppWindow::OpenSelectedItemFolder() {
    const core::LaunchItem* item = FindSelectedItem();
    if (item == nullptr) {
        status_.Warn("请先选择条目");
        return false;
    }
    if (item->target_path.empty()) {
        status_.Warn("目标路径为空");
        return false;
    }

    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(ExpandItemTargetPath(*this, item->target_path).c_str());
    if (pidl == nullptr) {
        status_.Error("打开所在位置失败");
        return false;
    }
    const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    ILFree(pidl);
    if (FAILED(hr)) {
        status_.Error("打开所在位置失败");
        return false;
    }

    status_.Info("已打开所在位置");
    return true;
}

namespace {

// IContextMenu2/3 的菜单消息转发：TrackPopupMenu 模态期间，自绘动词与动态二级
// 菜单项（如“打开方式”列表）要求宿主把 WM_INITMENUPOPUP/WM_MEASUREITEM/
// WM_DRAWITEM 转交给处理器，否则渲染异常/缺项。WH_MSGFILTER 钩子是标准做法。
IContextMenu3* g_shell_menu_cm3 = nullptr;
IContextMenu2* g_shell_menu_cm2 = nullptr;

LRESULT CALLBACK ShellMenuMsgHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && lParam != 0) {
        const MSG* msg = reinterpret_cast<const MSG*>(lParam);
        if (msg->message == WM_INITMENUPOPUP || msg->message == WM_MEASUREITEM ||
            msg->message == WM_DRAWITEM) {
            LRESULT handled = 0;
            if (g_shell_menu_cm3 != nullptr) {
                if (g_shell_menu_cm3->HandleMenuMsg2(msg->message, msg->wParam, msg->lParam, &handled) == S_OK) {
                    return handled;
                }
            } else if (g_shell_menu_cm2 != nullptr) {
                if (g_shell_menu_cm2->HandleMenuMsg(msg->message, msg->wParam, msg->lParam) == S_OK) {
                    return 0;
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}


} // namespace

bool AppWindow::ShowSelectedItemShellMenu() {
    const core::LaunchItem* item = FindSelectedItem();
    if (item == nullptr) {
        status_.Warn("请先选择条目");
        return false;
    }
    if (item->target_path.empty()) {
        status_.Warn("目标路径为空");
        return false;
    }

    const std::wstring path_w = ExpandItemTargetPath(*this, item->target_path);

    // 非文件系统目标（URL 等）退回属性页。
    PIDLIST_ABSOLUTE pidl_full = nullptr;
    const HRESULT parse_hr = SHParseDisplayName(path_w.c_str(), nullptr, &pidl_full, 0, nullptr);
    if (FAILED(parse_hr) || pidl_full == nullptr) {
        HINSTANCE instance = ShellExecuteW(m_hWnd, L"properties", path_w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(instance) <= 32) {
            status_.Error("打开资源管理器菜单失败");
            return false;
        }
        status_.Info("已打开属性页");
        return true;
    }

    // 真正的资源管理器右键菜单：SHBindToParent + IContextMenu。
    IShellFolder* parent_folder = nullptr;
    PCUITEMID_CHILD child_pidl = nullptr;
    IContextMenu* context_menu = nullptr;
    HMENU menu = nullptr;
    bool launched = false;

    auto release_all = [&]() {
        if (g_shell_menu_cm3 != nullptr) { g_shell_menu_cm3->Release(); g_shell_menu_cm3 = nullptr; }
        if (g_shell_menu_cm2 != nullptr) { g_shell_menu_cm2->Release(); g_shell_menu_cm2 = nullptr; }
        if (menu != nullptr) {
            DestroyMenu(menu);
            menu = nullptr;
        }
        if (context_menu != nullptr) {
            context_menu->Release();
            context_menu = nullptr;
        }
        if (parent_folder != nullptr) {
            parent_folder->Release();
            parent_folder = nullptr;
        }
        if (pidl_full != nullptr) {
            ILFree(pidl_full);
            pidl_full = nullptr;
        }
    };

    HRESULT hr = SHBindToParent(pidl_full, IID_IShellFolder, reinterpret_cast<void**>(&parent_folder), &child_pidl);
    if (FAILED(hr)) {
        release_all();
        status_.Error("打开资源管理器菜单失败");
        return false;
    }

    hr = parent_folder->GetUIObjectOf(m_hWnd, 1, &child_pidl, IID_IContextMenu, nullptr, reinterpret_cast<void**>(&context_menu));
    if (FAILED(hr)) {
        release_all();
        status_.Error("打开资源管理器菜单失败");
        return false;
    }

    // 自绘动词/动态子菜单需要 IContextMenu2/3 的消息转发（见 ShellMenuMsgHook）。
    if (FAILED(context_menu->QueryInterface(IID_IContextMenu3, reinterpret_cast<void**>(&g_shell_menu_cm3)))) {
        context_menu->QueryInterface(IID_IContextMenu2, reinterpret_cast<void**>(&g_shell_menu_cm2));
    }

    menu = CreatePopupMenu();
    constexpr UINT kScratchFirst = 0x7000;
    constexpr UINT kScratchLast = 0x7FFF;
    hr = context_menu->QueryContextMenu(menu, 0, kScratchFirst, kScratchLast, CMF_NORMAL);
    if (FAILED(hr)) {
        release_all();
        status_.Error("打开资源管理器菜单失败");
        return false;
    }

    POINT invoke_pt{0, 0};
    ::GetCursorPos(&invoke_pt);
    SetForegroundWindow(m_hWnd);
    const HHOOK msg_hook = SetWindowsHookExW(WH_MSGFILTER, ShellMenuMsgHook, nullptr, ::GetCurrentThreadId());
    const UINT command_id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                                           invoke_pt.x, invoke_pt.y, 0, m_hWnd, nullptr);
    if (msg_hook != nullptr) {
        UnhookWindowsHookEx(msg_hook);
    }
    DestroyMenu(menu);
    menu = nullptr;

    if (command_id == 0) {
        release_all();
        return true; // 用户取消，不算失败
    }

    CMINVOKECOMMANDINFOEX invoke{};
    invoke.cbSize = sizeof(invoke);
    invoke.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
    invoke.hwnd = m_hWnd;
    invoke.lpVerb = MAKEINTRESOURCEA(command_id - kScratchFirst);
    invoke.lpVerbW = MAKEINTRESOURCEW(command_id - kScratchFirst);
    invoke.nShow = SW_SHOWNORMAL;
    invoke.ptInvoke = invoke_pt;
    hr = context_menu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&invoke));
    release_all();

    if (FAILED(hr)) {
        status_.Error("执行资源管理器命令失败");
        return false;
    }

    status_.Info("已执行资源管理器命令");
    launched = true;
    return launched;
}

bool AppWindow::CopySelectedItemPath() {
    const core::LaunchItem* item = FindSelectedItem();
    if (item == nullptr) {
        status_.Warn("请先选择条目");
        return false;
    }
    if (item->target_path.empty()) {
        status_.Warn("目标路径为空");
        return false;
    }

    const std::wstring text = ExpandItemTargetPath(*this, item->target_path);
    if (!OpenClipboard(m_hWnd)) {
        status_.Error("复制路径失败");
        return false;
    }

    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL buffer = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (buffer == nullptr) {
        CloseClipboard();
        status_.Error("复制路径失败");
        return false;
    }
    void* ptr = GlobalLock(buffer);
    memcpy(ptr, text.c_str(), bytes);
    GlobalUnlock(buffer);
    SetClipboardData(CF_UNICODETEXT, buffer);
    CloseClipboard();

    status_.Info("路径已复制");
    return true;
}

bool AppWindow::MoveSelectedItemToGroup(const std::string& target_group_id) {
    if (selected_item_id_.empty()) {
        status_.Warn("请先选择条目");
        return false;
    }
    const std::string source_group_id = !selected_item_group_id_.empty() ? selected_item_group_id_ : active_group_id_;
    if (source_group_id.empty()) {
        status_.Warn("源分组缺失");
        return false;
    }
    if (target_group_id == source_group_id) {
        status_.Warn("条目已在目标分组中");
        return false;
    }

    const bool restoring = backend_.IsRecycleBinId(source_group_id);
    std::string error;
    if (!backend_.MoveItem(source_group_id, selected_item_id_, target_group_id, &error)) {
        status_.Error((restoring ? "恢复条目失败：" : "移动条目失败：") + error);
        return false;
    }

    if (restoring) RenderGroups(); // Refresh the bin count and stay here for the next restore.
    RenderItems();
    status_.Info(restoring ? "已恢复到所选分组" : "条目已移动");
    return true;
}

void AppWindow::ExecuteSearchCommand(const std::string& item_id) {
    const auto& settings = backend_.CurrentSettings();
    if (!search_mode_ || search_input_ == nullptr ||
        item_id != SearchController::CommandIdToItemId(search_controller_.GetActiveCommand())) return;
    const auto parsed = core::search_command::Parse(
        launcher::util::WideToUtf8(search_input_->GetText().GetData()), settings.command_mode, settings.search_engine);
    const auto& displayed = search_controller_.GetParsedCommand();
    if (parsed.kind != displayed.kind || parsed.engine != displayed.engine || parsed.keyword != displayed.keyword ||
        parsed.target != displayed.target || parsed.arguments != displayed.arguments || parsed.command != displayed.command) {
        status_.Warn("搜索内容已变化，请重新选择");
        return;
    }
    using core::search_command::Kind;
    if (parsed.kind == Kind::Web) {
        const std::wstring url = launcher::util::Utf8ToWide(core::search_command::Url(parsed));
        const auto result = ShellExecuteW(m_hWnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) status_.Error("打开搜索失败");
        else status_.Info("正在打开网页搜索");
        return;
    }
    if (!settings.command_mode || parsed.kind == Kind::None) return;
    std::wstring target, arguments, preview;
    switch (parsed.kind) {
    case Kind::Run:
        target = launcher::util::Utf8ToWide(parsed.target);
        arguments = launcher::util::Utf8ToWide(parsed.arguments);
        preview = L"运行程序或文件：\n" + target + L"\n\n参数：\n" + (arguments.empty() ? L"（无）" : arguments);
        break;
    case Kind::Shell:
        target = L"cmd.exe";
        arguments = L"/D /K " + launcher::util::Utf8ToWide(parsed.command);
        preview = L"在命令提示符中执行：\n" + launcher::util::Utf8ToWide(parsed.command);
        break;
    case Kind::Cmd: target = L"cmd.exe"; arguments = L"/D"; preview = L"打开命令提示符：\ncmd.exe"; break;
    case Kind::Settings: target = L"ms-settings:"; preview = L"打开 Windows 设置：\nms-settings:"; break;
    case Kind::Shutdown: target = L"shutdown.exe"; arguments = L"/s /t 0"; preview = L"关闭计算机：\nshutdown.exe /s /t 0"; break;
    case Kind::Reboot: target = L"shutdown.exe"; arguments = L"/r /t 0"; preview = L"重启计算机：\nshutdown.exe /r /t 0"; break;
    case Kind::Logoff: target = L"shutdown.exe"; arguments = L"/l /t 0"; preview = L"注销当前用户：\nshutdown.exe /l /t 0"; break;
    case Kind::Screenoff: preview = L"关闭显示器"; break;
    default: return;
    }
    // Resolve built-in tools from the system directory, never the launcher's working directory.
    if (parsed.kind != Kind::Run && (target == L"cmd.exe" || target == L"shutdown.exe")) {
        wchar_t system_dir[MAX_PATH]{};
        const UINT length = ::GetSystemDirectoryW(system_dir, MAX_PATH);
        if (!length || length >= MAX_PATH) {
            status_.Error("无法定位系统目录");
            return;
        }
        target = std::wstring(system_dir) + L"\\" + target;
    }
    preview += L"\n\n确定执行吗？";
    if (MessageBoxW(m_hWnd, preview.c_str(), L"确认执行", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) {
        status_.Info("已取消执行");
        return;
    }
    if (!backend_.CurrentSettings().command_mode) { status_.Warn("命令模式已关闭"); return; }
    if (parsed.kind == Kind::Screenoff) {
        SendMessage(m_hWnd, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
        status_.Info("显示器已关闭");
        return;
    }
    const auto result = ShellExecuteW(m_hWnd, L"open", target.c_str(),
                                      arguments.empty() ? nullptr : arguments.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) status_.Error("执行失败");
    else status_.Info("已执行命令");
}

void AppWindow::EditSeparator(std::string group_id, std::string anchor, bool edit) {
    const auto& groups = backend_.Data().groups;
    const auto group = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.id == group_id; });
    if (group == groups.end() || group->hidden) {
        status_.Warn("请先选择普通分组");
        return;
    }
    auto row = group->items.end();
    if (!anchor.empty()) {
        row = std::find_if(group->items.begin(), group->items.end(), [&](const auto& item) { return item.id == anchor; });
        if (row == group->items.end()) return;
    }
    if (edit && (row == group->items.end() || row->item_type != "separator")) return;
    const int index = static_cast<int>(row - group->items.begin());
    core::ItemInput input;
    input.item_type = "separator";
    if (edit) {
        // Legacy separators may have metadata even though they never launch.
        input.id = anchor;
        input.alias = row->alias;
        input.target_path = row->target_path;
        input.icon_location = row->icon_location;
        input.arguments = row->arguments;
        input.working_dir = row->working_dir;
    } else {
        input.insert_before_id = anchor;
    }
    SeparatorDialog dialog{edit ? launcher::util::Utf8ToWide(row->name) : L"", edit, !anchor.empty()};
    if (::DialogBoxParamW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SEPARATOR), m_hWnd,
                          SeparatorDialog::Proc, reinterpret_cast<LPARAM>(&dialog)) != IDOK) return;
    input.name = launcher::util::WideToUtf8(dialog.title);
    std::string error;
    if (!backend_.UpsertItem(group_id, input, &error)) {
        status_.Error("保存空白项失败：" + error);
        return;
    }
    if (search_mode_) search_controller_.ToggleSearchMode();
    const auto it = std::find(group_ids_.begin(), group_ids_.end(), group_id);
    if (it != group_ids_.end()) SelectGroupByIndex(static_cast<int>(it - group_ids_.begin()));
    ::UpdateWindow(m_hWnd);
    SelectItemByIndex(index);
    status_.Info(edit ? "空白项已更新" : "已插入空白项");
}

void AppWindow::AddPresetSystemItem(UINT command_id) {
    namespace cmd = launcher::constants::command;

    core::ItemInput input;
    switch (command_id) {
    case cmd::kMainNewComputer:
        input.name = "计算机";
        input.target_path = "shell:::{20D04FE0-3AEA-1069-A2D8-08002B30309D}";
        break;
    case cmd::kMainNewControlPanel:
        input.name = "控制面板";
        input.target_path = "shell:::{26EE0668-A00A-44D7-9371-BEB064C98683}";
        break;
    case cmd::kMainNewRecycleBin:
        input.name = "回收站";
        input.target_path = "shell:::{645FF040-5081-101B-9F08-00AA002F954E}";
        break;
    case cmd::kMainNewLogoff:
        input.name = "注销";
        input.target_path = "shutdown";
        input.arguments = "/l";
        break;
    case cmd::kMainNewShutdown:
        input.name = "关机";
        input.target_path = "shutdown";
        input.arguments = "/s /t 0";
        break;
    case cmd::kMainNewReboot:
        input.name = "重启";
        input.target_path = "shutdown";
        input.arguments = "/r /t 0";
        break;
    default:
        return;
    }

    const core::Group* group = FindActiveGroup();
    if (group == nullptr) {
        status_.Warn("请先选择分组");
        return;
    }
    std::string error;
    if (!backend_.UpsertItem(group->id, input, &error)) {
        status_.Error("创建失败：" + error);
        return;
    }
    RenderItems();
    status_.Info(std::string("已创建「") + input.name + "」");
}

void AppWindow::ToggleLayoutLock() {
    core::Settings next = backend_.CurrentSettings();
    next.locked = !next.locked;
    next.lock_position = next.lock_size = next.lock_order = next.locked;
    std::string error;
    if (!backend_.UpdateSettings(next, &error)) {
        status_.Error("保存设置失败：" + error);
        return;
    }
    status_.Info(next.locked ? "已锁定布局（拖动/缩放/重排已禁用）" : "已解除锁定");
}

void AppWindow::ToggleAutoHide() {
    if (!auto_hide_ && !hotkey_registered_ && !tray_.IsAvailable()) {
        status_.Warn("请先启用托盘图标或配置可用的全局热键，以便唤回窗口");
        return;
    }
    core::Settings next = backend_.CurrentSettings();
    next.auto_hide = !next.auto_hide;
    std::string error;
    if (!backend_.UpdateSettings(next, &error)) {
        status_.Error("保存设置失败：" + error);
        return;
    }
    tray_.ResumeAutoHide();
    auto_hide_ = next.auto_hide;
    status_.Info(auto_hide_ ? "已开启失焦隐藏，切到桌面或资源管理器仍可拖入文件" : "自动隐藏已关闭");
}

void AppWindow::ConvertItemPathsMenu(bool to_relative) {
    std::string error;
    const auto plan = backend_.PreviewItemPaths(to_relative, &error);
    if (!plan) { status_.Error("分析失败：" + error); return; }
    if (plan->changes.empty()) { status_.Info("没有需要转换的路径"); return; }
    PreviewDialog view{to_relative ? L"相对路径预览" : L"绝对路径预览",
        std::to_wstring(plan->items) + L" 个条目，" + std::to_wstring(plan->changes.size()) +
        L" 个字段。程序目录：" + std::to_wstring(plan->app_paths) + L"，盘根：" +
        std::to_wstring(plan->drive_paths) + L"。\r\n只改目标、图标和工作目录。转换前自动备份。", {}, L"确认转换"};
    view.details = L"%rp%  =  " + backend_.AppDir().wstring() + L"\r\n%cr%  =  " +
        backend_.AppDir().root_path().wstring() + L"\r\n";
    for (const auto& c : plan->changes) {
        const auto& group = backend_.Data().groups[c.group];
        const auto field = c.field == &core::LaunchItem::target_path ? L"目标" :
            c.field == &core::LaunchItem::icon_location ? L"图标" : L"工作目录";
        view.details += L"\r\n" + launcher::util::Utf8ToWide(group.name + " / " + group.items[c.item].name) +
                        L"  ·  " + field + L"\r\n    " + launcher::util::Utf8ToWide(c.before) +
                        L"\r\n → " + launcher::util::Utf8ToWide(c.after) + L"\r\n";
    }
    if (view.Show(m_hWnd) != IDOK) return;
    const int converted = backend_.ConvertItemPaths(to_relative, &error, &*plan);
    if (converted < 0) {
        status_.Error("路径转换失败：" + error);
        return;
    }
    if (converted == 0) {
        status_.Info("没有可转换的路径");
        return;
    }
    RenderItems();
    status_.Info("已转换 " + std::to_string(converted) + " 个条目"
        + (to_relative ? "（便携模式）" : "（绝对路径）"));
}

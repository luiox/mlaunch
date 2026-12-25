#include "item_edit_window.h"

#include "dpi_helper.h"

#include <windowsx.h>

#include <algorithm>
#include <cctype>

#include "app_window.h"
#include "edit_focus_helper.h"
#include "logger.h"
#include "shell_services.h"
#include "ui_controls.h"
#include "utils/string_util.h"

using namespace DuiLib;

namespace {

constexpr UINT kFocusEditMsg = WM_APP + 0x1A;
// UTF-16 code units, leaving room for the terminator in a Win32 command line.
constexpr UINT kLaunchFieldMaxChars = 32766;

std::string TrimCopy(const std::string& value) {
    auto out = value;
    out.erase(out.begin(), std::find_if(out.begin(), out.end(), [](unsigned char ch) { return !std::isspace(ch); }));
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) {
        out.pop_back();
    }
    return out;
}

CButtonUI* MakeTextButton(LPCTSTR name, LPCTSTR text, int width = 0) {
    // 统一走 appui 工厂（CButtonUI 无状态色属性，必须用 appui::ButtonUI 自绘）。
    return appui::MakeTextButton(name, text, width);
}

CEditUI* MakeInput(LPCTSTR name) {
    auto* input = new CEditUI();
    input->SetName(name);
    input->SetFixedHeight(26);
    input->SetAttribute(_T("bordercolor"), _T("0xFFD2D2D2"));
    input->SetAttribute(_T("bordersize"), _T("1"));
    input->SetAttribute(_T("bkcolor"), _T("0xFFFFFFFF"));
    input->SetAttribute(_T("textpadding"), _T("6,2,6,2"));
    return input;
}

CLabelUI* MakeFieldLabel(LPCTSTR text) {
    auto* label = new CLabelUI();
    label->SetText(text);
    // 即使选用 16px 的字体也能容纳“起始位置”。
    label->SetFixedWidth(68);
    label->SetTextColor(0xFF1A1A1A);
    label->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    return label;
}

} // namespace

ItemEditWindow::ItemEditWindow(AppWindow& owner,
                               bool edit_mode,
                               const std::string& group_id,
                               const std::string& item_id,
                               const core::LaunchItem* initial,
                               DoneCallback on_done)
    : owner_(owner),
      on_done_(std::move(on_done)),
      edit_mode_(edit_mode),
      item_id_(item_id) {
    if (initial != nullptr) {
        initial_name_ = initial->name;
        initial_alias_ = initial->alias;
        initial_target_ = initial->target_path;
        initial_args_ = initial->arguments;
        initial_workdir_ = initial->working_dir;
        icon_location_ = initial->icon_location;
    }
}

LRESULT ItemEditWindow::OnCreate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    m_pm.Init(m_hWnd, GetManagerName(), this);
    appui::SetPaintManagerDpi(m_pm, appui::QueryWindowDpi(m_hWnd));
    appui::SetInterfaceFont(m_pm, owner_.backend().CurrentSettings().font_size);

    const int theme = owner_.backend().CurrentSettings().theme;
    auto* root = BuildFrame(theme);
    form_ = new CVerticalLayoutUI();
    form_->SetName(_T("item_form"));
    form_->SetAttribute(_T("inset"), _T("12,12,12,8"));
    form_->EnableScrollBar(true, true);
    appui::StyleScrollbars(form_);
    form_->SetChildPadding(8);
    root->Add(form_);

    // Keep the full input width even when editing over a narrow launcher.
    auto add_field = [&](LPCTSTR label, LPCTSTR id) {
        auto* row = new CHorizontalLayoutUI();
        row->SetFixedHeight(26);
        row->SetChildPadding(4);
        row->Add(MakeFieldLabel(label));
        auto* input = MakeInput(id);
        row->Add(input);
        form_->Add(row);
        return input;
    };
    name_input_ = add_field(_T("名称"), _T("item_dialog_name_input"));
    alias_input_ = add_field(_T("别名"), _T("item_dialog_alias_input"));

    // 目标行
    auto* target_row = new CHorizontalLayoutUI();
    target_row->SetFixedHeight(26);
    target_row->SetAttribute(_T("childpadding"), _T("4"));
    target_row->Add(MakeFieldLabel(_T("目标")));
    target_input_ = MakeInput(_T("item_dialog_target_input"));
    target_input_->SetMaxChar(kLaunchFieldMaxChars);
    target_row->Add(target_input_);
    target_row->Add(MakeTextButton(_T("item_dialog_browse"), _T("浏览"), 52));
    form_->Add(target_row);

    args_input_ = add_field(_T("参数"), _T("item_dialog_args_input"));
    args_input_->SetMaxChar(kLaunchFieldMaxChars);

    // 起始位置（工作目录）行；留空 = 不指定
    auto* workdir_row = new CHorizontalLayoutUI();
    workdir_row->SetFixedHeight(26);
    workdir_row->SetAttribute(_T("childpadding"), _T("4"));
    workdir_row->Add(MakeFieldLabel(_T("起始位置")));
    workdir_input_ = MakeInput(_T("item_dialog_workdir_input"));
    workdir_input_->SetMaxChar(kLaunchFieldMaxChars);
    workdir_row->Add(workdir_input_);
    workdir_row->Add(MakeTextButton(_T("item_dialog_workdir_browse"), _T("浏览"), 52));
    form_->Add(workdir_row);

    auto* icons = new CHorizontalLayoutUI();
    icons->SetFixedHeight(36);
    icons->SetChildPadding(4);
    icons->SetAttribute(_T("childvalign"), _T("vcenter"));
    icons->Add(MakeFieldLabel(_T("图标")));
    icon_preview_ = new FileIconControl();
    icon_preview_->SetName(_T("item_dialog_icon_preview"));
    icon_preview_->SetFixedWidth(32);
    icon_preview_->SetFixedHeight(32);
    icons->Add(icon_preview_);
    icons->Add(MakeTextButton(_T("item_dialog_icon_default"), _T("默认图标")));
    icons->Add(MakeTextButton(_T("item_dialog_icon_change"), _T("修改图标")));
    form_->Add(icons);
    auto* hint = new CLabelUI();
    hint->SetText(_T("%rp% 程序目录    %cr% 所在盘根目录"));
    hint->SetFixedHeight(21);
    hint->SetFont(1);
    hint->SetTextColor(0xFF586575);
    hint->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    form_->Add(hint);
    root->Add(appui::MakeDialogActions(_T("item_dialog_ok"), _T("item_dialog_cancel"), theme));

    m_pm.AttachDialog(root);
    m_pm.AddNotifier(this);
    m_pm.AddTranslateAccelerator(this);

    name_input_->SetText(launcher::util::Utf8ToWide(initial_name_).c_str());
    alias_input_->SetText(launcher::util::Utf8ToWide(initial_alias_).c_str());
    target_input_->SetText(launcher::util::Utf8ToWide(initial_target_).c_str());
    args_input_->SetText(launcher::util::Utf8ToWide(initial_args_).c_str());
    workdir_input_->SetText(launcher::util::Utf8ToWide(initial_workdir_).c_str());
    RefreshIcon();

    bHandled = TRUE;
    return 0;
}

void ItemEditWindow::CreateAndShow(HWND owner_hwnd) {
    ShowPopup(owner_hwnd, edit_mode_ ? _T("编辑项目") : _T("新建项目"), 354);
}

void ItemEditWindow::RefreshIcon() {
    if (icon_preview_ == nullptr || target_input_ == nullptr) {
        return;
    }
    core::LaunchItem probe;
    probe.item_type = "app";
    probe.target_path = launcher::util::WideToUtf8(target_input_->GetText().GetData());
    probe.icon_location = icon_location_;
    icon_preview_->SetIconPath(launcher::util::Utf8ToWide(owner_.IconSourceForItem(probe)));
    m_pm.NeedUpdate();
}

void ItemEditWindow::Confirm() {
    const std::string name = TrimCopy(launcher::util::WideToUtf8(name_input_->GetText().GetData()));
    const std::string alias = TrimCopy(launcher::util::WideToUtf8(alias_input_->GetText().GetData()));
    const std::string target = TrimCopy(launcher::util::WideToUtf8(target_input_->GetText().GetData()));
    const std::string args = launcher::util::WideToUtf8(args_input_->GetText().GetData());
    const std::string workdir = TrimCopy(launcher::util::WideToUtf8(workdir_input_->GetText().GetData()));

    if (name.empty()) {
        ::MessageBoxW(m_hWnd, L"名称不能为空", L"MLaunch", MB_ICONWARNING);
        return;
    }
    if (target.empty()) {
        ::MessageBoxW(m_hWnd, L"目标不能为空", L"MLaunch", MB_ICONWARNING);
        return;
    }

    if (on_done_) {
        auto done = std::move(on_done_);
        on_done_ = nullptr;
        done(true, item_id_, name, alias, target, args, icon_location_, workdir);
    }
    Close();
}

void ItemEditWindow::CycleInputFocus() {
    // 不依赖 manager 的 m_pFocus（PreMessageHandler 会抢先 SetNextTabControl），
    // 用窗口内索引确定性轮换：名称 → 别名 → 目标 → 参数 → 起始位置。
    DuiLib::CEditUI* order[] = {name_input_, alias_input_, target_input_, args_input_, workdir_input_};
    focus_index_ = (focus_index_ + ((::GetKeyState(VK_SHIFT) & 0x8000) ? 4 : 1)) % 5;
    appui::RevealControl(form_, order[focus_index_]);
    const HWND native_edit = appui::FocusNativeEdit(order[focus_index_]);
    if (native_edit != nullptr) {
        // Windows 惯例：Tab 进入字段时全选现有内容。
        ::SendMessageW(native_edit, EM_SETSEL, 0, -1);
    }
}

LRESULT ItemEditWindow::HandleCustomMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    if (uMsg == WM_ACTIVATE && LOWORD(wParam) != WA_INACTIVE) {
        // 激活序列尚未结束（随后还有系统 WM_SETFOCUS 抢回焦点），
        // 延迟到自定义消息里再聚焦原生 EDIT。
        ::PostMessage(m_hWnd, kFocusEditMsg, 0, 0);
    }
    if (uMsg == kFocusEditMsg) {
        // 原生 EDIT 子窗口失焦后会被销毁，
        // 重新激活时需重建并把 Win32 焦点交给它，否则键盘输入进不来。
        ::UpdateWindow(m_hWnd);
        CEditUI* order[] = {name_input_, alias_input_, target_input_, args_input_, workdir_input_};
        appui::RevealControl(form_, order[focus_index_]);
        appui::FocusNativeEdit(order[focus_index_]);
        bHandled = TRUE;
        return 0;
    }
    if (uMsg == appui::kCycleFocusMsg) {
        // 子类化 EDIT 内按 Tab 转发来的焦点轮换请求。
        CycleInputFocus();
        bHandled = TRUE;
        return 0;
    }
    if (uMsg == WM_CHAR && wParam != VK_RETURN && wParam != VK_ESCAPE) {
        // 字符到达顶层窗口 = 原生 EDIT 没拿到 Win32 焦点（正常时字符直接进 EDIT）。
        // 尽力转交，避免键盘输入丢失。
        CEditUI* order[] = {name_input_, alias_input_, target_input_, args_input_, workdir_input_};
        HWND native_edit = appui::FocusNativeEdit(order[focus_index_]);
        if (native_edit != nullptr) {
            ::SendMessage(native_edit, WM_CHAR, wParam, lParam);
            bHandled = TRUE;
            return 0;
        }
    }
    if (uMsg == WM_KEYDOWN) {
        if (wParam == VK_TAB) {
            // 焦点不在原生 EDIT 内时 Tab 直接到达顶层窗口。
            CycleInputFocus();
            bHandled = TRUE;
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            Close();
            bHandled = TRUE;
            return 0;
        }
        if (wParam == VK_RETURN) {
            Confirm();
            bHandled = TRUE;
            return 0;
        }
    }

    if (uMsg == WM_LBUTTONDOWN) {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        CControlUI* clicked = m_pm.FindControl(pt);
        CEditUI* order[] = {name_input_, alias_input_, target_input_, args_input_, workdir_input_};
        for (int i = 0; i < 5; ++i) {
            if (clicked == order[i]) { focus_index_ = i; break; }
        }
    }

    return PopupWindow::HandleCustomMessage(uMsg, wParam, lParam, bHandled);
}

void ItemEditWindow::Notify(TNotifyUI& msg) {
    appui::InstallEditKeys(msg);
    if (_tcscmp(msg.sType, DUI_MSGTYPE_RETURN) == 0) {
        // 原生 EDIT 内按 Enter 时由 CEditWndWin32 转发 RETURN 通知。
        Confirm();
        return;
    }
    if (_tcscmp(msg.sType, DUI_MSGTYPE_CLICK) == 0 && msg.pSender != nullptr) {
        const CDuiString name = msg.pSender->GetName();
        if (name == _T("item_dialog_ok")) {
            Confirm();
            return;
        }
        if (name == _T("popup_close") || name == _T("item_dialog_cancel")) {
            Close();
            return;
        }
        if (name == _T("item_dialog_workdir_browse")) {
            const std::wstring folder = core::PickFolderPath(m_hWnd);
            if (!folder.empty()) {
                workdir_input_->SetText(folder.c_str());
            }
            return;
        }
        if (name == _T("item_dialog_browse")) {
            const std::wstring file = core::PickOpenPath(m_hWnd, L"可执行文件 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0");
            if (!file.empty()) {
                target_input_->SetText(file.c_str());
                RefreshIcon();
            }
            return;
        }
        if (name == _T("item_dialog_icon_default")) {
            icon_location_ = launcher::util::WideToUtf8(target_input_->GetText().GetData());
            RefreshIcon();
            return;
        }
        if (name == _T("item_dialog_icon_change")) {
            const std::wstring file = core::PickOpenPath(m_hWnd, L"图标来源 (*.ico;*.exe;*.dll)\0*.ico;*.exe;*.dll\0所有文件 (*.*)\0*.*\0");
            if (!file.empty()) {
                icon_location_ = launcher::util::WideToUtf8(file);
                RefreshIcon();
            }
            return;
        }
    }

    if (_tcscmp(msg.sType, DUI_MSGTYPE_TEXTCHANGED) == 0 && msg.pSender != nullptr &&
        msg.pSender->GetName() == _T("item_dialog_target_input")) {
        RefreshIcon();
    }
}

LRESULT ItemEditWindow::TranslateAccelerator(MSG* msg) {
    if (!msg || msg->message != WM_KEYDOWN || ::GetAncestor(msg->hwnd, GA_ROOT) != m_hWnd) return S_FALSE;
    if (msg->wParam == VK_ESCAPE) Close();
    else if (msg->wParam == VK_TAB) CycleInputFocus();
    else return S_FALSE;
    return S_OK;
}

void ItemEditWindow::OnFinalMessage(HWND hWnd) {
    m_pm.RemoveTranslateAccelerator(this);
    if (on_done_) on_done_(false, item_id_, {}, {}, {}, {}, {}, {});
    WindowImplBase::OnFinalMessage(hWnd);
    delete this;
}

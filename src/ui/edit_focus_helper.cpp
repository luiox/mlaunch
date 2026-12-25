#include "edit_focus_helper.h"

using namespace DuiLib;

namespace appui {

namespace {

constexpr wchar_t kOldProcProp[] = L"MLaunchOldEditProc";

LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WNDPROC old_proc = reinterpret_cast<WNDPROC>(::GetPropW(hwnd, kOldProcProp));
    if (old_proc == nullptr) {
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    if (msg == WM_CHAR && wParam == 0x01) {
        // Ctrl+A 以控制字符形态到达（IME 开启时 WM_KEYDOWN 是 VK_PROCESSKEY）。
        ::SendMessageW(hwnd, EM_SETSEL, 0, -1);
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        if (wParam == 'A' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            ::SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
        if (wParam == VK_TAB) {
            // 焦点在原生 EDIT 内时键不会到顶层窗口，这里代为转发轮换请求。
            HWND dialog = ::GetParent(hwnd);
            if (dialog != nullptr) {
                ::PostMessageW(dialog, kCycleFocusMsg, 0, 0);
            }
            return 0;
        }
    }
    if (msg == WM_NCDESTROY) {
        ::RemovePropW(hwnd, kOldProcProp);
        return ::CallWindowProcW(old_proc, hwnd, msg, wParam, lParam);
    }
    return ::CallWindowProcW(old_proc, hwnd, msg, wParam, lParam);
}

void SubclassNativeEdit(HWND native_edit) {
    if (native_edit == nullptr || ::GetPropW(native_edit, kOldProcProp) != nullptr) {
        return;
    }
    WNDPROC old_proc = reinterpret_cast<WNDPROC>(
        ::SetWindowLongPtrW(native_edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditSubclassProc)));
    if (old_proc != nullptr && !::SetPropW(native_edit, kOldProcProp, reinterpret_cast<HANDLE>(old_proc))) {
        ::SetWindowLongPtrW(native_edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old_proc));
    }
}

} // namespace

HWND FocusNativeEdit(CEditUI* input) {
    if (!input || !input->IsVisible() || !input->IsEnabled()) return nullptr;
    input->SetFocus();
    // The previous editor can still exist until its deferred close is dispatched.
    HWND edit = input->GetNativeEditWindow();
    if (!edit || ::GetFocus() != edit) return nullptr;
    SubclassNativeEdit(edit);
    return edit;
}

void InstallEditKeys(const TNotifyUI& msg) {
    if (msg.pSender && msg.sType == DUI_MSGTYPE_SETFOCUS) {
        auto* input = static_cast<CEditUI*>(msg.pSender->GetInterface(DUI_CTR_EDIT));
        if (input) SubclassNativeEdit(input->GetNativeEditWindow());
    }
}

} // namespace appui

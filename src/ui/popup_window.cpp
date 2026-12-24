#include "popup_window.h"
#include "dpi_helper.h"
#include "window_layout.h"
#include <windowsx.h>

namespace appui {
using namespace DuiLib;
namespace {
class CloseButton final : public ButtonUI {
    void PaintStatusImage(UIRender* render) override {
        ButtonUI::PaintStatusImage(render);
        const int x = (m_rcItem.left + m_rcItem.right) / 2;
        const int y = (m_rcItem.top + m_rcItem.bottom) / 2;
        const int radius = m_pManager->GetDPIObj()->ScaleInt(5);
        const int stroke = m_pManager->GetDPIObj()->ScaleInt(1);
        const DWORD ink = IsHotState() || IsPushedState() ? 0xFFFFFFFF : 0xFF5B6570;
        render->DrawLine(x - radius, y - radius, x + radius, y + radius, stroke, ink);
        render->DrawLine(x - radius, y + radius, x + radius, y - radius, stroke, ink);
    }
};
} // namespace

void PopupWindow::ShowPopup(HWND owner, LPCTSTR title, int logical_height) {
    const UINT dpi = QueryWindowDpi(owner);
    RECT anchor{};
    if (owner && !::IsIconic(owner)) ::GetWindowRect(owner, &anchor);
    width_ = PopupWidth(::MulDiv(anchor.right - anchor.left, 96, dpi));
    height_ = logical_height;
    title_ = title;
    // Keep a real frame for DWM like the main window. No resize grips, maximize
    // box or second CS_DROPSHADOW; the one-pixel border also works without DWM.
    if (!Create(owner, title, WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                WS_EX_TOOLWINDOW, anchor.left, anchor.top, ::MulDiv(width_, dpi, 96),
                ::MulDiv(height_, dpi, 96))) return;
    SetPaintManagerDpi(m_pm, dpi);
    PlaceDialog(m_hWnd, owner, dpi, width_, height_);
    EnableWindowShadow(m_hWnd);
    ::ShowWindow(m_hWnd, SW_SHOW);
    ::SetForegroundWindow(m_hWnd);
    ::UpdateWindow(m_hWnd);
}

CVerticalLayoutUI* PopupWindow::BuildFrame(int theme) {
    auto* root = new FramedLayout<CVerticalLayoutUI>();
    root->SetBkColor(0xFFFFFFFF);
    root->Add(MakeDialogTitle(_T("popup_title"), _T("popup_caption"), title_, _T("popup_close"), theme));
    return root;
}

TitleBarUI* MakeDialogTitle(LPCTSTR name, LPCTSTR label_name, LPCTSTR text, LPCTSTR close_name, int theme) {
    auto* bar = new TitleBarUI();
    bar->SetName(name);
    bar->SetBkColor(Colors(theme).panel);
    auto* label = new CLabelUI();
    label->SetName(label_name);
    label->SetText(text);
    label->SetTextColor(0xFF1A1A1A);
    label->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    bar->Add(label);
    auto* close = new CloseButton();
    close->SetName(close_name);
    close->SetToolTip(_T("关闭"));
    close->SetFixedWidth(40);
    close->SetStateColors(0, 0xFFD03942, 0xFFAD2029);
    bar->Add(close);
    return bar;
}

void StylePrimaryButton(ButtonUI* primary, int theme) {
    primary->SetTextColor(0xFFFFFFFF);
    primary->SetStateColors(Colors(theme).accent, theme == 2 ? 0xFF05674F : 0xFF145DAA,
                            theme == 2 ? 0xFF06543F : 0xFF104680);
}

CHorizontalLayoutUI* MakeDialogActions(LPCTSTR ok, LPCTSTR cancel, int theme) {
    auto* footer = new CHorizontalLayoutUI();
    footer->SetFixedHeight(50);
    footer->SetAttribute(_T("inset"), _T("12,10,12,10"));
    footer->SetAttribute(_T("childalign"), _T("right"));
    footer->SetAttribute(_T("childpadding"), _T("8"));
    footer->SetBkColor(0xFFF6F7F9);
    auto* primary = static_cast<ButtonUI*>(MakeTextButton(ok, _T("确定"), 80));
    StylePrimaryButton(primary, theme);
    footer->Add(primary);
    footer->Add(MakeTextButton(cancel, _T("取消"), 80));
    return footer;
}

LRESULT PopupWindow::OnNcHitTest(UINT, WPARAM, LPARAM lp, BOOL& handled) {
    handled = TRUE;
    POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ::ScreenToClient(m_hWnd, &point);
    if (m_pm.GetRoot()) {
        auto* title = m_pm.FindControl(_T("popup_title"));
        auto* close = m_pm.FindControl(_T("popup_close"));
        if (title && close) {
            const RECT bar = title->GetPos(), button = close->GetPos();
            if (::PtInRect(&bar, point) && !::PtInRect(&button, point)) return HTCAPTION;
        }
    }
    return HTCLIENT;
}

LRESULT PopupWindow::OnSysCommand(UINT msg, WPARAM wp, LPARAM lp, BOOL& handled) {
    if ((wp & 0xfff0) == SC_SIZE || (wp & 0xfff0) == SC_MAXIMIZE) {
        handled = TRUE;
        return 0;
    }
    return WindowImplBase::OnSysCommand(msg, wp, lp, handled);
}

LRESULT PopupWindow::HandleCustomMessage(UINT msg, WPARAM wp, LPARAM lp, BOOL& handled) {
    if (msg == WM_DPICHANGED && lp && LOWORD(wp)) {
        SetPaintManagerDpi(m_pm, LOWORD(wp));
        PlaceDialog(m_hWnd, nullptr, LOWORD(wp), width_, height_, reinterpret_cast<const RECT*>(lp));
        handled = TRUE;
        return 0;
    }
    if (msg == WM_DWMCOMPOSITIONCHANGED) EnableWindowShadow(m_hWnd);
    if (msg == WM_DISPLAYCHANGE || (msg == WM_SETTINGCHANGE && wp == SPI_SETWORKAREA)) {
        RECT rect{};
        if (::GetWindowRect(m_hWnd, &rect))
            PlaceDialog(m_hWnd, nullptr, QueryWindowDpi(m_hWnd), width_, height_, &rect);
    }
    handled = FALSE;
    return 0;
}
} // namespace appui

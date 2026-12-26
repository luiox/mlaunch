#include "ui_controls.h"
#include <algorithm>
#include <gdiplus.h>

using namespace DuiLib;

namespace appui {

const Theme& GetTheme() {
    static const Theme theme{};
    return theme;
}

const Palette& Colors(int theme) {
    static constexpr Palette palettes[] = {
        {0xFFE6E6E6, 0xFFDCDCDC, 0xFFD2D2D2, 0xFFF5F5F5, 0xFFE0E0E0, 0xFF1A73E8},
        {0xFFEAF2FC, 0xFFDBE9FA, 0xFFC4DDF9, 0xFFF0F6FF, 0xFFDCEBFF, 0xFF1865B5},
        {0xFFE6F3EF, 0xFFD7EBE5, 0xFFBCE3D7, 0xFFEFF9F6, 0xFFD4F1E7, 0xFF087960},
    };
    return palettes[theme >= 0 && theme <= 2 ? theme : 0];
}

void SetInterfaceFont(CPaintManagerUI& manager, int size) {
#ifdef MLAUNCH_XP
    // XP does not ship YaHei. Follow the system's localized dialog font mapping.
    constexpr auto face = _T("MS Shell Dlg");
#else
    constexpr auto face = _T("微软雅黑");
#endif
    manager.SetDefaultFont(face, size, false, false, false, false);
    manager.AddFont(1, face, (std::max)(11, size - 2), false, false, false);
}

void ButtonUI::SetStateColors(DWORD normal, DWORD hot, DWORD pushed) {
    normal_color_ = normal;
    hot_color_ = hot;
    pushed_color_ = pushed;
}

void ButtonUI::SetActive(bool active) {
    if (active_ == active) {
        return;
    }
    active_ = active;
    Invalidate();
}

void ButtonUI::PaintStatusImage(DuiLib::UIRender* pRender) {
    DWORD color = normal_color_;
    if (active_ && pushed_color_ != 0) {
        color = pushed_color_;
    } else if (IsPushedState() && pushed_color_ != 0) {
        color = pushed_color_;
    } else if (IsHotState() && hot_color_ != 0) {
        color = hot_color_;
    }
    if (color != 0) {
        pRender->DrawColor(m_rcItem, DuiLib::CDuiSize(0, 0), color);
    }
    CButtonUI::PaintStatusImage(pRender);
}

CButtonUI* MakeTextButton(LPCTSTR name, LPCTSTR text, int width) {
    auto* button = new ButtonUI();
    button->SetName(name);
    button->SetText(text);
    if (width > 0) {
        button->SetFixedWidth(width);
    }
    button->SetFixedHeight(28);
    // 与主窗统一体系：常态 E6E6E6，悬停/按下 D5D5D5，无边框。
    button->SetStateColors(0xFFE6E6E6, 0xFFD5D5D5, 0xFFD5D5D5);
    button->SetTextColor(0xFF1A1A1A);
    button->SetAttribute(_T("bordercolor"), _T("0x00000000"));
    button->SetAttribute(_T("bordersize"), _T("0"));
    return button;
}

CheckBoxUI::CheckBoxUI() {
    SetFixedHeight(26);
    SetTextColor(0xFF1A1A1A);
    SetStateColors(0x00000000, 0x00000000, 0x00000000);
    SetAttribute(_T("bordercolor"), _T("0x00000000"));
    SetAttribute(_T("bordersize"), _T("0"));
    // 文本让位勾选盒（盒 14px + 8px 间距）。
    SetAttribute(_T("textpadding"), _T("22,0,4,0"));
    SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void CheckBoxUI::SetChecked(bool checked) {
    if (checked_ == checked) {
        return;
    }
    checked_ = checked;
    Invalidate();
}

bool CheckBoxUI::Activate() {
    if (!ButtonUI::Activate()) {
        return false;
    }
    checked_ = !checked_;
    Invalidate();
    return true;
}

void CheckBoxUI::PaintStatusImage(DuiLib::UIRender* pRender) {
    ButtonUI::PaintStatusImage(pRender);

    // 勾选盒按 DPI 缩放（14 为 96 基准逻辑像素），对勾端点按盒尺寸比例定位，
    // 否则高 DPI 下盒子相对缩放后的文字显小。
    auto* dpi = (m_pManager != nullptr) ? m_pManager->GetDPIObj() : nullptr;
    const int box_size = (dpi != nullptr) ? dpi->ScaleInt(14) : 14;
    const int stroke = (dpi != nullptr) ? dpi->ScaleInt(2) : 2;
    const int border = (dpi != nullptr) ? dpi->ScaleInt(1) : 1;
    const int cy = (m_rcItem.top + m_rcItem.bottom) / 2;
    const DuiLib::CDuiRect box{m_rcItem.left, cy - box_size / 2, m_rcItem.left + box_size, cy + box_size / 2};
    const bool hot = IsHotState() || IsPushedState();
    pRender->DrawColor(box, DuiLib::CDuiSize(0, 0), checked_ ? accent_ : 0xFFFFFFFF);
    pRender->DrawRect(box, border, checked_ ? accent_ : (hot ? 0xFF8A8A8A : 0xFFB8B8B8));
    if (checked_) {
        // 白色对勾（两段线，短撇 + 长捺），端点为 14 基准盒内的比例坐标。
        pRender->DrawLine(box.left + box_size * 3 / 14, box.top + box_size * 8 / 14,
                          box.left + box_size * 6 / 14, box.top + box_size * 10 / 14, stroke, 0xFFFFFFFF);
        pRender->DrawLine(box.left + box_size * 6 / 14, box.top + box_size * 10 / 14,
                          box.left + box_size * 11 / 14, box.top + box_size * 3 / 14, stroke, 0xFFFFFFFF);
    }
}

IconButtonUI::IconButtonUI(Glyph glyph) : glyph_(glyph) {
    const Theme& theme = GetTheme();
    SetText(_T(""));
    // 三个顶栏按钮统一等大正方形，常态透明，悬停才显示灰底。
    SetFixedWidth(30);
    SetFixedHeight(30);
    SetTextColor(theme.text);
    SetStateColors(0x00000000, 0xFFD0D0D0, 0xFFC4C4C4);
    SetAttribute(_T("bordercolor"), theme.border_color);
    SetAttribute(_T("bordersize"), theme.border_zero);
}

void IconButtonUI::PaintStatusImage(UIRender* render) {
    ButtonUI::PaintStatusImage(render);
    DrawGlyph(render, IsHotState() || IsPushedState() ? 0xFF20262D : 0xFF4C545E);
}

void IconButtonUI::DrawGlyph(UIRender* render, DWORD color) {
    // Work in device pixels. Snap the horizontal bars to whole pixels; smooth
    // only the curves and diagonals, with no intermediate scaled bitmap.
    auto* dpi = m_pManager->GetDPIObj();
    const int x = (m_rcItem.left + m_rcItem.right) / 2;
    const int y = (m_rcItem.top + m_rcItem.bottom) / 2;
    const float scale = dpi->GetDPI() / 96.0f;
    if (glyph_ == Glyph::Menu) {
        const int half = ::MulDiv(7, dpi->GetDPI(), 96);
        const int stroke = ::MulDiv(2, dpi->GetDPI(), 96);
        const int step = ::MulDiv(5, dpi->GetDPI(), 96);
        for (int i = -1; i <= 1; ++i) {
            const int top = y + i * step - stroke / 2;
            render->DrawColor(CDuiRect(x - half, top, x + half, top + stroke), CDuiSize(0, 0), color);
        }
        return;
    }
    // The Win32 paint manager owns GDI+ startup/shutdown.
    Gdiplus::Graphics graphics(render->GetDC());
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    graphics.TranslateTransform(static_cast<float>(x), static_cast<float>(y));
    graphics.ScaleTransform(scale, scale);
    Gdiplus::Pen pen(Gdiplus::Color(color), 2.0f);
    pen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapFlat);
    if (glyph_ == Glyph::Close) {
        graphics.DrawLine(&pen, -5.0f, -5.0f, 5.0f, 5.0f);
        graphics.DrawLine(&pen, -5.0f, 5.0f, 5.0f, -5.0f);
    } else {
        graphics.DrawEllipse(&pen, -6.0f, -6.0f, 10.0f, 10.0f);
        graphics.DrawLine(&pen, 2.6f, 2.6f, 6.0f, 6.0f);
    }
}

GroupListUI::GroupListUI() {
    const Theme& theme = GetTheme();
    // 对齐参考图采样：分组区 E6E6E6 灰底，选中条 D2D2D2（与顶栏同灰阶体系）。
    SetBkColor(theme.panel);
    auto* list_info = GetListInfo();
    list_info->SetItemBkColor(0x00000000);
    list_info->SetSelectedItemBkColor(0xFFD2D2D2);
    list_info->SetHotItemBkColor(0xFFDCDCDC);
    SetAttribute(_T("bordercolor"), theme.list_border_color);
    SetAttribute(_T("bordersize"), theme.border_zero);
    // 参考图选中条右缘与条目区之间留 1px 背景缝隙（条带宽 = 面板宽 - 1）。
    SetAttribute(_T("inset"), _T("0,0,1,0"));
    // CListUI 默认带 Header，占位会造成顶部“空白条”，此处强制隐藏。
    if (GetHeader() != nullptr) {
        GetHeader()->SetVisible(false);
    }
    SetChildPadding(0);
}

ItemListUI::ItemListUI() {
    const Theme& theme = GetTheme();
    SetBkColor(theme.white);
    auto* list_info = GetListInfo();
    list_info->SetItemBkColor(0x00000000);
    list_info->SetSelectedItemBkColor(0xFFE0E0E0);
    list_info->SetHotItemBkColor(0xFFF5F5F5);
    SetAttribute(_T("bordercolor"), theme.border_color);
    SetAttribute(_T("bordersize"), theme.border_zero);
    SetAttribute(_T("inset"), theme.inset_zero);
    // 搜索结果与启动项共用该列表，同样去掉默认 Header 占位。
    if (GetHeader() != nullptr) {
        GetHeader()->SetVisible(false);
    }
    SetChildPadding(0);
}

void ItemListUI::SetPos(CDuiRect rc, bool invalidate) {
    CListUI::SetPos(rc, invalidate);
    // Restore only after the new scroll range exists, before painting the first
    // frame. Forcing UpdateWindow here would flash the top of the list on Esc.
    if (pending_scroll_ < 0) return;
    const int y = (std::min)(pending_scroll_, static_cast<int>(GetScrollRange().cy));
    pending_scroll_ = -1;
    if (GetScrollPos().cy != y) SetScrollPos(CDuiSize(0, y), false);
}

SearchBoxUI::SearchBoxUI() {
    const Theme& theme = GetTheme();
    SetFixedHeight(30);
    SetFont(1);
    SetTextColor(theme.text);
    // 对齐 VB6 原版：Search.UserControl 底色 D2D2D2（由 search_bar 容器承担），
    // Text1 为默认白底无边框 TextBox——输入区自身白底。
    // 不设置 nativebkcolor——该路径的画刷会让原生 EDIT 背景变黑，且原文本框本就是白底。
    SetBkColor(0xFFFFFFFF);
    SetAttribute(_T("bordercolor"), _T("0xFFFFFFFF"));
    SetAttribute(_T("bordersize"), _T("0"));
    SetAttribute(_T("textpadding"), _T("8,4,8,4"));
}

TitleBarUI::TitleBarUI() {
    const Theme& theme = GetTheme();
    SetName(_T("top_bar"));
    SetFixedHeight(35);
    SetBkColor(theme.panel);
    // 按钮在顶栏内垂直居中，标题拉伸占满整行。
    SetAttribute(_T("childvalign"), _T("vcenter"));
    SetAttribute(_T("childpadding"), _T("0"));
    SetAttribute(_T("inset"), theme.title_inset);
    SetAttribute(_T("bordercolor"), theme.border_color);
    SetAttribute(_T("bordersize"), theme.title_border_size);
}

bool GroupRowUI::DoPaint(DuiLib::UIRender* pRender, const DuiLib::CDuiRect& rcPaint, DuiLib::CControlUI* pStopControl) {
    const bool handled = CListContainerElementUI::DoPaint(pRender, rcPaint, pStopControl);
    if (IsSelected()) {
        if (theme_ == 0) pRender->DrawRect(m_rcItem, 1, 0xFFCDCDCD);
        else {
            auto marker = m_rcItem;
            marker.right = marker.left + m_pManager->GetDPIObj()->ScaleInt(3);
            pRender->DrawColor(marker, CDuiSize(0, 0), Colors(theme_).accent);
        }
    }
    return handled;
}

void StyleScrollbars(DuiLib::CContainerUI* container, DWORD background) {
    for (auto* bar : {container->GetVerticalScrollBar(), container->GetHorizontalScrollBar()}) {
        if (!bar) continue;
        bar->SetBkColor(background);
        bar->SetSlimThumb(true);
    }
}

} // namespace appui

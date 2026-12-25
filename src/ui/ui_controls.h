#pragma once

#include <UIlib.h>

namespace appui {

struct Theme {
    // VB6 原版使用窗口文字色（近黑），浅灰会显得笔画细。
    DWORD text = 0xFF1A1A1A;
    DWORD panel = 0xFFE6E6E6;
    DWORD white = 0xFFFFFFFF;
    DWORD border = 0xFFD2D2D2;
    DWORD list_border = 0xFFCFD7E0;
    LPCTSTR border_color = _T("0xFFD2D2D2");
    LPCTSTR list_border_color = _T("0xFFCFD7E0");
    // 顶栏图标按钮：常态透明，悬停/按下才出现灰底（对齐 Poner 行为）。
    LPCTSTR icon_btn_normal = _T("0x00000000");
    LPCTSTR icon_btn_hot = _T("0xFFD0D0D0");
    LPCTSTR icon_btn_pushed = _T("0xFFC4C4C4");
    LPCTSTR border_zero = _T("0");
    LPCTSTR border_one = _T("1");
    LPCTSTR inset_zero = _T("0,0,0,0");
    LPCTSTR title_inset = _T("12,0,0,0");
    LPCTSTR title_border_size = _T("0,0,0,0");
    LPCTSTR search_padding = _T("6,2,6,2");
};

const Theme& GetTheme();

struct Palette {
    DWORD panel, group_hot, group_selected, item_hot, item_selected, accent;
};
const Palette& Colors(int theme);
void SetInterfaceFont(DuiLib::CPaintManagerUI& manager, int size);

// 此 fork 的 CButtonUI 状态色只能走图片（normalbkcolor 等属性不存在，
// 会被静默忽略导致按钮无底色），这里在 PaintStatusImage 里按状态自绘纯色。
class ButtonUI : public DuiLib::CButtonUI {
public:
    LPCTSTR GetClass() const override { return _T("AppButton"); }
    void SetStateColors(DWORD normal, DWORD hot, DWORD pushed);
    // 粘滞按下态（如搜索模式下的放大镜）：激活期间恒显示 pushed 色，直到再次关闭。
    void SetActive(bool active);
    bool IsActive() const { return active_; }

protected:
    void PaintStatusImage(DuiLib::UIRender* pRender) override;

private:
    DWORD normal_color_ = 0x00000000;
    DWORD hot_color_ = 0x00000000;
    DWORD pushed_color_ = 0x00000000;
    bool active_ = false;
};

// 主体系文本按钮：E6E6E6 常态 / D5D5D5 悬停按下，无边框，高 28。
DuiLib::CButtonUI* MakeTextButton(LPCTSTR name, LPCTSTR text, int width = 0);

// 自绘复选框：此 fork 的 CCheckBoxUI 勾选态依赖图片资源，无资源时不可见。
// 14px 边框盒 + 勾选蓝底白对勾；点击自切换并发 CLICK 通知（宿主读 IsChecked）。
class CheckBoxUI : public ButtonUI {
public:
    CheckBoxUI();
    LPCTSTR GetClass() const override { return _T("AppCheckBox"); }
    void SetChecked(bool checked);
    void SetAccent(DWORD color) { accent_ = color; }
    bool IsChecked() const { return checked_; }

protected:
    bool Activate() override;
    void PaintStatusImage(DuiLib::UIRender* pRender) override;

private:
    DWORD accent_ = 0xFF1A73E8;
    bool checked_ = false;
};

class IconButtonUI : public ButtonUI {
public:
    enum class Glyph { Search, Menu, Close };
    explicit IconButtonUI(Glyph glyph);
    LPCTSTR GetClass() const override { return _T("AppIconButton"); }

protected:
    void PaintStatusImage(DuiLib::UIRender* render) override;
    void DrawGlyph(DuiLib::UIRender* render, DWORD color);

private:
    Glyph glyph_;
};

class GroupListUI : public DuiLib::CListUI {
public:
    GroupListUI();
    LPCTSTR GetClass() const override { return _T("AppGroupList"); }
};

class ItemListUI : public DuiLib::CListUI {
public:
    ItemListUI();
    void SetPos(DuiLib::CDuiRect rc, bool invalidate = true) override;
    void ScrollAfterLayout(int y) { pending_scroll_ = y; }
    LPCTSTR GetClass() const override { return _T("AppItemList"); }

private:
    int pending_scroll_ = -1;
};

// 分组行：参考图选中条为 D2D2D2 填充 + 四周 1px CDCDCD 描边，
// 列表级 item 背景只能填色，描边在行自身 DoPaint 末尾补画（盖过子控件）。
class GroupRowUI : public DuiLib::CListContainerElementUI {
public:
    explicit GroupRowUI(int theme) : theme_(theme) {}
    LPCTSTR GetClass() const override { return _T("AppGroupRow"); }
private:
    int theme_;

protected:
    bool DoPaint(DuiLib::UIRender* pRender, const DuiLib::CDuiRect& rcPaint, DuiLib::CControlUI* pStopControl) override;
};

// Paint the outer hairline after children so a white list or a full-height
// scrollbar cannot cover it. One device pixel even at high scaling.
template<class Layout>
class FramedLayout final : public Layout {
protected:
    bool DoPaint(DuiLib::UIRender* render, const DuiLib::CDuiRect& paint, DuiLib::CControlUI* stop) override {
        if (!Layout::DoPaint(render, paint, stop)) return false;
        const auto& r = this->m_rcItem;
        if (!stop && r.right > r.left && r.bottom > r.top) {
            const auto line = [render](int x, int y, int x2, int y2) {
                render->DrawColor(DuiLib::CDuiRect(x, y, x2, y2), DuiLib::CDuiSize(0, 0), 0xFFA5ABB2);
            };
            line(r.left, r.top, r.right, r.top + 1);
            line(r.left, r.bottom - 1, r.right, r.bottom);
            line(r.left, r.top, r.left + 1, r.bottom);
            line(r.right - 1, r.top, r.right, r.bottom);
        }
        return true;
    }
};

void StyleScrollbars(DuiLib::CContainerUI* container, DWORD background = 0xFFFFFFFF);

class SearchBoxUI : public DuiLib::CEditUI {
public:
    SearchBoxUI();
    LPCTSTR GetClass() const override { return _T("AppSearchBox"); }
};

class TitleBarUI : public DuiLib::CHorizontalLayoutUI {
public:
    TitleBarUI();
    LPCTSTR GetClass() const override { return _T("AppTitleBar"); }
};

} // namespace appui

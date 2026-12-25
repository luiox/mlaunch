#pragma once
#include "ui_controls.h"

namespace appui {
// Shared frame for the two modeless forms. The title and footer stay outside
// the scrolling body. Only the title strip participates in native dragging.
class PopupWindow : public DuiLib::WindowImplBase {
protected:
    void ShowPopup(HWND owner, LPCTSTR title, int logical_height, int logical_width = 0);
    DuiLib::CVerticalLayoutUI* BuildFrame(int theme);
    LRESULT OnNcHitTest(UINT msg, WPARAM wp, LPARAM lp, BOOL& handled) override;
    LRESULT OnSysCommand(UINT msg, WPARAM wp, LPARAM lp, BOOL& handled) override;
    LRESULT HandleCustomMessage(UINT msg, WPARAM wp, LPARAM lp, BOOL& handled) override;

private:
    LPCTSTR title_ = nullptr;
    int width_ = 0;
    int height_ = 0;
};

TitleBarUI* MakeDialogTitle(LPCTSTR name, LPCTSTR label_name, LPCTSTR text, LPCTSTR close_name, int theme);
void StylePrimaryButton(ButtonUI* button, int theme);
DuiLib::CHorizontalLayoutUI* MakeDialogActions(LPCTSTR ok, LPCTSTR cancel, int theme);
} // namespace appui

#pragma once

#include <UIlib.h>

#include <functional>
#include <string>
#include <vector>

#include "launcher_core.h"
#include "ui_controls.h"

/**
 * @brief Borderless popup window editing launcher settings (MVP).
 *
 * 对齐 ItemEditWindow 的弹出窗模式：Esc 取消、Enter 确认、任意空白拖拽。
 * 字段：热键、执行后最小化、默认窗口宽高、分组栏宽度。
 */
class SettingsWindow : public DuiLib::WindowImplBase, private DuiLib::ITranslateAccelerator {
public:
    using DoneCallback = std::function<void(bool confirmed, const core::Settings& settings)>;

    SettingsWindow(const core::Settings& initial, DoneCallback on_done);

    UINT GetClassStyle() const override { return WindowImplBase::GetClassStyle() | CS_DROPSHADOW; }
    LPCTSTR GetWindowClassName() const override { return _T("MLaunchSettingsWindow"); }
    DuiLib::CDuiString GetSkinFile() override { return _T(""); }
    void OnFinalMessage(HWND hWnd) override;
    void Notify(DuiLib::TNotifyUI& msg) override;
    LRESULT OnCreate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override;
    LRESULT HandleCustomMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override;

    /** @brief Create centered on owner window and show. */
    void CreateAndShow(HWND owner_hwnd);

protected:
    void Confirm();
    /** @brief 切换左侧导航分页（0 行为 / 1 启动 / 2 窗口 / 3 备份 / 4 外观 / 5 搜索）。 */
    void SelectPage(int index);
    bool PointOnEditableControl(POINT pt) const;
    /** @brief Tab 轮换：当前页内轮换可编辑输入框，包含悬停延迟。 */
    void CycleInputFocus();
    /** @brief 热键捕获：点击输入框进入，录制下一个组合键。 */
    void StartHotkeyCapture();
    void CancelHotkeyCapture();

private:
    /** @brief 消息循环层加速键：捕获态拦截 VK_TAB（fork 的 PreMessageHandler
     *  在窗口过程之前吞掉 Tab 做 SetNextTabControl，窗口层收不到）。 */
    LRESULT TranslateAccelerator(MSG* pMsg) override;

private:
    DoneCallback on_done_;
    core::Settings draft_;
    int focus_index_ = 0;
    int current_page_ = 0;
    std::vector<appui::ButtonUI*> nav_buttons_;
    std::vector<DuiLib::CVerticalLayoutUI*> pages_;

    DuiLib::CEditUI* hotkey_input_ = nullptr;
    appui::CheckBoxUI* hide_check_ = nullptr;
    appui::CheckBoxUI* notifications_check_ = nullptr;
    appui::CheckBoxUI* confirm_reorder_check_ = nullptr;
    appui::CheckBoxUI* autorun_check_ = nullptr;
    appui::CheckBoxUI* starthidden_check_ = nullptr;
    appui::CheckBoxUI* closemin_check_ = nullptr;
    appui::CheckBoxUI* dblclick_check_ = nullptr;
    appui::CheckBoxUI* lock_position_check_ = nullptr;
    appui::CheckBoxUI* lock_size_check_ = nullptr;
    appui::CheckBoxUI* lock_order_check_ = nullptr;
    std::vector<appui::ButtonUI*> icon_size_buttons_;
    std::vector<appui::ButtonUI*> density_buttons_;
    appui::CheckBoxUI* autohide_check_ = nullptr;
    appui::CheckBoxUI* tray_check_ = nullptr;
    appui::CheckBoxUI* follow_cursor_check_ = nullptr;
    appui::CheckBoxUI* groups_on_right_check_ = nullptr;
    appui::CheckBoxUI* snap_edges_check_ = nullptr;
    appui::CheckBoxUI* command_mode_check_ = nullptr;
    DuiLib::CEditUI* hover_delay_input_ = nullptr;
    std::vector<appui::ButtonUI*> font_size_buttons_;
    std::vector<appui::ButtonUI*> opacity_buttons_;
    std::vector<appui::ButtonUI*> theme_buttons_;
    std::vector<appui::ButtonUI*> search_engine_buttons_;
    DuiLib::CEditUI* width_input_ = nullptr;
    DuiLib::CEditUI* height_input_ = nullptr;
    DuiLib::CEditUI* panel_input_ = nullptr;
    DuiLib::CEditUI* backup_rolling_input_ = nullptr;
    DuiLib::CEditUI* backup_daily_input_ = nullptr;

    /** @brief 热键捕获进行中：键盘事件被拦截用于录制组合键。 */
    bool capturing_ = false;
    DuiLib::CDuiString capture_prev_;
};

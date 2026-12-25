#pragma once

#include <UIlib.h>

#include <string>
#include <vector>

#include "constants.h"
#include "launcher_core.h"
#include "launcher_tray.h"
#include "dialog_manager.h"
#include "list_controller.h"
#include "search_controller.h"
#include "shell_services.h"
#include "status_presenter.h"
#include "ui_controls.h"

class ListController;
class SearchController;
class DialogManager;

class AppWindow : public DuiLib::WindowImplBase, private DuiLib::ITranslateAccelerator {
public:
    /**
     * @brief Construct the main launcher window.
     * @param legacy_root process start directory (captured before DuiLib changes CWD);
     *                    used for legacy Poner Data.json/Poner.cfg discovery.
     */
    explicit AppWindow(std::filesystem::path legacy_root);
    LPCTSTR GetWindowClassName() const override { return _T("NAssistantMainFrame"); }
    DuiLib::CDuiString GetSkinFile() override { return _T(""); }
    DuiLib::CDuiString GetSkinFolder() { return _T(""); }
    bool HasRestoredWindowPlacement() const { return has_restored_window_; }
    bool ShouldStartMaximized() const { return start_maximized_; }
    /** @brief 启动隐藏模式：有可用热键或托盘时不显示主窗。 */
    bool ShouldStartHidden() const;
    /** @brief Resize window to settings default size (used when no saved layout). */
    void ApplyDefaultWindowSize(bool center = true);

    /** @brief 窗口创建后把 PaintManager 缩放对齐到窗口真实 DPI（多显示器场景）。 */
    void AlignDpi();
    bool LoadBackendData();

    /** @brief 按设置同步 HKCU Run 注册表项（开机自启）。静态无状态，可在任意处调用。 */
    static bool ApplyAutorunRegistry(bool enabled);
    /** @brief 只读后端访问（shell 菜单占位符展开等 UI 侧消费）。 */
    const core::LauncherBackend& backend() const { return backend_; }
    std::string IconSourceForItem(const core::LaunchItem& item) const;

    void OnFinalMessage(HWND hwnd) override;
    void Notify(DuiLib::TNotifyUI& msg) override;
    LRESULT OnGetMinMaxInfo(UINT, WPARAM, LPARAM, BOOL& handled) override;
    LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL& handled) override;
    LRESULT OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override;
    LRESULT OnCreate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override;
    // 锁定布局时把 caption/缩放边框命中改为 HTCLIENT（禁拖动/缩放）。
    LRESULT OnNcHitTest(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override;
    LRESULT HandleCustomMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override;
    // fork 的 ITranslateAccelerator 在消息循环派发前回调（含发往原生 EDIT 子窗口的
    // 键盘/鼠标消息）。约定（fork UIManager：聚合器 lResult == S_OK 即吞掉）：
    // 返回 S_OK 吞掉该消息、S_FALSE 放行。用于在宿主层响应"EDIT 内按 ESC"这类业务交互。
    LRESULT TranslateAccelerator(MSG* pMsg) override;
    bool HandleLauncherKey(MSG* msg);

protected:
    DuiLib::CControlUI* CreateControl(LPCTSTR pstrClass) override { return nullptr; }

private:
    friend class ListController;
    friend class SearchController;
    friend class DialogManager;

    enum class DragListKind {
        None,
        Groups,
        Items,
    };

    DuiLib::CControlUI* BuildRootUi();
    void RenderLoadedData();
    void RenderGroups();
    void RenderItems();
    void SelectGroupByIndex(int index);
    /** @brief 按列表行号选中条目（同步 selected_item_id_ 并滚动可见；占位行忽略）。 */
    void SelectItemByIndex(int index);
    void LaunchSelectedItem();
    void DeleteSelectedItem();
    /** @brief 条目禁用/启用切换（禁用项置灰且不可启动）。 */
    void ToggleSelectedItemEnabled();
    void HandleFileDrop(HDROP drop_handle);
    void UpdateSearchUi();
    bool IsSearchMode() const;

    void ShowGroupContextMenu(const POINT& screen_point);
    void ShowItemContextMenu(const POINT& screen_point);
    void ShowMainContextMenu(const POINT& screen_point, bool right_align = false);
    void ExecuteMainCommand(UINT command_id);
    void ExecuteGroupCommand(UINT command_id);
    void ExecuteItemCommand(UINT command_id);
    void ExecuteSearchCommand(const std::string& item_id);
    void OpenGroupDialog(bool rename_mode, const std::string& group_id);
    void CloseGroupDialog();
    void ConfirmGroupDialog();
    /** @brief 分组原地重命名：在分组行位置浮出编辑框，回车/失焦提交，ESC 取消。 */
    void StartGroupRename(const std::string& group_id);
    void CommitGroupRename();
    void CancelGroupRename();

    void UndoLastDelete();
    void ShowBackupRecoveryMenu();
    bool IsActiveGroupRecycleBin() const;

    bool DeleteActiveGroup();
    bool MoveSelectedItemToGroup(const std::string& target_group_id);
    bool RunSelectedItemAsAdmin();
    bool OpenSelectedItemFolder();
    bool ShowSelectedItemShellMenu();
    bool CopySelectedItemPath();
    bool ImportPonerFile(const std::filesystem::path& path);

    void OpenItemDialog(bool edit_mode);
    void CloseItemDialog();
    void OpenSettingsDialog();
    void CloseSettingsDialog();
    // Empty anchor appends. Otherwise insert before the clicked row or edit it in place.
    void EditSeparator(std::string group_id, std::string anchor = {}, bool edit = false);
    /** @brief 主菜单"新建项目"的系统条目预设。 */
    void AddPresetSystemItem(UINT command_id);
    /** @brief 切换锁定布局（禁窗口拖动/缩放/拖拽重排），立即生效并持久化。 */
    void ToggleLayoutLock();
    /** @brief 切换失焦自动隐藏（热键唤回），立即生效并持久化。 */
    void ToggleAutoHide();
    /** @brief 全量条目路径在绝对与 %rp%/%cr% 占位符间转换（便携模式）。 */
    void ConvertItemPathsMenu(bool to_relative);

    /** @brief Re-apply persisted settings: global hotkey, live group panel width. */
    void ApplySettings(const core::Settings& previous);
    /** @brief Register a configured hotkey on startup or retry when none is active. */
    void RegisterConfiguredHotkey();
    bool PrepareHotkey(const std::string& hotkey, int* staged_id, std::string* error);
    /** @brief Parse "Ctrl+Alt+S" style text into Win32 modifier/VK codes. */
    static bool ParseHotkeyString(const std::string& text, UINT* modifiers, UINT* virtual_key);
    /** @brief Toggle main window show/hide (global hotkey action). */
    void ToggleMainWindowVisibility();
    void RequestExit();
    bool exit_requested_ = false;
    bool hidden_to_tray_ = false;
    void SyncTray();
    void RemoveTray();
    bool HandleTrayMessage(UINT message, WPARAM wparam, LPARAM lparam);
    void ShowMainWindow();
    void HideOrMinimize();
    void MinimizeWindow(bool to_tray);

    std::wstring PickJsonFilePath() const;
    std::wstring PickSaveJsonFilePath() const;
    std::string GenerateNewGroupName() const;
    const core::Group* FindActiveGroup() const;
    const core::LaunchItem* FindSelectedItem() const;
    int HitTestListIndex(DuiLib::CListUI* list, const POINT& client_point) const;
    void ResetListDragState();
    void FinishListDrag(int target);
    bool ConfirmReorder(const std::wstring& prompt) const;

    static std::string BasenameNoExt(const std::string& path);
    static std::string ToLowerAscii(std::string value);
    bool ContainsCaseInsensitive(const std::string& text, const std::string& keyword) const;
    void RestoreUiState();
    void SaveUiState();
    void MarkUiStateDirty();
    void ScheduleUiStateSave();
    void FlushUiStateIfDirty();

private:
    // Shell 服务必须先于 backend_ 构造，供其注入使用。
    core::ShellLaunchExecutor launch_executor_;
    core::ShellShortcutResolver shortcut_resolver_;

    core::LauncherBackend backend_;
    StatusPresenter status_;
    ListController list_controller_;
    SearchController search_controller_;
    DialogManager dialog_manager_;

    DuiLib::CListUI* groups_list_ = nullptr;
    appui::ItemListUI* items_list_ = nullptr;
    DuiLib::CLabelUI* status_line_ = nullptr;
    DuiLib::CControlUI* search_bar_ = nullptr;
    appui::IconButtonUI* search_button_ = nullptr;
    DuiLib::CVerticalLayoutUI* group_panel_ = nullptr;
    DuiLib::CControlUI* panel_splitter_ = nullptr;
    DuiLib::CEditUI* search_input_ = nullptr;
    DuiLib::CVerticalLayoutUI* group_dialog_ = nullptr;
    DuiLib::CLabelUI* group_dialog_title_ = nullptr;
    DuiLib::CEditUI* group_dialog_input_ = nullptr;
    DuiLib::CEditUI* group_rename_edit_ = nullptr;

    std::vector<std::string> group_ids_;
    std::vector<std::string> item_ids_;
    std::vector<std::string> item_group_ids_;
    std::string active_group_id_;
    std::string selected_item_id_;
    std::string selected_item_group_id_;

    bool search_mode_ = false;
    bool group_dialog_rename_mode_ = false;
    std::string group_dialog_group_id_;
    bool group_rename_active_ = false;
    std::string group_rename_group_id_;

    bool auto_hide_ = false;
    bool hide_pending_ = false;
    DWORD hide_started_ = 0;

    void ApplyPanelSide();
    void ApplyAppearance(const core::Settings* previous);
    RECT SplitterHitRect();
    void CancelGroupHover();
    int HoverGroupAt(POINT pt) const;
    std::string hover_group_id_;
    DWORD hover_started_ = 0;
    void UpdateWindowIcons(UINT dpi);
    HICON small_icon_ = nullptr;
    HICON large_icon_ = nullptr;
    UINT icon_dpi_ = 0;
    void UpdateResponsiveLayout();
    void FitToWorkArea();
    int preferred_panel_width_ = 220;
    bool restoring_ = true;
    bool splitter_dragging_ = false;
    int splitter_drag_start_x_ = 0;
    int splitter_start_width_ = 220;
    int splitter_pending_width_ = -1;
    DWORD splitter_last_update_tick_ = 0;

    DragListKind drag_list_kind_ = DragListKind::None;
    bool list_drag_prepared_ = false;
    bool list_dragging_ = false;
    bool discard_drag_release_ = false;
    POINT list_drag_down_point_{0, 0};
    int list_drag_from_index_ = -1;
    int list_drag_hover_index_ = -1;

    bool has_restored_window_ = false;
    bool start_maximized_ = false;

    bool ui_state_dirty_ = false;
    bool ui_state_timer_active_ = false;
    bool hotkey_registered_ = false;
    int hotkey_id_ = launcher::constants::kAppHotkeyId;
    LauncherTray tray_;
    bool creating_window_ = true;
    bool first_show_pending_ = true;
};

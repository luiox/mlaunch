#pragma once

#include <string>

#include "constants.h"
#include "launcher_search.h"
#include "search_command.h"

class AppWindow;

class SearchController {
public:
    explicit SearchController(AppWindow& owner);

    bool IsSearchMode() const;
    void UpdateSearchUi();
    void ToggleSearchMode();
    void HandleInputChanged();
    /** @brief 搜索结果列表按行移动选择（delta=+1/-1，跳过提示占位行，不环绕）。 */
    void MoveSearchSelection(int delta);

    const std::vector<core::SearchResult>& Search(const std::string& query);

    int GetActiveCommand() const { return active_command_; }
    const core::search_command::Parsed& GetParsedCommand() const { return parsed_command_; }

    static std::string CommandIdToItemId(int cmd_id);

private:
    AppWindow& owner_;
    core::LauncherSearch search_;
    std::string return_group_, return_item_;
    int return_scroll_ = 0;
    int return_dpi_ = 96;
    int active_command_ = launcher::constants::search_cmd::kNone;
    core::search_command::Parsed parsed_command_;
};

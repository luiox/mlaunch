#include "search_controller.h"

#include <algorithm>
#include <cctype>

#include "app_window.h"
#include "logger.h"
#include "utils/string_util.h"

SearchController::SearchController(AppWindow& owner)
    : owner_(owner) {}

const std::vector<core::SearchResult>& SearchController::Search(const std::string& query) {
    return search_.Search(owner_.backend_.Data(), query);
}

bool SearchController::IsSearchMode() const {
    return owner_.search_mode_;
}

void SearchController::UpdateSearchUi() {
    if (owner_.search_bar_ != nullptr) {
        owner_.search_bar_->SetVisible(owner_.search_mode_);
        owner_.search_bar_->SetFixedHeight(owner_.search_mode_ ? 34 : 0);
    }
    if (owner_.group_panel_ != nullptr) {
        owner_.group_panel_->SetVisible(!owner_.search_mode_);
    }
    if (owner_.panel_splitter_ != nullptr) {
        owner_.panel_splitter_->SetVisible(!owner_.search_mode_);
    }
    if (owner_.search_input_ != nullptr) {
        owner_.search_input_->SetVisible(owner_.search_mode_);
    }
    // 放大镜按钮粘滞按下态：搜索模式期间恒显示 pushed 底色。
    if (owner_.search_button_ != nullptr) {
        owner_.search_button_->SetActive(owner_.search_mode_);
    }
    // 此 fork OnPaint 只在 root 自身被标记时才全量重排（否则走单控件部分更新，
    // 会在旧位置叠加绘制），显式标记 root 强制整窗重排。
    if (owner_.m_pm.GetRoot() != nullptr) {
        owner_.m_pm.GetRoot()->NeedUpdate();
    }
    owner_.m_pm.NeedUpdate();
    if (owner_.search_mode_ && owner_.search_input_ != nullptr) {
        // 此刻布局尚未执行（控件 rect 仍为 0,0,0,0），同步 SetFocus 会以
        // 0 尺寸创建原生 EDIT 且之后不再跟随重排；延迟到布局完成后聚焦。
        ::PostMessage(owner_.m_pm.GetPaintWindow(), launcher::constants::kFocusSearchMsg, 0, 0);
    }
}

void SearchController::ToggleSearchMode() {
    auto* list = owner_.items_list_;
    if (!owner_.search_mode_) {
        return_group_ = owner_.active_group_id_;
        return_item_ = owner_.selected_item_id_;
        return_scroll_ = list ? list->GetScrollPos().cy : 0;
        return_dpi_ = owner_.m_pm.GetDPIObj()->GetDPI();
    } else {
        // A highlighted search result is not a selection in the original group.
        owner_.selected_item_id_.clear();
        owner_.selected_item_group_id_.clear();
    }
    owner_.search_mode_ = !owner_.search_mode_;
    if (!owner_.search_mode_ && owner_.search_input_ != nullptr) {
        owner_.search_input_->SetText(_T(""));
        active_command_ = launcher::constants::search_cmd::kNone;
        parsed_command_ = {};
    }
    UpdateSearchUi();
    owner_.RenderItems();
    if (!owner_.search_mode_ && list && return_group_ == owner_.active_group_id_) {
        // Resolve by ID: a search action can delete, move or reorder the item.
        const auto it = std::find(owner_.item_ids_.begin(), owner_.item_ids_.end(), return_item_);
        if (it != owner_.item_ids_.end()) owner_.SelectItemByIndex(static_cast<int>(it - owner_.item_ids_.begin()));
        // The new scroll range only exists after DuiLib has laid out the normal rows.
        if (!return_scroll_ && !list->GetScrollPos().cy) return;
        ::UpdateWindow(owner_.m_hWnd);
        const int y = ::MulDiv(return_scroll_, owner_.m_pm.GetDPIObj()->GetDPI(), return_dpi_);
        if (list->GetScrollPos().cy != y) list->SetScrollPos(DuiLib::CDuiSize(0, y), false);
    }
}

std::string SearchController::CommandIdToItemId(int cmd_id) {
    return launcher::constants::kSearchCmdPrefix + std::to_string(cmd_id);
}

namespace {
int CommandId(core::search_command::Kind kind) {
    using core::search_command::Kind;
    namespace cmd = launcher::constants::search_cmd;
    switch (kind) {
    case Kind::Web: return cmd::kWeb;
    case Kind::Run: return cmd::kRun;
    case Kind::Shell: return cmd::kShell;
    case Kind::Cmd: return cmd::kCmd;
    case Kind::Settings: return cmd::kSettings;
    case Kind::Shutdown: return cmd::kShutdown;
    case Kind::Reboot: return cmd::kReboot;
    case Kind::Logoff: return cmd::kLogoff;
    case Kind::Screenoff: return cmd::kScreenoff;
    default: return cmd::kNone;
    }
}
}

void SearchController::HandleInputChanged() {
    if (!owner_.search_mode_) {
        return;
    }

    std::string input;
    if (owner_.search_input_ != nullptr) {
        input = launcher::util::WideToUtf8(owner_.search_input_->GetText().GetData());
    }

    const auto& settings = owner_.backend_.CurrentSettings();
    const auto parsed = core::search_command::Parse(input, settings.command_mode, settings.search_engine);
    const int command = CommandId(parsed.kind);
    const int previous_command = active_command_;
    active_command_ = command;
    parsed_command_ = parsed;

    // If filtering produces the same rows, keep the existing controls and selection.
    if (command == previous_command && command != launcher::constants::search_cmd::kNone &&
        command != launcher::constants::search_cmd::kWeb &&
        command != launcher::constants::search_cmd::kRun &&
        command != launcher::constants::search_cmd::kShell &&
        owner_.item_ids_.size() == 1 &&
        owner_.item_ids_[0] == CommandIdToItemId(command)) {
        return;
    }
    if (command == launcher::constants::search_cmd::kNone && !input.empty()) {
        const auto& data = owner_.backend_.Data();
        const auto& results = Search(input);
        bool same = results.size() == owner_.item_ids_.size() &&
                    results.size() == owner_.item_group_ids_.size();
        for (std::size_t i = 0; same && i < results.size(); ++i) {
            const auto& group = data.groups[results[i].group_index];
            const auto& item = group.items[results[i].item_index];
            same = owner_.item_ids_[i] == item.id && owner_.item_group_ids_[i] == group.id;
        }
        if (same && previous_command == launcher::constants::search_cmd::kNone) return;
    }
    owner_.RenderItems();
}

void SearchController::MoveSearchSelection(int delta) {
    if (owner_.items_list_ == nullptr || delta == 0) {
        return;
    }
    const int count = owner_.items_list_->GetCount();
    const int id_count = static_cast<int>(owner_.item_ids_.size());
    if (count <= 0 || id_count <= 0) {
        return;
    }

    // 从当前选中行向 delta 方向找下一个有效行（提示占位行 item_ids_ 为空，跳过）；
    // 未选中时 GetCurSel()==-1，向下会落到第一个有效行。
    int next = owner_.items_list_->GetCurSel();
    while (true) {
        next += delta;
        if (next < 0 || next >= count) {
            return; // 不环绕：到头/尾即停。
        }
        if (next < id_count && !owner_.item_ids_[next].empty()) {
            break;
        }
    }
    owner_.SelectItemByIndex(next);
}

#include "list_controller.h"

#include <algorithm>

#include "app_window.h"
#include "file_icon_control.h"
#include "search_controller.h"
#include "ui_controls.h"
#include "utils/string_util.h"

using namespace DuiLib;

namespace {
int RowHeight(const core::Settings& settings) {
    constexpr int padding[] = {4, 8, 14};
    return (std::max)({20, settings.font_size + 6, settings.icon_size}) + padding[settings.list_density];
}

class AppRow final : public CListContainerElementUI {
public:
    explicit AppRow(const core::Settings& settings) {
        SetFixedHeight(RowHeight(settings));
        SetAttribute(_T("inset"), _T("4,0,4,0"));
        SetAttribute(_T("childpadding"), _T("10"));
        SetAttribute(_T("childvalign"), _T("vcenter"));
        icon_->SetFixedWidth(settings.icon_size);
        icon_->SetFixedHeight(settings.icon_size);
        Add(icon_);
        name_->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        Add(name_);
    }

    void Bind(const AppWindow& owner, const core::Group& group, const core::LaunchItem& item, bool show_group) {
        icon_->SetIconPath(launcher::util::Utf8ToWide(owner.IconSourceForItem(item)));
        const auto title = show_group ? item.name + "  [" + group.name + "]" : item.name;
        name_->SetText(launcher::util::Utf8ToWide(title).c_str());
        name_->SetTextColor(item.enabled ? 0xFF1A1A1A : 0xFF909090);
    }

private:
    FileIconControl* icon_ = new FileIconControl();
    CLabelUI* name_ = new CLabelUI();
};
} // namespace

ListController::ListController(AppWindow& owner)
    : owner_(owner) {}

void ListController::RenderGroups() {
    if (!owner_.groups_list_) {
        return;
    }
    owner_.groups_list_->RemoveAll();
    owner_.group_ids_.clear();

    std::vector<const core::Group*> groups;
    const core::Group* recycle_bin = nullptr;
    groups.reserve(owner_.backend_.Data().groups.size());
    for (const auto& group : owner_.backend_.Data().groups) {
        if (group.hidden) {
            if (core::LauncherBackend::IsRecycleBinId(group.id)) {
                recycle_bin = &group;
            }
            continue;
        }
        groups.push_back(&group);
    }
    std::sort(groups.begin(), groups.end(), [](const core::Group* lhs, const core::Group* rhs) {
        return lhs->order < rhs->order;
    });
    if (recycle_bin && owner_.backend_.CurrentSettings().show_recycle_bin) {
        groups.push_back(recycle_bin);
    }

    for (const auto* group : groups) {
        auto* row = new appui::GroupRowUI(owner_.backend_.CurrentSettings().theme);
        constexpr int group_heights[] = {27, 33, 40};
        row->SetFixedHeight(group_heights[owner_.backend_.CurrentSettings().list_density]);
        // 选中/悬停高亮由 GroupListUI 列表级 item 色控制（对齐 Poner 灰阶）。

        std::wstring display_name;
        if (group->hidden && core::LauncherBackend::IsRecycleBinId(group->id)) {
            // 数据文件里的组名可能是旧英文常量，显示层统一为中文。
            display_name = L"回收站";
        } else {
            display_name = launcher::util::Utf8ToWide(group->name);
        }
        if (group->hidden) {
            display_name += L" (" + std::to_wstring(group->items.size()) + L")";
        }

        auto* name = new CLabelUI();
        name->SetText(display_name.c_str());
        // 对齐参考图采样：分组名在面板内水平居中（Common/IDE 等中心 ≈ 面板中心）。
        name->SetTextColor(0xFF1A1A1A);
        name->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        row->Add(name);

        owner_.groups_list_->Add(row);
        owner_.group_ids_.push_back(group->id);
    }
    const auto active = std::find(owner_.group_ids_.begin(), owner_.group_ids_.end(), owner_.active_group_id_);
    if (active != owner_.group_ids_.end()) {
        const auto y = owner_.groups_list_->GetScrollPos().cy;
        owner_.groups_list_->SelectItem(static_cast<int>(active - owner_.group_ids_.begin()), false);
        if (auto* bar = owner_.groups_list_->GetVerticalScrollBar()) bar->SetScrollPos(y);
    }
}

void ListController::RenderItems() {
    if (!owner_.items_list_) {
        return;
    }

    const auto& settings = owner_.backend_.CurrentSettings();
    const int icon_size = settings.icon_size;
    const int row_height = RowHeight(settings);
    filtered_rows_ = false;
    const auto previous = !owner_.search_mode_ && owner_.active_group_id_ == owner_.selected_item_group_id_
        ? owner_.selected_item_id_ : std::string{};
    owner_.items_list_->RemoveAll();
    // RemoveAll retains the old scrollbar offset even if the new results are
    // unrelated. Reset before layout so Enter targets a visible first result.
    if (owner_.search_mode_) {
        if (auto* bar = owner_.items_list_->GetVerticalScrollBar()) bar->SetScrollPos(0);
    }
    owner_.item_ids_.clear();
    owner_.item_group_ids_.clear();
    owner_.selected_item_id_.clear();
    owner_.selected_item_group_id_.clear();

    const auto& data = owner_.backend_.Data();
    const auto add_app_row = [&](const core::Group& group, const core::LaunchItem& item, bool show_group) {
        auto* row = new AppRow(settings);
        row->Bind(owner_, group, item, show_group);
        if (item.pinned && !show_group && !group.hidden) {
            auto* star = new CLabelUI();
            star->SetFixedWidth(18);
            star->SetText(L"★");
            star->SetTextColor(0xFF667F9C);
            star->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            row->Add(star);
        }

        owner_.items_list_->Add(row);
        owner_.item_ids_.push_back(item.id);
        owner_.item_group_ids_.push_back(group.id);
    };
    const auto add_result = [&](const core::SearchResult& result) {
        const auto& group = data.groups[result.group_index];
        add_app_row(group, group.items[result.item_index], true);
    };

    if (owner_.search_mode_) {
        std::string keyword;
        if (owner_.search_input_ != nullptr) {
            keyword = launcher::util::WideToUtf8(owner_.search_input_->GetText().GetData());
        }

        const int active_cmd = owner_.search_controller_.GetActiveCommand();

        if (keyword.empty() && active_cmd == launcher::constants::search_cmd::kNone) {
            const auto quick = core::BuildQuickAccess(data);
            if (!quick.pinned.empty() || !quick.recent.empty()) {
                const auto add_section = [&](const wchar_t* title, const std::vector<core::SearchResult>& entries) {
                    if (entries.empty()) return;
                    auto* heading = new CListContainerElementUI();
                    heading->SetFixedHeight(26);
                    heading->SetEnabled(false);
                    heading->SetAttribute(_T("inset"), _T("8,0,4,0"));
                    auto* label = new CLabelUI();
                    label->SetText(title);
                    label->SetTextColor(0xFF58697D);
                    label->SetDisabledTextColor(0xFF58697D);
                    label->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                    heading->Add(label);
                    owner_.items_list_->Add(heading);
                    owner_.item_ids_.emplace_back();
                    owner_.item_group_ids_.emplace_back();
                    for (const auto& result : entries) add_result(result);
                };
                add_section(L"固定常用", quick.pinned);
                add_section(L"最近使用", quick.recent);
                return;
            }
            // 上下两个弹性行平分剩余高度；缩放或调整窗口时由列表自动重新居中。
            const auto add_spacer = [this]() {
                auto* spacer = new CListContainerElementUI();
                spacer->SetEnabled(false);
                owner_.items_list_->Add(spacer);
                owner_.item_ids_.push_back("");
                owner_.item_group_ids_.push_back("");
            };
            add_spacer();
            const std::wstring hints[] = {
                L"输入关键字开始搜索，ESC键退出搜索",
                L"上下键选择，回车键运行",
                L"支持别名、拼音首字母和英文缩写",
            };
            for (const auto& hint : hints) {
                auto* row = new CListContainerElementUI();
                row->SetFixedHeight(33);
                row->SetEnabled(false);
                row->SetAttribute(_T("inset"), _T("4,0,4,0"));

                auto* label = new CLabelUI();
                label->SetText(hint.c_str());
                label->SetTextColor(0xFF808689);
                label->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                row->Add(label);

                owner_.items_list_->Add(row);
                owner_.item_ids_.push_back("");
                owner_.item_group_ids_.push_back("");
            }
            add_spacer();
            return;
        }

        if (active_cmd != launcher::constants::search_cmd::kNone) {
            auto add_command_row = [&](const std::wstring& label, const std::wstring& desc, int cmd_id) {
                auto* row = new CListContainerElementUI();
                row->SetFixedHeight(desc.empty() ? row_height : (std::max)(2 * settings.font_size + 12, row_height));
                row->SetAttribute(_T("inset"), _T("4,0,4,0"));
                row->SetAttribute(_T("childpadding"), _T("10"));
                row->SetAttribute(_T("childvalign"), _T("vcenter"));

                auto* icon = new FileIconControl();
                icon->SetFixedWidth(icon_size);
                icon->SetFixedHeight(icon_size);
                row->Add(icon);

                auto* text_layout = new CVerticalLayoutUI();
                text_layout->SetAttribute(_T("childpadding"), _T("0"));

                auto* name = new CLabelUI();
                name->SetText(label.c_str());
                name->SetTextColor(appui::Colors(settings.theme).accent);
                name->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                text_layout->Add(name);

                if (!desc.empty()) {
                    auto* desc_label = new CLabelUI();
                    desc_label->SetText(desc.c_str());
                    desc_label->SetTextColor(0xFF808689);
                    desc_label->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    desc_label->SetAttribute(_T("font"), _T("1"));
                    text_layout->Add(desc_label);
                }

                row->Add(text_layout);

                owner_.items_list_->Add(row);
                owner_.item_ids_.push_back(SearchController::CommandIdToItemId(cmd_id));
                owner_.item_group_ids_.push_back("");
            };

            switch (active_cmd) {
            case launcher::constants::search_cmd::kCmd:
                add_command_row(L"打开命令提示符（需确认）", L"cmd", active_cmd);
                break;
            case launcher::constants::search_cmd::kSettings:
                add_command_row(L"打开系统设置（需确认）", L"setting", active_cmd);
                break;
            case launcher::constants::search_cmd::kShutdown:
                add_command_row(L"关闭计算机（需确认）", L"shutdown", active_cmd);
                break;
            case launcher::constants::search_cmd::kReboot:
                add_command_row(L"重启计算机（需确认）", L"reboot", active_cmd);
                break;
            case launcher::constants::search_cmd::kLogoff:
                add_command_row(L"注销当前用户（需确认）", L"logoff", active_cmd);
                break;
            case launcher::constants::search_cmd::kScreenoff:
                add_command_row(L"关闭显示器（需确认）", L"screenoff", active_cmd);
                break;
            case launcher::constants::search_cmd::kWeb: {
                const auto& parsed = owner_.search_controller_.GetParsedCommand();
                const wchar_t* engine = parsed.engine == 1 ? L"必应搜索" : parsed.engine == 2 ? L"谷歌搜索" : L"百度搜索";
                add_command_row(engine, launcher::util::Utf8ToWide(parsed.keyword), active_cmd);
                break;
            }
            case launcher::constants::search_cmd::kRun: {
                const auto& parsed = owner_.search_controller_.GetParsedCommand();
                const auto preview = parsed.target + (parsed.arguments.empty() ? "" : "  " + parsed.arguments);
                add_command_row(L"运行程序或文件（需确认）", launcher::util::Utf8ToWide(preview), active_cmd);
                break;
            }
            case launcher::constants::search_cmd::kShell:
                add_command_row(L"执行命令（需确认）", launcher::util::Utf8ToWide(owner_.search_controller_.GetParsedCommand().command), active_cmd);
                break;
            }
            // 自动选中唯一的预览行；本地操作仍需确认。
            owner_.SelectItemByIndex(0);
            return;
        }

        RenderFiltered(owner_.search_controller_.Search(keyword));
        return;
    }

    const core::Group* group = owner_.FindActiveGroup();
    if (!group) {
        return;
    }

    for (const auto& item : group->items) {
        if (item.item_type == "separator") {
            auto* row = new CListContainerElementUI();
            row->SetFixedHeight(row_height);

            auto* name = new CLabelUI();
            name->SetText(launcher::util::Utf8ToWide(item.name).c_str());
            name->SetAttribute(_T("padding"), _T("10,0,0,0"));
            name->SetTextColor(0xFF909090);
            name->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            row->Add(name);

            owner_.items_list_->Add(row);
            owner_.item_ids_.push_back(item.id);
            owner_.item_group_ids_.push_back(group->id);
            continue;
        }

        add_app_row(*group, item, false);
    }
    if (!previous.empty()) {
        const auto it = std::find(owner_.item_ids_.begin(), owner_.item_ids_.end(), previous);
        if (it != owner_.item_ids_.end()) {
            // SelectItem calls EnsureVisible before fresh rows have rectangles,
            // otherwise subtracting the header height on every edit.
            const int y = owner_.items_list_->GetScrollPos().cy;
            owner_.SelectItemByIndex(static_cast<int>(it - owner_.item_ids_.begin()));
            if (auto* bar = owner_.items_list_->GetVerticalScrollBar()) bar->SetScrollPos(y);
        }
    }
}

// Only consecutive text filters share controls. Edits, appearance changes,
// headings and command previews go through RenderItems and invalidate the pool.
void ListController::RenderFiltered(const std::vector<core::SearchResult>& results) {
    auto* list = owner_.items_list_;
    if (!list) return;
    auto& ids = owner_.item_ids_;
    auto& groups = owner_.item_group_ids_;
    const auto count = results.size();
    owner_.selected_item_id_.clear();
    owner_.selected_item_group_id_.clear();
    // DuiLib RemoveAt scans the list even for its last row. Avoid quadratic
    // work for large cuts; a single RemoveAll is cheaper in that case.
    constexpr std::size_t max_tail_removals = 256;
    if (!filtered_rows_ || count == 0 || ids.size() > count + max_tail_removals) {
        list->RemoveAll();
        ids.clear();
        groups.clear();
        if (auto* bar = list->GetVerticalScrollBar()) bar->SetScrollPos(0);
    } else {
        list->UnSelectAllItems();
        for (int i = list->GetCount() - 1; i >= static_cast<int>(count); --i) {
            if (!list->RemoveAt(i)) {
                list->RemoveAll();
                break;
            }
        }
        if (list->GetScrollPos().cy) list->SetScrollPos(CDuiSize(0, 0), false);
    }
    filtered_rows_ = true;
    const auto& data = owner_.backend_.Data();
    const auto retained = static_cast<std::size_t>(list->GetCount());
    ids.resize(count);
    groups.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& group = data.groups[results[i].group_index];
        const auto& item = group.items[results[i].item_index];
        if (i < retained && ids[i] == item.id && groups[i] == group.id) continue;
        auto* row = i < retained ? static_cast<AppRow*>(list->GetItemAt(static_cast<int>(i)))
                                 : new AppRow(owner_.backend_.CurrentSettings());
        row->Bind(owner_, group, item, true);
        if (i >= retained) list->Add(row);
        ids[i] = item.id;
        groups[i] = group.id;
    }
    if (count) owner_.SelectItemByIndex(0);
}

void ListController::SelectGroupByIndex(int index) {
    if (index < 0 || index >= static_cast<int>(owner_.group_ids_.size())) {
        return;
    }
    if (owner_.items_list_ && owner_.active_group_id_ != owner_.group_ids_[index]) {
        owner_.items_list_->ScrollAfterLayout(0);
        if (auto* bar = owner_.items_list_->GetVerticalScrollBar()) bar->SetScrollPos(0);
    }
    owner_.active_group_id_ = owner_.group_ids_[index];
    if (owner_.groups_list_ && owner_.groups_list_->GetCurSel() != index) {
        owner_.groups_list_->SelectItem(index, false);
    }
    RenderItems();
}

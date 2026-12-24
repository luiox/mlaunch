#include "list_controller.h"

#include <algorithm>

#include "app_window.h"
#include "file_icon_control.h"
#include "search_controller.h"
#include "ui_controls.h"
#include "utils/string_util.h"

using namespace DuiLib;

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
    if (recycle_bin != nullptr) {
        groups.push_back(recycle_bin);
    }

    for (const auto* group : groups) {
        auto* row = new appui::GroupRowUI();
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
        name->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        row->Add(name);

        owner_.groups_list_->Add(row);
        owner_.group_ids_.push_back(group->id);
    }
}

void ListController::RenderItems() {
    if (!owner_.items_list_) {
        return;
    }

    const auto& settings = owner_.backend_.CurrentSettings();
    const int icon_size = settings.icon_size;
    constexpr int vertical_padding[] = {4, 8, 14};
    const int row_height = (std::max)(20, icon_size) + vertical_padding[settings.list_density];
    owner_.items_list_->RemoveAll();
    owner_.item_ids_.clear();
    owner_.item_group_ids_.clear();
    owner_.selected_item_id_.clear();
    owner_.selected_item_group_id_.clear();

    if (owner_.search_mode_) {
        std::string keyword;
        if (owner_.search_input_ != nullptr) {
            keyword = launcher::util::WideToUtf8(owner_.search_input_->GetText().GetData());
        }

        const int active_cmd = owner_.search_controller_.GetActiveCommand();

        // 对齐原版：空输入不显示任何结果，改为三行居中提示。
        if (keyword.empty() && active_cmd == launcher::constants::search_cmd::kNone) {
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
                label->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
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
                row->SetFixedHeight(desc.empty() ? row_height : (std::max)(40, row_height));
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
                name->SetTextColor(0xFF1A73E8);
                name->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                text_layout->Add(name);

                if (!desc.empty()) {
                    auto* desc_label = new CLabelUI();
                    desc_label->SetText(desc.c_str());
                    desc_label->SetTextColor(0xFF808689);
                    desc_label->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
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
                add_command_row(L"打开命令提示符", L"cmd", active_cmd);
                break;
            case launcher::constants::search_cmd::kSettings:
                add_command_row(L"打开系统设置", L"setting", active_cmd);
                break;
            case launcher::constants::search_cmd::kShutdown:
                add_command_row(L"关闭计算机", L"shutdown", active_cmd);
                break;
            case launcher::constants::search_cmd::kReboot:
                add_command_row(L"重启计算机", L"reboot", active_cmd);
                break;
            case launcher::constants::search_cmd::kLogoff:
                add_command_row(L"注销当前用户", L"logoff", active_cmd);
                break;
            case launcher::constants::search_cmd::kScreenoff:
                add_command_row(L"关闭显示器", L"screenoff", active_cmd);
                break;
            case launcher::constants::search_cmd::kBaidu:
                add_command_row(L"百度搜索", launcher::util::Utf8ToWide(owner_.search_controller_.GetBaiduKeyword()), active_cmd);
                break;
            }
            // 命令行即唯一结果：自动选中，回车直接执行。
            owner_.SelectItemByIndex(0);
            return;
        }

        const auto& data = owner_.backend_.Data();
        const auto& results = owner_.search_controller_.Search(keyword);
        for (const auto& result : results) {
            const auto& group = data.groups[result.group_index];
            const auto& item = group.items[result.item_index];
            auto* row = new CListContainerElementUI();
            row->SetFixedHeight(row_height);
            row->SetAttribute(_T("inset"), _T("4,0,4,0"));
            row->SetAttribute(_T("childpadding"), _T("10"));
            row->SetAttribute(_T("childvalign"), _T("vcenter"));

            auto* icon = new FileIconControl();
            icon->SetFixedWidth(icon_size);
            icon->SetFixedHeight(icon_size);
            icon->SetIconPath(launcher::util::Utf8ToWide(owner_.icon_manager_.ParseItemIconSource(item)));
            row->Add(icon);

            auto* name = new CLabelUI();
            name->SetText(launcher::util::Utf8ToWide(item.name + "  [" + group.name + "]").c_str());
            name->SetTextColor(item.enabled ? 0xFF1A1A1A : 0xFF909090);
            name->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            row->Add(name);

            owner_.items_list_->Add(row);
            owner_.item_ids_.push_back(item.id);
            owner_.item_group_ids_.push_back(group.id);
        }
        // 对齐提示文案"上下键选择，回车键运行"：过滤结果自动选中第一个，
        // 方向键自此起算（EDIT 持焦时经宿主 TranslateAccelerator 转发）。
        for (int i = 0; i < static_cast<int>(owner_.item_ids_.size()); ++i) {
            if (!owner_.item_ids_[i].empty()) {
                owner_.SelectItemByIndex(i);
                break;
            }
        }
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
            name->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            row->Add(name);

            owner_.items_list_->Add(row);
            owner_.item_ids_.push_back(item.id);
            owner_.item_group_ids_.push_back(group->id);
            continue;
        }

        auto* row = new CListContainerElementUI();
        row->SetFixedHeight(row_height);
        row->SetAttribute(_T("inset"), _T("4,0,4,0"));
        row->SetAttribute(_T("childpadding"), _T("10"));
        row->SetAttribute(_T("childvalign"), _T("vcenter"));

        auto* icon = new FileIconControl();
        icon->SetFixedWidth(icon_size);
        icon->SetFixedHeight(icon_size);
        icon->SetIconPath(launcher::util::Utf8ToWide(owner_.icon_manager_.ParseItemIconSource(item)));
        row->Add(icon);

        auto* name = new CLabelUI();
        name->SetText(launcher::util::Utf8ToWide(item.name).c_str());
        name->SetTextColor(item.enabled ? 0xFF1A1A1A : 0xFF909090);
        name->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        row->Add(name);

        owner_.items_list_->Add(row);
        owner_.item_ids_.push_back(item.id);
        owner_.item_group_ids_.push_back(group->id);
    }
}

void ListController::SelectGroupByIndex(int index) {
    if (index < 0 || index >= static_cast<int>(owner_.group_ids_.size())) {
        return;
    }
    owner_.active_group_id_ = owner_.group_ids_[index];
    if (owner_.groups_list_) {
        owner_.groups_list_->SelectItem(index, false);
    }
    RenderItems();
}

bool ListController::SelectListRowFromPoint(CListUI* list, const std::vector<std::string>& ids, const POINT& client_point, std::string* selected_id) {
    if (list == nullptr) {
        return false;
    }
    const RECT list_rect = list->GetPos();
    if (!PtInRect(&list_rect, client_point)) {
        return false;
    }

    for (int i = 0; i < list->GetCount(); ++i) {
        CControlUI* item = list->GetItemAt(i);
        if (item == nullptr) {
            continue;
        }
        const RECT row_rect = item->GetPos();
        if (PtInRect(&row_rect, client_point)) {
            list->SelectItem(i, false);
            if (selected_id != nullptr && i >= 0 && i < static_cast<int>(ids.size())) {
                *selected_id = ids[i];
            }
            return true;
        }
    }
    return true;
}

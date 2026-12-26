#include "launcher_core.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <vector>
#include <limits>

#include "launcher_core_internal.h"

namespace core {

LauncherBackend::LauncherBackend(std::filesystem::path base_dir,
                                std::filesystem::path legacy_root,
                                LaunchExecutor* launch_executor,
                                ShortcutResolver* shortcut_resolver)
    : base_dir_(std::move(base_dir)),
      legacy_root_(std::move(legacy_root)),
      data_path_(base_dir_ / "launcher.v2.json"),
      settings_path_(base_dir_ / "nassistant.settings.json"),
      launch_executor_(launch_executor),
      shortcut_resolver_(shortcut_resolver) {}

void LauncherBackend::SetAppDir(std::filesystem::path dir) {
    app_dir_ = std::move(dir);
}

std::string LauncherBackend::Trim(const std::string& value) {
    const auto begin = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch); });
    const auto end = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) { return std::isspace(ch); }).base();
    if (begin >= end) {
        return {};
    }
    return std::string(begin, end);
}

std::string LauncherBackend::ToLowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

bool LauncherBackend::IsSeparatorItem(const std::string& name, const std::string& target, const std::string& icon) {
    const auto trimmed = Trim(name);
    return (Trim(target).empty() && Trim(icon).empty()) ||
           (trimmed.rfind("----", 0) == 0 && trimmed.size() >= 8 && trimmed.substr(trimmed.size() - 4) == "----");
}

std::string LauncherBackend::GenerateId(const std::string& prefix) {
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return prefix + "_" + std::to_string(now) + "_" + std::to_string(id_counter_++);
}

Group* LauncherBackend::FindGroup(const std::string& group_id) {
    auto it = std::find_if(data_.groups.begin(), data_.groups.end(), [&](const Group& g) { return g.id == group_id; });
    return it == data_.groups.end() ? nullptr : &(*it);
}

const Group* LauncherBackend::FindGroup(const std::string& group_id) const {
    auto it = std::find_if(data_.groups.begin(), data_.groups.end(), [&](const Group& g) { return g.id == group_id; });
    return it == data_.groups.end() ? nullptr : &(*it);
}

bool LauncherBackend::IsRecycleBinId(const std::string& group_id) {
    return group_id == kRecycleBinGroupId;
}

bool LauncherBackend::IsGroupHidden(const std::string& group_id) const {
    const Group* group = FindGroup(group_id);
    return group != nullptr && group->hidden;
}

Group* LauncherBackend::EnsureRecycleBin() {
    if (auto* existing = FindGroup(kRecycleBinGroupId)) {
        return existing;
    }

    int max_order = -1;
    for (const auto& g : data_.groups) {
        if (!g.hidden) {
            max_order = std::max(max_order, g.order);
        }
    }

    Group bin;
    bin.id = kRecycleBinGroupId;
    bin.name = kRecycleBinGroupName;
    bin.order = max_order == std::numeric_limits<int>::max() ? max_order : max_order + 1;
    bin.hidden = true;
    data_.groups.push_back(std::move(bin));
    launcher::log::Info("recycle bin group created");
    return &data_.groups.back();
}

bool LauncherBackend::UndoLastDelete(std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    if (!has_last_deleted_) {
        SetError(error, "no deletion to undo");
        return false;
    }

    auto* bin = FindGroup(kRecycleBinGroupId);
    if (bin == nullptr) {
        has_last_deleted_ = false;
        SetError(error, "recycle bin not found");
        return false;
    }

    auto it = std::find_if(bin->items.begin(), bin->items.end(),
        [&](const LaunchItem& item) { return item.id == last_deleted_.item.id; });
    if (it == bin->items.end()) {
        has_last_deleted_ = false;
        SetError(error, "deleted item is no longer in recycle bin");
        return false;
    }

    auto* target = FindGroup(last_deleted_.from_group_id);
    if (target == nullptr) {
        SetError(error, "original group no longer exists");
        return false;
    }

    const auto bin_index = static_cast<std::size_t>(std::distance(bin->items.begin(), it));
    const auto index = std::min(last_deleted_.index, target->items.size());
    const auto detail = "name=" + last_deleted_.item.name + " group=" + last_deleted_.from_group_name;
    target->items.insert(target->items.begin() + static_cast<std::ptrdiff_t>(index), std::move(*it));
    bin->items.erase(bin->items.begin() + static_cast<std::ptrdiff_t>(bin_index));
    if (!SaveData(error)) {
        bin->items.insert(bin->items.begin() + static_cast<std::ptrdiff_t>(bin_index),
                          std::move(target->items[index]));
        target->items.erase(target->items.begin() + static_cast<std::ptrdiff_t>(index));
        return false;
    }
    has_last_deleted_ = false;
    AppendJournal("undo_delete", detail);
    return true;
}

namespace {
// A separator belongs to the layout, not to the sortable applications on either side.
template <class Compare>
void SortSections(std::vector<LaunchItem>& items, Compare compare) {
    auto first = items.begin();
    for (auto it = items.begin(); it != items.end(); ++it) {
        if (it->item_type != "separator") continue;
        std::stable_sort(first, it, compare);
        first = it + 1;
    }
    std::stable_sort(first, items.end(), compare);
}
} // namespace

bool LauncherBackend::SortGroupItemsByName(const std::string& group_id, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    if (IsRecycleBinId(group_id)) {
        SetError(error, "recycle bin is managed automatically");
        return false;
    }

    Group* group = FindGroup(group_id);
    if (group == nullptr) {
        SetError(error, "group not found");
        return false;
    }

    auto original = group->items;
    SortSections(group->items,
        [](const LaunchItem& lhs, const LaunchItem& rhs) {
            return ToLowerAscii(lhs.name) < ToLowerAscii(rhs.name);
        });

    if (!SaveData(error)) {
        group->items.swap(original);
        return false;
    }
    AppendJournal("sort_group", "id=" + group->id + " name=" + group->name + " count=" + std::to_string(group->items.size()));
    return true;
}

bool LauncherBackend::SortGroupItemsByLaunchCount(const std::string& group_id, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    if (IsRecycleBinId(group_id)) {
        SetError(error, "recycle bin is managed automatically");
        return false;
    }

    Group* group = FindGroup(group_id);
    if (group == nullptr) {
        SetError(error, "group not found");
        return false;
    }

    // stable_sort 降序：次数相同的条目保持原有相对顺序。
    auto original = group->items;
    SortSections(group->items,
        [](const LaunchItem& lhs, const LaunchItem& rhs) {
            return lhs.launch_count > rhs.launch_count;
        });

    if (!SaveData(error)) {
        group->items.swap(original);
        return false;
    }
    AppendJournal("sort_group_by_count", "id=" + group->id + " name=" + group->name + " count=" + std::to_string(group->items.size()));
    return true;
}

bool LauncherBackend::SetItemEnabled(const std::string& group_id, const std::string& item_id, bool enabled, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    if (IsRecycleBinId(group_id)) {
        SetError(error, "cannot modify recycle bin directly");
        return false;
    }

    Group* group = FindGroup(group_id);
    if (group == nullptr) {
        SetError(error, "group not found");
        return false;
    }
    auto it = std::find_if(group->items.begin(), group->items.end(), [&](const LaunchItem& i) { return i.id == item_id; });
    if (it == group->items.end()) {
        SetError(error, "item not found");
        return false;
    }
    if (it->enabled == enabled) {
        return true; // 幂等：状态未变不落盘。
    }
    const auto detail = "id=" + it->id + " name=" + it->name + " enabled=" + (enabled ? "1" : "0");
    const bool previous = it->enabled;
    it->enabled = enabled;
    if (!SaveData(error)) { it->enabled = previous; return false; }
    AppendJournal("set_item_enabled", detail);
    return true;
}

bool LauncherBackend::SetItemPinned(const std::string& group_id, const std::string& item_id,
                                    bool pinned, std::string* error) {
    if (!EnsureLoaded(error)) return false;
    Group* group = FindGroup(group_id);
    if (!group) { SetError(error, "group not found"); return false; }
    if (group->hidden || IsRecycleBinId(group_id)) {
        SetError(error, "cannot modify hidden group"); return false;
    }
    auto item = std::find_if(group->items.begin(), group->items.end(),
        [&](const LaunchItem& entry) { return entry.id == item_id; });
    if (item == group->items.end()) { SetError(error, "item not found"); return false; }
    if (item->item_type == "separator") { SetError(error, "cannot pin separator"); return false; }
    if (item->pinned == pinned) return true;
    const bool previous = item->pinned;
    item->pinned = pinned;
    if (!SaveData(error)) { item->pinned = previous; return false; }
    AppendJournal("set_item_pinned", "id=" + item_id + " pinned=" + (pinned ? "1" : "0"));
    return true;
}

bool LauncherBackend::ClearRecent(std::string* error) {
    if (!EnsureLoaded(error)) return false;
    std::vector<std::pair<LaunchItem*, std::int64_t>> changed;
    for (auto& group : data_.groups) {
        for (auto& item : group.items) {
            if (item.last_used_ms != 0) changed.emplace_back(&item, item.last_used_ms);
        }
    }
    if (changed.empty()) return true;
    for (auto& entry : changed) entry.first->last_used_ms = 0;
    if (!SaveData(error)) {
        for (const auto& entry : changed) entry.first->last_used_ms = entry.second;
        return false;
    }
    AppendJournal("clear_recent", "count=" + std::to_string(changed.size()));
    return true;
}

namespace {

// Only convert plain, drive-qualified paths. A parameter string can contain many paths;
// trying to reinterpret it as a path could change quoting or command semantics.
std::string ConvertPath(const std::string& text, bool relative, const std::filesystem::path& dir) {
    if (text.empty() || dir.empty() || !dir.is_absolute()) return text;
    if (!relative) {
        if (text.size() < 4) return text;
        const auto token = text.substr(0, 4);
        const bool app = !_stricmp(token.c_str(), "%rp%") || !_stricmp(token.c_str(), "%pr%");
        const bool drive = !_stricmp(token.c_str(), "%cr%") || !_stricmp(token.c_str(), "%rr%");
        if (!app && !drive) return text;
        auto base = (app ? dir : dir.root_path()).u8string();
        if (base.empty()) return text;
        const bool duplicate = (base.back() == '\\' || base.back() == '/') && text.size() > 4 &&
                               (text[4] == '\\' || text[4] == '/');
        return base + text.substr(duplicate ? 5 : 4);
    }
    if (text.size() < 3 || text[1] != ':' || (text[2] != '\\' && text[2] != '/') ||
        text.find_first_of("%\"<>|?*:\r\n", 2) != std::string::npos) return text;
    auto path = std::filesystem::u8path(text).make_preferred();
    if (path.root_name().native().size() != 2 || _wcsicmp(path.root_name().c_str(), dir.root_name().c_str())) return text;
    for (const auto& part : path) if (part == L".." || part == L".") return text;
    auto base = dir.native();
    std::replace(base.begin(), base.end(), L'/', L'\\');
    while (base.size() > 2 && base.back() == L'\\') base.pop_back();
    const auto& full = path.native();
    if (full.size() >= base.size() && !_wcsnicmp(full.c_str(), base.c_str(), base.size()) &&
        (full.size() == base.size() || full[base.size()] == L'\\')) {
        return "%rp%" + launcher::util::WideToUtf8(full.substr(base.size()));
    }
    return "%cr%" + launcher::util::WideToUtf8(full.substr(3));
}

constexpr std::string LaunchItem::*kPathFields[] = {
    &LaunchItem::target_path, &LaunchItem::icon_location, &LaunchItem::working_dir
};

void MakePortable(LaunchItem& item, const std::filesystem::path& dir) {
    if (item.item_type == "separator") return;
    for (auto field : kPathFields) item.*field = ConvertPath(item.*field, true, dir);
}
} // namespace

std::optional<PathPreview> LauncherBackend::PreviewItemPaths(bool relative, std::string* error) const {
    if (!EnsureLoaded(error)) return std::nullopt;
    if (!app_dir_.is_absolute()) {
        SetError(error, "app dir unknown");
        return std::nullopt;
    }
    PathPreview preview;
    for (std::size_t g = 0; g < data_.groups.size(); ++g) {
        const auto& group = data_.groups[g];
        for (std::size_t i = 0; i < group.items.size(); ++i) {
            const auto& item = group.items[i];
            if (item.item_type == "separator") continue;
            const auto previous = preview.changes.size();
            for (auto field : kPathFields) {
                const auto& before = item.*field;
                auto after = ConvertPath(before, relative, app_dir_);
                if (before == after) continue;
                const auto token = ToLowerAscii((relative ? after : before).substr(0, 4));
                if (token == "%rp%" || token == "%pr%") ++preview.app_paths;
                else ++preview.drive_paths;
                preview.changes.push_back({g, i, field, before, std::move(after)});
            }
            if (previous != preview.changes.size()) ++preview.items;
        }
    }
    return preview;
}

int LauncherBackend::ConvertItemPaths(bool relative, std::string* error, const PathPreview* expected) {
    auto plan = PreviewItemPaths(relative, error);
    if (!plan) return -1;
    if (expected && !std::equal(plan->changes.begin(), plan->changes.end(), expected->changes.begin(),
        expected->changes.end(), [](const PathChange& a, const PathChange& b) {
            return a.group == b.group && a.item == b.item && a.field == b.field && a.before == b.before && a.after == b.after;
        })) {
        SetError(error, "paths changed since preview");
        return -1;
    }
    if (plan->changes.empty()) return 0;
    ProfileLock lock;
    if (!lock.Acquired(error) || !DataUnchanged(error)) return -1;
    const auto backup = base_dir_ / "backups" / "before-conversion.json";
    const auto original = SerializeCurrentData();
    if (!WriteTextAtomic(backup, original, error) || ReadTextFile(backup) != original) {
        SetError(error, "failed to create or verify pre-conversion backup");
        return -1;
    }
    auto swap_paths = [&] {
        for (auto& c : plan->changes) (data_.groups[c.group].items[c.item].*c.field).swap(c.after);
    };
    swap_paths();
    if (!SaveData(error)) {
        swap_paths();
        return -1;
    }
    AppendJournal("convert_paths", "to=" + std::string(relative ? "relative" : "absolute") +
                  " count=" + std::to_string(plan->items));
    return static_cast<int>(plan->items);
}

std::string LauncherBackend::AddGroup(const std::string& name, std::string* error) {
    if (!EnsureLoaded(error)) {
        return {};
    }
    const auto group_name = Trim(name);
    if (group_name.empty()) {
        SetError(error, "group name is empty");
        return {};
    }
    const auto found = std::find_if(data_.groups.begin(), data_.groups.end(), [&](const Group& g) {
        return !g.hidden && ToLowerAscii(g.name) == ToLowerAscii(group_name);
    });
    if (found != data_.groups.end()) {
        SetError(error, "group already exists");
        return {};
    }

    int max_order = -1;
    for (const auto& g : data_.groups) {
        if (!g.hidden) {
            max_order = std::max(max_order, g.order);
        }
    }

    if (max_order == std::numeric_limits<int>::max()) {
        SetError(error, "group order overflow");
        return {};
    }
    Group g;
    g.id = GenerateId("group");
    g.name = group_name;
    g.order = max_order + 1;
    data_.groups.push_back(g);

    if (!SaveData(error)) {
        data_.groups.pop_back();
        return {};
    }
    AppendJournal("add_group", "id=" + g.id + " name=" + g.name);
    return g.id;
}

bool LauncherBackend::RenameGroup(const std::string& group_id, const std::string& name, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    const auto next_name = Trim(name);
    if (next_name.empty()) {
        SetError(error, "group name is empty");
        return false;
    }

    const auto conflict = std::find_if(data_.groups.begin(), data_.groups.end(), [&](const Group& g) {
        return !g.hidden && g.id != group_id && ToLowerAscii(g.name) == ToLowerAscii(next_name);
    });
    if (conflict != data_.groups.end()) {
        SetError(error, "group already exists");
        return false;
    }

    auto* group = FindGroup(group_id);
    if (!group) {
        SetError(error, "group not found");
        return false;
    }
    if (group->hidden) {
        SetError(error, "cannot rename recycle bin");
        return false;
    }

    const auto old_name = group->name;
    const auto detail = "id=" + group->id + " from=" + old_name + " to=" + next_name;
    group->name = next_name;
    if (!SaveData(error)) { group->name = old_name; return false; }
    AppendJournal("rename_group", detail);
    return true;
}

bool LauncherBackend::DeleteGroup(const std::string& group_id, const std::string& target_group_id, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }

    if (data_.groups.size() <= 1) {
        SetError(error, "cannot delete the last group");
        return false;
    }

    if (IsRecycleBinId(group_id)) {
        SetError(error, "cannot delete recycle bin");
        return false;
    }
    if (IsRecycleBinId(target_group_id)) {
        SetError(error, "cannot merge into recycle bin");
        return false;
    }

    auto delete_it = std::find_if(data_.groups.begin(), data_.groups.end(), [&](const Group& g) { return g.id == group_id; });
    if (delete_it == data_.groups.end()) {
        SetError(error, "group not found");
        return false;
    }

    auto target_it = std::find_if(data_.groups.begin(), data_.groups.end(), [&](const Group& g) {
        return g.id == target_group_id && g.id != group_id;
    });
    if (target_it == data_.groups.end()) {
        SetError(error, "target group not found");
        return false;
    }

    // Capture identifiers before erasing a group: callers may pass references into data_.
    const auto deleted_id = delete_it->id;
    const auto destination_id = target_it->id;
    const auto detail = "id=" + deleted_id + " name=" + delete_it->name + " merged_into=" + destination_id;
    const auto deleted_index = static_cast<std::size_t>(std::distance(data_.groups.begin(), delete_it));
    const auto target_index = static_cast<std::size_t>(std::distance(data_.groups.begin(), target_it));
    const auto target_size = target_it->items.size();
    std::vector<int> original_orders;
    original_orders.reserve(data_.groups.size());
    for (const auto& group : data_.groups) original_orders.push_back(group.order);

    target_it->items.insert(target_it->items.end(), delete_it->items.begin(), delete_it->items.end());
    Group deleted = std::move(*delete_it);
    data_.groups.erase(data_.groups.begin() + static_cast<std::ptrdiff_t>(deleted_index));

    std::vector<Group*> ordered;
    ordered.reserve(data_.groups.size());
    for (auto& group : data_.groups) ordered.push_back(&group);
    std::sort(ordered.begin(), ordered.end(), [](const Group* lhs, const Group* rhs) {
        return lhs->order < rhs->order;
    });
    for (int i = 0; i < static_cast<int>(ordered.size()); ++i) ordered[i]->order = i;

    if (!SaveData(error)) {
        const auto remaining_target = target_index - (target_index > deleted_index ? 1 : 0);
        data_.groups[remaining_target].items.resize(target_size);
        data_.groups.insert(data_.groups.begin() + static_cast<std::ptrdiff_t>(deleted_index), std::move(deleted));
        for (std::size_t i = 0; i < original_orders.size(); ++i) data_.groups[i].order = original_orders[i];
        return false;
    }
    if (settings_.current_group && *settings_.current_group == deleted_id)
        settings_.current_group = destination_id;
    AppendJournal("delete_group", detail);
    return true;
}

bool LauncherBackend::UpsertItem(const std::string& group_id, const ItemInput& input, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    auto* group = FindGroup(group_id);
    if (!group) {
        SetError(error, "group not found");
        return false;
    }
    if (group->hidden) {
        SetError(error, "cannot modify recycle bin directly");
        return false;
    }

    auto& items = group->items;
    auto found = input.id ? std::find_if(items.begin(), items.end(), [&](const LaunchItem& i) {
        return i.id == *input.id;
    }) : items.end();
    const bool adding = found == items.end();
    LaunchItem item = adding ? LaunchItem{} : *found;
    if (adding) item.id = input.id ? *input.id : GenerateId("item");
    item.item_type = input.item_type.value_or(IsSeparatorItem(input.name, input.target_path, input.icon_location) ? "separator" : "app");
    if (item.id.empty() || (item.item_type != "app" && item.item_type != "separator")) {
        SetError(error, "invalid item id or type");
        return false;
    }
    if (adding) {
        for (const auto& existing : data_.groups) {
            if (std::any_of(existing.items.begin(), existing.items.end(),
                            [&](const auto& row) { return row.id == item.id; })) {
                SetError(error, "duplicate item id");
                return false;
            }
        }
    }
    item.name = Trim(input.name);
    item.alias = Trim(input.alias);
    item.target_path = Trim(input.target_path);
    item.icon_location = Trim(input.icon_location);
    if (item.item_type == "app" && item.icon_location.empty()) item.icon_location = item.target_path;
    item.arguments = Trim(input.arguments);
    item.working_dir = Trim(input.working_dir);
    item.enabled = input.enabled.value_or(item.enabled);
    if (settings_.auto_relative_paths) MakePortable(item, app_dir_);
    const auto detail = "id=" + item.id + " name=" + item.name + " group=" + group->name;
    if (adding) {
        auto pos = items.end();
        if (!input.insert_before_id.empty()) {
            pos = std::find_if(items.begin(), items.end(), [&](const auto& row) { return row.id == input.insert_before_id; });
            if (pos == items.end()) {
                SetError(error, "insertion anchor not found");
                return false;
            }
        }
        found = items.insert(pos, std::move(item));
    } else {
        std::swap(*found, item);
    }
    if (!SaveData(error)) {
        if (adding) items.erase(found);
        else std::swap(*found, item);
        return false;
    }
    AppendJournal(adding ? "add_item" : "update_item", detail);
    return true;
}

bool LauncherBackend::DeleteItem(const std::string& group_id, const std::string& item_id, std::string* error) {
    if (!EnsureLoaded(error)) return false;

    // Both arguments can alias elements of the vectors modified below.
    const auto source_id = group_id;
    const auto selected_id = item_id;
    auto* group = FindGroup(source_id);
    if (!group) { SetError(error, "group not found"); return false; }
    const bool permanent = IsRecycleBinId(source_id);
    if (!permanent && group->hidden) {
        SetError(error, "cannot modify hidden groups directly"); return false;
    }
    auto it = std::find_if(group->items.begin(), group->items.end(),
        [&](const LaunchItem& item) { return item.id == selected_id; });
    if (it == group->items.end()) { SetError(error, "item not found"); return false; }
    const auto index = static_cast<std::size_t>(std::distance(group->items.begin(), it));

    if (permanent) {
        const auto detail = "id=" + selected_id + " name=" + it->name;
        auto removed = std::move(*it);
        group->items.erase(it);
        if (!SaveData(error)) {
            group->items.insert(group->items.begin() + static_cast<std::ptrdiff_t>(index), std::move(removed));
            return false;
        }
        if (has_last_deleted_ && last_deleted_.item.id == selected_id) has_last_deleted_ = false;
        AppendJournal("purge_item", detail);
        return true;
    }

    DeletedItemSnapshot snapshot;
    snapshot.item = *it;
    snapshot.from_group_id = group->id;
    snapshot.from_group_name = group->name;
    snapshot.index = index;
    const auto detail = "id=" + selected_id + " name=" + snapshot.item.name +
        " from=" + snapshot.from_group_name + " to=recycle_bin";
    const bool created_bin = FindGroup(kRecycleBinGroupId) == nullptr;
    auto* bin = EnsureRecycleBin();
    group = FindGroup(source_id); // EnsureRecycleBin can reallocate data_.groups.
    bin->items.push_back(std::move(group->items[index]));
    group->items.erase(group->items.begin() + static_cast<std::ptrdiff_t>(index));
    if (!SaveData(error)) {
        group->items.insert(group->items.begin() + static_cast<std::ptrdiff_t>(index), std::move(bin->items.back()));
        bin->items.pop_back();
        if (created_bin) data_.groups.pop_back();
        return false;
    }
    last_deleted_ = std::move(snapshot);
    has_last_deleted_ = true;
    AppendJournal("delete_item", detail);
    return true;
}

bool LauncherBackend::MoveItem(const std::string& group_id, const std::string& item_id, const std::string& target_group_id, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    if (group_id == target_group_id) {
        SetError(error, "source and target group are the same");
        return false;
    }
    const bool restoring = IsRecycleBinId(group_id);
    if (IsRecycleBinId(target_group_id)) {
        SetError(error, "cannot move into recycle bin; use delete");
        return false;
    }

    auto* from = FindGroup(group_id);
    auto* to = FindGroup(target_group_id);
    if (!from) {
        SetError(error, "source group not found");
        return false;
    }
    if (!to) {
        SetError(error, "target group not found");
        return false;
    }

    if (to->hidden || (from->hidden && !restoring)) {
        SetError(error, "cannot move items to or from hidden groups");
        return false;
    }
    auto it = std::find_if(from->items.begin(), from->items.end(), [&](const LaunchItem& item) { return item.id == item_id; });
    if (it == from->items.end()) {
        SetError(error, "item not found");
        return false;
    }

    const auto index = static_cast<std::size_t>(std::distance(from->items.begin(), it));
    // item_id may refer to the row we are about to move. Consume undo only after commit.
    const bool restores_last = restoring && has_last_deleted_ && last_deleted_.item.id == it->id;
    const auto detail = "id=" + it->id + " from=" + from->name + " to=" + to->name;
    to->items.push_back(std::move(*it));
    from->items.erase(from->items.begin() + static_cast<std::ptrdiff_t>(index));
    if (!SaveData(error)) {
        from->items.insert(from->items.begin() + static_cast<std::ptrdiff_t>(index), std::move(to->items.back()));
        to->items.pop_back();
        return false;
    }
    if (restores_last) has_last_deleted_ = false;
    AppendJournal(restoring ? "restore_item" : "move_item", detail);
    return true;
}

bool LauncherBackend::ReorderGroup(const std::string& group_id, int target_index, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    if (IsRecycleBinId(group_id)) {
        SetError(error, "cannot reorder recycle bin");
        return false;
    }
    if (data_.groups.empty()) {
        SetError(error, "group list is empty");
        return false;
    }

    std::vector<Group*> ordered;
    ordered.reserve(data_.groups.size());
    for (auto& group : data_.groups) {
        if (!group.hidden) {
            ordered.push_back(&group);
        }
    }
    std::sort(ordered.begin(), ordered.end(), [](const Group* lhs, const Group* rhs) {
        return lhs->order < rhs->order;
    });

    const auto from_it = std::find_if(ordered.begin(), ordered.end(), [&](const Group* group) {
        return group->id == group_id;
    });
    if (from_it == ordered.end()) {
        SetError(error, "group not found");
        return false;
    }

    const int count = static_cast<int>(ordered.size());
    if (target_index < 0 || target_index >= count) {
        SetError(error, "target index out of range");
        return false;
    }

    const int from_index = static_cast<int>(std::distance(ordered.begin(), from_it));
    if (from_index == target_index) {
        return true;
    }

    if (from_index < target_index) {
        std::rotate(ordered.begin() + from_index, ordered.begin() + from_index + 1, ordered.begin() + target_index + 1);
    } else {
        std::rotate(ordered.begin() + target_index, ordered.begin() + from_index, ordered.begin() + from_index + 1);
    }

    std::vector<int> previous;
    previous.reserve(ordered.size());
    for (int i = 0; i < static_cast<int>(ordered.size()); ++i) {
        previous.push_back(ordered[i]->order);
        ordered[i]->order = i;
    }
    if (!SaveData(error)) {
        for (std::size_t i = 0; i < ordered.size(); ++i) ordered[i]->order = previous[i];
        return false;
    }
    AppendJournal("reorder_group", "id=" + group_id + " to_index=" + std::to_string(target_index));
    return true;
}

bool LauncherBackend::ReorderItemInGroup(const std::string& group_id, const std::string& item_id, int target_index, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }

    auto* group = FindGroup(group_id);
    if (!group) {
        SetError(error, "group not found");
        return false;
    }

    const int count = static_cast<int>(group->items.size());
    if (count == 0) {
        SetError(error, "item list is empty");
        return false;
    }
    if (target_index < 0 || target_index >= count) {
        SetError(error, "target index out of range");
        return false;
    }

    const auto from_it = std::find_if(group->items.begin(), group->items.end(), [&](const LaunchItem& item) {
        return item.id == item_id;
    });
    if (from_it == group->items.end()) {
        SetError(error, "item not found");
        return false;
    }

    const int from_index = static_cast<int>(std::distance(group->items.begin(), from_it));
    if (from_index == target_index) {
        return true;
    }

    const auto move = [&items = group->items](int from, int to) {
        auto start = items.begin();
        if (from < to) std::rotate(start + from, start + from + 1, start + to + 1);
        else std::rotate(start + to, start + from, start + from + 1);
    };
    move(from_index, target_index);
    if (!SaveData(error)) {
        move(target_index, from_index);
        return false;
    }
    AppendJournal("reorder_item", "id=" + group->items[target_index].id + " group=" + group->name + " to_index=" + std::to_string(target_index));
    return true;
}

std::string LauncherBackend::BasenameNoExt(const std::string& path) {
    std::filesystem::path p(path);
    return p.stem().string();
}

std::string LauncherBackend::PercentDecodePath(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%' && i + 2 < input.size()) {
            const auto hex = input.substr(i + 1, 2);
            char* end = nullptr;
            const auto val = static_cast<char>(std::strtol(hex.c_str(), &end, 16));
            if (end && *end == '\0') {
                out.push_back(val);
                i += 2;
                continue;
            }
        }
        out.push_back(input[i]);
    }
    return out;
}

std::string LauncherBackend::NormalizeDroppedPath(const std::string& raw_path) {
    auto value = Trim(raw_path);
    if (!value.empty() && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
    }

    auto lower = ToLowerAscii(value);
    if (lower.rfind("file://", 0) == 0) {
        if (lower.rfind("file:///", 0) == 0) {
            value = value.substr(8);
        } else {
            value = value.substr(7);
        }
        std::replace(value.begin(), value.end(), '/', '\\');
        value = PercentDecodePath(value);
    }

    return value;
}

std::size_t LauncherBackend::CreateItemsFromDroppedPaths(const std::string& group_id, const std::vector<std::string>& paths, std::string* error) {
    if (!EnsureLoaded(error)) {
        return 0;
    }

    auto* group = FindGroup(group_id);
    if (!group) {
        SetError(error, "group not found");
        return 0;
    }
    if (IsRecycleBinId(group_id)) {
        SetError(error, "cannot drop into recycle bin");
        return 0;
    }

    std::size_t created = 0;
    for (const auto& raw : paths) {
        auto dropped = NormalizeDroppedPath(raw);
        if (dropped.empty()) {
            continue;
        }

        std::string target = dropped;
        std::string args;
        bool is_shortcut = false;

        auto lower = ToLowerAscii(dropped);
        if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".lnk") {
            is_shortcut = true;
            if (shortcut_resolver_ == nullptr) {
                continue;
            }
            auto resolved = shortcut_resolver_->Resolve(dropped);
            if (!resolved.has_value()) {
                continue;
            }
            target = Trim(resolved->first);
            args = Trim(resolved->second);
            if (target.empty()) {
                continue;
            }
        }

        // 快捷方式的显示名取 .lnk 文件自身（去掉后缀），而不是解析出来的 exe 名；
        // 其余文件沿用目标路径基名并去掉扩展名。手动按 '/' '\\' 与 ASCII '.' 切分，
        // 不走 std::filesystem，避免 UTF-8 路径经 ACP 窄编码转换产生乱码。
        const std::string& name_source = is_shortcut ? dropped : target;
        std::string base = name_source.substr(name_source.find_last_of("/\\") + 1);
        const std::string base_lower = ToLowerAscii(base);
        if (is_shortcut) {
            if (base_lower.size() >= 4 && base_lower.substr(base_lower.size() - 4) == ".lnk") {
                base.resize(base.size() - 4);
            }
        } else {
            const auto dot = base.rfind('.');
            if (dot != std::string::npos && dot > 0) {
                base.resize(dot);
            }
        }
        auto name = Trim(base);
        if (name.empty()) {
            continue;
        }

        LaunchItem item;
        item.id = GenerateId("item");
        item.item_type = "app";
        item.name = name;
        item.target_path = target;
        item.icon_location = target;
        item.arguments = args;
        item.launch_count = 0;
        item.enabled = true;
        if (settings_.auto_relative_paths) MakePortable(item, app_dir_);
        group->items.push_back(std::move(item));
        ++created;
    }

    if (created > 0) {
        if (!SaveData(error)) {
            group->items.resize(group->items.size() - created);
            return 0;
        }
        AppendJournal("import_drop", "count=" + std::to_string(created) + " group=" + group->name);
    }
    return created;
}

} // namespace core

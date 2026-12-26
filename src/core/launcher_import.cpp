#include "launcher_core.h"
#include "launcher_core_internal.h"
#include "portable_path.h"

#include <limits>
#include <map>
#include <tuple>
#include <unordered_set>

namespace core {
namespace {
using Json = ca::json::JsonValue;

bool StringField(const Json& obj, const char* key, bool required = false) {
    const auto* value = FindField(obj, key);
    return value ? value->is_string() : !required;
}
bool BoolField(const Json& obj, const char* key) {
    const auto* value = FindField(obj, key);
    return !value || value->is_bool();
}
bool IntField(const Json& obj, const char* key, std::int64_t low, std::int64_t high) {
    const auto* value = FindField(obj, key);
    return !value || (value->is_int() && value->as_int_or(low) >= low && value->as_int_or(high) <= high);
}

// Accept text backups with a BOM. Never guess a binary format or a system code page.
bool DecodeBackupText(std::string& text) {
    if (text.compare(0, 3, "\xef\xbb\xbf") == 0) text.erase(0, 3);
    else if (text.compare(0, 2, "\xff\xfe") == 0 || text.compare(0, 2, "\xfe\xff") == 0) {
        if (text.size() % 2 != 0) return false;
        const bool little = static_cast<unsigned char>(text[0]) == 0xff;
        std::wstring wide;
        wide.reserve((text.size() - 2) / 2);
        for (std::size_t i = 2; i < text.size(); i += 2) {
            const auto hi = static_cast<unsigned char>(text[i + (little ? 1 : 0)]);
            const auto lo = static_cast<unsigned char>(text[i + (little ? 0 : 1)]);
            wide.push_back(static_cast<wchar_t>((hi << 8) | lo));
        }
        text = launcher::util::WideToUtf8(wide);
        if (launcher::util::Utf8ToWide(text) != wide) return false;
    }
    return text.find('\0') == std::string::npos;
}
} // namespace

std::optional<ImportPlan> LauncherBackend::PreviewImport(const std::filesystem::path& path, std::string* error) {
    if (!EnsureLoaded(error)) return std::nullopt;
    return BuildImportPlan(path, error);
}

std::optional<LauncherData> LauncherBackend::ParseDataset(std::string text, bool* legacy, std::string* error) {
    std::string parse_error;
    if (!DecodeBackupText(text)) {
        SetError(error, "invalid or unsupported text encoding"); return std::nullopt;
    }
    auto parsed = ParseJsonText(text, &parse_error);
    if (!parsed || !parsed->root().is_object()) {
        SetError(error, "invalid import JSON: " + parse_error); return std::nullopt;
    }
    const auto& root = parsed->root();
    LauncherData incoming;
    const auto* version = FindField(root, "version");
    const auto* groups = FindField(root, "groups");
    const bool is_legacy = legacy && !version && !groups;
    if (legacy) *legacy = is_legacy;
    if (!is_legacy) {
        std::unordered_set<std::string> group_ids, item_ids;
        if (!version || !version->is_int() || version->as_int_or(0) != 2 || !groups || !groups->is_array()) {
            SetError(error, "invalid v2 version or groups"); return std::nullopt;
        }
        for (const auto& jg : groups->as_array()) {
            if (!jg.is_object() || !StringField(jg, "id", true) || !StringField(jg, "name", true) ||
                !IntField(jg, "order", 0, std::numeric_limits<int>::max()) ||
                !BoolField(jg, "hidden")) {
                SetError(error, "invalid v2 group"); return std::nullopt;
            }
            Group g;
            g.id = GetStr(jg, "id", ""); g.name = GetStr(jg, "name", "");
            g.order = GetInt(jg, "order", 0); g.hidden = GetBool(jg, "hidden", false);
            const auto* items = FindField(jg, "items");
            if (Trim(g.id).empty() || Trim(g.name).empty() || g.hidden != IsRecycleBinId(g.id) ||
                !group_ids.insert(g.id).second || !items || !items->is_array()) {
                SetError(error, "invalid or duplicate v2 group id or items"); return std::nullopt;
            }
            for (const auto& ji : items->as_array()) {
                if (!ji.is_object() || !StringField(ji, "id", true) || !StringField(ji, "name", true) ||
                    !StringField(ji, "itemType") || !StringField(ji, "targetPath") ||
                    !StringField(ji, "iconLocation") || !StringField(ji, "arguments") ||
                    !StringField(ji, "workingDir") || !StringField(ji, "alias") || !BoolField(ji, "enabled") ||
                    !BoolField(ji, "pinned") ||
                    !IntField(ji, "lastUsedMs", 0, std::numeric_limits<std::int64_t>::max()) ||
                    !IntField(ji, "launchCount", 0, std::numeric_limits<std::int64_t>::max())) {
                    SetError(error, "invalid v2 item"); return std::nullopt;
                }
                LaunchItem item;
                item.id = GetStr(ji, "id", ""); item.name = GetStr(ji, "name", "");
                if (item.id.empty() || !item_ids.insert(item.id).second) {
                    SetError(error, "invalid or duplicate v2 item id"); return std::nullopt;
                }
                item.item_type = GetStr(ji, "itemType", "app");
                if (item.item_type != "app" && item.item_type != "separator") {
                    SetError(error, "invalid v2 item type"); return std::nullopt;
                }
                item.target_path = GetStr(ji, "targetPath", "");
                item.icon_location = GetStr(ji, "iconLocation", "");
                item.arguments = GetStr(ji, "arguments", "");
                item.working_dir = GetStr(ji, "workingDir", "");
                item.alias = GetStr(ji, "alias", "");
                item.enabled = GetBool(ji, "enabled", true);
                item.pinned = GetBool(ji, "pinned", false);
                if (const auto* used = FindField(ji, "lastUsedMs")) item.last_used_ms = used->as_int_or(0);
                item.launch_count = GetU64(ji, "launchCount", 0);
                g.items.push_back(std::move(item));
            }
            incoming.groups.push_back(std::move(g));
        }
    } else {
        std::unordered_set<std::string> used_groups, used_items;
        for (const auto& group : data_.groups) {
            used_groups.insert(group.id);
            for (const auto& item : group.items) used_items.insert(item.id);
        }
        auto NewId = [&](const char* prefix, std::unordered_set<std::string>& used) {
            auto id = GenerateId(prefix);
            while (!used.insert(id).second) id = GenerateId(prefix);
            return id;
        };
        int order = 0;
        for (const auto& member : root.as_object()) {
            const auto name = ToStdString(member.first);
            if (Trim(name).empty() || !member.second.is_array()) {
                SetError(error, "invalid legacy group"); return std::nullopt;
            }
            Group g; g.id = NewId("group", used_groups); g.name = name; g.order = order++;
            for (const auto& ji : member.second.as_array()) {
                if (!ji.is_object() || !StringField(ji, "Name", true) || !StringField(ji, "TargetPath") ||
                    !StringField(ji, "IconLocation") || !StringField(ji, "Arguments") ||
                    !IntField(ji, "Count", 0, std::numeric_limits<std::int64_t>::max())) {
                    SetError(error, "invalid legacy item"); return std::nullopt;
                }
                LaunchItem item; item.id = NewId("item", used_items);
                item.name = GetStr(ji, "Name", ""); item.target_path = GetStr(ji, "TargetPath", "");
                item.icon_location = GetStr(ji, "IconLocation", ""); item.arguments = GetStr(ji, "Arguments", "");
                item.launch_count = GetU64(ji, "Count", 0);
                item.item_type = IsSeparatorItem(item.name, item.target_path, item.icon_location) ? "separator" : "app";
                g.items.push_back(std::move(item));
            }
            incoming.groups.push_back(std::move(g));
        }
    }
    if (std::none_of(incoming.groups.begin(), incoming.groups.end(), [](const Group& group) { return !group.hidden; })) {
        SetError(error, "no usable groups in import"); return std::nullopt;
    }
    return incoming;
}

std::optional<ImportPlan> LauncherBackend::BuildImportPlan(const std::filesystem::path& path, std::string* error) {
    auto text = ReadFileChecked(path, error);
    if (!text) return std::nullopt;
    ImportPlan plan;
    auto incoming = ParseDataset(std::move(*text), &plan.legacy, error);
    if (!incoming) return std::nullopt;
    plan.incoming = std::move(*incoming);
    plan.original = SerializeCurrentData();
    plan.merged = data_;
    std::unordered_set<std::string> item_ids, used_items;
    if (!plan.legacy) {
        for (const auto& group : plan.incoming.groups)
            for (const auto& item : group.items) item_ids.insert(item.id);
        for (const auto& group : data_.groups)
            for (const auto& item : group.items) used_items.insert(item.id);
    }
    auto pathKey = [&](const std::string& value) {
        auto key = ToLowerAscii(portable_path::Expand(value, app_dir_));
        std::replace(key.begin(), key.end(), '/', '\\');
        return key;
    };
    using Key = std::tuple<std::string, std::string, std::string, std::string>;
    auto mergeKey = [&](const LaunchItem& item) -> Key {
        // v2 spacers have stable IDs. Legacy rows are paired in source order below.
        if (!plan.legacy && item.item_type == "separator" && item.name.empty()) return {"blank", item.id, "", ""};
        if (item.item_type == "separator") return {"separator", item.name, "", ""};
        if (item.target_path.empty()) return {"empty", item.id, "", ""};
        return {"app", pathKey(item.target_path), item.arguments, pathKey(item.working_dir)};
    };
    int next_order = 0;
    for (const auto& g : plan.merged.groups) if (!g.hidden && g.order < std::numeric_limits<int>::max()) next_order = std::max(next_order, g.order + 1);
    for (const auto& incoming : plan.incoming.groups) {
        Group* target = nullptr;
        if (!plan.legacy) for (auto& g : plan.merged.groups) {
            if (g.id == incoming.id) { target = &g; break; }
        }
        if (!target) for (auto& g : plan.merged.groups) {
            if (!g.hidden && !incoming.hidden && ToLowerAscii(g.name) == ToLowerAscii(incoming.name)) { target = &g; break; }
        }
        if (!target) {
            Group g = incoming; g.items.clear();
            if (plan.legacy) {
                if (next_order == std::numeric_limits<int>::max()) {
                    SetError(error, "group order overflow"); return std::nullopt;
                }
                g.order = next_order++;
            }
            plan.merged.groups.push_back(std::move(g)); target = &plan.merged.groups.back();
        }
        // Each local row may satisfy at most one import row. Reserve v2 ID matches
        // first, then pair equal keys in order; never match a row just appended.
        std::map<Key, std::vector<std::size_t>> available;
        for (std::size_t i = target->items.size(); i > 0; --i) {
            const auto& local = target->items[i - 1];
            if (plan.legacy || !item_ids.count(local.id)) available[mergeKey(local)].push_back(i - 1);
        }
        for (const auto& item : incoming.items) {
            ++plan.total;
            if (!plan.legacy && used_items.count(item.id)) {
                ++plan.matched;
                continue;
            }
            auto found = available.find(mergeKey(item));
            if (found == available.end() || found->second.empty()) {
                target->items.push_back(item);
                ++plan.added;
            } else {
                ++plan.matched;
                const auto index = found->second.back();
                found->second.pop_back();
                if (plan.legacy) {
                    auto& match = target->items[index];
                    match.launch_count = item.launch_count;
                    if (!item.name.empty()) match.name = item.name;
                }
            }
        }
    }
    return plan;
}

bool LauncherBackend::ApplyImport(const ImportPlan& plan, bool replace, std::string* error) {
    if (!EnsureLoaded(error)) return false;
    if (SerializeCurrentData() != plan.original) { SetError(error, "data changed since import preview"); return false; }
    ProfileLock lock;
    if (!lock.Acquired(error) || !DataUnchanged(error)) return false;
    const auto backup = base_dir_ / "backups" / "before-import.json";
    if (!WriteTextAtomic(backup, plan.original, error) || ReadTextFile(backup) != plan.original) {
        SetError(error, "failed to create or verify pre-import backup"); return false;
    }
    LauncherData previous = data_;
    data_ = replace ? plan.incoming : plan.merged;
    if (!SaveData(error)) { data_ = std::move(previous); return false; }
    has_last_deleted_ = false;
    last_deleted_ = {};
    AppendJournal("import", "added=" + std::to_string(plan.added) + " matched=" + std::to_string(plan.matched));
    return true;
}

std::size_t LauncherBackend::ImportPonerData(const std::filesystem::path& path, std::string* error) {
    auto plan = PreviewImport(path, error);
    if (!plan || plan->total == 0 || !ApplyImport(*plan, false, error)) return 0;
    return plan->total;
}
}

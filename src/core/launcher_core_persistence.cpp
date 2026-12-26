#include "launcher_core.h"
#include "layout_limits.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <map>

#include "launcher_core_internal.h"

namespace core {
namespace {
bool CheckSnapshot(const std::filesystem::path& path, const std::optional<std::string>& expected,
                   std::string* error) {
    std::error_code ec;
    if (expected ? ReadFileChecked(path, error) == expected : (!std::filesystem::exists(path, ec) && !ec)) return true;
    SetError(error, "文件已更改或无法读取，为避免覆盖未保存。请重新打开启动器后再试。");
    return false;
}

void NormalizeWindowSize(Settings& settings) {
    using namespace launcher::constants::layout;
    settings.group_panel_width = std::clamp<double>(settings.group_panel_width, kMinGroupPanelWidth, kMaxGroupPanelWidth);
    settings.main_window_width = std::clamp<double>(settings.main_window_width, kMinWindowWidth, kMaxWindowWidth);
    settings.main_window_height = std::clamp<double>(settings.main_window_height, kMinWindowHeight, kMaxWindowHeight);
}

// Validate the entire UTF-8 string while retaining only a UTF-16-safe prefix.
// Whitespace and control characters become spaces so the title remains one line.
std::string NormalizeWindowTitle(const std::string& title) {
    std::string result;
    std::size_t last_non_space = 0;
    std::size_t units = 0;
    bool full = false;
    for (std::size_t i = 0; i < title.size();) {
        const auto lead = static_cast<unsigned char>(title[i]);
        std::size_t count = 0;
        std::uint32_t codepoint = 0;
        if (lead <= 0x7F) { count = 1; codepoint = lead; }
        else if (lead >= 0xC2 && lead <= 0xDF) { count = 2; codepoint = lead & 0x1F; }
        else if (lead >= 0xE0 && lead <= 0xEF) { count = 3; codepoint = lead & 0x0F; }
        else if (lead >= 0xF0 && lead <= 0xF4) { count = 4; codepoint = lead & 0x07; }
        else return "Poner";
        if (count > title.size() - i) return "Poner";
        for (std::size_t j = 1; j < count; ++j) {
            const auto byte = static_cast<unsigned char>(title[i + j]);
            if ((byte & 0xC0) != 0x80) return "Poner";
            codepoint = (codepoint << 6) | (byte & 0x3F);
        }
        if ((count == 3 && codepoint < 0x800) || (count == 4 && codepoint < 0x10000) ||
            (codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF) return "Poner";
        const bool space = codepoint <= 0x20 || (codepoint >= 0x7F && codepoint <= 0xA0) ||
            codepoint == 0x1680 || (codepoint >= 0x2000 && codepoint <= 0x200A) ||
            codepoint == 0x2028 || codepoint == 0x2029 || codepoint == 0x202F ||
            codepoint == 0x205F || codepoint == 0x3000;
        const std::size_t length = space ? 1 : (codepoint > 0xFFFF ? 2 : 1);
        if (!full && !(space && result.empty())) {
            if (units + length > 48) full = true;
            else {
                if (space) result.push_back(' ');
                else { result.append(title, i, count); last_non_space = result.size(); }
                units += length;
            }
        }
        i += count;
    }
    result.resize(last_non_space);
    return result.empty() ? "Poner" : result;
}

void NormalizeAppearance(Settings& settings) {
    settings.window_title = NormalizeWindowTitle(settings.window_title);
    settings.locked = settings.lock_position && settings.lock_size && settings.lock_order;
    if (settings.icon_size != 16 && settings.icon_size != 20 && settings.icon_size != 24 && settings.icon_size != 32)
        settings.icon_size = 20;
    if (settings.hover_delay_ms < 100 || settings.hover_delay_ms > 1500) settings.hover_delay_ms = 0;
    if (settings.font_size != 12 && settings.font_size != 16) settings.font_size = 14;
    if (settings.opacity_percent != 80 && settings.opacity_percent != 90) settings.opacity_percent = 100;
    if (settings.theme < 0 || settings.theme > 2) settings.theme = 0;
    if (settings.search_engine < 0 || settings.search_engine > 2) settings.search_engine = 0;
    settings.list_density = std::clamp(settings.list_density, 0, 2);
}
} // namespace

LauncherData LauncherBackend::DefaultLauncherData() const {
    LauncherData data;
    data.version = 2;
    Group group;
    group.id = const_cast<LauncherBackend*>(this)->GenerateId("group");
    group.name = "Common";
    group.order = 0;
    data.groups.push_back(group);
    return data;
}

Settings LauncherBackend::ParsePonerCfg(const std::string& text) const {
    Settings settings;
    std::istringstream in(text);
    std::map<std::string, std::string> values;
    std::string line;
    while (std::getline(in, line)) {
        auto trimmed = Trim(line);
        if (trimmed.empty() || trimmed[0] == '[') {
            continue;
        }
        const auto pos = trimmed.find('=');
        if (pos == std::string::npos) {
            continue;
        }
        values[Trim(trimmed.substr(0, pos))] = Trim(trimmed.substr(pos + 1));
    }

    const auto it_hide = values.find("ExecuteHide");
    if (it_hide != values.end()) {
        auto value = ToLowerAscii(it_hide->second);
        settings.execute_hide = (value == "1" || value == "true");
    }

    auto it_current = values.find("CurrentTab");
    if (it_current == values.end()) {
        it_current = values.find("ActivatedTab");
    }
    if (it_current != values.end() && !Trim(it_current->second).empty()) {
        settings.current_group = it_current->second;
    }

    return settings;
}

bool LauncherBackend::SingleInstanceEnabled(const std::filesystem::path& base_dir) {
    const auto raw = ReadFileChecked(base_dir / "nassistant.settings.json", nullptr);
    if (!raw) return true;
    const auto parsed = ParseJsonText(*raw, nullptr);
    return !parsed || !parsed->root().is_object() || GetBool(parsed->root(), "singleInstance", true);
}

bool LauncherBackend::Load(std::string* error) {
    loaded_ = false;
    last_load_corrupted_ = false;
    ProfileLock lock;
    if (!lock.Acquired(error)) return false;
    saved_data_.reset();
    saved_settings_.reset();

    std::error_code ec;
    std::filesystem::create_directories(base_dir_, ec);
    if (ec) { SetError(error, "cannot create data directory: " + base_dir_.u8string()); return false; }
    const bool exists = std::filesystem::exists(data_path_, ec);
    if (ec) { SetError(error, "cannot access launcher data"); return false; }
    const bool has_settings = std::filesystem::exists(settings_path_, ec);
    if (ec) { SetError(error, "cannot access settings"); return false; }

    // A shortcut can start in a different directory. Prefer the original launch
    // directory, then try the executable's directory as a pair (data + cfg).
    // Do not mix files from two installations or rescan on every startup.
    auto source = legacy_root_;
    if (!app_dir_.empty() && app_dir_ != source &&
        (!exists || !has_settings) &&
        !std::filesystem::exists(source / "Data.json", ec) &&
        !std::filesystem::exists(source / "Poner.cfg", ec) &&
        std::filesystem::is_regular_file(app_dir_ / "Data.json", ec)) {
        source = app_dir_;
    }

    bool recover = false;
    if (exists) {
        auto raw = ReadFileChecked(data_path_, error);
        if (!raw) return false;
        std::string reason;
        saved_data_ = std::move(*raw);
        auto parsed = ParseDataset(*saved_data_, nullptr, &reason);
        if (parsed) {
            data_ = std::move(*parsed);
        } else {
            launcher::log::Warn("invalid launcher data: " + reason);
            recover = true;
            data_ = DefaultLauncherData();
        }
    } else {
        const auto legacy_data_path = source / "Data.json";
        const bool has_legacy = std::filesystem::exists(legacy_data_path, ec);
        if (ec) { SetError(error, "cannot access Data.json"); return false; }
        if (has_legacy) {
            auto plan = BuildImportPlan(legacy_data_path, error);
            if (!plan) return false;
            data_ = std::move(plan->incoming);
        } else {
            data_ = DefaultLauncherData();
        }
    }

    settings_ = Settings{};
    if (has_settings) {
        auto raw = ReadFileChecked(settings_path_, error);
        if (!raw) return false;
        std::string parse_error;
        auto parsed = ParseJsonText(*raw, &parse_error);
        if (!parsed || !parsed->root().is_object()) {
            SetError(error, "invalid nassistant.settings.json: " + parse_error);
            return false;
        }
        saved_settings_ = std::move(*raw);
        const auto& root = parsed->root();
        settings_.hotkey = GetStr(root, "hotkey", std::string("Alt+1"));
        settings_.window_title = GetStr(root, "windowTitle", std::string("Poner"));
        settings_.execute_hide = GetBool(root, "executeHide", true);
        settings_.execute_to_tray = GetBool(root, "executeToTray", false);
        settings_.show_notifications = GetBool(root, "showNotifications", true);
        settings_.confirm_reorder = GetBool(root, "confirmReorder", true);
        const bool legacy_lock = GetBool(root, "locked", false);
        settings_.lock_position = GetBool(root, "lockPosition", legacy_lock);
        settings_.lock_size = GetBool(root, "lockSize", legacy_lock);
        settings_.lock_order = GetBool(root, "lockOrder", legacy_lock);
        settings_.groups_on_right = GetBool(root, "groupsOnRight", false);
        settings_.hover_delay_ms = GetInt(root, "hoverDelayMs", 0);
        settings_.snap_edges = GetBool(root, "snapEdges", false);
        settings_.font_size = GetInt(root, "fontSize", 14);
        settings_.opacity_percent = GetInt(root, "opacityPercent", 100);
        settings_.theme = GetInt(root, "theme", 0);
        settings_.command_mode = GetBool(root, "commandMode", false);
        settings_.search_engine = GetInt(root, "searchEngine", 0);
        settings_.icon_size = GetInt(root, "iconSize", 20);
        settings_.list_density = GetInt(root, "listDensity", 1);
        NormalizeAppearance(settings_);
        settings_.auto_hide = GetBool(root, "autoHide", false);
        settings_.autorun = GetBool(root, "autorun", false);
        settings_.start_hidden = GetBool(root, "startHidden", false);
        settings_.single_instance = GetBool(root, "singleInstance", true);
        settings_.close_minimize = GetBool(root, "closeMinimize", false);
        settings_.auto_relative_paths = GetBool(root, "autoRelativePaths", false);
        settings_.tray_icon = GetBool(root, "trayIcon", true);
        settings_.follow_cursor = GetBool(root, "followCursor", false);
        settings_.double_click_launch = GetBool(root, "doubleClickLaunch", false);
        settings_.double_click_rename_group = GetBool(root, "doubleClickRenameGroup", false);
        settings_.show_recycle_bin = GetBool(root, "showRecycleBin", true);
        settings_.backup_rolling_count = static_cast<int>(GetInt(root, "backupRollingCount", 5));
        settings_.backup_daily_days = static_cast<int>(GetInt(root, "backupDailyDays", 30));
        if (const auto* cg = FindField(root, "currentGroup"); cg != nullptr && cg->is_string()) {
            settings_.current_group = ToStdString(cg->as_string());
        }
        settings_.group_panel_width = GetF64(root, "groupPanelWidth", 220.0);
        settings_.main_window_width = GetF64(root, "mainWindowWidth", 1040.0);
        settings_.main_window_height = GetF64(root, "mainWindowHeight", 700.0);
        NormalizeWindowSize(settings_);
    } else {
        const auto cfg = source / "Poner.cfg";
        const bool has_cfg = std::filesystem::exists(cfg, ec);
        if (ec) { SetError(error, "cannot access Poner.cfg"); return false; }
        if (has_cfg) {
            auto text = ReadFileChecked(cfg, error);
            if (!text) return false;
            settings_ = ParsePonerCfg(*text);
        }
        if (!SaveSettings(error)) {
            return false;
        }
    }

    // A settings error must not consume the one opportunity to offer recovery.
    if (recover) {
        if (!BackupCorruptedJson(data_path_)) {
            SetError(error, "cannot back up corrupt data");
            return false;
        }
        // Keep the original until atomic replacement, and out of normal backup rotation.
        auto recovered = SerializeCurrentData();
        if (!WriteTextAtomic(data_path_, recovered, error)) return false;
        saved_data_ = std::move(recovered);
        last_load_corrupted_ = true;
    } else if (!exists && !SaveData(error)) {
        return false;
    }
    has_last_deleted_ = false;
    last_deleted_ = {};
    loaded_ = true;
    return true;
}

std::string LauncherBackend::SerializeCurrentData() const {
    ca::json::JsonDocument doc;
    auto& arena = doc.arena();
    ca::json::JsonValue root = ca::json::JsonValue::make_object();
    SetInt(root, arena, "version", data_.version);

    ca::json::JsonValue groups = ca::json::JsonValue::make_array();
    for (const auto& g : data_.groups) {
        ca::json::JsonValue jg = ca::json::JsonValue::make_object();
        SetStr(jg, arena, "id", g.id);
        SetStr(jg, arena, "name", g.name);
        SetInt(jg, arena, "order", g.order);
        SetBool(jg, arena, "hidden", g.hidden);
        ca::json::JsonValue items = ca::json::JsonValue::make_array();
        for (const auto& i : g.items) {
            ca::json::JsonValue ji = ca::json::JsonValue::make_object();
            SetStr(ji, arena, "id", i.id);
            SetStr(ji, arena, "itemType", i.item_type);
            SetStr(ji, arena, "name", i.name);
            SetStr(ji, arena, "targetPath", i.target_path);
            SetStr(ji, arena, "iconLocation", i.icon_location);
            SetStr(ji, arena, "alias", i.alias);
            SetBool(ji, arena, "pinned", i.pinned);
            SetInt(ji, arena, "lastUsedMs", i.last_used_ms);
            SetStr(ji, arena, "workingDir", i.working_dir);
            SetStr(ji, arena, "arguments", i.arguments);
            SetInt(ji, arena, "launchCount", static_cast<std::int64_t>(i.launch_count));
            SetBool(ji, arena, "enabled", i.enabled);
            items.append(std::move(ji));
        }
        jg.set(arena.intern("items"), std::move(items));
        groups.append(std::move(jg));
    }
    root.set(arena.intern("groups"), std::move(groups));
    doc.root() = std::move(root);

    return SerializeDocument(doc);
}

bool LauncherBackend::DataUnchanged(std::string* error) const {
    return CheckSnapshot(data_path_, saved_data_, error);
}

bool LauncherBackend::SaveData(std::string* error) const {
    ProfileLock lock;
    if (!lock.Acquired(error) || !DataUnchanged(error)) return false;
    std::filesystem::path rolling;
    if (!SnapshotBeforeSave(rolling, error)) return false;
    auto serialized = SerializeCurrentData();
    if (!WriteTextAtomic(data_path_, serialized, error)) {
        // Repeated failed attempts must not evict older, useful restore points.
        std::error_code ec;
        if (!rolling.empty()) std::filesystem::remove(rolling, ec);
        return false;
    }
    saved_data_ = std::move(serialized);
    if (!rolling.empty()) {
        PruneBackups(rolling.parent_path(), std::clamp(settings_.backup_rolling_count, 2, 20),
                     std::clamp(settings_.backup_daily_days, 3, 90));
    }
    return true;
}

bool LauncherBackend::SaveSettings(std::string* error) const {
    ca::json::JsonDocument doc;
    auto& arena = doc.arena();
    ca::json::JsonValue root = ca::json::JsonValue::make_object();
    SetStr(root, arena, "hotkey", settings_.hotkey);
    SetStr(root, arena, "windowTitle", settings_.window_title);
    SetBool(root, arena, "executeHide", settings_.execute_hide);
    SetBool(root, arena, "executeToTray", settings_.execute_to_tray);
    SetBool(root, arena, "showNotifications", settings_.show_notifications);
    SetBool(root, arena, "confirmReorder", settings_.confirm_reorder);
    SetBool(root, arena, "locked", settings_.locked);
    SetBool(root, arena, "lockPosition", settings_.lock_position);
    SetBool(root, arena, "lockSize", settings_.lock_size);
    SetBool(root, arena, "lockOrder", settings_.lock_order);
    SetBool(root, arena, "groupsOnRight", settings_.groups_on_right);
    SetInt(root, arena, "hoverDelayMs", settings_.hover_delay_ms);
    SetBool(root, arena, "snapEdges", settings_.snap_edges);
    SetInt(root, arena, "fontSize", settings_.font_size);
    SetInt(root, arena, "opacityPercent", settings_.opacity_percent);
    SetInt(root, arena, "theme", settings_.theme);
    SetBool(root, arena, "commandMode", settings_.command_mode);
    SetInt(root, arena, "searchEngine", settings_.search_engine);
    SetInt(root, arena, "iconSize", settings_.icon_size);
    SetInt(root, arena, "listDensity", settings_.list_density);
    SetBool(root, arena, "autoHide", settings_.auto_hide);
    SetBool(root, arena, "autorun", settings_.autorun);
    SetBool(root, arena, "startHidden", settings_.start_hidden);
    SetBool(root, arena, "singleInstance", settings_.single_instance);
    SetBool(root, arena, "closeMinimize", settings_.close_minimize);
    SetBool(root, arena, "autoRelativePaths", settings_.auto_relative_paths);
    SetBool(root, arena, "trayIcon", settings_.tray_icon);
    SetBool(root, arena, "followCursor", settings_.follow_cursor);
    SetBool(root, arena, "doubleClickLaunch", settings_.double_click_launch);
    SetBool(root, arena, "doubleClickRenameGroup", settings_.double_click_rename_group);
    SetBool(root, arena, "showRecycleBin", settings_.show_recycle_bin);
    SetF64(root, arena, "backupRollingCount", static_cast<double>(settings_.backup_rolling_count));
    SetF64(root, arena, "backupDailyDays", static_cast<double>(settings_.backup_daily_days));
    if (settings_.current_group.has_value()) {
        SetStr(root, arena, "currentGroup", *settings_.current_group);
    } else {
        root.set(arena.intern("currentGroup"), ca::json::JsonValue::make_null());
    }
    SetF64(root, arena, "groupPanelWidth", settings_.group_panel_width);
    SetF64(root, arena, "mainWindowWidth", settings_.main_window_width);
    SetF64(root, arena, "mainWindowHeight", settings_.main_window_height);
    doc.root() = std::move(root);

    ProfileLock lock;
    if (!lock.Acquired(error) || !CheckSnapshot(settings_path_, saved_settings_, error)) return false;
    auto serialized = SerializeDocument(doc);
    if (!WriteTextAtomic(settings_path_, serialized, error)) return false;
    saved_settings_ = std::move(serialized);
    return true;
}

bool LauncherBackend::EnsureLoaded(std::string* error) const {
    if (!loaded_) {
        SetError(error, "backend not loaded");
        return false;
    }
    return true;
}

bool LauncherBackend::SnapshotBeforeSave(std::filesystem::path& rolling, std::string* error) const {
    if (!saved_data_) return true; // Initial installation.
    std::error_code ec;
    const auto dir = base_dir_ / "backups";
    const auto fail = [&]() {
        SetError(error, "无法创建数据备份，未覆盖当前文件。请检查备份目录和磁盘空间。");
        return false;
    };
    const auto& previous = saved_data_;
    std::filesystem::create_directories(dir, ec);
    if (ec) return fail();

    const auto now = std::chrono::system_clock::now();
    const auto daily = dir / ("launcher.v2." + FormatDateStamp(now) + ".json");
    const bool has_daily = std::filesystem::exists(daily, ec);
    if (ec || (has_daily && !std::filesystem::is_regular_file(daily, ec))) return fail();
    if (!has_daily && !WriteTextAtomic(daily, *previous, error)) return fail();

    // Choose a sequence after the newest sibling, even when retention has removed
    // the first snapshot of this second or the launcher has just restarted.
    const std::string prefix = "launcher.v2." + FormatFileStamp(now);
    int sequence = 0;
    for (std::filesystem::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec)) {
        const auto name = it->path().filename().u8string();
        if (name.compare(0, prefix.size(), prefix) || ClassifyBackupName(name) != "rolling") continue;
        const int suffix = name[prefix.size()] == '_' ? std::stoi(name.substr(prefix.size() + 1, 6)) : 0;
        sequence = std::max(sequence, suffix + 1);
    }
    if (ec || sequence > 999999) return fail();
    char suffix[8]{};
    if (sequence) std::snprintf(suffix, sizeof(suffix), "_%06d", sequence);
    rolling = dir / (prefix + suffix + ".json");
    if (!WriteTextAtomic(rolling, *previous, error)) return fail();
    return true;
}

void LauncherBackend::AppendJournal(const std::string& action, const std::string& detail) const {
    std::error_code ec;
    std::filesystem::create_directories(base_dir_, ec);

    std::ofstream out(base_dir_ / "operations.log", std::ios::app | std::ios::binary);
    if (!out) {
        launcher::log::Warn("open operations.log failed");
        return;
    }
    out << FormatJournalTimestamp(std::chrono::system_clock::now()) << " | " << action << " | " << detail << "\n";
    if (!out.good()) {
        launcher::log::Warn("write operations.log failed");
    }
}

bool LauncherBackend::ExportData(const std::filesystem::path& target_path, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }
    if (target_path.empty()) {
        SetError(error, "export path is empty");
        return false;
    }

    std::error_code ec;
    if (target_path.has_parent_path()) {
        std::filesystem::create_directories(target_path.parent_path(), ec);
    }

    // 导出属于可回滚动作（只新增外部副本，不触碰当前数据），不走备份轮转。
    if (!WriteTextAtomic(target_path, SerializeCurrentData(), error)) {
        return false;
    }

    AppendJournal("export_data", "to=" + target_path.u8string());
    return true;
}

bool LauncherBackend::UpdateSettings(const Settings& settings, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }

    Settings next = settings;
    // Callers using the original single switch can still toggle all locks together.
    if (next.locked != settings_.locked && next.lock_position == settings_.lock_position &&
        next.lock_size == settings_.lock_size && next.lock_order == settings_.lock_order) {
        next.lock_position = next.lock_size = next.lock_order = next.locked;
    }
    NormalizeAppearance(next);
    next.hotkey = Trim(next.hotkey);
    NormalizeWindowSize(next);
    next.backup_rolling_count = std::clamp(next.backup_rolling_count, 2, 20);
    next.backup_daily_days = std::clamp(next.backup_daily_days, 3, 90);

    std::swap(settings_, next);
    if (!SaveSettings(error)) {
        std::swap(settings_, next);
        return false;
    }

    AppendJournal("update_settings",
        "hotkey=" + settings_.hotkey +
        " execute_hide=" + (settings_.execute_hide ? "1" : "0") +
        " execute_to_tray=" + (settings_.execute_to_tray ? "1" : "0") +
        " locked=" + (settings_.locked ? "1" : "0") +
        " auto_hide=" + (settings_.auto_hide ? "1" : "0") +
        " autorun=" + (settings_.autorun ? "1" : "0") +
        " start_hidden=" + (settings_.start_hidden ? "1" : "0") +
        " close_minimize=" + (settings_.close_minimize ? "1" : "0") +
        " double_click=" + (settings_.double_click_launch ? "1" : "0") +
        " backups=" + std::to_string(settings_.backup_rolling_count) + "/" + std::to_string(settings_.backup_daily_days) +
        " panel_width=" + std::to_string(static_cast<int>(settings_.group_panel_width)));
    return true;
}

std::vector<BackupEntry> LauncherBackend::ListBackups() const {
    std::vector<BackupEntry> out;
    const auto backup_dir = base_dir_ / "backups";
    std::error_code ec;
    if (!std::filesystem::exists(backup_dir, ec)) {
        return out;
    }

    for (std::filesystem::directory_iterator it(backup_dir, ec), end; it != end && !ec; it.increment(ec)) {
        const auto& entry = *it;
        if (!entry.is_regular_file(ec)) continue;
        const auto name = entry.path().filename().u8string();
        const auto kind = ClassifyBackupName(name);
        if (kind.empty()) {
            continue;
        }
        BackupEntry item;
        item.path = entry.path();
        item.name = name;
        item.kind = kind;
        const auto mtime = std::filesystem::last_write_time(entry.path(), ec);
        if (!ec) {
            item.modified_time = std::chrono::duration_cast<std::chrono::seconds>(
                mtime.time_since_epoch()).count();
        }
        item.size = entry.file_size(ec);
        out.push_back(std::move(item));
    }

    std::sort(out.begin(), out.end(), [](const BackupEntry& lhs, const BackupEntry& rhs) {
        // The daily snapshot represents the start of its day, not the latest save.
        const auto date = lhs.name.compare(12, 8, rhs.name, 12, 8);
        if (date) return date > 0;
        if (lhs.kind != rhs.kind) return lhs.kind == "rolling";
        return lhs.name > rhs.name;
    });
    return out;
}

bool LauncherBackend::RestoreFromBackup(const std::filesystem::path& backup_path, std::string* error) {
    if (!EnsureLoaded(error)) {
        return false;
    }

    auto raw = ReadFileChecked(backup_path, error);
    if (!raw) return false;
    auto candidate = ParseDataset(std::move(*raw), nullptr, error);
    if (!candidate) return false;

    std::swap(data_, *candidate);
    if (!SaveData(error)) {
        std::swap(data_, *candidate);
        return false;
    }
    has_last_deleted_ = false;
    last_deleted_ = {};
    last_load_corrupted_ = false;
    AppendJournal("restore_backup", "from=" + backup_path.filename().u8string());
    return true;
}

std::string LauncherBackend::ComputeDataMd5Hex(std::string* error) const {
    if (!std::filesystem::exists(data_path_)) {
        SetError(error, "data file not found");
        return {};
    }
    const auto content = ReadTextFile(data_path_);
    return ComputeMd5Hex(content, error);
}

bool LauncherBackend::ConsumeLastLoadCorrupted() {
    return std::exchange(last_load_corrupted_, false);
}

} // namespace core

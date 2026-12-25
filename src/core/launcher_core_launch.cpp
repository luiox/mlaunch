#include "launcher_core.h"

#include <chrono>
#include <limits>
#include <string>
#include <vector>

#include "launcher_core_internal.h"
#include "portable_path.h"

namespace core {

std::vector<std::string> LauncherBackend::SplitWindowsArgs(const std::string& arguments) {
    std::vector<std::string> out;
    std::string current;
    bool in_quotes = false;
    for (char ch : arguments) {
        if (ch == '"') {
            in_quotes = !in_quotes;
            continue;
        }
        if (!in_quotes && (ch == ' ' || ch == '\t')) {
            if (!current.empty()) {
                out.push_back(current);
                current.clear();
            }
            continue;
        }
        current.push_back(ch);
    }
    if (!current.empty()) {
        out.push_back(current);
    }
    return out;
}

LaunchResult LauncherBackend::Launch(const std::string& group_id, const std::string& item_id, std::string* error) {
    LaunchResult result;
    if (!EnsureLoaded(error)) {
        result.message = error ? *error : "backend not loaded";
        return result;
    }

    auto* group = FindGroup(group_id);
    if (!group) {
        SetError(error, "group not found");
        result.message = "group not found";
        return result;
    }
    if (IsRecycleBinId(group_id)) {
        SetError(error, "item is in recycle bin");
        result.message = "item is in recycle bin";
        return result;
    }

    auto it = std::find_if(group->items.begin(), group->items.end(), [&](const LaunchItem& item) { return item.id == item_id; });
    if (it == group->items.end()) {
        SetError(error, "item not found");
        result.message = "item not found";
        return result;
    }

    if (it->item_type == "separator") {
        SetError(error, "separator item cannot be launched");
        result.message = "separator item cannot be launched";
        return result;
    }

    if (!it->enabled) {
        SetError(error, "item is disabled");
        result.message = "item is disabled";
        return result;
    }

    if (Trim(it->target_path).empty()) {
        SetError(error, "target path is empty");
        result.message = "target path is empty";
        return result;
    }

    if (launch_executor_ == nullptr) {
        SetError(error, "no launch executor installed");
        result.message = "no launch executor installed";
        return result;
    }

    const std::string launch_target = portable_path::Expand(it->target_path, app_dir_);
    const std::string launch_args = portable_path::Expand(it->arguments, app_dir_);
    const std::string launch_workdir = portable_path::Expand(it->working_dir, app_dir_);

    // 全部组（包括回收站）参与排序，避免恢复条目后出现并列时间。
    std::int64_t latest = 0;
    for (const auto& candidate_group : data_.groups) {
        for (const auto& candidate : candidate_group.items) {
            latest = std::max(latest, candidate.last_used_ms);
        }
    }
    // A malformed history value must never prevent launching an application.
    if (latest == std::numeric_limits<std::int64_t>::max()) latest = 0;
    std::string launch_error;
    if (!launch_executor_->Launch(launch_target, launch_args, launch_workdir, &launch_error)) {
        SetError(error, launch_error.empty() ? "launch failed" : launch_error);
        result.message = "launch failed";
        return result;
    }

    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const std::int64_t next_used = std::max<std::int64_t>(now_ms, latest + 1);
    const auto previous_count = it->launch_count;
    const auto previous_used = it->last_used_ms;
    // JSON history counters are signed 64-bit values. Never persist a negative count.
    if (it->launch_count < std::numeric_limits<std::int64_t>::max()) ++it->launch_count;
    it->last_used_ms = next_used;
    std::string save_error;
    if (!SaveData(&save_error)) {
        it->launch_count = previous_count;
        it->last_used_ms = previous_used;
        SetError(error, save_error.empty() ? "launch succeeded but saving history failed" :
            "launch succeeded but saving history failed: " + save_error);
        result.ok = true; // 进程已启动，不能报告为启动失败以免用户重复启动。
        result.message = "launched, but failed to save history: " + it->name;
        return result;
    }

    AppendJournal("launch", "id=" + it->id + " name=" + it->name + " count=" + std::to_string(it->launch_count));

    result.ok = true;
    result.message = "launched: " + it->name;
    return result;
}

} // namespace core

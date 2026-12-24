#pragma once

#include "launcher_core.h"
#include <cstddef>
#include <string>
#include <vector>

namespace core {

// Indices refer to the current LauncherData; consume results before mutating it.
struct SearchResult {
    std::size_t group_index = 0;
    std::size_t item_index = 0;
};

struct QuickAccess {
    std::vector<SearchResult> pinned, recent;
};

QuickAccess BuildQuickAccess(const LauncherData& data, std::size_t recent_limit = 10);

class LauncherSearch {
public:
    const std::vector<SearchResult>& Search(const LauncherData& data, const std::string& query);

private:
    struct Entry {
        SearchResult location;
        std::uint64_t launches = 0;
        std::string group_id, item_id, name, alias, initials, word_initials, lower_name, lower_alias;
    };
    std::vector<Entry> entries_;
    std::vector<SearchResult> results_;
    std::string last_query_;
    bool has_query_ = false;
    bool Refresh(const LauncherData& data);
};
}

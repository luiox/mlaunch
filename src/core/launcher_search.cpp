#include "launcher_search.h"

#include <algorithm>
#include <cctype>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace core {
namespace {
std::string Lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    return text;
}

// GB2312's level-one characters are arranged by pinyin. CP936 includes that range.
char HanInitial(wchar_t ch) {
    char bytes[4] = {};
    BOOL substituted = FALSE;
    int n = WideCharToMultiByte(936, WC_NO_BEST_FIT_CHARS, &ch, 1, bytes, 4, nullptr, &substituted);
    if (n != 2 || substituted) return 0;
    int code = (static_cast<unsigned char>(bytes[0]) << 8) | static_cast<unsigned char>(bytes[1]);
    static const int starts[] = {0xb0a1,0xb0c5,0xb2c1,0xb4ee,0xb6ea,0xb7a2,0xb8c1,0xb9fe,0xbbf7,0xbfa6,0xc0ac,0xc2e8,0xc4c3,0xc5b6,0xc5be,0xc6da,0xc8bb,0xc8f6,0xcbfa,0xcdda,0xcef4,0xd1b9,0xd4d1};
    static const char letters[] = "abcdefghjklmnopqrstwxyz";
    if (code < starts[0] || code > 0xd7f9) return 0;
    auto end = starts + sizeof(starts) / sizeof(starts[0]);
    return letters[std::upper_bound(starts, end, code) - starts - 1];
}

void MakeInitials(const std::string& name, std::string* pinyin, std::string* words) {
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0);
    if (count <= 0) return;
    std::wstring wide(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), &wide[0], count);
    bool word_start = true;
    for (wchar_t c : wide) {
        if (c < 128) {
            unsigned char a = static_cast<unsigned char>(c);
            if (std::isalnum(a)) {
                char lower = static_cast<char>(std::tolower(a));
                pinyin->push_back(lower);
                if (word_start) words->push_back(lower);
                word_start = false;
            } else {
                word_start = true;
            }
        } else {
            char initial = HanInitial(c);
            if (initial) { pinyin->push_back(initial); words->push_back(initial); }
            word_start = true;
        }
    }
}

bool Subsequence(const std::string& text, const std::string& query) {
    std::size_t pos = 0;
    for (char c : text) if (pos < query.size() && c == query[pos]) ++pos;
    return pos == query.size();
}
int Match(const std::string& text, const std::string& query, bool fuzzy) {
    if (text.empty()) return 100;
    if (text == query) return 0;
    if (text.compare(0, query.size(), query) == 0) return 1;
    if (text.find(query) != std::string::npos) return 2;
    if (fuzzy && Subsequence(text, query)) return 3;
    return 100;
}
}

QuickAccess BuildQuickAccess(const LauncherData& data, std::size_t recent_limit) {
    QuickAccess rows;
    for (std::size_t g = 0; g < data.groups.size(); ++g) {
        const auto& group = data.groups[g];
        if (group.hidden || LauncherBackend::IsRecycleBinId(group.id)) continue;
        for (std::size_t i = 0; i < group.items.size(); ++i) {
            const auto& item = group.items[i];
            if (!item.enabled || item.item_type == "separator") continue;
            if (item.pinned) {
                rows.pinned.push_back({g, i});
            } else if (item.last_used_ms > 0 && recent_limit) {
                // Keep just the newest N entries; ties retain their original order.
                auto& recent = rows.recent;
                auto pos = std::upper_bound(recent.begin(), recent.end(), item.last_used_ms,
                    [&data](std::int64_t time, const SearchResult& other) {
                        return time > data.groups[other.group_index].items[other.item_index].last_used_ms;
                    });
                if (pos == recent.end() && recent.size() == recent_limit) continue;
                recent.insert(pos, SearchResult{g, i});
                if (recent.size() > recent_limit) recent.pop_back();
            }
        }
    }
    return rows;
}

bool LauncherSearch::Refresh(const LauncherData& data) {
    std::size_t index = 0;
    bool changed = false;
    for (std::size_t g = 0; g < data.groups.size(); ++g) {
        const auto& group = data.groups[g];
        if (group.hidden) continue;
        for (std::size_t i = 0; i < group.items.size(); ++i) {
            const auto& item = group.items[i];
            if (item.item_type == "separator") continue;
            const auto& alias = item.alias;
            if (index >= entries_.size()) { entries_.emplace_back(); changed = true; }
            auto& e = entries_[index++];
            if (e.launches != item.launch_count) {
                changed = true;
                e.launches = item.launch_count;
            }
            if (e.group_id != group.id || e.item_id != item.id || e.name != item.name || e.alias != alias ||
                e.location.group_index != g || e.location.item_index != i) {
                changed = true;
                e.location = {g, i}; e.group_id = group.id; e.item_id = item.id;
                e.name = item.name; e.alias = alias;
                e.lower_name = Lower(item.name); e.lower_alias = Lower(alias);
                e.initials.clear(); e.word_initials.clear();
                MakeInitials(item.name, &e.initials, &e.word_initials);
            }
        }
    }
    if (entries_.size() != index) { entries_.resize(index); changed = true; }
    return changed;
}

const std::vector<SearchResult>& LauncherSearch::Search(const LauncherData& data, const std::string& query) {
    bool changed = Refresh(data);
    std::string q = Lower(query);
    if (!changed && has_query_ && q == last_query_) return results_;
    last_query_ = q; has_query_ = true; results_.clear();
    if (q.empty()) return results_;
    struct Ranked { SearchResult location; int score; std::uint64_t launches; };
    std::vector<Ranked> ranked;
    const bool ascii = std::all_of(q.begin(), q.end(), [](unsigned char c) { return c < 128; });
    for (const auto& e : entries_) {
        // Match quality first; prefer a name over an alias over initials on a tie.
        const int name = Match(e.lower_name, q, ascii);
        const int initials = std::min(Match(e.initials, q, false), Match(e.word_initials, q, false));
        const int alias = Match(e.lower_alias, q, ascii);
        const int score = std::min({3 * name, 3 * alias + 1, 3 * initials + 2});
        if (score < 100) ranked.push_back({e.location, score, e.launches});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        return a.score != b.score ? a.score < b.score : a.launches > b.launches;
    });
    for (const auto& row : ranked) results_.push_back(row.location);
    return results_;
}
}

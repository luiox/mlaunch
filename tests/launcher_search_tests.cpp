#include "launcher_search.h"
#include <gtest/gtest.h>

namespace {
core::LaunchItem Item(const char* id, const char* name) {
    core::LaunchItem item;
    item.id = id;
    item.name = name;
    return item;
}
core::LauncherData Data() {
    core::LauncherData data;
    core::Group group;
    group.id = "group";
    group.items = {Item("wechat", u8"微信"), Item("calculator", u8"计算器"),
                   Item("control", u8"控制面板"), Item("code", "Visual Studio Code"),
                   Item("exact", "vsc"), Item("same", "VSC")};
    data.groups.push_back(group);
    return data;
}
TEST(LauncherSearch, QuickAccessSeparatesPinsAndRecentAcrossGroupsWithoutReordering) {
    auto data = Data();
    auto& items = data.groups[0].items;
    items[0].last_used_ms = 5;
    items[1].last_used_ms = 10;
    items[2].last_used_ms = 10;
    items[3].last_used_ms = 100;
    items[3].pinned = true;
    core::Group other;
    other.id = "other";
    other.items = {Item("a", "A"), Item("b", "B")};
    other.items[0].last_used_ms = 12;
    other.items[1].pinned = true;
    data.groups.push_back(other);
    const auto quick = core::BuildQuickAccess(data, 3);
    ASSERT_EQ(quick.pinned.size(), 2u);
    EXPECT_EQ(quick.pinned[0].item_index, 3u);
    EXPECT_EQ(quick.pinned[1].group_index, 1u);
    ASSERT_EQ(quick.recent.size(), 3u);
    EXPECT_EQ(quick.recent[0].group_index, 1u);
    EXPECT_EQ(quick.recent[1].item_index, 1u);
    EXPECT_EQ(quick.recent[2].item_index, 2u);
    EXPECT_EQ(data.groups[0].items[0].id, "wechat");
    EXPECT_TRUE(core::BuildQuickAccess(data, 0).recent.empty());
}
TEST(LauncherSearch, QuickAccessExcludesHiddenDisabledSeparatorsAndUnused) {
    auto data = Data();
    auto& items = data.groups[0].items;
    items[0].enabled = false;
    items[0].pinned = true;
    items[1].item_type = "separator";
    items[1].last_used_ms = 30;
    auto hidden = data.groups[0];
    hidden.hidden = true;
    hidden.items[2].pinned = true;
    hidden.items[3].last_used_ms = 31;
    data.groups.push_back(hidden);
    const auto quick = core::BuildQuickAccess(data);
    EXPECT_TRUE(quick.recent.empty());
    EXPECT_TRUE(quick.pinned.empty());
}
TEST(LauncherSearch, PinyinAndEnglish) {
    auto data = Data();
    core::LauncherSearch search;
    ASSERT_EQ(search.Search(data, "wx").size(), 1u);
    EXPECT_EQ(search.Search(data, "wx")[0].item_index, 0u);
    ASSERT_EQ(search.Search(data, "jsq").size(), 1u);
    EXPECT_EQ(search.Search(data, "jsq")[0].item_index, 1u);
    ASSERT_EQ(search.Search(data, "kzmb").size(), 1u);
    EXPECT_EQ(search.Search(data, "kzmb")[0].item_index, 2u);
    const auto& rows = search.Search(data, "vsc");
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0].item_index, 4u);
    EXPECT_EQ(rows[1].item_index, 5u);
    EXPECT_EQ(rows[2].item_index, 3u);
    EXPECT_FALSE(search.Search(data, "vsde").empty());
}
TEST(LauncherSearch, ExactAliasBeatsFuzzyNameAndFrequencyBreaksTiesWithoutReorderingData) {
    auto data = Data();
    auto& items = data.groups[0].items;
    items[0].alias = "vsc";
    core::LauncherSearch search;
    const auto& first = search.Search(data, "vsc");
    ASSERT_EQ(first.size(), 4u);
    EXPECT_EQ(first[0].item_index, 4u);
    EXPECT_EQ(first[2].item_index, 0u);
    items[5].launch_count = 20;
    EXPECT_EQ(search.Search(data, "vsc")[0].item_index, 5u);
    EXPECT_EQ(items[4].id, "exact");
}
TEST(LauncherSearch, AliasRefreshesEvenWhenQueryIsUnchanged) {
    auto data = Data();
    core::LauncherSearch search;
    EXPECT_TRUE(search.Search(data, "chattool").empty());
    data.groups[0].items[0].alias = "ChatTool";
    ASSERT_EQ(search.Search(data, "chattool").size(), 1u);
    EXPECT_EQ(search.Search(data, "chattool")[0].item_index, 0u);
    data.groups[0].items[0].alias.clear();
    EXPECT_TRUE(search.Search(data, "chattool").empty());
}
TEST(LauncherSearch, RefreshesAfterMutationAndSkipsHiddenAndSeparators) {
    auto data = Data();
    core::LauncherSearch search;
    EXPECT_EQ(search.Search(data, "wx").size(), 1u);
    data.groups[0].items[0].name = "changed";
    EXPECT_TRUE(search.Search(data, "wx").empty());
    EXPECT_EQ(search.Search(data, "changed").size(), 1u);
    data.groups[0].items[0].item_type = "separator";
    EXPECT_TRUE(search.Search(data, "changed").empty());
    data.groups[0].hidden = true;
    EXPECT_TRUE(search.Search(data, "vsc").empty());
    EXPECT_TRUE(search.Search(data, "").empty());
}
}

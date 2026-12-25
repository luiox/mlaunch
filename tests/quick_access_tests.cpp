#include "launcher_core.h"

#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

class FakeExecutor : public core::LaunchExecutor {
public:
    bool succeed = true;
    bool Launch(const std::string&, const std::string&, const std::string&, std::string*) override {
        return succeed;
    }
};

class QuickAccessTest : public ::testing::Test {
protected:
    std::filesystem::path base;
    FakeExecutor executor;
    std::unique_ptr<core::LauncherBackend> backend;
    std::string error, group;

    void SetUp() override {
        wchar_t dir[MAX_PATH]{}, name[MAX_PATH]{};
        ASSERT_NE(GetTempPathW(MAX_PATH, dir), 0u);
        ASSERT_NE(GetTempFileNameW(dir, L"mqa", 0, name), 0u);
        ASSERT_TRUE(DeleteFileW(name));
        base = name;
        ASSERT_TRUE(std::filesystem::create_directory(base));
        backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
        ASSERT_TRUE(backend->Load(&error)) << error;
        group = backend->AddGroup("quick", &error);
        ASSERT_FALSE(group.empty()) << error;
    }
    void TearDown() override {
        backend.reset();
        std::error_code ec;
        std::filesystem::remove_all(base, ec);
        std::filesystem::remove_all(base.wstring() + L"_saved", ec);
    }
    const core::Group* FindGroup(const std::string& id) const {
        for (const auto& g : backend->Data().groups) if (g.id == id) return &g;
        return nullptr;
    }
    std::string Add(const std::string& name) {
        core::ItemInput input;
        input.name = name;
        input.target_path = name + ".exe";
        if (!backend->UpsertItem(group, input, &error)) return {};
        const auto* g = FindGroup(group);
        return g ? g->items.back().id : std::string{};
    }
    void WriteImport(const std::string& fields) {
        std::ofstream file(base / "import.json", std::ios::binary);
        file << R"({"version":2,"groups":[{"id":"import-group","name":"Imported","items":[{"id":"import-item","name":"Imported","targetPath":"app.exe")"
             << fields << R"(}]}]})";
    }
};

TEST_F(QuickAccessTest, LaunchAndPinPreserveOrderAndFailuresDoNotChangeHistory) {
    const auto a = Add("a"), b = Add("b");
    ASSERT_FALSE(a.empty()); ASSERT_FALSE(b.empty());
    ASSERT_TRUE(backend->SetItemPinned(group, b, true, &error)) << error;
    ASSERT_TRUE(backend->Launch(group, b, &error).ok) << error;
    const auto first_time = FindGroup(group)->items[1].last_used_ms;
    ASSERT_GT(first_time, 0);
    ASSERT_TRUE(backend->Launch(group, a, &error).ok) << error;
    const auto* g = FindGroup(group);
    EXPECT_EQ(g->items[0].id, a);
    EXPECT_EQ(g->items[1].id, b);
    EXPECT_GT(g->items[0].last_used_ms, first_time);
    EXPECT_TRUE(g->items[1].pinned);
    const auto previous = g->items[1];
    executor.succeed = false;
    EXPECT_FALSE(backend->Launch(group, b, &error).ok);
    EXPECT_EQ(FindGroup(group)->items[1].last_used_ms, previous.last_used_ms);
    EXPECT_EQ(FindGroup(group)->items[1].launch_count, previous.launch_count);
}

TEST_F(QuickAccessTest, EditMoveAndUndoRetainMetadataAndClearIncludesRecycleBin) {
    const auto id = Add("original");
    ASSERT_FALSE(id.empty());
    ASSERT_TRUE(backend->SetItemPinned(group, id, true, &error));
    ASSERT_TRUE(backend->Launch(group, id, &error).ok);
    const auto timestamp = FindGroup(group)->items[0].last_used_ms;
    core::ItemInput edit;
    edit.id = id; edit.name = "edited"; edit.target_path = "edited.exe";
    ASSERT_TRUE(backend->UpsertItem(group, edit, &error));
    EXPECT_TRUE(FindGroup(group)->items[0].pinned);
    EXPECT_EQ(FindGroup(group)->items[0].last_used_ms, timestamp);
    const auto destination = backend->AddGroup("other", &error);
    ASSERT_FALSE(destination.empty());
    ASSERT_TRUE(backend->MoveItem(group, id, destination, &error));
    ASSERT_TRUE(backend->DeleteItem(destination, id, &error));
    ASSERT_TRUE(backend->ClearRecent(&error));
    ASSERT_TRUE(backend->UndoLastDelete(&error));
    const auto* restored = FindGroup(destination);
    ASSERT_NE(restored, nullptr);
    ASSERT_EQ(restored->items.size(), 1u);
    EXPECT_TRUE(restored->items[0].pinned);
    EXPECT_EQ(restored->items[0].last_used_ms, 0);
}

TEST_F(QuickAccessTest, MetadataSurvivesReloadAndDisabledLaunchDoesNotUpdate) {
    const auto id = Add("saved");
    ASSERT_FALSE(id.empty());
    ASSERT_TRUE(backend->SetItemPinned(group, id, true, &error));
    ASSERT_TRUE(backend->Launch(group, id, &error).ok);
    const auto timestamp = FindGroup(group)->items[0].last_used_ms;
    ASSERT_TRUE(backend->SetItemEnabled(group, id, false, &error));
    EXPECT_FALSE(backend->Launch(group, id, &error).ok);
    EXPECT_EQ(FindGroup(group)->items[0].last_used_ms, timestamp);
    backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
    ASSERT_TRUE(backend->Load(&error)) << error;
    const auto* loaded = FindGroup(group);
    ASSERT_NE(loaded, nullptr);
    ASSERT_EQ(loaded->items.size(), 1u);
    EXPECT_TRUE(loaded->items[0].pinned);
    EXPECT_EQ(loaded->items[0].last_used_ms, timestamp);
    EXPECT_FALSE(loaded->items[0].enabled);
}

TEST_F(QuickAccessTest, SaveFailureLeavesOrderAndSeparatorsUntouched) {
    const auto first = Add("Z");
    const auto second = Add("A");
    ASSERT_FALSE(first.empty());
    ASSERT_FALSE(second.empty());
    const int original = FindGroup(group)->order;
    const auto other = backend->AddGroup("other", &error);
    ASSERT_FALSE(other.empty());
    const auto saved = std::filesystem::path(base.wstring() + L"_saved");
    std::filesystem::rename(base, saved);
    { std::ofstream block(base); ASSERT_TRUE(block.is_open()); }
    EXPECT_FALSE(backend->ReorderGroup(other, 0, &error));
    EXPECT_EQ(FindGroup(group)->order, original);
    EXPECT_FALSE(backend->ReorderItemInGroup(group, first, 1, &error));
    EXPECT_EQ(FindGroup(group)->items.front().id, first);
    EXPECT_FALSE(backend->SortGroupItemsByName(group, &error));
    EXPECT_EQ(FindGroup(group)->items.front().id, first);
    core::ItemInput blank;
    blank.item_type = "separator";
    blank.insert_before_id = second;
    EXPECT_FALSE(backend->UpsertItem(group, blank, &error));
    EXPECT_EQ(FindGroup(group)->items.size(), 2u);
    EXPECT_EQ(FindGroup(group)->items.back().id, second);
    std::filesystem::remove(base);
    std::filesystem::rename(saved, base);
}

TEST_F(QuickAccessTest, SaveFailureRollsBackPinAndRecent) {
    const auto id = Add("entry");
    ASSERT_FALSE(id.empty());
    ASSERT_TRUE(backend->Launch(group, id, &error).ok);
    const auto previous = FindGroup(group)->items[0];
    const std::filesystem::path saved(base.wstring() + L"_saved");
    std::filesystem::rename(base, saved);
    { std::ofstream block(base); ASSERT_TRUE(block.is_open()); }
    EXPECT_FALSE(backend->SetItemPinned(group, id, true, &error));
    EXPECT_FALSE(FindGroup(group)->items[0].pinned);
    EXPECT_FALSE(backend->ClearRecent(&error));
    EXPECT_EQ(FindGroup(group)->items[0].last_used_ms, previous.last_used_ms);
    error.clear();
    EXPECT_TRUE(backend->Launch(group, id, &error).ok);
    EXPECT_FALSE(error.empty()); // 执行器成功，但历史无法保存。
    EXPECT_EQ(FindGroup(group)->items[0].last_used_ms, previous.last_used_ms);
    EXPECT_EQ(FindGroup(group)->items[0].launch_count, previous.launch_count);
    std::filesystem::remove(base);
    std::filesystem::rename(saved, base);
}

TEST_F(QuickAccessTest, V2ImportValidatesAndPreservesFields) {
    WriteImport(R"(,"pinned":true,"lastUsedMs":1234567890123)");
    auto valid = backend->PreviewImport(base / "import.json", &error);
    ASSERT_TRUE(valid.has_value()) << error;
    ASSERT_EQ(valid->incoming.groups[0].items.size(), 1u);
    EXPECT_TRUE(valid->incoming.groups[0].items[0].pinned);
    EXPECT_EQ(valid->incoming.groups[0].items[0].last_used_ms, 1234567890123LL);
    WriteImport("");
    valid = backend->PreviewImport(base / "import.json", &error);
    ASSERT_TRUE(valid.has_value()) << error;
    EXPECT_FALSE(valid->incoming.groups[0].items[0].pinned);
    EXPECT_EQ(valid->incoming.groups[0].items[0].last_used_ms, 0);
    for (const char* fields : {R"(,"pinned":1)", R"(,"lastUsedMs":-1)",
                               R"(,"lastUsedMs":1.5)", R"(,"lastUsedMs":"1")"}) {
        WriteImport(fields);
        EXPECT_FALSE(backend->PreviewImport(base / "import.json", &error).has_value()) << fields;
    }
}

TEST_F(QuickAccessTest, NotificationAndReorderSettingsDefaultForOlderConfigs) {
    const char* configs[] = {
        R"({})",
        R"({"showNotifications":false})",
        R"({"confirmReorder":false})",
    };
    for (int i = 0; i < 3; ++i) {
        {
            std::ofstream file(base / "nassistant.settings.json", std::ios::binary | std::ios::trunc);
            ASSERT_TRUE(file.is_open());
            file << configs[i];
            ASSERT_TRUE(file.good());
        }
        backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
        ASSERT_TRUE(backend->Load(&error)) << error;
        EXPECT_EQ(backend->CurrentSettings().show_notifications, i != 1);
        EXPECT_EQ(backend->CurrentSettings().confirm_reorder, i != 2);
    }
}

TEST_F(QuickAccessTest, GroupRenameIsOptInAndIndependentOfDoubleClickLaunch) {
    EXPECT_FALSE(backend->CurrentSettings().double_click_rename_group);
    {
        std::ofstream legacy(base / "nassistant.settings.json", std::ios::binary | std::ios::trunc);
        legacy << R"({"doubleClickLaunch":true})";
        ASSERT_TRUE(legacy.good());
    }
    const auto reload = [&]() {
        backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
        return backend->Load(&error);
    };
    ASSERT_TRUE(reload()) << error;
    EXPECT_FALSE(backend->CurrentSettings().double_click_rename_group);
    for (bool enabled : {true, false}) {
        auto settings = backend->CurrentSettings();
        settings.double_click_rename_group = enabled;
        ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
        ASSERT_TRUE(reload()) << error;
        EXPECT_EQ(backend->CurrentSettings().double_click_rename_group, enabled);
        EXPECT_TRUE(backend->CurrentSettings().double_click_launch);
    }
}

TEST_F(QuickAccessTest, NotificationAndReorderSettingsSurviveReload) {
    for (bool notifications : {false, true}) {
        for (bool confirm : {false, true}) {
            auto settings = backend->CurrentSettings();
            settings.show_notifications = notifications;
            settings.confirm_reorder = confirm;
            ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
            backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
            ASSERT_TRUE(backend->Load(&error)) << error;
            EXPECT_EQ(backend->CurrentSettings().show_notifications, notifications);
            EXPECT_EQ(backend->CurrentSettings().confirm_reorder, confirm);
        }
    }
}

TEST_F(QuickAccessTest, WindowTitleNormalizesAndSurvivesReload) {
    const std::string chinese = "\xE4\xB8\xAD";
    const std::string emoji = "\xF0\x9F\x98\x80";
    std::string chinese48;
    for (int i = 0; i < 48; ++i) chinese48 += chinese;
    const struct { std::string input; std::string expected; } cases[] = {
        {"", "Poner"},
        {" \t\r\n", "Poner"},
        {"\xE3\x80\x80\xC2\xA0", "Poner"},
        {"  " + chinese + "\r\n" + emoji + "  ", chinese + "  " + emoji},
        {std::string(48, 'a') + "b", std::string(48, 'a')},
        {chinese48 + chinese, chinese48},
        {std::string(46, 'a') + emoji + "b", std::string(46, 'a') + emoji},
        {std::string(47, 'a') + emoji + "b", std::string(47, 'a')},
        {std::string("a\0b", 3), "a b"},
        {std::string("bad\xFF", 4), "Poner"},
        {std::string("\xED\xA0\x80", 3), "Poner"},
        {std::string("\xF0\x9F\x98", 3), "Poner"},
        {std::string(48, 'a') + std::string("\xC0\x80", 2), "Poner"},
    };
    for (const auto& test : cases) {
        auto settings = backend->CurrentSettings();
        settings.window_title = test.input;
        ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
        EXPECT_EQ(backend->CurrentSettings().window_title, test.expected);
        backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
        ASSERT_TRUE(backend->Load(&error)) << error;
        EXPECT_EQ(backend->CurrentSettings().window_title, test.expected);
    }
}

TEST_F(QuickAccessTest, WindowTitleOldAndMalformedSettingsAreSafe) {
    const char* configs[] = {
        R"({})",
        R"({"windowTitle":null})",
        R"({"windowTitle":123})",
        R"({"windowTitle":"\t\n"})",
    };
    for (const char* config : configs) {
        {
            std::ofstream file(base / "nassistant.settings.json", std::ios::binary | std::ios::trunc);
            ASSERT_TRUE(file.is_open());
            file << config;
            ASSERT_TRUE(file.good());
        }
        backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
        ASSERT_TRUE(backend->Load(&error)) << error;
        EXPECT_EQ(backend->CurrentSettings().window_title, "Poner");
    }
    {
        std::ofstream file(base / "nassistant.settings.json", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(file.is_open());
        file << R"({"windowTitle":"  first\nsecond  "})";
        ASSERT_TRUE(file.good());
    }
    backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
    ASSERT_TRUE(backend->Load(&error)) << error;
    EXPECT_EQ(backend->CurrentSettings().window_title, "first second");
    auto settings = backend->CurrentSettings();
    ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
    backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
    ASSERT_TRUE(backend->Load(&error)) << error;
    EXPECT_EQ(backend->CurrentSettings().window_title, "first second");

    {
        std::ofstream file(base / "nassistant.settings.json", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(file.is_open());
        file << "{\"windowTitle\":\"" << static_cast<char>(0xFF) << "\"}";
        ASSERT_TRUE(file.good());
    }
    backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", &executor, nullptr);
    error.clear();
    if (backend->Load(&error)) EXPECT_EQ(backend->CurrentSettings().window_title, "Poner");
    else EXPECT_FALSE(error.empty()); // A parser may reject invalid UTF-8 before normalization.
}

} // namespace

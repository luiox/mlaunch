#include "launcher_core.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <tuple>

#include <gtest/gtest.h>

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

namespace {

// 测试用假执行器：只记录调用，不真正启动进程。
class FakeLaunchExecutor : public core::LaunchExecutor {
public:
    bool Launch(const std::string& target_path, const std::string& arguments,
                const std::string& working_dir, std::string* error) override {
        launched.emplace_back(target_path, arguments, working_dir);
        return true;
    }

    std::vector<std::tuple<std::string, std::string, std::string>> launched;
};

// 测试用假解析器：对 .lnk 返回固定目标。
class FakeShortcutResolver : public core::ShortcutResolver {
public:
    std::optional<std::pair<std::string, std::string>> Resolve(const std::string& shortcut_path) override {
        return std::make_pair(std::string("C:\\resolved\\target.exe"), std::string("/resolved-arg"));
    }
};

std::filesystem::path MakeTempDir(const char* name) {
    const auto root = std::filesystem::temp_directory_path() / "nassistant_cpp_backend_tests" / name;
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    return root;
}

void WriteText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

const core::Group* FindGroupById(const core::LauncherBackend& b, const std::string& id) {
    for (const auto& g : b.Data().groups) {
        if (g.id == id) {
            return &g;
        }
    }
    return nullptr;
}

core::ItemInput MakeItemInput(const std::string& name, const std::string& path) {
    core::ItemInput input;
    input.name = name;
    input.target_path = path;
    input.icon_location = path;
    input.arguments = "";
    return input;
}

std::size_t CountBackups(const std::filesystem::path& base, const std::string& kind) {
    std::size_t count = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(base / "backups", ec)) {
        const auto name = entry.path().filename().string();
        if (name.compare(0, 12, "launcher.v2.") != 0) {
            continue;
        }
        if (name.size() < 17 || name.compare(name.size() - 5, 5, ".json") != 0) {
            continue;
        }
        const auto stamp = name.substr(12, name.size() - 17);
        const bool rolling = (stamp.size() == 15 || (stamp.size() == 22 && stamp[15] == '_')) && stamp[8] == '-';
        const bool daily = stamp.size() == 8;
        if (kind == "rolling" && rolling) ++count;
        if (kind == "daily" && daily) ++count;
    }
    return count;
}

TEST(BackendTest, ImportsLegacyDataJson) {
    const auto legacy = MakeTempDir("legacy_import");
    const auto base = MakeTempDir("base_import");

    WriteText(legacy / "Data.json", R"({
        "Common": [
            {
                "Name": "Everything",
                "TargetPath": "C:\\Program Files\\Everything\\Everything.exe",
                "IconLocation": "C:\\Program Files\\Everything\\Everything.exe",
                "Arguments": "",
                "Count": 12
            }
        ]
    })");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    ASSERT_FALSE(b.Data().groups.empty());
    EXPECT_EQ(b.Data().groups[0].name, "Common");
    ASSERT_FALSE(b.Data().groups[0].items.empty());
    EXPECT_EQ(b.Data().groups[0].items[0].name, "Everything");
    EXPECT_TRUE(std::filesystem::exists(base / "launcher.v2.json"));
}

TEST(BackendTest, GroupAndItemCrudWorks) {
    const auto legacy = MakeTempDir("legacy_crud");
    const auto base = MakeTempDir("base_crud");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto id = b.AddGroup("Tools", &error);
    ASSERT_FALSE(id.empty()) << error;
    ASSERT_TRUE(b.RenameGroup(id, "MyTools", &error)) << error;

    core::ItemInput input;
    input.name = "Procmon";
    input.target_path = "C:\\Tools\\Procmon.exe";
    input.icon_location = "C:\\Tools\\Procmon.exe";
    input.arguments = "";

    ASSERT_TRUE(b.UpsertItem(id, input, &error)) << error;

    const auto* group = [&]() -> const core::Group* {
        for (const auto& g : b.Data().groups) {
            if (g.id == id) {
                return &g;
            }
        }
        return nullptr;
    }();

    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->name, "MyTools");
    ASSERT_EQ(group->items.size(), 1u);
    const auto item_id = group->items[0].id;

    ASSERT_TRUE(b.DeleteItem(id, item_id, &error)) << error;

    const auto* group_after = [&]() -> const core::Group* {
        for (const auto& g : b.Data().groups) {
            if (g.id == id) {
                return &g;
            }
        }
        return nullptr;
    }();
    ASSERT_NE(group_after, nullptr);
    EXPECT_TRUE(group_after->items.empty());
}

TEST(BackendTest, MoveItemAcrossGroups) {
    const auto legacy = MakeTempDir("legacy_move");
    const auto base = MakeTempDir("base_move");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto g1 = b.AddGroup("G1", &error);
    const auto g2 = b.AddGroup("G2", &error);
    ASSERT_FALSE(g1.empty());
    ASSERT_FALSE(g2.empty());

    core::ItemInput input;
    input.name = "Notepad";
    input.target_path = "C:\\Windows\\notepad.exe";
    input.icon_location = "C:\\Windows\\notepad.exe";
    input.arguments = "";
    ASSERT_TRUE(b.UpsertItem(g1, input, &error)) << error;

    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == g1 && !g.items.empty()) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_FALSE(item_id.empty());

    ASSERT_TRUE(b.MoveItem(g1, item_id, g2, &error)) << error;

    std::size_t c1 = 0;
    std::size_t c2 = 0;
    for (const auto& g : b.Data().groups) {
        if (g.id == g1) c1 = g.items.size();
        if (g.id == g2) c2 = g.items.size();
    }
    EXPECT_EQ(c1, 0u);
    EXPECT_EQ(c2, 1u);
}

TEST(BackendTest, RecoversFromIncompatibleVersion) {
    const auto legacy = MakeTempDir("legacy_incompatible_version");
    const auto base = MakeTempDir("base_incompatible_version");

    WriteText(base / "launcher.v2.json", R"({
        "version": 999,
        "groups": []
    })");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    ASSERT_EQ(b.Data().version, 2);
    ASSERT_FALSE(b.Data().groups.empty());

    bool has_backup = false;
    for (const auto& entry : std::filesystem::directory_iterator(base)) {
        const auto name = entry.path().filename().string();
        if (name.find("launcher.v2.json.bad.") == 0) {
            has_backup = true;
            break;
        }
    }
    EXPECT_TRUE(has_backup);
}

TEST(BackendTest, RecoversFromCorruptedJson) {
    const auto legacy = MakeTempDir("legacy_corrupted_json");
    const auto base = MakeTempDir("base_corrupted_json");

    WriteText(base / "launcher.v2.json", "{ invalid json");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    ASSERT_FALSE(b.Data().groups.empty());

    bool has_backup = false;
    for (const auto& entry : std::filesystem::directory_iterator(base)) {
        const auto name = entry.path().filename().string();
        if (name.find("launcher.v2.json.bad.") == 0) {
            has_backup = true;
            break;
        }
    }
    EXPECT_TRUE(has_backup);
}

TEST(BackendTest, BackupRotationKeepsRecentFiveAndDailySnapshot) {
    const auto legacy = MakeTempDir("legacy_backup_rotation");
    const auto base = MakeTempDir("base_backup_rotation");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    for (int i = 0; i < 8; ++i) {
        ASSERT_TRUE(b.SaveData(&error)) << error;
    }

    EXPECT_EQ(CountBackups(base, "rolling"), std::size_t{5});
    EXPECT_EQ(b.ListBackups().size(), 6u);
    EXPECT_EQ(CountBackups(base, "daily"), std::size_t{1});
}

TEST(BackendTest, SoftDeleteMovesItemIntoHiddenRecycleBin) {
    const auto legacy = MakeTempDir("legacy_soft_delete");
    const auto base = MakeTempDir("base_soft_delete");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Procmon", "C:\\Tools\\Procmon.exe"), &error)) << error;

    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && !g.items.empty()) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_FALSE(item_id.empty());

    ASSERT_TRUE(b.DeleteItem(gid, item_id, &error)) << error;

    const auto* source = FindGroupById(b, gid);
    ASSERT_NE(source, nullptr);
    EXPECT_TRUE(source->items.empty());

    const auto* bin = FindGroupById(b, core::kRecycleBinGroupId);
    ASSERT_NE(bin, nullptr);
    EXPECT_TRUE(bin->hidden);
    ASSERT_EQ(bin->items.size(), 1u);
    EXPECT_EQ(bin->items[0].id, item_id);
}

TEST(BackendTest, UndoRestoresDeletedItemToOriginalPlace) {
    const auto legacy = MakeTempDir("legacy_undo");
    const auto base = MakeTempDir("base_undo");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("First", "C:\\Tools\\1.exe"), &error));
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Second", "C:\\Tools\\2.exe"), &error));

    std::string first_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && g.items.size() == 2) {
            first_id = g.items[0].id;
        }
    }
    ASSERT_FALSE(first_id.empty());

    ASSERT_TRUE(b.DeleteItem(gid, first_id, &error)) << error;
    ASSERT_TRUE(b.UndoLastDelete(&error)) << error;

    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 2u);
    EXPECT_EQ(group->items[0].id, first_id);

    const auto* bin = FindGroupById(b, core::kRecycleBinGroupId);
    ASSERT_NE(bin, nullptr);
    EXPECT_TRUE(bin->items.empty());
}

TEST(BackendTest, DeleteInsideRecycleBinPurgesPermanently) {
    const auto legacy = MakeTempDir("legacy_purge");
    const auto base = MakeTempDir("base_purge");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Procmon", "C:\\Tools\\Procmon.exe"), &error));

    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && !g.items.empty()) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_TRUE(b.DeleteItem(gid, item_id, &error)) << error;
    ASSERT_TRUE(b.DeleteItem(core::kRecycleBinGroupId, item_id, &error)) << error;

    const auto* bin = FindGroupById(b, core::kRecycleBinGroupId);
    ASSERT_NE(bin, nullptr);
    EXPECT_TRUE(bin->items.empty());

    std::string undo_error;
    EXPECT_FALSE(b.UndoLastDelete(&undo_error));
}

TEST(BackendTest, RecycleBinIsProtectedFromDirectModification) {
    const auto legacy = MakeTempDir("legacy_bin_guard");
    const auto base = MakeTempDir("base_bin_guard");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Procmon", "C:\\Tools\\Procmon.exe"), &error));
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Notepad", "C:\\Tools\\Notepad.exe"), &error));

    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && g.items.size() == 2) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_TRUE(b.DeleteItem(gid, item_id, &error)) << error;

    std::string remaining_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && g.items.size() == 1) {
            remaining_id = g.items[0].id;
        }
    }
    ASSERT_FALSE(remaining_id.empty());

    std::string guard_error;
    EXPECT_FALSE(b.DeleteGroup(core::kRecycleBinGroupId, gid, &guard_error));
    EXPECT_FALSE(b.MoveItem(gid, remaining_id, core::kRecycleBinGroupId, &guard_error));
    EXPECT_FALSE(b.RenameGroup(core::kRecycleBinGroupId, "NotBin", &guard_error));
    EXPECT_FALSE(b.UpsertItem(core::kRecycleBinGroupId, MakeItemInput("X", "C:\\x.exe"), &guard_error));
    EXPECT_FALSE(b.ReorderGroup(core::kRecycleBinGroupId, 0, &guard_error));
}

TEST(BackendTest, RestoreFromBackupRecoversDataset) {
    const auto legacy = MakeTempDir("legacy_restore");
    const auto base = MakeTempDir("base_restore");

    core::LauncherBackend b1(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b1.Load(&error)) << error;

    const auto gid = b1.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    ASSERT_TRUE(b1.RenameGroup(gid, "MyTools", &error)) << error;
    // Rotation snapshots the pre-save state, so persist once more to make the
    // renamed state available in backups.
    ASSERT_TRUE(b1.SaveData(&error)) << error;

    WriteText(base / "launcher.v2.json", "{ corrupted now");

    core::LauncherBackend b2(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(b2.Load(&error)) << error;
    EXPECT_TRUE(b2.ConsumeLastLoadCorrupted());
    EXPECT_FALSE(b2.ConsumeLastLoadCorrupted());

    const auto backups = b2.ListBackups();
    ASSERT_FALSE(backups.empty());

    ASSERT_TRUE(b2.RestoreFromBackup(backups.front().path, &error)) << error;
    const auto* group = FindGroupById(b2, gid);
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->name, "MyTools");
}

TEST(BackendTest, ComputeDataMd5HexReturnsStableHash) {
    const auto legacy = MakeTempDir("legacy_md5");
    const auto base = MakeTempDir("base_md5");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto hash1 = b.ComputeDataMd5Hex(&error);
    ASSERT_EQ(hash1.size(), 32u) << error;
    const auto hash2 = b.ComputeDataMd5Hex(&error);
    EXPECT_EQ(hash1, hash2);

    for (char ch : hash1) {
        const bool hex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        ASSERT_TRUE(hex) << "non-hex char: " << ch;
    }

    const auto gid = b.AddGroup("Another", &error);
    ASSERT_FALSE(gid.empty());
    const auto hash3 = b.ComputeDataMd5Hex(&error);
    EXPECT_NE(hash1, hash3);
}

TEST(BackendTest, JournalRecordsMutatingOperations) {
    const auto legacy = MakeTempDir("legacy_journal");
    const auto base = MakeTempDir("base_journal");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Procmon", "C:\\Tools\\Procmon.exe"), &error)) << error;

    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && !g.items.empty()) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_TRUE(b.DeleteItem(gid, item_id, &error)) << error;

    std::ifstream in(base / "operations.log");
    ASSERT_TRUE(in.good());
    std::stringstream ss;
    ss << in.rdbuf();
    const auto content = ss.str();
    EXPECT_NE(content.find("add_group"), std::string::npos);
    EXPECT_NE(content.find("add_item"), std::string::npos);
    EXPECT_NE(content.find("delete_item"), std::string::npos);
}

TEST(BackendTest, HiddenGroupsExcludedFromNameConflicts) {
    const auto legacy = MakeTempDir("legacy_hidden_conflict");
    const auto base = MakeTempDir("base_hidden_conflict");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Procmon", "C:\\Tools\\Procmon.exe"), &error));
    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && !g.items.empty()) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_TRUE(b.DeleteItem(gid, item_id, &error)) << error;

    // The hidden recycle bin is named "Recycle Bin"; creating a visible group
    // with the same name must still succeed.
    const auto dup = b.AddGroup(core::kRecycleBinGroupName, &error);
    EXPECT_FALSE(dup.empty()) << error;
}

} // namespace

TEST(BackendTest, LaunchUsesInjectedExecutor) {
    const auto legacy = MakeTempDir("legacy_launch_fake");
    const auto base = MakeTempDir("base_launch_fake");

    FakeLaunchExecutor executor;
    core::LauncherBackend b(base, legacy, &executor, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Procmon", "C:\\Tools\\Procmon.exe"), &error)) << error;

    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && !g.items.empty()) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_FALSE(item_id.empty());

    const auto result = b.Launch(gid, item_id, &error);
    ASSERT_TRUE(result.ok) << error;
    ASSERT_EQ(executor.launched.size(), 1u);
    EXPECT_EQ(std::get<0>(executor.launched[0]), "C:\\Tools\\Procmon.exe");

    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->items[0].launch_count, 1u);
}

TEST(BackendTest, DropImportUsesInjectedResolver) {
    const auto legacy = MakeTempDir("legacy_drop_fake");
    const auto base = MakeTempDir("base_drop_fake");

    FakeShortcutResolver resolver;
    core::LauncherBackend b(base, legacy, nullptr, &resolver);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;

    const auto created = b.CreateItemsFromDroppedPaths(gid, {"C:\\drop\\app.lnk"}, &error);
    ASSERT_EQ(created, 1u) << error;

    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 1u);
    // 显示名取快捷方式文件名（去 .lnk 后缀），而非解析出的 exe 名。
    EXPECT_EQ(group->items[0].name, "app");
    EXPECT_EQ(group->items[0].target_path, "C:\\resolved\\target.exe");
    EXPECT_EQ(group->items[0].arguments, "/resolved-arg");
}

TEST(BackendTest, DropImportShortcutNameKeepsUtf8AndExeDropsStripExt) {
    const auto legacy = MakeTempDir("legacy_drop_utf8");
    const auto base = MakeTempDir("base_drop_utf8");

    FakeShortcutResolver resolver;
    core::LauncherBackend b(base, legacy, nullptr, &resolver);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;

    ASSERT_EQ(b.CreateItemsFromDroppedPaths(gid, {"C:\\drop\\\xE8\x85\xBE\xE8\xAE\xAF\xE4\xBC\x9A\xE8\xAE\xAE.lnk"}, &error), 1u) << error;
    ASSERT_EQ(b.CreateItemsFromDroppedPaths(gid, {"C:\\drop\\Everything.exe"}, &error), 1u) << error;

    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 2u);
    // 中文名快捷方式不经 ACP 转换，原样保留 UTF-8 字节。
    const std::string utf8_name = reinterpret_cast<const char*>("\xE8\x85\xBE\xE8\xAE\xAF\xE4\xBC\x9A\xE8\xAE\xAE");
    EXPECT_EQ(group->items[0].name, utf8_name);
    EXPECT_EQ(group->items[1].name, "Everything");
}

TEST(BackendTest, ImportPonerDataIsIdempotent) {
    const auto legacy = MakeTempDir("legacy_poner_import");
    const auto base = MakeTempDir("base_poner_import");

    WriteText(legacy / "Data.json", R"({
        "Common": [
            {"Name": "Everything", "TargetPath": "C:\\Tools\\Everything.exe", "IconLocation": "C:\\Tools\\Everything.exe", "Arguments": "", "Count": 5},
            {"Name": "----tools----", "TargetPath": "", "IconLocation": "", "Arguments": "", "Count": 0}
        ]
    })");

    FakeLaunchExecutor executor;
    core::LauncherBackend b(base, legacy, &executor, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto first = b.ImportPonerData(legacy / "Data.json", &error);
    ASSERT_GT(first, 0u) << error;
    const auto second = b.ImportPonerData(legacy / "Data.json", &error);
    ASSERT_GT(second, 0u) << error;

    const auto* group = FindGroupById(b, [&] {
        for (const auto& g : b.Data().groups) {
            if (g.name == "Common") return g.id;
        }
        return std::string();
    }());
    ASSERT_NE(group, nullptr);

    std::size_t app_items = 0;
    std::size_t separators = 0;
    for (const auto& item : group->items) {
        if (item.item_type == "separator") ++separators; else ++app_items;
    }
    EXPECT_EQ(app_items, 1u) << "duplicate import must not append";
    EXPECT_EQ(separators, 1u) << "separator must be deduped by name";
    EXPECT_EQ(group->items[0].launch_count, 5u);
}

TEST(BackendTest, ImportPonerDataUpdatesCountAndAppendsNew) {
    const auto legacy = MakeTempDir("legacy_poner_update");
    const auto base = MakeTempDir("base_poner_update");

    WriteText(legacy / "Data.json", R"({
        "Common": [
            {"Name": "Everything", "TargetPath": "C:\\Tools\\Everything.exe", "IconLocation": "C:\\Tools\\Everything.exe", "Arguments": "", "Count": 5}
        ]
    })");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    ASSERT_GT(b.ImportPonerData(legacy / "Data.json", &error), 0u) << error;

    // Poner 侧继续日用：Count 变化 + 新条目出现，再次导入应合并而非重复。
    WriteText(legacy / "Data.json", R"({
        "Common": [
            {"Name": "Everything", "TargetPath": "C:\\Tools\\Everything.exe", "IconLocation": "C:\\Tools\\Everything.exe", "Arguments": "", "Count": 9},
            {"Name": "Procmon", "TargetPath": "C:\\Tools\\Procmon.exe", "IconLocation": "C:\\Tools\\Procmon.exe", "Arguments": "", "Count": 1}
        ],
        "IDE": [
            {"Name": "VSCode", "TargetPath": "C:\\Tools\\vscode.exe", "IconLocation": "C:\\Tools\\vscode.exe", "Arguments": "", "Count": 3}
        ]
    })");

    const auto merged = b.ImportPonerData(legacy / "Data.json", &error);
    ASSERT_GT(merged, 0u) << error;

    const auto* common = FindGroupById(b, [&] {
        for (const auto& g : b.Data().groups) {
            if (g.name == "Common") return g.id;
        }
        return std::string();
    }());
    ASSERT_NE(common, nullptr);
    ASSERT_EQ(common->items.size(), 2u);
    EXPECT_EQ(common->items[0].launch_count, 9u);
    EXPECT_EQ(common->items[0].name, "Everything");

    const auto* ide = FindGroupById(b, [&] {
        for (const auto& g : b.Data().groups) {
            if (g.name == "IDE") return g.id;
        }
        return std::string();
    }());
    ASSERT_NE(ide, nullptr) << "missing group must be created";
    ASSERT_EQ(ide->items.size(), 1u);
    EXPECT_EQ(ide->items[0].name, "VSCode");

    // 导入前快照：backups/ 至少有一份 rolling 备份。
    std::size_t backups = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(base / "backups", ec)) {
        if (entry.is_regular_file()) ++backups;
    }
    EXPECT_GT(backups, 0u);
}

TEST(BackendTest, LaunchExpandsPlaceholdersAndEnvVars) {
    const auto legacy = MakeTempDir("legacy_placeholder");
    const auto base = MakeTempDir("base_placeholder");

    FakeLaunchExecutor executor;
    core::LauncherBackend b(base, legacy, &executor, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    b.SetAppDir("D:\\Apps\\mlaunch");

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;

    core::ItemInput input;
    input.name = "Tool";
    input.target_path = "%pr%\\tools\\tool.exe";
    input.icon_location = "%pr%\\tools\\tool.exe";
    input.arguments = "--root %cr%data --user %USERNAME%";
    input.working_dir = "%pr%\\data";
    ASSERT_TRUE(b.UpsertItem(gid, input, &error)) << error;

    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && !g.items.empty()) {
            item_id = g.items[0].id;
        }
    }
    ASSERT_FALSE(item_id.empty());

    const auto result = b.Launch(gid, item_id, &error);
    ASSERT_TRUE(result.ok) << error;
    ASSERT_EQ(executor.launched.size(), 1u);
    EXPECT_EQ(std::get<2>(executor.launched[0]), "D:\\Apps\\mlaunch\\data");
    EXPECT_EQ(std::get<0>(executor.launched[0]), "D:\\Apps\\mlaunch\\tools\\tool.exe");
    EXPECT_NE(std::get<1>(executor.launched[0]).find("--root D:\\data"), std::string::npos);
    EXPECT_NE(std::get<1>(executor.launched[0]).find("--user "), std::string::npos);
    // %USERNAME% 应被展开为非空值（不再包含百分号）
    const auto& args = std::get<1>(executor.launched[0]);
    const auto user_pos = args.find("--user ");
    EXPECT_EQ(args.find('%', user_pos), std::string::npos) << args;
}

TEST(BackendTest, ItemEnabledToggleAndLaunchBlocked) {
    const auto legacy = MakeTempDir("legacy_disable");
    const auto base = MakeTempDir("base_disable");

    FakeLaunchExecutor executor;
    core::LauncherBackend b(base, legacy, &executor, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;

    core::ItemInput input;
    input.name = "App";
    input.target_path = "C:\app.exe";
    ASSERT_TRUE(b.UpsertItem(gid, input, &error)) << error;
    std::string item_id;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid && !g.items.empty()) item_id = g.items[0].id;
    }
    ASSERT_FALSE(item_id.empty());

    // 禁用后：Launch 被拦截（fake 执行器零调用），状态持久化。
    ASSERT_TRUE(b.SetItemEnabled(gid, item_id, false, &error)) << error;
    {
        const auto result = b.Launch(gid, item_id, &error);
        EXPECT_FALSE(result.ok);
        EXPECT_EQ(executor.launched.size(), 0u);
    }

    // 重新加载仍在（持久化验证）。
    core::LauncherBackend b2(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(b2.Load(&error)) << error;
    for (const auto& g : b2.Data().groups) {
        for (const auto& i : g.items) {
            if (i.id == item_id) EXPECT_FALSE(i.enabled);
        }
    }

    // 再启用可启动（幂等切换不落盘）。
    ASSERT_TRUE(b.SetItemEnabled(gid, item_id, true, &error)) << error;
    {
        const auto result = b.Launch(gid, item_id, &error);
        EXPECT_TRUE(result.ok) << error;
        EXPECT_EQ(executor.launched.size(), 1u);
    }
}

TEST(BackendTest, SortGroupItemsByLaunchCountDescendingStable) {
    const auto legacy = MakeTempDir("legacy_sortcount");
    const auto base = MakeTempDir("base_sortcount");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;

    // 次数 5/0/5，同数应保持插入顺序（A 在 C 前）。
    const std::pair<const char*, int> seeds[] = {{"A", 5}, {"B", 0}, {"C", 5}};
    for (const auto& [nm, cnt] : seeds) {
        core::ItemInput input;
        input.name = nm;
        input.target_path = "C:\\x.exe";
        ASSERT_TRUE(b.UpsertItem(gid, input, &error)) << error;
        // 手动设置次数：找到该条目引用并累加后统一 SaveData。
        for (auto& g : const_cast<std::vector<core::Group>&>(b.Data().groups)) {
            for (auto& i : g.items) {
                if (i.name == nm) i.launch_count = static_cast<std::uint64_t>(cnt);
            }
        }
    }
    ASSERT_TRUE(b.SortGroupItemsByLaunchCount(gid, &error)) << error;

    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 3u);
    EXPECT_EQ(group->items[0].name, "A"); // 5
    EXPECT_EQ(group->items[1].name, "C"); // 5（稳定：同数保持原序）
    EXPECT_EQ(group->items[2].name, "B"); // 0
}

TEST(BackendTest, BlankAndTitledSeparatorsStayInPlaceAcrossSortingEditingAndReload) {
    const auto base = MakeTempDir("sections");
    const auto legacy = MakeTempDir("sections_legacy");
    FakeLaunchExecutor executor;
    core::LauncherBackend b(base, legacy, &executor, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    const auto gid = b.AddGroup("PCB", &error);
    for (auto name : {"Zulu", "Mike", "Beta", "Alpha"}) {
        ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput(name, name), &error));
    }
    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    core::ItemInput separator;
    separator.item_type = "separator";
    separator.name = u8"----PCB绘制工具----";
    separator.insert_before_id = group->items[2].id;
    ASSERT_TRUE(b.UpsertItem(gid, separator, &error));
    const auto title_id = group->items[2].id;
    EXPECT_EQ(group->items[2].name, separator.name);
    EXPECT_FALSE(b.Launch(gid, title_id, &error).ok);
    EXPECT_TRUE(executor.launched.empty());
    separator.insert_before_id = "missing";
    EXPECT_FALSE(b.UpsertItem(gid, separator, &error));
    ASSERT_EQ(group->items.size(), 5u);
    separator.insert_before_id.clear();
    separator.name.clear();
    ASSERT_TRUE(b.UpsertItem(gid, separator, &error));
    ASSERT_TRUE(b.UpsertItem(gid, separator, &error));
    ASSERT_TRUE(b.SortGroupItemsByName(gid, &error));
    EXPECT_EQ(group->items[0].name, "Mike");
    EXPECT_EQ(group->items[2].id, title_id);
    EXPECT_EQ(group->items[3].name, "Alpha");
    const auto beta = group->items[4].id;
    ASSERT_TRUE(b.Launch(gid, beta, &error).ok) << error;
    ASSERT_TRUE(b.SortGroupItemsByLaunchCount(gid, &error));
    EXPECT_EQ(group->items[2].id, title_id);
    EXPECT_EQ(group->items[3].id, beta);
    separator.id = title_id;
    separator.name = u8"绘图";
    ASSERT_TRUE(b.UpsertItem(gid, separator, &error));
    core::LauncherBackend reopened(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(reopened.Load(&error));
    group = FindGroupById(reopened, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 7u);
    EXPECT_EQ(group->items[2].name, separator.name);
    EXPECT_EQ(group->items[2].item_type, "separator");
    EXPECT_TRUE(group->items[5].name.empty());
    EXPECT_EQ(group->items[6].item_type, "separator");
    core::LauncherBackend fresh(MakeTempDir("sections_merge"), legacy, nullptr, nullptr);
    ASSERT_TRUE(fresh.Load(&error));
    auto plan = fresh.PreviewImport(base / "launcher.v2.json", &error);
    ASSERT_TRUE(plan) << error;
    ASSERT_TRUE(fresh.ApplyImport(*plan, false, &error));
    ASSERT_NE(FindGroupById(fresh, gid), nullptr);
    EXPECT_EQ(FindGroupById(fresh, gid)->items.size(), 7u);
}

TEST(BackendTest, SortGroupItemsByNameIsCaseInsensitiveAndJournaled) {
    const auto legacy = MakeTempDir("legacy_sort");
    const auto base = MakeTempDir("base_sort");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    const char* names[] = {"banana", "Apple", "cherry", "apricot"};
    for (const auto* name : names) {
        ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput(name, "C:\\x.exe"), &error)) << error;
    }

    EXPECT_TRUE(b.SortGroupItemsByName(gid, &error)) << error;

    // 回收站不允许排序。
    std::string bin_error;
    EXPECT_FALSE(b.SortGroupItemsByName(core::kRecycleBinGroupId, &bin_error));

    const core::Group* group = nullptr;
    for (const auto& g : b.Data().groups) {
        if (g.id == gid) group = &g;
    }
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 4u);
    EXPECT_EQ(group->items[0].name, "Apple");
    EXPECT_EQ(group->items[1].name, "apricot");
    EXPECT_EQ(group->items[2].name, "banana");
    EXPECT_EQ(group->items[3].name, "cherry");

    // journal 记录 sort_group 动作。
    std::ifstream journal(base / "operations.log");
    std::string content((std::istreambuf_iterator<char>(journal)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("sort_group"), std::string::npos);
}

TEST(BackendTest, ExportDataWritesStandaloneSnapshot) {
    const auto legacy = MakeTempDir("legacy_export");
    const auto base = MakeTempDir("base_export");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    const auto gid = b.AddGroup("Exported", &error);
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Tool", "C:\\tool.exe"), &error)) << error;

    const auto export_dir = MakeTempDir("export_out");
    const auto target = export_dir / L"sub" / L"export.json";
    EXPECT_TRUE(b.ExportData(target, &error)) << error;

    // 导出文件可被全新 backend 完整读回。
    const auto import_base = MakeTempDir("base_export_roundtrip");
    WriteText(import_base / "launcher.v2.json", [&] {
        std::ifstream in(target, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }());
    core::LauncherBackend b2(import_base, import_base / "nope", nullptr, nullptr);
    std::string error2;
    ASSERT_TRUE(b2.Load(&error2)) << error2;
    bool found = false;
    for (const auto& g : b2.Data().groups) {
        for (const auto& i : g.items) {
            if (g.name == "Exported" && i.name == "Tool") found = true;
        }
    }
    EXPECT_TRUE(found);

    // 空路径拒绝导出。
    std::string empty_error;
    EXPECT_FALSE(b.ExportData(std::filesystem::path(), &empty_error));
}

TEST(BackendTest, LaunchTrayIsIndependentOfCloseAndResidentIcon) {
    const auto legacy = MakeTempDir("launch_tray_legacy");
    const auto base = MakeTempDir("launch_tray_settings");
    std::string error;
    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(b.Load(&error)) << error;
    auto next = b.CurrentSettings();
    EXPECT_TRUE(next.execute_hide);
    EXPECT_FALSE(next.execute_to_tray);
    next.execute_to_tray = true;
    next.tray_icon = false;
    ASSERT_TRUE(b.UpdateSettings(next, &error)) << error;
    core::LauncherBackend reopened(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(reopened.Load(&error)) << error;
    EXPECT_TRUE(reopened.CurrentSettings().execute_hide);
    EXPECT_TRUE(reopened.CurrentSettings().execute_to_tray);
    EXPECT_FALSE(reopened.CurrentSettings().close_minimize);
    EXPECT_FALSE(reopened.CurrentSettings().tray_icon);
}

TEST(BackendTest, UpdateSettingsPersistsAndClamps) {
    const auto legacy = MakeTempDir("legacy_settings");
    const auto base = MakeTempDir("base_settings");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    core::Settings next = b.CurrentSettings();
    next.hotkey = "  Ctrl+Alt+Space ";
    next.execute_hide = false;
    next.group_panel_width = 9999.0;   // 应钳到 600
    next.main_window_width = 1200.0;
    next.main_window_height = 800.0;
    EXPECT_TRUE(b.UpdateSettings(next, &error)) << error;

    EXPECT_EQ(b.CurrentSettings().hotkey, "Ctrl+Alt+Space");
    EXPECT_FALSE(b.CurrentSettings().execute_hide);
    EXPECT_DOUBLE_EQ(b.CurrentSettings().group_panel_width, 600.0);

    // 新实例重新加载后设置仍在（持久化验证）。
    core::LauncherBackend b2(base, legacy, nullptr, nullptr);
    std::string error2;
    ASSERT_TRUE(b2.Load(&error2)) << error2;
    EXPECT_EQ(b2.CurrentSettings().hotkey, "Ctrl+Alt+Space");
    EXPECT_FALSE(b2.CurrentSettings().execute_hide);
    EXPECT_DOUBLE_EQ(b2.CurrentSettings().main_window_width, 1200.0);
}

TEST(BackendTest, CompactWidthsPersistAndClampAtTheSameLimits) {
    const auto legacy = MakeTempDir("compact_legacy");
    const auto base = MakeTempDir("compact_settings");
    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    auto next = b.CurrentSettings();
    next.main_window_width = 236;
    next.group_panel_width = 64;
    ASSERT_TRUE(b.UpdateSettings(next, &error)) << error;
    core::LauncherBackend restored(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(restored.Load(&error)) << error;
    EXPECT_EQ(236, restored.CurrentSettings().main_window_width);
    EXPECT_EQ(64, restored.CurrentSettings().group_panel_width);
    next.main_window_width = 1;
    next.group_panel_width = 1;
    ASSERT_TRUE(restored.UpdateSettings(next, &error)) << error;
    EXPECT_EQ(220, restored.CurrentSettings().main_window_width);
    EXPECT_EQ(56, restored.CurrentSettings().group_panel_width);
}

TEST(BackendTest, SettingsLockedAndAutoHidePersist) {
    const auto legacy = MakeTempDir("legacy_lock");
    const auto base = MakeTempDir("base_lock");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    core::Settings next = b.CurrentSettings();
    next.locked = true;
    next.auto_hide = true;
    next.autorun = true;
    ASSERT_TRUE(b.UpdateSettings(next, &error)) << error;

    core::LauncherBackend b2(base, legacy, nullptr, nullptr);
    std::string error2;
    ASSERT_TRUE(b2.Load(&error2)) << error2;
    EXPECT_TRUE(b2.CurrentSettings().locked);
    EXPECT_TRUE(b2.CurrentSettings().auto_hide);
    EXPECT_TRUE(b2.CurrentSettings().autorun);
}

TEST(BackendTest, ConcurrentWindowsCannotOverwriteNewerSettingsOrItems) {
    const auto base = MakeTempDir("instance_stale");
    core::LauncherBackend first(base, base, nullptr, nullptr), other(base, base, nullptr, nullptr);
    ASSERT_TRUE(first.Load());
    auto settings = first.CurrentSettings();
    settings.single_instance = false;
    ASSERT_TRUE(first.UpdateSettings(settings));
    ASSERT_TRUE(other.Load());
    settings.single_instance = true;
    ASSERT_TRUE(first.UpdateSettings(settings));
    auto stale = other.CurrentSettings();
    stale.window_title = "stale";
    EXPECT_FALSE(other.UpdateSettings(stale));
    EXPECT_NE(other.CurrentSettings().window_title, "stale");
    EXPECT_TRUE(core::LauncherBackend::SingleInstanceEnabled(base));
    const auto id = other.AddGroup("keep");
    ASSERT_FALSE(id.empty());
    EXPECT_TRUE(first.AddGroup("stale").empty());
    ASSERT_TRUE(first.Load());
    ASSERT_NE(FindGroupById(first, id), nullptr);
    EXPECT_TRUE(first.RenameGroup(id, "current"));
}

TEST(BackendTest, SingleInstanceProbeDefaultsToSafeAndNeverMigrates) {
    const auto base = MakeTempDir("instance_probe");
    const auto path = base / "nassistant.settings.json";
    EXPECT_TRUE(core::LauncherBackend::SingleInstanceEnabled(base));
    EXPECT_TRUE(std::filesystem::is_empty(base));
    for (const auto* json : {"{}", "{", "[]", R"({"singleInstance":"false"})", R"({"singleInstance":0})"}) {
        WriteText(path, json);
        EXPECT_TRUE(core::LauncherBackend::SingleInstanceEnabled(base));
    }
    EXPECT_FALSE(std::filesystem::exists(base / "launcher.v2.json"));
    core::LauncherBackend backend(base, base, nullptr, nullptr);
    ASSERT_TRUE(backend.Load());
    auto settings = backend.CurrentSettings();
    EXPECT_TRUE(settings.single_instance);
    settings.single_instance = false;
    ASSERT_TRUE(backend.UpdateSettings(settings));
    EXPECT_FALSE(core::LauncherBackend::SingleInstanceEnabled(base));
    ASSERT_TRUE(backend.Load());
    EXPECT_FALSE(backend.CurrentSettings().single_instance);
    settings.single_instance = true;
    ASSERT_TRUE(backend.UpdateSettings(settings));
    EXPECT_TRUE(core::LauncherBackend::SingleInstanceEnabled(base));
}

TEST(BackendTest, NewBehaviorSettingsPersistAndClamp) {
    const auto legacy = MakeTempDir("legacy_newsettings");
    const auto base = MakeTempDir("base_newsettings");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    core::Settings next = b.CurrentSettings();
    EXPECT_FALSE(next.close_minimize);
    next.start_hidden = true;
    next.close_minimize = true;
    next.double_click_launch = true;
    next.tray_icon = false;
    next.follow_cursor = true;
    next.backup_rolling_count = 99;  // 钳到 20
    next.backup_daily_days = 1;      // 钳到 3
    ASSERT_TRUE(b.UpdateSettings(next, &error)) << error;

    EXPECT_TRUE(b.CurrentSettings().start_hidden);
    EXPECT_TRUE(b.CurrentSettings().close_minimize);
    EXPECT_TRUE(b.CurrentSettings().double_click_launch);
    EXPECT_EQ(b.CurrentSettings().backup_rolling_count, 20);
    EXPECT_EQ(b.CurrentSettings().backup_daily_days, 3);

    core::LauncherBackend b2(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(b2.Load(&error)) << error;
    EXPECT_TRUE(b2.CurrentSettings().start_hidden);
    EXPECT_TRUE(b2.CurrentSettings().close_minimize);
    EXPECT_TRUE(b2.CurrentSettings().double_click_launch);
    EXPECT_FALSE(b2.CurrentSettings().tray_icon);
    EXPECT_TRUE(b2.CurrentSettings().follow_cursor);
    EXPECT_EQ(b2.CurrentSettings().backup_rolling_count, 20);
    EXPECT_EQ(b2.CurrentSettings().backup_daily_days, 3);
}

TEST(BackendTest, BackupRetentionFollowsSettings) {
    const auto legacy = MakeTempDir("legacy_retention");
    const auto base = MakeTempDir("base_retention");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;

    // Include old rolling snapshots without a sequence suffix.
    std::error_code ec;
    std::filesystem::create_directories(base / "backups", ec);
    for (int i = 1; i <= 5; ++i) {
        char stamp[32];
        snprintf(stamp, sizeof(stamp), "2026010%d-000000", i);
        WriteText(base / "backups" / ("launcher.v2." + std::string(stamp) + ".json"), "{}");
    }

    core::Settings next = b.CurrentSettings();
    next.backup_rolling_count = 2;
    ASSERT_TRUE(b.UpdateSettings(next, &error)) << error;

    // UpdateSettings 不动数据文件；触发一次数据保存让轮转+裁剪跑起来。
    const auto gid = b.AddGroup("G", &error);
    ASSERT_FALSE(gid.empty()) << error;

    EXPECT_EQ(CountBackups(base, "rolling"), 2u);
}

TEST(BackendTest, ConvertItemPathsRoundTripAndIdempotent) {
    const auto legacy = MakeTempDir("legacy_convert");
    const auto base = MakeTempDir("base_convert");

    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    b.SetAppDir("D:\\Apps\\mlaunch");

    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;

    struct Case {
        const char* name;
        std::string target;
        std::string expected_relative;
    };
    const Case cases[] = {
        {"in-app-dir", "D:\\Apps\\mlaunch\\tools\\tool.exe", "%rp%\\tools\\tool.exe"},
        {"app-dir-root", "D:\\Apps\\mlaunch\\portable.exe", "%rp%\\portable.exe"},
        {"same-drive", "D:\\Utils\\helper.exe", "%cr%Utils\\helper.exe"},
        {"other-drive", "C:\\Windows\\notepad.exe", "C:\\Windows\\notepad.exe"}, // 不同盘不动
        {"already-relative", "%pr%\\x.exe", "%pr%\\x.exe"},                     // 幂等
    };
    for (const auto& c : cases) {
        core::ItemInput input;
        input.name = c.name;
        input.target_path = c.target;
        // 工作目录与目标路径一并转换：仅 in-app-dir 携带，验证纳入而不影响计数。
        if (std::string(c.name) == "in-app-dir") {
            input.working_dir = "D:\\Apps\\mlaunch\\work";
        }
        ASSERT_TRUE(b.UpsertItem(gid, input, &error)) << c.name << ": " << error;
    }

    // 绝对 → 相对：三个条目变化（不同盘/已是相对的不动）。
    EXPECT_EQ(b.ConvertItemPaths(true, &error), 3) << error;
    const auto* tools = FindGroupById(b, gid);
    ASSERT_NE(tools, nullptr);
    for (const auto& i : tools->items) {
        for (const auto& c : cases) {
            if (i.name == c.name) {
                EXPECT_EQ(i.target_path, c.expected_relative) << c.name;
            }
        }
        if (i.name == "in-app-dir") {
            EXPECT_EQ(i.working_dir, "%rp%\\work") << i.name;
        }
    }

    // 再跑一遍仍是 0（幂等）。
    EXPECT_EQ(b.ConvertItemPaths(true, &error), 0) << error;

    // 相对 → 绝对：四个条目回到绝对形式（含 already-relative 也展开回来）。
    EXPECT_EQ(b.ConvertItemPaths(false, &error), 4) << error;
    const auto* tools_abs = FindGroupById(b, gid);
    ASSERT_NE(tools_abs, nullptr);
    for (const auto& i : tools_abs->items) {
        if (i.name == "in-app-dir") EXPECT_EQ(i.target_path, "D:\\Apps\\mlaunch\\tools\\tool.exe");
        if (i.name == "app-dir-root") EXPECT_EQ(i.target_path, "D:\\Apps\\mlaunch\\portable.exe");
        if (i.name == "same-drive") EXPECT_EQ(i.target_path, "D:\\Utils\\helper.exe");
        if (i.name == "other-drive") EXPECT_EQ(i.target_path, "C:\\Windows\\notepad.exe");
        if (i.name == "already-relative") EXPECT_EQ(i.target_path, "D:\\Apps\\mlaunch\\x.exe");
    }

    // icon_location 同样参与转换（前四个条目转回相对 + IconCase 新增 = 5）。
    core::ItemInput icon_item;
    icon_item.name = "IconCase";
    icon_item.target_path = "D:\\Apps\\mlaunch\\app.exe";
    icon_item.icon_location = "D:\\Apps\\mlaunch\\icons\\app.ico";
    ASSERT_TRUE(b.UpsertItem(gid, icon_item, &error)) << error;
    EXPECT_EQ(b.ConvertItemPaths(true, &error), 5) << error;
    const auto* tools_icon = FindGroupById(b, gid);
    ASSERT_NE(tools_icon, nullptr);
    for (const auto& i : tools_icon->items) {
        if (i.name == "IconCase") {
            EXPECT_EQ(i.target_path, "%rp%\\app.exe");
            EXPECT_EQ(i.icon_location, "%rp%\\icons\\app.ico");
        }
    }
}


TEST(BackendTest, PathPreviewReportsEveryChangedFieldWithoutMutation) {
    const auto legacy = MakeTempDir("legacy_path_preview");
    const auto base = MakeTempDir("base_path_preview");
    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    b.SetAppDir("D:\\Apps\\mlaunch");
    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;

    auto item = MakeItemInput("Preview", "D:\\Apps\\mlaunch\\tool.exe");
    item.icon_location = "D:\\Apps\\mlaunch\\icons.dll,-3";
    item.working_dir = "D:\\Data";
    item.arguments = "--file D:\\Apps\\mlaunch\\data.txt";
    item.alias = "preview-alias";
    ASSERT_TRUE(b.UpsertItem(gid, item, &error)) << error;
    const auto data_path = base / "launcher.v2.json";
    const auto read_data = [&]() {
        std::ifstream in(data_path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    const auto before_disk = read_data();
    const auto before_backups = b.ListBackups().size();
    const auto preview = b.PreviewItemPaths(true, &error);
    ASSERT_TRUE(preview.has_value()) << error;
    EXPECT_EQ(preview->items, 1u);
    EXPECT_EQ(preview->app_paths, 2u);
    EXPECT_EQ(preview->drive_paths, 1u);
    ASSERT_EQ(preview->changes.size(), 3u);
    const auto has_change = [&](const std::string& before, const std::string& after) {
        std::size_t matches = 0;
        for (const auto& change : preview->changes)
            if (change.before == before && change.after == after) ++matches;
        return matches;
    };
    EXPECT_EQ(has_change(item.target_path, "%rp%\\tool.exe"), 1u);
    EXPECT_EQ(has_change(item.icon_location, "%rp%\\icons.dll,-3"), 1u);
    EXPECT_EQ(has_change(item.working_dir, "%cr%Data"), 1u);
    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 1u);
    EXPECT_EQ(group->items[0].target_path, item.target_path);
    EXPECT_EQ(group->items[0].icon_location, item.icon_location);
    EXPECT_EQ(group->items[0].working_dir, item.working_dir);
    EXPECT_EQ(group->items[0].arguments, item.arguments);
    EXPECT_EQ(group->items[0].alias, item.alias);
    EXPECT_EQ(read_data(), before_disk);
    EXPECT_EQ(b.ListBackups().size(), before_backups);
    EXPECT_EQ(b.ConvertItemPaths(true, &error), 1) << error;
    group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->items[0].arguments, item.arguments);
    EXPECT_EQ(group->items[0].alias, item.alias);
}

TEST(BackendTest, AutoRelativePathsPersistAndApplyToAddedEditedAndDroppedItems) {
    const auto legacy = MakeTempDir("legacy_auto_relative");
    const auto base = MakeTempDir("base_auto_relative");
    FakeShortcutResolver resolver;
    core::LauncherBackend b(base, legacy, nullptr, &resolver);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    b.SetAppDir("C:\\resolved");
    EXPECT_FALSE(b.CurrentSettings().auto_relative_paths);
    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    auto original = MakeItemInput("Original", "C:\\resolved\\original.exe");
    original.alias = "old-alias";
    ASSERT_TRUE(b.UpsertItem(gid, original, &error)) << error;
    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 1u);
    const auto id = group->items[0].id;
    EXPECT_EQ(group->items[0].target_path, original.target_path);
    EXPECT_EQ(group->items[0].alias, original.alias);

    auto settings = b.CurrentSettings();
    settings.auto_relative_paths = true;
    ASSERT_TRUE(b.UpdateSettings(settings, &error)) << error;
    core::LauncherBackend reopened(base, legacy, nullptr, &resolver);
    ASSERT_TRUE(reopened.Load(&error)) << error;
    reopened.SetAppDir("C:\\resolved");
    EXPECT_TRUE(reopened.CurrentSettings().auto_relative_paths);
    group = FindGroupById(reopened, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 1u);
    EXPECT_EQ(group->items[0].target_path, original.target_path); // enabling is not a bulk conversion
    EXPECT_EQ(group->items[0].alias, "old-alias");

    original.id = id;
    original.target_path = "C:\\resolved\\edited.exe";
    original.icon_location = "C:\\resolved\\icons.dll,2";
    original.working_dir = "C:\\Data";
    original.arguments = "--file C:\\resolved\\arg.txt";
    original.alias = "edited-alias";
    ASSERT_TRUE(reopened.UpsertItem(gid, original, &error)) << error;
    auto added = MakeItemInput("Added", "C:\\resolved\\added.exe");
    added.alias = "new-alias";
    ASSERT_TRUE(reopened.UpsertItem(gid, added, &error)) << error;
    ASSERT_EQ(reopened.CreateItemsFromDroppedPaths(gid, {"C:\\drop\\app.lnk"}, &error), 1u) << error;
    group = FindGroupById(reopened, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 3u);
    EXPECT_EQ(group->items[0].target_path, "%rp%\\edited.exe");
    EXPECT_EQ(group->items[0].icon_location, "%rp%\\icons.dll,2");
    EXPECT_EQ(group->items[0].working_dir, "%cr%Data");
    EXPECT_EQ(group->items[0].arguments, original.arguments);
    EXPECT_EQ(group->items[0].alias, "edited-alias");
    EXPECT_EQ(group->items[1].target_path, "%rp%\\added.exe");
    EXPECT_EQ(group->items[1].alias, "new-alias");
    EXPECT_EQ(group->items[2].target_path, "%rp%\\target.exe");
    EXPECT_EQ(group->items[2].arguments, "/resolved-arg");
    core::LauncherBackend again(base, legacy, nullptr, &resolver);
    ASSERT_TRUE(again.Load(&error)) << error;
    group = FindGroupById(again, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 3u);
    EXPECT_EQ(group->items[0].alias, "edited-alias");
    EXPECT_EQ(group->items[1].alias, "new-alias");
    settings = again.CurrentSettings();
    settings.auto_relative_paths = false;
    ASSERT_TRUE(again.UpdateSettings(settings, &error)) << error;
    core::LauncherBackend disabled(base, legacy, nullptr, &resolver);
    ASSERT_TRUE(disabled.Load(&error)) << error;
    disabled.SetAppDir("C:\\resolved");
    EXPECT_FALSE(disabled.CurrentSettings().auto_relative_paths);
    ASSERT_TRUE(disabled.UpsertItem(gid, MakeItemInput("Disabled", "C:\\resolved\\off.exe"), &error)) << error;
    group = FindGroupById(disabled, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 4u);
    EXPECT_EQ(group->items[3].target_path, "C:\\resolved\\off.exe");
}

TEST(BackendTest, PathConversionRespectsBoundariesVariablesAndParentSegments) {
    const auto legacy = MakeTempDir("legacy_path_boundaries");
    const auto base = MakeTempDir("base_path_boundaries");
    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    b.SetAppDir("D:\\Apps\\mlaunch");
    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    struct Case { const char* name; const char* path; const char* expected; };
    const Case cases[] = {
        {"app", "D:\\Apps\\mlaunch\\tool.exe", "%rp%\\tool.exe"},
        {"prefix", "D:\\Apps\\mlaunch2\\tool.exe", "%cr%Apps\\mlaunch2\\tool.exe"},
        {"drive-root", "D:\\foo.exe", "%cr%foo.exe"},
        {"other-drive", "C:\\Apps\\mlaunch\\tool.exe", "C:\\Apps\\mlaunch\\tool.exe"},
        {"variable", "%USERPROFILE%\\tool.exe", "%USERPROFILE%\\tool.exe"},
        {"embedded-variable", "D:\\Apps\\mlaunch\\%USERNAME%\\tool.exe", "D:\\Apps\\mlaunch\\%USERNAME%\\tool.exe"},
        {"parent", "D:\\Apps\\mlaunch\\..\\tool.exe", "D:\\Apps\\mlaunch\\..\\tool.exe"},
        {"old-placeholder", "%pr%\\tool.exe", "%pr%\\tool.exe"},
    };
    for (const auto& c : cases) {
        auto item = MakeItemInput(c.name, c.path);
        item.icon_location.clear();
        ASSERT_TRUE(b.UpsertItem(gid, item, &error)) << c.name << ": " << error;
    }
    EXPECT_EQ(b.ConvertItemPaths(true, &error), 3) << error;
    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), sizeof(cases) / sizeof(cases[0]));
    for (std::size_t i = 0; i < group->items.size(); ++i)
        EXPECT_EQ(group->items[i].target_path, cases[i].expected) << cases[i].name;
    EXPECT_EQ(b.ConvertItemPaths(true, &error), 0) << error;
}

TEST(BackendTest, BulkConversionFailsWithoutWritableBackupDirectory) {
    const auto legacy = MakeTempDir("legacy_convert_backup_failure");
    const auto base = MakeTempDir("base_convert_backup_failure");
    core::LauncherBackend b(base, legacy, nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    b.SetAppDir("D:\\Apps\\mlaunch");
    const auto gid = b.AddGroup("Tools", &error);
    ASSERT_FALSE(gid.empty()) << error;
    ASSERT_TRUE(b.UpsertItem(gid, MakeItemInput("Tool", "D:\\Apps\\mlaunch\\tool.exe"), &error)) << error;
    // A regular file at the backup-directory path makes directory creation fail,
    // including when the tests run with elevated privileges.
    std::error_code ec;
    std::filesystem::remove_all(base / "backups", ec);
    ASSERT_FALSE(ec) << ec.message();
    WriteText(base / "backups", "block directory creation");
    ASSERT_TRUE(std::filesystem::is_regular_file(base / "backups"));
    error.clear();
    EXPECT_LT(b.ConvertItemPaths(true, &error), 0);
    EXPECT_FALSE(error.empty());
    const auto* group = FindGroupById(b, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 1u);
    EXPECT_EQ(group->items[0].target_path, "D:\\Apps\\mlaunch\\tool.exe");
    core::LauncherBackend reopened(base, legacy, nullptr, nullptr);
    ASSERT_TRUE(reopened.Load(&error)) << error;
    group = FindGroupById(reopened, gid);
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 1u);
    EXPECT_EQ(group->items[0].target_path, "D:\\Apps\\mlaunch\\tool.exe");
}

TEST(BackendTest, RelativePreviewCannotApplyAfterEditsAndRollsBackFailedWrites) {
    const auto base = MakeTempDir("preview_rollback");
    core::LauncherBackend b(base, base / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    b.SetAppDir("D:\\");
    auto id = b.Data().groups[0].id;
    ASSERT_TRUE(b.UpsertItem(id, MakeItemInput("First", "D:/First.exe"), &error));
    auto preview = b.PreviewItemPaths(true, &error);
    ASSERT_TRUE(preview);
    ASSERT_FALSE(preview->changes.empty());
    EXPECT_EQ(preview->changes[0].after, "%rp%\\First.exe");
    ASSERT_TRUE(b.UpsertItem(id, MakeItemInput("Second", "D:\\other.exe"), &error));
    EXPECT_EQ(b.ConvertItemPaths(true, &error, &*preview), -1);
    ASSERT_TRUE(std::filesystem::create_directory(base / "launcher.v2.json.tmp"));
    EXPECT_EQ(b.ConvertItemPaths(true, &error), -1);
    EXPECT_EQ(b.Data().groups[0].items[0].target_path, "D:/First.exe");
    EXPECT_EQ(b.Data().groups[0].items[1].target_path, "D:\\other.exe");
}

TEST(BackendTest, LegacyLockAndIndependentAppearanceSettings) {
    const auto base = MakeTempDir("appearance");
    WriteText(base / "nassistant.settings.json", R"({"locked":true,"iconSize":900,"listDensity":-1})");
    core::LauncherBackend backend(base, base / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    auto s = backend.CurrentSettings();
    EXPECT_TRUE(s.locked && s.lock_position && s.lock_size && s.lock_order);
    EXPECT_EQ(s.icon_size, 20);
    EXPECT_EQ(s.list_density, 0);
    s.lock_position = false;
    s.icon_size = 32;
    s.list_density = 2;
    ASSERT_TRUE(backend.UpdateSettings(s, &error)) << error;
    core::LauncherBackend reopened(base, base / "legacy", nullptr, nullptr);
    ASSERT_TRUE(reopened.Load(&error)) << error;
    const auto& saved = reopened.CurrentSettings();
    EXPECT_FALSE(saved.locked);
    EXPECT_FALSE(saved.lock_position);
    EXPECT_TRUE(saved.lock_size && saved.lock_order);
    EXPECT_EQ(saved.icon_size, 32);
    EXPECT_EQ(saved.list_density, 2);
}

TEST(BackendTest, InteractionSettingsUseSafeDefaultsAndRoundTrip) {
    const auto base = MakeTempDir("interaction");
    WriteText(base / "nassistant.settings.json",
        R"({"hoverDelayMs":1,"fontSize":80,"opacityPercent":0,"theme":9,"searchEngine":-1})");
    core::LauncherBackend b(base, base / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(b.Load(&error)) << error;
    auto s = b.CurrentSettings();
    EXPECT_FALSE(s.command_mode || s.groups_on_right || s.snap_edges);
    EXPECT_EQ(s.hover_delay_ms, 0);
    EXPECT_EQ(s.font_size, 14);
    EXPECT_EQ(s.opacity_percent, 100);
    EXPECT_EQ(s.theme, 0);
    EXPECT_EQ(s.search_engine, 0);
    s.groups_on_right = s.snap_edges = s.command_mode = true;
    s.font_size = 16;
    s.opacity_percent = 90;
    s.hover_delay_ms = 350;
    s.theme = 2;
    s.search_engine = 1;
    ASSERT_TRUE(b.UpdateSettings(s, &error)) << error;
    core::LauncherBackend reopened(base, base / "legacy", nullptr, nullptr);
    ASSERT_TRUE(reopened.Load(&error)) << error;
    const auto& saved = reopened.CurrentSettings();
    EXPECT_TRUE(saved.command_mode && saved.groups_on_right && saved.snap_edges);
    EXPECT_EQ(saved.hover_delay_ms, 350);
    EXPECT_EQ(saved.font_size, 16);
    EXPECT_EQ(saved.opacity_percent, 90);
    EXPECT_EQ(saved.theme, 2);
    EXPECT_EQ(saved.search_engine, 1);
}

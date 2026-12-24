#include "launcher_core.h"
#include <gtest/gtest.h>
#include <chrono>
#include <fstream>

namespace {
class ImportTest : public ::testing::Test {
protected:
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("mlaunch_import_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::path base = root / "base";
    std::filesystem::path input = root / "input.json";
    void SetUp() override { std::filesystem::create_directories(base); }
    void TearDown() override { std::error_code ec; std::filesystem::remove_all(root, ec); }
    void Write(const std::string& content) { std::ofstream out(input, std::ios::binary); out << content; }
};

TEST_F(ImportTest, FirstRunFindsDataNextToExecutableWithoutOverwritingLocalData) {
    auto app = root / "program";
    std::filesystem::create_directories(app);
    input = app / "Data.json";
    Write(R"({"Tools":[{"Name":"Editor","TargetPath":"%rp%\\edit.exe"}]})");
    std::ofstream(app / "Poner.cfg") << "[Config]\nExecuteHide=0\nCurrentTab=Tools\n";
    core::LauncherBackend backend(base, root / "working", nullptr, nullptr);
    backend.SetAppDir(app);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    ASSERT_EQ(backend.Data().groups.size(), 1u);
    EXPECT_EQ(backend.Data().groups.front().name, "Tools");
    EXPECT_FALSE(backend.CurrentSettings().execute_hide);
    EXPECT_EQ(backend.CurrentSettings().current_group, "Tools");
    Write(R"({"Changed":[]})");
    std::ofstream(app / "Poner.cfg") << "ExecuteHide=1\n";
    core::LauncherBackend reopen(base, root / "working", nullptr, nullptr);
    reopen.SetAppDir(app);
    ASSERT_TRUE(reopen.Load(&error)) << error;
    EXPECT_EQ(reopen.Data().groups.front().name, "Tools");
    EXPECT_FALSE(reopen.CurrentSettings().execute_hide);
}

TEST_F(ImportTest, PreferLaunchDirectoryWithoutMixingInAnotherInstallSettings) {
    auto app = root / "program";
    std::filesystem::create_directories(app);
    input = app / "Data.json";
    Write(R"({"Other":[]})");
    std::ofstream(app / "Poner.cfg") << "CurrentTab=Other\n";
    input = root / "Data.json";
    Write(R"({"Original":[]})");
    core::LauncherBackend backend(base, root, nullptr, nullptr);
    backend.SetAppDir(app);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    ASSERT_EQ(backend.Data().groups.size(), 1u);
    EXPECT_EQ(backend.Data().groups.front().name, "Original");
    EXPECT_FALSE(backend.CurrentSettings().current_group.has_value());
}

TEST_F(ImportTest, PreviewAndMergeKeepDistinctArgumentsAndLocalValues) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"version":2,"groups":[{"id":"g-import","name":"Imported","items":[
      {"id":"i-one","name":"One","targetPath":"C:\\app.exe","arguments":"-a","alias":"first"},
      {"id":"i-two","name":"Two","targetPath":"C:\\app.exe","arguments":"-b","alias":"second"}]}]})");
    auto plan = backend.PreviewImport(input, &error);
    ASSERT_TRUE(plan) << error;
    EXPECT_EQ(plan->added, 2u); EXPECT_EQ(plan->total, 2u);
    ASSERT_TRUE(backend.ApplyImport(*plan, false, &error)) << error;
    auto again = backend.PreviewImport(input, &error);
    ASSERT_TRUE(again) << error;
    EXPECT_EQ(again->matched, 2u); EXPECT_EQ(again->added, 0u);
    const auto& group = again->incoming.groups[0];
    EXPECT_EQ(group.items[0].alias, "first");
    EXPECT_TRUE(std::filesystem::exists(base / "backups" / "before-import.json"));
}

TEST_F(ImportTest, RejectsInvalidIdsAndFields) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"version":2,"groups":[{"id":"g","name":"x","items":[{"id":"same","name":"a"},{"id":"same","name":"b"}]}]})");
    EXPECT_FALSE(backend.PreviewImport(input, &error));
    Write(R"({"version":2,"groups":[{"id":"g","name":"x","items":[{"id":"a","name":"a","launchCount":-1}]}]})");
    EXPECT_FALSE(backend.PreviewImport(input, &error));
    Write(R"({"version":2,"groups":{}})");
    EXPECT_FALSE(backend.PreviewImport(input, &error));
}

TEST_F(ImportTest, StalePreviewDoesNotApply) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"version":2,"groups":[{"id":"g","name":"Import","items":[]}]})");
    auto plan = backend.PreviewImport(input, &error);
    ASSERT_TRUE(plan) << error;
    ASSERT_FALSE(backend.AddGroup("Added locally", &error).empty()) << error;
    EXPECT_FALSE(backend.ApplyImport(*plan, true, &error));
    bool found = false;
    for (const auto& group : backend.Data().groups) if (group.name == "Added locally") found = true;
    EXPECT_TRUE(found);
}

TEST_F(ImportTest, LegacyUpdatesCountsAndSeparatesArguments) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"Old":[{"Name":"one","TargetPath":"C:\\a.exe","Arguments":"-a","Count":1},{"Name":"two","TargetPath":"C:\\a.exe","Arguments":"-b","Count":2}]})");
    EXPECT_EQ(backend.ImportPonerData(input, &error), 2u) << error;
    Write(R"({"Old":[{"Name":"renamed","TargetPath":"C:\\a.exe","Arguments":"-a","Count":9},{"Name":"two","TargetPath":"C:\\a.exe","Arguments":"-b","Count":2}]})");
    auto plan = backend.PreviewImport(input, &error);
    ASSERT_TRUE(plan) << error;
    EXPECT_TRUE(plan->legacy); EXPECT_EQ(plan->matched, 2u); EXPECT_EQ(plan->added, 0u);
    ASSERT_TRUE(backend.ApplyImport(*plan, false, &error)) << error;
    for (const auto& group : backend.Data().groups) if (group.name == "Old") {
        ASSERT_EQ(group.items.size(), 2u);
        EXPECT_EQ(group.items[0].name, "renamed"); EXPECT_EQ(group.items[0].launch_count, 9u);
        return;
    }
    FAIL() << "missing imported group";
}
TEST_F(ImportTest, ReplacementRequiresBackupAndRetainsAlias) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"version":2,"groups":[{"id":"replacement","name":"Replacement","items":[{"id":"r","name":"App","alias":"shortcut"}]}]})");
    auto plan = backend.PreviewImport(input, &error);
    ASSERT_TRUE(plan) << error;
    const auto backup = base / "backups" / "before-import.json";
    std::filesystem::create_directories(backup);
    { std::ofstream marker(backup / "occupied"); marker << "keep"; }
    EXPECT_FALSE(backend.ApplyImport(*plan, true, &error));
    EXPECT_TRUE(std::filesystem::exists(backup / "occupied"));
    std::filesystem::remove(backup / "occupied");
    std::filesystem::remove(backup);
    ASSERT_TRUE(backend.ApplyImport(*plan, true, &error)) << error;
    ASSERT_EQ(backend.Data().groups.size(), 1u);
    ASSERT_EQ(backend.Data().groups[0].items.size(), 1u);
    EXPECT_EQ(backend.Data().groups[0].items[0].alias, "shortcut");
}


TEST_F(ImportTest, ExportRestoreAndReloadPreserveFieldsAndPortableAliases) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    backend.SetAppDir(L"D:\\Apps");
    core::ItemInput item;
    item.name = "Example"; item.alias = "ex"; item.enabled = false;
    item.target_path = "%rp%\\example.exe"; item.arguments = "--profile A";
    auto group = backend.Data().groups[0].id;
    ASSERT_TRUE(backend.UpsertItem(group, item, &error)) << error;
    const auto exported = root / L"中文备份.json";
    ASSERT_TRUE(backend.ExportData(exported, &error)) << error;
    Write(R"({"Common":[{"Name":"example","TargetPath":"%rr%Apps\\example.exe","Arguments":"--profile A"}]})");
    auto legacy = backend.PreviewImport(input, &error);
    ASSERT_TRUE(legacy) << error;
    EXPECT_EQ(legacy->matched, 1u);
    ASSERT_FALSE(backend.AddGroup("Extra", &error).empty());
    auto plan = backend.PreviewImport(exported, &error);
    ASSERT_TRUE(plan) << error;
    EXPECT_FALSE(plan->legacy);
    ASSERT_TRUE(backend.ApplyImport(*plan, true, &error)) << error;
    core::LauncherBackend reopened(base, root / "legacy", nullptr, nullptr);
    ASSERT_TRUE(reopened.Load(&error)) << error;
    ASSERT_EQ(reopened.Data().groups.size(), 1u);
    ASSERT_EQ(reopened.Data().groups[0].items.size(), 1u);
    const auto& saved = reopened.Data().groups[0].items[0];
    EXPECT_FALSE(saved.enabled);
    EXPECT_EQ(saved.alias, item.alias);
    EXPECT_EQ(saved.arguments, item.arguments);
    EXPECT_EQ(saved.target_path, item.target_path);
}

TEST_F(ImportTest, FailedSaveDoesNotReplaceOriginalOrLeaveNewDataInMemory) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"Added":[{"Name":"item","TargetPath":"D:\\demo.exe"}]})");
    auto plan = backend.PreviewImport(input, &error);
    ASSERT_TRUE(plan) << error;
    ASSERT_TRUE(std::filesystem::create_directory(base / "launcher.v2.json.tmp"));
    EXPECT_FALSE(backend.ApplyImport(*plan, true, &error));
    EXPECT_EQ(backend.Data().groups[0].name, "Common");
    core::LauncherBackend reopened(base, root / "legacy", nullptr, nullptr);
    ASSERT_TRUE(reopened.Load(&error)) << error;
    EXPECT_EQ(reopened.Data().groups[0].name, "Common");
    const auto target = root / "existing-directory";
    ASSERT_TRUE(std::filesystem::create_directory(target));
    EXPECT_FALSE(backend.ExportData(target, &error));
    EXPECT_TRUE(std::filesystem::is_directory(target));
}

TEST_F(ImportTest, JsonBackupsWithUnicodeBomKeepLegacyBlankRows) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    input = root / "text.rdj";
    const std::wstring json = LR"({"开发":[{"Name":""},{"Name":"----PCB绘制工具----"},{"Name":""}]})";
    for (bool little : {true, false}) {
        std::string bytes = little ? "\xff\xfe" : "\xfe\xff";
        for (wchar_t c : json) {
            bytes += static_cast<char>(little ? c & 255 : c >> 8);
            bytes += static_cast<char>(little ? c >> 8 : c & 255);
        }
        Write(bytes);
        auto plan = backend.PreviewImport(input, &error);
        ASSERT_TRUE(plan) << error;
        EXPECT_EQ(plan->added, little ? 3u : 0u);
        EXPECT_EQ(plan->matched, little ? 0u : 3u);
        ASSERT_EQ(plan->incoming.groups[0].items.size(), 3u);
        EXPECT_EQ(plan->incoming.groups[0].items[1].name, u8"----PCB绘制工具----");
        ASSERT_TRUE(backend.ApplyImport(*plan, false, &error)) << error;
    }
}

TEST_F(ImportTest, SameTargetShortcutsAndRepeatedHeadersSurviveLegacyMergeAndReimport) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"Common":[{"Name":"----Tools----"},{"Name":"A","TargetPath":"C:\\app.exe","Count":7},
                         {"Name":"----Tools----"},{"Name":"B","TargetPath":"C:\\app.exe","Count":2}]})");
    for (int pass = 0; pass < 2; ++pass) {
        auto plan = backend.PreviewImport(input, &error);
        ASSERT_TRUE(plan) << error;
        EXPECT_EQ(plan->added, pass ? 0u : 4u);
        EXPECT_EQ(plan->matched, pass ? 4u : 0u);
        ASSERT_TRUE(backend.ApplyImport(*plan, false, &error)) << error;
        const auto& items = backend.Data().groups.front().items;
        ASSERT_EQ(items.size(), 4u);
        EXPECT_EQ(items[1].name, "A"); EXPECT_EQ(items[1].launch_count, 7u);
        EXPECT_EQ(items[3].name, "B"); EXPECT_EQ(items[3].launch_count, 2u);
    }
}

TEST_F(ImportTest, V2ReservesExactIdsBeforePairingEquivalentPaths) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    Write(R"({"version":2,"groups":[{"id":"g","name":"Tools","items":[{"id":"b","name":"B","targetPath":"app.exe"}]}]})");
    auto initial = backend.PreviewImport(input, &error);
    ASSERT_TRUE(initial) << error;
    ASSERT_TRUE(backend.ApplyImport(*initial, true, &error)) << error;
    Write(R"({"version":2,"groups":[{"id":"g","name":"Tools","items":[
      {"id":"a","name":"A","targetPath":"app.exe"},{"id":"b","name":"B","targetPath":"app.exe"}]}]})");
    auto plan = backend.PreviewImport(input, &error);
    ASSERT_TRUE(plan) << error;
    EXPECT_EQ(plan->added, 1u); EXPECT_EQ(plan->matched, 1u);
    ASSERT_TRUE(backend.ApplyImport(*plan, false, &error)) << error;
    auto again = backend.PreviewImport(input, &error);
    ASSERT_TRUE(again) << error;
    EXPECT_EQ(again->added, 0u); EXPECT_EQ(again->matched, 2u);
}

TEST_F(ImportTest, RejectsBinaryOrTruncatedBackupWithoutWriting) {
    core::LauncherBackend backend(base, root / "legacy", nullptr, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    input = root / "unknown.rdj";
    for (const auto& bytes : {std::string("\xff\xfe{"), std::string("{\"g\":[]}\0data", 13), std::string("PK\x03\x04")}) {
        Write(bytes);
        EXPECT_FALSE(backend.PreviewImport(input, &error));
    }
    EXPECT_EQ(backend.Data().groups[0].name, "Common");
    EXPECT_FALSE(std::filesystem::exists(base / "backups" / "before-import.json"));
}
} // namespace

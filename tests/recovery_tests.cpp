#include "launcher_core.h"

#include <gtest/gtest.h>
#include <chrono>
#include <fstream>
#include <iterator>
#include <set>

namespace {
namespace fs = std::filesystem;

std::string ReadBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

class RecoveryTest : public ::testing::Test {
protected:
    const fs::path root = fs::temp_directory_path() /
        ("mlaunch-recovery-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path base = root / "data";
    const fs::path file = base / "launcher.v2.json";
    const fs::path candidate = root / "backup.json";
    core::LauncherBackend backend{base, root / "empty", nullptr, nullptr};
    std::string error;
    void SetUp() override { ASSERT_TRUE(fs::create_directories(base)); }
    void TearDown() override { std::error_code ec; fs::remove_all(root, ec); }
};

TEST_F(RecoveryTest, DailyKeepsFirstStateAndRapidSavesRetainDistinctSnapshots) {
    ASSERT_TRUE(backend.Load(&error)) << error;
    const auto initial = ReadBytes(file);
    ASSERT_FALSE(initial.empty());
    std::set<std::string> states;
    for (int i = 0; i < 5; ++i) {
        states.insert(ReadBytes(file));
        ASSERT_FALSE(backend.AddGroup("group-" + std::to_string(i), &error).empty()) << error;
    }
    int daily = 0;
    for (const auto& backup : backend.ListBackups()) {
        if (backup.kind == "daily") {
            ++daily;
            EXPECT_EQ(initial, ReadBytes(backup.path));
        } else {
            EXPECT_EQ(states.erase(ReadBytes(backup.path)), 1u);
        }
    }
    EXPECT_EQ(daily, 1);
    EXPECT_TRUE(states.empty());
}

TEST_F(RecoveryTest, FailedBackupBlocksReplacementAndDoesNotLogSuccess) {
    ASSERT_TRUE(backend.Load(&error));
    const auto before = ReadBytes(file);
    std::ofstream(base / "backups") << "not a directory";
    ASSERT_FALSE(backend.Data().groups.empty());
    core::ItemInput item;
    item.name = "example";
    item.target_path = "example.exe";
    EXPECT_FALSE(backend.UpsertItem(backend.Data().groups.front().id, item, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(ReadBytes(file), before);
    EXPECT_TRUE(backend.Data().groups.front().items.empty());
    EXPECT_EQ(ReadBytes(base / "operations.log").find("add_item"), std::string::npos);
}

TEST_F(RecoveryTest, RejectInvalidRestoreBeforeTouchingPrimaryOrJournal) {
    ASSERT_TRUE(backend.Load(&error));
    const auto before = ReadBytes(file);
    for (const char* bad : {R"({"version":2,"groups":[]})",
                            R"({"version":2,"groups":[{"id":"a","name":"A","items":[]},{"id":"a","name":"B","items":[]}]})",
                            R"({"version":2,"groups":[{"id":"a","name":"A","items":[null]}]})",
                            R"({"legacy":[]})"}) {
        std::ofstream(candidate) << bad;
        EXPECT_FALSE(backend.RestoreFromBackup(candidate, &error));
        EXPECT_EQ(ReadBytes(file), before);
        ASSERT_FALSE(backend.Data().groups.empty());
        EXPECT_EQ(backend.Data().groups.front().name, "Common");
        EXPECT_TRUE(backend.ListBackups().empty());
        EXPECT_TRUE(ReadBytes(base / "operations.log").empty());
    }
}

TEST_F(RecoveryTest, RestoreRequiresSnapshotAndSuccessfulCommit) {
    ASSERT_TRUE(backend.Load(&error));
    ASSERT_TRUE(backend.ExportData(candidate, &error));
    ASSERT_FALSE(backend.AddGroup("Keep", &error).empty());
    const auto before = ReadBytes(file);
    const auto journal = ReadBytes(base / "operations.log");
    fs::rename(base / "backups", base / "saved");
    std::ofstream(base / "backups") << "not a directory";
    EXPECT_FALSE(backend.RestoreFromBackup(candidate, &error));
    EXPECT_EQ(ReadBytes(file), before);
    EXPECT_EQ(backend.Data().groups.size(), 2u);
    fs::rename(base / "backups", base / "blocker");
    ASSERT_TRUE(fs::create_directory(base / "launcher.v2.json.tmp"));
    EXPECT_FALSE(backend.RestoreFromBackup(candidate, &error));
    EXPECT_EQ(ReadBytes(base / "operations.log"), journal);
    EXPECT_EQ(backend.Data().groups.size(), 2u);
    EXPECT_EQ(ReadBytes(file), before);
    fs::rename(base / "launcher.v2.json.tmp", base / "unused");
    ASSERT_TRUE(backend.RestoreFromBackup(candidate, &error)) << error;
    EXPECT_EQ(backend.Data().groups.size(), 1u);
    bool found = false;
    for (const auto& b : backend.ListBackups()) if (ReadBytes(b.path) == before) found = true;
    EXPECT_TRUE(found);
}

TEST_F(RecoveryTest, EmptyAndMalformedPrimaryUseCorruptionRecoveryAndPreserveOriginal) {
    for (const char* invalid : {"", R"({"version":2})", R"({"version":2,"groups":[]})", R"({"version":2,"groups":[null]})"}) {
        std::ofstream(file, std::ios::binary) << invalid;
        core::LauncherBackend opened(base, root / "empty", nullptr, nullptr);
        ASSERT_TRUE(opened.Load(&error)) << error;
        EXPECT_TRUE(opened.ConsumeLastLoadCorrupted());
        EXPECT_FALSE(opened.Data().groups.empty());
        bool preserved = false;
        for (const auto& entry : fs::directory_iterator(base)) {
            if (entry.path().extension() == ".bak" && ReadBytes(entry.path()) == invalid) preserved = true;
        }
        EXPECT_TRUE(preserved);
    }
}

TEST_F(RecoveryTest, FailedDefaultWriteLeavesCorruptPrimaryInPlace) {
    std::ofstream(file) << "{bad";
    ASSERT_TRUE(fs::create_directory(base / "launcher.v2.json.tmp"));
    EXPECT_FALSE(backend.Load(&error));
    EXPECT_EQ(ReadBytes(file), "{bad");
}

TEST_F(RecoveryTest, UnreadablePrimaryIsNotAnEmptyInstallation) {
    ASSERT_TRUE(fs::create_directory(file));
    EXPECT_FALSE(backend.Load(&error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(fs::is_directory(file));
    EXPECT_FALSE(backend.ConsumeLastLoadCorrupted());
}

TEST_F(RecoveryTest, OptionalFieldsAndBlankSeparatorsSurviveReload) {
    std::ofstream(file) << R"({"version":2,"groups":[{"id":"g","name":"G","items":[{"id":"i","name":"","itemType":"separator"}]}]})";
    ASSERT_TRUE(backend.Load(&error)) << error;
    ASSERT_FALSE(backend.ConsumeLastLoadCorrupted());
    ASSERT_EQ(backend.Data().groups.size(), 1u);
    ASSERT_EQ(backend.Data().groups.front().items.size(), 1u);
    const auto& item = backend.Data().groups.front().items.front();
    EXPECT_TRUE(item.enabled);
    EXPECT_TRUE(item.name.empty());
    EXPECT_EQ(item.item_type, "separator");
}

TEST_F(RecoveryTest, CorruptDataDoesNotResetValidSettings) {
    std::ofstream(file) << "{bad";
    std::ofstream(base / "nassistant.settings.json") << R"({"autorun":true,"showNotifications":false})";
    ASSERT_TRUE(backend.Load(&error)) << error;
    EXPECT_TRUE(backend.ConsumeLastLoadCorrupted());
    EXPECT_TRUE(backend.CurrentSettings().autorun);
    EXPECT_FALSE(backend.CurrentSettings().show_notifications);
}

TEST_F(RecoveryTest, InvalidOrUnreadableSettingsBlockStartupWithoutOverwritingPreferences) {
    ASSERT_TRUE(backend.Load(&error));
    const auto settings = base / "nassistant.settings.json";
    const auto before = ReadBytes(file);
    for (const char* invalid : {"", "[]", "{bad"}) {
        std::ofstream(settings) << invalid;
        EXPECT_FALSE(backend.Load(&error));
        EXPECT_FALSE(backend.UpdateSettings({}, &error));
        EXPECT_EQ(ReadBytes(settings), invalid);
    }
    fs::rename(settings, base / "old-settings");
    ASSERT_TRUE(fs::create_directory(settings));
    EXPECT_FALSE(backend.Load(&error));
    EXPECT_EQ(ReadBytes(file), before);
}

TEST_F(RecoveryTest, SettingsFailureDoesNotConsumeDataRecovery) {
    std::ofstream(file) << "{bad";
    const auto settings = base / "nassistant.settings.json";
    std::ofstream(settings) << "[]";
    EXPECT_FALSE(backend.Load(&error));
    EXPECT_EQ(ReadBytes(file), "{bad");
    std::ofstream(settings) << "{}";
    ASSERT_TRUE(backend.Load(&error)) << error;
    EXPECT_TRUE(backend.ConsumeLastLoadCorrupted());
}

TEST_F(RecoveryTest, UpsertCannotCreateRowsThatFailValidationOnReload) {
    ASSERT_TRUE(backend.Load(&error));
    const auto target = backend.AddGroup("New", &error);
    ASSERT_FALSE(target.empty());
    core::ItemInput input;
    input.name = "example"; input.id = "same";
    ASSERT_TRUE(backend.UpsertItem(backend.Data().groups.front().id, input, &error));
    const auto before = ReadBytes(file);
    EXPECT_FALSE(backend.UpsertItem(target, input, &error));
    input.id = "";
    EXPECT_FALSE(backend.UpsertItem(target, input, &error));
    input.id = "other"; input.item_type = "unknown";
    EXPECT_FALSE(backend.UpsertItem(target, input, &error));
    EXPECT_EQ(ReadBytes(file), before);
}
} // namespace

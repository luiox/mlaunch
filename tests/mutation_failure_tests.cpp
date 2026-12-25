#include "launcher_core.h"

#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

namespace {
class MutationFailureTest : public ::testing::Test {
protected:
    std::filesystem::path base;
    std::unique_ptr<core::LauncherBackend> backend;
    std::string error, source, target, first, second;

    static std::string Read(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream out;
        out << in.rdbuf();
        return out.str();
    }
    void SetUp() override {
        wchar_t dir[MAX_PATH]{}, name[MAX_PATH]{};
        ASSERT_NE(GetTempPathW(MAX_PATH, dir), 0u);
        ASSERT_NE(GetTempFileNameW(dir, L"mft", 0, name), 0u);
        ASSERT_TRUE(DeleteFileW(name));
        base = name;
        ASSERT_TRUE(std::filesystem::create_directory(base));
        backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", nullptr, nullptr);
        ASSERT_TRUE(backend->Load(&error)) << error;
        source = backend->AddGroup("source", &error);
        target = backend->AddGroup("target", &error);
        ASSERT_FALSE(source.empty()); ASSERT_FALSE(target.empty());
        first = Add(source, "first");
        second = Add(source, "second");
        auto settings = backend->CurrentSettings();
        settings.current_group = source;
        ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
    }
    void TearDown() override {
        backend.reset();
        std::error_code ec;
        std::filesystem::remove_all(base, ec);
    }
    std::string Add(const std::string& group, const std::string& name) {
        core::ItemInput input;
        input.name = name; input.target_path = name + ".exe";
        EXPECT_TRUE(backend->UpsertItem(group, input, &error)) << error;
        for (const auto& g : backend->Data().groups)
            if (g.id == group) for (const auto& item : g.items) if (item.name == name) return item.id;
        ADD_FAILURE() << "item missing";
        return {};
    }
    const core::Group& Group(const std::string& id) {
        for (const auto& group : backend->Data().groups) if (group.id == id) return group;
        ADD_FAILURE() << "group missing";
        return backend->Data().groups.front();
    }
    std::string Snapshot(const std::filesystem::path& path) {
        EXPECT_TRUE(backend->ExportData(path, &error)) << error;
        return Read(path);
    }
    void FailAndVerify(const std::function<bool()>& mutation) {
        const auto disk = Read(backend->DataPath());
        const auto memory = Snapshot(base / "before.json");
        const auto log = Read(base / "operations.log");
        const auto selected = backend->CurrentSettings().current_group;
        const auto settings_disk = Read(base / "nassistant.settings.json");
        auto tmp = backend->DataPath(); tmp += L".tmp";
        ASSERT_TRUE(std::filesystem::create_directory(tmp));
        EXPECT_FALSE(mutation());
        EXPECT_EQ(log, Read(base / "operations.log"));
        EXPECT_EQ(memory, Snapshot(base / "after.json"));
        EXPECT_EQ(disk, Read(backend->DataPath()));
        EXPECT_EQ(selected, backend->CurrentSettings().current_group);
        EXPECT_EQ(settings_disk, Read(base / "nassistant.settings.json"));
        ASSERT_TRUE(std::filesystem::remove(tmp));
        // A later successful mutation must not silently persist the failed one.
        ASSERT_FALSE(backend->AddGroup("subsequent", &error).empty()) << error;
        const auto expected = Snapshot(base / "expected.json");
        core::LauncherBackend reopened(base, base / L"legacy", nullptr, nullptr);
        ASSERT_TRUE(reopened.Load(&error)) << error;
        EXPECT_EQ(selected, reopened.CurrentSettings().current_group);
        ASSERT_TRUE(reopened.ExportData(base / "reopened.json", &error)) << error;
        EXPECT_EQ(expected, Read(base / "reopened.json"));
    }
};

TEST_F(MutationFailureTest, AddGroup) {
    FailAndVerify([&] { return !backend->AddGroup("failed", &error).empty(); });
}
TEST_F(MutationFailureTest, RenameGroupWithAliasedId) {
    FailAndVerify([&] { return backend->RenameGroup(Group(source).id, "renamed", &error); });
}
TEST_F(MutationFailureTest, DeleteGroupWithAliasedIdsAndSelection) {
    FailAndVerify([&] { return backend->DeleteGroup(Group(source).id, Group(target).id, &error); });
}
TEST_F(MutationFailureTest, DeleteGroupWhenDestinationPrecedesSource) {
    auto settings = backend->CurrentSettings();
    settings.current_group = target;
    ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
    FailAndVerify([&] { return backend->DeleteGroup(Group(target).id, Group(source).id, &error); });
}
TEST_F(MutationFailureTest, DisableItemWithAliasedId) {
    FailAndVerify([&] { return backend->SetItemEnabled(Group(source).id, Group(source).items[0].id, false, &error); });
}
TEST_F(MutationFailureTest, MoveItemWithAliasedIds) {
    FailAndVerify([&] { return backend->MoveItem(Group(source).id, Group(source).items[0].id, Group(target).id, &error); });
}
TEST_F(MutationFailureTest, HidingRecycleBinOnlyChangesPresentation) {
    auto settings = backend->CurrentSettings();
    EXPECT_TRUE(settings.show_recycle_bin);
    settings.show_recycle_bin = false;
    ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
    ASSERT_TRUE(backend->DeleteItem(source, first, &error)) << error;
    ASSERT_TRUE(backend->UndoLastDelete(&error)) << error;
    EXPECT_EQ(Group(source).items.front().id, first);
    ASSERT_TRUE(backend->DeleteItem(source, second, &error)) << error;
    backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", nullptr, nullptr);
    ASSERT_TRUE(backend->Load(&error)) << error;
    EXPECT_FALSE(backend->CurrentSettings().show_recycle_bin);
    settings.show_recycle_bin = true;
    ASSERT_TRUE(backend->UpdateSettings(settings, &error)) << error;
    const auto& bin = Group(core::kRecycleBinGroupId);
    EXPECT_TRUE(bin.hidden);
    ASSERT_EQ(bin.items.size(), 1u);
    EXPECT_EQ(bin.items.front().id, second);
}
TEST_F(MutationFailureTest, SoftDeletePreservesPreviousUndoSnapshot) {
    ASSERT_TRUE(backend->DeleteItem(source, first, &error)) << error;
    FailAndVerify([&] { return backend->DeleteItem(Group(source).id, Group(source).items[0].id, &error); });
    ASSERT_TRUE(backend->UndoLastDelete(&error)) << error;
    EXPECT_EQ(Group(source).items[0].id, first);
}
TEST_F(MutationFailureTest, SoftDeleteWithoutExistingRecycleBinRestoresGroupVector) {
    FailAndVerify([&] { return backend->DeleteItem(Group(source).id, Group(source).items[0].id, &error); });
    EXPECT_FALSE(backend->UndoLastDelete(&error));
}
TEST_F(MutationFailureTest, UndoPreservesSnapshotOnFailure) {
    ASSERT_TRUE(backend->DeleteItem(source, first, &error)) << error;
    FailAndVerify([&] { return backend->UndoLastDelete(&error); });
    ASSERT_TRUE(backend->UndoLastDelete(&error)) << error;
    EXPECT_EQ(Group(source).items[0].id, first);
}
TEST_F(MutationFailureTest, FailedRestorePreservesBothListsAndUndo) {
    ASSERT_TRUE(backend->DeleteItem(source, first, &error));
    ASSERT_TRUE(backend->DeleteItem(source, second, &error));
    FailAndVerify([&] {
        const auto& bin = Group(core::kRecycleBinGroupId);
        return backend->MoveItem(bin.id, bin.items.back().id, Group(target).id, &error);
    });
    ASSERT_TRUE(backend->UndoLastDelete(&error)) << error;
    EXPECT_EQ(Group(source).items.front().id, second);
    EXPECT_EQ(Group(core::kRecycleBinGroupId).items.front().id, first);
}
TEST_F(MutationFailureTest, RestoreOlderEntryPreservesLatestUndoAndMetadata) {
    const auto existing = Add(target, "existing");
    ASSERT_TRUE(backend->SetItemPinned(source, first, true, &error));
    ASSERT_TRUE(backend->SetItemEnabled(source, first, false, &error));
    ASSERT_TRUE(backend->DeleteItem(source, first, &error));
    ASSERT_TRUE(backend->DeleteItem(source, second, &error));
    const auto& bin = Group(core::kRecycleBinGroupId);
    EXPECT_FALSE(backend->MoveItem(bin.id, first, bin.id, &error));
    EXPECT_FALSE(backend->MoveItem(bin.id, first, "missing", &error));
    EXPECT_FALSE(backend->MoveItem(bin.id, "missing", target, &error));
    ASSERT_TRUE(backend->MoveItem(bin.id, bin.items.front().id, Group(target).id, &error)) << error;
    ASSERT_TRUE(backend->UndoLastDelete(&error)) << error;
    EXPECT_EQ(Group(source).items.front().id, second);
    EXPECT_TRUE(bin.items.empty());
    ASSERT_EQ(Group(target).items.size(), 2u);
    EXPECT_EQ(Group(target).items.front().id, existing);
    const auto& restored = Group(target).items.back();
    EXPECT_EQ(restored.id, first);
    EXPECT_EQ(restored.target_path, "first.exe");
    EXPECT_TRUE(restored.pinned);
    EXPECT_FALSE(restored.enabled);
    EXPECT_NE(Read(base / "operations.log").find(" | restore_item | "), std::string::npos);
}
TEST_F(MutationFailureTest, RestoreLatestConsumesUndoAndSeparatorCanBeRestoredAfterRestart) {
    ASSERT_TRUE(backend->DeleteItem(source, first, &error));
    ASSERT_TRUE(backend->MoveItem(core::kRecycleBinGroupId, first, target, &error));
    EXPECT_FALSE(backend->UndoLastDelete(&error));
    EXPECT_EQ(error, "no deletion to undo");
    core::ItemInput input;
    input.name = "----PCB----";
    input.item_type = "separator";
    ASSERT_TRUE(backend->UpsertItem(source, input, &error)) << error;
    const auto id = Group(source).items.back().id;
    ASSERT_TRUE(backend->DeleteItem(source, id, &error));
    backend = std::make_unique<core::LauncherBackend>(base, base / L"legacy", nullptr, nullptr);
    ASSERT_TRUE(backend->Load(&error)) << error;
    ASSERT_TRUE(backend->MoveItem(core::kRecycleBinGroupId, id, target, &error)) << error;
    ASSERT_EQ(Group(target).items.size(), 2u);
    EXPECT_EQ(Group(target).items.front().id, first);
    EXPECT_EQ(Group(target).items.back().id, id);
    EXPECT_EQ(Group(target).items.back().item_type, "separator");
    EXPECT_EQ(Group(target).items.back().name, input.name);
}
TEST_F(MutationFailureTest, PurgePreservesUndoSnapshotOnFailure) {
    ASSERT_TRUE(backend->DeleteItem(source, first, &error)) << error;
    FailAndVerify([&] { return backend->DeleteItem(Group(core::kRecycleBinGroupId).id,
                                                  Group(core::kRecycleBinGroupId).items[0].id, &error); });
    ASSERT_TRUE(backend->UndoLastDelete(&error)) << error;
    EXPECT_EQ(Group(source).items[0].id, first);
}
TEST_F(MutationFailureTest, SuccessfulMutationsAreJournaledAfterCommit) {
    ASSERT_TRUE(backend->SetItemEnabled(Group(source).id, Group(source).items[0].id, false, &error));
    ASSERT_TRUE(backend->MoveItem(Group(source).id, Group(source).items[0].id, Group(target).id, &error));
    ASSERT_TRUE(backend->DeleteItem(Group(target).id, Group(target).items[0].id, &error));
    ASSERT_TRUE(backend->UndoLastDelete(&error));
    ASSERT_TRUE(backend->DeleteItem(Group(target).id, Group(target).items[0].id, &error));
    ASSERT_TRUE(backend->DeleteItem(Group(core::kRecycleBinGroupId).id,
                                    Group(core::kRecycleBinGroupId).items[0].id, &error));
    ASSERT_FALSE(backend->AddGroup("created", &error).empty());
    ASSERT_TRUE(backend->RenameGroup(Group(source).id, "renamed", &error));
    ASSERT_TRUE(backend->DeleteGroup(Group(source).id, Group(target).id, &error));
    EXPECT_EQ(backend->CurrentSettings().current_group, target);
    const auto log = Read(base / "operations.log");
    for (const char* action : {" | set_item_enabled | ", " | move_item | ", " | delete_item | ",
                               " | undo_delete | ", " | purge_item | ", " | add_group | ",
                               " | rename_group | ", " | delete_group | "}) {
        EXPECT_NE(log.find(action), std::string::npos) << action;
    }
}
} // namespace

#include "portable_path.h"
#include "launcher_core.h"

#include <gtest/gtest.h>

namespace {

TEST(PortablePathTest, ExpandsBothGenerationsWithUnicodeAndDriveChanges) {
    const std::filesystem::path first = std::filesystem::u8path(u8"D:\\应用\\启动器");
    const std::filesystem::path moved = std::filesystem::u8path(u8"E:\\工具\\启动器");
    EXPECT_EQ(core::portable_path::Expand(u8"%rp%\\程序.exe", first), u8"D:\\应用\\启动器\\程序.exe");
    EXPECT_EQ(core::portable_path::Expand(u8"%PR%\\程序.exe", moved), u8"E:\\工具\\启动器\\程序.exe");
    EXPECT_EQ(core::portable_path::Expand(u8"%rr%数据\\文件", first), u8"D:\\数据\\文件");
    EXPECT_EQ(core::portable_path::Expand(u8"%cr%\\数据\\文件", moved), u8"E:\\数据\\文件");
}

TEST(PortablePathTest, ExpandsArgumentsAndEnvironmentWithoutTruncation) {
    const std::filesystem::path app = std::filesystem::u8path(u8"D:\\应用 程序");
    ASSERT_TRUE(SetEnvironmentVariableW(L"MLAUNCH_PORTABLE_TEST", L"环境变量"));
    const std::string text = u8"--dir=\"%rp%\\数据\" --root=%cr% --env=%MLAUNCH_PORTABLE_TEST%";
    EXPECT_EQ(core::portable_path::Expand(text, app),
              u8"--dir=\"D:\\应用 程序\\数据\" --root=D:\\ --env=环境变量");
    EXPECT_TRUE(SetEnvironmentVariableW(L"MLAUNCH_PORTABLE_TEST", nullptr));
    EXPECT_EQ(core::portable_path::Expand(std::string(4000, 'x'), app), std::string(4000, 'x'));
}

TEST(PortablePathTest, PreservesUnknownTokensAndHandlesRootDirectory) {
    const std::filesystem::path root = L"D:\\";
    EXPECT_EQ(core::portable_path::Expand("%rp%\\file %rr%\\file %UNKNOWN_PORTABLE_TEST%", root),
              "D:\\file D:\\file %UNKNOWN_PORTABLE_TEST%");
}


class RecordingExecutor : public core::LaunchExecutor {
public:
    std::string target, arguments, workdir;
    bool Launch(const std::string& t, const std::string& a, const std::string& w, std::string*) override {
        target = t; arguments = a; workdir = w;
        return true;
    }
};

TEST(PortablePathTest, BackendLaunchAndConversionUseLegacyTokens) {
    wchar_t temp_path[MAX_PATH]{};
    ASSERT_NE(GetTempPathW(MAX_PATH, temp_path), 0u);
    wchar_t temp_name[MAX_PATH]{};
    ASSERT_NE(GetTempFileNameW(temp_path, L"mlp", 0, temp_name), 0u);
    ASSERT_TRUE(DeleteFileW(temp_name));
    const std::filesystem::path base(temp_name);
    ASSERT_TRUE(std::filesystem::create_directory(base));
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); } } cleanup{base};
    RecordingExecutor executor;
    core::LauncherBackend backend(base, base / L"legacy", &executor, nullptr);
    std::string error;
    ASSERT_TRUE(backend.Load(&error)) << error;
    backend.SetAppDir(std::filesystem::u8path(u8"D:\\应用\\启动器"));
    const auto group_id = backend.AddGroup("portable", &error);
    ASSERT_FALSE(group_id.empty()) << error;
    core::ItemInput input;
    input.name = "legacy";
    input.target_path = u8"%rp%\\程序.exe";
    input.icon_location = u8"%rr%图标\\程序.ico";
    input.arguments = u8"--data=\"%pr%\\数据\"";
    input.working_dir = u8"%cr%工作";
    ASSERT_TRUE(backend.UpsertItem(group_id, input, &error)) << error;
    const core::Group* group = nullptr;
    for (const auto& entry : backend.Data().groups) if (entry.id == group_id) group = &entry;
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->items.size(), 1u);
    const auto id = group->items[0].id;
    ASSERT_TRUE(backend.Launch(group_id, id, &error).ok) << error;
    EXPECT_EQ(executor.target, u8"D:\\应用\\启动器\\程序.exe");
    EXPECT_EQ(executor.arguments, u8"--data=\"D:\\应用\\启动器\\数据\"");
    EXPECT_EQ(executor.workdir, u8"D:\\工作");
    ASSERT_EQ(backend.ConvertItemPaths(false, &error), 1) << error;
    EXPECT_EQ(group->items[0].target_path, u8"D:\\应用\\启动器\\程序.exe");
    EXPECT_EQ(group->items[0].icon_location, u8"D:\\图标\\程序.ico");
    EXPECT_EQ(group->items[0].working_dir, u8"D:\\工作");
    ASSERT_EQ(backend.ConvertItemPaths(true, &error), 1) << error;
    EXPECT_EQ(group->items[0].target_path, u8"%rp%\\程序.exe");
    EXPECT_EQ(group->items[0].icon_location, u8"%cr%图标\\程序.ico");
}

} // namespace

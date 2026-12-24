#include "search_command.h"
#include <gtest/gtest.h>

namespace {
using core::search_command::Kind;
using core::search_command::Parse;
using core::search_command::Url;

TEST(SearchCommandTest, WebPrefixesAndDefaultEngine) {
    auto b = Parse(u8":b 中文 & x", false, 2);
    ASSERT_EQ(b.kind, Kind::Web);
    EXPECT_EQ(b.engine, 0);
    EXPECT_EQ(Url(b), "https://www.baidu.com/s?wd=%E4%B8%AD%E6%96%87%20%26%20x");
    EXPECT_EQ(Parse(":g query", false, 0).engine, 2);
    EXPECT_EQ(Parse(":bing query", false, 0).engine, 1);
    EXPECT_EQ(Parse(": query", false, 1).engine, 1);
    EXPECT_EQ(Parse("/ query", false, 2).engine, 2);
    EXPECT_EQ(Parse(":unknown", false, 99).keyword, "unknown");
    EXPECT_EQ(Parse(":unknown", false, 99).engine, 0);
    EXPECT_EQ(Url(Parse(":bing a#b?c", false, 0)), "https://www.bing.com/search?q=a%23b%3Fc");
    EXPECT_EQ(Parse("baidu word", false, 2).engine, 0);
}

TEST(SearchCommandTest, LocalCommandsRequireOptIn) {
    for (const char* input : {"cmd", "settings", "shutdown", "reboot", "logoff", "screenoff", "> echo hello", "< app.exe"}) {
        EXPECT_EQ(Parse(input, false, 0).kind, Kind::None) << input;
    }
    EXPECT_EQ(Parse("shutdown", true, 0).kind, Kind::Shutdown);
    EXPECT_EQ(Parse("settings", true, 0).kind, Kind::Settings);
    EXPECT_EQ(Parse("shutdown tutorial", true, 0).kind, Kind::None);
    EXPECT_EQ(Parse("ordinary search", true, 0).kind, Kind::None);
    EXPECT_EQ(Parse("> echo hello", true, 0).command, "echo hello");
    EXPECT_EQ(Parse(">", true, 0).kind, Kind::None);
    EXPECT_EQ(Parse("> echo x\nshutdown", true, 0).kind, Kind::None);
}

TEST(SearchCommandTest, FileAndArguments) {
    auto quoted = Parse(R"(< "C:\Program Files\工具\app.exe" --name "hello world")", true, 0);
    ASSERT_EQ(quoted.kind, Kind::Run);
    EXPECT_EQ(quoted.target, u8"C:\\Program Files\\工具\\app.exe");
    EXPECT_EQ(quoted.arguments, R"(--name "hello world")");
    auto unquoted = Parse(R"(< C:\Program Files\app.exe --flag "a b")", true, 0);
    ASSERT_EQ(unquoted.kind, Kind::Run);
    EXPECT_EQ(unquoted.target, R"(C:\Program Files\app.exe)");
    EXPECT_EQ(unquoted.arguments, R"(--flag "a b")");
    EXPECT_EQ(Parse(R"(< C:\My Files\file.txt)", true, 0).target, R"(C:\My Files\file.txt)");
    EXPECT_EQ(Parse(R"(< "C:\bad path.exe)", true, 0).kind, Kind::None);
    EXPECT_EQ(Parse(R"(< "app.exe"suffix)", true, 0).kind, Kind::None);
}
} // namespace

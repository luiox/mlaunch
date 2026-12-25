#include <gtest/gtest.h>
#include "../src/ui/auto_hide.h"

TEST(AutoHide, CanSelectFilesBeforeStartingDrag) {
    for (auto source : {L"CabinetWClass", L"ExploreWClass", L"Progman", L"WorkerW"}) {
        EXPECT_FALSE(appui::HideAfterFocusLoss(source, false));
        EXPECT_FALSE(appui::HideAfterFocusLoss(source, true));
    }
}

TEST(AutoHide, OtherAppsHideOnlyAfterSettledFocusWithoutDrag) {
    EXPECT_FALSE(appui::HideAfterFocusLoss(L"", false));
    EXPECT_FALSE(appui::HideAfterFocusLoss(L"OtherWindow", true));
    EXPECT_TRUE(appui::HideAfterFocusLoss(L"OtherWindow", false));
}

TEST(CloseAction, DefaultCloseAndExplicitExitNeverCreateTrayIcons) {
    int calls = 0;
    auto ensure = [&] { ++calls; return true; };
    EXPECT_EQ(appui::ResolveClose(false, false, ensure), appui::CloseAction::Exit);
    EXPECT_EQ(appui::ResolveClose(false, true, ensure), appui::CloseAction::Exit);
    EXPECT_EQ(appui::ResolveClose(true, true, ensure), appui::CloseAction::Exit);
    EXPECT_EQ(calls, 0);
}

TEST(CloseAction, RecheckTheIconEachTimeAndFallBackToTheTaskbar) {
    bool available = true;
    auto ensure = [&] { return available; };
    EXPECT_EQ(appui::ResolveClose(true, false, ensure), appui::CloseAction::Tray);
    available = false;
    EXPECT_EQ(appui::ResolveClose(true, false, ensure), appui::CloseAction::Taskbar);
}

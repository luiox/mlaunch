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

TEST(CloseAction, DefaultCloseAndExplicitExitBypassMinimization) {
    EXPECT_FALSE(appui::ShouldCloseToTray(false, false));
    EXPECT_FALSE(appui::ShouldCloseToTray(false, true));
    EXPECT_FALSE(appui::ShouldCloseToTray(true, true));
    EXPECT_TRUE(appui::ShouldCloseToTray(true, false));
}

TEST(MinimizeAction, OnlyCheckTheIconWhenRequestedAndFallBackToTheTaskbar) {
    int calls = 0;
    auto ensure = [&] { return ++calls == 1; };
    EXPECT_FALSE(appui::CanHideToTray(false, ensure));
    EXPECT_EQ(calls, 0);
    EXPECT_TRUE(appui::CanHideToTray(true, ensure));
    EXPECT_FALSE(appui::CanHideToTray(true, ensure));
    EXPECT_EQ(calls, 2);
}

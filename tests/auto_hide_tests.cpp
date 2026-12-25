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

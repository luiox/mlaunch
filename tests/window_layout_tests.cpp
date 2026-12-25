#include <gtest/gtest.h>
#include "../src/ui/window_layout.h"

TEST(WindowLayout, NegativeMonitorAndTaskbar) {
    const RECT work{-1920, -300, -40, 740};
    auto r = appui::FitWindow(work, -2000, 650, 810, 620);
    EXPECT_EQ(-1920, r.left);
    EXPECT_EQ(740, r.bottom);
    EXPECT_EQ(810, r.right - r.left);
    EXPECT_EQ(620, r.bottom - r.top);
}

TEST(WindowLayout, SmallWorkAreaAndDpi) {
    const RECT work{32, 24, 800, 480};
    for (int dpi : {96, 120, 144, 168, 192, 240, 288}) {
        const auto r = appui::FitWindow(work, 0, 0, 580 * dpi / 96, 400 * dpi / 96, true);
        EXPECT_GE(r.left, work.left);
        EXPECT_LE(r.right, work.right);
        EXPECT_GE(r.top, work.top);
        EXPECT_LE(r.bottom, work.bottom);
        EXPECT_NEAR(r.left - work.left, work.right - r.right, 1);
        EXPECT_NEAR(r.top - work.top, work.bottom - r.bottom, 1);
    }
}

TEST(WindowLayout, SplitterKeepsItemsVisible) {
    EXPECT_EQ(97, appui::PanelWidth(600, 220));
    EXPECT_EQ(197, appui::PanelWidth(600, 320));
    EXPECT_EQ(64, appui::PanelWidth(64, 220));
    EXPECT_EQ(220, appui::PanelWidth(220, 800));
    EXPECT_EQ(56, appui::PanelWidth(-1, 280));
    EXPECT_EQ(600, appui::PanelWidth(1000, 1920));
    for (int width = 220; width < 1200; ++width) {
        EXPECT_GE(width - 3 - appui::PanelWidth(600, width), 120);
    }
}

TEST(WindowLayout, SnapUsesNearestWorkAreaEdgeAndPreservesSize) {
    const RECT work{-1920, -300, -40, 740};
    auto r = appui::SnapWindow({-1913, -312, -1513, -12}, work, 12);
    EXPECT_EQ(-1920, r.left);
    EXPECT_EQ(-300, r.top);
    EXPECT_EQ(400, r.right - r.left);
    EXPECT_EQ(300, r.bottom - r.top);
    r = appui::SnapWindow({-443, 448, -43, 748}, work, 8);
    EXPECT_EQ(-40, r.right);
    EXPECT_EQ(740, r.bottom);
    r = appui::SnapWindow({-209, 220, 191, 520}, work, 12);
    EXPECT_EQ(-209, r.left);
    EXPECT_EQ(220, r.top);
}

TEST(WindowLayout, PopupTracksNarrowOwnerAndFitsWorkArea) {
    EXPECT_EQ(355, appui::PopupWidth(355)); // 710 physical pixels at 200%
    EXPECT_EQ(320, appui::PopupWidth(270));
    EXPECT_EQ(432, appui::PopupWidth(1040));
    EXPECT_EQ(432, appui::PopupWidth(0));
    const RECT work{-800, 48, -200, 528};
    for (int dpi : {96, 120, 144, 192, 240}) {
        const auto r = appui::FitWindow(work, -860, 200, 355 * dpi / 96, 440 * dpi / 96);
        EXPECT_GE(r.left, work.left);
        EXPECT_GE(r.top, work.top);
        EXPECT_LE(r.right, work.right);
        EXPECT_LE(r.bottom, work.bottom);
    }
}

TEST(WindowLayout, SettingsSidebarNeedsBothFormWidthAndSixRows) {
    for (int dpi : {96, 120, 144, 192, 240}) {
        const int w = ::MulDiv(464, dpi, 96), h = ::MulDiv(240, dpi, 96);
        EXPECT_TRUE(appui::UseSettingsSidebar(w, h, dpi));
        EXPECT_FALSE(appui::UseSettingsSidebar(w - 1, h, dpi));
        EXPECT_FALSE(appui::UseSettingsSidebar(w, h - 1, dpi));
        EXPECT_FALSE(appui::UseSettingsSidebar(::MulDiv(355, dpi, 96), h, dpi));
    }
}

#include <gtest/gtest.h>
#include "../src/ui/icon_lifetime.h"

TEST(IconLifetime, PendingLookupIsSharedEvenWhenTheShellIsSlow) {
    appui::IconLifetime request;
    EXPECT_FALSE(request.Done());
    EXPECT_TRUE(request.Reusable(0));
    EXPECT_TRUE(request.Reusable(90000));
    request.Complete(91000);
    EXPECT_TRUE(request.Done());
    EXPECT_TRUE(request.Reusable(120999));
    EXPECT_FALSE(request.Reusable(121000));
}

TEST(IconLifetime, CompletionAtBootIsNotPending) {
    appui::IconLifetime request;
    request.Complete(0);
    EXPECT_TRUE(request.Done());
    EXPECT_FALSE(request.Reusable(30000));
}

TEST(IconLifetime, TickCountWrapRetainsRemainingLifetime) {
    appui::IconLifetime request;
    request.Complete(0xFFFFFFFFu - 999u);
    EXPECT_TRUE(request.Reusable(28999));
    EXPECT_FALSE(request.Reusable(29000));
}

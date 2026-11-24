#include <gtest/gtest.h>
#include "ui/RemoteDisplay.h"
using namespace remotedisplay;

TEST(RemoteDisplay, DisplayHost) {
    EXPECT_FALSE(displayHasHost(""));
    EXPECT_FALSE(displayHasHost(":0"));
    EXPECT_FALSE(displayHasHost(":0.0"));
    EXPECT_TRUE(displayHasHost("localhost:10.0"));
    EXPECT_TRUE(displayHasHost("host:0"));
    EXPECT_TRUE(displayHasHost("10.0.0.5:1.0"));
}
TEST(RemoteDisplay, SshForwardedIsRemote) {
    EXPECT_TRUE(isRemote("", "1.2.3.4 5 6.7.8.9 22", "", "localhost:10.0", true));
    EXPECT_TRUE(isRemote("", "", "1.2.3.4 5 22", "localhost:10.0", true));
}
TEST(RemoteDisplay, LocalCases) {
    EXPECT_FALSE(isRemote("", "", "", "localhost:10.0", true));               // not over ssh
    EXPECT_FALSE(isRemote("", "1.2.3.4 5 6.7.8.9 22", "", ":0", true));      // ssh into a machine with a real desktop
    EXPECT_FALSE(isRemote("", "1.2.3.4 5 6.7.8.9 22", "", "", true));        // no display at all
    EXPECT_FALSE(isRemote("", "1.2.3.4 5 6.7.8.9 22", "", "localhost:10.0", false));  // not Linux
}
TEST(RemoteDisplay, Override) {
    EXPECT_TRUE(isRemote("1", "", "", ":0", true));
    EXPECT_TRUE(isRemote("1", "", "", "", false));
    EXPECT_FALSE(isRemote("0", "x", "", "localhost:10.0", true));
}
TEST(RemoteDisplay, NoDisplay) {
    EXPECT_TRUE(noDisplay("", "", "", true));
    EXPECT_FALSE(noDisplay("offscreen", "", "", true));
    EXPECT_FALSE(noDisplay("", ":0", "", true));
    EXPECT_FALSE(noDisplay("", "", "wayland-0", true));
    EXPECT_FALSE(noDisplay("", "", "", false));
}
TEST(RemoteDisplay, OutputWidth) {
    EXPECT_EQ(outputWidthFor(0), kMinOutputWidth);
    EXPECT_EQ(outputWidthFor(100), kMinOutputWidth);
    EXPECT_EQ(outputWidthFor(1000), 1024);
    EXPECT_EQ(outputWidthFor(1024), 1024);
    EXPECT_EQ(outputWidthFor(1025), 1056);
}

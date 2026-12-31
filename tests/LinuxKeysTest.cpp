#include "LinuxKeys.h"

#include <gtest/gtest.h>

#include "KeyNames.h"

namespace
{
// The numbers are written by hand, as they come from the kernel, so that a mistake in the program is noticed.
TEST(LinuxKeys, KnownKeys)
{
    EXPECT_EQ(UsageFromLinux(30), UsageA);
    EXPECT_EQ(UsageFromLinux(102), UsageHome);
    EXPECT_EQ(UsageFromLinux(71), 0x0007'005FU) << "keypad 7";
    EXPECT_EQ(UsageFromLinux(119), UsagePause);
    EXPECT_EQ(UsageFromLinux(69), UsageNumLock);
    EXPECT_EQ(UsageFromLinux(29), UsageLeftCtrl);
    EXPECT_EQ(UsageFromLinux(56), UsageLeftAlt);
    EXPECT_EQ(UsageFromLinux(125), UsageLeftWin);
    EXPECT_EQ(UsageFromLinux(97), UsageRightCtrl);
    EXPECT_EQ(UsageFromLinux(100), UsageRightAlt);
    EXPECT_EQ(UsageFromLinux(115), UsageVolumeUp);
}

TEST(LinuxKeys, UnknownKeys)
{
    EXPECT_EQ(UsageFromLinux(NoLinuxKey), NoKey);
    EXPECT_EQ(UsageFromLinux(0x110), NoKey) << "a mouse button";
    EXPECT_EQ(UsageFromLinux(0xFFFF'FFFF), NoKey);
    EXPECT_EQ(LinuxFromUsage(NoKey), NoLinuxKey);
    EXPECT_EQ(LinuxFromUsage(KeyboardPage | 0xDD), NoLinuxKey);
}

// Two Linux computers: the key that arrives is the key that was pressed.
TEST(LinuxKeys, EveryKeySurvivesTheWayThereAndBack)
{
    int keys = 0;
    for (const KeyUsage page : {KeyboardPage, ConsumerPage})
    {
        for (KeyUsage id = 1; id <= 0x3FF; ++id)
        {
            const uint32_t code = LinuxFromUsage(page | id);
            if (code == NoLinuxKey) continue;
            ++keys;
            EXPECT_TRUE(IsPossibleKey(page | id)) << std::hex << id;
            // European keyboards have another key in the place of the backslash, with the same code.
            const KeyUsage expected = (page | id) == (KeyboardPage | 0x32) ? KeyboardPage | 0x31 : page | id;
            EXPECT_EQ(UsageFromLinux(code), expected) << std::hex << id;
        }
    }
    EXPECT_GT(keys, 130);
}
}

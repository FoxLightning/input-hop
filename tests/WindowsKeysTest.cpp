#include "WindowsKeys.h"

#include <gtest/gtest.h>

#include <utility>

#include "KeyNames.h"

namespace
{
TEST(WindowsKeys, KnownKeys)
{
    EXPECT_EQ(UsageFromWindows(0x1E, false, 'A'), UsageA);
    EXPECT_EQ(UsageFromWindows(0x47, true, VK_HOME), UsageHome);
    EXPECT_EQ(UsageFromWindows(0x47, false, VK_HOME), 0x0007'005FU) << "keypad 7 without Num Lock";
    EXPECT_EQ(UsageFromWindows(0x45, false, VK_PAUSE), UsagePause);
    EXPECT_EQ(UsageFromWindows(0x46, true, VK_CANCEL), UsagePause) << "Ctrl+Pause";
    EXPECT_EQ(UsageFromWindows(0x45, true, VK_NUMLOCK), UsageNumLock);
    EXPECT_EQ(UsageFromWindows(0x37, true, VK_SNAPSHOT), UsageFromWindows(0x54, false, VK_SNAPSHOT)) << "Alt+PrintScreen";
}

TEST(WindowsKeys, MediaKeysWithAndWithoutAScanCode)
{
    EXPECT_EQ(UsageFromWindows(0, false, VK_VOLUME_UP), UsageVolumeUp);
    EXPECT_EQ(UsageFromWindows(0x30, true, VK_VOLUME_UP), UsageVolumeUp);
    EXPECT_EQ(WindowsFromUsage(UsageVolumeUp).virtualCode, VK_VOLUME_UP);
}

TEST(WindowsKeys, UnknownKeys)
{
    EXPECT_EQ(UsageFromWindows(0, false, 0), NoKey);
    EXPECT_EQ(UsageFromWindows(0, false, 'A'), NoKey);
    EXPECT_EQ(UsageFromWindows(0x7F, false, 0), NoKey);
    EXPECT_EQ(WindowsFromUsage(NoKey).scan, 0);
    EXPECT_EQ(WindowsFromUsage(KeyboardPage | 0xDD).scan, 0);
}

// Two Windows computers: the key that arrives is the key that was pressed.
TEST(WindowsKeys, EveryKeySurvivesTheWayThereAndBack)
{
    int keys = 0;
    for (const KeyUsage page : {KeyboardPage, ConsumerPage})
    {
        for (KeyUsage id = 1; id <= 0x3FF; ++id)
        {
            const WindowsKey key = WindowsFromUsage(page | id);
            if (!key.scan) continue;
            ++keys;
            EXPECT_TRUE(IsPossibleKey(page | id)) << std::hex << id;
            // European keyboards have another key in the place of the backslash, with the same scan code.
            const KeyUsage expected = (page | id) == (KeyboardPage | 0x32) ? KeyboardPage | 0x31 : page | id;
            EXPECT_EQ(UsageFromWindows(key.scan, key.extended, key.virtualCode), expected) << std::hex << id;
        }
    }
    EXPECT_GT(keys, 130);
}

// Windows knows the scan codes too. Only keys that are the same in every keyboard layout.
TEST(WindowsKeys, AgreeWithWindows)
{
    const std::pair<uint16_t, UINT> keys[] = {
        {0x28, VK_RETURN}, {0x29, VK_ESCAPE},   {0x2A, VK_BACK},     {0x2B, VK_TAB},   {0x2C, VK_SPACE},   {0x39, VK_CAPITAL},
        {0x3A, VK_F1},     {0x43, VK_F10},      {0x44, VK_F11},      {0x45, VK_F12},   {0x68, VK_F13},     {0x72, VK_F23},
        {0x73, VK_F24},    {0x47, VK_SCROLL},   {0x49, VK_INSERT},   {0x4A, VK_HOME},  {0x4B, VK_PRIOR},   {0x4C, VK_DELETE},
        {0x4D, VK_END},    {0x4E, VK_NEXT},     {0x4F, VK_RIGHT},    {0x50, VK_LEFT},  {0x51, VK_DOWN},    {0x52, VK_UP},
        {0x54, VK_DIVIDE}, {0x55, VK_MULTIPLY}, {0x56, VK_SUBTRACT}, {0x57, VK_ADD},   {0x59, VK_NUMPAD1}, {0x62, VK_NUMPAD0},
        {0x65, VK_APPS},   {0xE0, VK_LCONTROL}, {0xE1, VK_LSHIFT},   {0xE2, VK_LMENU}, {0xE3, VK_LWIN},    {0xE4, VK_RCONTROL},
        {0xE5, VK_RSHIFT}, {0xE6, VK_RMENU},    {0xE7, VK_RWIN}};
    for (const auto& [id, virtualCode] : keys)
    {
        const UINT code = MapVirtualKeyW(virtualCode, MAPVK_VK_TO_VSC_EX);
        const WindowsKey key = WindowsFromUsage(KeyboardPage | id);
        EXPECT_EQ(key.scan, code & 0xFF) << std::hex << id;
        // Without the mark: Windows answers for the keypad, where the same keys were on old keyboards.
        EXPECT_TRUE(key.extended || !(code >> 8)) << std::hex << id;
    }
}
}

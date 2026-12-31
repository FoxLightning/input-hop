#include "WindowsDesktop.h"

#include <gtest/gtest.h>

#include <tuple>

// What would be sent to Windows. Nothing is really sent.
namespace
{
TEST(WindowsDesktop, LandsOnTheExactPixel)
{
    for (const Rect& v : {Rect{0, 0, 1920, 1080}, Rect{0, 0, 1366, 768}, Rect{-2560, -300, 3440, 1440}})
    {
        // This is how Windows turns 0..65535 back into pixels.
        const auto pixel = [](LONG absolute, int32_t origin, int32_t size)
        { return origin + static_cast<int32_t>(static_cast<long long>(absolute) * size / 65536); };
        for (int32_t x = v.left; x < v.right; ++x)
            ASSERT_EQ(pixel(WindowsDesktop::CursorInput({x, v.top}, v).mi.dx, v.left, v.right - v.left), x);
        for (int32_t y = v.top; y < v.bottom; ++y)
            ASSERT_EQ(pixel(WindowsDesktop::CursorInput({v.left, y}, v).mi.dy, v.top, v.bottom - v.top), y);
    }
    EXPECT_EQ(WindowsDesktop::CursorInput({0, 0}, {0, 0, 100, 100}).mi.dwFlags,
              static_cast<DWORD>(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK));
}

TEST(WindowsDesktop, Buttons)
{
    const std::tuple<DWORD, DWORD, DWORD> expected[ButtonCount] = {
        {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, 0},     {MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, 0},
        {MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0}, {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1},
        {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2},
    };
    for (uint8_t i = 0; i < ButtonCount; ++i)
    {
        const INPUT down = WindowsDesktop::ButtonInput(i, true), up = WindowsDesktop::ButtonInput(i, false);
        EXPECT_EQ(std::tuple(down.mi.dwFlags, up.mi.dwFlags, down.mi.mouseData), expected[i]);
        EXPECT_EQ(up.mi.mouseData, down.mi.mouseData);
    }
}

TEST(WindowsDesktop, Wheel)
{
    const INPUT down = WindowsDesktop::WheelInput(-120, false), right = WindowsDesktop::WheelInput(120, true);
    EXPECT_EQ(down.mi.dwFlags, static_cast<DWORD>(MOUSEEVENTF_WHEEL));
    EXPECT_EQ(static_cast<int>(down.mi.mouseData), -120);
    EXPECT_EQ(right.mi.dwFlags, static_cast<DWORD>(MOUSEEVENTF_HWHEEL));
    EXPECT_EQ(right.mi.mouseData, 120U);
}

TEST(WindowsDesktop, KeysUseScanCodes)
{
    const INPUT a = WindowsDesktop::KeyInput({.scan = 0x1E, .virtualCode = 'A'}, true);
    EXPECT_EQ(a.ki.dwFlags, static_cast<DWORD>(KEYEVENTF_SCANCODE));
    EXPECT_EQ(a.ki.wScan, 0x1E);
    EXPECT_EQ(a.ki.wVk, 0);
    const INPUT win = WindowsDesktop::KeyInput({.scan = 0x5B, .virtualCode = VK_LWIN, .extended = true}, false);
    EXPECT_EQ(win.ki.dwFlags, static_cast<DWORD>(KEYEVENTF_SCANCODE | KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP));
}

TEST(WindowsDesktop, KeysWithoutTheirOwnScanCodeUseVirtualCodes)
{
    for (const KeyCode& key : {KeyCode{0x45, VK_PAUSE, false}, KeyCode{0x45, VK_NUMLOCK, true}, KeyCode{0, VK_VOLUME_UP, false}})
    {
        const INPUT in = WindowsDesktop::KeyInput(key, true);
        EXPECT_EQ(in.ki.wVk, key.virtualCode);
        EXPECT_EQ(in.ki.dwFlags, static_cast<DWORD>(key.extended ? KEYEVENTF_EXTENDEDKEY : 0));
    }
}
}

#include "MacDesktop.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <vector>

#include "KeyNames.h"
#include "MacKeys.h"

// Real events, built but not posted.
namespace
{
using testing::ElementsAre;

constexpr uint64_t General = 0x1FF0000; // Without the bits that tell left from right.

class MacDesktopTest : public testing::Test
{
protected:
    ~MacDesktopTest() override
    {
        for (CGEventRef event : events) CFRelease(event);
    }

    std::vector<CGEventRef> events;
    MacDesktop desktop{[this](CGEventRef event) { events.push_back(CGEventCreateCopy(event)); }};

    int64_t Field(size_t index, CGEventField field) const { return CGEventGetIntegerValueField(events.at(index), field); }
    std::vector<int> Types() const
    {
        std::vector<int> out;
        for (CGEventRef event : events) out.push_back(static_cast<int>(CGEventGetType(event)));
        return out;
    }
    // Caps Lock may be on while the tests run.
    uint64_t Flags(size_t index) const { return CGEventGetFlags(events.at(index)) & General & ~kCGEventFlagMaskAlphaShift; }
};

TEST_F(MacDesktopTest, FindsTheScreens)
{
    const ScreenRect all = desktop.VirtualScreen();
    EXPECT_GT(all.right, all.left);
    EXPECT_TRUE(desktop.HasMonitor({0, 0}));
    EXPECT_FALSE(desktop.HasMonitor({all.right, all.bottom}));
}

TEST_F(MacDesktopTest, MovesAndDrags)
{
    desktop.MoveCursor({10, 20}, 3, -4);
    desktop.PressButton(0, true);
    desktop.MoveCursor({11, 21}, 1, 1);
    desktop.PressButton(0, false);
    EXPECT_THAT(Types(), ElementsAre(kCGEventMouseMoved, kCGEventLeftMouseDown, kCGEventLeftMouseDragged, kCGEventLeftMouseUp));
    EXPECT_EQ(Field(0, kCGMouseEventDeltaX), 3);
    EXPECT_EQ(Field(0, kCGMouseEventDeltaY), -4);
    EXPECT_EQ(CGEventGetLocation(events[1]).x, 10);
}

TEST_F(MacDesktopTest, CountsClicks)
{
    desktop.MoveCursor({10, 20}, 0, 0);
    for (const bool down : {true, false, true, false}) desktop.PressButton(3, down);
    EXPECT_EQ(Field(1, kCGMouseEventClickState), 1);
    EXPECT_EQ(Field(3, kCGMouseEventClickState), 2);
    EXPECT_EQ(Field(3, kCGMouseEventButtonNumber), 3);
}

TEST_F(MacDesktopTest, WheelKeepsPartsOfANotch)
{
    desktop.TurnWheel(120, false);
    for (int i = 0; i < 3; ++i) desktop.TurnWheel(20, false);
    desktop.TurnWheel(120, true);
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(Field(0, kCGScrollWheelEventDeltaAxis1), 3);
    EXPECT_EQ(Field(1, kCGScrollWheelEventDeltaAxis1), 1);
    EXPECT_EQ(Field(2, kCGScrollWheelEventDeltaAxis2), -3);
}

TEST_F(MacDesktopTest, WinAndCIsCommandAndC)
{
    constexpr KeyUsage C = KeyboardPage | 0x06;
    desktop.PressKey(UsageLeftWin, true);
    desktop.PressKey(C, true);
    desktop.PressKey(C, true);
    desktop.PressKey(C, false);
    desktop.PressKey(UsageLeftWin, false);
    EXPECT_THAT(Types(),
                ElementsAre(kCGEventFlagsChanged, kCGEventKeyDown, kCGEventKeyDown, kCGEventKeyUp, kCGEventFlagsChanged));
    EXPECT_EQ(Field(1, kCGKeyboardEventKeycode), 8);
    EXPECT_EQ(Field(1, kCGKeyboardEventAutorepeat), 0);
    EXPECT_EQ(Field(2, kCGKeyboardEventAutorepeat), 1);
    EXPECT_EQ(Flags(1), static_cast<uint64_t>(kCGEventFlagMaskCommand));
    EXPECT_EQ(Flags(4), 0U);
}

TEST_F(MacDesktopTest, MediaKeys)
{
    desktop.PressKey(UsageVolumeUp, true);
    desktop.PressKey(UsageVolumeUp, false);
    EXPECT_THAT(Types(), ElementsAre(14, 14));
}

TEST(MacKeys, KnownKeys)
{
    EXPECT_EQ(MacKeyFromUsage(UsageA), 0);
    EXPECT_EQ(MacKeyFromUsage(UsageHome), 0x73);
    EXPECT_EQ(MacKeyFromUsage(UsageLeftWin), 0x37);
    EXPECT_EQ(MacKeyFromUsage(UsageVolumeUp), NoMacKey);
    EXPECT_EQ(MacMediaKeyFromUsage(UsageVolumeUp), 0);
    EXPECT_EQ(MacMediaKeyFromUsage(UsageA), NoMacKey);
}
}

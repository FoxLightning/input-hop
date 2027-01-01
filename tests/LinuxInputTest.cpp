#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <unistd.h>

#include "CapturedInput.h"
#include "FakeCapture.h"
#include "FakeDesktop.h"
#include "FakeEis.h"
#include "KeyNames.h"
#include "LinuxDesktop.h"

using testing::ElementsAre;
using testing::IsEmpty;

namespace
{
// Both ends are in this program, so a few rounds bring every message over.
template <class Dispatch>
bool Exchange(FakeEis& eis, Dispatch dispatch)
{
    bool connected = true;
    for (int i = 0; i < 10; ++i)
    {
        eis.Dispatch();
        connected = connected && dispatch();
    }
    return connected;
}

class LinuxDesktopTest : public testing::Test
{
protected:
    LinuxDesktopTest() { EXPECT_TRUE(desktop.Connect(eis.Connect())); }
    bool Run()
    {
        return Exchange(eis, [this] { return desktop.Dispatch(); });
    }
    std::vector<std::string> Sent()
    {
        Run();
        return eis.Take();
    }

    FakeEis eis;
    LinuxDesktop desktop;
};

TEST_F(LinuxDesktopTest, IsReadyWhenTheDesktopHasGivenTheDevices)
{
    EXPECT_FALSE(desktop.Ready());
    EXPECT_TRUE(Run());
    EXPECT_TRUE(desktop.Ready());
}

TEST_F(LinuxDesktopTest, TakesTheScreensFromTheDesktop)
{
    eis.screens = {{0, 0, 1000, 800}, {1000, 200, 3000, 1200}};
    Run();
    const ScreenRect all = desktop.VirtualScreen();
    EXPECT_EQ(all.right, 3000);
    EXPECT_EQ(all.bottom, 1200);
    EXPECT_TRUE(desktop.HasMonitor({2999, 1199}));
    EXPECT_FALSE(desktop.HasMonitor({500, 1000}));
    EXPECT_EQ(desktop.MonitorRect({1500, 0}).left, 1000);
}

TEST_F(LinuxDesktopTest, SendsTheMovementAndThenTheExactPlace)
{
    Run();
    desktop.MoveCursor({500, 400}, 3, -2);
    EXPECT_THAT(Sent(), ElementsAre("by 3,-2", "to 500,400"));
    desktop.MoveCursor({4, 4}, 0, 0);
    EXPECT_THAT(Sent(), ElementsAre("to 4,4"));
}

TEST_F(LinuxDesktopTest, SendsButtonsAndTheWheel)
{
    Run();
    for (uint8_t i = 0; i < ButtonCount; ++i) desktop.PressButton(i, true);
    desktop.PressButton(0, false);
    desktop.PressButton(ButtonCount, true);
    EXPECT_THAT(Sent(),
                ElementsAre("button 272 1", "button 273 1", "button 274 1", "button 275 1", "button 276 1", "button 272 0"));
    desktop.TurnWheel(120, false);
    desktop.TurnWheel(-30, true);
    EXPECT_THAT(Sent(), ElementsAre("scroll 0,-120", "scroll -30,0"));
}

TEST_F(LinuxDesktopTest, SendsKeysWithoutTheRepeat)
{
    Run();
    desktop.PressKey(UsageA, true);
    desktop.PressKey(UsageA, true);
    desktop.PressKey(UsageA, false);
    desktop.PressKey(UsageA, false);
    desktop.PressKey(NoKey, true);
    EXPECT_THAT(Sent(), ElementsAre("key 30 1", "key 30 0"));
}

// This is what KDE does when a monitor is connected.
TEST_F(LinuxDesktopTest, GoesOnWithNewScreens)
{
    Run();
    eis.TakeDevices();
    Run();
    EXPECT_FALSE(desktop.Ready());
    desktop.MoveCursor({5, 5}, 1, 1);
    desktop.PressKey(UsageA, true);
    EXPECT_THAT(Sent(), IsEmpty());

    eis.screens = {{0, 0, 2000, 800}};
    eis.GiveDevices();
    Run();
    EXPECT_TRUE(desktop.Ready());
    EXPECT_EQ(desktop.VirtualScreen().right, 2000);
    desktop.MoveCursor({1500, 5}, 0, 0);
    EXPECT_THAT(Sent(), ElementsAre("to 1500,5"));
}

// KDE gives another keyboard when its settings change, and remembers which keys were held on the old one.
TEST_F(LinuxDesktopTest, ReleasesAKeyThatWasPressedOnTheOldKeyboard)
{
    Run();
    desktop.PressKey(UsageA, true);
    EXPECT_THAT(Sent(), ElementsAre("key 30 1"));
    eis.TakeDevices();
    eis.GiveDevices();
    Run();
    desktop.PressKey(UsageA, false);
    EXPECT_THAT(Sent(), ElementsAre("key 30 0"));
    desktop.PressKey(UsageA, true);
    EXPECT_THAT(Sent(), ElementsAre("key 30 1"));
}

TEST_F(LinuxDesktopTest, NoticesTheEndOfTheConnection)
{
    Run();
    eis.Disconnect();
    EXPECT_FALSE(Run());
    desktop.Disconnect();
    EXPECT_FALSE(desktop.Ready());
    EXPECT_FALSE(desktop.Dispatch());
    EXPECT_EQ(desktop.Descriptor(), -1);
    desktop.MoveCursor({1, 1}, 1, 1);
    desktop.PressKey(UsageA, true);
}

class CapturedInputTest : public testing::Test
{
protected:
    CapturedInputTest()
    {
        host.SetClients({{1, Side::Right, [this](const Msg& msg) { posted.push_back(msg); }}});
        EXPECT_TRUE(input.Connect(eis.Connect()));
        Run();
        eis_device_start_emulating(eis.mouse, 1);
        eis_device_start_emulating(eis.keyboard, 1);
    }
    bool Run()
    {
        return Exchange(eis, [this] { return input.Dispatch(&host); });
    }
    std::vector<Msg> Got()
    {
        Run();
        return std::exchange(posted, {});
    }
    void Enter()
    {
        Run();
        host.Enter(Side::Right, 0);
        posted.clear();
    }
    void Mouse(void (*send)(eis_device*))
    {
        send(eis.mouse);
        eis_device_frame(eis.mouse, 0);
    }
    void Key(uint32_t code, bool down)
    {
        eis_device_keyboard_key(eis.keyboard, code, down);
        eis_device_frame(eis.keyboard, 0);
    }

    FakeEis eis;
    FakeDesktop desktop;
    FakeCapture capture;
    std::vector<Msg> posted;
    HostInput host{desktop, capture};
    CapturedInput input;
};

TEST_F(CapturedInputTest, AddsUpPartsOfAPixel)
{
    Enter();
    for (int i = 0; i < 4; ++i) Mouse([](eis_device* d) { eis_device_pointer_motion(d, 0.5, -1.25); });
    int32_t x = 0, y = 0;
    for (const Msg& msg : Got())
    {
        EXPECT_EQ(msg.type, MsgType::Move);
        x += msg.x;
        y += msg.y;
    }
    EXPECT_EQ(x, 2);
    EXPECT_EQ(y, -5);
}

TEST_F(CapturedInputTest, PassesButtonsAndKeys)
{
    Enter();
    Mouse([](eis_device* d) { eis_device_button_button(d, 0x111, true); });
    Mouse([](eis_device* d) { eis_device_button_button(d, 0x117, true); }); // InputHop does not know this one.
    Key(30, true);
    Key(240, true); // Nor this one.
    const std::vector<Msg> got = Got();
    ASSERT_EQ(got.size(), 2U);
    EXPECT_EQ(got[0].type, MsgType::Button);
    EXPECT_EQ(got[0].a, 1);
    EXPECT_EQ(got[0].b, 1);
    EXPECT_EQ(got[1].type, MsgType::Key);
    EXPECT_EQ(got[1].x, static_cast<int32_t>(UsageA));
}

TEST_F(CapturedInputTest, PassesTheWheelAndTheTouchpad)
{
    Enter();
    Mouse([](eis_device* d) { eis_device_scroll_discrete(d, 0, 120); });
    Mouse([](eis_device* d) { eis_device_scroll_delta(d, 7.5, -15); });
    const std::vector<Msg> got = Got();
    ASSERT_EQ(got.size(), 3U);
    EXPECT_EQ(got[0].type, MsgType::Wheel);
    EXPECT_EQ(got[0].x, -120) << "towards the user is down";
    EXPECT_EQ(got[0].a, 0);
    EXPECT_EQ(got[1].x, 120);
    EXPECT_EQ(got[2].x, 60);
    EXPECT_EQ(got[2].a, 1);
}

TEST_F(CapturedInputTest, SendsNothingWhileTheCursorIsHere)
{
    Key(30, true);
    Mouse([](eis_device* d) { eis_device_pointer_motion(d, 5, 5); });
    EXPECT_THAT(Got(), IsEmpty());
    EXPECT_TRUE(input.Dispatch(nullptr));
}

TEST_F(CapturedInputTest, CtrlAltHomeReturnsTheCursor)
{
    Enter();
    for (const uint32_t code : {29, 56, 102}) Key(code, true);
    const std::vector<Msg> got = Got();
    EXPECT_FALSE(host.Remote());
    ASSERT_EQ(got.size(), 3U);
    EXPECT_EQ(got[2].type, MsgType::Leave);
}

TEST_F(CapturedInputTest, NoticesTheEndOfTheConnection)
{
    eis.Disconnect();
    EXPECT_FALSE(Run());
}

TEST(LinuxInput, RefusesWhatIsNotAConnection)
{
    int ends[2];
    ASSERT_EQ(pipe(ends), 0);
    close(ends[1]);
    LinuxDesktop desktop;
    // Either refused at once or lost on the first look.
    EXPECT_FALSE(desktop.Connect(ends[0]) && desktop.Dispatch() && desktop.Dispatch());
}
}

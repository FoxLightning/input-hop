#include "GuestInput.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>
#include <tuple>

#include "FakeDesktop.h"

// The same scenarios as in mac/Sources/InputHopChecks: both second computers must behave alike.
namespace
{
using testing::ElementsAre;
using testing::IsEmpty;

constexpr int32_t Middle = 32768;
constexpr int32_t OnePixel = 1 + EdgeScale / 799;

Msg Message(MsgType type, uint8_t a = 0, uint8_t b = 0, int32_t x = 0, int32_t y = 0)
{
    Msg msg;
    msg.type = type;
    msg.a = a;
    msg.b = b;
    msg.x = x;
    msg.y = y;
    return msg;
}

class GuestInputTest : public testing::Test
{
protected:
    FakeDesktop desktop;
    std::vector<Msg> sent;
    std::atomic<int> speed{100};
    GuestInput input{desktop, [this](const Msg& msg) { sent.push_back(msg); }, speed};

    void Enter(Side side = Side::Right, int32_t ratio = Middle)
    {
        input.Handle(Message(MsgType::Enter, static_cast<uint8_t>(side), 0, ratio));
        desktop.Take();
    }
    void Move(int32_t dx, int32_t dy = 0) { input.Handle(Message(MsgType::Move, 0, 0, dx, dy)); }
    void Button(uint8_t index, bool down) { input.Handle(Message(MsgType::Button, index, down)); }
    void Key(int32_t scan, int32_t vk, bool down, bool extended = false)
    {
        input.Handle(Message(MsgType::Key, extended, down, scan, vk));
    }
};

TEST_F(GuestInputTest, NothingHappensBeforeEnter)
{
    Move(5);
    Button(0, true);
    Key(0x1E, 'A', true);
    input.Handle(Message(MsgType::Wheel, 0, 0, 120));
    EXPECT_THAT(desktop.Take(), IsEmpty());
}

TEST_F(GuestInputTest, EntersOnTheOppositeSide)
{
    const std::pair<Side, std::string> cases[] = {
        {Side::Right, "move 4,399"}, {Side::Left, "move 995,399"}, {Side::Top, "move 499,795"}, {Side::Bottom, "move 499,4"}};
    for (const auto& [side, expected] : cases)
    {
        input.Handle(Message(MsgType::Enter, static_cast<uint8_t>(side), 0, Middle));
        EXPECT_THAT(desktop.Take(), ElementsAre(expected));
    }
}

TEST_F(GuestInputTest, IgnoresEnterFromUnknownSide)
{
    input.Handle(Message(MsgType::Enter, 4, 0, Middle));
    Move(5);
    EXPECT_THAT(desktop.Take(), IsEmpty());
}

TEST_F(GuestInputTest, MovesAndStopsAtTheScreenEdge)
{
    Enter();
    Move(100, 10);
    Move(0, 5000);
    EXPECT_THAT(desktop.Take(), ElementsAre("move 104,409", "move 104,799"));
    EXPECT_THAT(sent, IsEmpty());
}

TEST_F(GuestInputTest, LeavesThroughTheEdgeItCameFrom)
{
    const std::tuple<Side, int32_t, int32_t> cases[] = {
        {Side::Right, -50, 0}, {Side::Left, 50, 0}, {Side::Top, 0, 50}, {Side::Bottom, 0, -50}};
    for (const auto& [side, dx, dy] : cases)
    {
        sent.clear();
        Enter(side);
        Move(dx, dy);
        ASSERT_EQ(sent.size(), 1U);
        EXPECT_EQ(sent[0].type, MsgType::Leave);
        EXPECT_LE(std::abs(sent[0].x - Middle), OnePixel);
        Move(10, 10);
        EXPECT_THAT(desktop.Take(), IsEmpty()) << "moves after leaving";
    }
}

TEST_F(GuestInputTest, ReportsWhereItLeft)
{
    Enter();
    Move(100, 400);
    Move(-500, -399);
    ASSERT_EQ(sent.size(), 1U);
    EXPECT_EQ(sent[0].x, 400 * EdgeScale / 799);
}

TEST_F(GuestInputTest, CrossesBetweenItsOwnMonitors)
{
    desktop.monitors.push_back({-500, 0, 0, 800});
    input.Handle(Message(MsgType::Enter, static_cast<uint8_t>(Side::Right), 0, Middle));
    Move(550);
    Move(-100);
    EXPECT_THAT(desktop.Take(), ElementsAre("move -496,399", "move 54,399", "move -46,399"));
    EXPECT_THAT(sent, IsEmpty());
}

TEST_F(GuestInputTest, SlowSpeedKeepsFractions)
{
    speed = 50;
    Enter(Side::Right, 0);
    for (int i = 0; i < 4; ++i) Move(1);
    EXPECT_THAT(desktop.Take(), ElementsAre("move 5,4", "move 6,4"));
}

// Only on Windows: the Mac app reads the speed once, when it starts.
TEST_F(GuestInputTest, SpeedChangesWithoutReconnecting)
{
    Enter(Side::Right, 0);
    Move(10);
    speed = 200;
    Move(10);
    EXPECT_THAT(desktop.Take(), ElementsAre("move 14,4", "move 34,4"));
}

TEST_F(GuestInputTest, NoticesATouchpadAfterAPause)
{
    Enter();
    Move(1);
    desktop.cursor = {600, 300};
    Move(1);
    EXPECT_THAT(desktop.Take(), ElementsAre("move 5,399", "move 6,399")) << "too soon to ask the system";

    desktop.cursor = {600, 300};
    desktop.now += 101;
    Move(1);
    EXPECT_THAT(desktop.Take(), ElementsAre("move 601,300"));
}

TEST_F(GuestInputTest, Buttons)
{
    Enter();
    for (uint8_t i = 0; i < 6; ++i)
    {
        Button(i, true);
        Button(i, false);
    }
    EXPECT_THAT(desktop.Take(), ElementsAre("left down", "left up", "right down", "right up", "middle down", "middle up",
                                            "back down", "back up", "forward down", "forward up"));
    Button(0, false);
    EXPECT_THAT(desktop.Take(), IsEmpty()) << "a release without a press";
}

TEST_F(GuestInputTest, DragDoesNotLeave)
{
    Enter();
    Button(1, true);
    Move(-900);
    Button(1, false);
    EXPECT_THAT(desktop.Take(), ElementsAre("right down", "move 0,399", "right up"));
    EXPECT_THAT(sent, IsEmpty());
}

TEST_F(GuestInputTest, Wheel)
{
    Enter();
    input.Handle(Message(MsgType::Wheel, 0, 0, -120));
    input.Handle(Message(MsgType::Wheel, 1, 0, 120));
    EXPECT_THAT(desktop.Take(), ElementsAre("wheel -120", "hwheel 120"));
}

TEST_F(GuestInputTest, Keys)
{
    Enter();
    Key(0x1E, 'A', true);
    Key(0x1E, 'A', true);
    Key(0x1E, 'A', false);
    Key(0x5B, 0x5B, true, true);
    Key(0x5B, 0x5B, false, true);
    Key(0, 0xAF, true);
    Key(0, 0xAF, false);
    EXPECT_THAT(desktop.Take(), ElementsAre("key 1E/41 down", "key 1E/41 down", "key 1E/41 up", "key 5B/5B ext down",
                                            "key 5B/5B ext up", "key 00/AF down", "key 00/AF up"));
}

TEST_F(GuestInputTest, ReleasesAKeyWhoseVirtualCodeChanged)
{
    Enter();
    Key(0x52, 0x60, true);
    Key(0x52, 0x2D, false);
    EXPECT_THAT(desktop.Take(), ElementsAre("key 52/60 down", "key 52/60 up"));
    Key(0x52, 0x2D, false);
    EXPECT_THAT(desktop.Take(), IsEmpty()) << "already released";
}

TEST_F(GuestInputTest, IgnoresImpossibleKeys)
{
    Enter();
    Key(0x100, 'A', true);
    Key(-1, 'A', true);
    Key(0x1E, 0x100, true);
    Key(0x1E, -1, true);
    EXPECT_THAT(desktop.Take(), IsEmpty());
}

TEST_F(GuestInputTest, ReleasesEverythingOnLeave)
{
    Enter();
    Key(0x38, 0xA4, true);
    Key(0x1E, 'A', true);
    Key(0x1E, 'A', true); // Auto-repeat: still one key to release.
    Button(0, true);
    desktop.Take();
    input.Handle(Message(MsgType::Leave));
    EXPECT_THAT(desktop.Take(), ElementsAre("key 38/A4 up", "key 1E/41 up", "left up"));
    input.ReleaseAll();
    EXPECT_THAT(desktop.Take(), IsEmpty()) << "released twice";
}

TEST_F(GuestInputTest, ReleasesKeysWhenTheCursorLeaves)
{
    Enter();
    Key(0x1D, 0xA2, true);
    desktop.Take();
    Move(-50);
    EXPECT_THAT(desktop.Take(), ElementsAre("key 1D/A2 up"));
    EXPECT_EQ(sent.size(), 1U);
}
}

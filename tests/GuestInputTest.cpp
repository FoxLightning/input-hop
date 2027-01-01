#include "GuestInput.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>
#include <tuple>
#include <utility>

#include "FakeDesktop.h"
#include "KeyNames.h"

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
    std::atomic<bool> swap{false};
    GuestInput input{desktop, [this](const Msg& msg) { sent.push_back(msg); }, speed, swap};

    void Enter(Side side = Side::Right, int32_t ratio = Middle)
    {
        input.Handle(Message(MsgType::Enter, static_cast<uint8_t>(side), 0, ratio));
        desktop.Take();
    }
    void Move(int32_t dx, int32_t dy = 0) { input.Handle(Message(MsgType::Move, 0, 0, dx, dy)); }
    void Button(uint8_t index, bool down) { input.Handle(Message(MsgType::Button, index, down)); }
    void Key(KeyUsage key, bool down) { input.Handle(Message(MsgType::Key, 0, down, static_cast<int32_t>(key))); }
};

TEST_F(GuestInputTest, NothingHappensBeforeEnter)
{
    Move(5);
    Button(0, true);
    Key(UsageA, true);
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
    input.Handle(Message(MsgType::Enter, 5, 0, Middle));
    Move(5);
    EXPECT_THAT(desktop.Take(), IsEmpty());
}

TEST_F(GuestInputTest, AShortcutPutsTheCursorInTheMiddle)
{
    for (const uint8_t side : {static_cast<uint8_t>(Side::Right), static_cast<uint8_t>(Side::Top), NoSide})
    {
        desktop.cursor = {300, 200};
        input.Handle(Message(MsgType::Enter, side, 1, Middle));
        Move(10);
        EXPECT_THAT(desktop.Take(), ElementsAre("move 500,400", "move 510,400"));
    }
}

TEST_F(GuestInputTest, TheEdgeReturnsTheCursorAlsoAfterAShortcut)
{
    input.Handle(Message(MsgType::Enter, static_cast<uint8_t>(Side::Right), 1, Middle));
    Move(600);
    EXPECT_THAT(sent, IsEmpty()) << "the host is on the other side";
    Move(-1100);
    ASSERT_EQ(sent.size(), 1U);
    EXPECT_EQ(sent[0].type, MsgType::Leave);
}

TEST_F(GuestInputTest, WithoutASideNoEdgeReturnsTheCursor)
{
    // It came through an edge before.
    Enter();
    input.Handle(Message(MsgType::Leave));
    input.Handle(Message(MsgType::Enter, NoSide, 0, Middle));
    for (const auto& [dx, dy] : {std::pair{-5000, 0}, {5000, 0}, {0, -5000}, {0, 5000}}) Move(dx, dy);
    EXPECT_THAT(sent, IsEmpty());
    Move(-1);
    EXPECT_THAT(desktop.Take().back(), "move 998,799") << "it is still here";
    // And the next time through an edge again.
    Enter();
    Move(-10);
    EXPECT_EQ(sent.size(), 1U);
}

// Only a shortcut leads to a client without a side, and a host with 4.1.1 or older does not say so.
TEST_F(GuestInputTest, WithoutASideTheCursorAlwaysComesToTheMiddle)
{
    input.Handle(Message(MsgType::Enter, NoSide, 0, Middle));
    EXPECT_THAT(desktop.Take(), ElementsAre("move 500,400"));
}

TEST_F(GuestInputTest, MovesAndStopsAtTheScreenEdge)
{
    Enter();
    Move(100, 10);
    Move(0, 5000);
    EXPECT_THAT(desktop.Take(), ElementsAre("move 104,409", "move 104,799"));
    EXPECT_EQ(desktop.lastStep, (ScreenPoint{0, 5000})) << "a game needs the whole movement";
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
    Key(UsageA, true);
    Key(UsageA, true);
    Key(UsageA, false);
    Key(UsageA, false);
    Key(UsageVolumeUp, true);
    Key(UsageVolumeUp, false);
    EXPECT_THAT(desktop.Take(),
                ElementsAre("key 70004 down", "key 70004 down", "key 70004 up", "key C00E9 down", "key C00E9 up"));
}

TEST_F(GuestInputTest, SwapsCtrlAndWin)
{
    swap = true;
    Enter();
    for (const KeyUsage key : {UsageLeftCtrl, UsageRightCtrl, UsageLeftWin, UsageA}) Key(key, true);
    EXPECT_THAT(desktop.Take(), ElementsAre("key 700E3 down", "key 700E7 down", "key 700E0 down", "key 70004 down"));
    input.ReleaseAll();
    EXPECT_THAT(desktop.Take(), ElementsAre("key 70004 up", "key 700E0 up", "key 700E7 up", "key 700E3 up"));
}

TEST_F(GuestInputTest, SwapsCtrlAndWinWithoutReconnecting)
{
    Enter();
    Key(UsageLeftCtrl, true);
    swap = true;
    Key(UsageA, true);
    Key(UsageA, false);
    Key(UsageLeftCtrl, false);
    EXPECT_THAT(desktop.Take(), ElementsAre("key 700E0 down", "key 70004 down", "key 70004 up", "key 700E0 up"))
        << "a held key must not change";
    Key(UsageLeftCtrl, true);
    Key(UsageLeftCtrl, false);
    EXPECT_THAT(desktop.Take(), ElementsAre("key 700E3 down", "key 700E3 up"));
}

TEST_F(GuestInputTest, IgnoresImpossibleKeys)
{
    Enter();
    for (const KeyUsage key :
         {0U, 0x0007'0000U, 0x0007'0003U, 0x0007'00E8U, 0x000C'0000U, 0x000C'0400U, 0x0001'0030U, 0xFFFF'FFFFU})
        Key(key, true);
    EXPECT_THAT(desktop.Take(), IsEmpty());
}

TEST_F(GuestInputTest, ReleasesEverythingOnLeave)
{
    Enter();
    Key(UsageLeftAlt, true);
    Key(UsageA, true);
    Key(UsageA, true); // Auto-repeat: still one key to release.
    Button(0, true);
    desktop.Take();
    input.Handle(Message(MsgType::Leave));
    EXPECT_THAT(desktop.Take(), ElementsAre("key 70004 up", "key 700E2 up", "left up"));
    input.ReleaseAll();
    EXPECT_THAT(desktop.Take(), IsEmpty()) << "released twice";
}

TEST_F(GuestInputTest, ReleasesKeysWhenTheCursorLeaves)
{
    Enter();
    Key(UsageLeftCtrl, true);
    desktop.Take();
    Move(-50);
    EXPECT_THAT(desktop.Take(), ElementsAre("key 700E0 up"));
    EXPECT_EQ(sent.size(), 1U);
}
}

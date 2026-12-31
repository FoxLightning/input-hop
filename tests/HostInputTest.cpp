#include "HostInput.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <tuple>
#include <vector>

#include "FakeCapture.h"
#include "FakeDesktop.h"

namespace
{
using testing::ElementsAre;
using testing::IsEmpty;

constexpr KeyCode A{.scan = 0x1E, .virtualCode = 'A'};
constexpr KeyCode LeftCtrl{.scan = 0x1D, .virtualCode = 0xA2}, RightCtrl{.scan = 0x1D, .virtualCode = 0xA3, .extended = true};
constexpr KeyCode LeftAlt{.scan = 0x38, .virtualCode = 0xA4}, RightAlt{.scan = 0x38, .virtualCode = 0xA5, .extended = true};
constexpr KeyCode Home{.scan = 0x47, .virtualCode = 0x24, .extended = true};

// The type and the fields that are not zero.
std::string Text(const Msg& msg)
{
    static constexpr const char* Names[] = {"?", "Hello", "Ping", "Enter", "Leave", "Move", "Button", "Wheel", "Pong", "Key"};
    std::string out = Names[static_cast<size_t>(msg.type)];
    if (msg.a) out += " a" + std::to_string(msg.a);
    if (msg.b) out += " b" + std::to_string(msg.b);
    if (msg.x) out += " x" + std::to_string(msg.x);
    if (msg.y) out += " y" + std::to_string(msg.y);
    return out;
}

class HostInputTest : public testing::Test
{
protected:
    FakeDesktop desktop;
    FakeCapture capture;
    std::vector<std::string> sent;
    std::atomic<Side> side{Side::Right};
    HostInput input{desktop, capture, [this](const Msg& msg) { sent.push_back(Text(msg)); }, side};

    std::vector<std::string> TakeSent() { return std::exchange(sent, {}); }

    void EnterRight()
    {
        ASSERT_TRUE(input.TryEnter({990, 400}, {999, 400}));
        capture.Take();
        sent.clear();
    }
};

TEST_F(HostInputTest, GoesThroughTheChosenEdge)
{
    const std::tuple<Side, Point, Point, std::string> cases[] = {
        {Side::Right, {990, 799 / 2}, {1005, 799 / 2}, "Enter x32726"},
        {Side::Left, {5, 799 / 2}, {-3, 799 / 2}, "Enter a1 x32726"},
        {Side::Top, {999 / 2, 5}, {999 / 2, -3}, "Enter a2 x32734"},
        {Side::Bottom, {999 / 2, 795}, {999 / 2, 805}, "Enter a3 x32734"},
    };
    for (const auto& [chosen, from, to, expected] : cases)
    {
        side = chosen;
        EXPECT_TRUE(input.TryEnter(from, to));
        EXPECT_TRUE(input.Remote());
        EXPECT_THAT(TakeSent(), ElementsAre(expected));
        EXPECT_THAT(capture.Take(), ElementsAre("hold"));
        input.Reset();
        capture.Take();
    }
}

TEST_F(HostInputTest, StaysAwayFromOtherEdgesAndCorners)
{
    EXPECT_FALSE(input.TryEnter({500, 400}, {600, 400}));
    EXPECT_FALSE(input.TryEnter({5, 400}, {-3, 400}));
    EXPECT_FALSE(input.TryEnter({990, 39}, {999, 39}));
    EXPECT_FALSE(input.Remote());
    EXPECT_THAT(sent, IsEmpty());
    EXPECT_THAT(capture.Take(), IsEmpty());
}

TEST_F(HostInputTest, StaysWhileAButtonIsHeld)
{
    capture.buttonDown = true;
    EXPECT_FALSE(input.TryEnter({990, 400}, {999, 400}));
    input.Toggle();
    EXPECT_FALSE(input.Remote());
    EXPECT_THAT(sent, IsEmpty());
}

TEST_F(HostInputTest, StaysWhileAGameHoldsTheCursor)
{
    capture.cursorCaptured = true;
    EXPECT_FALSE(input.TryEnter({990, 400}, {999, 400}));
    EXPECT_THAT(sent, IsEmpty());
    // The person asked for it, so the game does not matter.
    input.Toggle();
    EXPECT_TRUE(input.Remote());
}

TEST_F(HostInputTest, SideChangesWithoutReconnecting)
{
    EXPECT_FALSE(input.TryEnter({5, 400}, {0, 400}));
    side = Side::Left;
    EXPECT_TRUE(input.TryEnter({5, 400}, {0, 400}));
}

TEST_F(HostInputTest, ReturnsWhereTheGuestLeft)
{
    EnterRight();
    input.Leave(EdgeScale / 4);
    EXPECT_FALSE(input.Remote());
    EXPECT_THAT(capture.Take(), ElementsAre("release 995,199"));
    EXPECT_THAT(sent, IsEmpty()) << "the second computer already knows";

    input.Leave(0);
    EXPECT_THAT(capture.Take(), IsEmpty()) << "returned twice";
}

TEST_F(HostInputTest, ReturnsToWhereItLeftWhenTheConnectionEnds)
{
    input.Reset();
    EXPECT_THAT(capture.Take(), IsEmpty()) << "it never left";
    EnterRight();
    input.Reset();
    EXPECT_FALSE(input.Remote());
    EXPECT_THAT(capture.Take(), ElementsAre("release 995,399"));
}

TEST_F(HostInputTest, ToggleGoesToTheMiddleAndBack)
{
    input.Toggle();
    EXPECT_THAT(TakeSent(), ElementsAre("Enter x32767"));
    EXPECT_THAT(capture.Take(), ElementsAre("hold"));
    input.Toggle();
    EXPECT_THAT(TakeSent(), ElementsAre("Leave"));
    EXPECT_THAT(capture.Take(), ElementsAre("release 995,399"));
}

TEST_F(HostInputTest, SendsTheMouse)
{
    EnterRight();
    input.Move(3, -4);
    input.Move(0, 0);
    input.Button(4, true);
    input.Button(4, false);
    input.Wheel(-120, false);
    input.Wheel(120, true);
    EXPECT_THAT(sent, ElementsAre("Move x3 y-4", "Button a4 b1", "Button a4", "Wheel x-120", "Wheel a1 x120"));
}

TEST_F(HostInputTest, SendsKeys)
{
    EnterRight();
    EXPECT_FALSE(input.Key(A, true));
    EXPECT_FALSE(input.Key(A, false));
    EXPECT_FALSE(input.Key(RightCtrl, true));
    EXPECT_FALSE(input.Key({.scan = 1, .virtualCode = 256}, true));
    EXPECT_THAT(sent, ElementsAre("Key b1 x30 y65", "Key x30 y65", "Key a1 b1 x29 y163"));
}

TEST_F(HostInputTest, RecognizesCtrlAltHome)
{
    for (const KeyCode& ctrl : {LeftCtrl, RightCtrl})
    {
        for (const KeyCode& alt : {LeftAlt, RightAlt})
        {
            EnterRight();
            EXPECT_FALSE(input.Key(ctrl, true));
            EXPECT_FALSE(input.Key(Home, true)) << "without Alt";
            EXPECT_FALSE(input.Key(alt, true));
            sent.clear();
            EXPECT_TRUE(input.Key(Home, true));
            EXPECT_THAT(sent, IsEmpty()) << "Home must not reach the second computer";
            EXPECT_FALSE(input.Key(Home, false));
            input.Reset();
        }
    }
}

TEST_F(HostInputTest, ForgetsHeldKeysAfterLeaving)
{
    EnterRight();
    EXPECT_FALSE(input.Key(LeftCtrl, true));
    EXPECT_FALSE(input.Key(LeftAlt, true));
    input.Reset();
    EnterRight();
    EXPECT_FALSE(input.Key(Home, true));
}

TEST_F(HostInputTest, ReleasedCtrlDoesNotCount)
{
    EnterRight();
    EXPECT_FALSE(input.Key(LeftCtrl, true));
    EXPECT_FALSE(input.Key(LeftAlt, true));
    EXPECT_FALSE(input.Key(LeftCtrl, false));
    EXPECT_FALSE(input.Key(Home, true));
}
}

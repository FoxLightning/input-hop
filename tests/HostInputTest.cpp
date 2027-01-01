#include "HostInput.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "FakeCapture.h"
#include "FakeDesktop.h"
#include "KeyNames.h"
#include "MessageText.h"

namespace
{
using testing::ElementsAre;
using testing::IsEmpty;

// One client, on the right.
class HostInputTest : public testing::Test
{
protected:
    static constexpr uint32_t Client = 1;

    HostInputTest() { Place(Side::Right); }

    FakeDesktop desktop;
    FakeCapture capture;
    std::vector<std::string> sent;
    HostInput input{desktop, capture};

    std::vector<std::string> TakeSent() { return std::exchange(sent, {}); }
    void Place(Side side, bool swapCtrlAndWin = false)
    {
        input.SetClients({{Client, side, [this](const Msg& msg) { sent.push_back(Text(msg)); }, {}, swapCtrlAndWin}});
    }

    void EnterRight()
    {
        ASSERT_TRUE(input.TryEnter({990, 400}, {999, 400}));
        capture.Take();
        sent.clear();
    }
};

TEST_F(HostInputTest, GoesThroughTheChosenEdge)
{
    const std::tuple<Side, ScreenPoint, ScreenPoint, std::string> cases[] = {
        {Side::Right, {990, 799 / 2}, {1005, 799 / 2}, "Enter x32726"},
        {Side::Left, {5, 799 / 2}, {-3, 799 / 2}, "Enter a1 x32726"},
        {Side::Top, {999 / 2, 5}, {999 / 2, -3}, "Enter a2 x32734"},
        {Side::Bottom, {999 / 2, 795}, {999 / 2, 805}, "Enter a3 x32734"},
    };
    for (const auto& [chosen, from, to, expected] : cases)
    {
        Place(chosen);
        EXPECT_THAT(capture.sides, ElementsAre(chosen));
        EXPECT_TRUE(input.TryEnter(from, to));
        EXPECT_TRUE(input.Remote());
        EXPECT_THAT(TakeSent(), ElementsAre(expected));
        EXPECT_THAT(capture.Take(), ElementsAre("hold"));
        input.Reset();
        capture.Take();
        sent.clear();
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
    Place(Side::Left);
    EXPECT_FALSE(input.TryEnter({990, 400}, {999, 400}));
    EXPECT_TRUE(input.TryEnter({5, 400}, {0, 400}));
}

TEST_F(HostInputTest, ReturnsWhereTheGuestLeft)
{
    EnterRight();
    input.Leave(Client, EdgeScale / 4);
    EXPECT_FALSE(input.Remote());
    EXPECT_THAT(capture.Take(), ElementsAre("release 995,199"));
    EXPECT_THAT(sent, IsEmpty()) << "the second computer already knows";

    input.Leave(Client, 0);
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
    EXPECT_THAT(sent, ElementsAre("Leave")) << "it may still be connected, and has to release its keys";
}

TEST_F(HostInputTest, ToggleGoesToTheMiddleAndBack)
{
    input.Toggle();
    EXPECT_THAT(TakeSent(), ElementsAre("Enter b1 x32767"));
    EXPECT_THAT(capture.Take(), ElementsAre("hold"));
    input.Toggle();
    EXPECT_THAT(TakeSent(), ElementsAre("Leave"));
    EXPECT_THAT(capture.Take(), ElementsAre("release 500,400"));
}

TEST_F(HostInputTest, ReturnsToWhereItWasBeforeTheShortcutWhenTheConnectionEnds)
{
    desktop.cursor = {300, 200};
    input.Toggle();
    capture.Take();
    input.Reset();
    EXPECT_THAT(capture.Take(), ElementsAre("release 300,200")) << "nobody has pressed anything";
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
    EXPECT_EQ(input.Key(UsageA, true), Shortcut::None);
    EXPECT_EQ(input.Key(UsageA, false), Shortcut::None);
    EXPECT_EQ(input.Key(UsageRightCtrl, true), Shortcut::None);
    EXPECT_EQ(input.Key(NoKey, true), Shortcut::None);
    EXPECT_THAT(sent, ElementsAre("Key b1 x458756", "Key x458756", "Key b1 x458980"));
}

TEST_F(HostInputTest, SwapsCtrlAndWin)
{
    Place(Side::Right, true);
    EnterRight();
    for (const KeyUsage key : {UsageLeftCtrl, UsageRightCtrl, UsageLeftWin, UsageA})
        EXPECT_EQ(input.Key(key, true), Shortcut::None);
    EXPECT_THAT(TakeSent(), ElementsAre("Key b1 x458979", "Key b1 x458983", "Key b1 x458976", "Key b1 x458756"));

    Place(Side::Right);
    EXPECT_EQ(input.Key(UsageLeftCtrl, false), Shortcut::None);
    EXPECT_THAT(TakeSent(), ElementsAre("Key x458979")) << "a key has to be released as the same key";
    input.Reset();
    EnterRight();
    EXPECT_EQ(input.Key(UsageLeftCtrl, true), Shortcut::None);
    EXPECT_THAT(TakeSent(), ElementsAre("Key b1 x458976"));
}

TEST_F(HostInputTest, TheShortcutsStayWhereTheyAreOnTheKeyboard)
{
    Place(Side::Right, true);
    EnterRight();
    for (const KeyUsage key : {UsageLeftWin, UsageLeftAlt, UsageHome}) EXPECT_EQ(input.Key(key, true), Shortcut::None);
    EXPECT_EQ(input.Key(UsageHome, false), Shortcut::None);
    EXPECT_EQ(input.Key(UsageLeftCtrl, true), Shortcut::None);
    EXPECT_EQ(input.Key(UsageHome, true), Shortcut::Toggle);
}

TEST_F(HostInputTest, EveryClientHasItsOwnCtrlAndWin)
{
    const auto post = [this](const Msg& msg) { sent.push_back(Text(msg)); };
    input.SetClients({{1, Side::Right, post, {1}, true}, {2, Side::Top, post, {2}, false}});
    for (const char* expected : {"Key b1 x458979", "Key b1 x458976"})
    {
        input.Do(Shortcut::Next);
        TakeSent();
        EXPECT_EQ(input.Key(UsageLeftCtrl, true), Shortcut::None);
        EXPECT_THAT(TakeSent(), ElementsAre(expected));
    }
}

TEST_F(HostInputTest, RecognizesCtrlAltHome)
{
    for (const KeyUsage ctrl : {UsageLeftCtrl, UsageRightCtrl})
    {
        for (const KeyUsage alt : {UsageLeftAlt, UsageRightAlt})
        {
            EnterRight();
            EXPECT_EQ(input.Key(ctrl, true), Shortcut::None);
            EXPECT_EQ(input.Key(UsageHome, true), Shortcut::None) << "without Alt";
            EXPECT_EQ(input.Key(alt, true), Shortcut::None);
            sent.clear();
            EXPECT_EQ(input.Key(UsageHome, true), Shortcut::Toggle);
            EXPECT_THAT(sent, IsEmpty()) << "Home must not reach the second computer";
            EXPECT_EQ(input.Key(UsageHome, false), Shortcut::None);
            input.Reset();
        }
    }
}

TEST_F(HostInputTest, CtrlAltHomeWorksEveryTime)
{
    for (int i = 0; i < 2; ++i)
    {
        EnterRight();
        // The keys are released on this computer, and nobody tells HostInput.
        for (const KeyUsage key : {UsageLeftCtrl, UsageLeftAlt, UsageHome}) input.Do(input.Key(key, true));
        EXPECT_FALSE(input.Remote());
    }
}

TEST_F(HostInputTest, DoesNotLeaveAgainWhenTheScreenHasBecomeSmaller)
{
    EnterRight();
    desktop.monitors = {{0, 0, 640, 480}};
    input.Reset();
    EXPECT_THAT(capture.Take(), ElementsAre("release 635,399"));
    EXPECT_FALSE(input.TryEnter({635, 399}, {635, 402}));
}

TEST_F(HostInputTest, ForgetsHeldKeysAfterLeaving)
{
    EnterRight();
    EXPECT_EQ(input.Key(UsageLeftCtrl, true), Shortcut::None);
    EXPECT_EQ(input.Key(UsageLeftAlt, true), Shortcut::None);
    input.Reset();
    EnterRight();
    EXPECT_EQ(input.Key(UsageHome, true), Shortcut::None);
}

TEST_F(HostInputTest, ReleasedCtrlDoesNotCount)
{
    EnterRight();
    EXPECT_EQ(input.Key(UsageLeftCtrl, true), Shortcut::None);
    EXPECT_EQ(input.Key(UsageLeftAlt, true), Shortcut::None);
    EXPECT_EQ(input.Key(UsageLeftCtrl, false), Shortcut::None);
    EXPECT_EQ(input.Key(UsageHome, true), Shortcut::None);
}

// Two clients: 1 on the right, 2 above.
class TwoClientsTest : public testing::Test
{
protected:
    TwoClientsTest()
    {
        Add(1, Side::Right);
        Add(2, Side::Top);
    }

    FakeDesktop desktop;
    FakeCapture capture;
    std::vector<uint32_t> active;
    std::vector<std::string> again;
    HostInput input{desktop, capture, [this](uint32_t connection) { active.push_back(connection); }};

    void Add(uint32_t connection, std::optional<Side> side) { Add(connection, side, {static_cast<uint8_t>(connection)}); }
    void Add(uint32_t connection, std::optional<Side> side, const ClientId& id)
    {
        m_clients.push_back(
            {connection, side, [this, connection](const Msg& msg) { m_sent[connection].push_back(Text(msg)); }, id});
        input.SetClients(m_clients);
    }
    void Remove(uint32_t connection)
    {
        std::erase_if(m_clients, [&](const HostInput::Client& client) { return client.connection == connection; });
        input.SetClients(m_clients);
    }
    // Several at once, so that two can swap.
    void Place(const std::map<uint32_t, std::optional<Side>>& sides)
    {
        for (HostInput::Client& client : m_clients)
            if (const auto side = sides.find(client.connection); side != sides.end()) client.side = side->second;
        input.SetClients(m_clients);
    }
    bool GoRight() { return input.TryEnter({990, 400}, {999, 400}); }
    bool GoUp() { return input.TryEnter({500, 5}, {500, 0}); }
    std::vector<std::string> Sent(uint32_t connection) { return std::exchange(m_sent[connection], {}); }

private:
    std::vector<HostInput::Client> m_clients;
    std::map<uint32_t, std::vector<std::string>> m_sent;
};

TEST_F(TwoClientsTest, EveryEdgeLeadsToItsOwnClient)
{
    EXPECT_THAT(capture.sides, ElementsAre(Side::Right, Side::Top));
    EXPECT_FALSE(input.TryEnter({5, 400}, {0, 400})) << "nobody is on the left";

    ASSERT_TRUE(GoUp());
    input.Move(1, 2);
    EXPECT_THAT(Sent(2), ElementsAre("Enter a2 x32800", "Move x1 y2"));
    input.Leave(2, 0);
    EXPECT_THAT(capture.Take(), ElementsAre("hold", "release 4,4"));

    ASSERT_TRUE(GoRight());
    input.Move(3, 4);
    EXPECT_THAT(Sent(1), ElementsAre("Enter x32808", "Move x3 y4"));
    EXPECT_THAT(Sent(2), IsEmpty());
}

TEST_F(TwoClientsTest, StaysOnOneClientUntilItReturns)
{
    ASSERT_TRUE(GoRight());
    EXPECT_FALSE(GoUp());
    EXPECT_THAT(Sent(2), IsEmpty());
}

TEST_F(TwoClientsTest, ALateReturnDoesNotTakeTheCursorFromAnotherClient)
{
    ASSERT_TRUE(GoRight());
    input.Toggle();
    ASSERT_TRUE(GoUp());
    capture.Take();
    input.Leave(1, 0);
    EXPECT_TRUE(input.Remote());
    EXPECT_THAT(capture.Take(), IsEmpty());
}

TEST_F(TwoClientsTest, ALateReturnOfAnOldConnectionDoesNotCount)
{
    Remove(1);
    Add(3, Side::Right);
    ASSERT_TRUE(GoRight());
    input.Leave(1, 0);
    EXPECT_TRUE(input.Remote());
    EXPECT_THAT(Sent(3), ElementsAre("Enter x32808"));
}

TEST_F(TwoClientsTest, TheCursorReturnsWhenItsClientIsRemoved)
{
    ASSERT_TRUE(GoRight());
    Sent(1);
    capture.Take();
    Remove(1);
    EXPECT_FALSE(input.Remote());
    EXPECT_THAT(Sent(1), ElementsAre("Leave")) << "it may still be connected, and has to release its keys";
    EXPECT_THAT(capture.Take(), ElementsAre("release 995,399"));
    EXPECT_THAT(capture.sides, ElementsAre(Side::Top));
    EXPECT_FALSE(GoRight());
    EXPECT_TRUE(GoUp());
}

TEST_F(TwoClientsTest, TheCursorStaysWhenAnotherClientComesOrGoes)
{
    ASSERT_TRUE(GoRight());
    Sent(1);
    capture.Take();
    Remove(2);
    EXPECT_THAT(capture.sides, ElementsAre(Side::Right));
    Add(3, Side::Left);
    EXPECT_THAT(capture.sides, ElementsAre(Side::Right, Side::Left));
    input.Move(1, 1);
    EXPECT_THAT(Sent(1), ElementsAre("Move x1 y1"));
    EXPECT_THAT(capture.Take(), IsEmpty());
}

TEST_F(TwoClientsTest, TheSameComputerConnectsOnceMore)
{
    ASSERT_TRUE(GoRight());
    Sent(1);
    // The old connection is replaced by the new one at the same side, all at once.
    input.SetClients({{3, Side::Right, [this](const Msg& msg) { again.push_back(Text(msg)); }}});
    EXPECT_FALSE(input.Remote());
    EXPECT_THAT(Sent(1), ElementsAre("Leave"));
    ASSERT_TRUE(GoRight());
    EXPECT_THAT(Sent(1), IsEmpty());
    EXPECT_THAT(again, ElementsAre("Enter x32808"));
}

TEST_F(TwoClientsTest, ClientsSwapWhenTheSideIsTaken)
{
    Place({{1, Side::Top}, {2, Side::Right}});
    EXPECT_THAT(capture.sides, ElementsAre(Side::Right, Side::Top));
    ASSERT_TRUE(GoRight());
    input.Leave(2, 0);
    EXPECT_FALSE(input.Remote());
    ASSERT_TRUE(GoUp());
    EXPECT_THAT(Sent(2), ElementsAre("Enter x32808"));
    EXPECT_THAT(Sent(1), ElementsAre("Enter a2 x32800"));
}

TEST_F(TwoClientsTest, AMovedClientKeepsTheCursor)
{
    ASSERT_TRUE(GoRight());
    capture.Take();
    Place({{1, Side::Bottom}});
    EXPECT_THAT(capture.sides, ElementsAre(Side::Top, Side::Bottom));
    input.Move(1, 1);
    EXPECT_THAT(Sent(1), ElementsAre("Enter x32808", "Move x1 y1"));
    input.Leave(1, 0);
    EXPECT_THAT(capture.Take(), ElementsAre("release 4,795"));
}

TEST_F(TwoClientsTest, TellsWhoHasTheCursor)
{
    ASSERT_TRUE(GoRight());
    input.Leave(1, 0);
    ASSERT_TRUE(GoUp());
    Remove(2);
    EXPECT_THAT(active, ElementsAre(1, 0, 2, 0));
}

TEST_F(TwoClientsTest, ToggleGoesToTheLastClient)
{
    ASSERT_TRUE(GoUp());
    input.Toggle();
    Sent(2);
    input.Toggle();
    EXPECT_THAT(Sent(2), ElementsAre("Enter a2 b1 x32767"));
    input.Toggle();

    Place({{2, Side::Left}});
    Sent(2);
    input.Toggle();
    EXPECT_THAT(Sent(2), ElementsAre("Enter a1 b1 x32767")) << "also after it has moved";

    Remove(2);
    input.Toggle();
    EXPECT_THAT(Sent(1), ElementsAre("Enter b1 x32767")) << "the last one is gone";
    Remove(1);
    input.Toggle();
    EXPECT_FALSE(input.Remote()) << "nobody is there";
}

TEST_F(TwoClientsTest, ToggleFindsTheLastClientAfterItHasConnectedAgain)
{
    ASSERT_TRUE(GoUp());
    Remove(2);
    Add(3, Side::Top, {2});
    input.Toggle();
    EXPECT_THAT(Sent(3), ElementsAre("Enter a2 b1 x32767"));
}

TEST_F(TwoClientsTest, TheSystemMayCrossByItself)
{
    EXPECT_FALSE(input.Enter(Side::Left, 0)) << "nobody is there";
    EXPECT_THAT(capture.Take(), IsEmpty());
    EXPECT_TRUE(input.Enter(Side::Right, 0));
    // The system has given the cursor back without a word, and it has left once more.
    EXPECT_TRUE(input.Enter(Side::Top, 0));
    EXPECT_THAT(Sent(1), ElementsAre("Enter", "Leave"));
    EXPECT_THAT(Sent(2), ElementsAre("Enter a2"));
}

TEST_F(TwoClientsTest, SendsNothingWhileTheCursorIsHere)
{
    input.Move(1, 1);
    input.Button(0, false);
    EXPECT_EQ(input.Key(UsageA, false), Shortcut::None);
    EXPECT_THAT(Sent(1), IsEmpty());
    EXPECT_THAT(Sent(2), IsEmpty());
}

// Client 1 on the right, 2 and 3 without a side.
class ManualTest : public TwoClientsTest
{
protected:
    ManualTest()
    {
        Place({{2, {}}});
        Add(3, {});
        desktop.cursor = {300, 200};
    }

    void Press(KeyUsage key) { input.Do(input.Key(key, true)); }
    void Release(KeyUsage key) { input.Do(input.Key(key, false)); }
};

TEST_F(ManualTest, NoEdgeLeadsThere)
{
    EXPECT_THAT(capture.sides, ElementsAre(Side::Right));
    EXPECT_FALSE(GoUp());
    EXPECT_FALSE(input.Enter(Side::Top, 0));
}

TEST_F(ManualTest, TheShortcutsGoRoundAllComputers)
{
    for (int round = 1; round <= 2; ++round)
    {
        input.Do(Shortcut::Next);
        EXPECT_THAT(Sent(1), ElementsAre("Enter b1 x32767")) << round;
        input.Do(Shortcut::Next);
        EXPECT_THAT(Sent(1), ElementsAre("Leave"));
        EXPECT_THAT(Sent(2), ElementsAre("Enter a4 b1 x32767"));
        input.Do(Shortcut::Next);
        EXPECT_THAT(Sent(2), ElementsAre("Leave"));
        EXPECT_THAT(Sent(3), ElementsAre("Enter a4 b1 x32767"));
        EXPECT_THAT(capture.Take(), ElementsAre("hold")) << "between the clients the input stays caught";
        input.Do(Shortcut::Next);
        EXPECT_THAT(Sent(3), ElementsAre("Leave"));
        EXPECT_FALSE(input.Remote()) << "this computer is the first one";
        EXPECT_THAT(capture.Take(), ElementsAre("release 500,400"));
    }
}

TEST_F(ManualTest, TheShortcutsAlsoGoRoundTheOtherWay)
{
    for (const uint32_t client : {3, 2, 1})
    {
        input.Do(Shortcut::Previous);
        EXPECT_EQ(active.back(), client);
    }
    input.Do(Shortcut::Previous);
    EXPECT_FALSE(input.Remote());
    input.Do(Shortcut::Previous);
    EXPECT_EQ(active.back(), 3U);
}

TEST_F(ManualTest, FromAClientWithASide)
{
    ASSERT_TRUE(GoRight());
    capture.Take();
    input.Do(Shortcut::Next);
    EXPECT_THAT(Sent(1), ElementsAre("Enter x32808", "Leave"));
    input.Move(1, 1);
    EXPECT_THAT(Sent(2), ElementsAre("Enter a4 b1 x32767", "Move x1 y1"));
    input.Leave(1, 0);
    EXPECT_TRUE(input.Remote()) << "client 1 was too late";
    input.Toggle();
    EXPECT_THAT(capture.Take(), ElementsAre("release 500,400")) << "not where it left: a shortcut has brought it back";
    input.Toggle();
    EXPECT_THAT(Sent(2), ElementsAre("Leave", "Enter a4 b1 x32767")) << "the last one";
}

TEST_F(ManualTest, CtrlAndAltMayStayPressed)
{
    ASSERT_TRUE(GoRight());
    Press(UsageRightCtrl);
    Press(UsageLeftAlt);
    Sent(1);
    Press(UsagePageDown);
    EXPECT_THAT(Sent(1), ElementsAre("Leave")) << "Page Down must not reach a client";
    Press(UsagePageDown); // The auto-repeat.
    EXPECT_THAT(Sent(2), ElementsAre("Enter a4 b1 x32767"));
    Release(UsagePageDown);
    Press(UsagePageDown);
    EXPECT_THAT(Sent(3), ElementsAre("Enter a4 b1 x32767"));
    Release(UsagePageDown);
    Press(UsagePageUp);
    Release(UsagePageUp);
    Sent(2);
    Release(UsageLeftAlt);
    Sent(2);
    Press(UsagePageDown);
    EXPECT_THAT(Sent(2), ElementsAre("Key b1 x458830")) << "without Alt it is only a key";
}

TEST_F(ManualTest, CtrlAndAltMayBePressedBeforeLeaving)
{
    input.Do(Shortcut::Next);
    input.HeldBefore(UsageLeftCtrl, true);
    input.HeldBefore(UsageLeftAlt, true);
    EXPECT_THAT(Sent(1), ElementsAre("Enter b1 x32767")) << "the client does not get them";
    EXPECT_EQ(input.Key(UsagePageDown, true), Shortcut::Next);
    input.HeldBefore(UsageLeftCtrl, false);
    EXPECT_EQ(input.Key(UsagePageUp, true), Shortcut::None);
}

TEST_F(ManualTest, OneClientAndThisComputer)
{
    Remove(2);
    Remove(3);
    for (const Shortcut shortcut : {Shortcut::Next, Shortcut::Previous})
    {
        input.Do(shortcut);
        EXPECT_TRUE(input.Remote());
        input.Do(shortcut);
        EXPECT_FALSE(input.Remote());
    }
    Remove(1);
    input.Do(Shortcut::Next);
    EXPECT_FALSE(input.Remote()) << "nobody is there";
}

TEST_F(ManualTest, StaysWhileAButtonIsHeld)
{
    capture.buttonDown = true;
    input.Do(Shortcut::Next);
    EXPECT_FALSE(input.Remote());
}

TEST_F(ManualTest, TheOrderIsThatOfTheList)
{
    Remove(2);
    Add(2, {});
    for (const uint32_t client : {1, 3, 2})
    {
        input.Do(Shortcut::Next);
        EXPECT_EQ(active.back(), client);
    }
}

TEST_F(ManualTest, TheCursorReturnsToAScreenThatIsStillThere)
{
    desktop.cursor = {900, 700};
    input.Do(Shortcut::Next);
    capture.Take();
    desktop.monitors = {{0, 0, 640, 480}};
    Remove(1);
    EXPECT_THAT(capture.Take(), ElementsAre("release 635,475")) << "not on the edge itself";
}
}

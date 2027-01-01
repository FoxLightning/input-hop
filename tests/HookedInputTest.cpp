#include "HookedInput.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "FakeCapture.h"
#include "FakeDesktop.h"
#include "KeyNames.h"
#include "MessageText.h"

// The test plays Windows: it calls the hooks. Nothing is really caught.
namespace
{
using testing::ElementsAre;
using testing::IsEmpty;
using testing::StartsWith;

class FakeWindows final : public HookedInput::State
{
public:
    POINT cursor{500, 300};
    bool tellsCursor = true;
    std::set<int> held;
    ULONGLONG now = 100'000;

    bool ReadCursor(POINT& p) const override
    {
        if (tellsCursor) p = cursor;
        return tellsCursor;
    }
    [[nodiscard]] bool IsHeld(int virtualCode) const override { return held.contains(virtualCode); }
    [[nodiscard]] ULONGLONG NowMs() const override { return now; }
};

struct HookedKey
{
    DWORD virtualCode, scan, flags = 0;
};
constexpr HookedKey A{'A', 0x1E}, Home{VK_HOME, 0x47, LLKHF_EXTENDED}, PageDown{VK_NEXT, 0x51, LLKHF_EXTENDED};
constexpr HookedKey LeftCtrl{VK_LCONTROL, 0x1D}, RightCtrl{VK_RCONTROL, 0x1D, LLKHF_EXTENDED};
constexpr HookedKey LeftAlt{VK_LMENU, 0x38}, RightAlt{VK_RMENU, 0x38, LLKHF_EXTENDED};

std::string Down(KeyUsage key) { return "Key b1 x" + std::to_string(key); }
std::string Up(KeyUsage key) { return "Key x" + std::to_string(key); }

// The screen is 1000x800. The client stands on the right until a test moves it.
class HookedInputTest : public testing::Test
{
protected:
    static constexpr POINT Park{500, 400}, Edge{990, 400}, Outside{1003, 400};

    HookedInputTest()
    {
        capture.onHold = [this] { input.Hold(Park); };
        capture.onRelease = [this](ScreenPoint p)
        {
            input.Release({p.x, p.y});
            windows.cursor = {p.x, p.y};
        };
        Place(Side::Right);
        input.Start(host);
    }

    void Place(Side side)
    {
        host.SetClients({{1, side, [this](const Msg& msg) { sent.push_back(Text(msg)); }}});
    }

    // All three: does the event stay hidden from this computer?
    bool Mouse(WPARAM message, POINT p, DWORD data = 0, DWORD flags = 0)
    {
        MSLLHOOKSTRUCT e{};
        e.pt = p;
        e.mouseData = data;
        e.flags = flags;
        return input.Mouse(message, e);
    }
    bool Press(const HookedKey& key)
    {
        const bool hidden = Hook(key, 0);
        if (!hidden) windows.held.insert(static_cast<int>(key.virtualCode));
        return hidden;
    }
    bool Release(const HookedKey& key)
    {
        const bool hidden = Hook(key, LLKHF_UP);
        if (!hidden) windows.held.erase(static_cast<int>(key.virtualCode));
        return hidden;
    }

    void Leave()
    {
        windows.cursor = Edge;
        ASSERT_TRUE(Mouse(WM_MOUSEMOVE, Outside));
        ASSERT_TRUE(host.Remote());
        EXPECT_THAT(TakeSent(), ElementsAre(StartsWith("Enter")));
        windows.cursor = Park;
    }
    std::vector<std::string> TakeSent() { return std::exchange(sent, {}); }

    FakeWindows windows;
    FakeDesktop desktop;
    FakeCapture capture;
    std::vector<std::string> sent;
    HostInput host{desktop, capture};
    HookedInput input{windows};
    Shortcut shortcut = Shortcut::None; // From the last key.

private:
    bool Hook(const HookedKey& key, DWORD flags)
    {
        KBDLLHOOKSTRUCT e{};
        e.vkCode = key.virtualCode;
        e.scanCode = key.scan;
        e.flags = key.flags | flags;
        return input.Key(e, shortcut);
    }
};

TEST_F(HookedInputTest, ThisComputerGetsItsOwnInput)
{
    EXPECT_FALSE(Mouse(WM_MOUSEMOVE, {510, 300}));
    EXPECT_FALSE(Mouse(WM_LBUTTONDOWN, {510, 300}));
    EXPECT_FALSE(Mouse(WM_LBUTTONUP, {510, 300}));
    EXPECT_FALSE(Press(A));
    EXPECT_FALSE(Release(A));
    EXPECT_FALSE(host.Remote());
    EXPECT_THAT(sent, IsEmpty());
}

TEST_F(HookedInputTest, TheMouseGoesToTheClient)
{
    Leave();
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {503, 398}));
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {499, 400}));
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {500, 397}));
    EXPECT_THAT(TakeSent(), ElementsAre("Move x3 y-2", "Move x-1", "Move y-3"));

    const std::tuple<WPARAM, DWORD, const char*> cases[] = {
        {WM_LBUTTONDOWN, 0, "Button b1"},
        {WM_LBUTTONUP, 0, "Button"},
        {WM_RBUTTONDOWN, 0, "Button a1 b1"},
        {WM_RBUTTONUP, 0, "Button a1"},
        {WM_MBUTTONDOWN, 0, "Button a2 b1"},
        {WM_MBUTTONUP, 0, "Button a2"},
        {WM_XBUTTONDOWN, MAKELONG(0, XBUTTON1), "Button a3 b1"},
        {WM_XBUTTONUP, MAKELONG(0, XBUTTON1), "Button a3"},
        {WM_XBUTTONDOWN, MAKELONG(0, XBUTTON2), "Button a4 b1"},
        {WM_XBUTTONUP, MAKELONG(0, XBUTTON2), "Button a4"},
        {WM_MOUSEWHEEL, MAKELONG(0, 120), "Wheel x120"},
        {WM_MOUSEWHEEL, MAKELONG(0, -30), "Wheel x-30"},
        {WM_MOUSEHWHEEL, MAKELONG(0, -120), "Wheel a1 x-120"},
    };
    for (const auto& [message, data, expected] : cases)
    {
        EXPECT_TRUE(Mouse(message, Park, data)) << expected;
        EXPECT_THAT(TakeSent(), ElementsAre(expected));
    }
}

// Windows calculates an event before it calls the hook, so the cursor may have been parked in the meantime.
TEST_F(HookedInputTest, EventsFromTheEdgeAreNotAJump)
{
    for (int time = 1; time <= 2; ++time)
    {
        Leave();
        EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {995, 402}));
        EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {992, 400}));
        EXPECT_THAT(TakeSent(), ElementsAre("Move x5 y2", "Move x2")) << time;
        EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {501, 400}));
        EXPECT_THAT(TakeSent(), ElementsAre("Move x1"));
        // Nothing comes from the edge after that: this is a fast hand.
        EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {980, 400}));
        EXPECT_THAT(TakeSent(), ElementsAre("Move x480"));
        host.Reset();
        TakeSent();
    }
}

// The edge is right above the parking point.
TEST_F(HookedInputTest, LateEventsDoNotMatterAtTheTopEither)
{
    Place(Side::Top);
    windows.cursor = {500, 5};
    ASSERT_TRUE(Mouse(WM_MOUSEMOVE, {500, -3}));
    TakeSent();
    windows.cursor = Park;
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {502, 2}));
    EXPECT_THAT(TakeSent(), ElementsAre("Move x2 y-3"));
    host.Reset();
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {502, 398}));
}

TEST_F(HookedInputTest, ParkingIsNotAMovement)
{
    Leave();
    windows.cursor = Edge;
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, Park));
    EXPECT_THAT(sent, IsEmpty());
}

// The same the other way round: the cursor has come back, and then an event from the parking point arrives.
TEST_F(HookedInputTest, ALateEventDoesNotThrowTheCursorBack)
{
    Leave();
    host.Reset();
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {510, 402}));
    EXPECT_FALSE(Mouse(WM_MOUSEMOVE, {985, 402}));
    EXPECT_FALSE(Mouse(WM_LBUTTONDOWN, {510, 402}));
    windows.now += 49;
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {510, 402}));
    windows.now += 1;
    EXPECT_FALSE(Mouse(WM_MOUSEMOVE, {510, 402}));
}

TEST_F(HookedInputTest, NothingMovesWhileWindowsDoesNotTellTheCursor)
{
    windows.cursor = Edge;
    windows.tellsCursor = false;
    EXPECT_FALSE(Mouse(WM_MOUSEMOVE, Outside));
    EXPECT_FALSE(host.Remote());

    windows.tellsCursor = true;
    Leave();
    windows.tellsCursor = false;
    EXPECT_TRUE(Mouse(WM_MOUSEMOVE, {503, 398}));
    EXPECT_THAT(sent, IsEmpty());
}

// It comes from a program, perhaps from InputHop itself.
TEST_F(HookedInputTest, LeavesInventedInputAlone)
{
    windows.cursor = Edge;
    EXPECT_FALSE(Mouse(WM_MOUSEMOVE, Outside, 0, LLMHF_INJECTED));
    EXPECT_FALSE(host.Remote());
    Leave();
    EXPECT_FALSE(Mouse(WM_MOUSEMOVE, {503, 398}, 0, LLMHF_INJECTED));
    EXPECT_FALSE(Press({'A', 0x1E, LLKHF_INJECTED}));
    EXPECT_FALSE(Press({0x1FF, 0x1E}));
    EXPECT_THAT(sent, IsEmpty());
}

TEST_F(HookedInputTest, KeysGoToTheClient)
{
    Leave();
    EXPECT_TRUE(Press(A));
    EXPECT_TRUE(Press(A)) << "the auto-repeat";
    EXPECT_TRUE(Release(A));
    EXPECT_THAT(TakeSent(), ElementsAre(Down(UsageA), Down(UsageA), Up(UsageA)));

    const std::pair<HookedKey, KeyUsage> cases[] = {
        {Home, UsageHome},
        {{VK_NUMPAD7, 0x47}, KeyboardPage | 0x5F},
        {{VK_LSHIFT, 0x2A}, KeyboardPage | 0xE1},
        {{VK_RSHIFT, 0x36, LLKHF_EXTENDED}, KeyboardPage | 0xE5}, // Windows marks it so.
        {{VK_VOLUME_UP, 0}, UsageVolumeUp},
    };
    for (const auto& [key, usage] : cases)
    {
        EXPECT_TRUE(Press(key));
        EXPECT_TRUE(Release(key));
        EXPECT_THAT(TakeSent(), ElementsAre(Down(usage), Up(usage)));
    }

    EXPECT_TRUE(Press({0xFF, 0x7F})) << "an unknown key must not be typed here";
    EXPECT_THAT(sent, IsEmpty());
}

TEST_F(HookedInputTest, AltGrIsOnlyOneKey)
{
    Leave();
    EXPECT_TRUE(Press({VK_LCONTROL, 0x21D})) << "Windows has added it";
    EXPECT_TRUE(Press(RightAlt));
    EXPECT_TRUE(Release({VK_LCONTROL, 0x21D}));
    EXPECT_TRUE(Release(RightAlt));
    EXPECT_THAT(sent, ElementsAre(Down(UsageRightAlt), Up(UsageRightAlt)));
}

TEST_F(HookedInputTest, AKeyPressedHereIsReleasedHere)
{
    EXPECT_FALSE(Press(A));
    Leave();
    EXPECT_TRUE(Press(A)) << "nobody needs the auto-repeat";
    EXPECT_FALSE(Release(A));
    EXPECT_THAT(sent, IsEmpty());
    EXPECT_TRUE(Press(A));
    EXPECT_TRUE(Release(A));
    EXPECT_THAT(TakeSent(), ElementsAre(Down(UsageA), Up(UsageA)));
    host.Reset();
    EXPECT_FALSE(Press(A));
}

// Ctrl and Alt stay held all the time, and the client never hears of them.
TEST_F(HookedInputTest, TheShortcutLeadsThereAndBack)
{
    for (const auto& [ctrl, alt] : {std::pair{LeftCtrl, LeftAlt}, std::pair{RightCtrl, RightAlt}})
    {
        EXPECT_FALSE(Press(ctrl));
        EXPECT_FALSE(Press(alt));
        EXPECT_FALSE(Press(Home));
        EXPECT_EQ(shortcut, Shortcut::None) << "here Windows notices it: RegisterHotKey";
        input.Do(Shortcut::Toggle);
        EXPECT_TRUE(host.Remote());
        EXPECT_FALSE(Release(Home));
        EXPECT_THAT(TakeSent(), ElementsAre(StartsWith("Enter")));

        EXPECT_TRUE(Press(Home));
        ASSERT_EQ(shortcut, Shortcut::Toggle);
        EXPECT_TRUE(host.Remote()) << "only after the hook";
        input.Do(shortcut);
        EXPECT_FALSE(host.Remote());
        EXPECT_THAT(TakeSent(), ElementsAre("Leave"));

        // Windows has not seen the press and would take the auto-repeat for a new shortcut.
        EXPECT_TRUE(Press(Home));
        EXPECT_EQ(shortcut, Shortcut::None);
        EXPECT_FALSE(Release(Home));
        EXPECT_FALSE(Press(Home));
        EXPECT_FALSE(Release(Home));
        EXPECT_FALSE(Release(ctrl));
        EXPECT_FALSE(Release(alt));
    }
}

// Ctrl and Alt were pressed on the client, so Windows does not know that they are held, and RegisterHotKey does not work.
TEST_F(HookedInputTest, TheRingGoesOnHereWhileCtrlAndAltStayHeld)
{
    Leave();
    EXPECT_TRUE(Press(LeftCtrl));
    EXPECT_TRUE(Press(RightAlt));
    for (int round = 1; round <= 3; ++round)
    {
        EXPECT_TRUE(Press(PageDown));
        ASSERT_EQ(shortcut, Shortcut::Next) << round;
        input.Do(shortcut);
        EXPECT_FALSE(host.Remote());
        EXPECT_TRUE(Press(PageDown)) << "the auto-repeat";
        EXPECT_EQ(shortcut, Shortcut::None);
        EXPECT_FALSE(Release(PageDown));
        TakeSent();

        EXPECT_TRUE(Press(PageDown));
        ASSERT_EQ(shortcut, Shortcut::Next) << round;
        input.Do(shortcut);
        EXPECT_TRUE(host.Remote());
        EXPECT_THAT(TakeSent(), ElementsAre("Enter b1 x32767")) << "the client does not get Ctrl and Alt";
        EXPECT_TRUE(Release(PageDown));
    }
}

// Whoever holds Page Down a little longer must not go past a computer.
TEST_F(HookedInputTest, TheAutoRepeatOfAShortcutFromHereDoesNotGoOn)
{
    Leave();
    for (const HookedKey& key : {LeftCtrl, LeftAlt, PageDown}) Press(key);
    input.Do(shortcut);
    ASSERT_FALSE(host.Remote());
    Release(PageDown);
    Press(PageDown);
    ASSERT_EQ(shortcut, Shortcut::Next);
    input.Do(shortcut);
    ASSERT_TRUE(host.Remote());
    TakeSent();
    for (int i = 0; i < 3; ++i)
    {
        EXPECT_TRUE(Press(PageDown));
        EXPECT_EQ(shortcut, Shortcut::None);
    }
    EXPECT_THAT(sent, IsEmpty());
    EXPECT_TRUE(Release(PageDown));
    EXPECT_TRUE(Press(PageDown));
    EXPECT_EQ(shortcut, Shortcut::Next) << "a new press counts";
}

TEST_F(HookedInputTest, CtrlAndAltThatAreReleasedHereDoNotCount)
{
    for (const HookedKey& released : {LeftCtrl, LeftAlt})
    {
        Leave();
        for (const HookedKey& key : {LeftCtrl, LeftAlt, PageDown}) Press(key);
        input.Do(shortcut);
        ASSERT_FALSE(host.Remote());
        EXPECT_FALSE(Release(PageDown));
        EXPECT_FALSE(Release(released));
        EXPECT_FALSE(Press(PageDown));
        EXPECT_EQ(shortcut, Shortcut::None);
        for (const HookedKey& key : {LeftCtrl, LeftAlt, PageDown}) EXPECT_FALSE(Release(key));
        TakeSent();
    }
}

// The lock screen does not tell the hook about a release.
TEST_F(HookedInputTest, TypingHereEndsAShortcutWhoseReleaseWasMissed)
{
    Leave();
    for (const HookedKey& key : {LeftCtrl, LeftAlt, Home}) Press(key);
    input.Do(shortcut);
    EXPECT_FALSE(Release(Home));
    EXPECT_FALSE(Press(A));
    EXPECT_FALSE(Release(A));
    EXPECT_FALSE(Press(PageDown));
    EXPECT_EQ(shortcut, Shortcut::None);
}

// Ctrl+Alt+Del on a client: the hook does not see that Ctrl and Alt are released on the secure screen.
TEST_F(HookedInputTest, AfterAnEdgeAMissedReleaseMakesNoShortcut)
{
    for (const HookedKey& key : {Home, PageDown})
    {
        Leave();
        EXPECT_TRUE(Press(LeftCtrl));
        EXPECT_TRUE(Press(LeftAlt));
        host.Leave(1, 30'000);
        ASSERT_FALSE(host.Remote());
        EXPECT_FALSE(Press(key));
        EXPECT_EQ(shortcut, Shortcut::None);
        EXPECT_FALSE(Release(key));
        TakeSent();
        windows.now += 1000;
    }
}

// Windows sees the auto-repeat of a Ctrl that was pressed on the client, so on the next visit there it gets the release.
TEST_F(HookedInputTest, AReleaseThatWindowsGetsCountsToo)
{
    Leave();
    for (const HookedKey& key : {LeftAlt, LeftCtrl, Home}) Press(key);
    input.Do(shortcut);
    ASSERT_FALSE(host.Remote());
    Release(Home);
    Release(LeftAlt);
    EXPECT_FALSE(Press(LeftCtrl));
    input.Do(Shortcut::Toggle);
    ASSERT_TRUE(host.Remote());
    EXPECT_FALSE(Release(LeftCtrl));

    // There and back with the right Ctrl.
    for (const HookedKey& key : {RightCtrl, LeftAlt, Home}) Press(key);
    ASSERT_EQ(shortcut, Shortcut::Toggle);
    input.Do(shortcut);
    for (const HookedKey& key : {Home, LeftAlt, RightCtrl}) Release(key);
    input.Do(Shortcut::Toggle);
    ASSERT_TRUE(host.Remote());
    EXPECT_TRUE(Press(LeftAlt));
    EXPECT_TRUE(Press(Home));
    EXPECT_EQ(shortcut, Shortcut::None) << "nobody holds Ctrl";
}

TEST_F(HookedInputTest, TheClientGetsCtrlAndAltThatWerePressedThere)
{
    Leave();
    EXPECT_TRUE(Press(LeftCtrl));
    EXPECT_TRUE(Press(LeftAlt));
    EXPECT_TRUE(Press(Home));
    EXPECT_EQ(shortcut, Shortcut::Toggle);
    EXPECT_THAT(sent, ElementsAre(Down(UsageLeftCtrl), Down(UsageLeftAlt)));
}

// The person lets go of everything and works there. The keys that were held at the start do not count any more.
TEST_F(HookedInputTest, TheShortcutLeadsBackMuchLater)
{
    EXPECT_FALSE(Press(LeftCtrl));
    EXPECT_FALSE(Press(LeftAlt));
    input.Do(Shortcut::Toggle);
    EXPECT_FALSE(Release(LeftAlt));
    EXPECT_FALSE(Release(LeftCtrl));
    EXPECT_TRUE(Press(LeftCtrl));
    EXPECT_TRUE(Press(LeftAlt));
    EXPECT_TRUE(Press(Home));
    EXPECT_EQ(shortcut, Shortcut::Toggle);
}

TEST_F(HookedInputTest, NoticesAReleaseThatTheHookHasNotSeen)
{
    EXPECT_FALSE(Press(LeftCtrl));
    EXPECT_FALSE(Press(LeftAlt));
    input.Do(Shortcut::Toggle);
    TakeSent();
    windows.held.erase(VK_LMENU);
    EXPECT_TRUE(Press(Home));
    EXPECT_EQ(shortcut, Shortcut::None);
    EXPECT_THAT(sent, ElementsAre(Down(UsageHome)));
}

TEST_F(HookedInputTest, ANewStartForgetsTheShortcut)
{
    Leave();
    Press(LeftCtrl);
    Press(LeftAlt);
    Press(Home);
    input.Do(shortcut);
    ASSERT_FALSE(host.Remote());
    EXPECT_TRUE(Press(Home));
    input.Start(host);
    EXPECT_FALSE(Press(Home)) << "nobody has seen the release";
}
}

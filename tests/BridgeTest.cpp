#include "Bridge.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>

#include "Computers.h"
#include "KeyNames.h"

// Both computers inside one test, with an invented mouse and invented screens.
namespace
{
using namespace std::chrono_literals;
using testing::ElementsAre;
using testing::IsEmpty;

class BridgeTest : public ComputersTest
{
protected:
    void StartHost() { hostComputer.StartAsHost(master); }
    void StartGuest(const Key256& key) { guestComputer.StartAsClient(key, 1); }
    // Does what comes from the other threads until the clients stand there.
    bool WaitForSide(Side side)
    {
        return WaitFor(
            [&]
            {
                hostCapture.RunTasks();
                return hostCapture.host && hostCapture.sides == std::vector{side};
            });
    }

    Computer hostComputer{port}, guestComputer{port};
    FakeDesktop& guestDesktop = guestComputer.desktop;
    FakeCapture &hostCapture = hostComputer.capture, &guestCapture = guestComputer.capture;
    StatusLog &hostStatus = hostComputer.status, &guestStatus = guestComputer.status;
    Bridge &host = hostComputer.bridge, &guest = guestComputer.bridge;
};

TEST_F(BridgeTest, TheCursorGoesThereAndBack)
{
    StartHost();
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return hostStatus.Has(Status::Connected) && guestStatus.Has(Status::Connected); }));

    HostInput& input = *hostCapture.host;
    ASSERT_TRUE(input.TryEnter({990, 399}, {999, 399}));
    input.Move(100, 0);
    input.Button(0, true);
    input.Button(0, false);
    input.Move(-500, 0);
    EXPECT_TRUE(WaitFor(
        [&]
        {
            hostCapture.RunTasks();
            return !input.Remote();
        }));

    guest.Stop();
    host.Stop();
    // The place along the edge is rounded down on each computer.
    EXPECT_THAT(hostCapture.Take(), ElementsAre("hold", "release 995,397"));
    EXPECT_THAT(guestDesktop.Take(), ElementsAre("move 4,398", "move 104,398", "left down", "left up"));
    EXPECT_EQ(guestCapture.host, nullptr) << "the second computer catches nothing";
    EXPECT_TRUE(hostStatus.Has(Status::Stopped));
}

TEST_F(BridgeTest, ReleasesHeldKeysWhenTheHostStops)
{
    StartHost();
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return hostStatus.Has(Status::Connected) && guestStatus.Has(Status::Connected); }));
    HostInput& input = *hostCapture.host;
    input.Enter(Side::Right, 0);
    EXPECT_EQ(input.Key(UsageA, true), Shortcut::None);
    std::this_thread::sleep_for(200ms);
    host.Stop();
    guest.Stop();
    EXPECT_THAT(guestDesktop.Take(), ElementsAre("move 4,4", "key 70004 down", "key 70004 up"));
}

TEST_F(BridgeTest, TakesOverNewSettingsWhileConnected)
{
    StartHost();
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return hostStatus.Has(Status::Connected) && guestStatus.Has(Status::Connected); }));
    ASSERT_TRUE(WaitForSide(Side::Right));
    Settings changed;
    changed.speedPercent = 200;
    changed.swapCtrlAndWin = true;
    guest.Update(changed);
    changed.side = Side::Left;
    host.Update(changed);
    ASSERT_TRUE(WaitForSide(Side::Left));

    HostInput& input = *hostCapture.host;
    ASSERT_TRUE(input.TryEnter({9, 0}, {0, 399}));
    input.Move(-100, 0);
    EXPECT_EQ(input.Key(UsageLeftCtrl, true), Shortcut::None);
    EXPECT_EQ(input.Key(UsageLeftCtrl, false), Shortcut::None);
    std::this_thread::sleep_for(200ms);
    host.Stop();
    guest.Stop();
    EXPECT_THAT(guestDesktop.Take(), ElementsAre("move 995,398", "move 795,398", "key 700E3 down", "key 700E3 up"));
}

TEST_F(BridgeTest, TakesOverASideThatChangesDuringTheStart)
{
    hostCapture.beforeStart = [this]
    {
        Settings changed;
        changed.side = Side::Top;
        host.Update(changed);
    };
    StartHost();
    StartGuest(master);
    EXPECT_TRUE(WaitForSide(Side::Top));
    host.Stop();
}

TEST_F(BridgeTest, TheNextConnectionStartsAtTheNewSide)
{
    StartHost();
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return hostCapture.host != nullptr; }));
    HostInput& input = *hostCapture.host;
    input.Enter(Side::Right, 0);
    guest.Stop();
    ASSERT_TRUE(WaitFor(
        [&]
        {
            hostCapture.RunTasks();
            return hostCapture.host == nullptr;
        }));
    EXPECT_FALSE(input.Remote()) << "the cursor comes back when the client is gone";

    Settings changed;
    changed.side = Side::Top;
    host.Update(changed);
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return hostCapture.host != nullptr; }));
    EXPECT_FALSE(input.TryEnter({990, 399}, {999, 399}));
    EXPECT_TRUE(input.TryEnter({500, 9}, {500, 0}));
    host.Stop();
    EXPECT_THAT(hostCapture.sides, IsEmpty()) << "nobody is there any more";
}

TEST_F(BridgeTest, StopsAtOnceWhileLookingForAName)
{
    Settings settings;
    settings.isHost = false;
    settings.address = L"no-such-computer-here";
    const auto start = std::chrono::steady_clock::now();
    guest.Start(settings, master);
    guest.Stop();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
}

TEST_F(BridgeTest, BothSidesNoticeAnotherCode)
{
    Key256 other = master;
    other[0] ^= 1;
    StartHost();
    StartGuest(other);
    EXPECT_TRUE(WaitFor([&] { return hostStatus.Has(Status::WrongCode) && guestStatus.Has(Status::WrongCode); }));
    EXPECT_EQ(hostCapture.host, nullptr);
}

TEST_F(BridgeTest, SaysThatTheMouseCannotBeCaptured)
{
    hostCapture.allowed = false;
    StartHost();
    StartGuest(master);
    EXPECT_TRUE(WaitFor([&] { return hostStatus.Has(Status::HookFailed); }));
}

TEST_F(BridgeTest, SaysThatThePortIsBusy)
{
    const Socket busy = Listen(port, ThisComputer);
    ASSERT_NE(busy, NoSocket);
    StartHost();
    EXPECT_TRUE(WaitFor([&] { return hostStatus.Has(Status::PortBusy); }));
    Close(busy);
}
}

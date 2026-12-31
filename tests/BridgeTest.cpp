#include "Bridge.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "FakeCapture.h"
#include "FakeDesktop.h"
#include "KeyNames.h"
#include "Loopback.h"

// Both computers inside one test, with an invented mouse and invented screens.
namespace
{
using namespace std::chrono_literals;
using testing::ElementsAre;
using testing::IsEmpty;

bool WaitFor(const std::function<bool()>& ready)
{
    for (int i = 0; i < 500 && !ready(); ++i) std::this_thread::sleep_for(10ms);
    return ready();
}

class StatusLog
{
public:
    void Add(Status s)
    {
        const std::scoped_lock lock(m_mutex);
        m_all.push_back(s);
    }
    bool Has(Status s)
    {
        const std::scoped_lock lock(m_mutex);
        return std::ranges::find(m_all, s) != m_all.end();
    }

private:
    std::mutex m_mutex;
    std::vector<Status> m_all;
};

class BridgeTest : public LoopbackTest
{
protected:
    BridgeTest() { master.fill(7); }

    static uint16_t FreePort()
    {
        uint16_t port = 0;
        Close(ListenAnywhere(port));
        return port;
    }

    void StartHost() { host.Start(Settings{}, master); }
    void StartGuest(const Key256& key)
    {
        Settings settings;
        settings.isHost = false;
        settings.address = L"127.0.0.1";
        guest.Start(settings, key);
    }

    Key256 master{};
    const uint16_t port = FreePort();
    FakeDesktop hostDesktop, guestDesktop;
    FakeCapture hostCapture, guestCapture;
    StatusLog hostStatus, guestStatus;
    Bridge host{hostDesktop, hostCapture, [this](Status s) { hostStatus.Add(s); }, port, ThisComputer};
    Bridge guest{guestDesktop, guestCapture, [this](Status s) { guestStatus.Add(s); }, port};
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
    hostCapture.RunTasks();
    EXPECT_THAT(hostCapture.sides, ElementsAre(Side::Right));
    Settings changed;
    changed.speedPercent = 200;
    changed.swapCtrlAndWin = true;
    guest.Update(changed);
    changed.side = Side::Left;
    host.Update(changed);
    hostCapture.RunTasks();
    EXPECT_THAT(hostCapture.sides, ElementsAre(Side::Left));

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
    ASSERT_TRUE(WaitFor([&] { return hostStatus.Has(Status::Connected); }));
    hostCapture.RunTasks();
    EXPECT_THAT(hostCapture.sides, ElementsAre(Side::Top));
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
    ASSERT_TRUE(WaitFor([&] { return hostCapture.host == nullptr; }));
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

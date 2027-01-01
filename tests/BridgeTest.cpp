#include "Bridge.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>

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
    // When the test itself plays the host.
    static Socket TakeGuest(Socket listener)
    {
        Ip4 peer = 0;
        if (WaitReadable(listener, 5000)) return AcceptLocal(listener, peer);
        ADD_FAILURE() << "the client does not come";
        return NoSocket;
    }
    // The host stops after the client was connected for long enough.
    void LoseAFineConnection()
    {
        StartHost();
        // Otherwise the client may be faster, and its first attempt fails.
        ASSERT_TRUE(WaitFor([&] { return hostStatus.Has(Status::Waiting); }));
        StartGuest(master);
        ASSERT_TRUE(WaitFor([&] { return guestStatus.Has(Status::Connected); }));
        std::this_thread::sleep_for(2500ms);
        host.Stop();
    }
    // The test is a host that ends the connection after this time. True if the client comes again within a second.
    bool ComesBackAfter(std::chrono::milliseconds time)
    {
        const Socket listener = Listen(port, ThisComputer);
        StartGuest(master);
        Link link;
        ClientInfo client;
        std::thread end;
        link.Run(
            TakeGuest(listener), master, true, client,
            [&]
            {
                end = std::thread(
                    [&]
                    {
                        std::this_thread::sleep_for(time);
                        link.Interrupt();
                    });
            },
            [](const Msg&) {});
        EXPECT_TRUE(end.joinable()) << "the client did not connect";
        if (end.joinable()) end.join();
        const bool back = WaitReadable(listener, 1000);
        Close(listener);
        return back;
    }
    void ExpectToStopAtOnce()
    {
        const auto start = std::chrono::steady_clock::now();
        guest.Stop();
        EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
        EXPECT_EQ(guestStatus.Last(), Status::Stopped);
    }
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
    guest.Update(changed);
    host.Host().SetSwap({1}, true);
    host.Host().Place({1}, Side::Left);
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
    hostCapture.beforeStart = [this] { host.Host().Place({1}, Side::Top); };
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

    host.Host().Place({1}, Side::Top);
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return hostCapture.host != nullptr; }));
    EXPECT_FALSE(input.TryEnter({990, 399}, {999, 399}));
    EXPECT_TRUE(input.TryEnter({500, 9}, {500, 0}));
    host.Stop();
    EXPECT_THAT(hostCapture.sides, IsEmpty()) << "nobody is there any more";
}

TEST_F(BridgeTest, StopsAtOnceWhileLookingForAName)
{
    guestComputer.StartAsClient(master, 1, L"no-such-computer-here");
    ASSERT_TRUE(WaitFor([&] { return guestStatus.Has(Status::Connecting); }));
    std::this_thread::sleep_for(50ms); // Otherwise Stop comes before the search.
    ExpectToStopAtOnce();
}

// Windows needs about two seconds to find out that nobody listens. Other systems know it at once.
TEST_F(BridgeTest, StopsAtOnceWhileConnecting)
{
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return guestStatus.Has(Status::Connecting); }));
    std::this_thread::sleep_for(50ms);
    ExpectToStopAtOnce();
}

TEST_F(BridgeTest, LooksForTheNameAgain)
{
    // No part of a name is longer than 63 characters, so the system says no without asking the network.
    guestComputer.StartAsClient(master, 1, std::wstring(70, L'x'));
    EXPECT_TRUE(WaitFor([&] { return guestStatus.Count(Status::HostNotFound) == 2; }));
    ExpectToStopAtOnce();
}

TEST_F(BridgeTest, ConnectsWhenTheHostStartsLater)
{
    StartGuest(master);
    ASSERT_TRUE(WaitFor([&] { return guestStatus.Has(Status::Unreachable); }));
    StartHost();
    EXPECT_TRUE(WaitFor([&] { return guestStatus.Last() == Status::Connected; }));
}

TEST_F(BridgeTest, WaitsBeforeTheNextAttempt)
{
    guestComputer.StartAsClient(master, 1, L"0.0.0.0"); // Every system refuses it at once.
    ASSERT_TRUE(WaitFor([&] { return guestStatus.Has(Status::Unreachable); }));
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(guestStatus.Count(Status::Unreachable), 1);
}

TEST_F(BridgeTest, ComesBackAtOnceAfterALostConnection) { EXPECT_TRUE(ComesBackAfter(2500ms)); }

// For example after an update. Nothing is wrong, so the window must not say so.
TEST_F(BridgeTest, WaitsQuietlyWhileTheHostStartsAgain)
{
    ASSERT_NO_FATAL_FAILURE(LoseAFineConnection());
    std::this_thread::sleep_for(300ms);
    StartHost();
    EXPECT_TRUE(WaitFor([&] { return guestStatus.Count(Status::Connected) == 2; }));
    EXPECT_FALSE(guestStatus.Has(Status::Unreachable));
}

TEST_F(BridgeTest, SaysSoWhenTheHostStaysAway)
{
    ASSERT_NO_FATAL_FAILURE(LoseAFineConnection());
    const auto lost = std::chrono::steady_clock::now();
    const auto said = [&] { return guestStatus.Has(Status::Unreachable); };
    EXPECT_TRUE(WaitFor(said) || WaitFor(said));
    EXPECT_GE(std::chrono::steady_clock::now() - lost, 4500ms) << "an update of the host takes a few seconds";
}

TEST_F(BridgeTest, PausesBetweenTheAttemptsWhileTheHostIsAway)
{
    ASSERT_NO_FATAL_FAILURE(LoseAFineConnection());
    const auto lost = std::chrono::steady_clock::now();
    // The first attempt finds nobody, and the next one comes half a second after it.
    std::this_thread::sleep_for(400ms);
    const Socket listener = Listen(port, ThisComputer);
    EXPECT_TRUE(WaitReadable(listener, 4000));
    EXPECT_GE(std::chrono::steady_clock::now() - lost, 450ms);
    Close(listener);
}

TEST_F(BridgeTest, DoesNotComeBackAtOnceIfItWasThrownOut) { EXPECT_FALSE(ComesBackAfter(0ms)); }

// The host is InputHop 3.0.0, whose protocol version is '3'. Somebody may be updating it, so the client tries again.
TEST_F(BridgeTest, SaysThatTheHostHasAnotherVersion)
{
    const Socket listener = Listen(port, ThisComputer);
    ASSERT_NE(listener, NoSocket);
    StartGuest(master);
    const Socket old = TakeGuest(listener);
    const uint8_t greeting[20] = {'M', 'B', 'R', '3'};
    EXPECT_TRUE(SendAll(old, greeting, sizeof(greeting)));
    EXPECT_TRUE(WaitFor([&] { return guestStatus.Last() == Status::WrongVersion; }));
    Close(TakeGuest(listener));
    Close(old);
    Close(listener);
}

TEST_F(BridgeTest, AnotherProgramIsNotAHost)
{
    const Socket listener = Listen(port, ThisComputer);
    ASSERT_NE(listener, NoSocket);
    StartGuest(master);
    const Socket other = TakeGuest(listener);
    const std::string answer = "HTTP/1.1 400 Bad Request\r\n\r\n";
    EXPECT_TRUE(SendAll(other, answer.data(), answer.size()));
    EXPECT_TRUE(WaitFor([&] { return guestStatus.Last() == Status::Unreachable; }));
    EXPECT_FALSE(guestStatus.Has(Status::Connected));
    Close(other);
    Close(listener);
}

TEST_F(BridgeTest, BothSidesNoticeAnotherCode)
{
    Key256 other = master;
    other[0] ^= 1;
    StartHost();
    StartGuest(other);
    EXPECT_TRUE(WaitFor([&] { return hostStatus.Has(Status::WrongCode) && guestStatus.Has(Status::WrongCode); }));
    EXPECT_EQ(hostCapture.host, nullptr);
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(guestStatus.Count(Status::WrongCode), 1) << "it must not flood the host";
}

TEST_F(BridgeTest, SaysThatTheMouseCannotBeCaptured)
{
    hostCapture.allowed = false;
    StartHost();
    StartGuest(master);
    EXPECT_TRUE(WaitFor([&] { return hostStatus.Has(Status::HookFailed); }));
}

// After an update the version before may still have it.
TEST_F(BridgeTest, WaitsForABusyPort)
{
    const Socket busy = Listen(port, ThisComputer);
    ASSERT_NE(busy, NoSocket);
    StartHost();
    EXPECT_TRUE(WaitFor([&] { return hostStatus.Has(Status::PortBusy); }));
    Close(busy);
    EXPECT_TRUE(WaitFor([&] { return hostStatus.Last() == Status::Waiting; }));
}
}

#include "HostServer.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Computers.h"
#include "KeyNames.h"

// One host and several clients, connected through the network of this computer.
namespace
{
using namespace std::chrono_literals;
using testing::ElementsAre;
using testing::IsEmpty;

class HostServerTest : public ComputersTest
{
protected:
    void SetUp() override
    {
        host.StartAsHost(master);
        ASSERT_TRUE(WaitFor([&] { return host.status.Has(Status::Waiting); }));
    }

    HostServer& Server() { return host.bridge.Host(); }
    // The number of the client, its side, and what else there is to say.
    std::vector<std::string> Clients()
    {
        std::vector<std::string> out;
        for (const ClientState& c : Server().Clients())
        {
            std::string text = std::to_string(c.client.id[0]) + " ";
            text += c.client.side ? std::vector{"right", "left", "top", "bottom"}[static_cast<size_t>(*c.client.side)] : "manual";
            if (c.connected) text += " connected";
            if (c.active) text += " active";
            if (c.client.stopped) text += " stopped";
            out.push_back(text);
        }
        return out;
    }
    // The test is the thread of the events, so it has to do what comes from the others.
    template <class... Texts>
    void Expect(const Texts&... texts)
    {
        const auto matches = [&]
        {
            host.capture.RunTasks();
            return Clients() == std::vector<std::string>{texts...};
        };
        WaitFor(matches);
        EXPECT_THAT(Clients(), ElementsAre(texts...));
    }
    void ExpectSides(const std::vector<Side>& sides)
    {
        EXPECT_TRUE(WaitFor(
            [&]
            {
                host.capture.RunTasks();
                return host.capture.host && host.capture.sides == sides;
            }));
    }
    void ConnectBoth()
    {
        first.StartAsClient(master, 1);
        Expect("1 right connected");
        second.StartAsClient(master, 2);
        Expect("1 right connected", "2 left connected");
        ExpectSides({Side::Right, Side::Left});
    }
    HostInput& Input() { return *host.capture.host; }
    bool GoRight() { return Input().TryEnter({990, 399}, {999, 399}); }
    bool GoLeft() { return Input().TryEnter({9, 399}, {0, 399}); }

    static ClientId Id(uint8_t n) { return {n}; }

    Computer host{port}, first{port}, second{port};
};

TEST_F(HostServerTest, EveryClientGetsItsOwnInput)
{
    ConnectBoth();
    ASSERT_TRUE(GoRight());
    EXPECT_THAT(Clients(), ElementsAre("1 right connected active", "2 left connected"));
    Input().Move(100, 0);
    Input().Toggle();
    ASSERT_TRUE(GoLeft());
    EXPECT_THAT(Clients(), ElementsAre("1 right connected", "2 left connected active"));
    Input().Move(-200, 0);
    // Otherwise the two movements may become one.
    Input().Button(0, true);
    Input().Button(0, false);
    // The client itself returns the cursor.
    Input().Move(900, 0);
    Expect("1 right connected", "2 left connected");
    EXPECT_FALSE(Input().Remote());
    host.bridge.Stop();
    first.bridge.Stop();
    second.bridge.Stop();
    EXPECT_THAT(first.desktop.Take(), ElementsAre("move 4,398", "move 104,398"));
    EXPECT_THAT(second.desktop.Take(), ElementsAre("move 995,398", "move 795,398", "left down", "left up"));
    EXPECT_THAT(Clients(), ElementsAre("1 right", "2 left")) << "they stay in the list";
}

TEST_F(HostServerTest, EveryClientHasItsOwnRate)
{
    ConnectBoth();
    Server().SetRate(Id(2), 30);
    std::this_thread::sleep_for(200ms); // Until Run has seen it.
    // How many movements per second the mouse makes does not matter, only how many arrive.
    const auto move = [this]
    {
        const auto start = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - start < 300ms)
        {
            Input().Move(0, 1);
            std::this_thread::sleep_for(1ms);
        }
        return std::chrono::steady_clock::now() - start;
    };
    ASSERT_TRUE(GoRight());
    move();
    Input().Toggle();
    ASSERT_TRUE(GoLeft());
    const auto time = move();
    host.bridge.Stop();
    first.bridge.Stop();
    second.bridge.Stop();
    const size_t fast = first.desktop.Take().size(), slow = second.desktop.Take().size();
    EXPECT_GT(fast, slow);
    EXPECT_GT(slow, 1U);
    EXPECT_LE(slow, static_cast<size_t>(time / 33ms + 3));
}

TEST_F(HostServerTest, KnowsTheAddressWhileAClientIsConnected)
{
    first.StartAsClient(master, 1);
    Expect("1 right connected");
    EXPECT_EQ(Server().Clients().front().address, ThisComputer);
    first.bridge.Stop();
    Expect("1 right");
    EXPECT_EQ(Server().Clients().front().address, 0U);
}

TEST_F(HostServerTest, TheOthersStayWhenOneGoes)
{
    ConnectBoth();
    ASSERT_TRUE(GoLeft());
    first.bridge.Stop();
    Expect("1 right", "2 left connected active");
    ExpectSides({Side::Left});
    EXPECT_TRUE(Input().Remote());
    EXPECT_EQ(host.status.Last(), Status::Connected);
    second.bridge.Stop();
    Expect("1 right", "2 left");
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::Waiting; }));
    EXPECT_EQ(host.capture.host, nullptr) << "nothing is caught without clients";
}

TEST_F(HostServerTest, ClientsSwapWhileTheyAreConnected)
{
    ConnectBoth();
    Server().Place(Id(1), Side::Left);
    Expect("1 left connected", "2 right connected");
    std::this_thread::sleep_for(150ms);
    host.capture.RunTasks();
    ASSERT_TRUE(GoLeft());
    EXPECT_THAT(Clients(), ElementsAre("1 left connected active", "2 right connected"));
}

TEST_F(HostServerTest, AStoppedClientStaysConnected)
{
    ConnectBoth();
    ASSERT_TRUE(GoRight());
    Server().SetStopped(Id(1), true);
    Expect("1 right connected stopped", "2 left connected");
    ExpectSides({Side::Left});
    EXPECT_FALSE(Input().Remote()) << "the cursor comes back";
    EXPECT_FALSE(GoRight());

    Server().SetStopped(Id(2), true);
    EXPECT_TRUE(WaitFor([&] { return host.capture.host == nullptr; })) << "there is nowhere to go";
    EXPECT_EQ(host.status.Last(), Status::Connected);
    Server().SetStopped(Id(1), false);
    ExpectSides({Side::Right});
    EXPECT_TRUE(GoRight());
    EXPECT_EQ(first.status.Last(), Status::Connected);
    EXPECT_FALSE(first.status.Has(Status::Unreachable));
}

// Then the capture ends too, and still the client has to hear that the cursor has gone.
TEST_F(HostServerTest, TheLastClientReleasesItsKeysWhenItIsStopped)
{
    first.StartAsClient(master, 1);
    ExpectSides({Side::Right});
    ASSERT_TRUE(GoRight());
    EXPECT_EQ(Input().Key(UsageA, true), Shortcut::None);
    Input().Button(0, true);
    Server().SetStopped(Id(1), true);
    ASSERT_TRUE(WaitFor([&] { return host.capture.host == nullptr; }));
    EXPECT_EQ(first.status.Last(), Status::Connected);

    // The second visit shows that they were released before it, and not at the end of the connection.
    Server().SetStopped(Id(1), false);
    ExpectSides({Side::Right});
    ASSERT_TRUE(GoRight());
    Input().Move(-100, 0);
    Expect("1 right connected");
    host.bridge.Stop();
    first.bridge.Stop();
    EXPECT_THAT(first.desktop.Take(),
                ElementsAre("move 4,398", "key 70004 down", "left down", "key 70004 up", "left up", "move 4,398"));
}

TEST_F(HostServerTest, ALateReturnDoesNotTakeTheCursorFromAnotherClient)
{
    ConnectBoth();
    ASSERT_TRUE(GoRight());
    Input().Move(-100, 0);
    // The client has returned the cursor, but the thread of the events has not heard it yet.
    std::this_thread::sleep_for(200ms);
    Input().Toggle();
    ASSERT_TRUE(GoLeft());
    host.capture.RunTasks();
    EXPECT_TRUE(Input().Remote());
}

TEST_F(HostServerTest, TheFirstClientGetsTheSideFromTheSettings)
{
    host.bridge.Stop();
    Settings settings;
    settings.side = Side::Left;
    host.bridge.Start(settings, master);
    first.StartAsClient(master, 1);
    Expect("1 left connected");
    // Another start does not move a client that has got another place since then.
    Server().Place(Id(1), Side::Top);
    host.bridge.Stop();
    host.bridge.Start(settings, master);
    Expect("1 top connected");
}

TEST_F(HostServerTest, TheWindowHearsWhatItHasToStore)
{
    first.StartAsClient(master, 1);
    EXPECT_TRUE(WaitFor([&] { return host.news == 1; }));
    Server().Place(Id(1), Side::Top);
    EXPECT_EQ(host.news, 2);
    Server().Place(Id(1), Side::Top);
    EXPECT_EQ(host.news, 2) << "nothing has changed";
}

TEST_F(HostServerTest, MeasuresThePing)
{
    first.StartAsClient(master, 1);
    bool measured = false;
    EXPECT_TRUE(WaitFor([&] { return measured = measured || Server().TakePing(Id(1)).count > 0; }));
    EXPECT_EQ(Server().TakePing(Id(2)).count, 0U) << "not connected";
}

TEST_F(HostServerTest, OnlyAShortcutLeadsToAManualClient)
{
    ConnectBoth();
    Server().Place(Id(2), {});
    Expect("1 right connected", "2 manual connected");
    ExpectSides({Side::Right});
    Input().Do(Shortcut::Previous);
    EXPECT_THAT(Clients(), ElementsAre("1 right connected", "2 manual connected active"));
    for (const int32_t step : {5000, -5000}) Input().Move(step, step);
    std::this_thread::sleep_for(200ms);
    host.capture.RunTasks();
    EXPECT_TRUE(Input().Remote()) << "no edge leads back";
    Input().Toggle();
    EXPECT_FALSE(Input().Remote());
    host.bridge.Stop();
    second.bridge.Stop();
    const std::vector<std::string> moves = second.desktop.Take();
    ASSERT_FALSE(moves.empty());
    EXPECT_EQ(moves.front(), "move 500,400");
}

TEST_F(HostServerTest, KnowsAClientAgain)
{
    ClientList known;
    known.Meet({Id(9), "Somebody else"}, Side::Right);
    known.Meet({Id(1), "Old name"}, Side::Bottom);
    Server().SetList(known);
    first.StartAsClient(master, 1);
    Expect("9 right", "1 bottom connected");
    EXPECT_NE(Server().List().All()[1].name, "Old name");
    ExpectSides({Side::Bottom});
}

TEST_F(HostServerTest, ForgetsOnlyWhoIsNotConnected)
{
    ConnectBoth();
    EXPECT_FALSE(Server().Forget(Id(1)));
    first.bridge.Stop();
    Expect("1 right", "2 left connected");
    EXPECT_TRUE(Server().Forget(Id(1)));
    EXPECT_THAT(Clients(), ElementsAre("2 left connected"));
    first.StartAsClient(master, 1);
    Expect("2 left connected", "1 right connected");
}

// The first connection is dead, but the host has not noticed it yet.
TEST_F(HostServerTest, TheNewestConnectionOfAComputerCounts)
{
    const std::atomic<bool> stop{false};
    const Socket socket = Connect(ThisComputer, port, 2000, stop);
    ASSERT_NE(socket, NoSocket);
    Link old;
    auto ended = std::async(std::launch::async,
                            [&]
                            {
                                ClientInfo me{Id(1), "PC"};
                                return old.Run(socket, master, false, me, [] {}, [](const Msg&) {});
                            });
    Expect("1 right connected");
    ExpectSides({Side::Right});
    ASSERT_TRUE(GoRight());

    first.StartAsClient(master, 1);
    EXPECT_EQ(ended.wait_for(2s), std::future_status::ready);
    EXPECT_TRUE(WaitFor(
        [&]
        {
            host.capture.RunTasks();
            return !Input().Remote();
        }));
    EXPECT_THAT(Clients(), ElementsAre("1 right connected"));
    ASSERT_TRUE(GoRight());
    // The new connection works in both directions.
    Input().Move(-100, 0);
    Expect("1 right connected");
    host.bridge.Stop();
    first.bridge.Stop();
    EXPECT_THAT(first.desktop.Take(), ElementsAre("move 4,398"));
}

TEST_F(HostServerTest, SilentConnectionsDoNotStopTheOthers)
{
    const std::atomic<bool> stop{false};
    std::vector<Socket> silent;
    for (int i = 0; i < 3; ++i) silent.push_back(Connect(ThisComputer, port, 2000, stop));
    const auto start = std::chrono::steady_clock::now();
    first.StartAsClient(master, 1);
    Expect("1 right connected");
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);

    const auto beforeStop = std::chrono::steady_clock::now();
    host.bridge.Stop();
    EXPECT_LT(std::chrono::steady_clock::now() - beforeStop, 1s);
    for (const Socket s : silent) Close(s);
}

TEST_F(HostServerTest, TakesOnlySoManyStrangersAtOnce)
{
    const std::atomic<bool> stop{false};
    std::vector<Socket> strangers;
    for (int i = 0; i < 12; ++i) strangers.push_back(Connect(ThisComputer, port, 2000, stop));
    int greeted = 0;
    for (const Socket s : strangers)
    {
        uint8_t greeting[20];
        PrepareForInput(s, 1000);
        greeted += ReceiveAll(s, greeting, sizeof(greeting)) ? 1 : 0;
    }
    EXPECT_EQ(greeted, 8);
    for (const Socket s : strangers) Close(s);
}

TEST_F(HostServerTest, AWrongCodeDoesNotDisturbTheOthers)
{
    first.StartAsClient(master, 1);
    Expect("1 right connected");
    Key256 other = master;
    other[0] ^= 1;
    second.StartAsClient(other, 2);
    EXPECT_TRUE(WaitFor([&] { return second.status.Has(Status::WrongCode); }));
    std::this_thread::sleep_for(200ms);
    EXPECT_FALSE(host.status.Has(Status::WrongCode));
    EXPECT_THAT(Clients(), ElementsAre("1 right connected"));
    second.bridge.Stop();
    first.bridge.Stop();
    Expect("1 right");
    std::this_thread::sleep_for(150ms);
    EXPECT_EQ(host.status.Last(), Status::Waiting) << "that was long ago, and with another computer";
}

TEST_F(HostServerTest, SaysWhatIsWrongUntilAClientConnects)
{
    const std::atomic<bool> stop{false};
    const Socket old = Connect(ThisComputer, port, 2000, stop);
    const uint8_t greeting[20] = {'M', 'B', 'R', '3'};
    ASSERT_TRUE(SendAll(old, greeting, sizeof(greeting)));
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::WrongVersion; }));
    Close(old);
    first.StartAsClient(master, 1);
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::Connected; }));
    first.bridge.Stop();
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::Waiting; }));
}

TEST_F(HostServerTest, TriesAgainWhenTheMouseCannotBeCaptured)
{
    host.capture.allowed = false;
    first.StartAsClient(master, 1);
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::HookFailed; }));
    EXPECT_THAT(Clients(), ElementsAre("1 right connected")) << "the client does not have to connect again";
    host.capture.allowed = true;
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::Connected; }));
    EXPECT_TRUE(GoRight());
}

TEST_F(HostServerTest, SaysAtOnceThatTheMouseStillCannotBeCaptured)
{
    host.capture.allowed = false;
    first.StartAsClient(master, 1);
    ASSERT_TRUE(WaitFor([&] { return host.status.Last() == Status::HookFailed; }));
    Server().SetStopped(Id(1), true);
    ASSERT_TRUE(WaitFor([&] { return host.status.Last() == Status::Connected; }));
    Server().SetStopped(Id(1), false);
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::HookFailed; }));
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
}

TEST_F(HostServerTest, StartsAgainAfterStop)
{
    host.bridge.Stop();
    host.StartAsHost(master);
    EXPECT_TRUE(WaitFor([&] { return host.status.Last() == Status::Waiting; }));
    ConnectBoth();
    host.bridge.Stop();
    EXPECT_EQ(host.capture.host, nullptr);
    EXPECT_THAT(host.capture.sides, IsEmpty());
    host.StartAsHost(master);
    Expect("1 right connected", "2 left connected");
    ExpectSides({Side::Right, Side::Left});
}
}

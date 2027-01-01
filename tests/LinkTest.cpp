#include "Link.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstring>
#include <future>
#include <string>
#include <thread>
#include <utility>

#include "Loopback.h"

namespace
{
using namespace std::chrono_literals;

Msg Message(MsgType type, int32_t x = 0, int32_t y = 0)
{
    Msg msg;
    msg.type = type;
    msg.x = x;
    msg.y = y;
    return msg;
}

class LinkTest : public LoopbackTest
{
protected:
    using OnReady = std::function<void()>;
    using OnMessage = std::function<void(const Msg&)>;

    void SetUp() override
    {
        master.fill(7);
        ASSERT_NO_FATAL_FAILURE(MakePair(guestSocket, hostSocket));
    }

    std::future<LinkResult> RunHost(const OnReady& onReady = [] {}, const OnMessage& onMessage = [](const Msg&) {})
    {
        return std::async(std::launch::async,
                          [this, onReady, onMessage] { return host.Run(hostSocket, master, true, met, onReady, onMessage); });
    }

    Key256 master{};
    Socket guestSocket = NoSocket, hostSocket = NoSocket;
    Link host, guest;
    ClientInfo me{{1, 2, 3}, "PC"}, met; // What the client tells, and what the host has got.
};

TEST_F(LinkTest, DeliversMessagesInBothDirections)
{
    int32_t hostGot = 0, guestGot = 0;
    auto result = RunHost([&] { host.Post(Message(MsgType::Enter, 11)); },
                          [&](const Msg& msg)
                          {
                              hostGot = msg.x;
                              host.Interrupt();
                          });
    EXPECT_EQ(guest.Run(
                  guestSocket, master, false, me, [] {},
                  [&](const Msg& msg)
                  {
                      guestGot = msg.x;
                      guest.Post(Message(MsgType::Leave, 22));
                  }),
              LinkResult::Disconnected);
    EXPECT_EQ(result.get(), LinkResult::Disconnected);
    EXPECT_EQ(guestGot, 11);
    EXPECT_EQ(hostGot, 22);
}

// Movements may be merged, but nothing is lost and a click stays where it was made.
TEST_F(LinkTest, MergesMovementsWithoutLosingAnything)
{
    auto result = RunHost(
        [&]
        {
            for (int i = 0; i < 100; ++i) host.Post(Message(MsgType::Move, 1, -2));
            host.Post(Message(MsgType::Button));
            for (int i = 0; i < 50; ++i) host.Post(Message(MsgType::Move, 3, 0));
            host.Post(Message(MsgType::Leave));
        });
    int moves = 0;
    int32_t x = 0, y = 0, xAtClick = 0;
    guest.Run(
        guestSocket, master, false, me, [] {},
        [&](const Msg& msg)
        {
            if (msg.type == MsgType::Move)
            {
                ++moves;
                x += msg.x;
                y += msg.y;
            }
            if (msg.type == MsgType::Button) xAtClick = x;
            if (msg.type == MsgType::Leave) guest.Interrupt();
        });
    result.get();
    EXPECT_EQ(xAtClick, 100);
    EXPECT_EQ(x, 250);
    EXPECT_EQ(y, -200);
    EXPECT_LT(moves, 150);
}

TEST_F(LinkTest, TheClientIntroducesItself)
{
    me.name = std::string(80, 'x') + "\n";
    ClientInfo atReady;
    auto result = RunHost(
        [&]
        {
            atReady = met;
            host.Interrupt();
        });
    guest.Run(guestSocket, master, false, me, [] {}, [](const Msg&) {});
    result.get();
    EXPECT_EQ(atReady.id, me.id);
    EXPECT_EQ(atReady.name, std::string(64, 'x'));
}

TEST_F(LinkTest, NoticesAnotherCode)
{
    Key256 other = master;
    other[0] ^= 1;
    auto result = RunHost([] { ADD_FAILURE() << "the host connected"; });
    EXPECT_EQ(guest.Run(
                  guestSocket, other, false, me, [] { ADD_FAILURE() << "the guest connected"; }, [](const Msg&) {}),
              LinkResult::WrongCode);
    EXPECT_EQ(result.get(), LinkResult::WrongCode);
}

// The greeting of InputHop 3.0.0, whose protocol version is '3'.
TEST_F(LinkTest, NoticesAnotherVersion)
{
    constexpr std::array<uint8_t, 20> Old = {'M', 'B', 'R', '3', 1, 2, 3};
    for (const bool isHost : {true, false})
    {
        Socket peer = NoSocket, own = NoSocket;
        ASSERT_NO_FATAL_FAILURE(MakePair(peer, own));
        ASSERT_TRUE(SendAll(peer, Old.data(), Old.size()));
        Link link;
        EXPECT_EQ(
            link.Run(own, master, isHost, me, [] { ADD_FAILURE() << "connected"; }, [](const Msg&) {}), LinkResult::WrongVersion);
        // The other side gets the greeting, so it can notice the same, and nothing after it.
        std::array<char, 20> got{};
        EXPECT_TRUE(ReceiveAll(peer, got.data(), got.size()));
        EXPECT_EQ(std::memcmp(got.data(), "MBR4", 4), 0);
        EXPECT_FALSE(ReceiveAll(peer, got.data(), 1));
        Close(peer);
    }
}

TEST_F(LinkTest, RefusesAnotherProgram)
{
    auto result = RunHost();
    const std::string request = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
    EXPECT_TRUE(SendAll(guestSocket, request.data(), request.size()));
    EXPECT_EQ(result.get(), LinkResult::HandshakeFailed);
    Close(guestSocket);
}

TEST_F(LinkTest, MeasuresPing)
{
    std::promise<void> ready;
    auto result = RunHost([&] { ready.set_value(); });
    auto guestResult =
        std::async(std::launch::async, [&] { return guest.Run(guestSocket, master, false, me, [] {}, [](const Msg&) {}); });
    ASSERT_EQ(ready.get_future().wait_for(5s), std::future_status::ready);

    PingStats stats;
    for (int i = 0; i < 100 && !stats.count; ++i)
    {
        std::this_thread::sleep_for(20ms);
        stats = host.TakePing();
    }
    host.Interrupt();
    result.get();
    guestResult.get();
    EXPECT_GT(stats.count, 0U);
    EXPECT_LE(stats.averageUs, stats.maxUs);
    EXPECT_LT(stats.maxUs, 1'000'000U);
}

TEST_F(LinkTest, DropsMessagesPostedBeforeTheConnection)
{
    host.Post(Message(MsgType::Enter, 1));
    auto result = RunHost([&] { host.Post(Message(MsgType::Enter, 2)); });
    int32_t got = 0;
    guest.Run(
        guestSocket, master, false, me, [] {},
        [&](const Msg& msg)
        {
            got = msg.x;
            guest.Interrupt();
        });
    result.get();
    EXPECT_EQ(got, 2);
}

// A guest written from the description of the protocol, not from Link.cpp. It has shown that it knows the code, but the host
// does not know yet who it is.
class HelloTest : public LinkTest
{
protected:
    static constexpr size_t FrameSize = 28;

    void SetUp() override
    {
        LinkTest::SetUp();
        result = RunHost(
            [this]
            {
                ready = true;
                host.Post(Message(MsgType::Enter, 0x01020304, -2));
            });

        uint8_t mine[20] = {'M', 'B', 'R', '4', 1, 2, 3}, theirs[20];
        ASSERT_TRUE(SendAll(guestSocket, mine, sizeof(mine)));
        ASSERT_TRUE(Receive(theirs, sizeof(theirs)));
        ASSERT_EQ(std::memcmp(theirs, "MBR4", 4), 0);

        const auto derive = [&](std::string input)
        {
            input.append(reinterpret_cast<const char*>(theirs + 4), 16).append(reinterpret_cast<const char*>(mine + 4), 16);
            return DeriveKey(master, input);
        };
        rx.Init(derive("host->guest"));
        tx.Init(derive("guest->host"));
        ASSERT_TRUE(Send({1}));
        ASSERT_EQ(Next()[0], 1) << "Hello";
    }

    void TearDown() override
    {
        Close(guestSocket);
        if (result.valid()) result.get();
    }

    bool Receive(void* data, size_t size) const { return ReceiveAll(guestSocket, data, size); }

    template <size_t Size = 12>
    bool Send(const std::array<uint8_t, Size>& plain)
    {
        std::array<uint8_t, Size + 16> frame;
        tx.Seal(plain.data(), plain.size(), frame.data());
        return SendAll(guestSocket, frame.data(), frame.size());
    }

    std::array<uint8_t, 12> Next()
    {
        std::array<uint8_t, FrameSize> frame{};
        std::array<uint8_t, 12> plain{};
        EXPECT_TRUE(Receive(frame.data(), frame.size()));
        EXPECT_TRUE(rx.Open(frame.data(), plain.size(), plain.data()));
        return plain;
    }

    void ExpectRefused()
    {
        ASSERT_EQ(result.wait_for(2s), std::future_status::ready);
        EXPECT_EQ(result.get(), LinkResult::HandshakeFailed);
        EXPECT_FALSE(ready);
        EXPECT_EQ(met.id, ClientId{});
    }

    std::array<uint8_t, 80> introduction{0xA1, 0xA2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xAF, 'P', 'C'};
    CipherStream tx, rx;
    std::future<LinkResult> result;
    bool ready = false; // Belongs to the host until there is a result.
};

TEST_F(HelloTest, RefusesAForgedIntroduction)
{
    std::array<uint8_t, 96> frame{};
    tx.Seal(introduction.data(), introduction.size(), frame.data());
    frame[0] ^= 1;
    ASSERT_TRUE(SendAll(guestSocket, frame.data(), frame.size()));
    ExpectRefused();
}

TEST_F(HelloTest, RefusesHalfAnIntroduction)
{
    std::array<uint8_t, 96> frame{};
    tx.Seal(introduction.data(), introduction.size(), frame.data());
    ASSERT_TRUE(SendAll(guestSocket, frame.data(), frame.size() / 2));
    Close(std::exchange(guestSocket, NoSocket));
    ExpectRefused();
}

class WireTest : public HelloTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(HelloTest::SetUp());
        ASSERT_TRUE(Send(introduction));
    }
};

TEST_F(WireTest, MessageLayout)
{
    std::array<uint8_t, 12> msg = Next();
    if (msg[0] == 2) msg = Next(); // A Ping may come first.
    EXPECT_EQ(msg, (std::array<uint8_t, 12>{3, 0, 0, 0, 4, 3, 2, 1, 0xFE, 0xFF, 0xFF, 0xFF}));
}

TEST_F(WireTest, IntroductionLayout)
{
    Next(); // The host is ready.
    EXPECT_EQ(met.id, (ClientId{0xA1, 0xA2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xAF}));
    EXPECT_EQ(met.name, "PC");
}

TEST_F(WireTest, AnswersPingWithItsOwnTime)
{
    ASSERT_TRUE(Send({2, 0, 0, 0, 0x78, 0x56, 0x34, 0x12}));
    std::array<uint8_t, 12> msg{};
    for (int i = 0; i < 20 && msg[0] != 8; ++i) msg = Next();
    EXPECT_EQ(msg[0], 8);
    EXPECT_EQ((std::array{msg[4], msg[5], msg[6], msg[7]}), (std::array<uint8_t, 4>{0x78, 0x56, 0x34, 0x12}));
}

TEST_F(WireTest, DisconnectsOnAForgedFrame)
{
    constexpr std::array<uint8_t, FrameSize> Forged{};
    ASSERT_TRUE(SendAll(guestSocket, Forged.data(), Forged.size()));
    ASSERT_EQ(result.wait_for(2s), std::future_status::ready);
    EXPECT_EQ(result.get(), LinkResult::Disconnected);
}
}

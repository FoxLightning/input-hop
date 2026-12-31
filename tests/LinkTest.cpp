#include "Link.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstring>
#include <future>
#include <string>
#include <thread>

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
                          [this, onReady, onMessage] { return host.Run(hostSocket, master, true, onReady, onMessage); });
    }

    Key256 master{};
    SOCKET guestSocket = INVALID_SOCKET, hostSocket = INVALID_SOCKET;
    Link host, guest;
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
                  guestSocket, master, false, [] {},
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
        guestSocket, master, false, [] {},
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

TEST_F(LinkTest, NoticesAnotherCode)
{
    Key256 other = master;
    other[0] ^= 1;
    auto result = RunHost([] { ADD_FAILURE() << "the host connected"; });
    EXPECT_EQ(guest.Run(
                  guestSocket, other, false, [] { ADD_FAILURE() << "the guest connected"; }, [](const Msg&) {}),
              LinkResult::WrongCode);
    EXPECT_EQ(result.get(), LinkResult::WrongCode);
}

// The greeting of InputHop 2.0.0, whose protocol version is '2'.
TEST_F(LinkTest, NoticesAnotherVersion)
{
    constexpr std::array<uint8_t, 20> Old = {'M', 'B', 'R', '2', 1, 2, 3};
    for (const bool isHost : {true, false})
    {
        SOCKET peer = INVALID_SOCKET, own = INVALID_SOCKET;
        ASSERT_NO_FATAL_FAILURE(MakePair(peer, own));
        ASSERT_TRUE(SendAll(peer, Old.data(), Old.size()));
        Link link;
        EXPECT_EQ(
            link.Run(own, master, isHost, [] { ADD_FAILURE() << "connected"; }, [](const Msg&) {}), LinkResult::WrongVersion);
        // The other side gets the greeting, so it can notice the same, and nothing after it.
        std::array<char, 64> got{};
        EXPECT_EQ(recv(peer, got.data(), static_cast<int>(got.size()), MSG_WAITALL), 20);
        EXPECT_EQ(std::memcmp(got.data(), "MBR3", 4), 0);
        closesocket(peer);
    }
}

TEST_F(LinkTest, RefusesAnotherProgram)
{
    auto result = RunHost();
    const std::string request = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
    EXPECT_TRUE(SendAll(guestSocket, request.data(), request.size()));
    EXPECT_EQ(result.get(), LinkResult::HandshakeFailed);
    closesocket(guestSocket);
}

TEST_F(LinkTest, MeasuresPing)
{
    std::promise<void> ready;
    auto result = RunHost([&] { ready.set_value(); });
    auto guestResult =
        std::async(std::launch::async, [&] { return guest.Run(guestSocket, master, false, [] {}, [](const Msg&) {}); });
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
        guestSocket, master, false, [] {},
        [&](const Msg& msg)
        {
            got = msg.x;
            guest.Interrupt();
        });
    result.get();
    EXPECT_EQ(got, 2);
}

// A guest written from the description of the protocol, not from Link.cpp.
class WireTest : public LinkTest
{
protected:
    static constexpr size_t FrameSize = 28;

    void SetUp() override
    {
        LinkTest::SetUp();
        result = RunHost([this] { host.Post(Message(MsgType::Enter, 0x01020304, -2)); });

        uint8_t mine[20] = {'M', 'B', 'R', '3', 1, 2, 3}, theirs[20];
        ASSERT_TRUE(SendAll(guestSocket, mine, sizeof(mine)));
        ASSERT_TRUE(Receive(theirs, sizeof(theirs)));
        ASSERT_EQ(std::memcmp(theirs, "MBR3", 4), 0);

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
        closesocket(guestSocket);
        if (result.valid()) result.get();
    }

    bool Receive(void* data, size_t size) const
    {
        return recv(guestSocket, static_cast<char*>(data), static_cast<int>(size), MSG_WAITALL) == static_cast<int>(size);
    }

    bool Send(const std::array<uint8_t, 12>& plain)
    {
        std::array<uint8_t, FrameSize> frame;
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

    CipherStream tx, rx;
    std::future<LinkResult> result;
};

TEST_F(WireTest, MessageLayout)
{
    std::array<uint8_t, 12> msg = Next();
    if (msg[0] == 2) msg = Next(); // A Ping may come first.
    EXPECT_EQ(msg, (std::array<uint8_t, 12>{3, 0, 0, 0, 4, 3, 2, 1, 0xFE, 0xFF, 0xFF, 0xFF}));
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

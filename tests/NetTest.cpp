#include "Net.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

#include "Loopback.h"

namespace
{
Ip4 Ip(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    return static_cast<Ip4>(a) << 24 | static_cast<Ip4>(b) << 16 | static_cast<Ip4>(c) << 8 | d;
}

TEST(IsLocalNetwork, AcceptsPrivateAddresses)
{
    for (const Ip4 ip : {Ip(10, 0, 0, 1), Ip(10, 255, 255, 255), Ip(127, 0, 0, 1), Ip(172, 16, 0, 0), Ip(172, 31, 255, 255),
                         Ip(192, 168, 137, 1), Ip(169, 254, 1, 1)})
        EXPECT_TRUE(IsLocalNetwork(ip)) << std::hex << ip;
}

TEST(IsLocalNetwork, RefusesTheInternet)
{
    for (const Ip4 ip : {Ip(8, 8, 8, 8), Ip(9, 255, 255, 255), Ip(11, 0, 0, 0), Ip(172, 15, 255, 255), Ip(172, 32, 0, 0),
                         Ip(192, 167, 255, 255), Ip(192, 169, 0, 0), Ip(169, 253, 0, 0), Ip(0, 0, 0, 0)})
        EXPECT_FALSE(IsLocalNetwork(ip)) << std::hex << ip;
}

using NetTest = LoopbackTest;

TEST_F(NetTest, WaitReadableSeesDataAndClose)
{
    Socket a = NoSocket, b = NoSocket;
    ASSERT_NO_FATAL_FAILURE(MakePair(a, b));
    EXPECT_FALSE(WaitReadable(b, 10));
    EXPECT_TRUE(SendAll(a, "x", 1));
    EXPECT_TRUE(WaitReadable(b, 1000));
    char c = 0;
    EXPECT_TRUE(ReceiveAll(b, &c, 1));
    EXPECT_EQ(c, 'x');
    Close(a);
    EXPECT_TRUE(WaitReadable(b, 1000));
    Close(b);
}

TEST_F(NetTest, ShutdownWakesAThreadThatWaitsForData)
{
    using namespace std::chrono_literals;
    Socket a = NoSocket, b = NoSocket;
    ASSERT_NO_FATAL_FAILURE(MakePair(a, b));
    PrepareForInput(b, 3000);
    auto received = std::async(std::launch::async,
                               [b]
                               {
                                   char c = 0;
                                   return ReceiveAll(b, &c, 1);
                               });
    std::this_thread::sleep_for(100ms);
    Shutdown(b);
    EXPECT_EQ(received.wait_for(1s), std::future_status::ready);
    EXPECT_FALSE(received.get());
    Close(a);
    Close(b);
}

TEST_F(NetTest, AfterAbortNobodyWaitsForRoom)
{
    using namespace std::chrono_literals;
    Socket a = NoSocket, b = NoSocket;
    ASSERT_NO_FATAL_FAILURE(MakePair(a, b));
    PrepareForInput(a, 5000);
    std::atomic<int> sent{0};
    auto sending = std::async(std::launch::async,
                              [a, &sent]
                              {
                                  const std::vector<char> block(65'536);
                                  while (SendAll(a, block.data(), block.size())) ++sent;
                              });
    for (int before = -1; before != sent; std::this_thread::sleep_for(200ms)) before = sent;
    Abort(b);
    // A thread may still be reading what has come before.
    std::vector<char> rest(65'536);
    while (ReceiveSome(b, rest.data(), rest.size())) {}
    Close(b);
    EXPECT_EQ(sending.wait_for(1s), std::future_status::ready);
    sending.get();
    Close(a);
}

TEST_F(NetTest, ConnectStopsWhenAsked)
{
    const std::atomic<bool> stop{true};
    EXPECT_EQ(Connect(ThisComputer, 9, 60'000, stop), NoSocket);
}

TEST_F(NetTest, ResolvesAnAddress)
{
    EXPECT_THAT(Resolve(L"192.168.1.10"), testing::ElementsAre(Ip(192, 168, 1, 10)));
    EXPECT_THAT(Resolve(L"no such computer"), testing::IsEmpty());
}

TEST_F(NetTest, TheSamePortCannotBeTakenTwice)
{
    uint16_t port = 0;
    Close(ListenAnywhere(port));
    const Socket first = Listen(port, ThisComputer);
    ASSERT_NE(first, NoSocket);
    EXPECT_EQ(Listen(port, ThisComputer), NoSocket);
    Close(first);
}
}

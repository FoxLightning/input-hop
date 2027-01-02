#pragma once
#ifdef _WIN32
#include <winsock2.h>
#endif
#include <gtest/gtest.h>
#include <atomic>
#include <random>

#include "Net.h"

// A listening socket on a free port, only for this computer.
inline Socket ListenAnywhere(uint16_t& port)
{
    std::random_device random;
    std::uniform_int_distribution<int> ports(20'000, 60'000);
    Socket listener = NoSocket;
    for (int i = 0; i < 100 && listener == NoSocket; ++i)
    {
        port = static_cast<uint16_t>(ports(random));
        listener = Listen(port, ThisComputer);
    }
    EXPECT_NE(listener, NoSocket);
    return listener;
}

// One that is free now.
inline uint16_t LoopbackPort()
{
    uint16_t port = 0;
    Close(ListenAnywhere(port));
    return port;
}

// Makes connected sockets inside this computer.
class LoopbackTest : public testing::Test
{
protected:
#ifdef _WIN32
    // Without WSACleanup: the search for a name may live longer than its test.
    LoopbackTest()
    {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
#endif

    static void MakePair(Socket& a, Socket& b)
    {
        uint16_t port = 0;
        const Socket listener = ListenAnywhere(port);
        const std::atomic<bool> stop{false};
        a = Connect(ThisComputer, port, 2000, stop);
        Ip4 peer = 0;
        b = AcceptLocal(listener, peer);
        Close(listener);
        ASSERT_NE(a, NoSocket);
        ASSERT_NE(b, NoSocket);
        EXPECT_EQ(peer, ThisComputer);
    }
};

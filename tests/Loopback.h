#pragma once
#include <winsock2.h>
#include <gtest/gtest.h>
#include <atomic>

#include "Net.h"

// Starts Winsock for the test and makes connected sockets inside this computer.
class LoopbackTest : public testing::Test
{
protected:
    LoopbackTest()
    {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~LoopbackTest() override { WSACleanup(); }

    static sockaddr_in Address(uint16_t port)
    {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return addr;
    }

    static SOCKET Connect(uint16_t port)
    {
        const sockaddr_in addr = Address(port);
        const std::atomic<bool> stop{false};
        return ConnectWithTimeout(reinterpret_cast<const sockaddr*>(&addr), sizeof(addr), 2000, stop);
    }

    // A listening socket on a free port.
    static SOCKET Listen(uint16_t& port)
    {
        const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr = Address(0);
        int size = sizeof(addr);
        EXPECT_EQ(bind(listener, reinterpret_cast<const sockaddr*>(&addr), size), 0);
        EXPECT_EQ(listen(listener, 1), 0);
        EXPECT_EQ(getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &size), 0);
        port = ntohs(addr.sin_port);
        return listener;
    }

    static void MakePair(SOCKET& a, SOCKET& b)
    {
        uint16_t port = 0;
        const SOCKET listener = Listen(port);
        a = Connect(port);
        b = accept(listener, nullptr, nullptr);
        closesocket(listener);
        ASSERT_NE(a, INVALID_SOCKET);
        ASSERT_NE(b, INVALID_SOCKET);
    }
};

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

    // A listening socket on a free port, only for this computer.
    static Socket ListenAnywhere(uint16_t& port)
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

    static void MakePair(Socket& a, Socket& b)
    {
        uint16_t port = 0;
        const Socket listener = ListenAnywhere(port);
        const std::atomic<bool> stop{false};
        a = Connect(INADDR_LOOPBACK, port, 2000, stop);
        b = AcceptLocal(listener);
        Close(listener);
        ASSERT_NE(a, NoSocket);
        ASSERT_NE(b, NoSocket);
    }
};

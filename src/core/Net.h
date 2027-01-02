#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// A socket of the system. Windows has its own Net.cpp, the Mac and Linux share one.
using Socket = uintptr_t;
constexpr Socket NoSocket = ~Socket{0};

// IPv4, the first number is in the highest byte: 10.0.0.1 is 0x0A000001.
using Ip4 = uint32_t;
constexpr Ip4 AnyAddress = 0, ThisComputer = 0x7F000001;

// Private, loopback and link-local addresses.
constexpr bool IsLocalNetwork(Ip4 ip)
{
    return (ip >> 24) == 10 || (ip >> 24) == 127 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8 || (ip >> 16) == 0xA9FE;
}
// Empty if there is no computer with this name. May take many seconds.
std::vector<Ip4> Resolve(const std::wstring& name);

// NoSocket if the port is used by another program.
Socket Listen(uint16_t port, Ip4 address = AnyAddress);
// NoSocket if nobody is there or the other computer is not on the local network. peer: the address of the other computer.
Socket AcceptLocal(Socket listener, Ip4& peer);
// NoSocket if it did not connect within timeoutMs or stop was set.
Socket Connect(Ip4 address, uint16_t port, uint64_t timeoutMs, const std::atomic<bool>& stop);

// Sends small messages at once and gives up on a silent computer after timeoutMs.
void PrepareForInput(Socket s, uint32_t timeoutMs);
// Asks the system and the network to send this before downloads and the like. On Wi-Fi it then goes the way of voice calls.
// Only a wish: nobody says whether it is granted. For a connected socket.
void Prioritize(Socket s);
bool SendAll(Socket s, const void* data, size_t size);
bool ReceiveAll(Socket s, void* data, size_t size);
// Waits until something has come and takes what is there, up to size bytes. 0 if the connection has ended.
size_t ReceiveSome(Socket s, void* data, size_t size);
// Waits for an incoming connection, data or a close.
bool WaitReadable(Socket s, long ms);
// Ends the connection, so that a thread waiting for data wakes up. The socket still has to be closed.
void Shutdown(Socket s);
// The same, but what is still on its way is for nobody. With Shutdown alone the other side may go on sending until its own time
// is over, because on Linux it does not always hear about the end.
void Abort(Socket s);
void Close(Socket s);

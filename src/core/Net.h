#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// A socket of the system. Every system has its own Net.cpp.
using Socket = uintptr_t;
constexpr Socket NoSocket = ~Socket{0};

// IPv4, the first number is in the highest byte: 10.0.0.1 is 0x0A000001.
using Ip4 = uint32_t;
constexpr Ip4 AnyAddress = 0, ThisComputer = 0x7F000001;

// Private, loopback and link-local addresses.
bool IsLocalNetwork(Ip4 ip);
// Empty if there is no computer with this name.
std::vector<Ip4> Resolve(const std::wstring& name);

// NoSocket if the port is used by another program.
Socket Listen(uint16_t port, Ip4 address = AnyAddress);
// NoSocket if nobody is there or the other computer is not on the local network.
Socket AcceptLocal(Socket listener);
// NoSocket if it did not connect within timeoutMs or stop was set.
Socket Connect(Ip4 address, uint16_t port, uint64_t timeoutMs, const std::atomic<bool>& stop);

// Sends small messages at once and gives up on a silent computer after timeoutMs.
void PrepareForInput(Socket s, uint32_t timeoutMs);
bool SendAll(Socket s, const void* data, size_t size);
bool ReceiveAll(Socket s, void* data, size_t size);
// Waits for an incoming connection, data or a close.
bool WaitReadable(Socket s, long ms);
// Ends the connection, so that a thread waiting for data wakes up. The socket still has to be closed.
void Shutdown(Socket s);
void Close(Socket s);

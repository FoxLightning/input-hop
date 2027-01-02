#include "Net.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <qos2.h>
#include <algorithm>
#include <mutex>
#include <utility>

static_assert(sizeof(Socket) == sizeof(SOCKET) && NoSocket == INVALID_SOCKET);

namespace
{
sockaddr_in SocketAddress(Ip4 address, uint16_t port)
{
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    out.sin_addr.s_addr = htonl(address);
    return out;
}

// The priority of every socket that has one. Windows keeps it until its handle is closed.
// One handle for each: they all become useless when the computer sleeps, and then the connection ends too.
std::mutex g_prioritiesMutex;
std::vector<std::pair<Socket, HANDLE>> g_priorities;
}

std::vector<Ip4> Resolve(const std::wstring& name)
{
    addrinfoW hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (GetAddrInfoW(name.c_str(), nullptr, &hints, &found) != 0) return {};
    std::vector<Ip4> out;
    for (const auto* a = found; a; a = a->ai_next)
        out.push_back(ntohl(reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr.s_addr));
    FreeAddrInfoW(found);
    return out;
}

Socket Listen(uint16_t port, Ip4 address)
{
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
    const sockaddr_in addr = SocketAddress(address, port);
    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0 && listen(s, 8) == 0) return s;
    closesocket(s);
    return NoSocket;
}

Socket AcceptLocal(Socket listener, Ip4& peer)
{
    sockaddr_in addr{};
    int size = sizeof(addr);
    const SOCKET s = accept(listener, reinterpret_cast<sockaddr*>(&addr), &size);
    peer = ntohl(addr.sin_addr.s_addr);
    if (s == INVALID_SOCKET || IsLocalNetwork(peer)) return s;
    closesocket(s);
    return NoSocket;
}

Socket Connect(Ip4 address, uint16_t port, uint64_t timeoutMs, const std::atomic<bool>& stop)
{
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return s;
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    const sockaddr_in addr = SocketAddress(address, port);
    bool ok = connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
    if (!ok && WSAGetLastError() == WSAEWOULDBLOCK)
    {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        while (!stop && GetTickCount64() < deadline)
        {
            fd_set connected, failed;
            FD_ZERO(&connected);
            FD_SET(s, &connected);
            failed = connected;
            const timeval tv{0, 100 * 1000};
            if (select(0, nullptr, &connected, &failed, &tv) == 0) continue;
            ok = FD_ISSET(s, &connected);
            break;
        }
    }
    if (!ok)
    {
        closesocket(s);
        return NoSocket;
    }
    nonBlocking = 0;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    return s;
}

void PrepareForInput(Socket s, uint32_t timeoutMs)
{
    const BOOL noDelay = TRUE;
    const DWORD timeout = timeoutMs;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
}

void Prioritize(Socket s)
{
    // Some Windows Servers do not have it. It is loaded late, see CMakeLists.txt, so InputHop works without it.
    static const HMODULE qwave = LoadLibraryExW(L"qwave.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!qwave) return;

    QOS_VERSION version{1, 0};
    HANDLE handle = nullptr;
    if (!QOSCreateHandle(&version, &handle)) return;
    QOS_FLOWID flow = 0;
    if (!QOSAddSocketToFlow(handle, s, nullptr, QOSTrafficTypeVoice, QOS_NON_ADAPTIVE_FLOW, &flow))
    {
        QOSCloseHandle(handle);
        return;
    }
    const std::scoped_lock lock(g_prioritiesMutex);
    g_priorities.emplace_back(s, handle);
}

bool SendAll(Socket s, const void* data, size_t size)
{
    const auto* p = static_cast<const char*>(data);
    while (size)
    {
        const int n = send(s, p, static_cast<int>(size), 0);
        if (n <= 0) return false;
        p += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

bool ReceiveAll(Socket s, void* data, size_t size)
{
    auto* p = static_cast<char*>(data);
    while (size)
    {
        const size_t n = ReceiveSome(s, p, size);
        if (!n) return false;
        p += n;
        size -= n;
    }
    return true;
}

size_t ReceiveSome(Socket s, void* data, size_t size)
{
    const int n = recv(s, static_cast<char*>(data), static_cast<int>(size), 0);
    return n > 0 ? static_cast<size_t>(n) : 0;
}

bool WaitReadable(Socket s, long ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    const timeval tv{0, ms * 1000};
    return select(0, &set, nullptr, nullptr, &tv) > 0;
}

void Shutdown(Socket s)
{
    shutdown(s, SD_BOTH);
    // shutdown does not wake a recv that is already waiting.
    CancelIoEx(reinterpret_cast<HANDLE>(s), nullptr);
}

// Windows resets the connection by itself if something comes after SD_BOTH.
void Abort(Socket s) { Shutdown(s); }

void Close(Socket s)
{
    HANDLE priority = nullptr;
    {
        const std::scoped_lock lock(g_prioritiesMutex);
        const auto it = std::ranges::find(g_priorities, s, &std::pair<Socket, HANDLE>::first);
        if (it != g_priorities.end())
        {
            priority = it->second;
            g_priorities.erase(it);
        }
    }
    if (priority) QOSCloseHandle(priority);
    closesocket(s);
}

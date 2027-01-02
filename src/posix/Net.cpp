#include "Net.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>

namespace
{
#ifdef MSG_NOSIGNAL
constexpr int SendFlags = MSG_NOSIGNAL;
#else
constexpr int SendFlags = 0; // A Mac has SO_NOSIGPIPE instead.
#endif

int Fd(Socket s) { return static_cast<int>(s); }

Socket FromFd(int fd) { return fd < 0 ? NoSocket : static_cast<Socket>(fd); }

template <class T>
void SetOption(int fd, int level, int name, const T& value)
{
    setsockopt(fd, level, name, &value, sizeof(value));
}

sockaddr_in SocketAddress(Ip4 address, uint16_t port)
{
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    out.sin_addr.s_addr = htonl(address);
    return out;
}

// True if something has happened to the socket within ms.
bool Poll(int fd, short events, int ms)
{
    pollfd waiting{};
    waiting.fd = fd;
    waiting.events = events;
    return poll(&waiting, 1, ms) > 0;
}

std::vector<Ip4> Lookup(const std::string& name)
{
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(name.c_str(), nullptr, &hints, &found) != 0) return {};
    std::vector<Ip4> out;
    for (const addrinfo* a = found; a; a = a->ai_next)
        out.push_back(ntohl(reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr.s_addr));
    freeaddrinfo(found);
    return out;
}
}

std::vector<Ip4> Resolve(const std::wstring& name)
{
    std::string ascii;
    for (const wchar_t c : name)
    {
        if (c <= 0 || c > 127) return {};
        ascii += static_cast<char>(c);
    }
    std::vector<Ip4> found = Lookup(ascii);
    // Windows finds a bare computer name by itself. Here it needs ".local".
    if (found.empty() && !ascii.empty() && ascii.find('.') == std::string::npos) found = Lookup(ascii + ".local");
    return found;
}

Socket Listen(uint16_t port, Ip4 address)
{
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return NoSocket;
    // Without it the port stays busy for a minute after the program quits. Two programs still cannot listen at once.
    SetOption(fd, SOL_SOCKET, SO_REUSEADDR, 1);
    const sockaddr_in addr = SocketAddress(address, port);
    if (bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0 && listen(fd, 8) == 0) return FromFd(fd);
    close(fd);
    return NoSocket;
}

Socket AcceptLocal(Socket listener, Ip4& peer)
{
    sockaddr_in addr{};
    socklen_t size = sizeof(addr);
    const int fd = accept(Fd(listener), reinterpret_cast<sockaddr*>(&addr), &size);
    peer = ntohl(addr.sin_addr.s_addr);
    if (fd < 0 || IsLocalNetwork(peer)) return FromFd(fd);
    close(fd);
    return NoSocket;
}

Socket Connect(Ip4 address, uint16_t port, uint64_t timeoutMs, const std::atomic<bool>& stop)
{
    using Clock = std::chrono::steady_clock;
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return NoSocket;
    const int flags = fcntl(fd, F_GETFL);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    const sockaddr_in addr = SocketAddress(address, port);
    bool ok = connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
    if (!ok && errno == EINPROGRESS)
    {
        const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
        while (!stop && Clock::now() < deadline)
        {
            if (!Poll(fd, POLLOUT, 100)) continue;
            int error = 0;
            socklen_t size = sizeof(error);
            ok = getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
            break;
        }
    }
    if (!ok)
    {
        close(fd);
        return NoSocket;
    }
    fcntl(fd, F_SETFL, flags);
    return FromFd(fd);
}

void PrepareForInput(Socket s, uint32_t timeoutMs)
{
    timeval timeout{};
    timeout.tv_sec = static_cast<decltype(timeout.tv_sec)>(timeoutMs / 1000);
    timeout.tv_usec = static_cast<decltype(timeout.tv_usec)>(timeoutMs % 1000 * 1000);
    SetOption(Fd(s), IPPROTO_TCP, TCP_NODELAY, 1);
    SetOption(Fd(s), SOL_SOCKET, SO_RCVTIMEO, timeout);
    SetOption(Fd(s), SOL_SOCKET, SO_SNDTIMEO, timeout);
#ifdef SO_NOSIGPIPE
    SetOption(Fd(s), SOL_SOCKET, SO_NOSIGPIPE, 1);
#endif
}

void Prioritize(Socket s)
{
#ifdef SO_NET_SERVICE_TYPE
    SetOption(Fd(s), SOL_SOCKET, SO_NET_SERVICE_TYPE, int{NET_SERVICE_TYPE_VO});
#else
    SetOption(Fd(s), IPPROTO_IP, IP_TOS, int{IPTOS_DSCP_EF});
#endif
}

bool SendAll(Socket s, const void* data, size_t size)
{
    const auto* p = static_cast<const char*>(data);
    while (size)
    {
        const ssize_t n = send(Fd(s), p, size, SendFlags);
        if (n < 0 && errno == EINTR) continue;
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
    ssize_t n = 0;
    do n = recv(Fd(s), data, size, 0);
    while (n < 0 && errno == EINTR);
    return n > 0 ? static_cast<size_t>(n) : 0;
}

bool WaitReadable(Socket s, long ms) { return Poll(Fd(s), POLLIN, static_cast<int>(ms)); }

void Shutdown(Socket s) { shutdown(Fd(s), SHUT_RDWR); }

void Abort(Socket s)
{
    // Close resets the connection then. Otherwise Linux only does that if something unread is left. But a thread may still read
    // it, and then a sender that waits for room never hears that there is some again.
    SetOption(Fd(s), SOL_SOCKET, SO_LINGER, linger{.l_onoff = 1, .l_linger = 0});
    Shutdown(s);
}

void Close(Socket s) { close(Fd(s)); }

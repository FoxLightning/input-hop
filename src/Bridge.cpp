#include "Bridge.h"

#include <ws2tcpip.h>
#include <windows.h>

#include "Desktop.h"
#include "GuestInput.h"
#include "HostInput.h"
#include "Net.h"

void Bridge::Start(const Settings& settings, const Key256& master)
{
    Stop();
    m_settings = settings;
    Update(settings.side, settings.speedPercent);
    m_master = master;
    m_stop = false;
    m_thread = std::thread([this] { m_settings.isHost ? HostLoop() : GuestLoop(); });
}

void Bridge::Stop()
{
    if (!m_thread.joinable()) return;
    m_stop = true;
    m_link.Interrupt();
    m_thread.join();
    m_onStatus(Status::Stopped);
}

void Bridge::Update(Side side, int speedPercent)
{
    m_side = side;
    m_speedPercent = speedPercent;
}

void Bridge::Pause(DWORD ms) const
{
    for (DWORD t = 0; t < ms && !m_stop; t += 100) Sleep(100);
}

void Bridge::HostLoop()
{
    const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const BOOL exclusive = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(Port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(listener, 1) != 0)
    {
        closesocket(listener);
        m_onStatus(Status::PortBusy);
        return;
    }

    m_onStatus(Status::Waiting);
    while (!m_stop)
    {
        if (!WaitReadable(listener, 300)) continue;
        sockaddr_in peer{};
        int peerSize = sizeof(peer);
        const SOCKET s = accept(listener, reinterpret_cast<sockaddr*>(&peer), &peerSize);
        if (s == INVALID_SOCKET) continue;
        if (!IsLocalNetwork(peer.sin_addr))
        {
            closesocket(s);
            continue;
        }

        bool hookOk = true;
        const LinkResult result = m_link.Run(
            s, m_master, true,
            [&]
            {
                hookOk = HostInput::Start(m_link, m_side);
                m_onStatus(hookOk ? Status::Connected : Status::HookFailed);
                if (!hookOk || m_stop) m_link.Interrupt();
            },
            [&](const Msg& msg)
            {
                if (msg.type == MsgType::Leave) HostInput::OnGuestLeave(msg.x);
            });
        HostInput::Stop();
        if (m_stop) break;
        if (result == LinkResult::WrongVersion) m_onStatus(Status::WrongVersion);
        else if (result == LinkResult::WrongCode) m_onStatus(Status::WrongCode);
        else if (result == LinkResult::Disconnected && hookOk) m_onStatus(Status::Waiting);
    }
    closesocket(listener);
}

void Bridge::GuestLoop()
{
    m_onStatus(Status::Connecting);
    while (!m_stop)
    {
        SOCKET s = INVALID_SOCKET;
        addrinfoW hints{}, *found = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (GetAddrInfoW(m_settings.address.c_str(), std::to_wstring(Port).c_str(), &hints, &found) != 0)
        {
            m_onStatus(Status::HostNotFound);
            Pause(3000);
            continue;
        }
        for (const auto* a = found; a && s == INVALID_SOCKET && !m_stop; a = a->ai_next)
            s = ConnectWithTimeout(a->ai_addr, static_cast<int>(a->ai_addrlen), 3000, m_stop);
        FreeAddrInfoW(found);
        if (s == INVALID_SOCKET)
        {
            m_onStatus(Status::Unreachable);
            Pause(2000);
            continue;
        }

        WindowsDesktop desktop;
        GuestInput input(desktop, [this](const Msg& msg) { m_link.Post(msg); }, m_speedPercent);
        const LinkResult result = m_link.Run(
            s, m_master, false,
            [&]
            {
                m_onStatus(Status::Connected);
                if (m_stop) m_link.Interrupt();
            },
            [&](const Msg& msg) { input.Handle(msg); });
        input.ReleaseAll();
        if (m_stop) break;
        m_onStatus(result == LinkResult::WrongVersion   ? Status::WrongVersion
                   : result == LinkResult::WrongCode    ? Status::WrongCode
                   : result == LinkResult::Disconnected ? Status::Connecting
                                                        : Status::Unreachable);
        Pause(1500);
    }
}

#include "Bridge.h"

#include <chrono>
#include <future>

#include "GuestInput.h"
#include "Net.h"
#include "System.h"

namespace
{
// A name lookup cannot be interrupted, so it has its own thread, which may live longer than the Bridge.
std::vector<Ip4> ResolveUntilStopped(const std::wstring& name, const std::atomic<bool>& stop)
{
    // An exception is not lost: packaged_task passes it to result.get().
    // NOLINTNEXTLINE(bugprone-exception-escape)
    std::packaged_task<std::vector<Ip4>()> lookup([name] { return Resolve(name); });
    auto result = lookup.get_future();
    std::thread(std::move(lookup)).detach();
    while (!stop)
        if (result.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready) return result.get();
    return {};
}
}

void Bridge::Start(const Settings& settings, const Key256& master)
{
    Stop();
    m_settings = settings;
    Update(settings);
    m_master = master;
    m_stop = false;
    m_thread = std::thread(
        [this]
        {
            KeepThreadFast();
            m_settings.isHost ? HostLoop() : GuestLoop();
        });
}

void Bridge::Stop()
{
    if (!m_thread.joinable()) return;
    m_stop = true;
    m_link.Interrupt();
    m_thread.join();
    m_onStatus(Status::Stopped);
}

void Bridge::Update(const Settings& settings)
{
    m_side = settings.side;
    m_speedPercent = settings.speedPercent;
    m_swapCtrlAndWin = settings.swapCtrlAndWin;
    PlaceClient();
}

// Reads the side at the last moment: if it changes again before that, the newest one counts.
void Bridge::PlaceClient()
{
    m_capture.Run([this] { m_input.Place(m_connection, m_side); });
}

void Bridge::Pause(int ms) const
{
    constexpr int Step = 100;
    for (int t = 0; t < ms && !m_stop; t += Step) std::this_thread::sleep_for(std::chrono::milliseconds(Step));
}

void Bridge::HostLoop()
{
    const Socket listener = Listen(m_port, m_listenOn);
    if (listener == NoSocket) return m_onStatus(Status::PortBusy);

    m_onStatus(Status::Waiting);
    while (!m_stop)
    {
        if (!WaitReadable(listener, 300)) continue;
        const Socket s = AcceptLocal(listener);
        if (s == NoSocket) continue;

        const uint32_t connection = ++m_connection;
        bool captured = true;
        const LinkResult result = m_link.Run(
            s, m_master, true,
            [&]
            {
                m_input.Add(connection, m_side, [this](const Msg& msg) { m_link.Post(msg); });
                captured = m_capture.Start(m_input);
                // Update may have come after Add, but before the capture took tasks.
                PlaceClient();
                m_onStatus(captured ? Status::Connected : Status::HookFailed);
                if (!captured || m_stop) m_link.Interrupt();
            },
            [&](const Msg& msg)
            {
                if (msg.type == MsgType::Leave)
                    m_capture.Run([this, connection, ratio = msg.x] { m_input.Leave(connection, ratio); });
            });
        m_capture.Stop();
        m_input.Remove(connection);
        if (m_stop) break;
        if (result == LinkResult::WrongVersion) m_onStatus(Status::WrongVersion);
        else if (result == LinkResult::WrongCode) m_onStatus(Status::WrongCode);
        else if (result == LinkResult::Disconnected && captured) m_onStatus(Status::Waiting);
    }
    Close(listener);
}

void Bridge::GuestLoop()
{
    m_onStatus(Status::Connecting);
    while (!m_stop)
    {
        const std::vector<Ip4> addresses = ResolveUntilStopped(m_settings.address, m_stop);
        if (m_stop) break;
        if (addresses.empty())
        {
            m_onStatus(Status::HostNotFound);
            Pause(3000);
            continue;
        }
        Socket s = NoSocket;
        for (const Ip4 address : addresses)
            if (s == NoSocket && !m_stop) s = Connect(address, m_port, 3000, m_stop);
        if (s == NoSocket)
        {
            m_onStatus(Status::Unreachable);
            Pause(2000);
            continue;
        }

        GuestInput input(m_desktop, [this](const Msg& msg) { m_link.Post(msg); }, m_speedPercent, m_swapCtrlAndWin);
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

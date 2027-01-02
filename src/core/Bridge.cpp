#include "Bridge.h"

#include <chrono>
#include <future>
#include <utility>

#include "GuestInput.h"
#include "Net.h"
#include "System.h"

namespace
{
// A connection that was fine for so long has only broken. One that ends sooner would end again.
constexpr std::chrono::seconds FineAfter{2};
// So long after that the host may only be starting again, and nothing is wrong yet.
constexpr std::chrono::seconds ComesBackWithin{5};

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
    m_host.SetFirstSide(settings.side);
    Update(settings);
    m_master = master;
    m_stop = false;
    if (settings.isHost) m_clipboard.Start(master, true, [this](const Msg& msg) { m_host.HandleClipboard(msg); });
    else m_clipboard.Start(master, false, [this](const Msg& msg) { m_link.Post(msg); });
    m_thread = std::thread(
        [this]
        {
            KeepThreadFast();
            if (m_settings.isHost) m_host.Run(m_master, m_stop);
            else GuestLoop();
        });
}

void Bridge::Stop()
{
    if (!m_thread.joinable()) return;
    // First, as long as there are connections: whoever is getting something from here has to hear that no more comes.
    m_clipboard.Stop();
    m_stop = true;
    m_link.Interrupt();
    m_thread.join();
    m_onStatus(Status::Stopped);
}

void Bridge::Update(const Settings& settings)
{
    m_speedPercent = settings.speedPercent;
    m_clipboard.SetFileRules(std::chrono::minutes(settings.keepMinutes), static_cast<uint64_t>(settings.leaveFreeGb) << 30);
    // In this order: an offer must not come before it can be taken.
    m_clipboard.SetOn(settings.shareClipboard);
    m_host.SetTextAhead(settings.textAhead);
    m_host.SetLimits(settings.limits);
    m_host.SetClipboard(settings.shareClipboard);
}

void Bridge::TellHost(Version version, UpdateState state)
{
    const std::scoped_lock lock(m_newsMutex);
    m_version.type = MsgType::Version;
    m_version.a = static_cast<uint8_t>(state);
    m_version.x = static_cast<int32_t>(version);
    // While it is locked: the message after a connect must not come later than a newer one.
    m_link.Post(m_version);
}

std::optional<Bridge::Order> Bridge::TakeOrder()
{
    const std::scoped_lock lock(m_newsMutex);
    return std::exchange(m_order, std::nullopt);
}

void Bridge::Pause(int ms) const
{
    constexpr int Step = 100;
    for (int t = 0; t < ms && !m_stop; t += Step) std::this_thread::sleep_for(std::chrono::milliseconds(Step));
}

void Bridge::GuestLoop()
{
    m_onStatus(Status::Connecting);
    ClientInfo me{m_settings.id, OwnName()};
    std::optional<std::chrono::steady_clock::time_point> lostAt; // When a connection broke that was fine.
    const auto fail = [&](Status status, int pauseMs)
    {
        if (lostAt && std::chrono::steady_clock::now() - *lostAt < ComesBackWithin) return Pause(500);
        lostAt.reset();
        m_onStatus(status);
        Pause(pauseMs);
    };
    while (!m_stop)
    {
        const std::vector<Ip4> addresses = ResolveUntilStopped(m_settings.address, m_stop);
        if (m_stop) break;
        if (addresses.empty())
        {
            fail(Status::HostNotFound, 3000);
            continue;
        }
        // A host that is only starting again may not answer at all. Then ask again soon, otherwise give a slow network time.
        const uint64_t timeoutMs = lostAt ? 1000 : 3000;
        Socket s = NoSocket;
        Ip4 host = 0;
        for (const Ip4 address : addresses)
        {
            if (s != NoSocket || m_stop) break;
            s = Connect(address, m_port, timeoutMs, m_stop);
            host = address;
        }
        if (s == NoSocket)
        {
            fail(Status::Unreachable, 2000);
            continue;
        }

        std::chrono::steady_clock::time_point connectedAt;
        GuestInput input(m_desktop, [this](const Msg& msg) { m_link.Post(msg); }, m_speedPercent);
        const LinkResult result = m_link.Run(
            s, m_master, false, me,
            [&]
            {
                connectedAt = std::chrono::steady_clock::now();
                m_onStatus(Status::Connected);
                m_clipboard.Connected(host);
                {
                    const std::scoped_lock lock(m_newsMutex);
                    if (m_version.type == MsgType::Version) m_link.Post(m_version);
                }
                if (m_stop) m_link.Interrupt();
            },
            [&](const Msg& msg)
            {
                if (IsAboutClipboard(msg.type)) return m_clipboard.Handle(msg);
                if (msg.type != MsgType::Channel) return input.Handle(msg);
                // A host with 4.1.0 or 4.1.1 wants to choose the channel for this computer.
                if (!msg.x) return;
                {
                    const std::scoped_lock lock(m_newsMutex);
                    m_order = {.update = static_cast<Version>(msg.x), .test = msg.a == 1};
                }
                m_onNews();
            });
        input.ReleaseAll();
        m_clipboard.Disconnected();
        if (m_stop) break;
        m_onStatus(result == LinkResult::WrongVersion   ? Status::WrongVersion
                   : result == LinkResult::WrongCode    ? Status::WrongCode
                   : result == LinkResult::Disconnected ? Status::Connecting
                                                        : Status::Unreachable);
        // At once if the connection was fine. Not always: two clients with the same number throw each other out again and again,
        // and without the pause they would do it many times a second.
        const auto now = std::chrono::steady_clock::now();
        lostAt.reset();
        if (result == LinkResult::Disconnected && now - connectedAt >= FineAfter) lostAt = now;
        else Pause(1500);
    }
}

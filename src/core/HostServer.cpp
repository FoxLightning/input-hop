#include "HostServer.h"

#include <algorithm>
#include <thread>

#include "System.h"

namespace
{
// How often Run looks at what has changed.
constexpr long LookEveryMs = 50;
// Whoever does not know the code cannot open more threads than this.
constexpr size_t MaxGreetings = 8;
// Whoever knows it, neither.
constexpr int MaxTransfers = 32;
constexpr std::chrono::seconds CaptureRetry{2};
}

struct HostServer::Connection
{
    enum class State {
        Greeting,
        Clipboard, // Only for one transfer.
        Ready,
        Ended
    };

    Connection(uint32_t n, Ip4 a) : number(n), address(a) {}

    const uint32_t number; // Never repeats.
    const Ip4 address;
    Link link;
    ClientInfo client;                       // Does not change since Ready.
    LinkResult result = LinkResult::HandshakeFailed; // Since Ended.
    std::atomic<State> state{State::Greeting};
    // Until the client tells them: 4.0.0 does not, and cannot update itself.
    std::atomic<Version> version{0};
    std::atomic<UpdateState> update{UpdateState::ByHand};
    std::atomic<bool> news{false}; // These two are others now.
    std::atomic<int32_t> clipboardPort{0}; // See MsgType::Listening.
    std::atomic<bool> clipboardWasOff{false}; // Since the last look. It may be on again already.
    bool met = false; // Only for the thread in Run.
    std::thread thread;
};

HostServer::HostServer(Desktop& desktop, Capture& capture, SharedClipboard& clipboard, std::function<void(Status)> onStatus,
                       std::function<void()> onClients, uint16_t port, Ip4 listenOn)
    : m_capture(capture), m_clipboard(clipboard), m_onStatus(std::move(onStatus)), m_onClients(std::move(onClients)),
      m_port(port), m_listenOn(listenOn), m_input(desktop, capture,
                                                  [this](uint32_t connection)
                                                  {
                                                      m_active = connection;
                                                      m_onClients();
                                                  })
{
}

void HostServer::Run(const Key256& master, const std::atomic<bool>& stop)
{
    m_reported.reset();
    Socket listener = Listen(m_port, m_listenOn);
    while (listener == NoSocket && !stop)
    {
        // After an update the system may need a moment until the port is free again.
        if (std::exchange(m_reported, Status::PortBusy) != Status::PortBusy) m_onStatus(Status::PortBusy);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        listener = Listen(m_port, m_listenOn);
    }
    if (listener == NoSocket) return;

    m_quiet = Status::Waiting;
    m_nextTry = {};
    m_clipboardWasOff = false;
    while (!stop)
    {
        TakeNews();
        // Before GiveClients: that one may wait for the system.
        RouteCopies();
        m_clipboard.Refresh();
        GiveClients();
        Report();
        if (!WaitReadable(listener, LookEveryMs)) continue;
        Ip4 address = 0;
        if (const Socket s = AcceptLocal(listener, address); s != NoSocket) Accept(s, address, master);
    }
    Close(listener);

    for (const ConnectionPtr& connection : m_connections)
    {
        // Again and again: the thread may only be starting.
        while (connection->state != Connection::State::Ended)
        {
            connection->link.Interrupt();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    TakeNews();
    GiveClients();
    m_router.SetComputers({});
}

void HostServer::Accept(Socket socket, Ip4 address, const Key256& master)
{
    // Each side for itself: strangers must not keep away those who are connected already, every paste needs a new connection.
    const auto isKnown = [this](Ip4 a)
    {
        const std::scoped_lock lock(m_mutex);
        return std::ranges::any_of(m_online, [a](const ConnectionPtr& c) { return c->address == a; });
    };
    const bool known = isKnown(address);
    const auto greeting = [&](const ConnectionPtr& c)
    { return c->state == Connection::State::Greeting && isKnown(c->address) == known; };
    if (std::ranges::count_if(m_connections, greeting) >= static_cast<std::ptrdiff_t>(MaxGreetings)) return Close(socket);

    const auto connection = std::make_shared<Connection>(++m_lastNumber, address);
    m_connections.push_back(connection);
    // It ends before TakeNews lets the connection go.
    connection->thread = std::thread(
        [this, socket, master, c = connection.get()]
        {
            KeepThreadFast();
            c->result = c->link.Run(
                socket, master, true, c->client, [c] { c->state = Connection::State::Ready; },
                [this, c](const Msg& msg)
                {
                    if (msg.type == MsgType::Leave)
                        m_capture.Run([this, number = c->number, ratio = msg.x] { m_input.Leave(number, ratio); });
                    if (msg.type == MsgType::Version && msg.a <= static_cast<uint8_t>(UpdateState::ByHand))
                    {
                        c->version = static_cast<Version>(msg.x);
                        c->update = static_cast<UpdateState>(msg.a);
                        c->news = true;
                    }
                    if (msg.type == MsgType::Listening)
                    {
                        c->clipboardPort = std::clamp(msg.x, -1, 0xFFFF);
                        if (msg.x < 0) c->clipboardWasOff = true;
                    }
                    else if (IsAboutClipboard(msg.type) && m_router.Handle(c->number, msg)) m_onClients();
                },
                [this, c](Session& session)
                {
                    c->state = Connection::State::Clipboard;
                    if (++m_transfers <= MaxTransfers) m_clipboard.Serve(session);
                    --m_transfers;
                });
            c->state = Connection::State::Ended;
        });
}

void HostServer::TakeNews()
{
    bool changed = false;
    for (const ConnectionPtr& connection : m_connections)
    {
        changed |= connection->news.exchange(false);
        if (connection->met || connection->state != Connection::State::Ready) continue;
        Meet(connection);
        changed = true;
    }
    std::erase_if(m_connections,
                  [&](const ConnectionPtr& connection)
                  {
                      if (connection->state != Connection::State::Ended) return false;
                      connection->thread.join();
                      if (connection->met)
                      {
                          // What was wrong with another computer in the meantime is old.
                          m_quiet = Status::Waiting;
                          const std::scoped_lock lock(m_mutex);
                          changed |= std::erase(m_online, connection) > 0;
                      }
                      else if (connection->result == LinkResult::WrongVersion) m_quiet = Status::WrongVersion;
                      else if (connection->result == LinkResult::WrongCode) m_quiet = Status::WrongCode;
                      return true;
                  });
    if (changed) m_onClients();
}

void HostServer::Meet(const ConnectionPtr& connection)
{
    connection->met = true;
    m_quiet = Status::Waiting;
    const std::scoped_lock lock(m_mutex);
    // The same computer once more: the old connection is dead, only nobody has noticed it yet.
    if (const ConnectionPtr old = FindOnline(connection->client.id))
    {
        old->link.Interrupt();
        std::erase(m_online, old);
    }
    m_online.push_back(connection);
    m_list.Meet(connection->client, m_side);
}

void HostServer::GiveClients()
{
    std::vector<HostInput::Client> clients;
    std::vector<Given> given;
    {
        const std::scoped_lock lock(m_mutex);
        for (const KnownClient& known : m_list.All())
        {
            const ConnectionPtr connection = FindOnline(known.id);
            if (!connection) continue;
            connection->link.SetRate(known.rate);
            if (known.stopped) continue;
            clients.push_back({connection->number, known.side, [connection](const Msg& msg) { connection->link.Post(msg); },
                               known.id, known.swapCtrlAndWin});
            given.emplace_back(connection->number, known.side, known.swapCtrlAndWin);
        }
    }

    if (clients.empty())
    {
        if (m_capturing) m_capture.Stop();
        m_capturing = m_captureFailed = false;
        m_nextTry = {};
        m_input.SetClients({});
    }
    else if (m_capturing)
    {
        if (given != m_given) m_capture.Run([this, clients] { m_input.SetClients(clients); });
    }
    else if (const auto now = std::chrono::steady_clock::now(); now >= m_nextTry)
    {
        m_input.SetClients(std::move(clients));
        m_capturing = m_capture.Start(m_input);
        m_captureFailed = !m_capturing;
        if (m_captureFailed)
        {
            m_capture.Stop();
            m_nextTry = std::chrono::steady_clock::now() + CaptureRetry;
        }
    }
    m_given = std::move(given);
}

// Who is there, and where the cursor is. The router tells them what follows from it.
void HostServer::RouteCopies()
{
    const bool wasOff = m_clipboardWasOff.exchange(false);
    const bool on = m_clipboardOn;
    const uint32_t active = m_active;
    std::vector<CopyRouter::Computer> computers;
    // For the router the host is a computer like the others.
    computers.push_back({.number = CopyRouter::Host,
                         .address = 0,
                         .port = m_port,
                         .active = active == CopyRouter::Host,
                         .paused = !on || wasOff,
                         .post = [this](const Msg& msg) { m_clipboard.Handle(msg); }});
    {
        const std::scoped_lock lock(m_mutex);
        for (const KnownClient& known : m_list.All())
            if (const ConnectionPtr connection = FindOnline(known.id))
            {
                const int32_t port = connection->clipboardPort;
                const bool clientWasOff = connection->clipboardWasOff.exchange(false);
                computers.push_back({.number = connection->number,
                                     .address = connection->address,
                                     .port = static_cast<uint16_t>(std::max(port, 0)),
                                     .active = active == connection->number,
                                     .paused = known.stopped || !on || port < 0 || clientWasOff,
                                     .post = [connection](const Msg& msg) { connection->link.Post(msg); }});
            }
    }
    if (m_router.SetComputers(computers)) m_onClients();
}

void HostServer::HandleClipboard(const Msg& msg)
{
    if (m_router.Handle(CopyRouter::Host, msg)) m_onClients();
}

void HostServer::Report()
{
    Status status = m_quiet;
    {
        const std::scoped_lock lock(m_mutex);
        if (!m_online.empty()) status = m_captureFailed ? Status::HookFailed : Status::Connected;
    }
    if (status != std::exchange(m_reported, status)) m_onStatus(status);
}

HostServer::ConnectionPtr HostServer::FindOnline(const ClientId& id) const
{
    const auto it = std::ranges::find_if(m_online, [&](const ConnectionPtr& c) { return c->client.id == id; });
    return it == m_online.end() ? nullptr : *it;
}

void HostServer::Change(const std::function<void(ClientList&)>& change)
{
    {
        const std::scoped_lock lock(m_mutex);
        const ClientList old = m_list;
        change(m_list);
        if (m_list == old) return;
    }
    m_onClients();
}

void HostServer::SetList(ClientList clients)
{
    const std::scoped_lock lock(m_mutex);
    m_list = std::move(clients);
}

ClientList HostServer::List() const
{
    const std::scoped_lock lock(m_mutex);
    return m_list;
}

std::vector<ClientState> HostServer::Clients() const
{
    const std::scoped_lock lock(m_mutex);
    std::vector<ClientState> out;
    for (const KnownClient& known : m_list.All())
    {
        const ConnectionPtr connection = FindOnline(known.id);
        ClientState state{.client = known, .connected = connection != nullptr};
        if (connection)
        {
            state.active = connection->number == m_active;
            state.address = connection->address;
            state.version = connection->version;
            if (m_wanted && state.version != m_wanted) state.update = connection->update;
            // The client does not say which version has failed. If it was another one, this one has not been tried yet.
            // An order that the client has carried out says nothing.
            const auto ordered = m_ordered.find(known.id);
            if (state.update == UpdateState::Failed && ordered != m_ordered.end() && ordered->second != m_wanted
                && ordered->second != state.version)
                state.update = UpdateState::Ready;
            state.test = IsTest(state.version, m_released);
            state.copy = m_router.StateOf(connection->number);
        }
        out.push_back(std::move(state));
    }
    return out;
}

void HostServer::Place(const ClientId& id, std::optional<Side> side)
{
    Change([&](ClientList& list) { list.Place(id, side); });
}

void HostServer::SetStopped(const ClientId& id, bool stopped)
{
    Change([&](ClientList& list) { list.SetStopped(id, stopped); });
}

void HostServer::SetSwap(const ClientId& id, bool swapCtrlAndWin)
{
    Change([&](ClientList& list) { list.SetSwap(id, swapCtrlAndWin); });
}

void HostServer::SetRate(const ClientId& id, int rate)
{
    Change([&](ClientList& list) { list.SetRate(id, rate); });
}

bool HostServer::Forget(const ClientId& id)
{
    bool forgotten = false;
    Change(
        [&](ClientList& list)
        {
            if (FindOnline(id)) return;
            list.Forget(id);
            forgotten = true;
        });
    return forgotten;
}

void HostServer::SetFirstSide(Side side)
{
    const std::scoped_lock lock(m_mutex);
    m_side = side;
}

PingStats HostServer::TakePing(const ClientId& id)
{
    const std::scoped_lock lock(m_mutex);
    const ConnectionPtr connection = FindOnline(id);
    return connection ? connection->link.TakePing() : PingStats{};
}

void HostServer::SetWanted(Version version, bool testChannel)
{
    const std::scoped_lock lock(m_mutex);
    m_wanted = version;
    m_wantedTest = testChannel;
}

void HostServer::SetReleased(Version version)
{
    const std::scoped_lock lock(m_mutex);
    m_released = version;
}

void HostServer::UpdateClients()
{
    const std::scoped_lock lock(m_mutex);
    Msg order;
    order.type = MsgType::Channel;
    order.a = m_wantedTest;
    order.x = static_cast<int32_t>(m_wanted);
    for (const ConnectionPtr& connection : m_online)
    {
        const UpdateState state = connection->update;
        if (!m_wanted || connection->version == m_wanted) continue;
        if (state == UpdateState::ByHand || state == UpdateState::Working) continue;
        // It will say so itself, but the button must not work twice until then.
        connection->update = UpdateState::Working;
        m_ordered[connection->client.id] = m_wanted;
        connection->link.Post(order);
    }
}

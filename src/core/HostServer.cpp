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
constexpr std::chrono::seconds CaptureRetry{2};
}

struct HostServer::Connection
{
    enum class State { Greeting, Ready, Ended };

    Connection(uint32_t n, Ip4 a) : number(n), address(a) {}

    const uint32_t number; // Never repeats.
    const Ip4 address;
    Link link;
    ClientInfo client;                       // Does not change since Ready.
    LinkResult result = LinkResult::HandshakeFailed; // Since Ended.
    std::atomic<State> state{State::Greeting};
    bool met = false; // Only for the thread in Run.
    std::thread thread;
};

HostServer::HostServer(Desktop& desktop, Capture& capture, std::function<void(Status)> onStatus, std::function<void()> onClients,
                       uint16_t port, Ip4 listenOn)
    : m_capture(capture), m_onStatus(std::move(onStatus)), m_onClients(std::move(onClients)), m_port(port), m_listenOn(listenOn),
      m_input(desktop, capture,
              [this](uint32_t connection)
              {
                  m_active = connection;
                  m_onClients();
              })
{
}

void HostServer::Run(const Key256& master, const std::atomic<bool>& stop)
{
    const Socket listener = Listen(m_port, m_listenOn);
    if (listener == NoSocket) return m_onStatus(Status::PortBusy);

    m_quiet = Status::Waiting;
    m_reported.reset();
    m_nextTry = {};
    while (!stop)
    {
        TakeNews();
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
}

void HostServer::Accept(Socket socket, Ip4 address, const Key256& master)
{
    const auto greeting = [](const ConnectionPtr& c) { return c->state == Connection::State::Greeting; };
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
                });
            c->state = Connection::State::Ended;
        });
}

void HostServer::TakeNews()
{
    bool changed = false;
    for (const ConnectionPtr& connection : m_connections)
    {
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
    std::vector<std::pair<uint32_t, std::optional<Side>>> given;
    {
        const std::scoped_lock lock(m_mutex);
        for (const KnownClient& known : m_list.All())
        {
            const ConnectionPtr connection = FindOnline(known.id);
            if (!connection || known.stopped) continue;
            clients.push_back(
                {connection->number, known.side, [connection](const Msg& msg) { connection->link.Post(msg); }, known.id});
            given.emplace_back(connection->number, known.side);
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
        out.push_back(
            {known, connection != nullptr, connection && connection->number == m_active, connection ? connection->address : 0});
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

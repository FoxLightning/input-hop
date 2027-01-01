#include "SharedClipboard.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <system_error>
#include <utility>

#include "FileList.h"
#include "System.h"

namespace fs = std::filesystem;

namespace
{
using namespace std::chrono_literals;

constexpr uint32_t GreetingMs = 3500;
// In a local network a computer answers within some milliseconds, on a sleepy Wi-Fi within some hundred. Then the other way is tried.
constexpr uint64_t ConnectMs = 1000;
constexpr auto CallTimeout = 5s;
constexpr auto LookInterval = 50ms;
constexpr auto ListenRetry = 5s;
// In place of a port, see MsgType::Listening.
constexpr int32_t Off = -1;
// Programs ask several times for one paste. After a failure they must not all wait again, and what has come is fresh enough.
constexpr auto SamePaste = 3s, SameFailure = 1s;
// Shorter transfers show nothing: it would only flicker.
constexpr auto ShowAfter = 500ms;
// Nobody can make this computer open more threads than this, and who does not know the code only half of them.
constexpr size_t MaxWorkers = 64;
// The host answers at once. If it does not, it does not know this computer yet.
constexpr auto AnnounceTime = 1s;
// The host needs a moment until it has a place for a client that has just connected.
constexpr auto TellAgainAfter = 500ms;

// Somebody who has pasted may have to try both ways first.
constexpr auto LateTime = 10s;

std::string FolderName(uint64_t ticket, uint32_t number)
{
    char name[40];
    std::snprintf(name, sizeof(name), "%016" PRIx64 "-%" PRIu32, ticket, number);
    return name;
}

// Deleting many files takes a while, and nobody has to wait for that: what is left at the end of the program goes at the next
// start. work: must not need anything of the SharedClipboard.
void Later(std::function<void()> work)
{
    std::thread(
        [work = std::move(work)]() mutable
        {
            KeepThreadSlow();
            work();
            work = {};
        })
        .detach();
}
}

// A socket that CloseDown can end.
class SharedClipboard::OpenSocket
{
public:
    // owns: closes it at the end.
    OpenSocket(SharedClipboard& all, const TimePtr& time, Socket socket, bool owns) : m_all(all), m_socket(socket), m_owns(owns)
    {
        const std::scoped_lock lock(all.m_mutex);
        all.m_sockets.insert(socket);
        if (time->over) Shutdown(socket);
    }
    ~OpenSocket()
    {
        {
            const std::scoped_lock lock(m_all.m_mutex);
            m_all.m_sockets.erase(m_socket);
        }
        if (m_owns) Close(m_socket);
    }
    OpenSocket(const OpenSocket&) = delete;
    OpenSocket& operator=(const OpenSocket&) = delete;

private:
    SharedClipboard& m_all;
    const Socket m_socket;
    const bool m_owns;
};

SharedClipboard::SharedClipboard(SystemClipboard& system, std::function<void()> onNews, uint16_t hostPort, uint16_t ownPort,
                                 Ip4 listenOn)
    : m_system(system), m_onNews(std::move(onNews)), m_hostPort(hostPort), m_ownPort(ownPort), m_listenOn(listenOn)
{
    m_alive->all = this;
}

SharedClipboard::~SharedClipboard()
{
    Stop();
    const std::scoped_lock lock(m_alive->mutex);
    m_alive->all = nullptr;
}

void SharedClipboard::Start(const Key256& master, bool isHost, std::function<void(const Msg&)> toHost)
{
    Stop();
    m_master = master;
    m_isHost = isHost;
    m_toHost = std::move(toHost);
    m_started = true;
    if (m_on) Open();
}

void SharedClipboard::Stop()
{
    if (!std::exchange(m_started, false)) return;
    if (m_on) CloseDown();
    const std::scoped_lock lock(m_mutex);
    m_host = 0;
    m_deaf.clear();
}

void SharedClipboard::SetOn(bool on)
{
    if (std::exchange(m_on, on) == on || !m_started) return;
    // The real port comes when it is open. But the next copy may come before that.
    if (on && !m_isHost) TellPort(0);
    if (on) return Open();
    CloseDown();
    if (!m_isHost) TellPort(Off);
}

// When it is off, the host takes back what was copied here, and offers nothing.
void SharedClipboard::TellPort(int32_t port) const
{
    Msg msg;
    msg.type = MsgType::Listening;
    msg.x = port;
    m_toHost(msg);
}

void SharedClipboard::Open()
{
    // Only once: later a program may still be reading what this one has fetched.
    std::vector<fs::path> left;
    std::error_code error;
    if (!std::exchange(m_cleaned, true))
        for (fs::directory_iterator it(m_system.Folder(), error); !error && it != fs::directory_iterator(); it.increment(error))
            left.push_back(it->path());
    if (!left.empty())
        Later(
            [left = std::move(left)]
            {
                std::error_code ignored;
                for (const fs::path& path : left) fs::remove_all(path, ignored);
            });
    uint64_t name = 0;
    RandomBytes(&name, sizeof(name));
    const auto time = std::make_shared<Time>();
    {
        const std::scoped_lock lock(m_mutex);
        m_time = time;
        m_line.clear();
        m_folder = m_system.Folder() / FolderName(name, 0);
    }
    m_system.Watch([this](const CopyInfo& info) { OnCopy(info); });
    if (!m_isHost) Work(time, [this, time] { Listen(time); });
}

void SharedClipboard::CloseDown()
{
    m_system.Unwatch();
    std::list<Worker> workers;
    std::vector<std::shared_ptr<Fetch>> fetches;
    {
        const std::scoped_lock lock(m_mutex);
        // From here on nothing new begins.
        m_time->over = true;
        m_time.reset();
        workers.swap(m_workers);
        fetches = m_running;
        if (m_fetch) fetches.push_back(m_fetch);
    }
    // Whoever waits for them wakes up.
    for (const auto& fetch : fetches) fetch->Abandon();
    {
        const std::scoped_lock lock(m_mutex);
        for (const Socket socket : m_sockets) Shutdown(socket);
    }
    for (Worker& worker : workers) worker.thread.join();
    {
        const std::scoped_lock lock(m_promiseMutex);
        m_system.Withdraw();
    }
    {
        const std::scoped_lock lock(m_mutex);
        m_own = {};
        m_ownTicket = m_lateTicket = m_nextTicket = m_promised = 0;
        m_outdated = false;

        // fetches still holds them: nothing slow may happen while this is locked.
        m_fetch.reset();
        m_line.clear();
        m_running.clear();
        m_announced.reset();
        m_called.clear();
        m_problem = CopyProblem::None;
    }
    // Who still reads from them keeps them.
    if (!fetches.empty()) Later([fetches = std::move(fetches)] {});
    Tell();
}

// A thread of its own. CloseDown waits for it. False if it is too late for that.
bool SharedClipboard::Work(const TimePtr& time, std::function<void()> work)
{
    const std::scoped_lock lock(m_mutex);
    if (time->over) return false;
    for (auto it = m_workers.begin(); it != m_workers.end();)
    {
        const auto next = std::next(it);
        if (*it->ended)
        {
            it->thread.join();
            m_workers.erase(it);
        }
        it = next;
    }
    if (m_workers.size() >= MaxWorkers) return false;
    Worker worker{.thread = {}, .ended = std::make_shared<std::atomic<bool>>(false)};
    try
    {
        worker.thread = std::thread(
            [work = std::move(work), ended = worker.ended]() mutable
            {
                KeepThreadSlow();
                work();
                // What it holds may take a while to go: the files of a transfer.
                work = {};
                *ended = true;
            });
    }
    catch (const std::system_error&)
    {
        // This computer has no room for another thread.
        return false;
    }
    m_workers.push_back(std::move(worker));
    return true;
}

// Deleting its files may take a while, and the thread that brings the mouse must not wait for that.
void SharedClipboard::Forget(std::shared_ptr<Fetch> fetch)
{
    const TimePtr time = CurrentTime();
    if (fetch && time) Work(time, [fetch = std::move(fetch)]() mutable { fetch.reset(); });
}

SharedClipboard::TimePtr SharedClipboard::CurrentTime() const
{
    const std::scoped_lock lock(m_mutex);
    return m_time;
}

// A client takes connections too, otherwise two clients could not reach each other. But only since it knows its host.
void SharedClipboard::Listen(const TimePtr& time)
{
    Socket listener = NoSocket;
    Clock::time_point nextTry;
    uint32_t told = 0;
    bool toldPort = false;
    std::optional<Clock::time_point> tellAgain;
    while (!time->over)
    {
        uint32_t connections = 0;
        Ip4 host = 0;
        {
            const std::scoped_lock lock(m_mutex);
            host = m_host;
            connections = m_connections;
        }
        if (host && listener == NoSocket && Clock::now() >= nextTry)
        {
            listener = ::Listen(m_ownPort, m_listenOn);
            nextTry = Clock::now() + ListenRetry;
        }
        const bool open = listener != NoSocket;
        if (host && (told != connections || toldPort != open))
        {
            if (told != connections) tellAgain = Clock::now() + TellAgainAfter;
            told = connections;
            toldPort = open;
            TellPort(open ? m_ownPort : 0);
        }
        // For the host this is another client now, and it does not know what is going on here.
        if (tellAgain && Clock::now() >= *tellAgain)
        {
            tellAgain.reset();
            {
                const std::scoped_lock order(m_tellMutex);
                m_told = {};
            }
            Tell();
        }
        if (!open)
        {
            std::this_thread::sleep_for(LookInterval);
            continue;
        }
        if (!WaitReadable(listener, static_cast<long>(LookInterval.count()))) continue;
        Ip4 peer = 0;
        const Socket s = AcceptLocal(listener, peer);
        if (s == NoSocket) continue;
        bool full = false;
        {
            const std::scoped_lock lock(m_mutex);
            full = std::ranges::count_if(m_workers, [](const Worker& w) { return !*w.ended; })
                >= static_cast<std::ptrdiff_t>(MaxWorkers / 2);
        }
        if (full)
        {
            Close(s);
            continue;
        }
        const auto serve = [this, time, s]
        {
            const OpenSocket open(*this, time, s, true);
            PrepareForInput(s, GreetingMs);
            Session session{.socket = s, .tx = {}, .rx = {}};
            Purpose purpose = Purpose::Input;
            // This is not a host: nobody can send input here.
            if (!Greet(session, m_master, true, purpose) && purpose == Purpose::Clipboard) Serve(session);
        };
        if (!Work(time, serve)) Close(s);
    }
    if (listener != NoSocket) Close(listener);
}

void SharedClipboard::Connected(Ip4 host)
{
    bool off = false;
    {
        const std::scoped_lock lock(m_mutex);
        m_host = host;
        ++m_connections;
        // It may be another network now.
        m_deaf.clear();
        off = !m_time;
    }
    if (off) TellPort(Off);
}

// The host does not know any more what was copied here, and nobody tells this computer when the last copy is gone.
void SharedClipboard::Disconnected()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_host = 0;
        m_ownTicket = m_lateTicket = m_nextTicket = 0;
    }
    TakeOffer({});
    m_onNews();
}

void SharedClipboard::OnCopy(const CopyInfo& info)
{
    Msg msg;
    msg.type = MsgType::Copied;
    msg.a = static_cast<uint8_t>(info.kind);
    msg.x = info.count;
    std::shared_ptr<Fetch> old;
    {
        const std::scoped_lock lock(m_mutex);
        if (!m_time) return;
        m_own = info;
        // What was there before is gone.
        m_ownTicket = m_lateTicket = 0;
        msg.y = ++m_ownNumber;
        m_promised = 0; // The copy has taken its place.
        // The host answers only what it can offer to others.
        m_announced.reset();
        if (info.kind != CopyKind::None) m_announced = Clock::now();
        // An emptied clipboard is no copy.
        if (info != CopyInfo{}) m_problem = CopyProblem::None;
        if (m_fetch && m_fetch->Ended()) old = std::move(m_fetch);
    }
    Forget(std::move(old));
    m_toHost(msg);
    m_onNews();
}

void SharedClipboard::Handle(const Msg& msg)
{
    switch (msg.type)
    {
    case MsgType::Ticket:
    {
        const std::scoped_lock lock(m_mutex);
        m_nextTicket = TicketOf(msg);
        return;
    }
    case MsgType::Grant:
    {
        bool all = false;
        {
            const std::scoped_lock lock(m_mutex);
            // If it is for an older copy, the host will hear about the new one in a moment.
            if (msg.x == m_ownNumber) m_announced.reset();
            if (!m_nextTicket)
            {
                all = !msg.x;
                m_lateTicket = msg.x ? m_ownTicket : 0;
                m_lateUntil = Clock::now() + LateTime;
                m_ownTicket = 0;
            }
            else if (msg.x == m_ownNumber && m_time) m_ownTicket = m_nextTicket;
        }
        if (all) EndAll(true);
        return m_onNews();
    }
    case MsgType::Offer:
    {
        Promise promise{.ticket = 0, .info = OfferedCopy(msg), .place = OfferedPlace(msg)};
        {
            const std::scoped_lock lock(m_mutex);
            promise.ticket = m_nextTicket;
        }
        if (!promise.ticket && promise.place.address) EndAll(false);
        return TakeOffer(promise);
    }
    case MsgType::Call:
        if (const TimePtr time = CurrentTime())
        {
            const Place place{static_cast<Ip4>(msg.x), static_cast<uint16_t>(msg.y)};
            uint64_t ticket = 0;
            {
                const std::scoped_lock lock(m_mutex);
                ticket = m_nextTicket;
                if (!m_calling.emplace(place.address, place.port).second) return;
            }
            const auto done = [this, place]
            {
                const std::scoped_lock lock(m_mutex);
                m_calling.erase({place.address, place.port});
            };
            const auto call = [this, time, place, ticket, done]
            {
                Call(time, place, ticket);
                done();
            };
            if (!Work(time, call)) done();
        }
        return;
    default: return;
    }
}

// This computer was paused. giving: ends what it gives, otherwise what it gets.
void SharedClipboard::EndAll(bool giving)
{
    std::vector<std::shared_ptr<Fetch>> fetches;
    TimePtr time;
    {
        const std::scoped_lock lock(m_mutex);
        time = m_time;
        if (giving)
            for (const Socket socket : m_givingTo) Shutdown(socket);
        else fetches = m_running;
    }
    // On a thread of its own: this one may come from the router, and the end of a transfer goes back there.
    if (time && !fetches.empty())
        Work(time,
             [fetches = std::move(fetches)]
             {
                 for (const auto& fetch : fetches) fetch->Cancel();
             });
}

void SharedClipboard::TakeOffer(const Promise& promise)
{
    const std::scoped_lock order(m_promiseMutex);
    TimePtr time;
    bool withdraw = false;
    std::shared_ptr<Fetch> old;
    const bool nothing = !promise.ticket || promise.info.kind == CopyKind::None;
    {
        const std::scoped_lock lock(m_mutex);
        time = m_time;
        if (!time) return;
        // What was copied here a moment ago is newer, and the host is just hearing about it.
        if (!nothing && m_announced && Clock::now() - *m_announced < AnnounceTime) return;
        if (!nothing) m_place = promise.place;
        // Only the place is new.
        if (!nothing && m_promised == promise.ticket) return;
        // What has come already, or is on its way, can still be pasted.
        withdraw = nothing && m_promised && !(m_fetch && m_fetch->Ticket() == m_promised && !m_fetch->Failed());
        m_outdated = nothing && !withdraw;
        if (!nothing)
        {
            m_promised = promise.ticket;
            m_problem = CopyProblem::None;
            // The promise takes the place of what was copied here.
            m_lateTicket = 0;
        }
        else if (withdraw) m_promised = 0;
        if (!nothing && m_fetch && m_fetch->Ended() && m_fetch->Ticket() != promise.ticket) old = std::move(m_fetch);
    }
    if (time->over) return;
    if (withdraw) m_system.Withdraw();
    if (!nothing)
        m_system.Offer(promise.info,
                       [alive = m_alive, time, promise](bool everything)
                       {
                           const std::scoped_lock lock(alive->mutex);
                           if (alive->all) return alive->all->Get(time, promise, everything);
                           const auto nobody = std::make_shared<Fetch>(promise.ticket, promise.info, fs::path(), nullptr, [] {});
                           nobody->Cancel();
                           return nobody;
                       });
    Forget(std::move(old));
}

// Somebody pastes here, or wants to know what there is.
std::shared_ptr<Fetch> SharedClipboard::Get(const TimePtr& time, const Promise& promise, bool everything)
{
    const auto isFresh = [](const Fetch& fetch)
    {
        const auto now = Clock::now();
        // It only looked, and nobody wanted more.
        if (fetch.Failed() && !fetch.Begun()) return false;
        // Later the files may be others there, but a text is as it was copied.
        if (fetch.Ended())
            return (fetch.IsText() && !fetch.Failed()) || now - fetch.EndedAt() < (fetch.Failed() ? SameFailure : SamePaste);
        // Both pastes wait for the same transfer. If nobody has pasted yet, the list gets old.
        return fetch.Begun() || now - fetch.MadeAt() < SamePaste;
    };
    std::shared_ptr<Fetch> fetch, old;
    {
        const std::scoped_lock lock(m_mutex);
        const bool same = m_fetch && m_fetch->Ticket() == promise.ticket;
        // Nobody has the copy any more, but it is here.
        const bool kept = same && m_outdated && m_fetch->Ended() && !m_fetch->Failed();
        if (kept || (same && isFresh(*m_fetch)))
        {
            if (everything) m_fetch->Begin();
            return Fetch::Share(m_fetch);
        }
        const fs::path folder =
            promise.info.kind == CopyKind::Text ? fs::path() : m_folder / FolderName(promise.ticket, ++m_folders);
        fetch = std::make_shared<Fetch>(
            promise.ticket, promise.info, folder, same ? m_fetch : nullptr, [this] { Tell(); }, everything,
            m_system.NeedsNames());
        if (!time->over)
        {
            m_running.push_back(fetch);
            old = std::exchange(m_fetch, fetch);
            m_problem = CopyProblem::None;
            if (everything && !fetch->IsText()) m_line.push_back(fetch);
        }
    }
    std::shared_ptr<Fetch> shared = Fetch::Share(fetch);
    // If nobody works on it, it has to end here.
    if (!Work(time, [this, time, promise, fetch] { Run(time, promise, fetch); }))
    {
        fetch->Cancel();
        const std::scoped_lock lock(m_mutex);
        std::erase(m_line, fetch);
        std::erase(m_running, fetch);
    }
    Forget(std::move(old));
    return shared;
}

void SharedClipboard::Run(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch)
{
    if (!GetDirectly(time, promise, fetch)) GetByCall(time, promise, fetch);
    bool withdraw = false;
    {
        const std::scoped_lock lock(m_mutex);
        std::erase(m_line, fetch);
        std::erase(m_running, fetch);
        // Whoever only wanted to see the list did not paste anything.
        if (const CopyProblem problem = fetch->Problem(); problem != CopyProblem::None && fetch->Begun()) m_problem = problem;
        // The promise was only kept for this one.
        withdraw = m_outdated && m_promised == fetch->Ticket() && fetch->Failed();
        if (withdraw) m_promised = 0;
    }
    if (withdraw)
    {
        const std::scoped_lock lock(m_promiseMutex);
        if (!time->over) m_system.Withdraw();
    }
    Tell();
}

// Where the computer with this copy takes connections. Needs m_mutex.
Place SharedClipboard::PlaceOf(const Promise& promise) const
{
    if (!promise.place.address) return {m_host, m_hostPort};
    // It may have found a port only later.
    return promise.ticket == m_promised ? m_place : promise.place;
}

// True if the two could talk, also if it has failed afterwards.
bool SharedClipboard::GetDirectly(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch)
{
    Place place;
    {
        const std::scoped_lock lock(m_mutex);
        place = PlaceOf(promise);
        if (!place.address || !place.port || m_deaf.contains({place.address, place.port})) return false;
    }
    const Socket s = Connect(place.address, place.port, ConnectMs, time->over);
    if (s != NoSocket)
    {
        const OpenSocket open(*this, time, s, true);
        PrepareForInput(s, GreetingMs);
        Session session{.socket = s, .tx = {}, .rx = {}};
        Purpose purpose = Purpose::Clipboard;
        if (!Greet(session, m_master, false, purpose) && SendAsk(session, promise.ticket, AskRole::Wants))
        {
            Receive(time, session, fetch);
            return true;
        }
    }
    return false;
}

// The other computer connects to this one: then one open firewall of the two is enough.
void SharedClipboard::GetByCall(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_called.push_back(fetch);
    }
    m_toHost(TicketMessage(MsgType::Call, promise.ticket));
    const auto isWaiting = [&]
    {
        const std::scoped_lock lock(m_mutex);
        return std::ranges::find(m_called, fetch) != m_called.end();
    };
    const auto until = Clock::now() + CallTimeout;
    while (isWaiting() && !fetch->Ended() && !time->over && Clock::now() < until)
    {
        std::this_thread::sleep_for(LookInterval / 5);
        Tell();
    }

    bool nobody = false;
    {
        const std::scoped_lock lock(m_mutex);
        nobody = std::erase(m_called, fetch) > 0;
        if (const Place place = PlaceOf(promise); !nobody && place.port) m_deaf.emplace(place.address, place.port);
    }
    if (nobody) return fetch->DoWithout(CopyProblem::Unreachable);
    // The thread that has taken the connection does the rest.
    while (!fetch->Ended()) std::this_thread::sleep_for(LookInterval / 5);
}

void SharedClipboard::Receive(const TimePtr& time, Session& session, const std::shared_ptr<Fetch>& fetch)
{
    fetch->Receive(session,
                   [&]
                   {
                       if (time->over) fetch->Cancel();
                       const std::scoped_lock lock(m_mutex);
                       if (time->over || fetch->Ended()) return false;
                       // First only the list was wanted.
                       if (std::ranges::find(m_line, fetch) == m_line.end()) m_line.push_back(fetch);
                       return m_line.front() == fetch;
                   });
    const std::scoped_lock lock(m_mutex);
    // After Cancel nothing is left, not even the folder around it. Does nothing if there is something in it.
    std::error_code error;
    fs::remove(m_folder, error);
}

void SharedClipboard::Serve(Session& session)
{
    KeepThreadSlow();
    const TimePtr time = CurrentTime();
    if (!time) return;
    const OpenSocket open(*this, time, session.socket, false);
    PrepareForInput(session.socket, SilenceMs);
    uint64_t ticket = 0;
    AskRole role{};
    if (!ReceiveAsk(session, ticket, role)) return;
    if (role == AskRole::Wants) return GiveTo(time, session, ticket);

    std::shared_ptr<Fetch> fetch;
    {
        const std::scoped_lock lock(m_mutex);
        const auto called = std::ranges::find(m_called, ticket, &Fetch::Ticket);
        if (called == m_called.end()) return;
        fetch = *called;
        m_called.erase(called);
    }
    Receive(time, session, fetch);
}

// Another computer has called for what was copied here.
void SharedClipboard::Call(const TimePtr& time, Place place, uint64_t ticket)
{
    {
        const std::scoped_lock lock(m_mutex);
        if (!place.address) place = {m_host, m_hostPort};
    }
    if (!ticket || !place.address || !place.port) return;
    const Socket s = Connect(place.address, place.port, ConnectMs * 3, time->over);
    if (s == NoSocket) return;
    const OpenSocket open(*this, time, s, true);
    PrepareForInput(s, GreetingMs);
    Session session{.socket = s, .tx = {}, .rx = {}};
    Purpose purpose = Purpose::Clipboard;
    if (!Greet(session, m_master, false, purpose) && SendAsk(session, ticket, AskRole::Has)) GiveTo(time, session, ticket);
}

void SharedClipboard::GiveTo(const TimePtr& time, Session& session, uint64_t ticket)
{
    // So that EndAll finds it.
    const auto known = [&](bool now)
    {
        const std::scoped_lock lock(m_mutex);
        if (now) m_givingTo.insert(session.socket);
        else m_givingTo.erase(session.socket);
    };
    known(true);
    GiveKnown(time, session, ticket);
    known(false);
}

void SharedClipboard::GiveKnown(const TimePtr& time, Session& session, uint64_t ticket)
{
    PrepareForInput(session.socket, SilenceMs);
    CopyInfo info;
    const auto stillThere = [&]
    {
        const std::scoped_lock lock(m_mutex);
        info = m_own;
        return ticket && (ticket == m_ownTicket || (ticket == m_lateTicket && Clock::now() < m_lateUntil));
    };
    // Whoever has no ticket from the host gets nothing, also if it knows the code.
    if (!stillThere()) return RefuseToGive(session, CopyProblem::Gone);

    Given given;
    if (info.kind == CopyKind::Text)
    {
        std::optional<std::string> text = m_system.ReadText();
        if (!text) return RefuseToGive(session, CopyProblem::Gone);
        if (text->size() > MaxTextSize) return RefuseToGive(session, CopyProblem::TooLarge);
        given.text = std::move(*text);
        given.list.info = {CopyKind::Text, 1};
        given.list.entries.push_back({.path = {}, .folder = false, .program = false, .size = given.text.size(), .changed = 0});
    }
    else
    {
        auto heard = Clock::now();
        const std::vector<fs::path> copied = m_system.ReadFiles();
        given.list = FindFiles(copied, given.places,
                               [&]
                               {
                                   if (time->over) return false;
                                   if (Clock::now() - heard < PatienceInterval) return true;
                                   heard = Clock::now();
                                   return AskForPatience(session);
                               });
        if (given.list.entries.empty())
            return RefuseToGive(session, given.list.leftOut ? CopyProblem::Nothing : CopyProblem::Gone);
        if (given.list.entries.size() > MaxEntries || TotalSize(given.list.entries) > MaxFilesSize)
            return RefuseToGive(session, CopyProblem::TooLarge);
    }
    given.list.from = OwnName();
    // Something else may have been copied while this was read.
    if (!stillThere() || time->over) return RefuseToGive(session, CopyProblem::Gone);

    std::optional<std::list<Giving>::iterator> shown;
    Give(session, given,
         [&]
         {
             if (shown) return Tell();
             {
                 const std::scoped_lock lock(m_mutex);
                 shown = m_giving.insert(m_giving.end(), {given.list.info, Clock::now()});
             }
         });
    if (!shown) return;
    {
        const std::scoped_lock lock(m_mutex);
        m_giving.erase(*shown);
    }
    Tell();
}

// Files before text: they take longer. Needs m_mutex.
std::shared_ptr<Fetch> SharedClipboard::Shown() const
{
    std::shared_ptr<Fetch> fetch = m_line.empty() ? m_fetch : m_line.front();
    if (!fetch || fetch->Ended()) return nullptr;
    const auto begun = fetch->Begun();
    return begun && Clock::now() - *begun >= ShowAfter ? fetch : nullptr;
}

SharedClipboard::Progress SharedClipboard::Now() const
{
    const std::scoped_lock lock(m_mutex);
    Progress now;
    if (const std::shared_ptr<Fetch> fetch = Shown())
    {
        now.state = fetch->State();
        now.state.waiting = static_cast<uint8_t>(std::min<size_t>(m_line.empty() ? 0 : m_line.size() - 1, UINT8_MAX));
        now.from = fetch->From();
        now.time = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - fetch->Begun().value_or(Clock::now()));
    }
    now.state.problem = m_problem;
    if (m_ownTicket) now.state.copied = m_own;
    for (const Giving& giving : m_giving)
        if (Clock::now() - giving.since >= ShowAfter) now.state.giving = giving.info;
    return now;
}

void SharedClipboard::Cancel()
{
    std::shared_ptr<Fetch> fetch;
    {
        const std::scoped_lock lock(m_mutex);
        fetch = Shown();
    }
    if (fetch) fetch->Cancel();
}

// The host shows it in its window, and this computer in its own.
void SharedClipboard::Tell()
{
    {
        const std::scoped_lock order(m_tellMutex);
        CopyState state = Now().state;
        // Who has the last copy is known to the host already.
        state.copied = {};
        if (state == m_told) return;
        const CopyState old = std::exchange(m_told, state);
        if (state.giving != old.giving) m_toHost(GivingMessage(state.giving));
        state.giving = {};
        CopyState before = old;
        before.giving = {};
        if (state != before) m_toHost(GettingMessage(state));
    }
    m_onNews();
}

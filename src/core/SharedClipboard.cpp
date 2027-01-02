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
// If nobody has come after this time, the call may have been lost: the host and the other computer take only one at a time.
constexpr auto FirstCallAgain = 200ms, NextCallAgain = 1000ms;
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
// Copied while the host was away. Later somebody else may have copied something too, and that would be newer.
constexpr auto StillNew = 60s;
// The host needs a moment until it has a place for a client that has just connected.
constexpr auto TellAgainAfter = 500ms;
constexpr auto RefreshInterval = 1s;

// The other side hears that nothing more comes. Otherwise it would wait for another connection. But it may be gone.
// The first one is for somebody who waits for the end of InputHop.
constexpr auto GoodbyeTime = 1s, LongGoodbyeTime = 5s;
// Between two attempts after a broken connection.
constexpr auto AgainInterval = 500ms;
// The other side may notice later that the connection has broken.
constexpr auto KeepGiven = BrokenTime + std::chrono::milliseconds(SilenceMs);
// A program may have taken only some of the files so far, and ask its user something before the next one.
constexpr auto KeepFinished = 10min;

// How often somebody looks for files that are not needed any more.
constexpr std::chrono::milliseconds CleanInterval = 10s;
// So small that they do not matter for a disk.
constexpr uint64_t SmallFiles = 64 << 20;

// Somebody who has pasted may have to try both ways first.
constexpr auto LateTime = 10s;

// Some of its files were only given to a program while they came.
bool IsNowhere(const Fetch& fetch)
{
    for (size_t i = 0; i < fetch.Entries().size(); ++i)
        if (fetch.IsDirect(i)) return true;
    return false;
}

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
    const auto kept = std::make_shared<std::function<void()>>(std::move(work));
    try
    {
        std::thread(
            [kept]
            {
                KeepThreadSlow();
                (*kept)();
                // What it holds may take a while to go.
                *kept = {};
            })
            .detach();
    }
    catch (const std::system_error&)
    {
        // This computer has no room for another thread.
        (*kept)();
    }
}

// Neither the thread that brings the mouse nor CloseDown waits until its files are deleted. If somebody still uses it, they go
// with the last one.
void Forget(std::shared_ptr<Fetch> fetch)
{
    if (fetch && !fetch->IsText()) Later([fetch = std::move(fetch)] {});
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
    {
        // It may be another host now.
        const std::scoped_lock lock(m_mutex);
        m_limits = {};
    }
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

void SharedClipboard::SetFileRules(std::chrono::milliseconds keep, uint64_t leaveFree)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_keepFiles = keep;
        m_leaveFree = leaveFree;
    }
    m_wakeCleaner.notify_all();
}

uint64_t SharedClipboard::SizeOfFiles() const
{
    uint64_t size = 0;
    // Nothing in there is from this InputHop yet.
    if (!m_cleaned)
    {
        std::error_code error;
        for (fs::recursive_directory_iterator it(m_system.Folder(), error), end; !error && it != end; it.increment(error))
            if (std::error_code gone; it->is_regular_file(gone))
                if (const uintmax_t one = it->file_size(gone); !gone) size += one;
        return size;
    }
    std::vector<std::shared_ptr<Fetch>> all; // See DropFiles.
    const std::scoped_lock lock(m_mutex);
    for (const auto& known : m_withFiles)
        if (auto fetch = known.lock()) size += all.emplace_back(std::move(fetch))->SizeOnDisk();
    return size;
}

void SharedClipboard::CleanFiles()
{
    DeleteLeftovers();
    DropFiles(0ms);
}

// Only once: later a program may still be reading what this one has fetched.
void SharedClipboard::DeleteLeftovers()
{
    if (std::exchange(m_cleaned, true)) return;
    std::vector<fs::path> left;
    std::error_code error;
    for (fs::directory_iterator it(m_system.Folder(), error); !error && it != fs::directory_iterator(); it.increment(error))
        left.push_back(it->path());
    if (!left.empty())
        Later(
            [left = std::move(left)]
            {
                std::error_code ignored;
                for (const fs::path& path : left) fs::remove_all(path, ignored);
            });
}

// Those that nobody has used for so long. 0: also those that a program may still read without telling.
void SharedClipboard::DropFiles(std::chrono::milliseconds unused)
{
    // all: if the others let go of one meanwhile, its files must not be deleted while this is locked.
    std::vector<std::shared_ptr<Fetch>> all, dropped;
    {
        // As in Run.
        const std::scoped_lock order(m_promiseMutex);
        bool withdraw = false;
        {
            const std::scoped_lock lock(m_mutex);
            for (const auto& known : m_withFiles)
                if (auto fetch = known.lock()) all.push_back(std::move(fetch));
            for (const auto& fetch : all)
            {
                const auto least = unused.count() ? m_system.MayStillRead(fetch->SizeOnDisk()) : 0s;
                if (!fetch->Drop(std::max<std::chrono::milliseconds>(unused, least))) continue;
                dropped.push_back(fetch);
                if (m_fetch != fetch) continue;
                // Nobody has the copy any more, and now it is not here either.
                withdraw = m_outdated && m_promised == fetch->Ticket();
                if (withdraw) m_promised = 0;
                m_fetch.reset();
            }
        }
        if (withdraw) m_system.Withdraw();
    }
    if (dropped.empty()) return;
    Later(
        [all = std::move(all), dropped = std::move(dropped)]
        {
            for (const auto& fetch : dropped) fetch->DeleteFiles();
        });
}

// What was copied here can be files from another computer, see MacClipboard::PutBack. While they are given they have to stay.
std::unique_ptr<Fetch::Hold> SharedClipboard::HoldReceived(const Given& given) const
{
    if (given.places.empty()) return nullptr;
    std::vector<std::shared_ptr<Fetch>> all; // See DropFiles.
    {
        const std::scoped_lock lock(m_mutex);
        for (const auto& known : m_withFiles)
            if (auto fetch = known.lock()) all.push_back(std::move(fetch));
    }
    const auto from = std::ranges::find_if(all, [&](const auto& fetch) { return fetch->Has(given.places.front()); });
    return from == all.end() ? nullptr : std::make_unique<Fetch::Hold>(*from);
}

void SharedClipboard::KeepClean(const TimePtr& time)
{
    std::unique_lock lock(m_mutex);
    while (!time->over)
    {
        // Often enough that they do not stay much longer than somebody has asked for.
        m_wakeCleaner.wait_for(lock, std::clamp<std::chrono::milliseconds>(m_keepFiles / 10, 10ms, CleanInterval));
        const auto keep = m_keepFiles;
        if (time->over || !keep.count()) continue;
        lock.unlock();
        DropFiles(keep);
        lock.lock();
    }
}

void SharedClipboard::Open()
{
    DeleteLeftovers();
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
    Work(time, [this, time] { KeepClean(time); });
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
    m_wakeCleaner.notify_all();
    // Whoever waits for them wakes up.
    for (const auto& fetch : fetches) fetch->Abandon();
    WaitForGivers(GoodbyeTime);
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
        m_kept.clear();
        m_announced.reset();
        m_unheard.reset();
        m_called.clear();
        m_problem = CopyProblem::None;
    }
    // Who still reads from them keeps them.
    if (!fetches.empty()) Later([fetches = std::move(fetches)] {});
    Tell();
}

// Until they have said goodbye.
void SharedClipboard::WaitForGivers(std::chrono::milliseconds most)
{
    for (const auto until = Clock::now() + most; Clock::now() < until; std::this_thread::sleep_for(5ms))
    {
        const std::scoped_lock lock(m_mutex);
        if (std::ranges::none_of(m_givingTo, [this](const auto& one) { return *one.second || !m_time; })) return;
    }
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
        Refresh();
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
    std::optional<Msg> copied;
    const std::scoped_lock order(m_copiedMutex);
    {
        const std::scoped_lock lock(m_mutex);
        m_host = host;
        ++m_connections;
        // It may be another network now.
        m_deaf.clear();
        off = !m_time;
        if (!off && m_unheard && Clock::now() - *m_unheard < StillNew)
        {
            copied = CopiedMessage();
            // An offer that comes in this moment is older.
            m_announced = Clock::now();
        }
        m_unheard.reset();
    }
    if (off) TellPort(Off);
    if (copied) m_toHost(*copied);
}

// The host does not know any more what was copied here, and nobody tells this computer when the last copy is gone.
void SharedClipboard::Disconnected()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_host = 0;
        // The host has not answered, so it may have missed it.
        if (m_announced && Clock::now() - *m_announced < LateTime) m_unheard = m_announced;
        m_ownTicket = m_lateTicket = m_nextTicket = 0;
    }
    TakeOffer({});
    m_onNews();
}

// Needs m_mutex.
Msg SharedClipboard::CopiedMessage() const
{
    Msg msg;
    msg.type = MsgType::Copied;
    msg.a = static_cast<uint8_t>(m_own.kind);
    msg.x = m_own.count;
    msg.y = m_ownNumber;
    return msg;
}

void SharedClipboard::OnCopy(const CopyInfo& info)
{
    Msg msg;
    std::shared_ptr<Fetch> old;
    const std::scoped_lock order(m_copiedMutex);
    {
        const std::scoped_lock lock(m_mutex);
        if (!m_time) return;
        ForgetGiven();
        m_own = info;
        // What was there before is gone.
        m_ownTicket = m_lateTicket = 0;
        ++m_ownNumber;
        msg = CopiedMessage();
        m_promised = 0; // The copy has taken its place.
        // An emptied clipboard is no copy, and the host does not answer it.
        m_announced.reset();
        m_unheard.reset();
        if (info != CopyInfo{})
        {
            m_announced = Clock::now();
            if (!m_isHost && !m_host) m_unheard = m_announced;
            m_problem = CopyProblem::None;
        }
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
    case MsgType::Limits:
    {
        const std::scoped_lock lock(m_mutex);
        m_limits = LimitsOf(msg);
        return;
    }
    case MsgType::Grant:
    {
        bool all = false;
        {
            const std::scoped_lock lock(m_mutex);
            // If it is for an older copy, the host will hear about the new one in a moment.
            if ((m_nextTicket ? msg.x : msg.y) == m_ownNumber) m_announced.reset();
            if (!m_nextTicket)
            {
                all = !msg.x;
                m_lateTicket = msg.x ? m_ownTicket : 0;
                m_lateUntil = Clock::now() + LateTime;
                m_ownTicket = 0;
            }
            else if (msg.x == m_ownNumber && m_time)
            {
                // Somebody was paused, and must not come back with the old one.
                if (m_ownTicket != m_nextTicket) std::erase_if(m_kept, [&](const Kept& k) { return k.ticket == m_ownTicket; });
                m_ownTicket = m_nextTicket;
            }
        }
        if (all) EndAll(true);
        return m_onNews();
    }
    case MsgType::Offer:
    {
        Promise promise{.ticket = 0, .info = OfferedCopy(msg), .place = OfferedPlace(msg), .ahead = IsAhead(msg)};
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
                if (!m_calling.emplace(place.address, place.port, ticket).second) return;
            }
            // For the next paste it must not wait until this transfer is over.
            const auto done = [this, place, ticket]
            {
                const std::scoped_lock lock(m_mutex);
                m_calling.erase({place.address, place.port, ticket});
            };
            const auto call = [this, time, place, ticket, done]
            {
                Call(time, place, ticket, done);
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
    std::vector<std::shared_ptr<std::atomic<bool>>> givers;
    TimePtr time;
    {
        const std::scoped_lock lock(m_mutex);
        time = m_time;
        if (giving)
        {
            m_kept.clear();
            for (const auto& [socket, end] : m_givingTo)
            {
                *end = true;
                givers.push_back(end);
            }
        }
        else fetches = m_running;
    }
    const auto cut = [this, givers]
    {
        const std::scoped_lock lock(m_mutex);
        for (const auto& [socket, end] : m_givingTo)
            if (std::ranges::find(givers, end) != givers.end()) Shutdown(socket);
    };
    // They say goodbye first, if the other side still hears them.
    if (!givers.empty()
        && !(time
             && Work(time,
                     [this, cut]
                     {
                         WaitForGivers(LongGoodbyeTime);
                         cut();
                     })))
        cut();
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
                           if (alive->all) return alive->all->Get(time, promise, everything ? Wanted::Everything : Wanted::List);
                           const auto nobody = std::make_shared<Fetch>(promise.ticket, promise.info, fs::path(), nullptr, [] {});
                           nobody->Cancel();
                           return nobody;
                       });
    // On a thread of its own, as in EndAll.
    if (!nothing && promise.ahead)
        Work(time,
             [this, time, promise]
             {
                 {
                     const std::scoped_lock lock(m_mutex);
                     if (m_promised != promise.ticket) return;
                 }
                 Get(time, promise, Wanted::Ahead);
             });
    Forget(std::move(old));
}

// Somebody pastes here, or wants to know what there is.
std::shared_ptr<Fetch> SharedClipboard::Get(const TimePtr& time, const Promise& promise, Wanted wanted)
{
    const bool everything = wanted != Wanted::List;
    const auto isFresh = [](const Fetch& fetch)
    {
        const auto now = Clock::now();
        // It only looked, and nobody wanted more. Or the program has asked its user something, and wants the rest now.
        if (fetch.Failed() && (!fetch.Begun() || fetch.IsStoppedForNow())) return false;
        // What was read while it came is nowhere here.
        if (fetch.IsOver() || (fetch.Ended() && !fetch.Failed() && IsNowhere(fetch))) return false;
        // Later the files may be others there, but a text is as it was copied.
        if (fetch.Ended())
            return (fetch.IsText() && !fetch.Failed()) || now - fetch.EndedAt() < (fetch.Failed() ? SameFailure : SamePaste);
        // Both pastes wait for the same transfer. If nobody has pasted yet, the list gets old.
        return fetch.Begun() || now - fetch.ListedAt() < SamePaste;
    };
    std::shared_ptr<Fetch> fetch, old;
    {
        const std::scoped_lock lock(m_mutex);
        const bool same = m_fetch && m_fetch->Ticket() == promise.ticket;
        // If it has failed before anybody wanted it, the first paste is a new attempt.
        const bool failedUnasked = same && m_unasked.lock() == m_fetch && m_fetch->Failed();
        // Nobody has the copy any more, but it is here.
        const bool kept = same && m_outdated && m_fetch->Ended() && !m_fetch->Failed() && !IsNowhere(*m_fetch);
        if (kept || (same && !failedUnasked && isFresh(*m_fetch)))
        {
            if (wanted == Wanted::Everything) m_unasked.reset();
            if (everything) m_fetch->Begin();
            return Fetch::Share(m_fetch);
        }
        const fs::path folder =
            promise.info.kind == CopyKind::Text ? fs::path() : m_folder / FolderName(promise.ticket, ++m_folders);
        fetch = std::make_shared<Fetch>(
            promise.ticket, promise.info, folder, same ? m_fetch : nullptr, [this] { Tell(); }, everything, m_system.NeedsNames(),
            [this](uint64_t size) { return RoomFor(size); },
            // The rest of a paste that had only stopped is no new one.
            same && m_fetch->IsStoppedForNow() ? LargestLimits : m_limits);
        if (!fetch->IsText())
        {
            std::erase_if(m_withFiles, [](const auto& known) { return known.expired(); });
            m_withFiles.push_back(fetch);
        }
        if (!time->over)
        {
            m_running.push_back(fetch);
            old = std::exchange(m_fetch, fetch);
            if (wanted == Wanted::Ahead) m_unasked = fetch;
            m_problem = CopyProblem::None;
            if (everything && !fetch->IsText()) m_line.push_back(fetch);
        }
    }
    std::shared_ptr<Fetch> shared = Fetch::Share(fetch);
    // If nobody works on it, it has to end here.
    const auto run = [this, time, promise, fetch]() mutable
    {
        Run(time, promise, fetch);
        Forget(std::move(fetch));
    };
    if (!Work(time, run))
    {
        fetch->Cancel();
        const std::scoped_lock lock(m_mutex);
        std::erase(m_line, fetch);
        std::erase(m_running, fetch);
    }
    Forget(std::move(old));
    return shared;
}

// There has to be room on the disk also for what is on its way already. Not under m_mutex.
Room SharedClipboard::RoomFor(uint64_t size) const
{
    uint64_t others = 0, leaveFree = 0;
    {
        const std::scoped_lock lock(m_mutex);
        leaveFree = m_leaveFree;
        // The one that asks has no list yet, and so it needs nothing.
        for (const auto& fetch : m_running) others += fetch->RoomForTheRest();
    }
    if (!m_system.KeepsFiles(size, others, leaveFree)) return Room::Direct;
    // Here they have no other way. So a small file may still come when there is little left.
    std::error_code error;
    const fs::space_info space = fs::space(m_system.Folder(), error);
    return error || size < SmallFiles || HasRoom(space.available, size + others, leaveFree) ? Room::Disk : Room::None;
}

void SharedClipboard::Run(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch)
{
    bool late = false;
    Place place;
    const bool directly = GetDirectly(time, promise, fetch, place);
    if (!directly) GetByCall(time, promise, fetch);
    // Until the thread that has taken the connection has everything. If the connection breaks, the side that has made it makes
    // another one.
    for (auto next = Clock::now(); !fetch->Ended(); std::this_thread::sleep_for(LookInterval / 5))
    {
        const auto broken = fetch->BrokenSince();
        if (!broken || Clock::now() < next) continue;
        next = Clock::now() + AgainInterval;
        // Nothing comes that would do it.
        Tell();
        if (time->over) fetch->Cancel();
        else if (Clock::now() - *broken > BrokenTime)
        {
            // Unless the other side has just come back.
            const std::scoped_lock lock(m_mutex);
            if (directly || std::erase(m_called, fetch)) late = true;
        }
        else if (directly) GetDirectly(time, promise, fetch, place);
        if (late) fetch->GiveUp();
    }
    // It may have been cancelled while it had no connection, and then nobody else tidies up.
    fetch->GiveUp();
    {
        // Until it is withdrawn: an offer that comes in between would go away with it, and the host would not repeat it.
        const std::scoped_lock order(m_promiseMutex);
        bool withdraw = false;
        {
            const std::scoped_lock lock(m_mutex);
            std::erase(m_line, fetch);
            std::erase(m_running, fetch);
            std::erase(m_called, fetch);
            // After Cancel nothing is left, not even the folder around it. Does nothing if there is something in it.
            std::error_code error;
            fs::remove(m_folder, error);
            // Explorer asks for the list first, also for a paste, and says nothing if there is none. But whoever has only looked and
            // does not want the files any more has not cancelled anything.
            if (const CopyProblem problem = fetch->Problem(); problem != CopyProblem::None
                                                              && (fetch->Begun() || problem != CopyProblem::Cancelled)
                                                              && m_unasked.lock() != fetch)
                m_problem = problem;
            if (fetch->WasLate())
            {
                ++m_lateTexts;
                m_lateProblem = fetch->Problem();
            }
            // The promise was only kept for this one.
            withdraw = m_outdated && m_promised == fetch->Ticket() && fetch->Failed();
            if (withdraw) m_promised = 0;
        }
        if (withdraw && !time->over) m_system.Withdraw();
    }
    Tell();
    if (fetch->WasLate()) m_onNews();
}

// Where the computer with this copy takes connections. Needs m_mutex.
Place SharedClipboard::PlaceOf(const Promise& promise) const
{
    if (!promise.place.address) return {m_host, m_hostPort};
    // It may have found a port only later.
    return promise.ticket == m_promised ? m_place : promise.place;
}

// True if the two could talk, also if it has failed afterwards. last: where that was.
bool SharedClipboard::GetDirectly(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch, Place& last)
{
    Place place;
    {
        const std::scoped_lock lock(m_mutex);
        place = PlaceOf(promise);
        // Nobody tells any more where the computer with an older copy is.
        if (promise.place.address && promise.ticket != m_promised && last.port) place = last;
        if (!place.address || !place.port) return false;
        // It was not while this transfer began.
        if (!fetch->Listed() && m_deaf.contains({place.address, place.port})) return false;
    }
    const Socket s = Connect(place.address, place.port, ConnectMs, time->over);
    if (s != NoSocket)
    {
        const OpenSocket open(*this, time, s, true);
        PrepareForInput(s, GreetingMs);
        Session session{.socket = s, .tx = {}, .rx = {}};
        Purpose purpose = Purpose::Clipboard;
        if (!Greet(session, m_master, false, purpose) && SendAsk(session, {.ticket = promise.ticket, .role = AskRole::Wants}))
        {
            last = place;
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
    const auto until = Clock::now() + CallTimeout;
    auto again = Clock::now() + FirstCallAgain;
    // Not whether it is still in m_called: it is there again when that connection has broken at once.
    while (!fetch->FirstNumber() && !fetch->Ended() && !time->over && Clock::now() < until)
    {
        std::this_thread::sleep_for(LookInterval / 5);
        Tell();
        if (Clock::now() < again) continue;
        again = Clock::now() + NextCallAgain;
        m_toHost(TicketMessage(MsgType::Call, promise.ticket));
    }

    bool nobody = false;
    {
        const std::scoped_lock lock(m_mutex);
        nobody = !fetch->FirstNumber() && std::erase(m_called, fetch) > 0;
        if (const Place place = PlaceOf(promise); !nobody && place.port) m_deaf.emplace(place.address, place.port);
    }
    if (nobody) fetch->DoWithout(CopyProblem::Unreachable);
}

void SharedClipboard::Receive(const TimePtr& time, Session& session, const std::shared_ptr<Fetch>& fetch)
{
    std::ignore = fetch->Receive(session,
                                 [&]
                                 {
                                     if (time->over) fetch->Cancel();
                                     const std::scoped_lock lock(m_mutex);
                                     if (time->over || fetch->Ended()) return false;
                                     // First only the list was wanted.
                                     if (std::ranges::find(m_line, fetch) == m_line.end()) m_line.push_back(fetch);
                                     return m_line.front() == fetch;
                                 });
}

void SharedClipboard::Serve(Session& session)
{
    KeepThreadSlow();
    const TimePtr time = CurrentTime();
    Ask ask;
    if (!time)
    {
        // It is off here. Without an answer the other side would come back again and again.
        PrepareForInput(session.socket, GreetingMs);
        if (!ReceiveAsk(session, ask)) return;
        if (ask.role == AskRole::Wants) RefuseToGive(session, CopyProblem::Gone);
        else RefuseToTake(session);
        return;
    }
    const OpenSocket open(*this, time, session.socket, false);
    PrepareForInput(session.socket, SilenceMs);
    if (!ReceiveAsk(session, ask)) return;
    if (ask.role == AskRole::Wants)
    {
        GiveTo(time, session, ask.ticket);
        return;
    }
    bool isBusy = false;
    const std::shared_ptr<Fetch> fetch = TakeCalled(time, ask, isBusy);
    // Without a word the other side tries it again.
    if (isBusy) return;
    if (!fetch) return RefuseToTake(session);
    Receive(time, session, fetch);
    // The other side comes back.
    const std::scoped_lock lock(m_mutex);
    if (!time->over && !fetch->Ended()) m_called.push_back(fetch);
}

// The one that this connection is for. Null if nobody wants it any more, or if its thread does not let go of the old connection
// yet, because the disk is slow for example: then it is busy.
std::shared_ptr<Fetch> SharedClipboard::TakeCalled(const TimePtr& time, const Ask& ask, bool& isBusy)
{
    // A new one has no number yet.
    const auto fits = [&](const std::shared_ptr<Fetch>& f) { return f->Ticket() == ask.ticket && f->FirstNumber() == ask.first; };
    for (const auto until = Clock::now() + CallTimeout; !time->over && Clock::now() < until; std::this_thread::sleep_for(5ms))
    {
        const std::scoped_lock lock(m_mutex);
        if (const auto called = std::ranges::find_if(m_called, fits); called != m_called.end())
        {
            std::shared_ptr<Fetch> fetch = *called;
            m_called.erase(called);
            return fetch;
        }
        const auto running = std::ranges::find_if(m_running, fits);
        if (ask.role != AskRole::Again || running == m_running.end() || (*running)->Ended()) return nullptr;
        // Its thread still waits for the old connection, and puts it back into m_called now.
        (*running)->Break();
    }
    isBusy = !time->over;
    return nullptr;
}

// Another computer has called for what was copied here.
void SharedClipboard::Call(const TimePtr& time, Place place, uint64_t ticket, const std::function<void()>& onConnected)
{
    if (!ticket) return;
    Ask ask{.ticket = ticket, .role = AskRole::Has};
    for (std::optional<Clock::time_point> broken; !time->over && (!broken || Clock::now() - *broken < KeepGiven);)
    {
        Place now = place;
        {
            const std::scoped_lock lock(m_mutex);
            // The host may have another address after a while.
            if (!now.address) now = {m_host, m_hostPort};
        }
        const Socket s = now.address && now.port ? Connect(now.address, now.port, ConnectMs * 3, time->over) : NoSocket;
        if (s != NoSocket)
        {
            const OpenSocket open(*this, time, s, true);
            PrepareForInput(s, GreetingMs);
            Session session{.socket = s, .tx = {}, .rx = {}};
            Purpose purpose = Purpose::Clipboard;
            if (!Greet(session, m_master, false, purpose) && SendAsk(session, ask))
            {
                onConnected();
                const GiveEnd end = GiveTo(time, session, ticket);
                if (end == GiveEnd::Done) return;
                // Otherwise it would never end with a computer that always answers and wants nothing.
                if (!broken || end == GiveEnd::Broken) broken = Clock::now();
                if (ask.role == AskRole::Has) ask = {.ticket = ticket, .role = AskRole::Again, .first = session.number};
            }
        }
        if (!broken) return;
        for (const auto until = Clock::now() + AgainInterval; !time->over && Clock::now() < until;)
            std::this_thread::sleep_for(LookInterval);
    }
}

GiveEnd SharedClipboard::GiveTo(const TimePtr& time, Session& session, uint64_t ticket)
{
    const auto end = std::make_shared<std::atomic<bool>>(false);
    {
        // So that EndAll finds it.
        const std::scoped_lock lock(m_mutex);
        m_givingTo.emplace(session.socket, end);
    }
    const GiveEnd how = GiveKnown(time, session, ticket, [time, end] { return !time->over && !*end; });
    const std::scoped_lock lock(m_mutex);
    m_givingTo.erase(session.socket);
    return how;
}

// What nobody has asked for in a while. Needs m_mutex.
void SharedClipboard::ForgetGiven()
{
    std::erase_if(m_kept, [](const Kept& k) { return k.running <= 0 && Clock::now() > k.until; });
}

// Null if there is nothing. isThere: the other side has heard why. Otherwise it has gone meanwhile.
std::shared_ptr<const Given> SharedClipboard::FindGiven(const TimePtr& time, Session& session, uint64_t ticket, bool& isThere)
{
    const auto refuse = [&](CopyProblem problem)
    {
        isThere = RefuseToGive(session, problem);
        return nullptr;
    };
    CopyInfo info;
    CopyLimits limits;
    std::shared_ptr<const Given> kept;
    const auto stillThere = [&]
    {
        const std::scoped_lock lock(m_mutex);
        info = m_own;
        limits = m_limits;
        ForgetGiven();
        const auto known = std::ranges::find(m_kept, ticket, &Kept::ticket);
        kept = known == m_kept.end() ? nullptr : known->given;
        return ticket && (ticket == m_ownTicket || (ticket == m_lateTicket && Clock::now() < m_lateUntil));
    };
    // The host tells both computers about a new copy at the same time, and the other one may have been faster.
    const auto isAnnounced = [&]
    {
        const std::scoped_lock lock(m_mutex);
        return m_announced && Clock::now() - *m_announced < AnnounceTime;
    };
    // Whoever has no ticket from the host gets nothing, also if it knows the code. Except for the rest of what it has begun.
    for (;; std::this_thread::sleep_for(5ms))
    {
        // First this one: the answer may come in between.
        const bool isComing = isAnnounced();
        if (stillThere()) break;
        if (kept) return kept;
        if (time->over || !isComing) return refuse(CopyProblem::Gone);
    }

    const auto given = std::make_shared<Given>();
    if (info.kind == CopyKind::Text)
    {
        std::optional<std::string> text = m_system.ReadText();
        if (!text) return refuse(m_system.ReadProblem());
        if (text->size() > MaxTextSize) return refuse(CopyProblem::TooLarge);
        given->text = std::move(*text);
        given->list.info = {CopyKind::Text, 1};
        given->list.entries.push_back({.path = {}, .folder = false, .program = false, .size = given->text.size(), .changed = 0});
    }
    else
    {
        auto heard = Clock::now();
        // What was given before the user has changed the limits may still get its rest.
        const CopyLimits most = kept ? LargestLimits : limits;
        const std::vector<fs::path> copied = m_system.ReadFiles();
        given->list = FindFiles(
            copied, given->places,
            [&]
            {
                if (time->over) return false;
                if (Clock::now() - heard < PatienceInterval) return true;
                heard = Clock::now();
                return isThere = AskForPatience(session);
            },
            most.files);
        // Then not everything was found, and that must not take the place of what is known already.
        if (!isThere) return nullptr;
        // Something newer was copied here just now. The one before goes on with what is known of it.
        if (!stillThere() && kept) return kept;
        if (given->list.entries.empty()) return refuse(given->list.leftOut ? CopyProblem::Nothing : m_system.ReadProblem());
        if (IsTooLarge(given->list.entries, most)) return refuse(CopyProblem::TooLarge);
    }
    given->list.from = OwnName();
    // Something else may have been copied while this was read.
    if (!stillThere() && kept) return kept;
    if (!stillThere() || time->over) return refuse(CopyProblem::Gone);
    return given;
}

GiveEnd SharedClipboard::GiveKnown(const TimePtr& time, Session& session, uint64_t ticket, const std::function<bool()>& goOn)
{
    PrepareForInput(session.socket, SilenceMs);
    bool isThere = true;
    const std::shared_ptr<const Given> given = FindGiven(time, session, ticket, isThere);
    if (!given) return isThere ? GiveEnd::Done : GiveEnd::Silent;
    const bool isText = given->list.info.kind == CopyKind::Text;
    const std::unique_ptr<Fetch::Hold> hold = HoldReceived(*given);
    std::shared_ptr<KeptHashes> hashes;
    if (!isText)
    {
        const std::scoped_lock lock(m_mutex);
        auto known = std::ranges::find(m_kept, ticket, &Kept::ticket);
        if (known == m_kept.end())
            known = m_kept.insert(
                m_kept.end(),
                {.ticket = ticket, .given = nullptr, .hashes = std::make_shared<KeptHashes>(), .running = 0, .until = {}});
        known->given = given;
        hashes = known->hashes;
        ++known->running;
    }

    std::optional<std::list<Giving>::iterator> shown;
    const GiveEnd end = Give(
        session, *given,
        [&]
        {
            if (shown) return Tell();
            {
                const std::scoped_lock lock(m_mutex);
                shown = m_giving.insert(m_giving.end(), {given->list.info, Clock::now()});
            }
        },
        goOn, hashes.get());
    {
        const std::scoped_lock lock(m_mutex);
        if (shown) m_giving.erase(*shown);
        // Not any more after EndAll.
        if (const auto known = std::ranges::find(m_kept, ticket, &Kept::ticket); !isText && known != m_kept.end())
        {
            --known->running;
            known->until =
                std::max<Clock::time_point>(known->until, Clock::now() + (end == GiveEnd::Done ? KeepFinished : KeepGiven));
        }
    }
    if (shown) Tell();
    return isText ? GiveEnd::Done : end;
}

// Files before text: they take longer. Needs m_mutex.
std::shared_ptr<Fetch> SharedClipboard::Shown() const
{
    std::shared_ptr<Fetch> fetch = m_line.empty() ? m_fetch : m_line.front();
    // Files that a program reads while they come do not wait in the line.
    if (m_line.empty())
        for (const auto& running : m_running)
            if (!running->IsText() && running->Begun()) fetch = running;
    if (!fetch || fetch->Ended() || m_unasked.lock() == fetch) return nullptr;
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
    // With many files it takes a while to delete them, and only after that m_problem knows it.
    if (now.state.problem == CopyProblem::None && m_fetch && m_fetch->Failed() && m_fetch->Begun() && m_unasked.lock() != m_fetch
        && std::ranges::find(m_running, m_fetch) != m_running.end())
        now.state.problem = m_fetch->Problem();
    now.lateTexts = m_lateTexts;
    now.lateProblem = m_lateProblem;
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

void SharedClipboard::Refresh()
{
    const auto now = Clock::now().time_since_epoch().count();
    if (now - m_refreshedAt.load() < Clock::duration(RefreshInterval).count()) return;
    m_refreshedAt = now;
    Tell();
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
        const auto getting = [](CopyState s)
        {
            s.giving = {};
            s.speed = 0;
            return s;
        };
        if (getting(state) != getting(old)) m_toHost(GettingMessage(state));
        // After it: the speed is that of what is coming now.
        if (state.speed != old.speed) m_toHost(SpeedMessage(state.speed));
    }
    m_onNews();
}

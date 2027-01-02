#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "Clipboard.h"
#include "Copy.h"
#include "Session.h"
#include "Transfer.h"

// The clipboard of this computer together with the others. Works the same on every computer: it only knows its host, and on the
// host itself the router takes the messages. Tells what was copied here, promises what was copied elsewhere, and when somebody
// pastes, the data goes straight from one computer to the other. See docs/ADR/008_Clipboard.md.
class SharedClipboard
{
public:
    // onNews: Now has something else. Called on different threads and must not wait.
    // hostPort: where a host takes connections. ownPort: where this computer takes them when it is a client.
    SharedClipboard(SystemClipboard& system, std::function<void()> onNews, uint16_t hostPort, uint16_t ownPort, Ip4 listenOn);
    ~SharedClipboard();
    SharedClipboard(const SharedClipboard&) = delete;
    SharedClipboard& operator=(const SharedClipboard&) = delete;

    // These are for the thread of the window.
    // toHost: sends a message to the host. Called on different threads, one after another, and must not wait.
    void Start(const Key256& master, bool isHost, std::function<void(const Msg&)> toHost);
    void Stop();
    // Off: this computer gives nothing and gets nothing. Also while it works.
    void SetOn(bool on);
    // For the files from other computers. keep: they are deleted when nobody has read them for so long. 0: only at the next copy.
    // leaveFree: so many bytes of the disk stay free.
    void SetFileRules(std::chrono::milliseconds keep, uint64_t leaveFree);
    // How many bytes of them are on the disk, also if an earlier InputHop has left them there.
    [[nodiscard]] uint64_t SizeOfFiles() const;
    // Deletes them now, except what is still coming or being read. A later paste gets them again.
    void CleanFiles();

    // Only on a client: the host is at this address now, or the connection has ended.
    void Connected(Ip4 host);
    void Disconnected();
    // From the host.
    void Handle(const Msg& msg);
    // Somebody has connected for the clipboard. Blocks until the transfer is over.
    void Serve(Session& session);

    // What is going on here. from, seconds: of what it is getting.
    struct Progress
    {
        CopyState state;
        std::string from;
        std::chrono::milliseconds time{0};
        // How many texts came so late that no program waited for them any more, and what was wrong with the last one. Not on a Mac,
        // see MacClipboard::OnReady.
        uint32_t lateTexts = 0;
        CopyProblem lateProblem = CopyProblem::None;
    };
    [[nodiscard]] Progress Now() const;
    // Ends the transfer that Now shows. The next one begins.
    void Cancel();
    // To be called again and again, and must not wait. If nothing comes any more, the speed changes without any news. A client does
    // it by itself.
    void Refresh();

private:
    using Clock = std::chrono::steady_clock;
    // One for the time between SetOn(true) and SetOn(false): whoever is late belongs to an earlier time and has to end.
    struct Time
    {
        std::atomic<bool> over{false};
    };
    using TimePtr = std::shared_ptr<Time>;
    struct Promise
    {
        uint64_t ticket = 0;
        CopyInfo info;
        Place place;
        bool ahead = false; // A text that has to be here before somebody pastes it.
    };
    struct Giving
    {
        CopyInfo info;
        Clock::time_point since;
    };
    class OpenSocket;
    // For those who may still ask when this object is gone: the system clipboard lives longer.
    struct Alive
    {
        std::mutex mutex;
        SharedClipboard* all = nullptr;
    };

    void Open();
    void CloseDown();
    void Listen(const TimePtr& time);
    bool Work(const TimePtr& time, std::function<void()> work);

    void OnCopy(const CopyInfo& info);
    [[nodiscard]] Msg CopiedMessage() const;
    void TakeOffer(const Promise& promise);
    void TellPort(int32_t port) const;
    [[nodiscard]] Place PlaceOf(const Promise& promise) const;
    enum class Wanted {
        List,
        Everything,
        Ahead // Everything, but nobody has pasted yet.
    };
    std::shared_ptr<Fetch> Get(const TimePtr& time, const Promise& promise, Wanted wanted);
    void Run(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch);
    [[nodiscard]] Room RoomFor(uint64_t size) const;
    void DeleteLeftovers();
    void DropFiles(std::chrono::milliseconds unused);
    [[nodiscard]] std::unique_ptr<Fetch::Hold> HoldReceived(const Given& given) const;
    void KeepClean(const TimePtr& time);
    bool GetDirectly(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch, Place& last);
    void GetByCall(const TimePtr& time, const Promise& promise, const std::shared_ptr<Fetch>& fetch);
    void Receive(const TimePtr& time, Session& session, const std::shared_ptr<Fetch>& fetch);
    std::shared_ptr<Fetch> TakeCalled(const TimePtr& time, const Ask& ask, bool& isBusy);
    GiveEnd GiveTo(const TimePtr& time, Session& session, uint64_t ticket);
    GiveEnd GiveKnown(const TimePtr& time, Session& session, uint64_t ticket, const std::function<bool()>& goOn);
    std::shared_ptr<const Given> FindGiven(const TimePtr& time, Session& session, uint64_t ticket, bool& isThere);
    void ForgetGiven();
    void WaitForGivers(std::chrono::milliseconds most);
    void Call(const TimePtr& time, Place place, uint64_t ticket, const std::function<void()>& onConnected);
    void EndAll(bool giving);
    void Tell();
    [[nodiscard]] std::shared_ptr<Fetch> Shown() const;
    [[nodiscard]] TimePtr CurrentTime() const;

    SystemClipboard& m_system;
    const std::shared_ptr<Alive> m_alive = std::make_shared<Alive>();
    const std::function<void()> m_onNews;
    const uint16_t m_hostPort, m_ownPort;
    const Ip4 m_listenOn;

    // Only for the thread of the window.
    bool m_started = false, m_on = true;
    bool m_cleaned = false; // What an earlier InputHop has left behind.

    // Do not change while it works.
    Key256 m_master{};
    bool m_isHost = false;
    std::function<void(const Msg&)> m_toHost;

    std::mutex m_copiedMutex; // Held while the host hears about a copy: the newer one has to come last.
    mutable std::mutex m_mutex; // For the rest. Never held while a message goes out: the router may answer at once.
    TimePtr m_time; // Null while it does not work.
    std::set<Socket> m_sockets; // Of the transfers.
    struct Worker
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> ended;
    };
    std::list<Worker> m_workers;
    Ip4 m_host = 0; // 0 while a client is not connected.
    uint32_t m_connections = 0; // Grows with every Connected.
    uint64_t m_nextTicket = 0; // For the message after it.
    CopyLimits m_limits; // From the host. 5.0.0 and the published 5.0.1 do not tell them.
    // What was copied here last.
    CopyInfo m_own;
    int32_t m_ownNumber = 0;
    uint64_t m_ownTicket = 0; // 0: it is not the last copy of all computers.
    // It was the last one until then. Somebody may have pasted it just before, and is only on the way.
    uint64_t m_lateTicket = 0;
    Clock::time_point m_lateUntil;
    std::list<Giving> m_giving;
    std::map<Socket, std::shared_ptr<std::atomic<bool>>> m_givingTo; // True: it has to end.
    // What somebody is getting. If the connection breaks, it is given on, also if there is a newer copy or no host meanwhile.
    struct Kept
    {
        uint64_t ticket = 0;
        std::shared_ptr<const Given> given; // Made anew for every connection, if it can be.
        std::shared_ptr<KeptHashes> hashes; // For all of them.
        int running = 0;
        Clock::time_point until; // If nobody comes back.
    };
    std::list<Kept> m_kept;
    std::set<std::tuple<Ip4, uint16_t, uint64_t>> m_calling; // To these it is connecting just now, for these tickets.
    std::optional<Clock::time_point> m_announced; // The host does not know yet what was copied here last.
    std::optional<Clock::time_point> m_unheard; // It was copied while there was no host, or just before it went.
    // What was copied elsewhere.
    uint64_t m_promised = 0; // The ticket of what the system clipboard has from here.
    bool m_outdated = false; // That cannot be fetched any more, except by a transfer that is going on.
    Place m_place; // Where that is. May change later.
    std::shared_ptr<Fetch> m_fetch; // The last one.
    // Nobody has pasted this one yet, so nobody hears about it, also not if it fails.
    std::weak_ptr<Fetch> m_unasked;
    std::deque<std::shared_ptr<Fetch>> m_line; // Files: one after another.
    std::vector<std::shared_ptr<Fetch>> m_running; // All that have not ended yet.
    std::vector<std::shared_ptr<Fetch>> m_called; // The computers with these copies should connect.
    std::set<std::pair<Ip4, uint16_t>> m_deaf; // They cannot be reached, but can connect.
    std::filesystem::path m_folder; // For the files, a new one every time that it is turned on.
    uint32_t m_folders = 0;
    std::vector<std::weak_ptr<Fetch>> m_withFiles; // All of them. The system or a program may still have an older one.
    std::chrono::milliseconds m_keepFiles{0};
    uint64_t m_leaveFree = 0;
    std::condition_variable m_wakeCleaner;
    CopyProblem m_problem = CopyProblem::None;
    uint32_t m_lateTexts = 0;
    CopyProblem m_lateProblem = CopyProblem::None;

    std::mutex
        m_promiseMutex; // Held while the system gets a promise or loses it, so that none comes after the end. Before m_mutex.
    std::atomic<int64_t> m_refreshedAt{0}; // As Clock counts.
    std::mutex m_tellMutex; // Held while telling, so that the order is right. Before m_mutex.
    CopyState m_told;
};

#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "Copy.h"
#include "FileList.h"
#include "Session.h"

// One transfer over its own connection, and the computer that connects begins:
//
//   Ask    the ticket, and who has the copy. If it is the one that accepts, it answers with the list, otherwise the list follows
//   List   names and sizes, see CopyList
//   Want   from the computer that gets it: which entries, one bit for each. Before that it may send Wait while another
//          transfer is going on
//   Block  the content of the wanted files, in the order of the list. Folders and empty files have none
//   End    after every file: the hash of its content. Skip: this file cannot be read
//   Fail   in place of anything: it ends here, with a CopyProblem
//
// Everything is encrypted. A frame is its type and size, and then that many bytes.

enum class AskRole : uint8_t {
    Wants, // I want the copy with this ticket.
    Has    // You have called for it, here it is.
};
bool SendAsk(Session& session, uint64_t ticket, AskRole role);
bool ReceiveAsk(Session& session, uint64_t& ticket, AskRole& role);

// This computer has the copy and gives it. Blocks until everything is sent or the connection has ended.
struct Given
{
    CopyList list;
    std::vector<std::filesystem::path> places; // For each entry. Empty for text.
    std::string text;
};
// onBlock: again and again while something is being sent.
void Give(Session& session, const Given& given, const std::function<void()>& onBlock);
void RefuseToGive(Session& session, CopyProblem problem);
// Something has to be looked for first: keeps the other side waiting. False if it has gone.
bool AskForPatience(Session& session);
// Either side gives up when it hears nothing for so long. A program that waits for text stands still meanwhile.
constexpr uint32_t SilenceMs = 20'000, TextSilenceMs = 5000;
// For the whole text. Windows gives up after 30 seconds.
constexpr std::chrono::seconds TextTimeout{15};
constexpr std::chrono::seconds PatienceInterval{3};

enum class Arrival { Yes, NotYet, Never };

// This computer gets a copy. For several threads at once: one has the connection, others wait for what comes.
class Fetch
{
public:
    // folder: does not exist yet, and belongs to this object, which deletes it at the end or after Cancel.
    // old: the same copy once more. What has not changed since then is not fetched again. May be null.
    // onNews: progress, a few times a second, and the end. On the thread with the connection.
    // everything: the content is wanted at once. Otherwise only the list, until somebody begins.
    // names: the files have their names in the folder, and the folders are there too. Otherwise see SystemClipboard::NeedsNames.
    Fetch(uint64_t ticket, const CopyInfo& info, std::filesystem::path folder, std::shared_ptr<Fetch> old,
          std::function<void()> onNews, bool everything = true, bool names = true);
    ~Fetch();
    Fetch(const Fetch&) = delete;
    Fetch& operator=(const Fetch&) = delete;

    // For the system clipboard. Those that wait return false when it has failed or was cancelled.
    // The content is wanted too, and not only the list. WaitFor and WaitForAll do this by themselves.
    void Begin();
    bool WaitForList();
    // Since WaitForList. Only what this computer takes.
    [[nodiscard]] const std::vector<FileEntry>& Entries() const { return m_entries; }
    // Of a file. Of a folder only if there are names.
    [[nodiscard]] std::filesystem::path PathOf(size_t entry) const { return PathFor(entry, m_entries[entry]); }
    // Until the first end bytes of this file are there. With its last byte also the hash was right.
    bool WaitFor(size_t entry, uint64_t end);
    bool WaitForAll();
    // Since WaitForAll: the text, or what was copied itself, without what is inside the folders.
    [[nodiscard]] const std::string& Text() const { return m_text; }
    [[nodiscard]] std::vector<std::filesystem::path> Tops() const;
    // For a thread that has other things to do while it waits.
    [[nodiscard]] bool Ended() const;
    [[nodiscard]] bool Listed() const;
    [[nodiscard]] Arrival Look(size_t entry, uint64_t end) const; // As WaitFor.
    // Until something has changed since seen, which is the last answer, but not longer than most.
    uint64_t WaitForChange(uint64_t seen, std::chrono::milliseconds most) const;
    void Cancel() { Fail(CopyProblem::Cancelled); }
    // The same, but leaves the files until this object goes: with many files it takes a while to delete them.
    void Abandon();

    // For the window.
    [[nodiscard]] uint64_t Ticket() const { return m_ticket; }
    [[nodiscard]] bool IsText() const { return m_isText; }
    // None: it has not failed. LeftOut is no failure.
    [[nodiscard]] CopyProblem Problem() const;
    [[nodiscard]] bool Failed() const;
    // getting, current, percent and problem.
    [[nodiscard]] CopyState State() const;
    [[nodiscard]] std::string From() const; // The name of the computer with the copy, if it is known already.
    using Clock = std::chrono::steady_clock;
    // Since when the content is wanted. None: only the list.
    [[nodiscard]] std::optional<Clock::time_point> Begun() const;
    [[nodiscard]] Clock::time_point MadeAt() const { return m_madeAt; }
    [[nodiscard]] Clock::time_point EndedAt() const;
    // A pointer for somebody who may still want the content. When all of these are gone and nobody has begun, it ends.
    static std::shared_ptr<Fetch> Share(const std::shared_ptr<Fetch>& fetch);

    // For the thread with the connection. Blocks until the end, and Ended is true then.
    // myTurn: is asked again and again before the content comes.
    void Receive(Session& session, const std::function<bool()>& myTurn);
    // Nobody has the copy any more or can be reached. Takes what the old one has, if that is all.
    void DoWithout(CopyProblem problem);
    void Fail(CopyProblem problem);

private:
    enum class State_ { Connecting, Listed, Done, Failed };

    bool TakeList(Session& session, std::vector<uint8_t>& wanted);
    bool KeepWaiting(Session& session, Clock::time_point& heard) const;
    // goOn: is asked for every file. False: stop.
    bool MakePlaces(const CopyList& list, const std::vector<bool>& takes, std::vector<uint8_t>& wanted,
                    const std::function<bool()>& goOn);
    bool TakeOver(const FileEntry& entry, const std::filesystem::path& place) const;
    void DeleteFiles();
    [[nodiscard]] std::filesystem::path PathFor(size_t entry, const FileEntry& about) const;
    void TidyUp();
    [[nodiscard]] static std::shared_ptr<Fetch> LastWithFiles(const std::shared_ptr<Fetch>& fetch);
    static void FinishFile(const FileEntry& entry, const std::filesystem::path& place);
    bool TakeFile(Session& session, size_t index);
    void Advance(uint64_t bytes);
    void TellWaiting();
    void Finish();

    const uint64_t m_ticket;
    const bool m_isText, m_hasNames;
    const std::filesystem::path m_folder;
    const std::function<void()> m_onNews;
    const Clock::time_point m_madeAt = Clock::now();

    // Empty before Listed, and do not change afterwards.
    std::vector<FileEntry> m_entries;
    std::map<std::string, size_t> m_byPath; // Where it is in m_entries.
    std::vector<uint16_t> m_topOf; // For each entry: the number of what was copied itself, from 1 on.
    uint64_t m_total = 0;
    std::string m_text; // Does not change since Done.

    mutable std::mutex m_mutex; // For the rest.
    mutable std::condition_variable m_changed;
    uint64_t m_changes = 1;
    CopyInfo m_info; // Of the offer, later of the list.
    std::shared_ptr<Fetch> m_old; // What has come there has not to come again. Null when this one is done.
    bool m_abandoned = false;
    State_ m_state = State_::Connecting;
    std::string m_from;
    CopyProblem m_problem = CopyProblem::None;
    Socket m_socket = NoSocket; // While Receive works with it.
    size_t m_current = 0; // The entry that is on its way. Those before it are there.
    uint64_t m_currentBytes = 0, m_bytes = 0;
    std::vector<bool> m_there, m_lost; // For each entry: complete, or it will never come.
    uint32_t m_leftOut = 0;
    std::optional<Clock::time_point> m_begun;
    int m_users = 0; // Who could still begin.
    Clock::time_point m_toldAt, m_endedAt;
};

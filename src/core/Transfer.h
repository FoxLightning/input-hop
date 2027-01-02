#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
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
#include "Speed.h"

// One transfer over its own connection, and the computer that connects begins:
//
//   Ask    the ticket, and who has the copy. If it is the one that accepts, it answers with the list, otherwise the list follows
//   List   names and sizes, see CopyList
//   Want   from the computer that gets it: which entries, one bit for each. Before that it may send Wait while another
//          transfer is going on
//   Part   in place of Want or after it: a part of one file, see PartData
//   Block  the content of the wanted files, in the order of the list, or of the part. Folders and empty files have none
//   End    after every file or part: its hash. Skip: this file cannot be read
//   Fail   in place of anything: it ends here, with a CopyProblem
//   End    from the computer that gets it, without a hash: it has everything, or does not want the rest
//
// If the connection breaks, the one that has made it makes another one, and the list comes again. Then only what is missing is
// wanted, and of the file that was on its way the rest. The hash at its end is that of the whole file all the same, so what came
// before the break is checked too. For that the other side does not read a large file from its start again, see KeptHashes.
//
// Everything is encrypted. A frame is its type and size, and then that many bytes.

enum class AskRole : uint8_t {
    Wants, // I want the copy with this ticket.
    Has,   // You have called for it, here it is.
    Again  // The same, but the connection with the number first has broken.
};
struct Ask
{
    uint64_t ticket = 0;
    AskRole role{};
    uint64_t first = 0; // Only for Again: Session::number of the first connection for this transfer.
};
bool SendAsk(Session& session, const Ask& ask);
bool ReceiveAsk(Session& session, Ask& ask);

// This computer has the copy and gives it. Blocks until everything is sent or the connection has ended.
struct Given
{
    CopyList list;
    std::vector<std::filesystem::path> places; // For each entry. Empty for text.
    std::string text;
};
// While a large file is given, its hash so far is kept after every step. If the connection breaks, the file is read again from the
// last of them, and not from its start. For several threads at once: several computers may get the same copy.
class KeptHashes
{
public:
    explicit KeptHashes(uint64_t step = uint64_t{1} << 30) : m_step(step) {}

    // A file before anything was read of it. If something is different later, what was kept of it is not for that one.
    struct File
    {
        std::filesystem::path place;
        uint64_t size = 0;
        int64_t stamp = 0;  // See FileEntry. Programs can put this time back.
        int64_t change = 0; // See ChangeTimeOf.
        auto operator<=>(const File&) const = default;
    };
    struct Part
    {
        uint64_t size = 0; // From the start of the file.
        Hash hash;
    };
    // The largest one that is not larger than most. Nothing was kept: an empty one.
    [[nodiscard]] Part Find(const File& file, uint64_t most) const;
    // Only what ends with a step is kept.
    void Add(const File& file, const Part& part);
    // From here to the end of the step.
    [[nodiscard]] uint64_t Left(uint64_t at) const { return m_step - at % m_step; }

private:
    const uint64_t m_step;
    mutable std::mutex m_mutex;
    std::map<File, std::map<uint64_t, Hash>> m_hashes;
};
enum class GiveEnd {
    Done,   // The other side has everything or does not want it, or it must not go on.
    Broken, // It has gone without a word, and may want the rest with another connection.
    Silent  // The same, and nothing has come from it with this one.
};
// onBlock: again and again while something is being sent. goOn: is asked again and again, also while the other side wants nothing.
// False: stop, and the other side hears that nothing more will come.
// hashes: the same for every connection with this copy. Null: after a broken one every file is read from its start.
GiveEnd Give(
    Session& session, const Given& given, const std::function<void()>& onBlock,
    const std::function<bool()>& goOn = [] { return true; }, KeptHashes* hashes = nullptr);
// False if the other side may not have heard it.
bool RefuseToGive(Session& session, CopyProblem problem);
// The same for the computer that gets it: nobody wants it any more. Otherwise the other side would come back.
void RefuseToTake(Session& session);
// Something has to be looked for first: keeps the other side waiting. False if it has gone.
bool AskForPatience(Session& session);
// Either side gives up when it hears nothing for so long. A program that waits for text stands still meanwhile.
constexpr uint32_t SilenceMs = 20'000, TextSilenceMs = 5000;
// For the whole text.
constexpr std::chrono::seconds TextTimeout{15};
// A program that pastes a text stands still until it has it, so nobody waits longer than this. The text still comes, and then the
// next paste has it at once.
constexpr std::chrono::seconds TextPatience{2};
constexpr std::chrono::seconds PatienceInterval{3};
// How long a transfer waits for another connection when its own has broken.
constexpr std::chrono::seconds BrokenTime{120};
// So long no computer falls asleep after a transfer: its connection may only have broken.
constexpr std::chrono::seconds AwakeTime{180};

enum class Arrival { Yes, NotYet, Never };

// Where the files of a transfer go.
enum class Room {
    Disk,   // To the folder.
    Direct, // Nowhere: a program reads them while they come, see Fetch::Reader.
    None    // They would have to be on the disk, but there is no room for them.
};

// This computer gets a copy. For several threads at once: one has the connection, others wait for what comes.
class Fetch
{
public:
    // folder: does not exist yet, and belongs to this object, which deletes it at the end or after Cancel.
    // old: the same copy once more. What has not changed since then is not fetched again. May be null.
    // onNews: progress, a few times a second, and the end. On the thread with the connection.
    // everything: the content is wanted at once. Otherwise only the list, until somebody begins.
    // names: the files have their names in the folder, and the folders are there too. Otherwise see SystemClipboard::NeedsNames.
    // roomFor: where files of this size together go. Empty: always to the folder.
    // limits: a list with more than that is refused.
    Fetch(uint64_t ticket, const CopyInfo& info, std::filesystem::path folder, std::shared_ptr<Fetch> old,
          std::function<void()> onNews, bool everything = true, bool names = true, std::function<Room(uint64_t)> roomFor = {},
          const CopyLimits& limits = {});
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
    // Since WaitForList. This file does not come to the folder: a program has to read it through a Reader while it comes.
    [[nodiscard]] bool IsDirect(size_t entry) const { return m_direct && !m_kept[entry]; }
    class Reader;
    class Hold;
    // A new Reader would be late, also if the transfer has not ended yet.
    [[nodiscard]] bool IsOver() const;
    // Until the first end bytes of this file are there. With its last byte also the hash was right.
    bool WaitFor(size_t entry, uint64_t end);
    // most: if it takes longer, false, but it goes on.
    bool WaitForAll(std::chrono::milliseconds most = std::chrono::hours(24 * 365));
    // For a text. A program that asks again and again gets its two seconds only once.
    [[nodiscard]] std::chrono::milliseconds PatienceLeft();
    // Nobody waits any longer, so somebody has to say when it is there. False: it has just ended.
    bool SetLate();
    [[nodiscard]] bool WasLate() const;
    // The program has read whatever it wanted to, and does not need the rest. Only for files that are direct.
    void LeaveRest();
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
    // Nobody reads any more, but the program may only be asking its user something. As Cancel, but the files that are complete
    // stay, and another paste gets only the others.
    void StopForNow();
    [[nodiscard]] bool IsStoppedForNow() const;
    // The files are not needed any more: from now on it is as if they were gone, and a later paste has to get them again.
    // DeleteFiles has to follow, and may take a while. False: there are none, they still come, or somebody has a Hold or has had
    // one within this time.
    bool Drop(std::chrono::milliseconds unused);
    [[nodiscard]] bool IsDropped() const;
    void DeleteFiles();
    // Whether something that was copied lies there.
    [[nodiscard]] bool Has(const std::filesystem::path& top) const;
    // How many bytes are in the folder.
    [[nodiscard]] uint64_t SizeOnDisk() const;

    // For the window.
    [[nodiscard]] uint64_t Ticket() const { return m_ticket; }
    [[nodiscard]] bool IsText() const { return m_isText; }
    // None: it has not failed. LeftOut is no failure.
    [[nodiscard]] CopyProblem Problem() const;
    [[nodiscard]] bool Failed() const;
    // getting, current, percent, speed and problem.
    [[nodiscard]] CopyState State() const;
    [[nodiscard]] std::string From() const; // The name of the computer with the copy, if it is known already.
    using Clock = std::chrono::steady_clock;
    // Since when the content is wanted. None: only the list.
    [[nodiscard]] std::optional<Clock::time_point> Begun() const;
    [[nodiscard]] Clock::time_point MadeAt() const { return m_madeAt; }
    // Since when the list is there. Now, if it is still on its way: with very many files that takes a while.
    [[nodiscard]] Clock::time_point ListedAt() const;
    [[nodiscard]] Clock::time_point EndedAt() const;
    // How much room this computer needs for what still comes, if it has begun: the program that pastes makes a copy of its own.
    [[nodiscard]] uint64_t RoomForTheRest() const;
    // A pointer for somebody who may still want the content. When all of these are gone and nobody has begun, it ends.
    static std::shared_ptr<Fetch> Share(const std::shared_ptr<Fetch>& fetch);

    // For the thread with the connection. Blocks until the end or until the connection has broken.
    // True: Ended. False: it can go on here with another connection, and nothing that has come is lost.
    // myTurn: is asked again and again before the content comes.
    [[nodiscard]] bool Receive(Session& session, const std::function<bool()>& myTurn);
    // Since when there is no connection any more, if it can go on. One that has brought nothing does not count.
    [[nodiscard]] std::optional<Clock::time_point> BrokenSince() const;
    // Of the first connection, or 0. For the other side when it comes back.
    [[nodiscard]] uint64_t FirstNumber() const;
    // The other side comes back, so the connection is broken, also if nobody has noticed here. Receive returns.
    void Break();
    // There will be no other connection. If it has ended already, this only tidies up.
    void GiveUp();
    // Nobody has the copy any more or can be reached. Takes what the old one has, if that is all.
    void DoWithout(CopyProblem problem);
    void Fail(CopyProblem problem);

private:
    enum class State_ { Connecting, Listed, Done, Failed };

    bool TakeList(Session& session, std::vector<uint8_t>& wanted);
    bool TakeListAgain(Session& session, std::vector<uint8_t>& wanted);
    bool ReceiveList(Session& session, CopyList& list);
    bool TakeFiles(Session& session, std::vector<uint8_t>& wanted);
    bool ServeReaders(Session& session);
    struct Piece;
    std::vector<Piece> NextPieces(size_t most);
    bool TakePiece(Session& session, const Piece& piece);
    [[nodiscard]] bool NobodyReads();
    bool KeepWaiting(Session& session, Clock::time_point& heard);
    // goOn: is asked for every file. False: stop.
    bool MakePlaces(const CopyList& list, const std::vector<bool>& takes, std::vector<uint8_t>& wanted,
                    const std::function<bool()>& goOn);
    [[nodiscard]] std::filesystem::path FindOld(const FileEntry& entry) const;
    bool TakeOver(const FileEntry& entry, const std::filesystem::path& place) const;
    [[nodiscard]] bool IsDeleted() const;
    [[nodiscard]] uint64_t CountBytes() const;
    [[nodiscard]] std::filesystem::path HalfMade() const;
    [[nodiscard]] std::filesystem::path PathFor(size_t entry, const FileEntry& about) const;
    void TidyUp();
    [[nodiscard]] static std::shared_ptr<Fetch> LastWithFiles(const std::shared_ptr<Fetch>& fetch);
    static void FinishFile(const FileEntry& entry, const std::filesystem::path& place);
    bool TakeFile(Session& session, size_t index);
    void Advance(uint64_t bytes);
    void TakeFail(CopyProblem problem);
    void TellWaiting();
    void Finish();

    const uint64_t m_ticket;
    const bool m_isText, m_hasNames;
    const std::filesystem::path m_folder;
    const std::function<void()> m_onNews;
    const std::function<Room(uint64_t)> m_roomFor;
    const CopyLimits m_limits;
    const Clock::time_point m_madeAt = Clock::now();

    // Empty before Listed, and do not change afterwards.
    std::vector<FileEntry> m_entries;
    std::map<std::string, size_t> m_byPath; // Where it is in m_entries.
    std::vector<uint16_t> m_topOf; // For each entry: the number of what was copied itself, from 1 on.
    uint64_t m_total = 0;
    bool m_direct = false; // There is no room for the files.
    std::vector<bool> m_kept; // Those that are in the folder all the same: empty ones, and those from the old one.
    std::string m_text; // Does not change since Done.

    // Only for the thread with the connection.
    std::vector<size_t> m_numbers; // For each entry: where it is in the list of the other computer.
    // The file that is on its way, how much of it is on the disk, and the hash of that.
    std::optional<size_t> m_partEntry;
    uint64_t m_partSize = 0;
    Hash m_partHash;
    bool m_wasUseful = false; // This connection has brought something.

    mutable std::mutex m_mutex; // For the rest.
    mutable std::condition_variable m_changed;
    uint64_t m_changes = 1;
    CopyInfo m_info; // Of the offer, later of the list.
    std::shared_ptr<Fetch> m_old; // What has come there has not to come again. Null when this one is done.
    bool m_abandoned = false;
    bool m_stoppedForNow = false;
    State_ m_state = State_::Connecting;
    std::string m_from;
    CopyProblem m_problem = CopyProblem::None;
    Socket m_socket = NoSocket; // While Receive works with it.
    uint64_t m_firstNumber = 0;
    std::optional<Clock::time_point> m_brokenSince;
    bool m_isConnected = false;
    size_t m_current = 0; // The entry that is on its way. Those before it are there.
    uint64_t m_currentBytes = 0, m_bytes = 0;
    SpeedMeter m_speed; // Of this connection.
    std::vector<bool> m_there, m_lost; // For each entry: complete, or it will never come.
    size_t m_firstMissing = 0; // All before it are one of the two. Only for NobodyReads.
    uint32_t m_leftOut = 0;
    std::optional<Clock::time_point> m_begun;
    std::optional<Clock::time_point> m_waitedFor; // Since when a program waits for the text.
    bool m_late = false;
    int m_users = 0; // Who could still begin.
    std::optional<Clock::time_point> m_listedAt;
    Clock::time_point m_toldAt, m_endedAt;
    std::map<uint64_t, Reader*> m_readers;
    uint64_t m_readerNumber = 0, m_lastRead = 0; // The one that has read last.
    uint64_t m_lastServed = 0; // The one that something was asked for last.
    int m_holds = 0;
    Clock::time_point m_heldAt; // When the last one has gone.
    bool m_dropped = false;
    bool m_isEnough = false; // See LeaveRest.
    bool m_isOver = false; // No new Reader gets anything.
    Clock::time_point m_lastReader; // When the last one has gone.
    std::vector<uint64_t> m_read; // For each entry that is direct: how much of it has come.
};

// A paste is going on, also when the program reads nothing for a while: it may have asked its user something. Until it goes the
// files stay.
class Fetch::Hold
{
public:
    explicit Hold(std::shared_ptr<Fetch> fetch);
    ~Hold();
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;

private:
    const std::shared_ptr<Fetch> m_fetch;
};

// A program that reads a file which does not come to the disk. Only what it is about to read is asked for, so it can also take a
// break. Several can read the same file. For one thread at a time.
class Fetch::Reader
{
public:
    Reader(std::shared_ptr<Fetch> fetch, size_t entry);
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    // It has come when the transfer was just over, and a new one is needed.
    [[nodiscard]] bool IsLate() const { return m_isLate; }
    // Blocks until all of it is there. False: it will not come. at + size is not behind the end of the file.
    bool Read(uint64_t at, void* to, size_t size);

private:
    friend class Fetch;
    struct Bytes
    {
        uint64_t from = 0;
        std::vector<uint8_t> data;
    };

    const std::shared_ptr<Fetch> m_fetch;
    const size_t m_entry;
    uint64_t m_number = 0;
    bool m_isLate = false; // Changes only in the constructor.
    // These need Fetch::m_mutex.
    std::deque<Bytes> m_bytes; // One after another, without a gap.
    uint64_t m_at = 0;         // The program is here.
    uint64_t m_wanted = 0;     // It waits until it has everything up to here. 0: it has not read anything yet.
    uint64_t m_have = 0;       // m_bytes ends here.
    uint64_t m_asked = 0;      // The other computer was asked up to here.
    uint32_t m_jumps = 0;      // The program went elsewhere: what was asked for before is for nobody.
};

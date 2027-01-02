#include "Transfer.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <thread>
#include <utility>

#include "System.h"

namespace fs = std::filesystem;

namespace
{
enum class FrameType : uint32_t { Ask = 1, List, Want, Wait, Block, End, Skip, Fail, Part };

constexpr size_t BlockSize = 256 * 1024;
// For as many files as anybody can allow, with paths of 240 characters on average.
constexpr size_t MaxListSize = 128 << 20;
constexpr size_t MaxWantSize = (LargestLimits.files + 7) / 8;
constexpr std::chrono::milliseconds NewsInterval{250}, TurnInterval{20}, LookInterval{50};
// For a program that reads a file while it comes: a piece for it is checked before it gets it. Ahead: so much is asked for before
// it is needed, but only for what was read last, and not if that much lies in the memory already for all files together.
constexpr uint32_t PieceSize = 1 << 20;
constexpr uint64_t Ahead = 16 << 20, MostAhead = 64 << 20;
// On their way at the same time. Few enough that they always fit into the connection: then both sides never wait for each other.
constexpr size_t MostPieces = 32;
// Nobody reads any more, but something was never read: the program may have left it out, or it asks its user something. The second
// one: it has said that the paste is still going on. But it may also have crashed.
constexpr std::chrono::minutes ReadersPause{1}, LongestQuestion{30};

struct FrameHead
{
    FrameType type;
    uint32_t size;
};
static_assert(sizeof(FrameHead) == 8, "wire format");

struct AskData
{
    uint8_t ticket[8];
    AskRole role;
    uint8_t first[8]; // Only for AskRole::Again.
};
static_assert(sizeof(AskData) == 17, "wire format");
constexpr size_t ShortAskSize = 9;

// Of the entry with this number in the list.
struct PartData
{
    uint64_t from, size;
    uint32_t entry;
    uint32_t whole; // 1: the hash at the end is that of the file from its start.
};
static_assert(sizeof(PartData) == 24, "wire format");

bool SendFrame(Session& session, FrameType type, const uint8_t* data = nullptr, size_t size = 0)
{
    const FrameHead head{type, static_cast<uint32_t>(size)};
    std::vector<uint8_t> wire(sizeof(head) + CipherStream::TagSize + (size ? size + CipherStream::TagSize : 0));
    session.tx.Seal(reinterpret_cast<const uint8_t*>(&head), sizeof(head), wire.data());
    if (size) session.tx.Seal(data, size, &wire[sizeof(head) + CipherStream::TagSize]);
    return SendAll(session.socket, wire.data(), wire.size());
}

bool SendFail(Session& session, CopyProblem problem)
{
    const auto number = static_cast<uint8_t>(problem);
    return SendFrame(session, FrameType::Fail, &number, 1);
}

struct Frame
{
    FrameType type{};
    std::vector<uint8_t> data;
};

// False if the connection has ended, or something forged or too large has come.
bool ReceiveFrame(Session& session, Frame& frame, size_t maxSize)
{
    uint8_t sealed[sizeof(FrameHead) + CipherStream::TagSize];
    FrameHead head;
    if (!ReceiveAll(session.socket, sealed, sizeof(sealed))
        || !session.rx.Open(sealed, sizeof(head), reinterpret_cast<uint8_t*>(&head)) || head.size > maxSize)
        return false;
    frame.type = head.type;
    frame.data.resize(head.size);
    if (!head.size) return true;
    std::vector<uint8_t> content(head.size + CipherStream::TagSize);
    return ReceiveAll(session.socket, content.data(), content.size())
        && session.rx.Open(content.data(), head.size, frame.data.data());
}

CopyProblem ToProblem(const Frame& frame)
{
    const uint8_t number = frame.data.size() == 1 ? frame.data[0] : 0;
    if (!number || number > static_cast<uint8_t>(CopyProblem::Cancelled)) return CopyProblem::Refused;
    return static_cast<CopyProblem>(number);
}

// What a file or a part of it has led to. Empty: go on.
using GiveStep = std::optional<GiveEnd>;

// The other side reads the last words, answers with End and ends the connection. What still comes from it before that is for
// nobody, but has to be read: if a connection is closed with something unread in it, the last words may get lost.
// False if there was no answer: then it may not have heard them.
bool WaitForTheEnd(Session& session, size_t maxSize)
{
    Frame frame;
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(SilenceMs);
    while (ReceiveFrame(session, frame, maxSize) && std::chrono::steady_clock::now() < until)
        if (frame.type == FrameType::End) return true;
    return false;
}

// This computer does not give any more. Without this the other side would wait for another connection.
GiveEnd StopGiving(Session& session)
{
    RefuseToGive(session, CopyProblem::Lost);
    return GiveEnd::Done;
}

GiveStep GiveText(Session& session, const std::string& text, const std::function<void()>& onBlock)
{
    const auto* const data = reinterpret_cast<const uint8_t*>(text.data());
    Hash hash;
    hash.Add(data, text.size());
    for (size_t at = 0; at < text.size(); at += BlockSize)
    {
        if (!SendFrame(session, FrameType::Block, data + at, std::min(BlockSize, text.size() - at))) return GiveEnd::Broken;
        onBlock();
    }
    const Key256 end = hash.Finish();
    if (!SendFrame(session, FrameType::End, end.data(), end.size())) return GiveEnd::Broken;
    return {};
}

struct Range
{
    uint64_t from = 0, size = 0;
    bool whole = false; // See PartData.
};

GiveStep GiveFile(Session& session, const FileEntry& entry, const fs::path& place, const Range& range,
                  std::vector<uint8_t>& block, const std::function<void()>& onBlock, const std::function<bool()>& goOn,
                  KeptHashes* hashes)
{
    const auto fail = [&](CopyProblem problem) { return RefuseToGive(session, problem) ? GiveEnd::Done : GiveEnd::Silent; };
    std::error_code error;
    const fs::file_time_type before = fs::last_write_time(place, error);
    std::ifstream in(place, std::ios::binary);
    if (error || !in)
    {
        if (!SendFrame(session, FrameType::Skip)) return GiveEnd::Broken;
        return {};
    }
    // Better now than after ten gigabytes.
    if (StampOf(before) != entry.stamp) return fail(CopyProblem::Changed);
    const uint64_t last = range.from + range.size;
    // Only if the hash is that of the file from its start, and the file is large enough.
    const bool keeps = hashes && (range.whole || !range.from) && last >= hashes->Left(0);
    // Before anything is read: if the file changes meanwhile, nobody finds what is kept from now on.
    const KeptHashes::File file{place, entry.size, entry.stamp, keeps ? ChangeTimeOf(place) : 0};
    KeptHashes::Part done;
    if (keeps) done = hashes->Find(file, range.from);
    Hash& hash = done.hash;
    uint64_t& at = done.size;
    if (!range.whole) at = range.from;
    if (at) in.seekg(static_cast<std::streamoff>(at));
    auto heard = std::chrono::steady_clock::now();
    while (at < last)
    {
        if (!goOn()) return StopGiving(session);
        const bool isThere = at < range.from; // Only for the hash.
        uint64_t left = (isThere ? range.from : last) - at;
        if (keeps) left = std::min(left, hashes->Left(at));
        const auto now = static_cast<size_t>(std::min<uint64_t>(left, BlockSize));
        if (!in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(now))) return fail(CopyProblem::Changed);
        hash.Add(block.data(), now);
        at += now;
        if (keeps) hashes->Add(file, done);
        if (isThere)
        {
            if (std::chrono::steady_clock::now() - heard < PatienceInterval) continue;
            heard = std::chrono::steady_clock::now();
            if (!AskForPatience(session)) return GiveEnd::Broken;
            // It still gives, also if this takes some minutes.
            onBlock();
            continue;
        }
        if (!SendFrame(session, FrameType::Block, block.data(), now)) return GiveEnd::Broken;
        onBlock();
    }
    // Half of it may be from before the change.
    const uint64_t whole = fs::file_size(place, error);
    const auto after = error ? fs::file_time_type() : fs::last_write_time(place, error);
    if (error || whole != entry.size || StampOf(after) != entry.stamp) return fail(CopyProblem::Changed);
    const Key256 end = hash.Finish();
    if (!SendFrame(session, FrameType::End, end.data(), end.size())) return GiveEnd::Broken;
    return {};
}

bool IsSet(const std::vector<uint8_t>& bits, size_t i) { return bits[i / 8] >> (i % 8) & 1; }
bool IsAnySet(const std::vector<uint8_t>& bits)
{
    return std::ranges::any_of(bits, [](uint8_t b) { return b != 0; });
}

GiveStep GiveWanted(Session& session, const Given& given, const std::vector<uint8_t>& wanted, std::vector<uint8_t>& block,
                    const std::function<void()>& onBlock, const std::function<bool()>& goOn, KeptHashes* hashes)
{
    const std::vector<FileEntry>& entries = given.list.entries;
    if (wanted.size() != (entries.size() + 7) / 8) return GiveEnd::Done;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (!IsSet(wanted, i) || entries[i].folder) continue;
        const GiveStep end =
            given.list.info.kind == CopyKind::Text
                ? GiveText(session, given.text, onBlock)
                : GiveFile(session, entries[i], given.places[i], {.size = entries[i].size}, block, onBlock, goOn, hashes);
        if (end) return end;
    }
    return {};
}

GiveStep GivePart(Session& session, const Given& given, const std::vector<uint8_t>& data, std::vector<uint8_t>& block,
                  const std::function<void()>& onBlock, const std::function<bool()>& goOn, KeptHashes* hashes)
{
    PartData part;
    if (data.size() != sizeof(part) || given.list.info.kind == CopyKind::Text) return GiveEnd::Done;
    std::memcpy(&part, data.data(), sizeof(part));
    if (part.entry >= given.list.entries.size()) return GiveEnd::Done;
    const FileEntry& entry = given.list.entries[part.entry];
    if (entry.folder || part.from > entry.size || part.size > entry.size - part.from) return GiveEnd::Done;
    const Range range{.from = part.from, .size = part.size, .whole = part.whole == 1};
    return GiveFile(session, entry, given.places[part.entry], range, block, onBlock, goOn, hashes);
}

bool SendPart(Session& session, size_t entry, const Range& range)
{
    const PartData part{
        .from = range.from, .size = range.size, .entry = static_cast<uint32_t>(entry), .whole = range.whole ? 1U : 0U};
    return SendFrame(session, FrameType::Part, reinterpret_cast<const uint8_t*>(&part), sizeof(part));
}
}

bool SendAsk(Session& session, const Ask& ask)
{
    AskData data{.ticket = {}, .role = ask.role, .first = {}};
    std::memcpy(data.ticket, &ask.ticket, sizeof(ask.ticket));
    std::memcpy(data.first, &ask.first, sizeof(ask.first));
    return SendFrame(session, FrameType::Ask, reinterpret_cast<const uint8_t*>(&data),
                     ask.role == AskRole::Again ? sizeof(data) : ShortAskSize);
}

bool ReceiveAsk(Session& session, Ask& ask)
{
    Frame frame;
    AskData data{};
    if (!ReceiveFrame(session, frame, sizeof(data)) || frame.type != FrameType::Ask || frame.data.size() < ShortAskSize)
        return false;
    std::memcpy(&data, frame.data.data(), frame.data.size());
    std::memcpy(&ask.ticket, data.ticket, sizeof(ask.ticket));
    std::memcpy(&ask.first, data.first, sizeof(ask.first));
    ask.role = data.role;
    if (ask.role == AskRole::Again) return frame.data.size() == sizeof(data);
    return frame.data.size() == ShortAskSize && (ask.role == AskRole::Wants || ask.role == AskRole::Has);
}

bool RefuseToGive(Session& session, CopyProblem problem)
{
    return SendFail(session, problem) && WaitForTheEnd(session, MaxWantSize);
}

void RefuseToTake(Session& session)
{
    // The list may still come.
    if (SendFrame(session, FrameType::End)) WaitForTheEnd(session, MaxListSize);
}

bool AskForPatience(Session& session) { return SendFrame(session, FrameType::Wait); }

KeptHashes::Part KeptHashes::Find(const File& file, uint64_t most) const
{
    const std::scoped_lock lock(m_mutex);
    const auto known = m_hashes.find(file);
    if (known == m_hashes.end()) return {};
    const auto behind = known->second.upper_bound(most);
    if (behind == known->second.begin()) return {};
    const auto& [size, hash] = *std::prev(behind);
    return {size, hash};
}

void KeptHashes::Add(const File& file, const Part& part)
{
    if (part.size % m_step) return;
    const std::scoped_lock lock(m_mutex);
    m_hashes[file].insert_or_assign(part.size, part.hash);
}

GiveEnd Give(Session& session, const Given& given, const std::function<void()>& onBlock, const std::function<bool()>& goOn,
             KeptHashes* hashes)
{
    const std::vector<uint8_t> list = ListToBytes(given.list);
    GiveEnd gone = GiveEnd::Silent;
    if (list.size() > MaxListSize) return RefuseToGive(session, CopyProblem::TooLarge) ? GiveEnd::Done : gone;
    if (!SendFrame(session, FrameType::List, list.data(), list.size())) return gone;
    std::vector<uint8_t> block(given.list.info.kind == CopyKind::Text ? 0 : BlockSize); // One for all files.
    auto heard = std::chrono::steady_clock::now();
    for (;;)
    {
        while (!WaitReadable(session.socket, static_cast<long>(LookInterval.count())))
        {
            if (!goOn()) return StopGiving(session);
            if (std::chrono::steady_clock::now() - heard > std::chrono::milliseconds(SilenceMs)) return gone;
        }
        Frame frame;
        if (!ReceiveFrame(session, frame, MaxWantSize)) return gone;
        gone = GiveEnd::Broken;
        GiveStep end;
        switch (frame.type)
        {
        case FrameType::Wait: break;
        case FrameType::Want: end = GiveWanted(session, given, frame.data, block, onBlock, goOn, hashes); break;
        case FrameType::Part: end = GivePart(session, given, frame.data, block, onBlock, goOn, hashes); break;
        default: return GiveEnd::Done; // End, or it does not keep to the rules.
        }
        if (end) return *end;
        heard = std::chrono::steady_clock::now();
    }
}

Fetch::Fetch(uint64_t ticket, const CopyInfo& info, fs::path folder, std::shared_ptr<Fetch> old, std::function<void()> onNews,
             bool everything, bool names, std::function<Room(uint64_t)> roomFor, const CopyLimits& limits)
    : m_ticket(ticket), m_isText(info.kind == CopyKind::Text), m_hasNames(names), m_folder(std::move(folder)),
      m_onNews(std::move(onNews)), m_roomFor(std::move(roomFor)), m_limits(limits), m_info(info), m_old(LastWithFiles(old))
{
    if (everything) m_begun = m_madeAt;
}

Fetch::~Fetch() { DeleteFiles(); }

void Fetch::DeleteFiles()
{
    std::error_code error;
    if (m_folder.empty()) return;
    fs::remove_all(m_folder, error);
    fs::remove_all(HalfMade(), error);
}

// Where DoWithout puts what MakePlaces had begun.
fs::path Fetch::HalfMade() const
{
    fs::path folder = m_folder;
    folder += "-half";
    return folder;
}

void Fetch::Abandon()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_abandoned = true;
    }
    Cancel();
}

void Fetch::StopForNow()
{
    {
        const std::scoped_lock lock(m_mutex);
        // After Cancel there is nothing any more.
        if (m_state == State_::Done || m_state == State_::Failed) return;
        m_stoppedForNow = true;
    }
    Cancel();
}

bool Fetch::IsStoppedForNow() const
{
    const std::scoped_lock lock(m_mutex);
    return m_stoppedForNow;
}

// After a broken connection the files that were complete are still good. After Cancel there are none, but the one before it may
// have some.
std::shared_ptr<Fetch> Fetch::LastWithFiles(const std::shared_ptr<Fetch>& fetch)
{
    if (!fetch) return nullptr;
    const std::scoped_lock lock(fetch->m_mutex);
    const bool over = fetch->m_state == State_::Done || fetch->m_state == State_::Failed;
    return over && !fetch->m_entries.empty() && !fetch->IsDeleted() ? fetch : fetch->m_old;
}

// What the thread with the connection does.

bool Fetch::Receive(Session& session, const std::function<bool()>& myTurn)
{
    bool again = false, ended = false;
    {
        const std::scoped_lock lock(m_mutex);
        ended = m_state == State_::Done || m_state == State_::Failed;
        again = m_state == State_::Listed;
        if (!ended)
        {
            m_socket = session.socket;
            m_isConnected = true;
            m_speed = {};
        }
        if (!ended && !again) m_firstNumber = session.number;
    }
    if (ended)
    {
        RefuseToTake(session);
        return true;
    }
    PrepareForInput(session.socket, IsText() ? TextSilenceMs : SilenceMs);
    m_wasUseful = !again;
    std::vector<uint8_t> wanted;
    bool fine = again ? TakeListAgain(session, wanted) : TakeList(session, wanted);
    auto heard = Clock::now();
    // Text does not wait for files, and a program that reads files while they come has its own pace.
    while (fine && (!Begun() || (!IsText() && !m_direct && !myTurn())))
    {
        std::this_thread::sleep_for(TurnInterval);
        {
            const std::scoped_lock lock(m_mutex);
            // Nobody is left who could still want it. Under one lock, so that nobody begins in between.
            if (!m_begun && !m_users && m_state == State_::Listed)
            {
                m_state = State_::Failed;
                m_problem = CopyProblem::Cancelled;
                m_endedAt = Clock::now();
            }
        }
        fine = !Ended() && KeepWaiting(session, heard);
    }
    fine = fine && (m_direct ? ServeReaders(session) : TakeFiles(session, wanted));
    if (fine) Finish();
    // These do nothing if it is known already what was wrong.
    else if (!Listed()) DoWithout(CopyProblem::Lost);
    else if (IsText() || !Begun()) Fail(CopyProblem::Lost);
    {
        const std::scoped_lock lock(m_mutex);
        m_socket = NoSocket;
        m_isConnected = false;
        ended = m_state != State_::Listed;
        // Otherwise it would never end with a computer that always answers and gives nothing.
        if (m_wasUseful || !m_brokenSince) m_brokenSince = Clock::now();
    }
    // So that the other side does not come back. After Cancel the connection has gone, and it finds out when it does.
    if (ended) SendFrame(session, FrameType::End);
    else m_onNews();
    TidyUp();
    return ended;
}

// The other side has said why there is nothing. It hears that this has arrived, so the connection has to stay for a moment.
void Fetch::TakeFail(CopyProblem problem)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_socket = NoSocket;
    }
    // What has come once is still here.
    if (problem == CopyProblem::Gone && !Listed()) DoWithout(problem);
    else Fail(problem);
}

void Fetch::GiveUp()
{
    Fail(CopyProblem::Lost);
    TidyUp();
}

void Fetch::Break()
{
    const std::scoped_lock lock(m_mutex);
    if (m_socket != NoSocket) Shutdown(m_socket);
}

std::optional<Fetch::Clock::time_point> Fetch::BrokenSince() const
{
    const std::scoped_lock lock(m_mutex);
    return m_state == State_::Listed && !m_isConnected ? m_brokenSince : std::nullopt;
}

uint64_t Fetch::FirstNumber() const
{
    const std::scoped_lock lock(m_mutex);
    return m_firstNumber;
}

// Nothing of it is kept then, not even what was complete. Needs m_mutex.
bool Fetch::IsDeleted() const
{
    return m_dropped || (m_problem == CopyProblem::Cancelled && !m_stoppedForNow) || m_problem == CopyProblem::NoSpace;
}

bool Fetch::Drop(std::chrono::milliseconds unused)
{
    const std::scoped_lock lock(m_mutex);
    const bool over = m_state == State_::Done || m_state == State_::Failed;
    if (!over || m_holds || Clock::now() - std::max(m_endedAt, m_heldAt) < unused || !CountBytes()) return false;
    m_dropped = true;
    return true;
}

bool Fetch::Has(const fs::path& top) const
{
    std::error_code error;
    return !IsText() && fs::equivalent(m_folder, top.parent_path(), error);
}

bool Fetch::IsDropped() const
{
    const std::scoped_lock lock(m_mutex);
    return m_dropped;
}

uint64_t Fetch::SizeOnDisk() const
{
    const std::scoped_lock lock(m_mutex);
    return CountBytes();
}

// Needs m_mutex.
uint64_t Fetch::CountBytes() const
{
    if (IsText() || IsDeleted()) return 0;
    uint64_t size = 0;
    for (size_t i = 0; i < m_entries.size(); ++i)
    {
        if (m_entries[i].folder || IsDirect(i)) continue;
        if (m_there[i]) size += m_entries[i].size;
        // Of one that has failed in the middle nothing is left.
        else if (i == m_current && m_state == State_::Listed) size += m_currentBytes;
    }
    return size;
}

// What is not complete, or not wanted any more.
void Fetch::TidyUp()
{
    size_t half = 0;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Failed || IsText() || m_abandoned) return;
        half = IsDeleted() ? SIZE_MAX : m_current;
        if (half < m_there.size() && m_there[half]) return;
    }
    std::error_code error;
    if (half == SIZE_MAX) DeleteFiles();
    else if (half < m_entries.size()) fs::remove(PathOf(half), error);
}

// The other side gives up when it hears nothing. False if it has gone, or does not give any more.
bool Fetch::KeepWaiting(Session& session, Clock::time_point& heard)
{
    // It has nothing to say now, except that.
    if (WaitReadable(session.socket, 0))
    {
        Frame frame;
        if (ReceiveFrame(session, frame, 1)) TakeFail(frame.type == FrameType::Fail ? ToProblem(frame) : CopyProblem::Refused);
        return false;
    }
    const auto now = Clock::now();
    if (now - heard <= PatienceInterval) return true;
    heard = now;
    m_wasUseful = true;
    m_onNews();
    return SendFrame(session, FrameType::Wait);
}

// False if there is none.
bool Fetch::ReceiveList(Session& session, CopyList& list)
{
    Frame frame;
    do
    {
        // For a large folder the other computer needs a while.
        m_onNews();
        if (!ReceiveFrame(session, frame, MaxListSize)) return false;
    }
    while (frame.type == FrameType::Wait);
    if (frame.type == FrameType::Fail)
    {
        TakeFail(ToProblem(frame));
        return false;
    }
    if (frame.type == FrameType::List && ListFromBytes(frame.data, list)) return true;
    Fail(CopyProblem::Refused);
    return false;
}

bool Fetch::TakeList(Session& session, std::vector<uint8_t>& wanted)
{
    CopyList list;
    if (!ReceiveList(session, list)) return false;
    std::vector<bool> takes;
    // What was offered as files must not turn out to be text, and the other way round: the system was told already.
    const ListProblem problem =
        (list.info.kind == CopyKind::Text) == IsText() ? CheckList(list, OwnNameRules, takes, m_limits) : ListProblem::Refused;
    if (problem != ListProblem::None)
    {
        Fail(problem == ListProblem::TooLarge ? CopyProblem::TooLarge : CopyProblem::Refused);
        return false;
    }
    auto heard = Clock::now();
    return MakePlaces(list, takes, wanted, [&] { return KeepWaiting(session, heard); });
}

// After a broken connection. Everything that was taken from the first list has to be the same, otherwise half of a file would be
// from another one.
bool Fetch::TakeListAgain(Session& session, std::vector<uint8_t>& wanted)
{
    CopyList list;
    if (!ReceiveList(session, list)) return false;
    wanted.assign((list.entries.size() + 7) / 8, 0);
    size_t known = 0;
    for (size_t i = 0; i < list.entries.size() && known < m_entries.size(); ++i)
    {
        if (!IsUnchanged(m_entries[known], list.entries[i])) continue;
        const std::scoped_lock lock(m_mutex);
        m_numbers[known] = i;
        if (!m_there[known] && !m_lost[known]) wanted[i / 8] = static_cast<uint8_t>(wanted[i / 8] | 1 << (i % 8));
        ++known;
    }
    if (known == m_entries.size()) return true;
    Fail(CopyProblem::Changed);
    return false;
}

// Makes the folders and the files, still empty. So the file system itself says which names it takes, and whether two are the
// same for it. After this the list does not change any more.
bool Fetch::MakePlaces(const CopyList& list, const std::vector<bool>& takes, std::vector<uint8_t>& wanted,
                       const std::function<bool()>& goOn)
{
    wanted.assign((list.entries.size() + 7) / 8, 0);
    std::error_code error;
    if (!IsText())
    {
        fs::create_directories(m_folder, error);
        if (!error) fs::permissions(m_folder, fs::perms::owner_all, error);
        if (error)
        {
            Fail(CopyProblem::Disk);
            return false;
        }
    }

    uint32_t leftOut = list.leftOut;
    uint16_t tops = 0;
    uint64_t total = 0;
    std::vector<FileEntry> entries;
    std::vector<uint16_t> topOf;
    std::map<std::string, size_t> byPath;
    std::vector<bool> have;
    std::vector<size_t> numbers;
    std::set<std::string> lost; // Folders.
    for (size_t i = 0; i < list.entries.size(); ++i)
    {
        // With many files this takes a while.
        if (Ended() || !goOn()) return false;
        const FileEntry& entry = list.entries[i];
        const size_t slash = entry.path.rfind('/');
        bool takesIt = takes[i] && (slash == std::string::npos || !lost.contains(entry.path.substr(0, slash)));
        bool there = false;
        if (takesIt && !IsText())
        {
            const fs::path place = PathFor(entries.size(), entry);
            takesIt = !m_hasNames || fs::symlink_status(place, error).type() == fs::file_type::not_found;
            if (takesIt && entry.folder) takesIt = there = !m_hasNames || fs::create_directory(place, error);
            else if (takesIt && !(there = TakeOver(entry, place)))
            {
                // Without names it is made when its content comes. An empty one has none.
                takesIt = (!m_hasNames && entry.size) || std::ofstream(place, std::ios::binary).good();
                there = takesIt && !entry.size;
                if (there) FinishFile(entry, place);
            }
        }
        if (!takesIt)
        {
            ++leftOut;
            if (entry.folder) lost.insert(entry.path);
            continue;
        }
        if (slash == std::string::npos && tops < UINT16_MAX) ++tops;
        byPath.emplace(entry.path, entries.size());
        entries.push_back(entry);
        topOf.push_back(tops);
        have.push_back(there);
        numbers.push_back(i);
        if (there) continue;
        wanted[i / 8] = static_cast<uint8_t>(wanted[i / 8] | 1 << (i % 8));
        total += entry.size;
    }

    const Room room = !IsText() && m_roomFor ? m_roomFor(total) : Room::Disk;
    const bool direct = room == Room::Direct;
    if (!IsText())
    {
        const fs::space_info space = fs::space(m_folder, error);
        if (room == Room::None || (!direct && !error && space.available < total))
        {
            Fail(CopyProblem::NoSpace);
            return false;
        }
        if (entries.empty())
        {
            Fail(leftOut ? CopyProblem::Nothing : CopyProblem::Gone);
            return false;
        }
        // A program may look at them before their content comes, to find room for it.
        for (size_t i = 0; m_hasNames && !direct && i < entries.size(); ++i)
            if (!have[i]) fs::resize_file(PathFor(i, entries[i]), entries[i].size, error);
    }
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Connecting) return false;
        m_entries = std::move(entries);
        m_topOf = std::move(topOf);
        m_byPath = std::move(byPath);
        m_kept = have;
        m_there = std::move(have);
        m_numbers = std::move(numbers);
        m_read.assign(direct ? m_entries.size() : 0, 0);
        m_direct = direct;
        m_total = total;
        m_from = list.from;
        m_info = {list.info.kind, tops};
        m_lost.assign(m_entries.size(), false);
        m_leftOut = leftOut;
        m_state = State_::Listed;
        m_listedAt = Clock::now();
    }
    TellWaiting();
    return true;
}

// The same file came with an earlier paste. Empty: no.
fs::path Fetch::FindOld(const FileEntry& entry) const
{
    // Nothing in these changes any more, see LastWithFiles.
    for (const Fetch* old = m_old.get(); old; old = old->m_old.get())
    {
        const auto it = old->m_byPath.find(entry.path);
        if (it == old->m_byPath.end() || old->m_entries[it->second] != entry || !old->m_there[it->second]) continue;
        // A program may have opened it right here and changed it.
        const fs::path own = old->PathOf(it->second);
        std::error_code error;
        if (fs::file_size(own, error) != entry.size || error || ToSeconds(fs::last_write_time(own, error)) != entry.changed)
            continue;
        return own;
    }
    return {};
}

bool Fetch::TakeOver(const FileEntry& entry, const fs::path& place) const
{
    const fs::path old = FindOld(entry);
    std::error_code error;
    if (!old.empty()) fs::create_hard_link(old, place, error);
    return !old.empty() && !error;
}

void Fetch::FinishFile(const FileEntry& entry, const fs::path& place)
{
    // Without these the file is still good.
    std::error_code error;
    if (entry.program) fs::permissions(place, fs::perms::owner_exec, fs::perm_options::add, error);
    fs::last_write_time(place, FromSeconds(entry.changed), error);
}

// The content of everything that is still missing.
bool Fetch::TakeFiles(Session& session, std::vector<uint8_t>& wanted)
{
    const auto take = [&](size_t entry)
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_current = entry;
            m_currentBytes = m_partEntry == entry ? m_partSize : 0;
        }
        return TakeFile(session, entry);
    };
    // The rest of the one that was on its way.
    if (m_partEntry && m_partSize)
    {
        const size_t entry = *m_partEntry, number = m_numbers[entry];
        wanted[number / 8] = static_cast<uint8_t>(wanted[number / 8] & ~(1 << (number % 8)));
        const Range rest{.from = m_partSize, .size = m_entries[entry].size - m_partSize, .whole = true};
        if (!SendPart(session, number, rest) || !take(entry)) return false;
    }
    if (!IsAnySet(wanted)) return true;
    if (!SendFrame(session, FrameType::Want, wanted.data(), wanted.size())) return false;
    for (size_t i = 0; i < m_entries.size(); ++i)
        if (IsSet(wanted, m_numbers[i]) && !take(i)) return false;
    return true;
}

bool Fetch::TakeFile(Session& session, size_t index)
{
    const FileEntry& entry = m_entries[index];
    const fs::path place = IsText() ? fs::path() : PathOf(index);
    if (m_partEntry != index) m_partSize = 0;
    if (!m_partSize) m_partHash = {};
    m_partEntry = index;
    std::error_code error;
    std::ofstream out;
    if (!IsText())
    {
        // With a name it has its size from the beginning, see MakePlaces.
        if (m_partSize && fs::file_size(place, error) != (m_hasNames ? entry.size : m_partSize))
        {
            // Somebody has changed it here.
            Fail(CopyProblem::Disk);
            return false;
        }
        out.open(place, std::ios::binary | (m_hasNames ? std::ios::in : m_partSize ? std::ios::app : std::ios::trunc));
        if (m_hasNames) out.seekp(static_cast<std::streamoff>(m_partSize));
    }
    std::string text;
    uint64_t& size = m_partSize;
    Frame frame;
    for (;;)
    {
        if (!ReceiveFrame(session, frame, BlockSize) || (IsText() && Clock::now() - m_madeAt > TextTimeout)) return false;
        switch (frame.type)
        {
        case FrameType::Wait: m_wasUseful = true; continue; // It reads what is here already.
        case FrameType::Block:
            size += frame.data.size();
            if (frame.data.empty() || size > entry.size)
            {
                Fail(CopyProblem::Refused);
                return false;
            }
            m_partHash.Add(frame.data.data(), frame.data.size());
            if (IsText()) text.append(frame.data.begin(), frame.data.end());
            // Whoever waits for these bytes reads them from the disk.
            else if (!out.write(reinterpret_cast<const char*>(frame.data.data()), static_cast<std::streamsize>(frame.data.size()))
                     || !out.flush())
            {
                const fs::space_info space = fs::space(m_folder, error);
                Fail(!error && space.available < BlockSize ? CopyProblem::NoSpace : CopyProblem::Disk);
                return false;
            }
            Advance(frame.data.size());
            continue;
        case FrameType::End:
            if (const Key256 end = m_partHash.Finish(); size != entry.size || !std::ranges::equal(frame.data, end))
            {
                Fail(CopyProblem::Changed);
                return false;
            }
            if (IsText()) m_text = std::move(text);
            else
            {
                out.close();
                FinishFile(entry, place);
            }
            break;
        case FrameType::Skip:
            out.close();
            fs::remove(place, error);
            break;
        case FrameType::Fail: TakeFail(ToProblem(frame)); return false;
        default: Fail(CopyProblem::Refused); return false;
        }
        break;
    }
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Listed) return false;
        if (frame.type == FrameType::End) m_there[index] = true;
        else
        {
            m_lost[index] = true;
            ++m_leftOut;
            m_bytes += entry.size - size;
        }
    }
    m_partEntry.reset();
    m_wasUseful = true;
    TellWaiting();
    return true;
}

// What one Reader needs next.
struct Fetch::Piece
{
    uint64_t reader = 0;
    uint32_t jumps = 0;
    size_t entry = 0;
    uint64_t from = 0;
    uint32_t size = 0;
};

// Needs m_mutex. True: the files were read, as far as somebody wanted them.
bool Fetch::NobodyReads()
{
    if (!m_readers.empty()) return false;
    if (!m_users || m_isEnough) return true;
    // Not from the beginning: this comes after every file.
    while (m_firstMissing < m_entries.size() && (m_there[m_firstMissing] || m_lost[m_firstMissing])) ++m_firstMissing;
    return m_firstMissing == m_entries.size()
        || Clock::now() - std::max(m_lastReader, m_begun.value_or(m_madeAt)) > (m_holds ? LongestQuestion : ReadersPause);
}

// Needs m_mutex. One for each in turn, so that none has to wait for all the others.
std::vector<Fetch::Piece> Fetch::NextPieces(size_t most)
{
    std::vector<Piece> next;
    uint64_t ahead = 0;
    for (const auto& [number, reader] : m_readers) ahead += reader->m_asked - std::min(reader->m_asked, reader->m_at);
    // The round goes on where the last one has ended.
    auto at = m_readers.upper_bound(m_lastServed);
    for (size_t idle = 0; next.size() < most && idle < m_readers.size(); ++at)
    {
        if (at == m_readers.end()) at = m_readers.begin();
        const auto& [number, reader] = *at;
        const uint64_t whole = m_entries[reader->m_entry].size;
        uint64_t end = reader->m_wanted;
        if (number == m_lastRead && ahead < MostAhead) end = std::max(end, std::min(whole, reader->m_at + Ahead));
        if (reader->m_asked >= end || m_lost[reader->m_entry])
        {
            ++idle;
            continue;
        }
        const auto size = static_cast<uint32_t>(std::min<uint64_t>(PieceSize, whole - reader->m_asked));
        next.push_back({number, reader->m_jumps, reader->m_entry, reader->m_asked, size});
        reader->m_asked += size;
        ahead += size;
        m_lastServed = number;
        idle = 0;
    }
    return next;
}

// Until nobody reads any more. Several pieces are on their way at the same time, and come in the same order.
bool Fetch::ServeReaders(Session& session)
{
    {
        // What a broken connection still had to bring does not come.
        const std::scoped_lock lock(m_mutex);
        for (const auto& [number, reader] : m_readers) reader->m_asked = reader->m_have;
    }
    std::deque<Piece> asked;
    auto heard = Clock::now();
    for (;;)
    {
        std::vector<Piece> next;
        uint64_t seen = 0;
        {
            const std::scoped_lock lock(m_mutex);
            if (m_state != State_::Listed) return false;
            next = NextPieces(MostPieces - asked.size());
            m_isOver = next.empty() && asked.empty() && NobodyReads();
            if (m_isOver) return true;
            seen = m_changes;
        }
        for (const Piece& piece : next)
        {
            if (!SendPart(session, m_numbers[piece.entry], {.from = piece.from, .size = piece.size})) return false;
            asked.push_back(piece);
        }
        if (asked.empty())
        {
            WaitForChange(seen, LookInterval);
            if (!KeepWaiting(session, heard)) return false;
            continue;
        }
        if (!TakePiece(session, asked.front())) return false;
        asked.pop_front();
        heard = Clock::now();
    }
}

bool Fetch::TakePiece(Session& session, const Piece& piece)
{
    std::vector<uint8_t> data;
    data.reserve(piece.size);
    Hash hash;
    Frame frame;
    do
    {
        if (!ReceiveFrame(session, frame, BlockSize)) return false;
        if (frame.type == FrameType::Fail)
        {
            TakeFail(ToProblem(frame));
            return false;
        }
        if (frame.type != FrameType::Block) continue;
        if (frame.data.empty() || frame.data.size() > piece.size - data.size()) break;
        hash.Add(frame.data.data(), frame.data.size());
        data.insert(data.end(), frame.data.begin(), frame.data.end());
    }
    while (frame.type == FrameType::Block || frame.type == FrameType::Wait);
    const bool skipped = frame.type == FrameType::Skip;
    if (!skipped && (frame.type != FrameType::End || data.size() != piece.size || !std::ranges::equal(frame.data, hash.Finish())))
    {
        Fail(frame.type == FrameType::End ? CopyProblem::Changed : CopyProblem::Refused);
        return false;
    }

    m_wasUseful = true;
    bool news = false;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Listed) return false;
        m_current = piece.entry;
        const uint64_t end = piece.from + piece.size, whole = m_entries[piece.entry].size;
        if (skipped && !m_lost[piece.entry])
        {
            m_lost[piece.entry] = true;
            ++m_leftOut;
        }
        const uint64_t read = skipped ? whole : end;
        if (read > m_read[piece.entry]) m_bytes += read - std::exchange(m_read[piece.entry], read);
        if (!skipped && end == whole) m_there[piece.entry] = true;
        if (!skipped) m_speed.Add(Clock::now(), piece.size);
        const auto reader = m_readers.find(piece.reader);
        if (!skipped && reader != m_readers.end() && reader->second->m_jumps == piece.jumps)
        {
            reader->second->m_bytes.push_back({piece.from, std::move(data)});
            reader->second->m_have = end;
        }
        const auto now = Clock::now();
        news = now - m_toldAt > NewsInterval;
        if (news) m_toldAt = now;
    }
    TellWaiting();
    if (news) m_onNews();
    return true;
}

Fetch::Hold::Hold(std::shared_ptr<Fetch> fetch) : m_fetch(std::move(fetch))
{
    const std::scoped_lock lock(m_fetch->m_mutex);
    ++m_fetch->m_holds;
}

Fetch::Hold::~Hold()
{
    const std::scoped_lock lock(m_fetch->m_mutex);
    --m_fetch->m_holds;
    m_fetch->m_heldAt = Clock::now();
}

bool Fetch::IsOver() const
{
    const std::scoped_lock lock(m_mutex);
    return m_isOver;
}

void Fetch::LeaveRest()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_isEnough = true;
    }
    TellWaiting();
}

Fetch::Reader::Reader(std::shared_ptr<Fetch> fetch, size_t entry) : m_fetch(std::move(fetch)), m_entry(entry)
{
    const std::scoped_lock lock(m_fetch->m_mutex);
    m_isLate = m_fetch->m_isOver || m_fetch->m_state != State_::Listed;
    m_number = ++m_fetch->m_readerNumber;
    m_fetch->m_readers.emplace(m_number, this);
}

Fetch::Reader::~Reader()
{
    {
        const std::scoped_lock lock(m_fetch->m_mutex);
        m_fetch->m_readers.erase(m_number);
        m_fetch->m_lastReader = Clock::now();
    }
    m_fetch->TellWaiting();
}

bool Fetch::Reader::Read(uint64_t at, void* to, size_t size)
{
    m_fetch->Begin();
    {
        const std::scoped_lock lock(m_fetch->m_mutex);
        const uint64_t start = m_bytes.empty() ? m_have : m_bytes.front().from;
        if (at < start || at > m_have)
        {
            m_bytes.clear();
            m_have = m_asked = at;
            ++m_jumps;
        }
        m_at = at;
        m_wanted = at + size;
        m_fetch->m_lastRead = m_number;
    }
    auto* const out = static_cast<uint8_t*>(to);
    bool moved = true;
    for (size_t done = 0;;)
    {
        // The thread with the connection looks what it has to ask for. Only then: otherwise two readers would wake each other.
        if (std::exchange(moved, false)) m_fetch->TellWaiting();
        std::unique_lock lock(m_fetch->m_mutex);
        if (m_fetch->m_problem == CopyProblem::Cancelled) return false;
        while (!m_bytes.empty() && (done < size || m_bytes.front().from + m_bytes.front().data.size() <= m_at))
        {
            const Bytes& first = m_bytes.front();
            const uint64_t offset = m_at - first.from;
            const size_t now = offset < first.data.size() ? std::min<size_t>(size - done, first.data.size() - offset) : 0;
            if (now) std::memcpy(out + done, &first.data[offset], now);
            done += now;
            m_at += now;
            moved = moved || now;
            if (m_at >= first.from + first.data.size()) m_bytes.pop_front();
        }
        if (done == size) return true;
        if (m_fetch->m_state != State_::Listed || m_fetch->m_lost[m_entry]) return false;
        if (moved) continue;
        const uint64_t seen = m_fetch->m_changes;
        m_fetch->m_changed.wait(lock, [&] { return m_fetch->m_changes != seen; });
    }
}

void Fetch::Advance(uint64_t bytes)
{
    m_wasUseful = true;
    bool news = false;
    {
        const std::scoped_lock lock(m_mutex);
        m_bytes += bytes;
        m_currentBytes += bytes;
        const auto now = Clock::now();
        m_speed.Add(now, bytes);
        news = now - m_toldAt > NewsInterval;
        if (news) m_toldAt = now;
    }
    TellWaiting();
    if (news) m_onNews();
}

void Fetch::Finish()
{
    // The other computer could not read a single file any more.
    if (!IsText() && Tops().empty()) return Fail(CopyProblem::Nothing);

    // Only now: every new file has changed the time of its folder.
    std::error_code error;
    if (!IsText() && m_hasNames)
        for (size_t i = m_entries.size(); i-- > 0;)
            if (m_entries[i].folder) fs::last_write_time(PathOf(i), FromSeconds(m_entries[i].changed), error);
    std::shared_ptr<Fetch> before;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Listed) return;
        m_state = State_::Done;
        m_endedAt = Clock::now();
        if (m_leftOut) m_problem = CopyProblem::LeftOut;
        // Its files are here now too, as far as they are still wanted.
        before = std::move(m_old);
    }
    TellWaiting();
    m_onNews();
}

void Fetch::Fail(CopyProblem problem)
{
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state == State_::Done || m_state == State_::Failed) return;
        // Nobody reads any more, and whoever has read has got it all. If a program still wants another file, that is a new one.
        const bool isEnough = problem == CopyProblem::Lost && m_direct && m_bytes && m_readers.empty();
        m_state = isEnough ? State_::Done : State_::Failed;
        m_problem = !isEnough ? problem : m_leftOut ? CopyProblem::LeftOut : CopyProblem::None;
        m_endedAt = Clock::now();
        // Wakes the thread with the connection, and the other side stops sending.
        if (m_socket != NoSocket) Abort(m_socket);
    }
    TellWaiting();
    m_onNews();
}

void Fetch::DoWithout(CopyProblem problem)
{
    std::shared_ptr<Fetch> old;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Connecting) return;
        old = m_old;
    }
    // First this: whoever waits for the list must not get one that is good for nothing.
    if (old && !IsText()
        && std::ranges::all_of(old->m_entries, [this](const FileEntry& e) { return e.folder || !e.size || !FindOld(e).empty(); }))
    {
        const CopyList list{.info = old->m_info, .from = old->From(), .leftOut = 0, .entries = old->m_entries};
        // If the list had come, a part of the files may be there already, and MakePlaces would take them for names that do not
        // work here. Deleting them may take a while, so that comes with the others.
        std::error_code error;
        fs::rename(m_folder, HalfMade(), error);
        if (error) fs::remove_all(m_folder, error);
        std::vector<uint8_t> wanted;
        if (MakePlaces(list, std::vector<bool>(list.entries.size(), true), wanted, [] { return true; })
            && std::ranges::none_of(wanted, [](uint8_t bits) { return bits != 0; }))
            return Finish();
    }
    Fail(problem);
    TidyUp();
}

void Fetch::TellWaiting()
{
    {
        const std::scoped_lock lock(m_mutex);
        ++m_changes;
    }
    m_changed.notify_all();
}

// What the others ask.

void Fetch::Begin()
{
    const std::scoped_lock lock(m_mutex);
    if (!m_begun) m_begun = Clock::now();
}

std::optional<Fetch::Clock::time_point> Fetch::Begun() const
{
    const std::scoped_lock lock(m_mutex);
    return m_begun;
}

std::shared_ptr<Fetch> Fetch::Share(const std::shared_ptr<Fetch>& fetch)
{
    {
        const std::scoped_lock lock(fetch->m_mutex);
        ++fetch->m_users;
    }
    return {fetch.get(), [fetch](Fetch*)
            {
                const std::scoped_lock lock(fetch->m_mutex);
                --fetch->m_users;
            }};
}

bool Fetch::WaitForList()
{
    std::unique_lock lock(m_mutex);
    m_changed.wait(lock, [&] { return m_state != State_::Connecting; });
    return m_state != State_::Failed;
}

Arrival Fetch::Look(size_t entry, uint64_t end) const
{
    const std::scoped_lock lock(m_mutex);
    if (m_entries.empty() && m_state != State_::Failed) return Arrival::NotYet;
    if (entry >= m_entries.size() || IsDeleted()) return Arrival::Never;
    const bool whole = end >= m_entries[entry].size;
    if (m_there[entry] || (!whole && !m_lost[entry] && m_current == entry && m_currentBytes >= end)) return Arrival::Yes;
    return m_lost[entry] || m_state == State_::Failed || m_state == State_::Done ? Arrival::Never : Arrival::NotYet;
}

bool Fetch::Listed() const
{
    const std::scoped_lock lock(m_mutex);
    return !m_entries.empty();
}

uint64_t Fetch::WaitForChange(uint64_t seen, std::chrono::milliseconds most) const
{
    std::unique_lock lock(m_mutex);
    m_changed.wait_for(lock, most, [&] { return m_changes != seen; });
    return m_changes;
}

bool Fetch::WaitFor(size_t entry, uint64_t end)
{
    Begin();
    for (uint64_t seen = 0;;)
    {
        // First this: what comes in between is a change.
        seen = WaitForChange(seen, std::chrono::hours(1));
        if (const Arrival arrival = Look(entry, end); arrival != Arrival::NotYet) return arrival == Arrival::Yes;
    }
}

bool Fetch::WaitForAll(std::chrono::milliseconds most)
{
    Begin();
    std::unique_lock lock(m_mutex);
    m_changed.wait_for(lock, most, [&] { return m_state == State_::Done || m_state == State_::Failed; });
    return m_state == State_::Done;
}

std::chrono::milliseconds Fetch::PatienceLeft()
{
    const std::scoped_lock lock(m_mutex);
    const auto now = Clock::now();
    if (!m_waitedFor) m_waitedFor = now;
    return std::max(std::chrono::milliseconds{0},
                    std::chrono::duration_cast<std::chrono::milliseconds>(*m_waitedFor + TextPatience - now));
}

bool Fetch::SetLate()
{
    const std::scoped_lock lock(m_mutex);
    if (m_state == State_::Done || m_state == State_::Failed) return false;
    return m_late = true;
}

bool Fetch::WasLate() const
{
    const std::scoped_lock lock(m_mutex);
    return m_late;
}

fs::path Fetch::PathFor(size_t entry, const FileEntry& about) const
{
    return m_folder / (m_hasNames ? FromUtf8(about.path) : fs::path(std::to_string(entry)));
}

std::vector<fs::path> Fetch::Tops() const
{
    std::vector<fs::path> out;
    const std::scoped_lock lock(m_mutex);
    for (size_t i = 0; i < m_entries.size(); ++i)
        if (!m_lost[i] && m_entries[i].path.find('/') == std::string::npos) out.push_back(PathOf(i));
    return out;
}

bool Fetch::Ended() const
{
    const std::scoped_lock lock(m_mutex);
    return m_state == State_::Done || m_state == State_::Failed;
}

bool Fetch::Failed() const
{
    const std::scoped_lock lock(m_mutex);
    return m_state == State_::Failed;
}

CopyProblem Fetch::Problem() const
{
    const std::scoped_lock lock(m_mutex);
    return m_problem;
}

CopyState Fetch::State() const
{
    const std::scoped_lock lock(m_mutex);
    CopyState state;
    state.getting = m_info;
    state.problem = m_problem;
    if (m_state == State_::Connecting || m_topOf.empty()) return state;
    state.current = m_topOf[std::min(m_current, m_topOf.size() - 1)];
    state.percent = static_cast<uint8_t>(m_total ? m_bytes * 100 / m_total : 100);
    state.broken = m_state == State_::Listed && m_brokenSince && !m_isConnected;
    if (m_state == State_::Listed && m_isConnected) state.speed = m_speed.Get(Clock::now());
    return state;
}

std::string Fetch::From() const
{
    const std::scoped_lock lock(m_mutex);
    return m_from;
}

uint64_t Fetch::RoomForTheRest() const
{
    const std::scoped_lock lock(m_mutex);
    if (m_state != State_::Listed || !m_begun || IsText()) return 0;
    return (m_total - std::min(m_bytes, m_total)) * (m_direct ? 1 : 2);
}

Fetch::Clock::time_point Fetch::ListedAt() const
{
    const std::scoped_lock lock(m_mutex);
    return m_listedAt.value_or(Clock::now());
}

Fetch::Clock::time_point Fetch::EndedAt() const
{
    const std::scoped_lock lock(m_mutex);
    return m_endedAt;
}

#include "Transfer.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <thread>
#include <utility>

#include "System.h"

namespace fs = std::filesystem;

namespace
{
enum class FrameType : uint32_t { Ask = 1, List, Want, Wait, Block, End, Skip, Fail };

constexpr size_t BlockSize = 256 * 1024;
constexpr size_t MaxListSize = 64 << 20;
constexpr size_t MaxWantSize = (MaxEntries + 7) / 8;
constexpr std::chrono::milliseconds NewsInterval{250}, TurnInterval{20};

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
};
static_assert(sizeof(AskData) == 9, "wire format");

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

bool GiveText(Session& session, const std::string& text, const std::function<void()>& onBlock)
{
    const auto* const data = reinterpret_cast<const uint8_t*>(text.data());
    Hash hash;
    hash.Add(data, text.size());
    for (size_t at = 0; at < text.size(); at += BlockSize)
    {
        if (!SendFrame(session, FrameType::Block, data + at, std::min(BlockSize, text.size() - at))) return false;
        onBlock();
    }
    const Key256 end = hash.Finish();
    return SendFrame(session, FrameType::End, end.data(), end.size());
}

bool GiveFile(Session& session, const FileEntry& entry, const fs::path& place, std::vector<uint8_t>& block,
              const std::function<void()>& onBlock)
{
    std::error_code error;
    const fs::file_time_type before = fs::last_write_time(place, error);
    std::ifstream in(place, std::ios::binary);
    if (error || !in) return SendFrame(session, FrameType::Skip);
    // Better now than after ten gigabytes.
    if (ToSeconds(before) != entry.changed)
    {
        SendFail(session, CopyProblem::Changed);
        return false;
    }
    Hash hash;
    for (uint64_t left = entry.size; left;)
    {
        const auto size = static_cast<size_t>(std::min<uint64_t>(left, BlockSize));
        if (!in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(size)))
        {
            SendFail(session, CopyProblem::Changed);
            return false;
        }
        hash.Add(block.data(), size);
        if (!SendFrame(session, FrameType::Block, block.data(), size)) return false;
        left -= size;
        onBlock();
    }
    // Half of it may be from before the change.
    const uint64_t size = fs::file_size(place, error);
    const auto after = error ? fs::file_time_type() : fs::last_write_time(place, error);
    if (error || size != entry.size || after != before || ToSeconds(after) != entry.changed)
    {
        SendFail(session, CopyProblem::Changed);
        return false;
    }
    const Key256 end = hash.Finish();
    return SendFrame(session, FrameType::End, end.data(), end.size());
}

bool IsSet(const std::vector<uint8_t>& bits, size_t i) { return bits[i / 8] >> (i % 8) & 1; }
}

bool SendAsk(Session& session, uint64_t ticket, AskRole role)
{
    AskData ask{.ticket = {}, .role = role};
    std::memcpy(ask.ticket, &ticket, sizeof(ticket));
    return SendFrame(session, FrameType::Ask, reinterpret_cast<const uint8_t*>(&ask), sizeof(ask));
}

bool ReceiveAsk(Session& session, uint64_t& ticket, AskRole& role)
{
    Frame frame;
    AskData ask;
    if (!ReceiveFrame(session, frame, sizeof(ask)) || frame.type != FrameType::Ask || frame.data.size() != sizeof(ask))
        return false;
    std::memcpy(&ask, frame.data.data(), sizeof(ask));
    std::memcpy(&ticket, ask.ticket, sizeof(ticket));
    role = ask.role;
    return role == AskRole::Wants || role == AskRole::Has;
}

void RefuseToGive(Session& session, CopyProblem problem)
{
    // Until the other side has read it and ends the connection.
    Frame frame;
    if (SendFail(session, problem)) ReceiveFrame(session, frame, 0);
}

bool AskForPatience(Session& session) { return SendFrame(session, FrameType::Wait); }

void Give(Session& session, const Given& given, const std::function<void()>& onBlock)
{
    const std::vector<uint8_t> list = ListToBytes(given.list);
    if (!SendFrame(session, FrameType::List, list.data(), list.size())) return;
    Frame frame;
    do
        if (!ReceiveFrame(session, frame, MaxWantSize)) return;
    while (frame.type == FrameType::Wait);
    const std::vector<FileEntry>& entries = given.list.entries;
    if (frame.type != FrameType::Want || frame.data.size() != (entries.size() + 7) / 8) return;

    const std::vector<uint8_t> wanted = std::move(frame.data);
    std::vector<uint8_t> block(BlockSize); // One for all files.
    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (!IsSet(wanted, i) || entries[i].folder) continue;
        if (given.list.info.kind == CopyKind::Text ? !GiveText(session, given.text, onBlock)
                                                   : !GiveFile(session, entries[i], given.places[i], block, onBlock))
            break;
    }
    // The other side ends the connection when it has everything.
    ReceiveFrame(session, frame, 0);
}

Fetch::Fetch(uint64_t ticket, const CopyInfo& info, fs::path folder, std::shared_ptr<Fetch> old, std::function<void()> onNews,
             bool everything, bool names)
    : m_ticket(ticket), m_isText(info.kind == CopyKind::Text), m_hasNames(names), m_folder(std::move(folder)),
      m_onNews(std::move(onNews)), m_info(info), m_old(LastWithFiles(old))
{
    if (everything) m_begun = m_madeAt;
}

Fetch::~Fetch() { DeleteFiles(); }

void Fetch::DeleteFiles()
{
    std::error_code error;
    if (!m_folder.empty()) fs::remove_all(m_folder, error);
}

void Fetch::Abandon()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_abandoned = true;
    }
    Cancel();
}

// After a broken connection the files that were complete are still good. After Cancel there are none, but the one before it may
// have some.
std::shared_ptr<Fetch> Fetch::LastWithFiles(const std::shared_ptr<Fetch>& fetch)
{
    if (!fetch) return nullptr;
    const std::scoped_lock lock(fetch->m_mutex);
    const bool over = fetch->m_state == State_::Done || fetch->m_state == State_::Failed;
    const bool deleted = fetch->m_problem == CopyProblem::Cancelled || fetch->m_problem == CopyProblem::NoSpace;
    return over && !fetch->m_entries.empty() && !deleted ? fetch : fetch->m_old;
}

// What the thread with the connection does.

void Fetch::Receive(Session& session, const std::function<bool()>& myTurn)
{
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Connecting) return;
        m_socket = session.socket;
    }
    PrepareForInput(session.socket, IsText() ? TextSilenceMs : SilenceMs);
    std::vector<uint8_t> wanted;
    bool fine = TakeList(session, wanted);
    auto heard = Clock::now();
    // Text does not wait for files.
    while (fine && (!Begun() || (!IsText() && !myTurn())))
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
    if (fine && std::ranges::any_of(wanted, [](uint8_t bits) { return bits != 0; }))
    {
        fine = SendFrame(session, FrameType::Want, wanted.data(), wanted.size());
        for (size_t i = 0; fine && i < m_entries.size(); ++i)
        {
            bool there = false;
            {
                const std::scoped_lock lock(m_mutex);
                there = m_there[i];
                m_current = i;
                m_currentBytes = 0;
            }
            fine = there || TakeFile(session, i);
        }
    }
    if (fine) Finish();
    // These do nothing if it is known already what was wrong.
    else if (!Listed()) DoWithout(CopyProblem::Lost);
    else Fail(CopyProblem::Lost);
    {
        const std::scoped_lock lock(m_mutex);
        m_socket = NoSocket;
    }
    TidyUp();
}

// What is not complete, or not wanted any more.
void Fetch::TidyUp()
{
    size_t half = 0;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Failed || IsText() || m_abandoned) return;
        half = m_problem == CopyProblem::Cancelled || m_problem == CopyProblem::NoSpace ? SIZE_MAX : m_current;
        if (half < m_there.size() && m_there[half]) return;
    }
    std::error_code error;
    if (half == SIZE_MAX) DeleteFiles();
    else if (half < m_entries.size()) fs::remove(PathOf(half), error);
}

// The other side gives up when it hears nothing. False if it has gone.
bool Fetch::KeepWaiting(Session& session, Clock::time_point& heard) const
{
    const auto now = Clock::now();
    if (now - heard <= PatienceInterval) return true;
    heard = now;
    m_onNews();
    return SendFrame(session, FrameType::Wait);
}

bool Fetch::TakeList(Session& session, std::vector<uint8_t>& wanted)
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
        // What has come once is still here.
        if (const CopyProblem problem = ToProblem(frame); problem == CopyProblem::Gone) DoWithout(problem);
        else Fail(problem);
        return false;
    }
    CopyList list;
    std::vector<bool> takes;
    ListProblem problem = ListProblem::Refused;
    // What was offered as files must not turn out to be text, and the other way round: the system was told already.
    if (frame.type == FrameType::List && ListFromBytes(frame.data, list) && (list.info.kind == CopyKind::Text) == IsText())
        problem = CheckList(list, OwnNameRules, takes);
    if (problem != ListProblem::None)
    {
        Fail(problem == ListProblem::TooLarge ? CopyProblem::TooLarge : CopyProblem::Refused);
        return false;
    }
    auto heard = Clock::now();
    return MakePlaces(list, takes, wanted, [&] { return KeepWaiting(session, heard); });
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
        if (there) continue;
        wanted[i / 8] = static_cast<uint8_t>(wanted[i / 8] | 1 << (i % 8));
        total += entry.size;
    }

    if (!IsText())
    {
        const fs::space_info space = fs::space(m_folder, error);
        if (!error && space.available < total)
        {
            Fail(CopyProblem::NoSpace);
            return false;
        }
        if (entries.empty())
        {
            Fail(leftOut ? CopyProblem::Nothing : CopyProblem::Gone);
            return false;
        }
    }
    {
        const std::scoped_lock lock(m_mutex);
        if (m_state != State_::Connecting) return false;
        m_entries = std::move(entries);
        m_topOf = std::move(topOf);
        m_byPath = std::move(byPath);
        m_there = std::move(have);
        m_total = total;
        m_from = list.from;
        m_info = {list.info.kind, tops};
        m_lost.assign(m_entries.size(), false);
        m_leftOut = leftOut;
        m_state = State_::Listed;
    }
    TellWaiting();
    return true;
}

// The same file came with an earlier paste.
bool Fetch::TakeOver(const FileEntry& entry, const fs::path& place) const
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
        fs::create_hard_link(own, place, error);
        if (!error) return true;
    }
    return false;
}

void Fetch::FinishFile(const FileEntry& entry, const fs::path& place)
{
    // Without these the file is still good.
    std::error_code error;
    if (entry.program) fs::permissions(place, fs::perms::owner_exec, fs::perm_options::add, error);
    fs::last_write_time(place, FromSeconds(entry.changed), error);
}

bool Fetch::TakeFile(Session& session, size_t index)
{
    const FileEntry& entry = m_entries[index];
    const fs::path place = IsText() ? fs::path() : PathOf(index);
    std::ofstream out;
    if (!IsText()) out.open(place, std::ios::binary);
    std::string text;
    Hash hash;
    uint64_t size = 0;
    Frame frame;
    for (;;)
    {
        if (!ReceiveFrame(session, frame, BlockSize) || (IsText() && Clock::now() - m_madeAt > TextTimeout)) return false;
        switch (frame.type)
        {
        case FrameType::Wait: continue;
        case FrameType::Block:
            size += frame.data.size();
            if (frame.data.empty() || size > entry.size)
            {
                Fail(CopyProblem::Refused);
                return false;
            }
            hash.Add(frame.data.data(), frame.data.size());
            if (IsText()) text.append(frame.data.begin(), frame.data.end());
            // Whoever waits for these bytes reads them from the disk.
            else if (!out.write(reinterpret_cast<const char*>(frame.data.data()), static_cast<std::streamsize>(frame.data.size()))
                     || !out.flush())
            {
                std::error_code error;
                const fs::space_info space = fs::space(m_folder, error);
                Fail(!error && space.available < BlockSize ? CopyProblem::NoSpace : CopyProblem::Disk);
                return false;
            }
            Advance(frame.data.size());
            continue;
        case FrameType::End:
            if (const Key256 end = hash.Finish(); size != entry.size || !std::ranges::equal(frame.data, end))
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
        {
            out.close();
            std::error_code error;
            fs::remove(place, error);
            break;
        }
        case FrameType::Fail: Fail(ToProblem(frame)); return false;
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
    TellWaiting();
    return true;
}

void Fetch::Advance(uint64_t bytes)
{
    bool news = false;
    {
        const std::scoped_lock lock(m_mutex);
        m_bytes += bytes;
        m_currentBytes += bytes;
        const auto now = Clock::now();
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
        m_state = State_::Failed;
        m_problem = problem;
        m_endedAt = Clock::now();
        // Wakes the thread with the connection.
        if (m_socket != NoSocket) Shutdown(m_socket);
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
    if (old && !IsText())
    {
        const CopyList list{.info = old->m_info, .from = old->From(), .leftOut = 0, .entries = old->m_entries};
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
    if (entry >= m_entries.size() || m_problem == CopyProblem::Cancelled) return Arrival::Never;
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

bool Fetch::WaitForAll()
{
    Begin();
    std::unique_lock lock(m_mutex);
    m_changed.wait(lock, [&] { return m_state == State_::Done || m_state == State_::Failed; });
    return m_state == State_::Done;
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
    return state;
}

std::string Fetch::From() const
{
    const std::scoped_lock lock(m_mutex);
    return m_from;
}

Fetch::Clock::time_point Fetch::EndedAt() const
{
    const std::scoped_lock lock(m_mutex);
    return m_endedAt;
}

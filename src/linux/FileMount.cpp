#define FUSE_USE_VERSION 317
#include "FileMount.h"

#include <fuse_lowlevel.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <utility>

namespace fs = std::filesystem;

namespace
{
using namespace std::chrono_literals;

constexpr size_t Root = 1, FirstEntry = 2;
constexpr uint64_t Beginning = 16 * 1024;
// Nothing in the folder changes while it is there.
constexpr double Forever = 86'400;
// KIO looks only between two reads whether the user has pressed Cancel.
constexpr auto KioPatience = 1s;

// libfuse tells fusermount3 through the environment of this whole program where to answer. Two at the same time would take each
// other's answer, and one of them would wait forever.
std::mutex& MountMutex()
{
    static std::mutex mutex;
    return mutex;
}

// Whether the thread that reads belongs to KDE. Others cannot go on after a read that was interrupted: rsync fails then.
bool IsKio(pid_t thread)
{
    std::ifstream in("/proc/" + std::to_string(thread) + "/comm");
    std::string name;
    std::getline(in, name);
    return name.starts_with("KIO::Worker");
}

// Whether a signal waits for this thread that shall end its program. Any other one, SIGCHLD for example, would also interrupt the
// read, but not on a disk, and so many programs take that for an error.
bool ShallEnd(pid_t thread)
{
    std::ifstream in("/proc/" + std::to_string(thread) + "/status");
    uint64_t waiting = 0, blocked = 0;
    for (std::string line; std::getline(in, line);)
    {
        const auto signals = [&] { return std::strtoull(line.c_str() + line.find(':') + 1, nullptr, 16); };
        if (line.starts_with("SigPnd:") || line.starts_with("ShdPnd:")) waiting |= signals();
        else if (line.starts_with("SigBlk:")) blocked = signals();
    }
    // The system makes SIGKILL of everything that ends a program at once. The others may have a handler.
    return std::ranges::any_of(std::initializer_list<int>{SIGKILL, SIGINT, SIGTERM, SIGHUP, SIGQUIT},
                               [&](int signal) { return (waiting & ~blocked) >> (signal - 1) & 1; });
}

// The mask of files belongs to the whole process and cannot be read without changing it.
mode_t Mask()
{
    static const mode_t mask = []
    {
        std::ifstream in("/proc/self/status");
        for (std::string line; std::getline(in, line);)
            if (line.starts_with("Umask:")) return static_cast<mode_t>(std::strtoul(line.c_str() + 6, nullptr, 8));
        return mode_t{S_IRWXG | S_IRWXO};
    }();
    return mask;
}

// Not system(): a path is no command.
void Unmount(const fs::path& place)
{
    const pid_t child = fork();
    if (child == 0)
    {
        execlp("fusermount3", "fusermount3", "-u", "-z", "-q", "--", place.c_str(), nullptr);
        _exit(127);
    }
    int status = 0;
    if (child > 0) waitpid(child, &status, 0);
}
}

// What the kernel asks. Everything comes on the thread of Loop.
struct FileMount::Ops
{
    static FileMount& Self(fuse_req_t request) { return *static_cast<FileMount*>(fuse_req_userdata(request)); }

    static struct stat Stat(const Node& node, fuse_ino_t inode)
    {
        struct stat s{};
        s.st_ino = inode;
        // KIO gives the copy exactly these rights.
        const mode_t rights = (node.entry.folder || node.entry.program ? 0777 : 0666) & ~Mask();
        s.st_mode = (node.entry.folder ? S_IFDIR : S_IFREG) | rights;
        s.st_nlink = node.entry.folder ? 2 : 1;
        s.st_uid = getuid();
        s.st_gid = getgid();
        s.st_size = static_cast<off_t>(node.entry.size);
        s.st_blocks = static_cast<blkcnt_t>((node.entry.size + 511) / 512);
        s.st_blksize = 128 * 1024;
        s.st_mtim.tv_sec = s.st_atim.tv_sec = s.st_ctim.tv_sec = static_cast<time_t>(node.entry.changed);
        return s;
    }

    static void Init(void* /*self*/, fuse_conn_info* connection)
    {
        // Otherwise a program that maps a file into memory gets an error, because of direct_io below.
        if (connection->capable_ext & FUSE_CAP_DIRECT_IO_ALLOW_MMAP)
            fuse_set_feature_flag(connection, FUSE_CAP_DIRECT_IO_ALLOW_MMAP);
    }

    static fuse_entry_param Entry(const Node& node, fuse_ino_t inode)
    {
        fuse_entry_param e{};
        e.ino = inode;
        e.attr = Stat(node, inode);
        e.attr_timeout = e.entry_timeout = Forever;
        return e;
    }

    static void Lookup(fuse_req_t request, fuse_ino_t parent, const char* name)
    {
        FileMount& self = Self(request);
        {
            const std::scoped_lock lock(self.m_mutex);
            self.m_usedAt = Clock::now();
        }
        const auto& children = self.m_nodes[parent].children;
        const auto child = children.find(name);
        if (child == children.end())
        {
            fuse_reply_err(request, ENOENT);
            return;
        }
        const fuse_entry_param e = Entry(self.m_nodes[child->second], child->second);
        fuse_reply_entry(request, &e);
    }

    static void GetAttributes(fuse_req_t request, fuse_ino_t inode, fuse_file_info* /*info*/)
    {
        const struct stat s = Stat(Self(request).m_nodes[inode], inode);
        fuse_reply_attr(request, &s, Forever);
    }

    // With everything about the files, so that nobody has to ask for each.
    static void ReadFolder(fuse_req_t request, fuse_ino_t inode, size_t size, off_t offset, fuse_file_info* /*info*/)
    {
        const FileMount& self = Self(request);
        const std::vector<size_t>& order = self.m_nodes[inode].order;
        std::vector<char> buffer(size);
        size_t used = 0;
        for (auto at = static_cast<size_t>(offset); at < order.size(); ++at)
        {
            const Node& child = self.m_nodes[order[at]];
            const std::string name = child.entry.path.substr(child.entry.path.rfind('/') + 1);
            const fuse_entry_param e = Entry(child, order[at]);
            const size_t need =
                fuse_add_direntry_plus(request, buffer.data() + used, size - used, name.c_str(), &e, static_cast<off_t>(at + 1));
            if (need > size - used) break;
            used += need;
        }
        fuse_reply_buf(request, buffer.data(), used);
    }

    static void Open(fuse_req_t request, fuse_ino_t inode, fuse_file_info* info)
    {
        FileMount& self = Self(request);
        if ((info->flags & O_ACCMODE) != O_RDONLY)
        {
            fuse_reply_err(request, EROFS);
            return;
        }
        {
            const std::scoped_lock lock(self.m_mutex);
            ++self.m_nodes[inode].opened;
            self.m_nodes[inode].readTo = 0;
            if (!self.m_opened++) self.m_hold = std::make_unique<Fetch::Hold>(self.m_fetch);
        }
        self.TryAgain();
        // Past the cache of the kernel: otherwise nobody hears that a program has given up while the network stands still.
        info->direct_io = 1;
        info->noflush = 1;
        fuse_reply_open(request, info);
    }

    static void Release(fuse_req_t request, fuse_ino_t inode, fuse_file_info* /*info*/)
    {
        FileMount& self = Self(request);
        {
            const std::scoped_lock lock(self.m_mutex);
            Node& node = self.m_nodes[inode];
            if (!--self.m_opened) self.m_hold.reset();
            // KDE also reads the beginning to find out what it is, for example while it asks whether to replace a file.
            self.m_early = node.readTo < node.entry.size && node.readTo > Beginning;
            self.m_closedAt = Clock::now();
            if (--node.opened == 0 && node.file >= 0) close(std::exchange(node.file, -1));
        }
        fuse_reply_err(request, 0);
    }

    static void Interrupted(fuse_req_t request, void* /*data*/)
    {
        FileMount& self = Self(request);
        const std::scoped_lock lock(self.m_mutex);
        // Tick does the rest. The kernel tells it only once, also if a worse signal comes later.
        for (Read& read : self.m_waiting)
            if (read.request == request) read.interrupted = true;
    }

    static void ReadFile(fuse_req_t request, fuse_ino_t inode, size_t size, off_t offset, fuse_file_info* info)
    {
        FileMount& self = Self(request);
        const uint64_t whole = self.m_nodes[inode].entry.size;
        const auto from = static_cast<uint64_t>(offset);
        if (from >= whole)
        {
            fuse_reply_buf(request, nullptr, 0);
            return;
        }
        const pid_t thread = fuse_req_ctx(request)->pid;
        Read read{
            .request = request,
            .node = inode,
            .offset = from,
            .size = static_cast<size_t>(std::min<uint64_t>(size, whole - from)),
            .since = Clock::now(),
            .thread = thread,
            // Only if the program reads by itself. If the kernel copies through its memory, to another file system like this one, it
            // takes an interruption for an error.
            .isKio = info->lock_owner != 0 && IsKio(thread)};
        // Before it waits: afterwards somebody else may have answered it already.
        fuse_req_interrupt_func(request, Interrupted, nullptr);
        {
            const std::scoped_lock lock(self.m_mutex);
            self.m_nodes[inode].readTo = std::max(self.m_nodes[inode].readTo, from + read.size);
            // Now somebody wants the content.
            self.m_fetch->Begin();
            read.interrupted = fuse_req_interrupted(request);
            self.m_waiting.push_back(read);
        }
        self.AnswerReady();
    }
};

FileMount::FileMount(fs::path place, std::shared_ptr<Fetch> fetch, SystemClipboard::GetCopy get, std::function<void()> onOutdated,
                     MountTimes times)
    : m_place(std::move(place)), m_get(std::move(get)), m_times(times), m_fetch(std::move(fetch)), m_closedAt(Clock::now()),
      m_usedAt(Clock::now()), m_onOutdated(std::move(onOutdated))
{
    const std::vector<FileEntry>& entries = m_fetch->Entries();
    m_nodes.resize(entries.size() + FirstEntry);
    m_nodes[Root].entry.folder = true;
    m_nodes[Root].entry.changed = time(nullptr);
    std::map<std::string, size_t> folders{{"", Root}};
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const std::string& path = entries[i].path;
        const size_t slash = path.rfind('/');
        const size_t parent = folders.at(slash == std::string::npos ? "" : path.substr(0, slash));
        const size_t inode = i + FirstEntry;
        m_nodes[parent].children[path.substr(slash + 1)] = inode;
        m_nodes[parent].order.push_back(inode);
        if (entries[i].folder) folders[path] = inode;
        m_nodes[inode].entry = entries[i];
    }
}

std::shared_ptr<FileMount> FileMount::Make(const fs::path& place, std::shared_ptr<Fetch> fetch, SystemClipboard::GetCopy get,
                                           std::function<void()> onOutdated, MountTimes times)
{
    const std::shared_ptr<FileMount> mount(new FileMount(place, std::move(fetch), std::move(get), std::move(onOutdated), times));
    return mount->Mount() ? mount : nullptr;
}

bool FileMount::Mount()
{
    std::error_code error;
    fs::create_directories(m_place, error);
    if (error) return false;
    static constexpr fuse_lowlevel_ops Operations = []
    {
        fuse_lowlevel_ops o{};
        o.init = Ops::Init;
        o.lookup = Ops::Lookup;
        o.getattr = Ops::GetAttributes;
        o.open = Ops::Open;
        o.read = Ops::ReadFile;
        o.release = Ops::Release;
        o.readdirplus = Ops::ReadFolder;
        return o;
    }();
    // Not auto_unmount: with it every mount leaves a fusermount3 behind that runs until the end of InputHop. After a crash CleanUp
    // does it at the next start.
    const char* arguments[] = {"inputhop", "-o", "ro,nosuid,nodev,noexec,default_permissions,fsname=InputHop,subtype=inputhop"};
    fuse_args args = FUSE_ARGS_INIT(static_cast<int>(std::size(arguments)), const_cast<char**>(arguments));
    m_session = fuse_session_new(&args, &Operations, sizeof(Operations), this);
    fuse_opt_free_args(&args);
    if (!m_session) return false;
    bool mounted = false;
    {
        const std::scoped_lock lock(MountMutex());
        mounted = fuse_session_mount(m_session, m_place.c_str()) == 0;
    }
    if (!mounted)
    {
        fuse_session_destroy(std::exchange(m_session, nullptr));
        fs::remove(m_place, error);
        return false;
    }
    m_wake = eventfd(0, EFD_CLOEXEC);
    m_loop = std::thread([this] { Loop(); });
    m_follow = std::thread([this] { Follow(); });
    return true;
}

void FileMount::End()
{
    const std::scoped_lock lock(m_mutex);
    m_stop = true;
}

FileMount::~FileMount()
{
    if (!m_session) return;
    End();
    // First the one that answers requests: afterwards there is no session any more.
    m_follow.join();
    const uint64_t one = 1;
    [[maybe_unused]] const ssize_t written = write(m_wake, &one, sizeof(one));
    m_loop.join();
    close(m_wake);
    for (const Node& node : m_nodes)
        if (node.file >= 0) close(node.file);
    std::error_code error;
    fs::remove(m_place, error);
}

// Instead of fuse_session_loop, which nobody can wake up.
void FileMount::Loop()
{
    fuse_buf buffer{};
    pollfd both[] = {{.fd = fuse_session_fd(m_session), .events = POLLIN, .revents = 0},
                     {.fd = m_wake, .events = POLLIN, .revents = 0}};
    while (!fuse_session_exited(m_session))
    {
        if (poll(both, std::size(both), -1) < 0 && errno == EINTR) continue;
        if (both[1].revents) break;
        const int size = fuse_session_receive_buf(m_session, &buffer);
        if (size == -EINTR) continue;
        if (size <= 0) break; // Somebody else has unmounted it.
        fuse_session_process_buf(m_session, &buffer);
    }
    std::free(buffer.mem);
    std::vector<Read> left;
    {
        const std::scoped_lock lock(m_mutex);
        left.swap(m_waiting);
    }
    for (const Read& read : left) fuse_reply_err(read.request, EIO);
    {
        // Works also while programs still have files open. Starts a program too, with the same environment.
        const std::scoped_lock lock(MountMutex());
        fuse_session_unmount(m_session);
    }
    fuse_session_destroy(m_session);
}

// Answers the programs as the bytes come.
void FileMount::Follow()
{
    uint64_t seen = 0;
    for (;;)
    {
        std::shared_ptr<Fetch> fetch;
        {
            const std::scoped_lock lock(m_mutex);
            if (m_stop) return;
            fetch = m_fetch;
        }
        seen = fetch->WaitForChange(seen, m_times.tick);
        AnswerReady();
        Tick();
    }
}

void FileMount::AnswerReady()
{
    for (;;)
    {
        fuse_req* request = nullptr;
        std::vector<char> bytes;
        bool there = false;
        {
            const std::scoped_lock lock(m_mutex);
            Arrival arrival = Arrival::NotYet;
            const auto ready =
                std::ranges::find_if(m_waiting, [&](const Read& read) { return (arrival = Look(read)) != Arrival::NotYet; });
            if (ready == m_waiting.end()) return;
            // Still under the lock: TryAgain takes another transfer, and then these bytes are not there any more.
            there = arrival == Arrival::Yes && Take(*ready, bytes);
            request = ready->request;
            m_waiting.erase(ready);
        }
        // Always the whole size or an error. With less the kernel would think that the file ends there, and some programs then
        // report a good copy of a part of it.
        if (there) fuse_reply_buf(request, bytes.data(), bytes.size());
        else fuse_reply_err(request, EIO);
    }
}

// Needs m_mutex.
Arrival FileMount::Look(const Read& read)
{
    const size_t entry = read.node - FirstEntry;
    // After another attempt its list may be another one. Then the sizes that were told are wrong.
    if (m_fetch->Listed()
        && (m_fetch->Entries().size() + FirstEntry != m_nodes.size() || m_fetch->Entries()[entry] != m_nodes[read.node].entry))
    {
        m_outdated = true;
        return Arrival::Never;
    }
    return m_fetch->Look(entry, read.offset + read.size);
}

// Needs m_mutex. False if the bytes cannot be read.
bool FileMount::Take(const Read& read, std::vector<char>& bytes)
{
    // It stays open: nobody closes a file with a read that waits.
    int& file = m_nodes[read.node].file;
    if (file < 0) file = open(m_fetch->PathOf(read.node - FirstEntry).c_str(), O_RDONLY | O_CLOEXEC);
    bytes.resize(read.size);
    for (size_t got = 0; got < read.size;)
    {
        const ssize_t n = pread(file, bytes.data() + got, read.size - got, static_cast<off_t>(read.offset + got));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

// Somebody opens a file again after a failure or Cancel: that is another paste, or Retry in the window of Dolphin. Or the next file
// after a long question. Or what had come was deleted since then. Only while a file is open.
void FileMount::TryAgain()
{
    const std::scoped_lock lock(m_mutex);
    if (!m_fetch->Failed() && !m_fetch->IsDropped()) return;
    std::shared_ptr<Fetch> next = m_get(false);
    // For one paste several files may be opened after the failure.
    if (next->Failed()) return;
    m_fetch = std::move(next);
    m_hold = std::make_unique<Fetch::Hold>(m_fetch);
    for (Node& node : m_nodes)
        if (node.file >= 0) close(std::exchange(node.file, -1));
}

void FileMount::Tick()
{
    std::vector<Read> old;
    std::shared_ptr<Fetch> unwanted;
    bool outdated = false, early = false;
    {
        const std::scoped_lock lock(m_mutex);
        const auto now = Clock::now();
        std::erase_if(m_waiting,
                      [&](const Read& read)
                      {
                          if (!(read.isKio && now - read.since >= KioPatience) && !(read.interrupted && ShallEnd(read.thread)))
                              return false;
                          old.push_back(read);
                          return true;
                      });
        early = m_early;
        const auto patience = early ? m_times.afterCancel : m_times.afterAll;
        if (!m_opened && m_fetch->Begun() && !m_fetch->Ended() && now - m_closedAt > patience) unwanted = m_fetch;
        outdated = m_outdated
                || (m_fetch->Failed() && m_fetch->Problem() == CopyProblem::Changed
                    && now - m_fetch->EndedAt() > m_times.afterFailure);
    }
    for (const Read& read : old) fuse_reply_err(read.request, EINTR);
    if (unwanted && early) unwanted->Cancel();
    // Or Dolphin is still asking. When it opens the next file, TryAgain goes on with what is there.
    else if (unwanted) unwanted->StopForNow();
    if (outdated && m_onOutdated) std::exchange(m_onOutdated, nullptr)();
}

std::vector<fs::path> FileMount::Tops() const
{
    std::vector<fs::path> out;
    for (const size_t inode : m_nodes[Root].order) out.push_back(m_place / m_nodes[inode].entry.path);
    return out;
}

bool FileMount::InUse() const
{
    const std::scoped_lock lock(m_mutex);
    return m_opened || Clock::now() - std::max(m_closedAt, m_usedAt) < m_times.afterAll
        || (m_fetch->Begun() && !m_fetch->Ended());
}

void FileMount::CleanUp(const fs::path& folder)
{
    std::error_code error;
    for (fs::directory_iterator it(folder, error); !error && it != fs::directory_iterator(); it.increment(error))
    {
        struct statfs s{};
        // Nobody answers there any more. One that is alive belongs to an InputHop that still runs. Not stat: that may still work,
        // from the memory of the kernel.
        if (statfs(it->path().c_str(), &s) != 0 && (errno == ENOTCONN || errno == ECONNABORTED)) Unmount(it->path());
        // Only if it is empty.
        fs::remove(it->path(), error);
        error.clear();
    }
}

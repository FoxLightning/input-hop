#define FUSE_USE_VERSION 317
#include "FileMount.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <fcntl.h>
#include <fuse_lowlevel.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "GivenCopy.h"

// Reads the files of a promise as other programs do, while a real transfer brings them.
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using testing::ElementsAre;
using testing::IsEmpty;
using testing::UnorderedElementsAre;

constexpr uint64_t Everything = UINT64_MAX;
// The names and sizes of a few files and one block come through, and a part of the second one.
constexpr uint64_t OneBlock = 300'000, BlockSize = 256 * 1024;

// Every part of it is different.
std::string Content(size_t size)
{
    std::string out(size, '\0');
    for (size_t i = 0; i < size; ++i) out[i] = static_cast<char>(i ^ i >> 8 ^ i >> 16);
    return out;
}

// Between the two computers. Lets only so many bytes through to the one that gets the copy.
class Wire
{
public:
    Wire(Socket giver, Socket getter, uint64_t most)
        : m_left(most), m_giver(giver), m_getter(getter), m_there([this] { Pass(m_giver, m_getter, &m_left); }),
          m_back([this] { Pass(m_getter, m_giver, nullptr); })
    {
    }
    ~Wire()
    {
        Break();
        m_there.join();
        m_back.join();
        Close(m_giver);
        Close(m_getter);
    }
    Wire(const Wire&) = delete;
    Wire& operator=(const Wire&) = delete;

    void LetThrough() { m_left = Everything; }
    void Break()
    {
        m_over = true;
        Shutdown(m_giver);
        Shutdown(m_getter);
    }

private:
    void Pass(Socket from, Socket to, std::atomic<uint64_t>* left) const
    {
        std::vector<char> block(16 * 1024);
        while (const size_t size = ReceiveSome(from, block.data(), block.size()))
        {
            while (left && *left < size && !m_over) std::this_thread::sleep_for(1ms);
            if (left && *left != Everything) *left -= size;
            if (m_over || !SendAll(to, block.data(), size)) break;
        }
        Shutdown(from);
        Shutdown(to);
    }

    std::atomic<uint64_t> m_left;
    std::atomic<bool> m_over{false};
    const Socket m_giver, m_getter;
    std::thread m_there, m_back;
};

// What a program sees: what read has returned, or the error as a negative number.
ssize_t ReadAt(int file, std::string& out, size_t size, uint64_t offset)
{
    out.assign(size, '\0');
    const ssize_t n = pread(file, out.data(), size, static_cast<off_t>(offset));
    const int error = errno;
    out.resize(n > 0 ? static_cast<size_t>(n) : 0);
    return n < 0 ? -error : n;
}

// A program that has opened one file.
class Reader
{
public:
    explicit Reader(const fs::path& path) : m_file(open(path.c_str(), O_RDONLY | O_CLOEXEC)) { EXPECT_GE(m_file, 0) << path; }
    ~Reader() { close(m_file); }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    std::string got; // By the last Read.
    ssize_t Read(size_t size, uint64_t offset) { return ReadAt(m_file, got, size, offset); }
    std::future<ssize_t> ReadLater(size_t size, uint64_t offset)
    {
        return std::async(std::launch::async, [=, this] { return Read(size, offset); });
    }

private:
    const int m_file;
};

bool IsWaiting(const std::future<ssize_t>& read) { return read.wait_for(100ms) == std::future_status::timeout; }

bool WaitFor(const std::function<bool()>& ready)
{
    for (int i = 0; i < 1000 && !ready(); ++i) std::this_thread::sleep_for(5ms);
    return ready();
}

// Of this process.
size_t OpenFiles()
{
    return static_cast<size_t>(std::distance(fs::directory_iterator("/proc/self/fd"), fs::directory_iterator()));
}
std::vector<std::string> Children()
{
    std::vector<std::string> names;
    std::ifstream all("/proc/self/task/" + std::to_string(getpid()) + "/children");
    for (std::string pid; all >> pid;)
    {
        std::ifstream in("/proc/" + pid + "/comm");
        std::string name;
        std::getline(in, name);
        names.push_back(name);
    }
    return names;
}

// A file system without FileMount, to see what this system allows. Null: it does not.
fuse_session* MountSomething(const fs::path& place)
{
    fs::create_directories(place);
    const char* name = "test";
    fuse_args args = FUSE_ARGS_INIT(1, const_cast<char**>(&name));
    constexpr fuse_lowlevel_ops Nothing{};
    fuse_session* const session = fuse_session_new(&args, &Nothing, sizeof(Nothing), nullptr);
    fuse_opt_free_args(&args);
    if (session && fuse_session_mount(session, place.c_str()) == 0) return session;
    if (session) fuse_session_destroy(session);
    return nullptr;
}

class LinuxFileMountTest : public LoopbackTest
{
protected:
    void SetUp() override
    {
        if (access("/dev/fuse", R_OK | W_OK) != 0) GTEST_SKIP() << "no /dev/fuse, as in a container";
        static const bool canMount = [this]
        {
            fuse_session* const session = MountSomething(root / "probe");
            if (!session) return false;
            fuse_session_unmount(session);
            fuse_session_destroy(session);
            return true;
        }();
        if (!canMount) GTEST_SKIP() << "this system does not let the tests mount anything";
        fs::create_directories(source);
    }
    void TearDown() override
    {
        mount.reset();
        for (const auto& wire : wires) wire->Break();
        copies.clear();
        wires.clear();
        std::error_code error;
        fs::remove_all(root, error);
    }

    fs::path Write(const std::string& name, const std::string& content) const
    {
        fs::create_directories((source / name).parent_path());
        std::ofstream(source / name, std::ios::binary) << content;
        return source / name;
    }
    // Every time another transfer, which goes on with what the one before has. Only most bytes of it come through.
    SystemClipboard::GetCopy Getter(const std::vector<fs::path>& copied)
    {
        return [this, copied](bool everything)
        {
            const std::scoped_lock lock(m_mutex);
            asked.push_back(everything);
            Socket a = NoSocket, b = NoSocket, c = NoSocket, d = NoSocket;
            MakePair(a, b);
            MakePair(c, d);
            wires.push_back(std::make_unique<Wire>(b, c, most));
            const fs::path folder = root / "fetched" / (std::to_string(getpid()) + "-" + std::to_string(copies.size()));
            const std::shared_ptr<Fetch> old = copies.empty() ? nullptr : copies.back()->fetch;
            copies.push_back(
                std::make_unique<GivenCopy>(GivenCopy::Files(copied), folder, a, d, everything, 0ms, true, true, old));
            return Fetch::Share(copies.back()->fetch);
        };
    }
    // With its list, as LinuxClipboard does it.
    std::shared_ptr<FileMount> MountThem(const SystemClipboard::GetCopy& get, const fs::path& at)
    {
        const std::shared_ptr<Fetch> fetch = get(false);
        EXPECT_TRUE(fetch->WaitForList());
        return FileMount::Make(at, fetch, get, [this] { ++outdated; }, times);
    }
    void Promise(const std::vector<fs::path>& copied)
    {
        mount = MountThem(Getter(copied), place);
        ASSERT_TRUE(mount);
    }
    // The last transfer.
    Fetch& Transfer()
    {
        const std::scoped_lock lock(m_mutex);
        return *copies.back()->fetch;
    }
    void LetThrough()
    {
        const std::scoped_lock lock(m_mutex);
        wires.back()->LetThrough();
    }
    void Break()
    {
        const std::scoped_lock lock(m_mutex);
        wires.back()->Break();
    }
    // For everything, or only for the list.
    std::vector<bool> Asked()
    {
        const std::scoped_lock lock(m_mutex);
        return asked;
    }

    const fs::path root = fs::temp_directory_path() / ("InputHopMount" + std::to_string(getpid()));
    const fs::path source = root / "source", place = root / "mounts" / "1";
    std::atomic<uint64_t> most{Everything};
    MountTimes times{.afterCancel = 100ms, .afterAll = 60s, .tick = 20ms, .afterFailure = 50ms};
    std::atomic<int> outdated{0}; // How often the mount has said it.
    std::shared_ptr<FileMount> mount;
    std::vector<std::unique_ptr<Wire>> wires;
    std::vector<std::unique_ptr<GivenCopy>> copies;

private:
    std::mutex m_mutex; // The mount asks on a thread of its own.
    std::vector<bool> asked;
};

std::vector<std::string> NamesIn(const fs::path& folder)
{
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(folder)) names.push_back(entry.path().filename());
    return names;
}

struct stat StatOf(const fs::path& path)
{
    struct stat s{};
    EXPECT_EQ(stat(path.c_str(), &s), 0) << path;
    return s;
}

TEST_F(LinuxFileMountTest, ShowsWhatWasCopiedWithoutItsContent)
{
    const fs::path folder = source / "Ordner \xC3\xBC";
    Write("Ordner \xC3\xBC/z first.bin", Content(5000));
    Write("Ordner \xC3\xBC/sub/a#%1.txt", "one");
    Write("Ordner \xC3\xBC/sub/empty", "");
    fs::create_directories(folder / "nothing");
    const fs::path program = Write("run.sh", "#!/bin/sh");
    fs::permissions(program, fs::perms::owner_all);
    for (const fs::path& path : {folder / "z first.bin", folder / "sub", program})
        fs::last_write_time(path, FromSeconds(1'600'000'001));
    Promise({program, folder});

    EXPECT_THAT(mount->Tops(), ElementsAre(place / "run.sh", place / "Ordner \xC3\xBC"));
    EXPECT_THAT(NamesIn(place), ElementsAre("run.sh", "Ordner \xC3\xBC")) << "in the order of the list";
    EXPECT_THAT(NamesIn(place / "Ordner \xC3\xBC"), UnorderedElementsAre("z first.bin", "sub", "nothing"));
    EXPECT_THAT(NamesIn(place / "Ordner \xC3\xBC/sub"), UnorderedElementsAre("a#%1.txt", "empty"));
    EXPECT_THAT(NamesIn(place / "Ordner \xC3\xBC/nothing"), IsEmpty());

    const mode_t mask = umask(0);
    umask(mask);
    const struct stat file = StatOf(place / "Ordner \xC3\xBC/z first.bin"), script = StatOf(place / "run.sh"),
                      inside = StatOf(place / "Ordner \xC3\xBC/sub");
    EXPECT_EQ(file.st_size, 5000);
    EXPECT_EQ(file.st_mtime, 1'600'000'001);
    EXPECT_EQ(file.st_uid, getuid());
    EXPECT_EQ(file.st_mode, S_IFREG | (0666 & ~mask));
    EXPECT_EQ(script.st_mode, S_IFREG | (0777 & ~mask));
    EXPECT_EQ(inside.st_mode, S_IFDIR | (0777 & ~mask));
    EXPECT_EQ(inside.st_mtime, 1'600'000'001);
    EXPECT_NE(stat((place / "not there").c_str(), std::make_unique<struct stat>().get()), 0);

    EXPECT_FALSE(Transfer().Begun()) << "somebody has only looked at it";
    EXPECT_THAT(Asked(), ElementsAre(false));
}

TEST_F(LinuxFileMountTest, NobodyCanChangeIt)
{
    Promise({Write("a.txt", "one")});
    EXPECT_LT(open((place / "a.txt").c_str(), O_RDWR | O_CLOEXEC), 0);
    EXPECT_LT(open((place / "new").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666), 0);
    std::error_code error;
    EXPECT_FALSE(fs::remove(place / "a.txt", error));
    EXPECT_EQ(StatOf(place / "a.txt").st_size, 3);
}

TEST_F(LinuxFileMountTest, TheFirstReadBeginsTheTransfer)
{
    const std::string content = Content(1'000'000);
    Promise({Write("a.bin", content), Write("b.txt", "two")});
    Reader a(place / "a.bin");
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(Transfer().Begun()) << "it is only open";
    EXPECT_EQ(a.Read(content.size(), 0), static_cast<ssize_t>(content.size()));
    EXPECT_EQ(a.got, content);
    EXPECT_TRUE(Transfer().Begun());
    EXPECT_EQ(a.Read(100, content.size()), 0) << "the end of the file";
    EXPECT_EQ(Reader(place / "b.txt").Read(100, 0), 3);
    EXPECT_THAT(Asked(), ElementsAre(false)) << "one transfer for all";
}

TEST_F(LinuxFileMountTest, AReadWaitsForItsBytesAndGetsAllOfThem)
{
    const std::string content = Content(600'000);
    most = OneBlock;
    Promise({Write("a.bin", content)});
    Reader a(place / "a.bin"), other(place / "a.bin");
    EXPECT_EQ(a.Read(1000, 200'000), 1000);
    EXPECT_EQ(a.got, content.substr(200'000, 1000));
    // Only its beginning is there.
    std::future<ssize_t> half = a.ReadLater(100'000, BlockSize - 50'000), last = other.ReadLater(100'000, 550'000);
    EXPECT_TRUE(IsWaiting(half));
    EXPECT_TRUE(IsWaiting(last));
    LetThrough();
    EXPECT_EQ(half.get(), 100'000);
    EXPECT_EQ(a.got, content.substr(BlockSize - 50'000, 100'000));
    EXPECT_EQ(last.get(), 50'000);
    EXPECT_EQ(other.got, content.substr(550'000));
}

TEST_F(LinuxFileMountTest, ABrokenTransferIsAnErrorAndTheNextPasteTriesAgain)
{
    const std::string content = Content(600'000);
    most = OneBlock;
    Promise({Write("a.txt", "one"), Write("b.bin", content), Write("c.txt", "three")});
    {
        Reader b(place / "b.bin");
        EXPECT_EQ(b.Read(1000, 0), 1000);
        std::future<ssize_t> rest = b.ReadLater(content.size(), 0);
        EXPECT_TRUE(IsWaiting(rest));
        most = Everything;
        Break();
        const ssize_t got = rest.get();
        // The kernel asks in several pieces. What has come is right, and the next read fails.
        EXPECT_TRUE(got == -EIO || (got > 0 && got <= static_cast<ssize_t>(BlockSize))) << got;
        EXPECT_EQ(b.Read(1000, 400'000), -EIO);
        EXPECT_THAT(Asked(), ElementsAre(false)) << "nobody has opened a file since then";
    }
    Reader c(place / "c.txt"), b(place / "b.bin");
    EXPECT_EQ(c.Read(100, 0), 5);
    EXPECT_EQ(b.Read(content.size(), 0), static_cast<ssize_t>(content.size()));
    EXPECT_EQ(b.got, content);
    EXPECT_THAT(Asked(), ElementsAre(false, false));
}

// Nobody has used the files for a while. Dolphin does not ask again, it has only the paths.
TEST_F(LinuxFileMountTest, FilesThatWereCleanedComeOnceMore)
{
    Promise({Write("a.txt", "one"), Write("b.txt", "two")});
    {
        Reader a(place / "a.txt");
        EXPECT_EQ(a.Read(100, 0), 3);
        EXPECT_TRUE(Transfer().WaitForAll());
        EXPECT_FALSE(Transfer().Drop(0ms)) << "it is still open";
    }
    // The kernel tells it a moment later. Drop says yes only once, and WaitFor asks once more at the end.
    EXPECT_TRUE(WaitFor([&] { return Transfer().Drop(0ms) || Transfer().IsDropped(); }));
    Transfer().DeleteFiles();
    Reader b(place / "b.txt"), a(place / "a.txt");
    EXPECT_EQ(b.Read(100, 0), 3);
    EXPECT_EQ(b.got, "two");
    EXPECT_EQ(a.Read(100, 0), 3);
    EXPECT_FALSE(Transfer().Drop(0ms));
    EXPECT_THAT(Asked(), ElementsAre(false, false)) << "one transfer for both";
    EXPECT_EQ(outdated, 0);
}

TEST_F(LinuxFileMountTest, AfterCancelThereIsNothingAndItCanBePastedAgain)
{
    const std::string content = Content(600'000);
    most = OneBlock;
    Promise({Write("a.bin", content)});
    {
        Reader a(place / "a.bin");
        EXPECT_EQ(a.Read(1000, 0), 1000);
        std::future<ssize_t> rest = a.ReadLater(1000, 500'000);
        EXPECT_TRUE(IsWaiting(rest));
        Transfer().Cancel();
        EXPECT_EQ(rest.get(), -EIO);
        EXPECT_EQ(a.Read(1000, 0), -EIO) << "what has come is deleted";
    }
    most = Everything;
    Reader a(place / "a.bin");
    EXPECT_EQ(a.Read(content.size(), 0), static_cast<ssize_t>(content.size()));
    EXPECT_EQ(a.got, content);
}

// Dolphin does this when somebody presses Cancel in its window.
TEST_F(LinuxFileMountTest, ClosingAFileBeforeItsEndEndsTheTransfer)
{
    most = OneBlock;
    Promise({Write("a.bin", Content(600'000)), Write("b.bin", Content(600'000))});
    {
        Reader a(place / "a.bin");
        EXPECT_EQ(a.Read(20'000, 0), 20'000);
        std::this_thread::sleep_for(300ms);
        EXPECT_FALSE(Transfer().Ended()) << "it is still open";
    }
    EXPECT_TRUE(WaitFor([&] { return Transfer().Ended(); }));
    EXPECT_EQ(Transfer().Problem(), CopyProblem::Cancelled);
}

// Dolphin does this to find out what a file is, also while it asks whether to replace one.
TEST_F(LinuxFileMountTest, AfterTheBeginningOfAFileTheTransferGoesOn)
{
    most = OneBlock;
    Promise({Write("a.bin", Content(600'000)), Write("b.bin", Content(600'000))});
    EXPECT_EQ(Reader(place / "a.bin").Read(16 * 1024, 0), 16 * 1024);
    std::this_thread::sleep_for(times.afterCancel + 300ms);
    EXPECT_FALSE(Transfer().Ended());
}

// Between two files Dolphin may be asking whether to replace something.
TEST_F(LinuxFileMountTest, AfterAWholeFileTheTransferGoesOn)
{
    most = OneBlock;
    Promise({Write("a.txt", "one"), Write("b.bin", Content(600'000))});
    EXPECT_EQ(Reader(place / "a.txt").Read(100, 0), 3);
    std::this_thread::sleep_for(300ms);
    EXPECT_FALSE(Transfer().Ended());
    EXPECT_TRUE(mount->InUse());
}

TEST_F(LinuxFileMountTest, AfterAWhileNobodyWantsTheRest)
{
    most = OneBlock;
    times.afterAll = 500ms;
    Promise({Write("a.txt", "one"), Write("b.bin", Content(600'000))});
    EXPECT_TRUE(mount->InUse());
    std::this_thread::sleep_for(600ms);
    EXPECT_FALSE(mount->InUse());
    EXPECT_TRUE(fs::exists(place / "a.txt"));
    EXPECT_TRUE(mount->InUse()) << "somebody has looked at it";
    {
        Reader a(place / "a.txt");
        EXPECT_EQ(a.Read(100, 0), 3);
        std::this_thread::sleep_for(600ms);
        EXPECT_TRUE(mount->InUse());
    }
    EXPECT_TRUE(WaitFor([&] { return Transfer().Ended() && !mount->InUse(); }));
    EXPECT_EQ(Transfer().Problem(), CopyProblem::Cancelled);
}

// Dolphin has asked whether to replace the second file, and the answer came much later.
TEST_F(LinuxFileMountTest, AfterALongQuestionOnlyTheRestComes)
{
    const std::string large = Content(600'000);
    most = OneBlock;
    times.afterAll = 200ms;
    Promise({Write("a.txt", "one"), Write("b.bin", large), Write("c.txt", "three")});
    EXPECT_EQ(Reader(place / "a.txt").Read(100, 0), 3);
    Fetch& before = Transfer();
    EXPECT_TRUE(WaitFor([&] { return before.Ended(); }));
    EXPECT_EQ(before.Problem(), CopyProblem::Cancelled);
    EXPECT_TRUE(fs::exists(before.PathOf(0))) << "it is complete";
    EXPECT_TRUE(WaitFor([&] { return !fs::exists(before.PathOf(1)); })) << "only a part of it has come";

    most = Everything;
    Reader b(place / "b.bin");
    EXPECT_EQ(b.Read(large.size(), 0), static_cast<ssize_t>(large.size()));
    EXPECT_EQ(b.got, large);
    EXPECT_EQ(Reader(place / "c.txt").Read(100, 0), 5);
    EXPECT_EQ(fs::hard_link_count(Transfer().PathOf(0)), 2U) << "it is the file of the first transfer";
    EXPECT_THAT(Asked(), ElementsAre(false, false)) << "one more transfer for the rest";
    EXPECT_EQ(outdated, 0);
}

// The sizes were told already, and programs do not ask again.
TEST_F(LinuxFileMountTest, OtherFilesOnTheOtherComputerNeedANewFolder)
{
    const fs::path a = Write("a.txt", "one"), b = Write("b.txt", "two");
    Promise({a, b});
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(outdated, 0);
    Write("a.txt", "one, and more");
    EXPECT_EQ(Reader(place / "a.txt").Read(100, 0), -EIO);
    EXPECT_TRUE(WaitFor([&] { return outdated > 0; }));
    // The others can still be read, and never the beginning of a longer file as if it were the whole one.
    EXPECT_EQ(Reader(place / "b.txt").Read(100, 0), 3);
    EXPECT_EQ(Reader(place / "a.txt").Read(100, 0), -EIO);
    EXPECT_EQ(outdated, 1);
    mount = MountThem(Getter({a, b}), place.parent_path() / "2");
    ASSERT_TRUE(mount);
    EXPECT_EQ(Reader(mount->Tops().front()).Read(100, 0), 13);
}

// Cancel in the window of Dolphin is only a mark that its thread looks at between two reads.
TEST_F(LinuxFileMountTest, OnlyAThreadOfKdeIsWokenUpToLookForCancel)
{
    most = OneBlock;
    Promise({Write("a.bin", Content(600'000))});
    Reader kde(place / "a.bin"), other(place / "a.bin");
    std::future<ssize_t> asKde = std::async(std::launch::async,
                                            [&]
                                            {
                                                pthread_setname_np(pthread_self(), "KIO::Worker::fi");
                                                return kde.Read(1000, 500'000);
                                            });
    std::future<ssize_t> asOther = other.ReadLater(1000, 500'000);
    EXPECT_EQ(asKde.get(), -EINTR);
    EXPECT_TRUE(IsWaiting(asOther));
    LetThrough();
    EXPECT_EQ(asOther.get(), 1000);
    EXPECT_EQ(kde.Read(1000, 500'000), 1000);
}

// On a disk a signal never ends a read, and many programs take it for an error.
TEST_F(LinuxFileMountTest, ASignalDoesNotDisturbARead)
{
    most = OneBlock;
    Promise({Write("a.bin", Content(600'000))});
    struct sigaction quiet{}, before{};
    quiet.sa_handler = [](int) {};
    sigaction(SIGUSR1, &quiet, &before);
    Reader a(place / "a.bin");
    std::atomic<pthread_t> thread{};
    std::future<ssize_t> read = std::async(std::launch::async,
                                           [&]
                                           {
                                               thread = pthread_self();
                                               return a.Read(1000, 500'000);
                                           });
    EXPECT_TRUE(IsWaiting(read));
    for (int i = 0; i < 3; ++i)
    {
        pthread_kill(thread, SIGUSR1);
        EXPECT_EQ(read.wait_for(200ms), std::future_status::timeout);
    }
    LetThrough();
    EXPECT_EQ(read.get(), 1000);
    sigaction(SIGUSR1, &before, nullptr);
}

TEST_F(LinuxFileMountTest, AProgramThatWaitsCanBeEnded)
{
    most = OneBlock;
    const fs::path file = place / "a.bin";
    Promise({Write("a.bin", Content(600'000))});
    // The first one comes together with another signal, which alone would change nothing.
    for (const int signal : {SIGTERM, SIGKILL})
    {
        const pid_t program = fork();
        if (program == 0)
        {
            struct sigaction quiet{};
            quiet.sa_handler = [](int) {};
            sigaction(SIGUSR1, &quiet, nullptr);
            char bytes[1000];
            const int in = open(file.c_str(), O_RDONLY | O_CLOEXEC);
            _exit(pread(in, bytes, sizeof(bytes), 500'000) < 0 ? 1 : 0);
        }
        std::this_thread::sleep_for(200ms);
        if (signal == SIGTERM) kill(program, SIGUSR1);
        std::this_thread::sleep_for(100ms);
        kill(program, signal);
        int status = 0;
        pid_t ended = 0;
        EXPECT_TRUE(WaitFor([&] { return ended || (ended = waitpid(program, &status, WNOHANG)) != 0; }));
        EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == signal) << status;
    }
}

TEST_F(LinuxFileMountTest, ItsEndWakesWhoeverStillReads)
{
    most = OneBlock;
    Promise({Write("a.bin", Content(600'000))});
    Reader a(place / "a.bin");
    std::future<ssize_t> read = a.ReadLater(1000, 500'000);
    EXPECT_TRUE(IsWaiting(read));
    EXPECT_TRUE(mount->InUse());
    const auto before = Clock::now();
    mount.reset();
    EXPECT_LT(Clock::now() - before, 2s);
    EXPECT_LT(read.get(), 0);
    EXPECT_FALSE(fs::exists(place));
}

// Otherwise every copy would leave something open until the end of InputHop.
TEST_F(LinuxFileMountTest, NothingIsLeftOfIt)
{
    const fs::path file = Write("a.txt", "one");
    const size_t before = OpenFiles();
    for (int i = 0; i < 3; ++i)
    {
        Promise({file});
        EXPECT_EQ(Reader(place / "a.txt").Read(100, 0), 3);
        mount.reset();
        copies.clear();
        wires.clear();
    }
    EXPECT_THAT(NamesIn(place.parent_path()), IsEmpty());
    EXPECT_EQ(OpenFiles(), before);
    EXPECT_THAT(Children(), IsEmpty());
}

// Two programs ask at the same moment.
TEST_F(LinuxFileMountTest, SeveralAtTheSameTime)
{
    const auto get = Getter({Write("a.txt", "one")});
    for (int i = 0; i < 2; ++i)
    {
        std::vector<std::future<std::shared_ptr<FileMount>>> all;
        for (int k = 0; k < 4; ++k)
            all.push_back(
                std::async(std::launch::async, [&, k] { return MountThem(get, place.parent_path() / std::to_string(k)); }));
        for (auto& one : all)
        {
            const std::shared_ptr<FileMount> made = one.get();
            ASSERT_TRUE(made);
            EXPECT_EQ(Reader(made->Tops().front()).Read(100, 0), 3);
        }
    }
}

TEST_F(LinuxFileMountTest, CleanUpTakesAwayWhatACrashHasLeft)
{
    const fs::path mounts = place.parent_path();
    const auto get = Getter({Write("a.txt", "one")});
    // Its program has gone: nobody answers any more.
    const pid_t program = fork();
    if (program == 0)
    {
        mount = MountThem(get, mounts / "7");
        // The kernel remembers this.
        _exit(mount && StatOf(mounts / "7").st_nlink ? 0 : 1);
    }
    int status = -1;
    waitpid(program, &status, 0);
    ASSERT_EQ(status, 0);
    ASSERT_FALSE(std::ifstream(mounts / "7" / "a.txt").is_open());
    fs::create_directories(mounts / "8");
    mount = MountThem(get, mounts / "1");
    ASSERT_TRUE(mount);
    FileMount::CleanUp(mounts);
    EXPECT_THAT(NamesIn(mounts), ElementsAre("1")) << "this one still works";
    EXPECT_EQ(Reader(mounts / "1" / "a.txt").Read(100, 0), 3);
    FileMount::CleanUp(root / "not there");
}
}

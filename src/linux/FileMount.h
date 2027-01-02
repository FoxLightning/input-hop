#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Clipboard.h"
#include "Transfer.h"

struct fuse_session;
struct fuse_req;

// Nobody has a file open: how long until nobody wants the rest. A closed file that was not read to its end looks like Cancel, and
// then everything is deleted. But Dolphin may also be asking whether to replace a file, for as long as its user likes. So after
// afterAll the transfer only stops, and goes on with the next file that is opened.
struct MountTimes
{
    std::chrono::milliseconds afterCancel{2000}, afterAll{60'000};
    std::chrono::milliseconds tick{250}; // How often to look.
    // For a second InputHop answers a new attempt with the same failure.
    std::chrono::milliseconds afterFailure{1500};
};

// The files of one promise as a folder that other programs can read, with FUSE. Names and sizes are there at once. Whoever reads
// a file waits until its bytes have come, and the first read begins the transfer.
// On Linux this is the only way: Dolphin asks for the list of files long before somebody pastes, and gives up after a second.
// It copies the files itself then, with its own progress and Cancel.
class FileMount
{
public:
    // place: a folder that does not exist yet. fetch: its list is there. get: for another attempt after a failure.
    // onOutdated: the other computer has other files by now than this folder shows, and nothing here can change any more. Is
    // called once at most, on another thread, and must not wait.
    // Null if the system does not allow it: then there is no fusermount3, or InputHop runs in a sandbox.
    static std::shared_ptr<FileMount> Make(const std::filesystem::path& place, std::shared_ptr<Fetch> fetch,
                                           SystemClipboard::GetCopy get, std::function<void()> onOutdated = {},
                                           MountTimes times = {});
    // Whoever still reads gets an error.
    ~FileMount();
    // Before the destructor, so that the end of several does not take several times as long.
    void End();
    FileMount(const FileMount&) = delete;
    FileMount& operator=(const FileMount&) = delete;

    // What was copied itself, without what is inside the folders.
    [[nodiscard]] std::vector<std::filesystem::path> Tops() const;
    // Or somebody has looked at it within the last minute: a program may hold the paths and open the files only later.
    [[nodiscard]] bool InUse() const;
    // Deletes what an InputHop that has crashed has left there.
    static void CleanUp(const std::filesystem::path& folder);

private:
    using Clock = std::chrono::steady_clock;
    struct Ops;
    // A program that waits for the bytes from offset on.
    struct Read
    {
        fuse_req* request = nullptr;
        size_t node = 0;
        uint64_t offset = 0;
        size_t size = 0;
        Clock::time_point since;
        int thread = 0; // Of the program.
        bool isKio = false, interrupted = false;
    };
    struct Node
    {
        FileEntry entry;
        std::map<std::string, size_t> children;
        std::vector<size_t> order; // As in the list: programs then read in the order in which the files come.
        int file = -1;             // With what has come.
        int opened = 0;
        uint64_t readTo = 0;
    };

    FileMount(std::filesystem::path place, std::shared_ptr<Fetch> fetch, SystemClipboard::GetCopy get,
              std::function<void()> onOutdated, MountTimes times);
    bool Mount();
    void Loop();
    void Follow();
    void Tick();
    void TryAgain();
    void AnswerReady();
    [[nodiscard]] Arrival Look(const Read& read);
    bool Take(const Read& read, std::vector<char>& bytes);

    const std::filesystem::path m_place;
    const SystemClipboard::GetCopy m_get;
    const MountTimes m_times;
    fuse_session* m_session = nullptr;
    int m_wake = -1;
    std::thread m_loop, m_follow;

    mutable std::mutex m_mutex;  // For the rest. Not held while a request is answered: libfuse has locks of its own.
    std::vector<Node> m_nodes;   // The number is the inode. 0 is not used, 1 is the folder around all.
    std::shared_ptr<Fetch> m_fetch;
    std::unique_ptr<Fetch::Hold> m_hold; // Of that one, while a file is open.
    std::vector<Read> m_waiting;
    bool m_stop = false;
    int m_opened = 0; // Files, by all programs.
    bool m_early = false; // The last one was closed before its end.
    bool m_outdated = false;
    Clock::time_point m_closedAt, m_usedAt;
    std::function<void()> m_onOutdated; // Empty after the call. Only for the thread of Follow.
};

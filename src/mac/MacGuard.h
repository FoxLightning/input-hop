#pragma once
#include <sys/types.h>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Transfer.h"

// Lets Finder wait for files that are still on their way, as long as it takes and in its own copy window.
// Finder reads every file through an NSFileCoordinator, and that one first asks whoever presents the file. The answer comes only
// when the content is there. Programs that do not ask would read zeros, so only Finder may get the paths earlier.
// Those who answer are in a process of their own, the guard. If InputHop ended and they with it, Finder would go on at once and
// copy files full of zeros. The guard notices that, deletes what is not complete, and then Finder says that it cannot be found.
class MacGuard
{
public:
    // For more files than this the system needs too long: with 10,000 it was busy for half a minute.
    static constexpr size_t MostFiles = 1000;
    // Whether Finder can wait for this transfer: its list is there, and it has not too many files.
    [[nodiscard]] static bool CanGuard(const Fetch& fetch);

    // program: is started with Argument and has to call Run then.
    MacGuard(std::shared_ptr<Fetch> fetch, const std::filesystem::path& program);
    // Whoever still waits is told that there is nothing.
    ~MacGuard();
    MacGuard(const MacGuard&) = delete;
    MacGuard& operator=(const MacGuard&) = delete;

    static constexpr const char* Argument = "--guard-files";
    static int Run();

    // From now on Finder may have the paths.
    [[nodiscard]] bool IsReady();
    // It will never be ready.
    [[nodiscard]] bool HasFailed();
    // Finder has begun to read, so it has all the paths.
    [[nodiscard]] bool WasAsked();
    // Lets Finder have what has come since the last time. To be called again and again. False: there is nothing to wait for any more.
    bool LetGo();
    [[nodiscard]] const std::shared_ptr<Fetch>& Files() const { return m_fetch; }

private:
    bool Start(const std::filesystem::path& program);
    bool Say(const std::string& text);
    void Listen();

    const std::shared_ptr<Fetch> m_fetch;
    const Fetch::Hold m_hold;
    std::vector<std::pair<size_t, size_t>> m_open; // What is not complete: its number for the guard, and the entry.
    pid_t m_process = 0;
    int m_to = -1, m_from = -1; // The guard ends when m_to is closed, also by the end of InputHop.
    bool m_ready = false, m_asked = false, m_gone = false;
};

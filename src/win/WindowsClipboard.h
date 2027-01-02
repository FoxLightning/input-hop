#pragma once
#include <windows.h>
#include <ole2.h>
#include <atomic>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Clipboard.h"

// The clipboard of Windows. Has its own thread: OLE needs one that always answers, and neither the window nor the hooks may wait
// for a program that holds the clipboard.
class WindowsClipboard final : public SystemClipboard
{
public:
    explicit WindowsClipboard(const std::filesystem::path& folder);
    ~WindowsClipboard() override;

    void Watch(std::function<void(const CopyInfo&)> onCopy) override;
    void Unwatch() override;
    std::optional<std::string> ReadText() override;
    std::vector<std::filesystem::path> ReadFiles() override;
    void Offer(const CopyInfo& info, GetCopy get) override;
    void Withdraw() override;
    // Explorer takes the names from the list.
    [[nodiscard]] bool NeedsNames() const override { return false; }
    [[nodiscard]] bool KeepsFiles(uint64_t size, uint64_t others, uint64_t leaveFree) const override;
    [[nodiscard]] std::filesystem::path Folder() const override { return m_folder; }

private:
    void Run(std::promise<void>& ready);
    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Post(UINT message) const;
    [[nodiscard]] bool IsOurs() const;
    void Prepare();
    void Renew(const IDataObject* outdated);
    [[nodiscard]] IDataObject* Make() const;
    void TryPut();
    void TakeAway();
    void Look();
    [[nodiscard]] bool OpenForReading() const;
    void LetGo();

    const std::filesystem::path m_folder;
    std::thread m_thread;
    HWND m_window = nullptr; // Does not change after the constructor.
    // GetClipboardSequenceNumber of what is known already.
    std::atomic<DWORD> m_seen{0};

    std::mutex m_mutex; // For the next two.
    struct Next
    {
        CopyInfo info;
        GetCopy get; // Empty: take the promise away.
    };
    std::optional<Next> m_next;
    std::atomic<bool> m_watching{false};
    // Held while the clipboard is open for reading: for Windows all threads of InputHop are the same, and one could close it under
    // another one.
    std::mutex m_openMutex;
    std::mutex m_copyMutex; // Held while m_onCopy is called, so that it is not called after Unwatch.
    std::function<void(const CopyInfo&)> m_onCopy;

    // Only for the clipboard thread.
    IDataObject* m_current = nullptr; // The pointer that OleSetClipboard got: OleIsCurrentClipboard compares it.
    IDataObject* m_waiting = nullptr; // The next one, until the clipboard is free.
    std::optional<Next> m_promised; // What the last one of these was made of.
    int m_putTries = 0, m_lookTries = 0;
};

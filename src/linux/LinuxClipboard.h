#pragma once
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Clipboard.h"
#include "CopiedData.h"

class Fetch;
struct wl_display;
struct wl_registry;
struct wl_seat;
struct ext_data_control_manager_v1;
struct ext_data_control_device_v1;
struct ext_data_control_offer_v1;
struct ext_data_control_source_v1;
class FileMount;

// The clipboard of Wayland, through the protocol ext-data-control. Only with it a program without the focus may see and set the
// clipboard. KDE Plasma has it since 6.4. It has its own connection and thread: what Qt and KDE offer for this stands still
// while a promise is being kept. Why it is so: docs/ADR/008_Clipboard.md.
class LinuxClipboard final : public SystemClipboard
{
public:
    // folder: for what has come. mounts: a folder on which every user can mount something, usually in XDG_RUNTIME_DIR.
    LinuxClipboard(std::filesystem::path folder, std::filesystem::path mounts);
    ~LinuxClipboard() override;

    // False if this desktop does not let InputHop use the clipboard. Then everything else does nothing.
    [[nodiscard]] bool Works() const { return m_works; }
    // False if files were wanted and the system did not let InputHop make the folder for them. Text still works.
    [[nodiscard]] bool CanMount() const { return m_canMount; }

    void Watch(std::function<void(const CopyInfo&)> onCopy) override;
    void Unwatch() override;
    std::optional<std::string> ReadText() override;
    std::vector<std::filesystem::path> ReadFiles() override;
    CopyProblem ReadProblem() override;
    void Offer(const CopyInfo& info, GetCopy get) override;
    void Withdraw() override;
    // Programs see them through FileMount.
    [[nodiscard]] bool NeedsNames() const override { return false; }
    [[nodiscard]] std::filesystem::path Folder() const override { return m_folder; }

private:
    struct Events;
    struct Promise;
    struct Gate;
    class Pipe;
    using PromisePtr = std::shared_ptr<Promise>;
    // What is in the clipboard of another program.
    struct Content
    {
        ext_data_control_offer_v1* offer = nullptr;
        std::vector<std::string> types;
        [[nodiscard]] bool Has(const char* type) const;
    };

    bool Connect();
    void Disconnect();
    void Loop();
    bool TakeEvents();
    void Do(std::function<void()> task);
    void Wake() const;
    void Put(const PromisePtr& promise);
    void PutAgain(const PromisePtr& promise);
    void PutAnew(const PromisePtr& promise);
    void TidyUp();
    void TakeSelection(Content content);
    [[nodiscard]] PipeData Read(const Content& content, const char* type, size_t most, std::chrono::milliseconds patience) const;
    void Answer(const PromisePtr& promise, const std::string& type, int pipe);
    void AnswerText(const PromisePtr& promise, Pipe& pipe);
    void AnswerFiles(const PromisePtr& promise, Pipe& pipe);
    std::shared_ptr<FileMount> Mount(const PromisePtr& promise, const std::shared_ptr<Fetch>& fetch);

    const std::filesystem::path m_folder, m_mounts;
    std::atomic<bool> m_works{false}, m_stop{false};
    std::atomic<bool> m_canMount{true};
    int m_wake = -1;
    std::thread m_thread;

    // Only for the thread, after the constructor.
    wl_display* m_display = nullptr;
    wl_registry* m_registry = nullptr;
    wl_seat* m_seat = nullptr;
    ext_data_control_manager_v1* m_manager = nullptr;
    ext_data_control_device_v1* m_device = nullptr;
    ext_data_control_source_v1* m_source = nullptr; // Of our promise, while it is in the clipboard.
    std::list<Content> m_offers; // Announced, but not chosen yet.
    uint32_t m_copies = 0; // By other programs.
    bool m_connecting = false;
    // Of all promises, until nobody reads from them any more.
    struct Mounted
    {
        std::shared_ptr<FileMount> mount;
        std::chrono::steady_clock::time_point promised; // A promise had it then.
    };
    std::vector<Mounted> m_mounted;
    struct Worker
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> ended;
    };
    std::list<Worker> m_workers;

    std::mutex m_mutex; // For the rest.
    std::vector<std::function<void()>> m_tasks;
    PromisePtr m_promise; // What is in the clipboard from here.
    std::shared_ptr<Gate> m_gate; // For the promises since Watch.
    uint32_t m_mountNumber = 0;
    // What somebody has copied here. Read at once: on Wayland it is gone when its program ends.
    CopiedData m_own;
    bool m_secret = false; // From a password manager.

    std::mutex m_copyMutex; // Held while m_onCopy is called, so that it is not called after Unwatch.
    std::function<void(const CopyInfo&)> m_onCopy;
};

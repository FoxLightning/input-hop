#pragma once
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Clipboard.h"
#include "FileList.h"
#include "Transfer.h"

// An invented clipboard: the test copies and pastes itself.
class FakeClipboard final : public SystemClipboard
{
public:
    ~FakeClipboard() override
    {
        std::error_code error;
        std::filesystem::remove_all(m_folder, error);
    }

    // Somebody copies on this computer.
    void CopyText(const std::string& text) { Put({CopyKind::Text, 1}, text, {}); }
    void CopyFiles(const std::vector<std::filesystem::path>& files)
    {
        Put({CopyKind::Files, static_cast<uint16_t>(files.size())}, {}, files);
    }
    // What was copied is not there when somebody wants to read it.
    void Lose(bool lost = true) { m_lost = lost; }
    std::atomic<CopyProblem> problem{CopyProblem::Gone}; // Why, if it is lost.
    void CopySomethingElse() { Put({CopyKind::None, 1}, {}, {}); }
    void Clear() { Put({}, {}, {}); }

    // Somebody pastes here. Null: there is nothing from another computer.
    std::shared_ptr<Fetch> Paste() { return Get(true); }
    // A program only looks at what there is.
    std::shared_ptr<Fetch> Look() { return Get(false); }
    std::shared_ptr<Fetch> Get(bool everything)
    {
        GetCopy get;
        {
            const std::scoped_lock lock(m_mutex);
            get = m_get;
        }
        return get ? get(everything) : nullptr;
    }
    CopyInfo Offered()
    {
        const std::scoped_lock lock(m_mutex);
        return m_get ? m_offered : CopyInfo{};
    }

    std::atomic<int> reads{0}; // How often something was read here.
    std::atomic<bool> keeps{true}; // False: there is no room for files.
    mutable std::atomic<uint64_t> othersNeed{0};
    std::atomic<std::chrono::seconds> mayStillRead{}; // As a system that does not tell when a program is done.
    std::atomic<std::chrono::milliseconds> readTakes{};

    void Watch(std::function<void(const CopyInfo&)> onCopy) override
    {
        const std::scoped_lock lock(m_mutex);
        m_onCopy = std::move(onCopy);
    }
    void Unwatch() override
    {
        const std::scoped_lock lock(m_mutex);
        m_onCopy = {};
    }
    std::optional<std::string> ReadText() override
    {
        ++reads;
        const std::scoped_lock lock(m_mutex);
        return m_own.kind == CopyKind::Text && !m_lost ? std::optional(m_text) : std::nullopt;
    }
    std::vector<std::filesystem::path> ReadFiles() override
    {
        ++reads;
        std::this_thread::sleep_for(readTakes.load());
        const std::scoped_lock lock(m_mutex);
        return m_lost ? std::vector<std::filesystem::path>() : m_files;
    }
    CopyProblem ReadProblem() override { return problem; }
    void Offer(const CopyInfo& info, GetCopy get) override
    {
        const std::scoped_lock lock(m_mutex);
        m_offered = info;
        m_get = std::move(get);
    }
    void Withdraw() override
    {
        const std::scoped_lock lock(m_mutex);
        m_get = {};
    }
    [[nodiscard]] bool KeepsFiles(uint64_t /*size*/, uint64_t others, uint64_t /*leaveFree*/) const override
    {
        othersNeed = others;
        return keeps;
    }
    [[nodiscard]] std::chrono::seconds MayStillRead(uint64_t /*size*/) const override { return mayStillRead; }
    [[nodiscard]] std::filesystem::path Folder() const override { return m_folder; }

private:
    void Put(const CopyInfo& info, const std::string& text, const std::vector<std::filesystem::path>& files)
    {
        std::function<void(const CopyInfo&)> onCopy;
        {
            const std::scoped_lock lock(m_mutex);
            m_own = info;
            m_text = text;
            m_files = files;
            m_get = {};
            onCopy = m_onCopy;
        }
        if (onCopy) onCopy(info);
    }

    std::mutex m_mutex;
    std::function<void(const CopyInfo&)> m_onCopy;
    GetCopy m_get;
    CopyInfo m_own, m_offered;
    std::string m_text;
    std::atomic<bool> m_lost{false};
    std::vector<std::filesystem::path> m_files;
    const std::filesystem::path m_folder =
        std::filesystem::temp_directory_path() / ("InputHopTest-" + std::to_string(std::random_device()()));
};

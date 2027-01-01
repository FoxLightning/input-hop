#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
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
        return m_own.kind == CopyKind::Text ? std::optional(m_text) : std::nullopt;
    }
    std::vector<std::filesystem::path> ReadFiles() override
    {
        ++reads;
        const std::scoped_lock lock(m_mutex);
        return m_files;
    }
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
    std::vector<std::filesystem::path> m_files;
    const std::filesystem::path m_folder =
        std::filesystem::temp_directory_path() / ("InputHopTest-" + std::to_string(std::random_device()()));
};

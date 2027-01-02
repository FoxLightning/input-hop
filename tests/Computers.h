#pragma once
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Bridge.h"
#include "FakeCapture.h"
#include "FakeClipboard.h"
#include "FakeDesktop.h"
#include "Loopback.h"

inline bool WaitFor(const std::function<bool()>& ready)
{
    for (int i = 0; i < 500 && !ready(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return ready();
}

class StatusLog
{
public:
    void Add(Status s)
    {
        const std::scoped_lock lock(m_mutex);
        m_all.push_back(s);
    }
    bool Has(Status s)
    {
        const std::scoped_lock lock(m_mutex);
        return std::ranges::find(m_all, s) != m_all.end();
    }
    auto Count(Status s)
    {
        const std::scoped_lock lock(m_mutex);
        return std::ranges::count(m_all, s);
    }
    Status Last()
    {
        const std::scoped_lock lock(m_mutex);
        return m_all.empty() ? Status::Stopped : m_all.back();
    }

private:
    std::mutex m_mutex;
    std::vector<Status> m_all;
};

// A whole computer inside a test, with an invented mouse and invented screens.
struct Computer
{
    // clipboardPort: where it takes connections for the clipboard when it is a client.
    explicit Computer(uint16_t port, uint16_t clipboardPort = LoopbackPort())
        : bridge{desktop, capture,      clipboard,    [this](Status s) { status.Add(s); }, [this] { ++news; },
                 port,    ThisComputer, clipboardPort}
    {
    }

    void StartAsHost(const Key256& key) { bridge.Start(Settings{}, key); }
    void StartAsClient(const Key256& key, uint8_t id, const std::wstring& address = L"127.0.0.1")
    {
        Settings settings;
        settings.isHost = false;
        settings.address = address;
        settings.id = {id};
        bridge.Start(settings, key);
    }

    FakeDesktop desktop;
    FakeCapture capture;
    FakeClipboard clipboard;
    StatusLog status;
    std::atomic<int> news{0}; // How often the window has heard about the clients.
    Bridge bridge;
};

class ComputersTest : public LoopbackTest
{
protected:
    ComputersTest() { master.fill(7); }

    Key256 master{};
    const uint16_t port = LoopbackPort();
};

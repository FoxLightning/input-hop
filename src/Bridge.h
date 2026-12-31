#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include "Link.h"

struct Settings
{
    bool isHost = true;
    Side side = Side::Right;
    std::wstring code;
    std::wstring address;
    int speedPercent = 100;
};

enum class Status {
    Stopped,
    Waiting,
    Connecting,
    Connected,
    WrongVersion,
    WrongCode,
    HostNotFound,
    Unreachable,
    PortBusy,
    HookFailed
};

class Bridge
{
public:
    static constexpr uint16_t Port = 45871;

    explicit Bridge(std::function<void(Status)> onStatus) : m_onStatus(std::move(onStatus)) {}
    ~Bridge() { Stop(); }

    void Start(const Settings& settings, const Key256& master);
    void Stop();
    // Works at any moment, also while connected.
    void Update(Side side, int speedPercent);
    bool Running() const { return m_thread.joinable(); }
    PingStats TakePing() { return m_link.TakePing(); }

private:
    void HostLoop();
    void GuestLoop();
    void Pause(DWORD ms) const;

    std::function<void(Status)> m_onStatus;
    Settings m_settings;
    std::atomic<Side> m_side{Side::Right};
    std::atomic<int> m_speedPercent{100};
    Key256 m_master{};
    Link m_link;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

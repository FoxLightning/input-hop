#pragma once
#include <atomic>
#include <functional>
#include <thread>

#include "Desktop.h"
#include "HostServer.h"
#include "Link.h"
#include "Settings.h"
#include "Status.h"

class Bridge
{
public:
    static constexpr uint16_t Port = 45871;

    // onClients: something about the clients of Host has changed. Both functions are called on other threads and must not wait.
    // The tests take another port and listen only on this computer: otherwise the firewall asks about them.
    Bridge(Desktop& desktop, Capture& capture, std::function<void(Status)> onStatus, std::function<void()> onClients,
           uint16_t port = Port, Ip4 listenOn = AnyAddress)
        : m_desktop(desktop), m_onStatus(std::move(onStatus)), m_port(port),
          m_host(desktop, capture, m_onStatus, std::move(onClients), port, listenOn)
    {
    }
    ~Bridge() { Stop(); }

    void Start(const Settings& settings, const Key256& master);
    void Stop();
    // The clients of this computer. Can be asked and changed at any time.
    HostServer& Host() { return m_host; }
    // Takes over the side, the speed, and Ctrl and Win, also while connected. The rest needs a new Start.
    // The side is that of the first client, until the windows have the list. See docs/ADR/005_SeveralClients.md.
    void Update(const Settings& settings);
    bool Running() const { return m_thread.joinable(); }
    PingStats TakePing() { return m_settings.isHost ? m_host.TakePing() : m_link.TakePing(); }

private:
    void GuestLoop();
    void Pause(int ms) const;

    Desktop& m_desktop;
    std::function<void(Status)> m_onStatus;
    const uint16_t m_port;
    HostServer m_host;
    Settings m_settings;
    std::atomic<int> m_speedPercent{100};
    std::atomic<bool> m_swapCtrlAndWin{false};
    Key256 m_master{};
    Link m_link;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

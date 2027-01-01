#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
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

    // onClients: something about the clients of Host has changed, or there is an Order. Both functions are called on other
    // threads and must not wait.
    // The tests take another port and listen only on this computer: otherwise the firewall asks about them.
    Bridge(Desktop& desktop, Capture& capture, std::function<void(Status)> onStatus, std::function<void()> onClients,
           uint16_t port = Port, Ip4 listenOn = AnyAddress)
        : m_desktop(desktop), m_onStatus(std::move(onStatus)), m_onNews(std::move(onClients)), m_port(port),
          m_host(desktop, capture, m_onStatus, m_onNews, port, listenOn)
    {
    }
    ~Bridge() { Stop(); }

    void Start(const Settings& settings, const Key256& master);
    void Stop();
    // The clients of this computer. Can be asked and changed at any time.
    HostServer& Host() { return m_host; }
    // Takes over the speed, and Ctrl and Win, also while connected. The rest needs a new Start.
    void Update(const Settings& settings);
    bool Running() const { return m_thread.joinable(); }
    // To the host. The host asks Host for each of its clients.
    PingStats TakePing() { return m_link.TakePing(); }

    // For the updates of a client. What the host hears now and after every connect:
    void TellHost(Version version, UpdateState state);
    // What the host has said since the previous call.
    struct Order
    {
        Version update = 0; // What has to be installed now.
        bool test = false;  // The channel that has it. It may be another one than here.
    };
    std::optional<Order> TakeOrder();

private:
    void GuestLoop();
    void Pause(int ms) const;

    Desktop& m_desktop;
    std::function<void(Status)> m_onStatus;
    std::function<void()> m_onNews;
    const uint16_t m_port;
    HostServer m_host;
    Settings m_settings;
    std::atomic<int> m_speedPercent{100};
    std::atomic<bool> m_swapCtrlAndWin{false};
    std::mutex m_newsMutex; // For the next two.
    Msg m_version;          // Is sent after every connect. Empty until TellHost.
    std::optional<Order> m_order;
    Key256 m_master{};
    Link m_link;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

#pragma once
#include <atomic>
#include <functional>
#include <thread>

#include "Desktop.h"
#include "HostInput.h"
#include "Link.h"
#include "Settings.h"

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

    // The tests take another port and listen only on this computer: otherwise the firewall asks about them.
    Bridge(Desktop& desktop, Capture& capture, std::function<void(Status)> onStatus, uint16_t port = Port,
           Ip4 listenOn = AnyAddress)
        : m_desktop(desktop), m_capture(capture), m_onStatus(std::move(onStatus)), m_port(port), m_listenOn(listenOn)
    {
    }
    ~Bridge() { Stop(); }

    void Start(const Settings& settings, const Key256& master);
    void Stop();
    // Takes over the side, the speed, and Ctrl and Win, also while connected. The rest needs a new Start.
    void Update(const Settings& settings);
    bool Running() const { return m_thread.joinable(); }
    PingStats TakePing() { return m_link.TakePing(); }

private:
    void HostLoop();
    void GuestLoop();
    void Pause(int ms) const;
    void PlaceClient();

    Desktop& m_desktop;
    Capture& m_capture;
    std::function<void(Status)> m_onStatus;
    const uint16_t m_port;
    const Ip4 m_listenOn;
    Settings m_settings;
    std::atomic<Side> m_side{Side::Right};
    std::atomic<int> m_speedPercent{100};
    std::atomic<bool> m_swapCtrlAndWin{false};
    Key256 m_master{};
    Link m_link;
    HostInput m_input{m_desktop, m_capture};
    uint32_t m_connection = 0; // The number of the last one, for m_input.
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

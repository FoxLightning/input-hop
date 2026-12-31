#pragma once
#include <QSocketNotifier>
#include <functional>
#include <memory>

#include "LinuxDesktop.h"
#include "PortalSession.h"
#include "Settings.h"

// Second computer: asks the user whether InputHop may control this computer, and connects LinuxDesktop.
class RemoteControl
{
public:
    // The store keeps what lets InputHop in the next time without a question.
    RemoteControl(LinuxDesktop& desktop, SettingsStore& store) : m_desktop(desktop), m_store(store) {}
    ~RemoteControl() { Close(); }
    RemoteControl(const RemoteControl&) = delete;
    RemoteControl& operator=(const RemoteControl&) = delete;

    // onReady: the desktop takes input. onClosed: it does not, or not any more.
    void Open(std::function<void()> onReady, std::function<void(PortalEnd)> onClosed);
    void Close();

private:
    void Connect();
    void Dispatch();
    void Lose(PortalEnd end);
    void StopListening();

    LinuxDesktop& m_desktop;
    SettingsStore& m_store;
    std::function<void()> m_onReady;
    std::function<void(PortalEnd)> m_onClosed;
    PortalSessionPtr m_portal;
    std::unique_ptr<QSocketNotifier> m_notifier;
};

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

    // onReady: the desktop takes input. onClosed: the user or the desktop has refused or ended it.
    void Open(std::function<void()> onReady, std::function<void()> onClosed);
    void Close();

private:
    void Connect();
    void Dispatch();
    void Lose();

    LinuxDesktop& m_desktop;
    SettingsStore& m_store;
    std::function<void()> m_onReady, m_onClosed;
    PortalSessionPtr m_portal;
    std::unique_ptr<QSocketNotifier> m_notifier;
};

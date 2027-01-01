#pragma once
#include <QThread>
#include <functional>

#include "HostInput.h"
#include "LinuxDesktop.h"

class CaptureWorker;

// Computer with the mouse: the InputCapture portal. The desktop itself decides when the cursor has crossed the edge, then hides
// it and gives the input to InputHop. Everything happens on an own thread, so that a busy window does not stop the mouse.
class LinuxCapture final : public Capture
{
public:
    // The screens that the portal tells go to desktop.
    explicit LinuxCapture(LinuxDesktop& desktop);
    ~LinuxCapture() override;

    // Asks the user. It has to be done before Start, because Start must not wait for a person.
    // onReady: they agreed. onClosed: the user or the desktop has refused or ended it. Both are called on the other thread.
    void Open(std::function<void()> onReady, std::function<void()> onClosed);
    void Close();

    bool Start(HostInput& host) override;
    void Stop() override;
    void Run(std::function<void()> task) override;
    // The desktop has to know them in advance.
    void SetSides(const std::vector<Side>& sides) override;

    // HostInput asks this only when it decides about crossing by itself, and here the desktop does.
    [[nodiscard]] bool AnyButtonDown() const override { return false; }
    [[nodiscard]] bool CursorIsCaptured() const override { return false; }
    // The desktop has done it already.
    void Hold() override {}
    void Release(ScreenPoint p) override;

private:
    QThread m_thread;
    CaptureWorker* m_worker;
};

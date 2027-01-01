#pragma once
#include "HostInput.h"

// Low-level hooks on their own thread. Windows gives them no context, so there can be only one capture at a time.
class WindowsCapture final : public Capture
{
public:
    bool Start(HostInput& host) override;
    void Stop() override;
    void Run(std::function<void()> task) override;
    // The hooks see every movement, and HostInput knows the sides itself. Only the shortcuts may have to change.
    void SetSides(const std::vector<Side>& sides) override;

    [[nodiscard]] bool AnyButtonDown() const override;
    [[nodiscard]] bool CursorIsCaptured() const override;
    void Hold() override;
    void Release(ScreenPoint p) override;
};

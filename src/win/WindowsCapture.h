#pragma once
#include "HostInput.h"

// Low-level hooks on their own thread. Windows gives them no context, so there can be only one capture at a time.
class WindowsCapture final : public Capture
{
public:
    bool Start(HostInput& host) override;
    void Stop() override;
    void GuestLeft(int32_t ratio) override;

    [[nodiscard]] bool AnyButtonDown() const override;
    [[nodiscard]] bool CursorIsCaptured() const override;
    void Hold() override;
    void Release(ScreenPoint p) override;
};

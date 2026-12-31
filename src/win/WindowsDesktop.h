#pragma once
#include <windows.h>

#include "Desktop.h"

class WindowsDesktop final : public Desktop
{
public:
    [[nodiscard]] ScreenRect VirtualScreen() const override;
    [[nodiscard]] ScreenRect MonitorRect(ScreenPoint p) const override;
    [[nodiscard]] bool HasMonitor(ScreenPoint p) const override;
    void ReadCursor(ScreenPoint& p) const override;
    [[nodiscard]] uint64_t NowMs() const override;

    void MoveCursor(ScreenPoint p, int32_t dx, int32_t dy) override;
    void PressButton(uint8_t index, bool down) override;
    void TurnWheel(int32_t delta, bool horizontal) override;
    void PressKey(KeyUsage key, bool down) override;

    // What the functions above send to Windows.
    static INPUT CursorInput(ScreenPoint p, const ScreenRect& virtualScreen);
    static INPUT ButtonInput(uint8_t index, bool down);
    static INPUT WheelInput(int32_t delta, bool horizontal);
    // Only for a key that Windows has, see WindowsKeys.
    static INPUT KeyInput(KeyUsage usage, bool down, bool ctrlHeld);
};

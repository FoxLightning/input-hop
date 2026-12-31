#pragma once
#include <windows.h>

#include "Desktop.h"

class WindowsDesktop final : public Desktop
{
public:
    [[nodiscard]] Rect VirtualScreen() const override;
    [[nodiscard]] Rect MonitorRect(Point p) const override;
    [[nodiscard]] bool HasMonitor(Point p) const override;
    void ReadCursor(Point& p) const override;
    [[nodiscard]] uint64_t NowMs() const override;

    void MoveCursor(Point p) override;
    void PressButton(uint8_t index, bool down) override;
    void TurnWheel(int32_t delta, bool horizontal) override;
    void PressKey(KeyUsage key, bool down) override;

    // What the functions above send to Windows.
    static INPUT CursorInput(Point p, const Rect& virtualScreen);
    static INPUT ButtonInput(uint8_t index, bool down);
    static INPUT WheelInput(int32_t delta, bool horizontal);
    // Only for a key that Windows has, see WindowsKeys.
    static INPUT KeyInput(KeyUsage usage, bool down, bool ctrlHeld);
};

#pragma once
#include <cstdint>

#include "Keys.h"
#include "Message.h"

// Not just Point and Rect: the Mac has its own types with these names.
struct ScreenPoint
{
    int32_t x = 0, y = 0;
    bool operator==(const ScreenPoint&) const = default;
};

// The right and bottom lines are already outside.
struct ScreenRect
{
    int32_t left = 0, top = 0, right = 0, bottom = 0;
};

// The screens and the replaying of input. Every system has its own, and the tests have an invented one.
class Desktop
{
public:
    Desktop() = default;
    virtual ~Desktop() = default;
    Desktop(const Desktop&) = delete;
    Desktop& operator=(const Desktop&) = delete;

    // The rectangle around all monitors.
    [[nodiscard]] virtual ScreenRect VirtualScreen() const = 0;
    // The monitor under the point, or the nearest one.
    [[nodiscard]] virtual ScreenRect MonitorRect(ScreenPoint p) const = 0;
    [[nodiscard]] virtual bool HasMonitor(ScreenPoint p) const = 0;
    // Does not change p if the system does not tell the position.
    virtual void ReadCursor(ScreenPoint& p) const = 0;
    [[nodiscard]] virtual uint64_t NowMs() const = 0;

    // dx and dy: how far the mouse moved, also when the edge of the screen has stopped the cursor.
    // Games need it on a Mac and on Linux.
    virtual void MoveCursor(ScreenPoint p, int32_t dx, int32_t dy) = 0;
    virtual void PressButton(uint8_t index, bool down) = 0;
    // 120 is one notch.
    virtual void TurnWheel(int32_t delta, bool horizontal) = 0;
    virtual void PressKey(KeyUsage key, bool down) = 0;
};

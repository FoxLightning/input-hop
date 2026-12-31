#pragma once
#include <cstdint>

#include "Keys.h"
#include "Message.h"

struct Point
{
    int32_t x = 0, y = 0;
    bool operator==(const Point&) const = default;
};

// The right and bottom lines are already outside.
struct Rect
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
    [[nodiscard]] virtual Rect VirtualScreen() const = 0;
    // The monitor under the point, or the nearest one.
    [[nodiscard]] virtual Rect MonitorRect(Point p) const = 0;
    [[nodiscard]] virtual bool HasMonitor(Point p) const = 0;
    // Does not change p if the system does not tell the position.
    virtual void ReadCursor(Point& p) const = 0;
    [[nodiscard]] virtual uint64_t NowMs() const = 0;

    virtual void MoveCursor(Point p) = 0;
    virtual void PressButton(uint8_t index, bool down) = 0;
    // 120 is one notch.
    virtual void TurnWheel(int32_t delta, bool horizontal) = 0;
    virtual void PressKey(KeyUsage key, bool down) = 0;
};

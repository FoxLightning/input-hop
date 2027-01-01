#pragma once
#include <algorithm>
#include <cstdint>
#include <numeric>

#include "Desktop.h"

inline Side Opposite(Side s)
{
    switch (s)
    {
    case Side::Right: return Side::Left;
    case Side::Left: return Side::Right;
    case Side::Top: return Side::Bottom;
    default: return Side::Top;
    }
}

inline bool IsHorizontal(Side s) { return s == Side::Right || s == Side::Left; }

inline ScreenPoint ClampTo(ScreenPoint p, const ScreenRect& r)
{
    return {std::clamp(p.x, r.left, r.right - 1), std::clamp(p.y, r.top, r.bottom - 1)};
}

// Of the main monitor: on Windows and on a Mac it begins at 0,0. Always the same place, so that the eye finds the cursor.
inline ScreenPoint MiddleOfScreen(const Desktop& desktop)
{
    const ScreenRect m = desktop.MonitorRect({0, 0});
    return {std::midpoint(m.left, m.right), std::midpoint(m.top, m.bottom)};
}

inline int32_t EdgeRatio(const Desktop& desktop, ScreenPoint p, Side side)
{
    const ScreenRect v = desktop.VirtualScreen();
    const bool h = IsHorizontal(side);
    const int32_t pos = h ? p.y - v.top : p.x - v.left;
    const int32_t size = std::max<int32_t>(1, (h ? v.bottom - v.top : v.right - v.left) - 1);
    return static_cast<int32_t>(std::clamp<long long>(static_cast<long long>(pos) * EdgeScale / size, 0, EdgeScale));
}

// The nearest point that is on a monitor and slightly inside its edges, so that a shaking hand does not throw the cursor right
// back.
inline ScreenPoint InsideMonitor(const Desktop& desktop, ScreenPoint p)
{
    constexpr int32_t Inset = 4;
    const ScreenRect m = desktop.MonitorRect(p);
    return ClampTo(p, {m.left + Inset, m.top + Inset, m.right - Inset, m.bottom - Inset});
}

inline ScreenPoint EdgePoint(const Desktop& desktop, Side side, int32_t ratio)
{
    const ScreenRect v = desktop.VirtualScreen();
    const long long r = std::clamp<int32_t>(ratio, 0, EdgeScale);
    ScreenPoint p{v.left + static_cast<int32_t>(r * (v.right - v.left - 1) / EdgeScale),
                  v.top + static_cast<int32_t>(r * (v.bottom - v.top - 1) / EdgeScale)};
    if (side == Side::Right) p.x = v.right - 1;
    if (side == Side::Left) p.x = v.left;
    if (side == Side::Top) p.y = v.top;
    if (side == Side::Bottom) p.y = v.bottom - 1;
    return InsideMonitor(desktop, p);
}

// The cursor at from tries to reach to: does it hit the given side, with no other monitor behind it?
inline bool CrossesEdge(const Desktop& desktop, ScreenPoint from, ScreenPoint to, Side side, int32_t cornerGuard)
{
    const ScreenRect m = desktop.MonitorRect(from);
    ScreenPoint outside = from;
    bool hit = false;
    // clang-format off
    switch (side)
    {
    case Side::Right:  hit = to.x >= m.right - 1;  outside.x = m.right;    break;
    case Side::Left:   hit = to.x <= m.left;       outside.x = m.left - 1; break;
    case Side::Top:    hit = to.y <= m.top;        outside.y = m.top - 1;  break;
    case Side::Bottom: hit = to.y >= m.bottom - 1; outside.y = m.bottom;   break;
    }
    // clang-format on
    if (!hit || desktop.HasMonitor(outside)) return false;

    return IsHorizontal(side) ? to.y >= m.top + cornerGuard && to.y < m.bottom - cornerGuard
                              : to.x >= m.left + cornerGuard && to.x < m.right - cornerGuard;
}

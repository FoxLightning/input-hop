#include "Barriers.h"

#include <algorithm>

#include "Screen.h"

namespace
{
bool Overlap(int32_t from1, int32_t to1, int32_t from2, int32_t to2) { return from1 < to2 && from2 < to1; }

// Does other stand directly behind this side of screen?
bool Covers(const ScreenRect& other, const ScreenRect& screen, Side side)
{
    if (IsHorizontal(side) ? !Overlap(other.top, other.bottom, screen.top, screen.bottom)
                           : !Overlap(other.left, other.right, screen.left, screen.right))
        return false;
    switch (side)
    {
    case Side::Right: return other.left == screen.right;
    case Side::Left: return other.right == screen.left;
    case Side::Top: return other.bottom == screen.top;
    default: return other.top == screen.bottom;
    }
}

// The portal wants the last pixel of a line, but the first line behind the right and the bottom edge.
Barrier EdgeOf(const ScreenRect& r, Side side)
{
    switch (side)
    {
    case Side::Right: return {r.right, r.top, r.right, r.bottom - 1};
    case Side::Left: return {r.left, r.top, r.left, r.bottom - 1};
    case Side::Top: return {r.left, r.top, r.right - 1, r.top};
    default: return {r.left, r.bottom, r.right - 1, r.bottom};
    }
}
}

std::vector<Barrier> BarriersAt(Side side, const std::vector<ScreenRect>& screens)
{
    std::vector<Barrier> out;
    for (const ScreenRect& screen : screens)
        if (std::ranges::none_of(screens, [&](const ScreenRect& other) { return Covers(other, screen, side); }))
            out.push_back(EdgeOf(screen, side));
    return out;
}

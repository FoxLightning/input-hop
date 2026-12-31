#include "Barriers.h"

#include <algorithm>
#include <cstdint>
#include <utility>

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

bool IsFree(const ScreenRect& screen, Side side, const std::vector<ScreenRect>& screens)
{
    return std::ranges::none_of(screens, [&](const ScreenRect& other) { return Covers(other, screen, side); });
}

// How far the point is behind the edge. 0 is the last line of the screen, less is in front of it.
int32_t Behind(ScreenPoint p, const ScreenRect& r, Side side)
{
    switch (side)
    {
    case Side::Right: return p.x - (r.right - 1);
    case Side::Left: return r.left - p.x;
    case Side::Top: return r.top - p.y;
    default: return p.y - (r.bottom - 1);
    }
}
}

std::vector<Barrier> BarriersAt(Side side, const std::vector<ScreenRect>& screens)
{
    std::vector<Barrier> out;
    for (const ScreenRect& screen : screens)
        if (IsFree(screen, side, screens)) out.push_back(EdgeOf(screen, side));
    return out;
}

std::optional<Side> CrossedSide(ScreenPoint p, const std::vector<Side>& sides, const std::vector<ScreenRect>& screens)
{
    std::optional<Side> out;
    // First the distance to the screen. At a corner two sides are equally near: then the one that is further behind the cursor.
    std::pair<int64_t, int32_t> best;
    for (const Side side : sides)
    {
        for (const ScreenRect& screen : screens)
        {
            const int32_t behind = Behind(p, screen, side);
            if (behind < 0 || !IsFree(screen, side, screens)) continue;
            const ScreenPoint nearest = ClampTo(p, screen);
            const int64_t dx = p.x - nearest.x, dy = p.y - nearest.y;
            const std::pair<int64_t, int32_t> distance{dx * dx + dy * dy, -behind};
            if (out && distance >= best) continue;
            out = side;
            best = distance;
        }
    }
    return out;
}

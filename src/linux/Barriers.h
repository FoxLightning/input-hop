#pragma once
#include <optional>
#include <vector>

#include "Desktop.h"

// A line at the edge of the screens. When the cursor pushes against it, the desktop gives the input to InputHop.
struct Barrier
{
    int32_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    bool operator==(const Barrier&) const = default;
};

// All edges on this side with no other screen behind them. KDE takes only the whole edge of a screen, so an edge that is
// covered in part has no barrier.
std::vector<Barrier> BarriersAt(Side side, const std::vector<ScreenRect>& screens);

// KDE does not tell which barrier was hit, only where the cursor would be without it. So this is one of the sides that has a
// barrier in front of the point, the nearest one. Nothing if there is none.
std::optional<Side> CrossedSide(ScreenPoint p, const std::vector<Side>& sides, const std::vector<ScreenRect>& screens);

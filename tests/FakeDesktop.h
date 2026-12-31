#pragma once
#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "Desktop.h"

// An invented desktop: remembers where the cursor is and writes down everything that would be replayed.
class FakeDesktop final : public Desktop
{
public:
    std::vector<ScreenRect> monitors{{0, 0, 1000, 800}};
    ScreenPoint cursor{};
    uint64_t now = 1000;
    bool tellsCursor = true; // Wayland does not.

    std::vector<std::string> Take() { return std::exchange(m_log, {}); }

    [[nodiscard]] ScreenRect VirtualScreen() const override
    {
        ScreenRect all = monitors.front();
        for (const ScreenRect& m : monitors)
        {
            all.left = std::min(all.left, m.left);
            all.top = std::min(all.top, m.top);
            all.right = std::max(all.right, m.right);
            all.bottom = std::max(all.bottom, m.bottom);
        }
        return all;
    }

    [[nodiscard]] ScreenRect MonitorRect(ScreenPoint p) const override
    {
        const auto distance = [p](const ScreenRect& m)
        {
            const long long dx = p.x - std::clamp(p.x, m.left, m.right - 1), dy = p.y - std::clamp(p.y, m.top, m.bottom - 1);
            return dx * dx + dy * dy;
        };
        return *std::ranges::min_element(monitors, {}, distance);
    }

    [[nodiscard]] bool HasMonitor(ScreenPoint p) const override
    {
        return std::ranges::any_of(monitors, [p](const ScreenRect& m)
                                   { return p.x >= m.left && p.x < m.right && p.y >= m.top && p.y < m.bottom; });
    }

    void ReadCursor(ScreenPoint& p) const override
    {
        if (tellsCursor) p = cursor;
    }
    [[nodiscard]] uint64_t NowMs() const override { return now; }

    ScreenPoint lastStep{};

    void MoveCursor(ScreenPoint p, int32_t dx, int32_t dy) override
    {
        cursor = p;
        lastStep = {dx, dy};
        m_log.push_back("move " + std::to_string(p.x) + "," + std::to_string(p.y));
    }

    void PressButton(uint8_t index, bool down) override
    {
        static constexpr const char* Names[ButtonCount] = {"left", "right", "middle", "back", "forward"};
        m_log.push_back(std::string(index < ButtonCount ? Names[index] : "unexpected button") + (down ? " down" : " up"));
    }

    void TurnWheel(int32_t delta, bool horizontal) override
    {
        m_log.push_back((horizontal ? "hwheel " : "wheel ") + std::to_string(delta));
    }

    void PressKey(KeyUsage key, bool down) override
    {
        char text[32];
        std::snprintf(text, sizeof(text), "key %X %s", key, down ? "down" : "up");
        m_log.emplace_back(text);
    }

private:
    std::vector<std::string> m_log;
};

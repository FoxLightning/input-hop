#pragma once
#include <windows.h>
#include <atomic>
#include <functional>
#include <vector>

#include "Desktop.h"
#include "Link.h"

// Second computer: replays the received input and returns the mouse when the cursor goes back past the edge.
class GuestInput
{
public:
    // post sends a message to the computer with the mouse. The speed may change at any moment.
    GuestInput(Desktop& desktop, std::function<void(const Msg&)> post, const std::atomic<int>& speedPercent)
        : m_desktop(desktop), m_post(std::move(post)), m_speedPercent(speedPercent)
    {
    }

    void Handle(const Msg& msg);
    void ReleaseAll();

private:
    void Move(int32_t dx, int32_t dy);
    void Button(uint8_t index, bool down);
    void Key(const Msg& msg);
    void PlaceCursor(POINT p);
    void SendMouse(DWORD flags, DWORD data = 0, LONG x = 0, LONG y = 0);
    void SendKey(const Msg& key, bool down);

    Desktop& m_desktop;
    std::function<void(const Msg&)> m_post;
    const std::atomic<int>& m_speedPercent;
    double m_restX = 0, m_restY = 0;
    bool m_inside = false;
    Side m_returnSide = Side::Left;
    POINT m_pos{};
    ULONGLONG m_lastMove = 0;
    unsigned m_held = 0;
    std::vector<Msg> m_heldKeys;
};

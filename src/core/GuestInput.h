#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "Desktop.h"
#include "Message.h"

// Second computer: replays the received input and returns the mouse when the cursor goes back past the edge.
class GuestInput
{
public:
    // post sends a message to the computer with the mouse. The speed and swapCtrlAndWin may change at any moment.
    // swapCtrlAndWin: Ctrl works as Win (Command on a Mac) and the other way round.
    GuestInput(Desktop& desktop, std::function<void(const Msg&)> post, const std::atomic<int>& speedPercent,
               const std::atomic<bool>& swapCtrlAndWin)
        : m_desktop(desktop), m_post(std::move(post)), m_speedPercent(speedPercent), m_swapCtrlAndWin(swapCtrlAndWin)
    {
    }

    void Handle(const Msg& msg);
    void ReleaseAll();

private:
    void Move(int32_t dx, int32_t dy);
    void Button(uint8_t index, bool down);
    void Key(KeyUsage key, bool down);
    void EnterWithoutEdge();
    void PlaceCursor(ScreenPoint p, int32_t dx, int32_t dy);

    Desktop& m_desktop;
    std::function<void(const Msg&)> m_post;
    const std::atomic<int>& m_speedPercent;
    const std::atomic<bool>& m_swapCtrlAndWin;
    bool m_swapping = false;
    double m_restX = 0, m_restY = 0;
    bool m_inside = false;
    std::optional<Side> m_returnSide; // None: no edge returns the cursor.
    ScreenPoint m_pos{};
    bool m_placed = false; // m_pos is known.
    uint64_t m_lastMove = 0;
    unsigned m_held = 0;
    std::vector<KeyUsage> m_heldKeys;
};

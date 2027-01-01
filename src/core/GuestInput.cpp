#include "GuestInput.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "Screen.h"

void GuestInput::Handle(const Msg& msg)
{
    switch (msg.type)
    {
    case MsgType::Enter:
        if (msg.a > NoSide) return;
        m_inside = true;
        m_restX = m_restY = 0;
        if (msg.a == NoSide) return EnterWithoutEdge();
        m_returnSide = Opposite(static_cast<Side>(msg.a));
        PlaceCursor(EdgePoint(m_desktop, *m_returnSide, msg.x), 0, 0);
        break;
    case MsgType::Leave:
        ReleaseAll();
        m_inside = false;
        break;
    case MsgType::Move:
        if (m_inside) Move(msg.x, msg.y);
        break;
    case MsgType::Button:
        if (m_inside) Button(msg.a, msg.b != 0);
        break;
    case MsgType::Wheel:
        if (m_inside) m_desktop.TurnWheel(msg.x, msg.a != 0);
        break;
    case MsgType::Key:
        if (m_inside) Key(static_cast<KeyUsage>(msg.x), msg.b != 0);
        break;
    default: break;
    }
}

void GuestInput::EnterWithoutEdge()
{
    m_returnSide.reset();
    // Where it is now. If the system does not tell this: where it was, or in the middle.
    const ScreenRect all = m_desktop.VirtualScreen();
    ScreenPoint p = m_placed ? m_pos : ScreenPoint{std::midpoint(all.left, all.right), std::midpoint(all.top, all.bottom)};
    m_desktop.ReadCursor(p);
    PlaceCursor(ClampTo(p, m_desktop.MonitorRect(p)), 0, 0);
}

void GuestInput::PlaceCursor(ScreenPoint p, int32_t dx, int32_t dy)
{
    m_pos = p;
    m_placed = true;
    m_lastMove = m_desktop.NowMs();
    m_desktop.MoveCursor(p, dx, dy);
}

void GuestInput::Move(int32_t dx, int32_t dy)
{
    // A touchpad may have moved the cursor during the pause.
    if (m_desktop.NowMs() - m_lastMove > 100) m_desktop.ReadCursor(m_pos);

    const double speed = m_speedPercent / 100.0;
    m_restX += dx * speed;
    m_restY += dy * speed;
    const int32_t stepX = static_cast<int32_t>(std::trunc(m_restX)), stepY = static_cast<int32_t>(std::trunc(m_restY));
    m_restX -= stepX;
    m_restY -= stepY;
    if (!stepX && !stepY) return;

    ScreenPoint to{m_pos.x + stepX, m_pos.y + stepY};
    const bool towardsHost = m_returnSide == Side::Left  ? stepX < 0
                           : m_returnSide == Side::Right ? stepX > 0
                           : m_returnSide == Side::Top   ? stepY < 0
                                                         : stepY > 0;

    if (m_returnSide && towardsHost && !m_held && CrossesEdge(m_desktop, m_pos, to, *m_returnSide, INT32_MIN / 2))
    {
        ReleaseAll();
        m_inside = false;
        Msg leave;
        leave.type = MsgType::Leave;
        leave.x = EdgeRatio(m_desktop, to, *m_returnSide);
        m_post(leave);
        return;
    }
    if (!m_desktop.HasMonitor(to)) to = ClampTo(to, m_desktop.MonitorRect(to));
    PlaceCursor(to, stepX, stepY);
}

void GuestInput::Button(uint8_t index, bool down)
{
    if (index >= ButtonCount) return;

    const unsigned bit = 1u << index;
    if (!down && !(m_held & bit)) return;
    m_held = down ? m_held | bit : m_held & ~bit;
    m_desktop.PressButton(index, down);
}

void GuestInput::Key(KeyUsage key, bool down)
{
    if (!IsPossibleKey(key)) return;
    // Not while a key is held: it has to be released as the same key.
    if (m_heldKeys.empty()) m_swapping = m_swapCtrlAndWin;
    if (m_swapping) key = SwapCtrlAndWin(key);
    const auto held = std::ranges::find(m_heldKeys, key);
    if (down && held == m_heldKeys.end()) m_heldKeys.push_back(key);
    if (!down)
    {
        if (held == m_heldKeys.end()) return;
        m_heldKeys.erase(held);
    }
    // A press of a held key is the auto-repeat.
    m_desktop.PressKey(key, down);
}

void GuestInput::ReleaseAll()
{
    // The last pressed goes first, so that a held shortcut does not turn into a plain letter.
    while (!m_heldKeys.empty())
    {
        const KeyUsage key = m_heldKeys.back();
        m_heldKeys.pop_back();
        m_desktop.PressKey(key, false);
    }
    for (uint8_t i = 0; i < ButtonCount; ++i)
        if (m_held & (1u << i)) Button(i, false);
}

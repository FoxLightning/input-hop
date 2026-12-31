#include "GuestInput.h"

#include <algorithm>
#include <cmath>

#include "Screen.h"

void GuestInput::SendKey(const Msg& key, bool down)
{
    m_desktop.PressKey({.scan = key.x, .virtualCode = key.y, .extended = key.a != 0}, down);
}

void GuestInput::Handle(const Msg& msg)
{
    switch (msg.type)
    {
    case MsgType::Enter:
        if (msg.a > static_cast<uint8_t>(Side::Bottom)) return;
        m_returnSide = Opposite(static_cast<Side>(msg.a));
        m_inside = true;
        m_restX = m_restY = 0;
        PlaceCursor(EdgePoint(m_desktop, m_returnSide, msg.x));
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
        if (m_inside) Key(msg);
        break;
    default: break;
    }
}

void GuestInput::PlaceCursor(Point p)
{
    m_pos = p;
    m_lastMove = m_desktop.NowMs();
    m_desktop.MoveCursor(p);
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

    Point to{m_pos.x + stepX, m_pos.y + stepY};
    const bool towardsHost = m_returnSide == Side::Left  ? stepX < 0
                           : m_returnSide == Side::Right ? stepX > 0
                           : m_returnSide == Side::Top   ? stepY < 0
                                                         : stepY > 0;

    if (towardsHost && !m_held && CrossesEdge(m_desktop, m_pos, to, m_returnSide, INT32_MIN / 2))
    {
        ReleaseAll();
        m_inside = false;
        Msg leave;
        leave.type = MsgType::Leave;
        leave.x = EdgeRatio(m_desktop, to, m_returnSide);
        m_post(leave);
        return;
    }
    if (!m_desktop.HasMonitor(to)) to = ClampTo(to, m_desktop.MonitorRect(to));
    PlaceCursor(to);
}

void GuestInput::Button(uint8_t index, bool down)
{
    if (index >= ButtonCount) return;

    const unsigned bit = 1u << index;
    if (!down && !(m_held & bit)) return;
    m_held = down ? m_held | bit : m_held & ~bit;
    m_desktop.PressButton(index, down);
}

void GuestInput::Key(const Msg& msg)
{
    if (msg.x < 0 || msg.x > 0xFF || msg.y < 0 || msg.y > 0xFF) return;
    // The virtual code of a key can change while it is held, so the scan code is compared.
    const auto held =
        std::ranges::find_if(m_heldKeys, [&](const Msg& k) { return k.x == msg.x && k.a == msg.a && (msg.x || k.y == msg.y); });
    if (msg.b)
    {
        if (held == m_heldKeys.end()) m_heldKeys.push_back(msg);
        SendKey(msg, true);
    }
    else if (held != m_heldKeys.end())
    {
        SendKey(*held, false);
        m_heldKeys.erase(held);
    }
}

void GuestInput::ReleaseAll()
{
    for (const Msg& key : m_heldKeys) SendKey(key, false);
    m_heldKeys.clear();
    for (uint8_t i = 0; i < ButtonCount; ++i)
        if (m_held & (1u << i)) Button(i, false);
}

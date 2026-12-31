#include "GuestInput.h"

#include <algorithm>
#include <cmath>

#include "Screen.h"

namespace
{
// Rounding up lands on the exact pixel after Windows converts the value back.
LONG ToAbsolute(LONG pos, LONG origin, LONG size)
{
    return static_cast<LONG>((static_cast<long long>(pos - origin) * 65536 + size - 1) / size);
}
}

void GuestInput::SendMouse(DWORD flags, DWORD data, LONG x, LONG y)
{
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    in.mi.mouseData = data;
    in.mi.dx = x;
    in.mi.dy = y;
    m_desktop.Send(in);
}

void GuestInput::SendKey(const Msg& key, bool down)
{
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.dwFlags = (key.a ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
    in.ki.wScan = static_cast<WORD>(key.x);
    // The scan code makes the key follow this computer's layout. Pause and NumLock share one, and some media keys have none.
    if (key.x && key.y != VK_PAUSE && key.y != VK_NUMLOCK) in.ki.dwFlags |= KEYEVENTF_SCANCODE;
    else in.ki.wVk = static_cast<WORD>(key.y);
    m_desktop.Send(in);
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
        if (m_inside) SendMouse(msg.a ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL, static_cast<DWORD>(msg.x));
        break;
    case MsgType::Key:
        if (m_inside) Key(msg);
        break;
    default: break;
    }
}

void GuestInput::PlaceCursor(POINT p)
{
    m_pos = p;
    m_lastMove = m_desktop.NowMs();
    const RECT v = m_desktop.VirtualScreen();
    SendMouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, 0, ToAbsolute(p.x, v.left, v.right - v.left),
              ToAbsolute(p.y, v.top, v.bottom - v.top));
}

void GuestInput::Move(int32_t dx, int32_t dy)
{
    // A touchpad may have moved the cursor during the pause.
    if (m_desktop.NowMs() - m_lastMove > 100) m_desktop.ReadCursor(m_pos);

    const double speed = m_speedPercent / 100.0;
    m_restX += dx * speed;
    m_restY += dy * speed;
    const LONG stepX = static_cast<LONG>(std::trunc(m_restX)), stepY = static_cast<LONG>(std::trunc(m_restY));
    m_restX -= stepX;
    m_restY -= stepY;
    if (!stepX && !stepY) return;

    POINT to{m_pos.x + stepX, m_pos.y + stepY};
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
    // clang-format off
    static constexpr struct { DWORD down, up, data; } Map[] = {
        {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, 0},
        {MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, 0},
        {MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0},
        {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1},
        {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2},
    };
    // clang-format on
    if (index >= std::size(Map)) return;

    const unsigned bit = 1u << index;
    if (!down && !(m_held & bit)) return;
    m_held = down ? m_held | bit : m_held & ~bit;
    SendMouse(down ? Map[index].down : Map[index].up, Map[index].data);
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
    for (uint8_t i = 0; i < 5; ++i)
        if (m_held & (1u << i)) Button(i, false);
}

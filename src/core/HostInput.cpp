#include "HostInput.h"

#include "Screen.h"

namespace
{
constexpr int32_t CornerGuard = 40;
constexpr int32_t KeyHome = 0x24, KeyLeftCtrl = 0xA2, KeyRightCtrl = 0xA3, KeyLeftAlt = 0xA4, KeyRightAlt = 0xA5;
}

bool HostInput::TryEnter(Point from, Point to)
{
    const Side side = m_side;
    if (m_remote || !CrossesEdge(m_desktop, from, to, side, CornerGuard)) return false;
    if (m_capture.AnyButtonDown() || m_capture.CursorIsCaptured()) return false;
    Enter(EdgeRatio(m_desktop, to, side));
    return true;
}

void HostInput::Enter(int32_t ratio)
{
    m_remote = true;
    m_sentKeys.reset();
    m_ratio = ratio;
    m_capture.Hold();

    Msg msg;
    msg.type = MsgType::Enter;
    msg.a = static_cast<uint8_t>(m_side.load());
    msg.x = ratio;
    m_post(msg);
}

void HostInput::Leave(int32_t ratio)
{
    if (!m_remote) return;
    m_remote = false;
    m_capture.Release(EdgePoint(m_desktop, m_side, ratio));
}

void HostInput::Toggle()
{
    if (m_remote)
    {
        Msg leave;
        leave.type = MsgType::Leave;
        m_post(leave);
        Reset();
    }
    else if (!m_capture.AnyButtonDown())
    {
        Enter(EdgeScale / 2);
    }
}

void HostInput::Move(int32_t dx, int32_t dy)
{
    if (!dx && !dy) return;
    Msg msg;
    msg.type = MsgType::Move;
    msg.x = dx;
    msg.y = dy;
    m_post(msg);
}

void HostInput::Button(uint8_t index, bool down)
{
    Msg msg;
    msg.type = MsgType::Button;
    msg.a = index;
    msg.b = down ? 1 : 0;
    m_post(msg);
}

void HostInput::Wheel(int32_t delta, bool horizontal)
{
    Msg msg;
    msg.type = MsgType::Wheel;
    msg.a = horizontal ? 1 : 0;
    msg.x = delta;
    m_post(msg);
}

bool HostInput::Key(const KeyCode& key, bool down)
{
    if (key.virtualCode < 0 || key.virtualCode > 0xFF) return false;
    if (down && key.virtualCode == KeyHome && (m_sentKeys[KeyLeftCtrl] || m_sentKeys[KeyRightCtrl])
        && (m_sentKeys[KeyLeftAlt] || m_sentKeys[KeyRightAlt]))
        return true;

    m_sentKeys[static_cast<size_t>(key.virtualCode)] = down;
    Msg msg;
    msg.type = MsgType::Key;
    msg.a = key.extended ? 1 : 0;
    msg.b = down ? 1 : 0;
    msg.x = key.scan;
    msg.y = key.virtualCode;
    m_post(msg);
    return false;
}

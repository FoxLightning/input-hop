#include "HostInput.h"

#include <algorithm>

#include "Screen.h"

namespace
{
constexpr int32_t CornerGuard = 40;
}

bool HostInput::TryEnter(ScreenPoint from, ScreenPoint to)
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
    m_heldKeys.clear();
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

bool HostInput::Key(KeyUsage key, bool down)
{
    if (!IsPossibleKey(key)) return false;
    const auto held = [this](KeyUsage k) { return std::ranges::find(m_heldKeys, k) != m_heldKeys.end(); };
    if (down && key == KeyHome && (held(KeyLeftCtrl) || held(KeyRightCtrl)) && (held(KeyLeftAlt) || held(KeyRightAlt)))
        return true;

    if (!down) std::erase(m_heldKeys, key);
    else if (!held(key)) m_heldKeys.push_back(key);
    Msg msg;
    msg.type = MsgType::Key;
    msg.b = down ? 1 : 0;
    msg.x = static_cast<int32_t>(key);
    m_post(msg);
    return false;
}

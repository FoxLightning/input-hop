#include "HostInput.h"

#include <algorithm>
#include <utility>

#include "Screen.h"

namespace
{
constexpr int32_t CornerGuard = 40;
}

HostInput::Client* HostInput::Find(uint32_t connection)
{
    const auto it = std::ranges::find(m_clients, connection, &Client::connection);
    return it == m_clients.end() ? nullptr : &*it;
}

HostInput::Client* HostInput::FindAt(Side side)
{
    const auto it = std::ranges::find(m_clients, side, &Client::side);
    return it == m_clients.end() ? nullptr : &*it;
}

bool HostInput::HasManual() const
{
    return std::ranges::any_of(m_clients, [](const Client& client) { return !client.side; });
}

void HostInput::TellSides()
{
    std::vector<Side> sides;
    for (const Client& client : m_clients)
        if (client.side) sides.push_back(*client.side);
    std::ranges::sort(sides);
    m_capture.SetSides(sides);
}

void HostInput::Erase(const Client* client)
{
    if (!client) return;
    if (m_remote && client->connection == m_last)
    {
        SendLeave();
        Reset();
    }
    m_clients.erase(m_clients.begin() + (client - m_clients.data()));
}

void HostInput::Add(uint32_t connection, std::optional<Side> side, Post post)
{
    if (side) Erase(FindAt(*side));
    m_clients.push_back({connection, side, std::move(post)});
    TellSides();
}

void HostInput::Remove(uint32_t connection)
{
    const Client* const client = Find(connection);
    if (!client) return;
    Erase(client);
    TellSides();
}

void HostInput::Place(uint32_t connection, std::optional<Side> side)
{
    Client* const client = Find(connection);
    if (!client || client->side == side) return;
    if (Client* const other = side ? FindAt(*side) : nullptr) other->side = client->side;
    client->side = side;
    TellSides();
}

bool HostInput::TryEnter(ScreenPoint from, ScreenPoint to)
{
    if (m_remote) return false;
    for (const Client& client : m_clients)
    {
        if (!client.side || !CrossesEdge(m_desktop, from, to, *client.side, CornerGuard)) continue;
        if (m_capture.AnyButtonDown() || m_capture.CursorIsCaptured()) return false;
        Go(client, EdgeRatio(m_desktop, to, *client.side));
        return true;
    }
    return false;
}

bool HostInput::Enter(Side side, int32_t ratio)
{
    const Client* const client = FindAt(side);
    if (client) Go(*client, ratio);
    return client != nullptr;
}

// From this computer or from another client.
void HostInput::Go(const Client& client, int32_t ratio)
{
    if (m_remote)
    {
        SendLeave();
    }
    else
    {
        m_heldKeys.clear();
        m_shortcutKey = NoKey;
        if (client.side) m_left = EdgePoint(m_desktop, *client.side, ratio);
        else m_desktop.ReadCursor(m_left);
        m_capture.Hold();
    }
    m_remote = true;
    m_last = client.connection;

    Msg msg;
    msg.type = MsgType::Enter;
    msg.a = client.side ? static_cast<uint8_t>(*client.side) : NoSide;
    msg.x = ratio;
    Send(msg);
}

void HostInput::Return(ScreenPoint p)
{
    m_remote = false;
    // The screens may have changed since the cursor left.
    m_capture.Release(InsideMonitor(m_desktop, p));
}

void HostInput::Leave(uint32_t connection, int32_t ratio)
{
    if (!m_remote || connection != m_last) return;
    const Client* const client = Find(connection);
    Return(client->side ? EdgePoint(m_desktop, *client->side, ratio) : m_left);
}

void HostInput::Reset()
{
    if (m_remote) Return(m_left);
}

void HostInput::Toggle()
{
    if (m_remote)
    {
        SendLeave();
        Reset();
        return;
    }
    if (m_clients.empty() || m_capture.AnyButtonDown()) return;
    const Client* const last = Find(m_last);
    Go(last ? *last : m_clients.front(), EdgeScale / 2);
}

void HostInput::Switch(bool forward)
{
    std::vector<const Client*> manual;
    for (const Client& client : m_clients)
        if (!client.side) manual.push_back(&client);
    if (manual.empty() || (!m_remote && m_capture.AnyButtonDown())) return;

    const auto current = std::ranges::find(manual, m_last, &Client::connection);
    size_t next = forward ? 0 : manual.size() - 1;
    if (m_remote && current != manual.end())
    {
        if (manual.size() == 1) return;
        const size_t step = forward ? 1 : manual.size() - 1;
        next = (static_cast<size_t>(current - manual.begin()) + step) % manual.size();
    }
    Go(*manual[next], EdgeScale / 2);
}

void HostInput::Do(Shortcut shortcut)
{
    switch (shortcut)
    {
    case Shortcut::Toggle: Toggle(); break;
    case Shortcut::Next: Switch(true); break;
    case Shortcut::Previous: Switch(false); break;
    case Shortcut::None: break;
    }
}

void HostInput::Send(const Msg& msg)
{
    if (m_remote) Find(m_last)->post(msg);
}

void HostInput::SendLeave()
{
    Msg leave;
    leave.type = MsgType::Leave;
    Send(leave);
}

void HostInput::Move(int32_t dx, int32_t dy)
{
    if (!dx && !dy) return;
    Msg msg;
    msg.type = MsgType::Move;
    msg.x = dx;
    msg.y = dy;
    Send(msg);
}

void HostInput::Button(uint8_t index, bool down)
{
    Msg msg;
    msg.type = MsgType::Button;
    msg.a = index;
    msg.b = down ? 1 : 0;
    Send(msg);
}

void HostInput::Wheel(int32_t delta, bool horizontal)
{
    Msg msg;
    msg.type = MsgType::Wheel;
    msg.a = horizontal ? 1 : 0;
    msg.x = delta;
    Send(msg);
}

bool HostInput::Held(KeyUsage key) const { return std::ranges::find(m_heldKeys, key) != m_heldKeys.end(); }

void HostInput::HeldBefore(KeyUsage key, bool down)
{
    if (!down) std::erase(m_heldKeys, key);
    else if (!Held(key)) m_heldKeys.push_back(key);
}

Shortcut HostInput::Key(KeyUsage key, bool down)
{
    if (!IsPossibleKey(key)) return Shortcut::None;
    if (down && (Held(KeyLeftCtrl) || Held(KeyRightCtrl)) && (Held(KeyLeftAlt) || Held(KeyRightAlt)))
    {
        const Shortcut shortcut = key == KeyHome                      ? Shortcut::Toggle
                                : key == KeyPageDown && HasManual() ? Shortcut::Next
                                : key == KeyPageUp && HasManual()   ? Shortcut::Previous
                                                                      : Shortcut::None;
        if (shortcut != Shortcut::None)
        {
            // Not again for the auto-repeat.
            return std::exchange(m_shortcutKey, key) == key ? Shortcut::None : shortcut;
        }
    }

    if (!down && key == m_shortcutKey) m_shortcutKey = NoKey;
    HeldBefore(key, down);
    Msg msg;
    msg.type = MsgType::Key;
    msg.b = down ? 1 : 0;
    msg.x = static_cast<int32_t>(key);
    Send(msg);
    return Shortcut::None;
}

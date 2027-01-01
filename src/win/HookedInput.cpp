#include "HookedInput.h"

#include "WindowsKeys.h"

namespace
{
constexpr ULONGLONG StaleEventMs = 50;

bool IsNearer(POINT p, POINT a, POINT b)
{
    const auto dist = [p](POINT q)
    {
        const long long dx = p.x - q.x, dy = p.y - q.y;
        return dx * dx + dy * dy;
    };
    return dist(a) < dist(b);
}
}

void HookedInput::Start(HostInput& host)
{
    m_host = &host;
    m_shortcutKey = 0;
    m_unseen.clear();
}

void HookedInput::Hold(POINT park)
{
    m_parkSettled = false;
    m_heldBefore.clear();
    m_windows.ReadCursor(m_edge);
    m_park = park;
}

void HookedInput::Release(POINT p)
{
    m_edge = p;
    m_leftAt = m_windows.NowMs();
    // Only a shortcut may go on here with them, see Do. After an edge a missed release would make a shortcut of a plain key.
    m_unseen.clear();
}

bool HookedInput::Mouse(WPARAM message, const MSLLHOOKSTRUCT& e)
{
#ifndef INPUTHOP_TEST_BUILD
    if (e.flags & LLMHF_INJECTED) return false;
#endif

    if (!m_host->Remote())
    {
        if (message != WM_MOUSEMOVE) return false;
        // Windows calculates the coordinates before it calls the hook. An event calculated from the parking point
        // but delivered after the return would throw the cursor back to the center of the screen.
        if (m_windows.NowMs() - m_leftAt < StaleEventMs && IsNearer(e.pt, m_park, m_edge)) return true;

        POINT cur{};
        return m_windows.ReadCursor(cur) && m_host->TryEnter({cur.x, cur.y}, {e.pt.x, e.pt.y});
    }

    switch (message)
    {
    case WM_MOUSEMOVE: Move(e.pt); break;
    case WM_LBUTTONDOWN: m_host->Button(0, true); break;
    case WM_LBUTTONUP: m_host->Button(0, false); break;
    case WM_RBUTTONDOWN: m_host->Button(1, true); break;
    case WM_RBUTTONUP: m_host->Button(1, false); break;
    case WM_MBUTTONDOWN: m_host->Button(2, true); break;
    case WM_MBUTTONUP: m_host->Button(2, false); break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP: m_host->Button(HIWORD(e.mouseData) == XBUTTON2 ? 4 : 3, message == WM_XBUTTONDOWN); break;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: m_host->Wheel(static_cast<int16_t>(HIWORD(e.mouseData)), message == WM_MOUSEHWHEEL); break;
    }
    return true;
}

// The event is swallowed and the cursor stays in place, so the difference from it is the mouse movement.
void HookedInput::Move(POINT to)
{
    POINT cur{};
    if ((to.x == m_park.x && to.y == m_park.y) || !m_windows.ReadCursor(cur)) return;
    if (!m_parkSettled)
    {
        // The same race when leaving: the event was calculated from the screen edge.
        if (IsNearer(to, m_edge, m_park)) cur = m_edge;
        else m_parkSettled = true;
    }
    m_host->Move(to.x - cur.x, to.y - cur.y);
}

// Asks Windows: the hook does not see every release, for example that of the Ctrl in AltGr or of a key from another program.
void HookedInput::ForgetReleasedKeys()
{
    std::erase_if(m_heldBefore,
                  [this](const auto& held)
                  {
                      if (m_windows.IsHeld(held.first)) return false;
                      m_host->HeldBefore(held.second, false);
                      return true;
                  });
}

bool HookedInput::Key(const KBDLLHOOKSTRUCT& e, Shortcut& shortcut)
{
    shortcut = Shortcut::None;
    if ((e.flags & LLKHF_INJECTED) || e.vkCode > 255) return false;

    const bool down = !(e.flags & LLKHF_UP);
    if (e.vkCode == m_shortcutKey)
    {
        // The auto-repeat. Nobody needs it: here Windows, and on a client HostInput, would take it for a new shortcut.
        if (down) return true;
        m_shortcutKey = 0;
    }
    const bool here = !m_host->Remote();
    // Here Windows notices the shortcuts: RegisterHotKey. But not with Ctrl and Alt that it has not seen.
    if (here && m_unseen.empty()) return false;

    // Fake Ctrl and Shift that Windows adds to AltGr and the numeric keypad.
    const bool fake = e.scanCode > 0xFF;
    // The hook marks right Shift as extended, although no such scan code exists.
    const bool extended = (e.flags & LLKHF_EXTENDED) && e.vkCode != VK_RSHIFT;
    const KeyUsage key = UsageFromWindows(e.scanCode, extended, e.vkCode);
    // Before everything else: Windows may have seen the auto-repeat of such a key, and then it gets the release too.
    if (!down && !fake) m_unseen.erase(key);

    // Windows does not count swallowed presses. So if it sees the key as held, the key was pressed before the cursor left:
    // this computer needs the release, and nobody needs the auto-repeat.
    if (!here && m_windows.IsHeld(static_cast<int>(e.vkCode))) return down;

    // The second computer will add its own.
    if (fake) return !here;

    const bool modifier = key == KeyLeftCtrl || key == KeyRightCtrl || key == KeyLeftAlt || key == KeyRightAlt;
    if (down && modifier && !here) m_unseen.insert(key);
    ForgetReleasedKeys();
    shortcut = m_host->Key(key, down);
    if (shortcut != Shortcut::None) m_shortcutKey = e.vkCode;
    // Somebody is typing here. If a release was missed, for example on the lock screen, this ends it.
    else if (here && down && !modifier) m_unseen.clear();
    return !here || shortcut != Shortcut::None;
}

void HookedInput::Do(Shortcut shortcut)
{
    const bool wasHere = !m_host->Remote();
    // Ctrl and Alt may stay held for the next shortcut, but Release forgets them.
    const std::set<KeyUsage> unseen = m_unseen;
    m_host->Do(shortcut);
    m_unseen = unseen;
    if (!wasHere || !m_host->Remote()) return;
    for (const KeyUsage key : m_unseen) m_host->HeldBefore(key, true);
    // Ctrl and Alt are still held, and the hook does not pass them on: this computer has got them already.
    constexpr std::pair<int, KeyUsage> Modifiers[] = {
        {VK_LCONTROL, KeyLeftCtrl}, {VK_RCONTROL, KeyRightCtrl}, {VK_LMENU, KeyLeftAlt}, {VK_RMENU, KeyRightAlt}};
    for (const auto& [vk, key] : Modifiers)
    {
        if (!m_windows.IsHeld(vk)) continue;
        m_host->HeldBefore(key, true);
        m_heldBefore.emplace_back(vk, key);
    }
}

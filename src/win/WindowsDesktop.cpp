#include "WindowsDesktop.h"

#include "WindowsKeys.h"

namespace
{
// Rounding up lands on the exact pixel after Windows converts the value back.
LONG ToAbsolute(LONG pos, LONG origin, LONG size)
{
    return static_cast<LONG>((static_cast<long long>(pos - origin) * 65536 + size - 1) / size);
}

INPUT MouseInput(DWORD flags, DWORD data = 0, LONG x = 0, LONG y = 0)
{
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    in.mi.mouseData = data;
    in.mi.dx = x;
    in.mi.dy = y;
    return in;
}

void Send(INPUT in) { SendInput(1, &in, sizeof(in)); }
}

ScreenRect WindowsDesktop::VirtualScreen() const
{
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return {x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}

ScreenRect WindowsDesktop::MonitorRect(ScreenPoint p) const
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(MonitorFromPoint({p.x, p.y}, MONITOR_DEFAULTTONEAREST), &info);
    const RECT& r = info.rcMonitor;
    return {r.left, r.top, r.right, r.bottom};
}

bool WindowsDesktop::HasMonitor(ScreenPoint p) const { return MonitorFromPoint({p.x, p.y}, MONITOR_DEFAULTTONULL) != nullptr; }

void WindowsDesktop::ReadCursor(ScreenPoint& p) const
{
    if (POINT cursor; GetCursorPos(&cursor)) p = {cursor.x, cursor.y};
}

uint64_t WindowsDesktop::NowMs() const { return GetTickCount64(); }

void WindowsDesktop::MoveCursor(ScreenPoint p, int32_t /*dx*/, int32_t /*dy*/) { Send(CursorInput(p, VirtualScreen())); }

void WindowsDesktop::PressButton(uint8_t index, bool down) { Send(ButtonInput(index, down)); }

void WindowsDesktop::TurnWheel(int32_t delta, bool horizontal) { Send(WheelInput(delta, horizontal)); }

void WindowsDesktop::PressKey(KeyUsage key, bool down)
{
    if (WindowsFromUsage(key).scan) Send(KeyInput(key, down, GetAsyncKeyState(VK_CONTROL) < 0));
}

INPUT WindowsDesktop::CursorInput(ScreenPoint p, const ScreenRect& v)
{
    return MouseInput(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, 0,
                      ToAbsolute(p.x, v.left, v.right - v.left), ToAbsolute(p.y, v.top, v.bottom - v.top));
}

INPUT WindowsDesktop::ButtonInput(uint8_t index, bool down)
{
    // clang-format off
    static constexpr struct { DWORD down, up, data; } Map[ButtonCount] = {
        {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, 0},
        {MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, 0},
        {MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0},
        {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1},
        {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2},
    };
    // clang-format on
    return MouseInput(down ? Map[index].down : Map[index].up, Map[index].data);
}

INPUT WindowsDesktop::WheelInput(int32_t delta, bool horizontal)
{
    return MouseInput(horizontal ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL, static_cast<DWORD>(delta));
}

INPUT WindowsDesktop::KeyInput(KeyUsage usage, bool down, bool ctrlHeld)
{
    WindowsKey key = WindowsFromUsage(usage);
    // A real keyboard sends another code for Pause while Ctrl is held. Console programs know it as Ctrl+Break.
    if (key.virtualCode == VK_PAUSE && ctrlHeld) key = {.scan = 0x46, .extended = true, .virtualCode = VK_CANCEL};

    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.dwFlags = (key.extended ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
    in.ki.wScan = key.scan;
    // The scan code makes the key follow this computer's layout.
    if (key.virtualCode) in.ki.wVk = key.virtualCode;
    else in.ki.dwFlags |= KEYEVENTF_SCANCODE;
    return in;
}

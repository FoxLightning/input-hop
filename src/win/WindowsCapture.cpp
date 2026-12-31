#include "WindowsCapture.h"

#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <future>
#include <thread>

#include "WindowsDesktop.h"
#include "WindowsKeys.h"

namespace
{
constexpr UINT MsgEnter = WM_APP + 1;
constexpr UINT MsgLeave = WM_APP + 2;
constexpr int HotkeyToggle = 1;
constexpr ULONGLONG StaleEventMs = 50;

const WindowsDesktop g_desktop;
HostInput* g_host = nullptr;
std::thread g_thread;
DWORD g_threadId = 0;

// Everything below belongs to the hook thread only.
POINT g_park{};
POINT g_edge{};              // Where the cursor was before parking, or where it returned afterwards.
bool g_parkSettled = false;  // The first event calculated from the parking point has arrived.
ULONGLONG g_leftAt = 0;
HWND g_cover = nullptr;

bool IsNearer(POINT p, POINT a, POINT b)
{
    const auto dist = [p](POINT q)
    {
        const long long dx = p.x - q.x, dy = p.y - q.y;
        return dx * dx + dy * dy;
    };
    return dist(a) < dist(b);
}

LRESULT CALLBACK MouseHook(int code, WPARAM wParam, LPARAM lParam)
{
    const auto& e = *reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
#ifdef INPUTHOP_TEST_BUILD
    const bool ignore = false;
#else
    const bool ignore = code == HC_ACTION && (e.flags & LLMHF_INJECTED);
#endif
    if (code != HC_ACTION || ignore) return CallNextHookEx(nullptr, code, wParam, lParam);

    if (!g_host->Remote())
    {
        // Windows calculates the coordinates before it calls the hook. An event calculated from the parking point
        // but delivered after the return would throw the cursor back to the center of the screen.
        if (wParam == WM_MOUSEMOVE && GetTickCount64() - g_leftAt < StaleEventMs && IsNearer(e.pt, g_park, g_edge)) return 1;

        POINT cur;
        if (wParam == WM_MOUSEMOVE && GetCursorPos(&cur) && g_host->TryEnter({cur.x, cur.y}, {e.pt.x, e.pt.y})) return 1;
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    switch (wParam)
    {
    case WM_MOUSEMOVE:
    {
        // The event is swallowed and the cursor stays in place, so the difference from it is the mouse movement.
        POINT cur;
        if ((e.pt.x == g_park.x && e.pt.y == g_park.y) || !GetCursorPos(&cur)) break;
        if (!g_parkSettled)
        {
            // The same race when leaving: the event was calculated from the screen edge.
            if (IsNearer(e.pt, g_edge, g_park)) cur = g_edge;
            else g_parkSettled = true;
        }
        g_host->Move(e.pt.x - cur.x, e.pt.y - cur.y);
        break;
    }
    case WM_LBUTTONDOWN: g_host->Button(0, true); break;
    case WM_LBUTTONUP: g_host->Button(0, false); break;
    case WM_RBUTTONDOWN: g_host->Button(1, true); break;
    case WM_RBUTTONUP: g_host->Button(1, false); break;
    case WM_MBUTTONDOWN: g_host->Button(2, true); break;
    case WM_MBUTTONUP: g_host->Button(2, false); break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP: g_host->Button(HIWORD(e.mouseData) == XBUTTON2 ? 4 : 3, wParam == WM_XBUTTONDOWN); break;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: g_host->Wheel(static_cast<int16_t>(HIWORD(e.mouseData)), wParam == WM_MOUSEHWHEEL); break;
    }
    return 1;
}

LRESULT CALLBACK KeyboardHook(int code, WPARAM wParam, LPARAM lParam)
{
    const auto& e = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    if (code != HC_ACTION || !g_host->Remote() || (e.flags & LLKHF_INJECTED) || e.vkCode > 255)
        return CallNextHookEx(nullptr, code, wParam, lParam);

    // Windows does not count swallowed presses. So if it sees the key as held, the key was pressed before the cursor left:
    // this computer needs the release, and nobody needs the auto-repeat.
    const bool down = !(e.flags & LLKHF_UP);
    if (GetAsyncKeyState(static_cast<int>(e.vkCode)) & 0x8000) return down ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);

    // Fake Ctrl and Shift that Windows adds to AltGr and the numeric keypad. The second computer will add its own.
    if (e.scanCode > 0xFF) return 1;

    // The hook marks right Shift as extended, although no such scan code exists.
    const bool extended = (e.flags & LLKHF_EXTENDED) && e.vkCode != VK_RSHIFT;
    const KeyUsage key = UsageFromWindows(e.scanCode, extended, e.vkCode);
    // RegisterHotKey would not work here: Ctrl and Alt are swallowed.
    if (g_host->Key(key, down)) PostThreadMessageW(g_threadId, WM_HOTKEY, HotkeyToggle, 0);
    return 1;
}

// An almost transparent window under the parked cursor: its cursor is empty, so the arrow is not visible.
HWND CreateCover()
{
    static const HCURSOR blank = []
    {
        BYTE andMask[128], xorMask[128]{};
        std::ranges::fill(andMask, BYTE{0xFF});
        return CreateCursor(GetModuleHandleW(nullptr), 0, 0, 32, 32, andMask, xorMask);
    }();

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = blank;
    wc.lpszClassName = L"InputHopCover";
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
                                WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    if (hwnd) SetLayeredWindowAttributes(hwnd, 0, 1, LWA_ALPHA);
    return hwnd;
}

void ThreadMain(std::promise<bool> ready)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    g_threadId = GetCurrentThreadId();
    MSG m;
    PeekMessageW(&m, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    g_cover = CreateCover();
    timeBeginPeriod(1);
    RegisterHotKey(nullptr, HotkeyToggle, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_HOME);
    const HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, MouseHook, GetModuleHandleW(nullptr), 0);
    const HHOOK keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHook, GetModuleHandleW(nullptr), 0);
    const bool hooked = hook && keyboardHook;
    ready.set_value(hooked);

    while (hooked && GetMessageW(&m, nullptr, 0, 0) > 0)
    {
        if (m.hwnd == nullptr && m.message == MsgEnter)
        {
            if (!g_host->Remote()) continue;
            SetWindowPos(g_cover, HWND_TOPMOST, g_park.x - 50, g_park.y - 50, 100, 100, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetCursorPos(g_park.x, g_park.y);
        }
        else if (m.hwnd == nullptr && m.message == MsgLeave)
        {
            g_host->Leave(static_cast<int32_t>(m.lParam));
        }
        else if (m.hwnd == nullptr && m.message == WM_HOTKEY)
        {
            g_host->Toggle();
        }
        else
        {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }

    if (hook) UnhookWindowsHookEx(hook);
    if (keyboardHook) UnhookWindowsHookEx(keyboardHook);
    g_host->Reset();
    UnregisterHotKey(nullptr, HotkeyToggle);
    timeEndPeriod(1);
    if (g_cover) DestroyWindow(g_cover);
    g_cover = nullptr;
}
}

bool WindowsCapture::Start(HostInput& host)
{
    g_host = &host;
    std::promise<bool> ready;
    auto result = ready.get_future();
    g_thread = std::thread(ThreadMain, std::move(ready));
    return result.get();
}

void WindowsCapture::Stop()
{
    if (!g_thread.joinable()) return;
    PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
    g_thread.join();
}

void WindowsCapture::GuestLeft(int32_t ratio) { PostThreadMessageW(g_threadId, MsgLeave, 0, ratio); }

bool WindowsCapture::AnyButtonDown() const
{
    for (const int vk : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2})
        if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}

// The cursor is hidden or locked inside a window.
bool WindowsCapture::CursorIsCaptured() const
{
    CURSORINFO info{};
    info.cbSize = sizeof(info);
    if (GetCursorInfo(&info) && info.flags == 0) return true;

    RECT clip;
    const ScreenRect screen = g_desktop.VirtualScreen();
    return GetClipCursor(&clip)
        && (clip.left > screen.left || clip.top > screen.top || clip.right < screen.right || clip.bottom < screen.bottom);
}

void WindowsCapture::Hold()
{
    g_parkSettled = false;
    GetCursorPos(&g_edge);
    const ScreenRect m = g_desktop.MonitorRect({0, 0});
    g_park = {(m.left + m.right) / 2, (m.top + m.bottom) / 2};
    PostThreadMessageW(g_threadId, MsgEnter, 0, 0);
}

void WindowsCapture::Release(ScreenPoint p)
{
    ShowWindow(g_cover, SW_HIDE);
    g_edge = {p.x, p.y};
    g_leftAt = GetTickCount64();
    SetCursorPos(p.x, p.y);
}

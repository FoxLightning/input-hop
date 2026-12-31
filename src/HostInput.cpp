#include "HostInput.h"

#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <bitset>
#include <future>
#include <thread>

#include "Screen.h"

namespace
{
constexpr UINT MsgEnter = WM_APP + 1;
constexpr UINT MsgLeave = WM_APP + 2;
constexpr int HotkeyToggle = 1;
constexpr LONG CornerGuard = 40;
constexpr ULONGLONG StaleEventMs = 50;

const WindowsDesktop g_desktop;
Link* g_link = nullptr;
const std::atomic<Side>* g_side = nullptr;
std::thread g_thread;
DWORD g_threadId = 0;

// Everything below belongs to the hook thread only.
bool g_remote = false;
POINT g_park{};
POINT g_edge{};              // Where the cursor was before parking, or where it returned afterwards.
bool g_parkSettled = false;  // The first event calculated from the parking point has arrived.
ULONGLONG g_leftAt = 0;
int32_t g_edgeRatio = 0;
HWND g_cover = nullptr;
std::bitset<256> g_sentKeys;  // Virtual codes of the keys currently held on the second computer.

bool IsNearer(POINT p, POINT a, POINT b)
{
    const auto dist = [p](POINT q)
    {
        const long long dx = p.x - q.x, dy = p.y - q.y;
        return dx * dx + dy * dy;
    };
    return dist(a) < dist(b);
}

bool AnyButtonDown()
{
    for (const int vk : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2})
        if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}

// A game or an editor viewport holds the mouse: the cursor is hidden or locked inside a window.
bool CursorIsCaptured()
{
    CURSORINFO info{};
    info.cbSize = sizeof(info);
    if (GetCursorInfo(&info) && info.flags == 0) return true;

    RECT clip;
    const RECT screen = g_desktop.VirtualScreen();
    return GetClipCursor(&clip)
        && (clip.left > screen.left || clip.top > screen.top || clip.right < screen.right || clip.bottom < screen.bottom);
}

void EnterRemote(int32_t ratio)
{
    g_remote = true;
    g_parkSettled = false;
    g_sentKeys.reset();
    g_edgeRatio = ratio;
    GetCursorPos(&g_edge);
    const RECT m = g_desktop.MonitorRect({0, 0});
    g_park = {(m.left + m.right) / 2, (m.top + m.bottom) / 2};

    Msg msg;
    msg.type = MsgType::Enter;
    msg.a = static_cast<uint8_t>(g_side->load());
    msg.x = ratio;
    g_link->Post(msg);
    PostThreadMessageW(g_threadId, MsgEnter, 0, 0);
}

void LeaveRemote(int32_t ratio)
{
    if (!g_remote) return;
    g_remote = false;
    ShowWindow(g_cover, SW_HIDE);
    g_edge = EdgePoint(g_desktop, *g_side, ratio);
    g_leftAt = GetTickCount64();
    SetCursorPos(g_edge.x, g_edge.y);
}

void PostButton(uint8_t index, bool down)
{
    Msg msg;
    msg.type = MsgType::Button;
    msg.a = index;
    msg.b = down ? 1 : 0;
    g_link->Post(msg);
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

    if (!g_remote)
    {
        // Windows calculates the coordinates before it calls the hook. An event calculated from the parking point
        // but delivered after the return would throw the cursor back to the center of the screen.
        if (wParam == WM_MOUSEMOVE && GetTickCount64() - g_leftAt < StaleEventMs && IsNearer(e.pt, g_park, g_edge)) return 1;

        POINT cur;
        if (wParam == WM_MOUSEMOVE && GetCursorPos(&cur) && CrossesEdge(g_desktop, cur, e.pt, *g_side, CornerGuard)
            && !AnyButtonDown() && !CursorIsCaptured())
        {
            EnterRemote(EdgeRatio(g_desktop, e.pt, *g_side));
            return 1;
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    Msg msg;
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
        msg.type = MsgType::Move;
        msg.x = e.pt.x - cur.x;
        msg.y = e.pt.y - cur.y;
        if (msg.x || msg.y) g_link->Post(msg);
        break;
    }
    case WM_LBUTTONDOWN: PostButton(0, true); break;
    case WM_LBUTTONUP: PostButton(0, false); break;
    case WM_RBUTTONDOWN: PostButton(1, true); break;
    case WM_RBUTTONUP: PostButton(1, false); break;
    case WM_MBUTTONDOWN: PostButton(2, true); break;
    case WM_MBUTTONUP: PostButton(2, false); break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP: PostButton(HIWORD(e.mouseData) == XBUTTON2 ? 4 : 3, wParam == WM_XBUTTONDOWN); break;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        msg.type = MsgType::Wheel;
        msg.a = wParam == WM_MOUSEHWHEEL ? 1 : 0;
        msg.x = static_cast<int16_t>(HIWORD(e.mouseData));
        g_link->Post(msg);
        break;
    }
    return 1;
}

LRESULT CALLBACK KeyboardHook(int code, WPARAM wParam, LPARAM lParam)
{
    const auto& e = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    if (code != HC_ACTION || !g_remote || (e.flags & LLKHF_INJECTED) || e.vkCode > 255)
        return CallNextHookEx(nullptr, code, wParam, lParam);

    // Windows does not count swallowed presses. So if it sees the key as held, the key was pressed before the cursor left:
    // this computer needs the release, and nobody needs the auto-repeat.
    const bool down = !(e.flags & LLKHF_UP);
    if (GetAsyncKeyState(static_cast<int>(e.vkCode)) & 0x8000) return down ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);

    // Fake Ctrl and Shift that Windows adds to AltGr and the numeric keypad. The second computer will add its own.
    if (e.scanCode > 0xFF) return 1;

    // RegisterHotKey would not work here: Ctrl and Alt are swallowed.
    if (down && e.vkCode == VK_HOME && (g_sentKeys[VK_LCONTROL] || g_sentKeys[VK_RCONTROL])
        && (g_sentKeys[VK_LMENU] || g_sentKeys[VK_RMENU]))
    {
        PostThreadMessageW(g_threadId, WM_HOTKEY, HotkeyToggle, 0);
        return 1;
    }

    g_sentKeys[e.vkCode] = down;
    Msg msg;
    msg.type = MsgType::Key;
    // The hook marks right Shift as extended, although no such scan code exists.
    msg.a = (e.flags & LLKHF_EXTENDED) && e.vkCode != VK_RSHIFT ? 1 : 0;
    msg.b = down ? 1 : 0;
    msg.x = static_cast<int32_t>(e.scanCode);
    msg.y = static_cast<int32_t>(e.vkCode);
    g_link->Post(msg);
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

    g_remote = false;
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
            if (!g_remote) continue;
            SetWindowPos(g_cover, HWND_TOPMOST, g_park.x - 50, g_park.y - 50, 100, 100, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetCursorPos(g_park.x, g_park.y);
        }
        else if (m.hwnd == nullptr && m.message == MsgLeave)
        {
            LeaveRemote(static_cast<int32_t>(m.lParam));
        }
        else if (m.hwnd == nullptr && m.message == WM_HOTKEY)
        {
            if (g_remote)
            {
                Msg leave;
                leave.type = MsgType::Leave;
                g_link->Post(leave);
                LeaveRemote(g_edgeRatio);
            }
            else if (!AnyButtonDown())
            {
                EnterRemote(EdgeScale / 2);
            }
        }
        else
        {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }

    if (hook) UnhookWindowsHookEx(hook);
    if (keyboardHook) UnhookWindowsHookEx(keyboardHook);
    LeaveRemote(g_edgeRatio);
    UnregisterHotKey(nullptr, HotkeyToggle);
    timeEndPeriod(1);
    if (g_cover) DestroyWindow(g_cover);
    g_cover = nullptr;
}
}

bool HostInput::Start(Link& link, const std::atomic<Side>& side)
{
    g_link = &link;
    g_side = &side;
    std::promise<bool> ready;
    auto result = ready.get_future();
    g_thread = std::thread(ThreadMain, std::move(ready));
    return result.get();
}

void HostInput::Stop()
{
    if (!g_thread.joinable()) return;
    PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
    g_thread.join();
}

void HostInput::OnGuestLeave(int32_t ratio) { PostThreadMessageW(g_threadId, MsgLeave, 0, ratio); }

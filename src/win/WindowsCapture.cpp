#include "WindowsCapture.h"

#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "HookedInput.h"
#include "WindowsDesktop.h"

namespace
{
constexpr UINT MsgEnter = WM_APP + 1;
constexpr UINT MsgTasks = WM_APP + 2;

class Windows final : public HookedInput::State
{
public:
    bool ReadCursor(POINT& p) const override { return GetCursorPos(&p) != FALSE; }
    [[nodiscard]] bool IsHeld(int virtualCode) const override { return (GetAsyncKeyState(virtualCode) & 0x8000) != 0; }
    [[nodiscard]] ULONGLONG NowMs() const override { return GetTickCount64(); }
};

const WindowsDesktop g_desktop;
const Windows g_windows;
HostInput* g_host = nullptr;
std::thread g_thread;
DWORD g_threadId = 0;

std::mutex g_tasksMutex;
std::vector<std::function<void()>> g_tasks;
bool g_takesTasks = false; // Between Start and Stop.

// Everything below belongs to the hook thread only.
HookedInput g_input{g_windows};
bool g_switchKeys = false; // Ctrl+Alt+Page Up and Page Down are registered.
HWND g_cover = nullptr;

LRESULT CALLBACK MouseHook(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && g_input.Mouse(wParam, *reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam))) return 1;
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK KeyboardHook(int code, WPARAM wParam, LPARAM lParam)
{
    Shortcut shortcut = Shortcut::None;
    const bool swallow = code == HC_ACTION && g_input.Key(*reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam), shortcut);
    if (shortcut != Shortcut::None) PostThreadMessageW(g_threadId, WM_HOTKEY, static_cast<WPARAM>(shortcut), 0);
    return swallow ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);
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

void RunTasks()
{
    std::vector<std::function<void()>> tasks;
    {
        const std::scoped_lock lock(g_tasksMutex);
        tasks.swap(g_tasks);
    }
    for (const auto& task : tasks) task();
}

void Register(Shortcut shortcut, UINT vk)
{
    RegisterHotKey(nullptr, static_cast<int>(shortcut), MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, vk);
}

void Unregister(Shortcut shortcut) { UnregisterHotKey(nullptr, static_cast<int>(shortcut)); }

// Other programs keep Page Up and Page Down while there is no client that needs them.
void UpdateSwitchKeys(bool needed)
{
    if (needed == std::exchange(g_switchKeys, needed)) return;
    if (needed)
    {
        Register(Shortcut::Next, VK_NEXT);
        Register(Shortcut::Previous, VK_PRIOR);
    }
    else
    {
        Unregister(Shortcut::Next);
        Unregister(Shortcut::Previous);
    }
}

void ThreadMain(std::promise<bool> ready)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    g_threadId = GetCurrentThreadId();
    g_input.Start(*g_host);
    MSG m;
    PeekMessageW(&m, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    g_cover = CreateCover();
    timeBeginPeriod(1);
    Register(Shortcut::Toggle, VK_HOME);
    UpdateSwitchKeys(g_host->HasManual());
    const HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, MouseHook, GetModuleHandleW(nullptr), 0);
    const HHOOK keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHook, GetModuleHandleW(nullptr), 0);
    const bool hooked = hook && keyboardHook;
    ready.set_value(hooked);

    while (hooked && GetMessageW(&m, nullptr, 0, 0) > 0)
    {
        if (m.hwnd == nullptr && m.message == MsgEnter)
        {
            if (!g_host->Remote()) continue;
            const POINT park = g_input.Park();
            SetWindowPos(g_cover, HWND_TOPMOST, park.x - 50, park.y - 50, 100, 100, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetCursorPos(park.x, park.y);
        }
        else if (m.hwnd == nullptr && m.message == MsgTasks)
        {
            RunTasks();
        }
        else if (m.hwnd == nullptr && m.message == WM_HOTKEY)
        {
            g_input.Do(static_cast<Shortcut>(m.wParam));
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
    Unregister(Shortcut::Toggle);
    UpdateSwitchKeys(false);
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
    if (!result.get()) return false;
    const std::scoped_lock lock(g_tasksMutex);
    g_takesTasks = true;
    return true;
}

void WindowsCapture::Stop()
{
    if (!g_thread.joinable()) return;
    {
        const std::scoped_lock lock(g_tasksMutex);
        g_takesTasks = false;
    }
    PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
    g_thread.join();
    g_threadId = 0;
    g_tasks.clear();
}

void WindowsCapture::SetSides(const std::vector<Side>& /*sides*/)
{
    // Before Start there is no such thread yet, and it looks for itself when it begins.
    if (GetCurrentThreadId() == g_threadId) UpdateSwitchKeys(g_host->HasManual());
}

void WindowsCapture::Run(std::function<void()> task)
{
    const std::scoped_lock lock(g_tasksMutex);
    if (!g_takesTasks) return;
    g_tasks.push_back(std::move(task));
    PostThreadMessageW(g_threadId, MsgTasks, 0, 0);
}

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
    const ScreenRect m = g_desktop.MonitorRect({0, 0});
    g_input.Hold({(m.left + m.right) / 2, (m.top + m.bottom) / 2});
    PostThreadMessageW(g_threadId, MsgEnter, 0, 0);
}

void WindowsCapture::Release(ScreenPoint p)
{
    ShowWindow(g_cover, SW_HIDE);
    g_input.Release({p.x, p.y});
    SetCursorPos(p.x, p.y);
}

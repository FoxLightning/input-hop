#include "WindowsClipboard.h"

#include <shellapi.h>
#include <cwchar>
#include <string_view>
#include <utility>

#include "WindowsPromise.h"

namespace fs = std::filesystem;

namespace
{
constexpr wchar_t ClassName[] = L"InputHopClipboard";
constexpr UINT MsgPut = WM_APP + 1, MsgRenew = WM_APP + 2;
constexpr UINT_PTR PutTimer = 1, LookTimer = 2;
// For one copy Windows often tells about several changes, with up to 0.1 s between them.
constexpr UINT QuietMs = 200;
// Another program has the clipboard open. Usually only for a moment, but it may also take longer.
constexpr UINT RetryMs = 20, SlowRetryMs = 250;
constexpr int MaxTries = 50;
// A program that is busy may still answer. The other computer gives up after five seconds without a word.
constexpr int MaxReadTries = 200;

UINT NextTry(int& tries) { return ++tries < MaxTries ? RetryMs : SlowRetryMs; }

// A program that hangs would hold us for up to 30 seconds, with the clipboard open for everybody.
bool OwnerHangs()
{
    HWND owner = GetClipboardOwner();
    return owner && IsHungAppWindow(owner);
}

// The clipboard has to be open.
std::vector<fs::path> CopiedFiles()
{
    std::vector<fs::path> files;
    auto* const drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
    if (!drop) return files;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i)
    {
        // May be longer than MAX_PATH.
        std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
        DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size() + 1));
        files.emplace_back(std::move(path));
    }
    return files;
}

// Otherwise Windows does not open paths that are longer than 260 characters.
fs::path WithoutLimit(const fs::path& path)
{
    const std::wstring text = path.wstring();
    if (text.starts_with(LR"(\\?\)")) return path;
    if (text.starts_with(LR"(\\)")) return LR"(\\?\UNC\)" + text.substr(2);
    return LR"(\\?\)" + text;
}
}

WindowsClipboard::WindowsClipboard(const fs::path& folder) : m_folder(WithoutLimit(folder))
{
    std::promise<void> ready;
    const std::future<void> done = ready.get_future();
    m_thread = std::thread([this, &ready] { Run(ready); });
    done.wait();
}

WindowsClipboard::~WindowsClipboard()
{
    Post(WM_CLOSE);
    m_thread.join();
}

void WindowsClipboard::Run(std::promise<void>& ready)
{
    const bool ole = SUCCEEDED(OleInitialize(nullptr));
    WNDCLASSW wc{};
    wc.lpfnWndProc = Procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = ClassName;
    RegisterClassW(&wc);
    if (ole) m_window = CreateWindowExW(0, ClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
    m_seen = GetClipboardSequenceNumber();
    if (m_window) AddClipboardFormatListener(m_window);
    ready.set_value();

    MSG msg;
    while (m_window && GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    if (m_waiting) m_waiting->Release();
    LetGo();
    if (ole) OleUninitialize();
}

LRESULT CALLBACK WindowsClipboard::Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    auto* const self = reinterpret_cast<WindowsClipboard*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message)
    {
    case MsgPut: self->Prepare(); return 0;
    case MsgRenew: self->Renew(reinterpret_cast<const IDataObject*>(lParam)); return 0;
    case WM_CLIPBOARDUPDATE:
        self->m_lookTries = 0;
        SetTimer(window, LookTimer, QuietMs, nullptr);
        return 0;
    case WM_TIMER:
        KillTimer(window, wParam);
        if (wParam == PutTimer) self->TryPut();
        if (wParam == LookTimer) self->Look();
        return 0;
    case WM_CLOSE:
        RemoveClipboardFormatListener(window);
        self->TakeAway();
        DestroyWindow(window);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(window, message, wParam, lParam);
    }
}

// Without a window the message would go to the calling thread.
void WindowsClipboard::Post(UINT message) const
{
    if (m_window) PostMessageW(m_window, message, 0, 0);
}

// What another computer has copied.

void WindowsClipboard::Offer(const CopyInfo& info, GetCopy get)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_next = {info, std::move(get)};
    }
    Post(MsgPut);
}

void WindowsClipboard::Withdraw()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_next = {{}, {}};
    }
    Post(MsgPut);
}

// Our promise is not in the clipboard any more. Its last reference may delete thousands of files, and nobody can paste anything
// while this thread is busy. Every thread may release it.
void WindowsClipboard::LetGo()
{
    if (m_current) std::thread([object = std::exchange(m_current, nullptr)] { object->Release(); }).detach();
}

// S_FALSE means no, so SUCCEEDED would be wrong here.
bool WindowsClipboard::IsOurs() const { return m_current && OleIsCurrentClipboard(m_current) == S_OK; }

void WindowsClipboard::Prepare()
{
    std::optional<Next> next;
    {
        const std::scoped_lock lock(m_mutex);
        next = std::exchange(m_next, std::nullopt);
    }
    // Something newer has come, and that message was for both.
    if (!next) return;
    if (m_waiting) m_waiting->Release();
    m_waiting = nullptr;
    m_putTries = 0;
    m_promised.reset();
    if (!next->get) return TakeAway();
    m_promised = std::move(next);
    m_waiting = Make();
    TryPut();
}

// The promise may live longer than this window: a program keeps it as long as it wants to. So only its number goes along.
IDataObject* WindowsClipboard::Make() const
{
    return MakePromise(m_promised->info, m_promised->get, [window = m_window](IDataObject* outdated)
                       { PostMessageW(window, MsgRenew, 0, reinterpret_cast<LPARAM>(outdated)); });
}

// The same copy, but for the next paste it has the files as they are now.
void WindowsClipboard::Renew(const IDataObject* outdated)
{
    if (outdated != m_current || m_waiting || !m_promised || !IsOurs()) return;
    m_putTries = 0;
    m_waiting = Make();
    TryPut();
}

void WindowsClipboard::TryPut()
{
    if (!m_waiting) return;
    // Somebody has just copied something here: Look comes in a moment.
    if (GetClipboardSequenceNumber() != m_seen && !IsClipboardFormatAvailable(OwnClipboardFormat()))
    {
        m_waiting->Release();
        m_waiting = nullptr;
        SetTimer(m_window, LookTimer, QuietMs, nullptr);
        return;
    }
    // Nothing is fetched by this.
    if (SUCCEEDED(OleSetClipboard(m_waiting)))
    {
        LetGo();
        m_current = std::exchange(m_waiting, nullptr);
        // Somebody may have copied something in this very moment. Then it is not ours any more, and Look has to find it.
        const DWORD now = GetClipboardSequenceNumber();
        if (IsOurs()) m_seen = now;
        return;
    }
    // Another program has the clipboard open, perhaps because it waits for the old promise. Not Sleep: this thread has to answer
    // then, otherwise both would wait for each other.
    SetTimer(m_window, PutTimer, NextTry(m_putTries), nullptr);
}

// Never OleFlushClipboard: it fetches everything. What somebody else has copied stays.
void WindowsClipboard::TakeAway()
{
    for (int i = 0; i < MaxTries / 2 && IsOurs() && FAILED(OleSetClipboard(nullptr)); ++i)
    {
        MsgWaitForMultipleObjectsEx(0, nullptr, RetryMs, QS_SENDMESSAGE, 0);
        MSG msg;
        // Answers the messages that were sent, and leaves the posted ones.
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
    if (IsOurs()) return;
    LetGo();
    // Nobody has copied anything: this was the end of our promise.
    if (!CountClipboardFormats()) m_seen = GetClipboardSequenceNumber();
}

// What somebody has copied on this computer.

void WindowsClipboard::Watch(std::function<void(const CopyInfo&)> onCopy)
{
    const std::scoped_lock lock(m_copyMutex);
    m_onCopy = std::move(onCopy);
    m_watching = true;
    m_seen = GetClipboardSequenceNumber();
}

void WindowsClipboard::Unwatch()
{
    m_watching = false;
    const std::scoped_lock lock(m_copyMutex);
    m_onCopy = {};
}

void WindowsClipboard::Look()
{
    const DWORD now = GetClipboardSequenceNumber();
    if (now == m_seen) return;
    CopyInfo info;
    if (IsClipboardFormatAvailable(OwnClipboardFormat()) || IsOurs())
    {
        m_seen = now;
        return;
    }
    LetGo();
    if (IsClipboardFormatAvailable(CF_HDROP))
    {
        const std::unique_lock open(m_openMutex, std::try_to_lock);
        // Only for their number.
        if (!open || OwnerHangs() || !OpenClipboard(m_window))
        {
            SetTimer(m_window, LookTimer, NextTry(m_lookTries), nullptr);
            return;
        }
        const size_t count = CopiedFiles().size();
        // The program may have made the list only now, and that counts as a change.
        m_seen = GetClipboardSequenceNumber();
        CloseClipboard();
        if (count) info = {CopyKind::Files, static_cast<uint16_t>(count < UINT16_MAX ? count : UINT16_MAX)};
    }
    else
    {
        m_seen = now;
        if (IsClipboardFormatAvailable(CF_UNICODETEXT)) info = {CopyKind::Text, 1};
        else info.count = CountClipboardFormats() ? 1 : 0;
    }
    const std::scoped_lock lock(m_copyMutex);
    if (m_onCopy) m_onCopy(info);
}

// On the thread of a connection, so it may wait. False if something else has been copied. Needs m_openMutex.
bool WindowsClipboard::OpenForReading() const
{
    for (int i = 0; i < MaxReadTries && m_watching; ++i)
    {
        if (GetClipboardSequenceNumber() != m_seen) return false;
        if (!OwnerHangs() && OpenClipboard(m_window)) return true;
        Sleep(RetryMs);
    }
    return false;
}

std::optional<std::string> WindowsClipboard::ReadText()
{
    const std::scoped_lock open(m_openMutex);
    if (!OpenForReading()) return {};
    std::optional<std::string> text;
    if (const HANDLE memory = GetClipboardData(CF_UNICODETEXT))
    {
        if (const auto* const start = static_cast<const wchar_t*>(GlobalLock(memory)))
        {
            // The zero at the end may be missing.
            const std::wstring_view wide(start, wcsnlen(start, GlobalSize(memory) / sizeof(wchar_t)));
            const auto size = static_cast<int>(wide.size());
            std::string out(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, start, size, nullptr, 0, nullptr, nullptr)),
                            '\0');
            WideCharToMultiByte(CP_UTF8, 0, start, size, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
            std::erase(out, '\r');
            text = std::move(out);
            GlobalUnlock(memory);
        }
    }
    // A program may have made the text only now, and that counts as a change. But it is no new copy.
    m_seen = GetClipboardSequenceNumber();
    CloseClipboard();
    return text;
}

std::vector<fs::path> WindowsClipboard::ReadFiles()
{
    const std::scoped_lock open(m_openMutex);
    if (!OpenForReading()) return {};
    std::vector<fs::path> files = CopiedFiles();
    m_seen = GetClipboardSequenceNumber();
    CloseClipboard();
    for (fs::path& file : files) file = WithoutLimit(file);
    return files;
}

// They are there twice after a paste to the same disk. And Windows itself gets into trouble on a disk that is full.
bool WindowsClipboard::KeepsFiles(uint64_t size, uint64_t others) const
{
    constexpr uint64_t Small = 64 << 20, Rest = 1 << 30;
    std::error_code error;
    const fs::space_info space = fs::space(m_folder, error);
    const uint64_t available = space.available - std::min<uint64_t>(space.available, others);
    return error || (available / 2 >= size && (size < Small || available - 2 * size >= Rest));
}

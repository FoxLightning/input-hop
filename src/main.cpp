#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "Bridge.h"
#include "Hotspot.h"
#include "SystemProxy.h"
#include "resource.h"

namespace
{
constexpr UINT WM_APP_STATUS = WM_APP + 10;
constexpr UINT WM_APP_TRAY = WM_APP + 11;
constexpr UINT WM_APP_HOTSPOT = WM_APP + 12;
constexpr wchar_t AppName[] = L"InputHop";
constexpr wchar_t WindowClass[] = L"InputHopWindow";
constexpr wchar_t RunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr int ClientWidth = 440, ClientHeight = 464;
constexpr UINT_PTR PingTimer = 1;

// clang-format off
enum ControlId
{
    IdRoleHost = 100, IdRoleGuest, IdCodeLabel, IdCode, IdNewCode, IdSideLabel, IdSide, IdNameLabel, IdNames,
    IdAddressLabel, IdAddress, IdSpeedLabel, IdSpeed, IdSpeedPercent, IdAutostart, IdStart, IdStatus, IdHint,
    IdTrayOpen, IdTrayExit, IdPing, IdHotspot, IdHotspotInfo
};
// clang-format on

struct ControlDef
{
    int id;
    const wchar_t* cls;
    const wchar_t* text;
    DWORD style;
    int x, y, w, h;
    int role; // 0 - always, 1 - only the computer with the mouse, 2 - only the second one
};

// clang-format off
const ControlDef Controls[] = {
    {IdRoleHost, L"BUTTON", L"The mouse is connected to this computer", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 16, 14, 408, 22, 0},
    {IdRoleGuest, L"BUTTON", L"This is the second computer", BS_AUTORADIOBUTTON, 16, 38, 408, 22, 0},

    {IdCodeLabel, L"STATIC", L"Pairing code (the same on both computers):", WS_GROUP, 16, 76, 408, 18, 0},
    {IdCode, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_UPPERCASE, 16, 96, 290, 24, 0},
    {IdNewCode, L"BUTTON", L"New code", WS_TABSTOP, 314, 95, 110, 26, 1},

    {IdSideLabel, L"STATIC", L"The second computer is:", 0, 16, 137, 160, 18, 1},
    {IdSide, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 180, 133, 126, 140, 1},
    {IdNameLabel, L"STATIC", L"On the second computer, enter one of these addresses:", 0, 16, 172, 408, 18, 1},
    {IdNames, L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 16, 192, 408, 24, 1},
    {IdHotspot, L"BUTTON", L"Create a Wi-Fi network for the second computer", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 224, 408, 22, 1},
    {IdHotspotInfo, L"STATIC", L"", SS_NOPREFIX, 16, 248, 408, 34, 1},

    {IdAddressLabel, L"STATIC", L"Address of the computer with the mouse:", 0, 16, 134, 408, 18, 2},
    {IdAddress, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 16, 154, 290, 24, 2},
    {IdSpeedLabel, L"STATIC", L"Cursor speed:", 0, 16, 195, 120, 18, 2},
    {IdSpeed, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_NUMBER, 140, 192, 50, 24, 2},
    {IdSpeedPercent, L"STATIC", L"%", 0, 196, 195, 20, 18, 2},

    {IdAutostart, L"BUTTON", L"Start with Windows", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 288, 408, 22, 0},
    {IdStart, L"BUTTON", L"Start", BS_DEFPUSHBUTTON | WS_TABSTOP, 16, 322, 130, 32, 0},
    {IdStatus, L"STATIC", L"", 0, 160, 322, 264, 34, 0},
    {IdPing, L"STATIC", L"", 0, 16, 360, 408, 18, 0},
    {IdHint, L"STATIC",
     L"Ctrl+Alt+Home on the computer with the mouse switches it manually.\r\n"
     L"Closing the window leaves the program running in the tray. To exit, right-click its icon.",
     0, 16, 384, 408, 66, 0},
};
// clang-format on

HINSTANCE g_instance;
HWND g_window;
HFONT g_font;
NOTIFYICONDATAW g_tray{};
UINT g_taskbarCreated;
Bridge* g_bridge;
Hotspot* g_hotspot;
Key256 g_master; // Key of the running g_bridge.
bool g_pingAnswered;

HWND Ctl(int id) { return GetDlgItem(g_window, id); }

std::wstring GetText(int id)
{
    std::wstring s(static_cast<size_t>(GetWindowTextLengthW(Ctl(id))) + 1, L'\0');
    s.resize(static_cast<size_t>(GetWindowTextW(Ctl(id), s.data(), static_cast<int>(s.size()))));
    const auto first = s.find_first_not_of(L" \t");
    return first == std::wstring::npos ? L"" : s.substr(first, s.find_last_not_of(L" \t") - first + 1);
}

std::wstring SettingsPath()
{
    static const std::wstring path = []
    {
        PWSTR dir = nullptr;
        std::wstring p;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &dir))) p = dir;
        CoTaskMemFree(dir);
        p += L"\\" + std::wstring(AppName);
        CreateDirectoryW(p.c_str(), nullptr);
        return p + L"\\settings.ini";
    }();
    return path;
}

Settings LoadSettings()
{
    const auto read = [](const wchar_t* key, const wchar_t* fallback)
    {
        wchar_t buf[256];
        GetPrivateProfileStringW(AppName, key, fallback, buf, 256, SettingsPath().c_str());
        return std::wstring(buf);
    };
    Settings s;
    s.isHost = read(L"role", L"host") == L"host";
    s.side = static_cast<Side>(std::clamp(_wtoi(read(L"side", L"0").c_str()), 0, 3));
    s.code = read(L"code", L"");
    s.address = read(L"address", L"");
    s.speedPercent = std::clamp(_wtoi(read(L"speed", L"100").c_str()), 10, 500);
    s.hotspot = read(L"hotspot", L"0") == L"1";
    return s;
}

void SaveSettings(const Settings& s)
{
    const auto write = [](const wchar_t* key, const std::wstring& value)
    { WritePrivateProfileStringW(AppName, key, value.c_str(), SettingsPath().c_str()); };
    write(L"role", s.isHost ? L"host" : L"guest");
    write(L"side", std::to_wstring(static_cast<int>(s.side)));
    write(L"code", s.code);
    write(L"address", s.address);
    write(L"speed", std::to_wstring(s.speedPercent));
    write(L"hotspot", s.hotspot ? L"1" : L"0");
}

bool AutostartEnabled()
{
    return RegGetValueW(HKEY_CURRENT_USER, RunKey, AppName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void SetAutostart(bool enable)
{
    if (!enable)
    {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, RunKey, AppName);
        return;
    }
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --tray";
    RegSetKeyValueW(HKEY_CURRENT_USER, RunKey, AppName, REG_SZ, cmd.c_str(),
                    static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
}

// The program used to have another name. Moves its settings and autostart over once.
void ImportOldName()
{
    constexpr wchar_t OldName[] = L"MouseBridge";
    const std::wstring path = SettingsPath();
    std::wstring oldPath = path;
    oldPath.replace(oldPath.rfind(AppName), std::size(AppName) - 1, OldName);
    wchar_t section[2048];
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES
        && GetPrivateProfileSectionW(OldName, section, ARRAYSIZE(section), oldPath.c_str()))
        WritePrivateProfileSectionW(AppName, section, path.c_str());

    if (RegDeleteKeyValueW(HKEY_CURRENT_USER, RunKey, OldName) == ERROR_SUCCESS) SetAutostart(true);
}

// Only adapters with a gateway: this leaves out the virtual networks of WSL, Hyper-V and VirtualBox.
std::wstring LocalAddresses()
{
    std::wstring out;
    ULONG size = 32 * 1024;
    std::vector<uint8_t> buf(size);
    auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    constexpr ULONG Flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST;
    ULONG error = GetAdaptersAddresses(AF_INET, Flags, nullptr, list, &size);
    if (error == ERROR_BUFFER_OVERFLOW)
    {
        buf.resize(size);
        list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        error = GetAdaptersAddresses(AF_INET, Flags, nullptr, list, &size);
    }
    if (error == NO_ERROR)
    {
        for (const auto* a = list; a; a = a->Next)
        {
            if (a->OperStatus != IfOperStatusUp || !a->FirstGatewayAddress) continue;
            for (const auto* u = a->FirstUnicastAddress; u; u = u->Next)
            {
                wchar_t ip[INET_ADDRSTRLEN]{};
                InetNtopW(AF_INET, &reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr, ip, INET_ADDRSTRLEN);
                out += std::wstring(ip) + L"   ";
            }
        }
    }
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(name, &len)) out += name;
    return out;
}

const wchar_t* StatusText(Status s)
{
    switch (s)
    {
    case Status::Waiting: return L"Waiting for the second computer...";
    case Status::Connecting: return L"Connecting...";
    case Status::Connected: return L"Connected. Move the cursor past the screen edge.";
    case Status::WrongVersion: return L"Different InputHop versions. Install the same one on both computers.";
    case Status::WrongCode: return L"The codes on the two computers do not match.";
    case Status::HostNotFound: return L"No computer with this name. Try its IP address.";
    case Status::Unreachable: return L"No connection. Check the address, network and firewall.";
    case Status::PortBusy: return L"Port 45871 is used by another program.";
    case Status::HookFailed: return L"Windows did not allow capturing the mouse and keyboard.";
    default: return L"Stopped.";
    }
}

void ShowPing()
{
    const PingStats p = g_bridge->TakePing();
    if (!p.count)
    {
        SetWindowTextW(Ctl(IdPing), g_pingAnswered ? L"Ping: no reply in the last second"
                                                   : L"Ping: no reply. Update InputHop on the second computer.");
        return;
    }
    g_pingAnswered = true;
    const auto ms = [](uint32_t us)
    {
        const uint32_t tenths = (us + 50) / 100;
        return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10);
    };
    SetWindowTextW(
        Ctl(IdPing),
        (L"Ping: " + ms(p.lastUs) + L" ms. Last second: average " + ms(p.averageUs) + L", maximum " + ms(p.maxUs)).c_str());
}

void ShowStatus(Status s)
{
    KillTimer(g_window, PingTimer);
    g_pingAnswered = false;
    SetWindowTextW(Ctl(IdPing), L"");
    if (s == Status::Connected) SetTimer(g_window, PingTimer, 1000, nullptr);

    SetWindowTextW(Ctl(IdStatus), StatusText(s));
    g_tray.uFlags = NIF_TIP;
    lstrcpynW(g_tray.szTip, (std::wstring(AppName) + L": " + StatusText(s)).c_str(), ARRAYSIZE(g_tray.szTip));
    Shell_NotifyIconW(NIM_MODIFY, &g_tray);
}

void AddTrayIcon()
{
    g_tray.cbSize = sizeof(g_tray);
    g_tray.hWnd = g_window;
    g_tray.uID = 1;
    g_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_tray.uCallbackMessage = WM_APP_TRAY;
    g_tray.hIcon = LoadIconW(g_instance, MAKEINTRESOURCEW(IDI_APP));
    if (!g_tray.szTip[0]) lstrcpynW(g_tray.szTip, AppName, ARRAYSIZE(g_tray.szTip));
    Shell_NotifyIconW(NIM_ADD, &g_tray);
}

bool HostSelected() { return Button_GetCheck(Ctl(IdRoleHost)) == BST_CHECKED; }
bool HotspotChecked() { return Button_GetCheck(Ctl(IdHotspot)) == BST_CHECKED; }

void UpdateHotspot()
{
    const bool on = g_bridge->Running() && HostSelected() && HotspotChecked();
    g_hotspot->Set(on ? DeriveWifiPassword(g_master) : std::wstring());
}

void UpdateControls()
{
    const bool host = HostSelected(), running = g_bridge->Running();
    for (const auto& c : Controls)
    {
        if (c.role) ShowWindow(Ctl(c.id), (c.role == 1) == host ? SW_SHOW : SW_HIDE);
        if (c.id != IdStart && c.id != IdAutostart && c.id != IdStatus && c.id != IdPing && c.id != IdHint && c.id != IdNames
            && c.id != IdHotspot && c.id != IdHotspotInfo)
            EnableWindow(Ctl(c.id), !running);
    }
    SendMessageW(Ctl(IdCode), EM_SETREADONLY, host, 0);
    if (host) EnableWindow(Ctl(IdCode), TRUE);
    SetWindowTextW(Ctl(IdStart), running ? L"Stop" : L"Start");
}

void Layout(UINT dpi)
{
    const auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    HFONT old = g_font;
    g_font = CreateFontW(-px(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    for (const auto& c : Controls)
    {
        SetWindowPos(Ctl(c.id), nullptr, px(c.x), px(c.y), px(c.w), px(c.h), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(Ctl(c.id), WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    }
    if (old) DeleteObject(old);
}

void ShowMainWindow()
{
    SetWindowTextW(Ctl(IdNames), LocalAddresses().c_str());
    ShowWindow(g_window, SW_SHOWNORMAL);
    SetForegroundWindow(g_window);
}

void StartBridge()
{
    Settings s;
    s.isHost = HostSelected();
    s.side = static_cast<Side>(std::max(0, ComboBox_GetCurSel(Ctl(IdSide))));
    s.code = GetText(IdCode);
    s.address = GetText(IdAddress);
    s.speedPercent = std::clamp(_wtoi(GetText(IdSpeed).c_str()), 10, 500);
    s.hotspot = HotspotChecked();
    SetWindowTextW(Ctl(IdSpeed), std::to_wstring(s.speedPercent).c_str());

    const auto fail = [&](const wchar_t* text, int focus)
    {
        // At Windows startup and from the tray menu the window is hidden.
        ShowMainWindow();
        MessageBoxW(g_window, text, AppName, MB_ICONINFORMATION);
        SetFocus(Ctl(focus));
    };
    const std::string code = NormalizePairingCode(s.code);
    if (code.empty())
        return fail(L"Enter the pairing code from the computer with the mouse: 14 letters and digits.\n\n"
                    L"If the code there is shorter, update InputHop on that computer.",
                    IdCode);
    if (!s.isHost && s.address.empty()) return fail(L"Enter the address of the computer with the mouse.", IdAddress);

    if (!DeriveMasterKey(code, g_master)) return;
    SaveSettings(s);
    g_bridge->Start(s, g_master);
    UpdateHotspot();
    UpdateControls();
}

void ShowTrayMenu()
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IdTrayOpen, L"Open");
    AppendMenuW(menu, MF_STRING, IdStart, g_bridge->Running() ? L"Stop" : L"Start");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IdTrayExit, L"Exit");
    SetMenuDefaultItem(menu, IdTrayOpen, FALSE);
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_window);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, p.x, p.y, 0, g_window, nullptr);
    DestroyMenu(menu);
}

void CreateControls()
{
    for (const auto& c : Controls)
        CreateWindowExW(0, c.cls, c.text, WS_CHILD | (c.role ? 0 : WS_VISIBLE) | c.style, 0, 0, 10, 10, g_window,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(c.id)), g_instance, nullptr);

    for (const wchar_t* side : {L"on the right", L"on the left", L"above", L"below"}) ComboBox_AddString(Ctl(IdSide), side);

    Settings s = LoadSettings();
    if (s.isHost && NormalizePairingCode(s.code).empty()) s.code = GeneratePairingCode();
    CheckRadioButton(g_window, IdRoleHost, IdRoleGuest, s.isHost ? IdRoleHost : IdRoleGuest);
    ComboBox_SetCurSel(Ctl(IdSide), static_cast<int>(s.side));
    SetWindowTextW(Ctl(IdCode), s.code.c_str());
    SetWindowTextW(Ctl(IdAddress), s.address.c_str());
    SetWindowTextW(Ctl(IdSpeed), std::to_wstring(s.speedPercent).c_str());
    SetWindowTextW(Ctl(IdNames), LocalAddresses().c_str());
    Button_SetCheck(Ctl(IdHotspot), s.hotspot ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(Ctl(IdAutostart), AutostartEnabled() ? BST_CHECKED : BST_UNCHECKED);
    ShowStatus(Status::Stopped);
}

void OnCommand(int id)
{
    switch (id)
    {
    case IdRoleHost:
        if (NormalizePairingCode(GetText(IdCode)).empty()) SetWindowTextW(Ctl(IdCode), GeneratePairingCode().c_str());
        UpdateControls();
        break;
    case IdRoleGuest:
        // A code created here does not fit the second computer: it needs the code from the computer with the mouse.
        SetWindowTextW(Ctl(IdCode), LoadSettings().isHost ? L"" : LoadSettings().code.c_str());
        UpdateControls();
        break;
    case IdNewCode: SetWindowTextW(Ctl(IdCode), GeneratePairingCode().c_str()); break;
    case IdAutostart: SetAutostart(Button_GetCheck(Ctl(IdAutostart)) == BST_CHECKED); break;
    case IdHotspot:
    {
        Settings s = LoadSettings();
        s.hotspot = HotspotChecked();
        SaveSettings(s);
        UpdateHotspot();
        break;
    }
    case IdStart:
        if (g_bridge->Running())
        {
            g_bridge->Stop();
            UpdateHotspot();
            UpdateControls();
        }
        else
        {
            StartBridge();
        }
        break;
    case IdTrayOpen: ShowMainWindow(); break;
    case IdTrayExit: DestroyWindow(g_window); break;
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == g_taskbarCreated && msg != 0)
    {
        AddTrayIcon();
        return 0;
    }
    switch (msg)
    {
    case WM_COMMAND:
        if (HIWORD(wParam) == BN_CLICKED) OnCommand(LOWORD(wParam));
        return 0;
    case WM_APP_STATUS: ShowStatus(static_cast<Status>(wParam)); return 0;
    case WM_APP_HOTSPOT: SetWindowTextW(Ctl(IdHotspotInfo), g_hotspot->Text().c_str()); return 0;
    case WM_TIMER:
        if (wParam == PingTimer) ShowPing();
        return 0;
    case WM_APP_TRAY:
        if (lParam == WM_LBUTTONUP) ShowMainWindow();
        else if (lParam == WM_RBUTTONUP) ShowTrayMenu();
        return 0;
    case WM_DPICHANGED:
    {
        const RECT& r = *reinterpret_cast<const RECT*>(lParam);
        Layout(HIWORD(wParam));
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    case WM_CLOSE:
        if (g_bridge->Running()) ShowWindow(hwnd, SW_HIDE);
        else DestroyWindow(hwnd);
        return 0;
    case WM_ENDSESSION:
        // When Windows shuts down, the window is not destroyed, but the held keys and the hotspot must be released.
        if (wParam)
        {
            g_bridge->Stop();
            g_hotspot->Stop();
        }
        return 0;
    case WM_DESTROY:
        g_bridge->Stop();
        Shell_NotifyIconW(NIM_DELETE, &g_tray);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmdLine, int)
{
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\InputHop.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (HWND other = FindWindowW(WindowClass, nullptr)) PostMessageW(other, WM_COMMAND, IdTrayOpen, 0);
        return 0;
    }

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    const INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    SystemProxy::Restore();
    ImportOldName();

    g_instance = instance;
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    Bridge bridge([](Status s) { PostMessageW(g_window, WM_APP_STATUS, static_cast<WPARAM>(s), 0); });
    g_bridge = &bridge;
    Hotspot hotspot([] { PostMessageW(g_window, WM_APP_HOTSPOT, 0, 0); });
    g_hotspot = &hotspot;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = WindowClass;
    RegisterClassExW(&wc);

    constexpr DWORD Style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    g_window = CreateWindowExW(WS_EX_CONTROLPARENT, WindowClass, AppName, Style, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr,
                               nullptr, instance, nullptr);
    if (!g_window) return 1;

    AddTrayIcon();
    CreateControls();
    const UINT dpi = GetDpiForWindow(g_window);
    RECT r{0, 0, MulDiv(ClientWidth, static_cast<int>(dpi), 96), MulDiv(ClientHeight, static_cast<int>(dpi), 96)};
    AdjustWindowRectExForDpi(&r, Style, FALSE, WS_EX_CONTROLPARENT, dpi);
    SetWindowPos(g_window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    Layout(dpi);
    UpdateControls();

    if (std::wstring(cmdLine).find(L"--tray") != std::wstring::npos) StartBridge();
    else ShowMainWindow();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (IsDialogMessageW(g_window, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    hotspot.Stop(); // Before the next InputHop can start.
    WSACleanup();
    CloseHandle(single);
    return 0;
}

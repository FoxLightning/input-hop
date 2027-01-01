#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Bridge.h"
#include "Texts.h"
#include "WindowsCapture.h"
#include "WindowsDesktop.h"
#include "resource.h"

namespace
{
constexpr UINT WM_APP_STATUS = WM_APP + 10;
constexpr UINT WM_APP_TRAY = WM_APP + 11;
constexpr UINT WM_APP_CLIENTS = WM_APP + 12;
constexpr wchar_t AppName[] = L"InputHop";
constexpr wchar_t WindowClass[] = L"InputHopWindow";
constexpr wchar_t RunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr DWORD WindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
constexpr int ClientWidth = 440, ClientHeight = 376; // Without the rows of the clients.
constexpr UINT_PTR PingTimer = 1;

// clang-format off
enum ControlId
{
    IdRoleHost = 100, IdRoleGuest, IdCodeLabel, IdCode, IdNewCode, IdNameLabel, IdName,
    IdAddressLabel, IdAddress, IdStart, IdSettings, IdStatus, IdHint,
    IdTrayOpen, IdTrayExit, IdPing, // Another version may be running and gets IdTrayOpen: add new ones only after it.
    IdIpLabel, IdIp, IdClients,
    IdRows = 1000 // The parts of the first row, then those of the second one, and so on.
};
// clang-format on

struct ControlDef
{
    int id;
    const wchar_t* cls;
    const wchar_t* text;
    DWORD style;
    int x, y, w, h;
    int role; // 0 - always, 1 - only the host, 2 - only the client
};

// clang-format off
const ControlDef Controls[] = {
    {IdRoleHost, L"BUTTON", L"Host: the mouse and keyboard are connected here", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 16, 14, 408, 22, 0},
    {IdRoleGuest, L"BUTTON", L"Client: controlled from the host", BS_AUTORADIOBUTTON, 16, 38, 408, 22, 0},

    {IdCodeLabel, L"STATIC", L"Pairing code (the same on both computers):", WS_GROUP, 16, 76, 408, 18, 0},
    {IdCode, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_UPPERCASE, 16, 96, 262, 24, 0},
    {IdNewCode, L"BUTTON", L"Generate new code", WS_TABSTOP, 286, 95, 138, 26, 1},

    {IdIpLabel, L"STATIC", L"Current IP:", 0, 16, 137, 80, 18, 1},
    {IdIp, L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 100, 134, 324, 24, 1},
    {IdNameLabel, L"STATIC", L"Current ID:", 0, 16, 169, 80, 18, 1},
    {IdName, L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 100, 166, 324, 24, 1},

    {IdAddressLabel, L"STATIC", L"Input host ID or IP:", 0, 16, 134, 408, 18, 2},
    {IdAddress, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 16, 154, 262, 24, 2},

    {IdStart, L"BUTTON", L"Start", BS_DEFPUSHBUTTON | WS_TABSTOP, 16, 206, 130, 32, 0},
    {IdSettings, L"BUTTON", L"Settings...", WS_TABSTOP, 154, 206, 110, 32, 0},
    {IdStatus, L"STATIC", L"", 0, 16, 250, 408, 18, 0},
    {IdPing, L"STATIC", L"", 0, 16, 270, 408, 18, 2},
    {IdClients, L"STATIC", L"", 0, 16, 274, 408, 18, 1},
    {IdHint, L"STATIC",
     L"Ctrl+Alt+Home on the host switches between the computers.\r\n"
     L"Closing the window leaves the program running in the tray. To exit, right-click its icon.",
     0, 16, 296, 408, 66, 0},
};

// A client in the list. Here id is the part, and y counts from the top of the row.
enum RowPart { RowName, RowPosition, RowStatus, RowStop, RowSettings, RowParts };
const ControlDef RowControls[RowParts] = {
    {RowName, L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS, 16, 2, 146, 17, 1},
    {RowPosition, L"STATIC", L"", 0, 16, 19, 146, 17, 1},
    {RowStatus, L"STATIC", L"", 0, 168, 11, 118, 18, 1},
    {RowStop, L"BUTTON", L"", WS_TABSTOP, 292, 5, 52, 28, 1},
    {RowSettings, L"BUTTON", L"Settings...", WS_TABSTOP, 350, 5, 74, 28, 1},
};
// clang-format on
constexpr int RowsTop = 296, RowHeight = 40;
// The window must fit on the screen. The others appear when one of these is forgotten.
constexpr size_t MaxRows = 8;

struct Row
{
    ClientId id{};
    PingStats ping;
};

HINSTANCE g_instance;
HWND g_window;
HFONT g_font;
NOTIFYICONDATAW g_tray{};
UINT g_taskbarCreated;
Bridge* g_bridge;
std::vector<Row> g_rows;

HWND Ctl(int id) { return GetDlgItem(g_window, id); }
int RowId(size_t row, int part) { return IdRows + static_cast<int>(row) * RowParts + part; }

std::wstring GetText(int id)
{
    std::wstring s(static_cast<size_t>(GetWindowTextLengthW(Ctl(id))) + 1, L'\0');
    s.resize(static_cast<size_t>(GetWindowTextW(Ctl(id), s.data(), static_cast<int>(s.size()))));
    const auto first = s.find_first_not_of(L" \t");
    return first == std::wstring::npos ? L"" : s.substr(first, s.find_last_not_of(L" \t") - first + 1);
}

// Only if it is another one: otherwise it would flicker every second.
void SetText(int id, const std::wstring& text)
{
    if (GetText(id) != text) SetWindowTextW(Ctl(id), text.c_str());
}

std::wstring NameOf(const KnownClient& client)
{
    // In UTF-16 it is never longer than in UTF-8.
    wchar_t name[MaxNameSize];
    const int size = MultiByteToWideChar(CP_UTF8, 0, client.name.data(), static_cast<int>(client.name.size()), name,
                                         static_cast<int>(MaxNameSize));
    return size > 0 ? std::wstring(name, static_cast<size_t>(size)) : UnnamedText;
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

class IniStore final : public SettingsStore
{
public:
    [[nodiscard]] std::wstring Read(const wchar_t* name) const override
    {
        wchar_t buf[256];
        GetPrivateProfileStringW(AppName, name, L"", buf, 256, SettingsPath().c_str());
        return buf;
    }
    void Write(const wchar_t* name, const std::wstring& text) override
    {
        WritePrivateProfileStringW(AppName, name, text.c_str(), SettingsPath().c_str());
    }
};
IniStore g_store;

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

// Only adapters with a gateway: this leaves out the virtual networks of WSL, Hyper-V and VirtualBox.
std::wstring LocalIps()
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
                if (!out.empty()) out += L"   ";
                out += ip;
            }
        }
    }
    return out;
}

std::wstring ComputerName()
{
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
    return GetComputerNameW(name, &len) ? name : L"";
}

bool HostSelected() { return Button_GetCheck(Ctl(IdRoleHost)) == BST_CHECKED; }

void ShowStatus(Status s)
{
    KillTimer(g_window, PingTimer);
    SetWindowTextW(Ctl(IdPing), L"");
    if (s == Status::Connected) SetTimer(g_window, PingTimer, 1000, nullptr);

    const wchar_t* text = StatusText(s);
    SetWindowTextW(Ctl(IdStatus), text);
    g_tray.uFlags = NIF_TIP;
    lstrcpynW(g_tray.szTip, (std::wstring(AppName) + L": " + text).c_str(), ARRAYSIZE(g_tray.szTip));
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

void CreateControl(const ControlDef& c, int id)
{
    CreateWindowExW(0, c.cls, c.text, WS_CHILD | (c.role ? 0 : WS_VISIBLE) | c.style, 0, 0, 10, 10, g_window,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_instance, nullptr);
}

// The controls below the list move down, and the window grows.
void Layout(UINT dpi)
{
    const auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    HFONT old = g_font;
    g_font = CreateFontW(-px(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    const auto place = [px](const ControlDef& c, int id, int y)
    {
        SetWindowPos(Ctl(id), nullptr, px(c.x), px(y + c.y), px(c.w), px(c.h), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(Ctl(id), WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    };
    const int listHeight = HostSelected() ? static_cast<int>(g_rows.size()) * RowHeight : 0;
    for (const auto& c : Controls) place(c, c.id, c.id == IdHint ? listHeight : 0);
    for (size_t row = 0; row < g_rows.size(); ++row)
        for (const auto& c : RowControls) place(c, RowId(row, c.id), RowsTop + static_cast<int>(row) * RowHeight);
    if (old) DeleteObject(old);

    RECT r{0, 0, px(ClientWidth), px(ClientHeight + listHeight)};
    AdjustWindowRectExForDpi(&r, WindowStyle, FALSE, WS_EX_CONTROLPARENT, dpi);
    SetWindowPos(g_window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void ShowClients()
{
    std::vector<ClientState> clients = g_bridge->Host().Clients();
    clients.resize(std::min(clients.size(), MaxRows));
    const size_t before = g_rows.size();
    for (; g_rows.size() < clients.size(); g_rows.emplace_back())
        for (const auto& c : RowControls) CreateControl(c, RowId(g_rows.size(), c.id));
    for (; g_rows.size() > clients.size(); g_rows.pop_back())
        for (const auto& c : RowControls) DestroyWindow(Ctl(RowId(g_rows.size() - 1, c.id)));

    const bool host = HostSelected();
    for (size_t i = 0; i < clients.size(); ++i)
    {
        const ClientState& c = clients[i];
        if (g_rows[i].id != c.client.id) g_rows[i] = {c.client.id, {}};
        SetText(RowId(i, RowName), NameOf(c.client));
        SetText(RowId(i, RowPosition), PositionText(c.client.side));
        SetText(RowId(i, RowStatus), ClientText(c, g_rows[i].ping, true));
        SetText(RowId(i, RowStop), StartText(true, !c.client.stopped));
        for (const auto& part : RowControls) ShowWindow(Ctl(RowId(i, part.id)), host ? SW_SHOW : SW_HIDE);
    }
    SetText(IdClients, ClientsTitle(clients.empty()));
    if (before == clients.size()) return;
    // The focus may have been on a button that is gone.
    if (GetForegroundWindow() == g_window && !IsChild(g_window, GetFocus())) SetFocus(Ctl(IdStart));
    Layout(GetDpiForWindow(g_window));
}

void MeasurePing()
{
    if (!HostSelected()) return SetText(IdPing, PingText(g_bridge->TakePing()));
    for (Row& row : g_rows) row.ping = g_bridge->Host().TakePing(row.id);
    ShowClients();
}

void UpdateControls()
{
    const bool host = HostSelected(), running = g_bridge->Running();
    for (const auto& c : Controls)
        if (c.role) ShowWindow(Ctl(c.id), (c.role == 1) == host ? SW_SHOW : SW_HIDE);
    for (const int id : {IdRoleHost, IdRoleGuest, IdCodeLabel, IdCode, IdNewCode, IdAddressLabel, IdAddress})
        EnableWindow(Ctl(id), !running);
    SendMessageW(Ctl(IdCode), EM_SETREADONLY, host, 0);
    if (host) EnableWindow(Ctl(IdCode), TRUE);
    SetWindowTextW(Ctl(IdStart), StartText(host, running));
    ShowClients();
    Layout(GetDpiForWindow(g_window));
}

void ShowMainWindow()
{
    SetWindowTextW(Ctl(IdIp), LocalIps().c_str());
    SetWindowTextW(Ctl(IdName), ComputerName().c_str());
    ShowWindow(g_window, SW_SHOWNORMAL);
    // While a dialog is open, the main window is disabled: show the dialog.
    SetForegroundWindow(GetLastActivePopup(g_window));
}

void StartBridge()
{
    Settings s = LoadSettings(g_store);
    s.isHost = HostSelected();
    s.code = GetText(IdCode);
    s.address = GetText(IdAddress);

    if (const Missing missing = FindMissing(s); missing != Missing::Nothing)
    {
        // At Windows startup and from the tray menu the window is hidden.
        ShowMainWindow();
        MessageBoxW(g_window, MissingText(missing), AppName, MB_ICONINFORMATION);
        SetFocus(Ctl(missing == Missing::Code ? IdCode : IdAddress));
        return;
    }

    Key256 master;
    if (!DeriveMasterKey(NormalizePairingCode(s.code), master)) return;
    SaveSettings(g_store, s);
    g_bridge->Start(s, master);
    UpdateControls();
}

void ShowTrayMenu()
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IdTrayOpen, L"Open");
    AppendMenuW(menu, MF_STRING, IdStart, StartText(HostSelected(), g_bridge->Running()));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IdTrayExit, L"Exit");
    SetMenuDefaultItem(menu, IdTrayOpen, FALSE);
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_window);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, p.x, p.y, 0, g_window, nullptr);
    DestroyMenu(menu);
}

INT_PTR CALLBACK SettingsProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM)
{
    if (msg == WM_INITDIALOG)
    {
        const Settings s = LoadSettings(g_store);
        SetDlgItemInt(dlg, IDC_SPEED, static_cast<UINT>(s.speedPercent), FALSE);
        CheckDlgButton(dlg, IDC_SWAP, s.swapCtrlAndWin ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_AUTOSTART, AutostartEnabled() ? BST_CHECKED : BST_UNCHECKED);
        // They matter only on the client.
        EnableWindow(GetDlgItem(dlg, IDC_SPEED), !HostSelected());
        EnableWindow(GetDlgItem(dlg, IDC_SWAP), !HostSelected());
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    switch (LOWORD(wParam))
    {
    case IDOK:
    {
        wchar_t speed[16];
        GetDlgItemTextW(dlg, IDC_SPEED, speed, ARRAYSIZE(speed));
        Settings s = LoadSettings(g_store);
        s.speedPercent = ParseSpeed(speed, s.speedPercent);
        s.swapCtrlAndWin = IsDlgButtonChecked(dlg, IDC_SWAP) == BST_CHECKED;
        SaveSettings(g_store, s);
        g_bridge->Update(s);
        const bool autostart = IsDlgButtonChecked(dlg, IDC_AUTOSTART) == BST_CHECKED;
        if (autostart != AutostartEnabled()) SetAutostart(autostart);
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    case IDCANCEL: EndDialog(dlg, IDCANCEL); return TRUE;
    }
    return FALSE;
}

// The settings of one client. lParam of the first message: its ClientId.
INT_PTR CALLBACK ClientProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    static constexpr std::array<std::optional<Side>, 5> Positions{Side::Right, Side::Left, Side::Top, Side::Bottom, std::nullopt};
    static ClientId id;
    HWND position = GetDlgItem(dlg, IDC_POSITION);
    if (msg == WM_INITDIALOG)
    {
        id = *reinterpret_cast<const ClientId*>(lParam);
        const std::vector<ClientState> clients = g_bridge->Host().Clients();
        for (size_t i = 0; i < Positions.size(); ++i)
        {
            std::wstring text = PositionText(Positions[i]);
            bool own = false;
            for (const ClientState& c : clients)
            {
                if (c.client.id == id && c.client.side == Positions[i]) own = true;
                else if (Positions[i] && c.client.side == Positions[i]) text += L" (swap with " + NameOf(c.client) + L")";
                if (c.client.id == id) SetWindowTextW(dlg, NameOf(c.client).c_str());
            }
            ComboBox_AddString(position, text.c_str());
            if (own) ComboBox_SetCurSel(position, static_cast<int>(i));
        }
        SetDlgItemTextW(dlg, IDC_MANUAL, ManualText);
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    switch (LOWORD(wParam))
    {
    case IDC_FORGET:
        if (g_bridge->Host().Forget(id)) EndDialog(dlg, IDC_FORGET);
        else MessageBoxW(dlg, StillConnectedText, AppName, MB_ICONINFORMATION);
        return TRUE;
    case IDOK:
        if (const int chosen = ComboBox_GetCurSel(position); chosen >= 0)
            g_bridge->Host().Place(id, Positions[static_cast<size_t>(chosen)]);
        EndDialog(dlg, IDOK);
        return TRUE;
    case IDCANCEL: EndDialog(dlg, IDCANCEL); return TRUE;
    }
    return FALSE;
}

void OnRow(size_t row, int part)
{
    if (row >= g_rows.size()) return;
    // The rows may change while the dialog is open.
    const ClientId id = g_rows[row].id;
    if (part == RowSettings)
        DialogBoxParamW(g_instance, MAKEINTRESOURCEW(IDD_CLIENT), g_window, ClientProc, reinterpret_cast<LPARAM>(&id));
    if (part != RowStop) return;
    for (const ClientState& c : g_bridge->Host().Clients())
        if (c.client.id == id) g_bridge->Host().SetStopped(id, !c.client.stopped);
}

void CreateControls()
{
    for (const auto& c : Controls) CreateControl(c, c.id);

    Settings s = LoadSettings(g_store);
    if (s.isHost && NormalizePairingCode(s.code).empty()) s.code = GeneratePairingCode();
    CheckRadioButton(g_window, IdRoleHost, IdRoleGuest, s.isHost ? IdRoleHost : IdRoleGuest);
    SetWindowTextW(Ctl(IdCode), s.code.c_str());
    SetWindowTextW(Ctl(IdAddress), s.address.c_str());
    ShowStatus(Status::Stopped);
}

void OnCommand(int id)
{
    if (id >= IdRows) return OnRow(static_cast<size_t>(id - IdRows) / RowParts, (id - IdRows) % RowParts);
    switch (id)
    {
    case IdRoleHost:
        if (NormalizePairingCode(GetText(IdCode)).empty()) SetWindowTextW(Ctl(IdCode), GeneratePairingCode().c_str());
        UpdateControls();
        break;
    case IdRoleGuest:
        // A code created here does not fit the client: it needs the code from the host.
        SetWindowTextW(Ctl(IdCode), LoadSettings(g_store).isHost ? L"" : LoadSettings(g_store).code.c_str());
        UpdateControls();
        break;
    case IdNewCode: SetWindowTextW(Ctl(IdCode), GeneratePairingCode().c_str()); break;
    case IdSettings: DialogBoxParamW(g_instance, MAKEINTRESOURCEW(IDD_SETTINGS), g_window, SettingsProc, 0); break;
    case IdStart:
        if (g_bridge->Running())
        {
            g_bridge->Stop();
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
    case WM_APP_CLIENTS:
        SaveClients(g_store, g_bridge->Host().List());
        ShowClients();
        return 0;
    case WM_TIMER:
        if (wParam == PingTimer) MeasurePing();
        return 0;
    case WM_APP_TRAY:
        // Start and Exit must not work behind an open dialog.
        if (lParam == WM_LBUTTONUP || (lParam == WM_RBUTTONUP && !IsWindowEnabled(hwnd))) ShowMainWindow();
        else if (lParam == WM_RBUTTONUP) ShowTrayMenu();
        return 0;
    case WM_DPICHANGED:
    {
        const RECT& r = *reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        Layout(HIWORD(wParam));
        return 0;
    }
    case WM_SIZE:
    {
        // The list may have become longer while the window was minimized.
        static bool minimized = false;
        if (std::exchange(minimized, wParam == SIZE_MINIMIZED) && wParam == SIZE_RESTORED) Layout(GetDpiForWindow(hwnd));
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
        // When Windows shuts down, the window is not destroyed, but the held keys must be released.
        if (wParam) g_bridge->Stop();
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

    g_instance = instance;
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WindowsDesktop desktop;
    WindowsCapture capture;
    Bridge bridge(
        desktop, capture, [](Status s) { PostMessageW(g_window, WM_APP_STATUS, static_cast<WPARAM>(s), 0); },
        [] { PostMessageW(g_window, WM_APP_CLIENTS, 0, 0); });
    bridge.Host().SetList(LoadClients(g_store));
    g_bridge = &bridge;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = WindowClass;
    RegisterClassExW(&wc);

    g_window = CreateWindowExW(WS_EX_CONTROLPARENT, WindowClass, WindowTitle, WindowStyle, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100,
                               nullptr, nullptr, instance, nullptr);
    if (!g_window) return 1;

    AddTrayIcon();
    CreateControls();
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

    WSACleanup();
    CloseHandle(single);
    return 0;
}

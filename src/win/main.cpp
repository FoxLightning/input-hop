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
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Bridge.h"
#include "Texts.h"
#include "WindowsCapture.h"
#include "WindowsClipboard.h"
#include "WindowsDesktop.h"
#include "WindowsUpdates.h"
#include "resource.h"

namespace
{
constexpr UINT WM_APP_STATUS = WM_APP + 10;
constexpr UINT WM_APP_TRAY = WM_APP + 11;
constexpr UINT WM_APP_CLIENTS = WM_APP + 12;
constexpr UINT WM_APP_TASK = WM_APP + 13;
constexpr wchar_t AppName[] = L"InputHop";
constexpr wchar_t WindowClass[] = L"InputHopWindow";
constexpr wchar_t RunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr DWORD WindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
constexpr int ClientWidth = 836, ClientHeight = 308; // Without the rows of the list.
constexpr int UpdateHeight = 40; // More than without an update.
constexpr UINT_PTR PingTimer = 1, UpdateTimer = 2;

// clang-format off
enum ControlId
{
    IdTrayOpen = 113, IdTrayExit, IdTrayCancel, // Another version may be running and gets IdTrayOpen: it must stay 113.
    IdRole = 200, IdRoleHint, IdSwitchRole, IdCodeLabel, IdCode, IdNewCode, IdHostLabel, IdAddress, IdStatus, IdStart,
    IdProblem, IdName, IdIp, IdThisPc, IdCopy, IdSettings, IdListLabel, IdHint, IdUpdateText, IdUpdate, IdUpdateClients,
    IdRows = 1000 // The parts of the first row, then those of the second one, and so on.
};
// clang-format on

// Where y counts from.
enum class Anchor { Window, HostRow, OwnRow, BelowList };

struct ControlDef
{
    int id;
    Anchor anchor;
    const wchar_t* cls;
    const wchar_t* text;
    DWORD style;
    int x, y, w, h;
    int role; // 0 - always, 1 - only the host, 2 - only the client
};

// Looks like a label, but the mouse can select the text.
constexpr DWORD Selectable = ES_READONLY | ES_AUTOHSCROLL;

// clang-format off
const ControlDef Controls[] = {
    {IdRole, Anchor::Window, L"STATIC", L"", 0, 16, 12, 666, 18, 0},
    {IdRoleHint, Anchor::Window, L"STATIC", L"", 0, 16, 31, 666, 18, 0},
    {IdSwitchRole, Anchor::Window, L"BUTTON", L"", WS_TABSTOP, 700, 16, 120, 28, 0},

    {IdCodeLabel, Anchor::Window, L"STATIC", CodeLabelText, 0, 16, 64, 804, 18, 0},
    {IdCode, Anchor::Window, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_UPPERCASE, 16, 84, 262, 24, 0},
    {IdNewCode, Anchor::Window, L"BUTTON", NewCodeText, WS_TABSTOP, 286, 83, 138, 26, 1},

    {IdHostLabel, Anchor::Window, L"STATIC", L"", 0, 16, 126, 804, 18, 0},
    {IdAddress, Anchor::HostRow, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 16, 7, 262, 24, 2},
    {IdStatus, Anchor::HostRow, L"STATIC", L"", 0, 290, 11, 126, 18, 0},
    {IdStart, Anchor::HostRow, L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, 656, 5, 84, 28, 0},
    {IdProblem, Anchor::HostRow, L"STATIC", L"", 0, 16, 42, 804, 34, 0},

    {IdName, Anchor::OwnRow, L"EDIT", L"", Selectable | WS_TABSTOP, 16, 2, 178, 17, 0},
    {IdIp, Anchor::OwnRow, L"EDIT", L"", Selectable | WS_TABSTOP, 16, 19, 178, 17, 0},
    {IdThisPc, Anchor::OwnRow, L"STATIC", ThisPcText, 0, 200, 11, 84, 18, 1},
    {IdCopy, Anchor::OwnRow, L"STATIC", L"", SS_ENDELLIPSIS, 420, 11, 230, 18, 0},
    {IdSettings, Anchor::OwnRow, L"BUTTON", SettingsText, WS_TABSTOP, 746, 5, 74, 28, 0},

    {IdListLabel, Anchor::Window, L"STATIC", L"", 0, 16, 228, 804, 18, 0},
    {IdHint, Anchor::BelowList, L"STATIC", L"", 0, 16, 12, 804, 36, 0},
    {IdUpdateText, Anchor::BelowList, L"STATIC", L"", 0, 16, 12, 804, 36, 0},
    {IdUpdate, Anchor::BelowList, L"BUTTON", L"", WS_TABSTOP, 16, 56, 130, 28, 0},
    {IdUpdateClients, Anchor::BelowList, L"BUTTON", UpdateClientsText, WS_TABSTOP, 154, 56, 130, 28, 0},
};

// A client in the list. Here id is the part, and y counts from the top of the row.
enum RowPart { RowName, RowIp, RowPosition, RowStatus, RowCopy, RowPause, RowSettings, RowParts };
const ControlDef RowControls[RowParts] = {
    {RowName, Anchor::Window, L"EDIT", L"", Selectable, 16, 2, 178, 17, 1},
    {RowIp, Anchor::Window, L"EDIT", L"", Selectable, 16, 19, 178, 17, 1},
    {RowPosition, Anchor::Window, L"STATIC", L"", 0, 200, 11, 84, 18, 1},
    {RowStatus, Anchor::Window, L"STATIC", L"", 0, 290, 11, 126, 18, 1},
    {RowCopy, Anchor::Window, L"STATIC", L"", SS_ENDELLIPSIS, 420, 11, 230, 18, 1},
    {RowPause, Anchor::Window, L"BUTTON", L"", WS_TABSTOP, 656, 5, 84, 28, 1},
    {RowSettings, Anchor::Window, L"BUTTON", SettingsText, WS_TABSTOP, 746, 5, 74, 28, 1},
};
// clang-format on
constexpr int HostRowTop = 146, ListTop = 248, RowHeight = 40;
// The window must fit on the screen. The others appear when one of these is forgotten.
constexpr size_t MaxRows = 8;

struct Row
{
    ClientId id{};
    PingStats ping;
};

HINSTANCE g_instance;
HWND g_window;
HFONT g_font, g_boldFont;
NOTIFYICONDATAW g_tray{};
UINT g_taskbarCreated;
Bridge* g_bridge;
Updater* g_updater;
std::vector<Row> g_rows;
bool g_isHost = true;
Status g_status = Status::Stopped;
PingStats g_ping; // To the host.
std::wstring g_otherCode; // The code of the role that is not shown.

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

// Everything that InputHop stores.
const std::wstring& DataFolder()
{
    static const std::wstring path = []
    {
        PWSTR dir = nullptr;
        std::wstring p;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &dir))) p = dir;
        CoTaskMemFree(dir);
        p += L"\\" + std::wstring(AppName);
        CreateDirectoryW(p.c_str(), nullptr);
        return p;
    }();
    return path;
}

std::wstring SettingsPath() { return DataFolder() + L"\\settings.ini"; }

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

// The list makes the window longer.
void Layout(UINT dpi)
{
    const auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    const auto font = [px](int weight)
    { return CreateFontW(-px(12), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); };
    HFONT old = std::exchange(g_font, font(FW_NORMAL)), oldBold = std::exchange(g_boldFont, font(FW_SEMIBOLD));
    const auto place = [px](const ControlDef& c, int id, int top)
    {
        SetWindowPos(Ctl(id), nullptr, px(c.x), px(top + c.y), px(c.w), px(c.h), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(Ctl(id), WM_SETFONT, reinterpret_cast<WPARAM>(id == IdRole ? g_boldFont : g_font), TRUE);
        // The font brings its own margins, and the text would not stand under the labels.
        if (c.style & ES_READONLY) SendMessageW(Ctl(id), EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    };
    // The client has only itself in the list.
    const int listHeight = (g_isHost ? static_cast<int>(g_rows.size()) : 1) * RowHeight;
    const auto topOf = [listHeight](Anchor anchor)
    {
        switch (anchor)
        {
        case Anchor::HostRow: return HostRowTop;
        case Anchor::OwnRow: return g_isHost ? HostRowTop : ListTop;
        case Anchor::BelowList: return ListTop + listHeight;
        default: return 0;
        }
    };
    for (const auto& c : Controls) place(c, c.id, topOf(c.anchor));
    for (size_t row = 0; row < g_rows.size(); ++row)
        for (const auto& c : RowControls) place(c, RowId(row, c.id), ListTop + static_cast<int>(row) * RowHeight);
    if (old) DeleteObject(old);
    if (oldBold) DeleteObject(oldBold);

    RECT r{0, 0, px(ClientWidth), px(ClientHeight + listHeight + (GetText(IdUpdateText).empty() ? 0 : UpdateHeight))};
    AdjustWindowRectExForDpi(&r, WindowStyle, FALSE, WS_EX_CONTROLPARENT, dpi);
    SetWindowPos(g_window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// The row of the host and what stands below the list.
void ShowHost(const std::vector<ClientState>& clients)
{
    const bool away = std::ranges::any_of(clients, &ClientState::active);
    SetText(IdStatus, g_isHost ? HostText(g_status, !away) : ConnectionText(g_status, g_ping));
    const CopyState copy = g_isHost ? g_bridge->Host().OwnCopy() : g_bridge->Clipboard().Now().state;
    SetText(IdCopy, CopyText(copy));
    SetText(IdProblem, IsProblem(g_status) ? StatusText(g_status)
                       : copy.broken       ? std::wstring(BrokenHintText)
                                           : CopyProblemText(copy, clients, NameOf));

    SetText(IdHint, g_isHost ? L"Ctrl+Alt+Home: to the last client and back\r\n"
                               L"Ctrl+Alt+Page Up, Ctrl+Alt+Page Down: round this computer and all clients"
                             : ClientHintText);
}

void ShowClients()
{
    std::vector<ClientState> clients = g_bridge->Host().Clients();
    ShowHost(clients);
    clients.resize(std::min(clients.size(), MaxRows));
    const size_t before = g_rows.size();
    const bool focused = IsChild(g_window, GetFocus());
    for (; g_rows.size() < clients.size(); g_rows.emplace_back())
        for (const auto& c : RowControls) CreateControl(c, RowId(g_rows.size(), c.id));
    for (; g_rows.size() > clients.size(); g_rows.pop_back())
        for (const auto& c : RowControls) DestroyWindow(Ctl(RowId(g_rows.size() - 1, c.id)));

    for (size_t i = 0; i < clients.size(); ++i)
    {
        const ClientState& c = clients[i];
        if (g_rows[i].id != c.client.id) g_rows[i] = {c.client.id, {}};
        SetText(RowId(i, RowName), NameOf(c.client));
        SetText(RowId(i, RowIp), AddressText(c));
        SetText(RowId(i, RowPosition), PositionText(c.client.side));
        SetText(RowId(i, RowStatus), ClientText(c, g_rows[i].ping, true));
        SetText(RowId(i, RowCopy), CopyText(c.copy));
        SetText(RowId(i, RowPause), PauseText(c.client.stopped));
        for (const auto& part : RowControls) ShowWindow(Ctl(RowId(i, part.id)), g_isHost ? SW_SHOW : SW_HIDE);
    }
    SetText(IdListLabel, g_isHost ? ClientsTitle(clients.empty()) : ThisPcLabelText);
    if (before == clients.size()) return;
    // The focus was on a button that is gone. In no other case: the next Space would stop the host.
    if (focused && !IsChild(g_window, GetFocus())) SetFocus(Ctl(IdStart));
    Layout(GetDpiForWindow(g_window));
}

void ShowStatus(Status s)
{
    g_status = s;
    g_ping = {};
    KillTimer(g_window, PingTimer);
    if (s == Status::Connected) SetTimer(g_window, PingTimer, 1000, nullptr);
    ShowClients();

    g_tray.uFlags = NIF_TIP;
    lstrcpynW(g_tray.szTip, (std::wstring(AppName) + L": " + StatusText(s)).c_str(), ARRAYSIZE(g_tray.szTip));
    Shell_NotifyIconW(NIM_MODIFY, &g_tray);
}

// The program that pasted did not wait for the text, and shows nothing.
void ShowLateText()
{
    static uint32_t shown = 0;
    const SharedClipboard::Progress now = g_bridge->Clipboard().Now();
    if (now.lateTexts == std::exchange(shown, now.lateTexts)) return;
    NOTIFYICONDATAW news = g_tray;
    news.uFlags = NIF_INFO;
    news.dwInfoFlags = NIIF_INFO;
    lstrcpynW(news.szInfoTitle, AppName, ARRAYSIZE(news.szInfoTitle));
    const std::wstring text = now.lateProblem == CopyProblem::None ? ReadyTextText : CopyProblemText(now.lateProblem);
    lstrcpynW(news.szInfo, text.c_str(), ARRAYSIZE(news.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &news);
}

void ShowUpdate()
{
    // Also called while the updater is being made.
    if (!g_updater) return;
    const UpdateView view = g_updater->View();
    const bool same = GetText(IdUpdateText).empty() == view.text.empty();
    SetWindowTextW(g_window, TitleText(view.test).c_str());
    SetText(IdUpdateText, view.text);
    SetText(IdUpdate, view.button);
    EnableWindow(Ctl(IdUpdate), view.enabled);
    EnableWindow(Ctl(IdUpdateClients), view.clientsEnabled);
    // In the place of the hint: with many clients the window would not fit on the screen.
    ShowWindow(Ctl(IdHint), view.text.empty() ? SW_SHOW : SW_HIDE);
    ShowWindow(Ctl(IdUpdateText), view.text.empty() ? SW_HIDE : SW_SHOW);
    ShowWindow(Ctl(IdUpdate), view.button.empty() ? SW_HIDE : SW_SHOW);
    ShowWindow(Ctl(IdUpdateClients), view.clients ? SW_SHOW : SW_HIDE);
    if (!same) Layout(GetDpiForWindow(g_window));
}

// On a host another protocol needs a question: whoever still has the old one cannot connect any more.
void PressUpdate()
{
    const std::vector<ClientState> clients = g_bridge->Host().Clients();
    if (g_isHost && !clients.empty() && g_updater->View().newProtocol)
    {
        std::wstring names;
        for (const ClientState& c : clients)
            if (c.update) names += L"\n" + NameOf(c.client);
        if (!names.empty()) names = NotYetText + names;
        const std::wstring text = ProtocolText(g_updater->Offer(), Updater::OwnVersion()) + names + UpdateAnywayText;
        if (MessageBoxW(g_window, text.c_str(), AppName, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) return;
    }
    g_updater->Press();
}

void MeasurePing()
{
    if (g_isHost)
        for (Row& row : g_rows) row.ping = g_bridge->Host().TakePing(row.id);
    else g_ping = g_bridge->TakePing();
    ShowClients();
}

void UpdateControls()
{
    const bool running = g_bridge->Running();
    for (const auto& c : Controls)
        if (c.role) ShowWindow(Ctl(c.id), (c.role == 1) == g_isHost ? SW_SHOW : SW_HIDE);
    SetText(IdRole, RoleText(g_isHost));
    SetText(IdRoleHint, RoleHintText(g_isHost));
    SetText(IdSwitchRole, SwitchRoleText(g_isHost));
    SetText(IdHostLabel, HostLabelText(g_isHost));
    for (const int id : {IdCodeLabel, IdCode, IdNewCode, IdAddress}) EnableWindow(Ctl(id), !running);
    SendMessageW(Ctl(IdCode), EM_SETREADONLY, g_isHost, 0);
    if (g_isHost) EnableWindow(Ctl(IdCode), TRUE);
    SetText(IdStart, StartText(g_isHost, running));
    ShowClients();
    Layout(GetDpiForWindow(g_window));
}

void ShowMainWindow()
{
    SetText(IdIp, LocalIps());
    SetText(IdName, ComputerName());
    ShowWindow(g_window, SW_SHOWNORMAL);
    // While a dialog is open, the main window is disabled: show the dialog.
    SetForegroundWindow(GetLastActivePopup(g_window));
}

void StartBridge()
{
    Settings s = LoadSettings(g_store);
    s.isHost = g_isHost;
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
    AppendMenuW(menu, MF_STRING, IdStart, StartText(g_isHost, g_bridge->Running()));
    // While a program waits for a broken connection, the window of Explorer does not hear its own button.
    if (const CopyState copy = g_bridge->Clipboard().Now().state; copy.getting.kind != CopyKind::None)
        AppendMenuW(menu, MF_STRING, IdTrayCancel, (std::wstring(CancelText) + L": " + CopyText(copy)).c_str());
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
        CheckDlgButton(dlg, IDC_AUTOSTART, AutostartEnabled() ? BST_CHECKED : BST_UNCHECKED);
        // It matters only on the client.
        EnableWindow(GetDlgItem(dlg, IDC_SPEED), !g_isHost);
        SetDlgItemTextW(dlg, IDC_UPDATES, CheckUpdatesText);
        CheckDlgButton(dlg, IDC_UPDATES, s.checkUpdates ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(dlg, IDC_CLIPBOARD, ShareClipboardText);
        CheckDlgButton(dlg, IDC_CLIPBOARD, s.shareClipboard ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(dlg, IDC_TEXT_AHEAD, TextAheadText);
        SetDlgItemTextW(dlg, IDC_TEXT_AHEAD_HINT, TextAheadHintText);
        CheckDlgButton(dlg, IDC_TEXT_AHEAD, s.textAhead ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(dlg, IDC_LIMIT_GB_LABEL, LimitGigabytesText);
        SetDlgItemInt(dlg, IDC_LIMIT_GB, static_cast<UINT>(s.limits.gigabytes), FALSE);
        SetDlgItemTextW(dlg, IDC_LIMIT_FILES_LABEL, LimitFilesText);
        SetDlgItemInt(dlg, IDC_LIMIT_FILES, static_cast<UINT>(s.limits.files), FALSE);
        // And these only on the host.
        for (const int id : {IDC_TEXT_AHEAD, IDC_TEXT_AHEAD_HINT, IDC_LIMIT_GB_LABEL, IDC_LIMIT_GB, IDC_LIMIT_FILES_LABEL,
                             IDC_LIMIT_FILES})
            EnableWindow(GetDlgItem(dlg, id), g_isHost);
        SetDlgItemTextW(dlg, IDC_KEEP_LABEL, KeepFilesText);
        SetDlgItemInt(dlg, IDC_KEEP, static_cast<UINT>(s.keepMinutes), FALSE);
        SetDlgItemTextW(dlg, IDC_LEAVE_FREE_LABEL, LeaveFreeText);
        SetDlgItemInt(dlg, IDC_LEAVE_FREE, static_cast<UINT>(s.leaveFreeGb), FALSE);
        SetDlgItemTextW(dlg, IDC_RECEIVED, ReceivedFilesText(g_bridge->Clipboard().SizeOfFiles()).c_str());
        SetDlgItemTextW(dlg, IDC_CLEAN, CleanText);
        SetDlgItemTextW(dlg, IDC_CHANNEL_LABEL, ChannelText);
        for (const wchar_t* name : ChannelNames) ComboBox_AddString(GetDlgItem(dlg, IDC_CHANNEL), name);
        ComboBox_SetCurSel(GetDlgItem(dlg, IDC_CHANNEL), s.testChannel);
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    switch (LOWORD(wParam))
    {
    case IDOK:
    {
        wchar_t speed[16], gigabytes[16], files[16], keep[16], leaveFree[16];
        GetDlgItemTextW(dlg, IDC_SPEED, speed, ARRAYSIZE(speed));
        GetDlgItemTextW(dlg, IDC_LIMIT_GB, gigabytes, ARRAYSIZE(gigabytes));
        GetDlgItemTextW(dlg, IDC_LIMIT_FILES, files, ARRAYSIZE(files));
        GetDlgItemTextW(dlg, IDC_KEEP, keep, ARRAYSIZE(keep));
        GetDlgItemTextW(dlg, IDC_LEAVE_FREE, leaveFree, ARRAYSIZE(leaveFree));
        Settings s = LoadSettings(g_store);
        s.speedPercent = ParseSpeed(speed, s.speedPercent);
        s.checkUpdates = IsDlgButtonChecked(dlg, IDC_UPDATES) == BST_CHECKED;
        s.shareClipboard = IsDlgButtonChecked(dlg, IDC_CLIPBOARD) == BST_CHECKED;
        s.textAhead = IsDlgButtonChecked(dlg, IDC_TEXT_AHEAD) == BST_CHECKED;
        s.limits.gigabytes = ParseLimitGigabytes(gigabytes, s.limits.gigabytes);
        s.limits.files = ParseLimitFiles(files, s.limits.files);
        s.keepMinutes = ParseKeepMinutes(keep, s.keepMinutes);
        s.leaveFreeGb = ParseLeaveFree(leaveFree, s.leaveFreeGb);
        SaveSettings(g_store, s);
        g_bridge->Update(s);
        g_updater->SetChannel(ComboBox_GetCurSel(GetDlgItem(dlg, IDC_CHANNEL)) == 1);
        g_updater->Look();
        const bool autostart = IsDlgButtonChecked(dlg, IDC_AUTOSTART) == BST_CHECKED;
        if (autostart != AutostartEnabled()) SetAutostart(autostart);
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    case IDC_CLEAN:
        g_bridge->Clipboard().CleanFiles();
        SetDlgItemTextW(dlg, IDC_RECEIVED, CleanedText(g_bridge->Clipboard().SizeOfFiles()).c_str());
        return TRUE;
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
            }
            ComboBox_AddString(position, text.c_str());
            if (own) ComboBox_SetCurSel(position, static_cast<int>(i));
        }
        SetDlgItemTextW(dlg, IDC_MANUAL, ManualText);
        SetDlgItemTextW(dlg, IDC_SWAP, SwapText);
        SetDlgItemTextW(dlg, IDC_RATE_LABEL, RateText);
        for (const ClientState& c : clients)
        {
            if (c.client.id != id) continue;
            SetWindowTextW(dlg, NameOf(c.client).c_str());
            CheckDlgButton(dlg, IDC_SWAP, c.client.swapCtrlAndWin ? BST_CHECKED : BST_UNCHECKED);
            SetDlgItemInt(dlg, IDC_RATE, static_cast<UINT>(c.client.rate), FALSE);
        }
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
    {
        if (const int chosen = ComboBox_GetCurSel(position); chosen >= 0)
            g_bridge->Host().Place(id, Positions[static_cast<size_t>(chosen)]);
        g_bridge->Host().SetSwap(id, IsDlgButtonChecked(dlg, IDC_SWAP) == BST_CHECKED);
        wchar_t rate[16];
        GetDlgItemTextW(dlg, IDC_RATE, rate, ARRAYSIZE(rate));
        g_bridge->Host().SetRate(id, ParseRate(rate, DefaultRate));
        EndDialog(dlg, IDOK);
        return TRUE;
    }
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
    if (part != RowPause) return;
    for (const ClientState& c : g_bridge->Host().Clients())
        if (c.client.id == id) g_bridge->Host().SetStopped(id, !c.client.stopped);
}

void CreateControls()
{
    for (const auto& c : Controls) CreateControl(c, c.id);

    Settings s = LoadSettings(g_store);
    if (s.isHost && NormalizePairingCode(s.code).empty()) s.code = GeneratePairingCode();
    g_isHost = s.isHost;
    SetWindowTextW(Ctl(IdCode), s.code.c_str());
    SetWindowTextW(Ctl(IdAddress), s.address.c_str());
    ShowStatus(Status::Stopped);
}

void SwitchRole()
{
    g_bridge->Stop();
    g_isHost = !g_isHost;
    // A code created here does not fit the client: it needs the code from the host. So each role keeps its own.
    std::wstring code = std::exchange(g_otherCode, GetText(IdCode));
    if (g_isHost && code.empty()) code = g_otherCode;
    if (g_isHost && NormalizePairingCode(code).empty()) code = GeneratePairingCode();
    SetText(IdCode, code);
    UpdateControls();
}

void OnCommand(int id)
{
    if (id >= IdRows) return OnRow(static_cast<size_t>(id - IdRows) / RowParts, (id - IdRows) % RowParts);
    switch (id)
    {
    case IdSwitchRole: SwitchRole(); break;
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
    case IdUpdate: PressUpdate(); break;
    case IdUpdateClients: g_updater->UpdateClients(); break;
    case IdTrayOpen: ShowMainWindow(); break;
    case IdTrayExit: DestroyWindow(g_window); break;
    case IdTrayCancel: g_bridge->Clipboard().Cancel(); break;
    }
}

// The thread of a download may be there longer than the window.
void Later(std::function<void()> task)
{
    auto owned = std::make_unique<std::function<void()>>(std::move(task));
    if (PostMessageW(g_window, WM_APP_TASK, 0, reinterpret_cast<LPARAM>(owned.get()))) (void)owned.release();
}

// For the start after an update: it must not look different from now.
std::wstring ArgumentsNow()
{
    return std::wstring(g_bridge->Running() ? L"--tray" : L"") + (IsWindowVisible(g_window) ? L" --show" : L"");
}

// The user may work on another computer meanwhile, and then this one would fall asleep. Always on the thread of the window: Windows
// remembers it for each thread.
void StayAwake()
{
    static bool awake = false;
    const bool busy = IsGoingOn(g_bridge->Clipboard().Now().state);
    if (std::exchange(awake, busy) == busy) return;
    SetThreadExecutionState(busy ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
    // From now on the time until it falls asleep begins anew: the connection may only have broken, and comes back in a moment.
    if (!busy) SetThreadExecutionState(ES_SYSTEM_REQUIRED);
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
        g_updater->TakeNews();
        ShowClients();
        ShowUpdate();
        ShowLateText();
        StayAwake();
        return 0;
    case WM_APP_TASK:
    {
        const std::unique_ptr<std::function<void()>> task(reinterpret_cast<std::function<void()>*>(lParam));
        (*task)();
        return 0;
    }
    case WM_TIMER:
        if (wParam == PingTimer) MeasurePing();
        if (wParam == UpdateTimer) g_updater->Look();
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
        // Not transparent: a selection in a text would leave traces.
        SetBkColor(reinterpret_cast<HDC>(wParam), GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    case WM_CLOSE:
        if (g_bridge->Running()) ShowWindow(hwnd, SW_HIDE);
        else DestroyWindow(hwnd);
        return 0;
    case WM_ENDSESSION:
        // When Windows shuts down, the window is not destroyed, but the held keys must be released.
        if (wParam) g_bridge->Stop();
        // Only InputHop has to close: an installer wants to replace it.
        if (wParam && (lParam & ENDSESSION_CLOSEAPP)) DestroyWindow(hwnd);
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
    const std::wstring arguments = cmdLine;
    // The installer was opened by hand: see win/InputHop.wxs.
    const bool installed = arguments.find(L"--installed") != std::wstring::npos;
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\InputHop.SingleInstance");
    // There is no handle if the other one runs as administrator.
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        constexpr WPARAM ExitBefore3 = 119; // Exit in 1.0.0 and 2.0.0. Later versions do nothing with it.
        HWND other = FindWindowW(WindowClass, nullptr);
        if (other && installed) PostMessageW(other, WM_COMMAND, ExitBefore3, 0);
        if (other) PostMessageW(other, WM_COMMAND, installed ? IdTrayExit : IdTrayOpen, 0);
        // The other one is an older exe from another folder. When it has ended, the new one takes its place.
        const DWORD ended = installed ? WaitForSingleObject(single, 10'000) : WAIT_TIMEOUT;
        if (ended != WAIT_OBJECT_0 && ended != WAIT_ABANDONED)
        {
            if (installed || !single)
                MessageBoxW(nullptr,
                            L"Another InputHop is still running. Right-click its icon next to the clock and choose Exit. "
                            L"Then open InputHop from the Start menu.",
                            AppName, MB_ICONINFORMATION);
            return 0;
        }
    }

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    const INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    g_instance = instance;
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WindowsDesktop desktop;
    WindowsCapture capture;
    WindowsClipboard clipboard(DataFolder() + L"\\Clipboard");
    Bridge bridge(
        desktop, capture, clipboard, [](Status s) { PostMessageW(g_window, WM_APP_STATUS, static_cast<WPARAM>(s), 0); },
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

    g_window = CreateWindowExW(WS_EX_CONTROLPARENT, WindowClass, TitleText(false).c_str(), WindowStyle, CW_USEDEFAULT,
                               CW_USEDEFAULT, 100, 100, nullptr, nullptr, instance, nullptr);
    if (!g_window) return 1;

    AddTrayIcon();
    CreateControls();
    UpdateControls();

    WindowsUpdates updates(Later, ArgumentsNow, [] { DestroyWindow(g_window); });
    // The exe of an older version may have set it: from now on the installed one starts with Windows.
    if (AutostartEnabled() && updates.CanInstall()) SetAutostart(true);
    Updater updater(bridge, g_store, updates, [] { PostMessageW(g_window, WM_APP_CLIENTS, 0, 0); });
    g_updater = &updater;
    updater.Works();
    updater.Look();
    SetTimer(g_window, UpdateTimer, 3600 * 1000, nullptr);

    const bool tray = arguments.find(L"--tray") != std::wstring::npos;
    // After the installer it connects again by itself: on a client the mouse may come only from the host.
    if (tray || (installed && FindMissing(LoadSettings(g_store)) == Missing::Nothing)) StartBridge();
    if (!tray || arguments.find(L"--show") != std::wstring::npos) ShowMainWindow();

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

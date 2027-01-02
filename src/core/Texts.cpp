#include "Texts.h"

#include <algorithm>

namespace
{
// 47: 4.7
std::wstring TenthsText(uint64_t tenths) { return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10); }

std::wstring Milliseconds(uint32_t us) { return TenthsText((us + 50) / 100); }

// As Windows counts them: 1 GB has 1024 MB.
std::wstring SizeText(uint64_t bytes)
{
    const bool large = bytes >= uint64_t{1000} << 20;
    const uint64_t unit = uint64_t{1} << (large ? 30 : 20);
    return TenthsText(std::max<uint64_t>(1, (bytes * 10 + unit / 2) / unit)) + (large ? L" GB" : L" MB");
}

std::wstring WithPing(const wchar_t* text, const PingStats& ping)
{
    return ping.count ? text + (L", " + Milliseconds(ping.averageUs)) + L" ms" : text;
}

std::wstring VersionText(Version version)
{
    const std::string text = ToText(version);
    return {text.begin(), text.end()};
}

const wchar_t* TestMark(bool test) { return test ? L" Test" : L""; }

std::wstring CountText(const CopyInfo& info)
{
    switch (info.kind)
    {
    case CopyKind::Text: return L"text";
    case CopyKind::Folder: return L"folder";
    default: return std::to_wstring(info.count) + (info.count == 1 ? L" file" : L" files");
    }
}

// Inserting 2/3 files
std::wstring GettingText(const CopyState& state)
{
    const bool several = state.getting.kind == CopyKind::Files && state.getting.count > 1 && state.current;
    return L"Inserting " + (several ? std::to_wstring(state.current) + L"/" : L"") + CountText(state.getting);
}

std::wstring PercentText(const CopyState& state) { return std::to_wstring(state.percent) + L"%"; }

// speed: KB per second.
std::wstring SpeedText(uint32_t speed)
{
    if (speed < 1024) return std::to_wstring(speed) + L" KB/s";
    const uint64_t tenths = (uint64_t{speed} * 10 + 512) / 1024;
    if (tenths < 100) return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10) + L" MB/s";
    return std::to_wstring((uint64_t{speed} + 512) / 1024) + L" MB/s";
}
}

std::wstring TitleText(bool test) { return std::wstring(L"InputHop " INPUTHOP_VERSION) + TestMark(test); }

const wchar_t* StatusText(Status status)
{
    switch (status)
    {
    case Status::Waiting: return L"Waiting for a client...";
    case Status::Connecting: return L"Connecting...";
    case Status::Connected: return L"Connected.";
    case Status::WrongVersion: return L"Different InputHop versions. Install the same one on both computers.";
    case Status::WrongCode: return L"The codes on the two computers do not match.";
    case Status::HostNotFound: return L"No computer with this ID. Try its IP.";
    case Status::Unreachable: return L"No connection. Check the ID or IP, network and firewall.";
    case Status::PortBusy: return L"Port 45871 is used by another program.";
    case Status::HookFailed: return L"The system did not allow capturing the mouse and keyboard.";
    default: return L"Stopped.";
    }
}

const wchar_t* MissingText(Missing missing)
{
    switch (missing)
    {
    case Missing::Code:
        return L"Enter the pairing code from the host: 14 letters and digits. "
               L"If the code there is shorter, update InputHop on the host.";
    case Missing::Address: return L"Enter the host ID or IP.";
    default: return L"";
    }
}

const wchar_t* RoleText(bool isHost) { return isHost ? L"Host" : L"Client"; }

const wchar_t* RoleHintText(bool isHost)
{
    return isHost ? L"The mouse and keyboard are connected here" : L"Controlled from the host";
}

const wchar_t* SwitchRoleText(bool isHost) { return isHost ? L"Switch to client" : L"Switch to host"; }

const wchar_t* HostLabelText(bool isHost) { return isHost ? L"Host:" : L"Host ID or IP:"; }

const wchar_t* StartText(bool isHost, bool running)
{
    if (isHost) return running ? L"Stop" : L"Start";
    return running ? L"Disconnect" : L"Connect";
}

std::wstring HostText(Status status, bool active)
{
    switch (status)
    {
    case Status::Stopped: return L"Stopped";
    case Status::PortBusy:
    case Status::HookFailed: return L"Not working";
    default: return active ? L"Active" : L"Running";
    }
}

std::wstring ConnectionText(Status status, const PingStats& ping)
{
    if (status == Status::Stopped) return L"Not connected";
    // After a problem it keeps trying.
    return status == Status::Connected ? WithPing(L"Connected", ping) : L"Connecting...";
}

bool IsProblem(Status status)
{
    switch (status)
    {
    case Status::Stopped:
    case Status::Waiting:
    case Status::Connecting:
    case Status::Connected: return false;
    default: return true;
    }
}

std::wstring AddressText(Ip4 address)
{
    std::wstring text;
    for (int shift = 24; shift >= 0; shift -= 8) text += std::to_wstring((address >> shift) & 0xFF) + (shift ? L"." : L"");
    return text;
}

std::wstring AddressText(const ClientState& client)
{
    if (!client.connected) return {};
    return AddressText(client.address) + (client.version ? L", v" + VersionText(client.version) + TestMark(client.test) : L"");
}

const wchar_t* ClientsTitle(bool empty)
{
    return empty ? L"No clients yet. Enter the code and the ID or IP on another computer." : L"Clients:";
}

const wchar_t* PositionText(const std::optional<Side>& side)
{
    if (!side) return L"Manual";
    switch (*side)
    {
    case Side::Right: return L"On the right";
    case Side::Left: return L"On the left";
    case Side::Top: return L"Above";
    default: return L"Below";
    }
}

std::wstring UpdateText(Version offer, Version own, UpdateState state)
{
    const std::wstring version = VersionText(offer);
    if (state == UpdateState::Working) return L"Updating. InputHop will start again by itself.";
    if (offer == own) return L"Some clients do not have version " + version + L".";
    if (state == UpdateState::Failed) return L"The update to " + version + L" did not work.";
    std::wstring text = L"Version " + version + L" is available.";
    if (offer < own) text += L" It is older than this one.";
    if (Major(offer) != Major(own)) text += L" It does not connect to this one: first update the clients, then the host.";
    return text;
}

std::wstring ProtocolText(Version offer, Version own)
{
    return L"Version " + VersionText(offer) + L" does not connect to " + VersionText(own)
         + L". Go on only when all clients have it. A client whose update has failed comes back here within a minute.";
}

std::wstring ClientText(const ClientState& client, const PingStats& ping, bool reachable)
{
    if (client.update == UpdateState::Working) return L"Updating...";
    if (client.update == UpdateState::Failed) return L"Update failed";
    if (client.update == UpdateState::ByHand) return L"Update by hand";
    if (client.client.stopped) return L"Paused";
    if (!client.connected) return L"Offline";
    if (!client.active && !reachable) return L"Connected, out of reach";
    return WithPing(client.active ? L"Active" : L"Connected", ping);
}

const wchar_t* PauseText(bool paused) { return paused ? L"Resume" : L"Pause"; }

std::wstring AmountText(const CopyState& state)
{
    return PercentText(state) + (state.speed ? L", " + SpeedText(state.speed) : L"");
}

std::wstring CopyText(const CopyState& state)
{
    if (state.getting.kind != CopyKind::None && state.broken) return L"Connection lost, " + PercentText(state);
    if (state.getting.kind != CopyKind::None)
        return GettingText(state) + L" " + AmountText(state) + (state.waiting ? L", +" + std::to_wstring(state.waiting) : L"");
    if (state.giving.kind != CopyKind::None) return L"Copying " + CountText(state.giving);
    if (state.problem != CopyProblem::None && state.problem != CopyProblem::LeftOut && state.problem != CopyProblem::Cancelled)
        return L"Not inserted";
    return state.copied.kind == CopyKind::None ? L"" : L"Copied " + CountText(state.copied);
}

std::wstring CopyProblemText(CopyProblem problem)
{
    switch (problem)
    {
    case CopyProblem::None:
    case CopyProblem::Cancelled: return {};
    case CopyProblem::Unreachable:
        return L"Not inserted: the two computers cannot connect to each other. Allow InputHop in the firewall of one of them.";
    case CopyProblem::Gone: return L"Not inserted: the other computer does not have it any more.";
    case CopyProblem::Lost: return L"Not inserted: the connection to the other computer has ended.";
    case CopyProblem::TooLarge: return L"Not inserted: it is too large. The limit for files is in the settings of the host.";
    case CopyProblem::NoSpace: return L"Not inserted: there is not enough free space. How much stays free is in the settings.";
    case CopyProblem::Changed: return L"Not inserted: a file has changed in the meantime. Copy it again.";
    case CopyProblem::Disk: return L"Not inserted: the files cannot be written.";
    case CopyProblem::Nothing:
        return L"Not inserted: links, files that cannot be read, and names that do not work on both systems are left out.";
    case CopyProblem::LeftOut:
        return L"Some files were left out: links, files that cannot be read, or names that do not work on both systems.";
    default: return L"Not inserted: the other computer has sent something wrong.";
    }
}

std::wstring CopyProblemText(const CopyState& own, const std::vector<ClientState>& clients,
                             const std::function<std::wstring(const KnownClient&)>& nameOf)
{
    // First what was not inserted at all.
    for (const bool failed : {true, false})
    {
        const auto fits = [failed](CopyProblem problem) { return (problem != CopyProblem::LeftOut) == failed; };
        if (std::wstring text = CopyProblemText(own.problem); !text.empty() && fits(own.problem)) return text;
        for (const ClientState& c : clients)
            if (const std::wstring text = CopyProblemText(c.copy.problem); !text.empty() && fits(c.copy.problem))
                return nameOf(c.client) + L": " + text;
    }
    return {};
}

std::wstring ReceivedFilesText(uint64_t size) { return L"Received files: " + (size ? SizeText(size) : L"none"); }

std::wstring CleanedText(uint64_t left) { return ReceivedFilesText(left) + (left ? L", in use" : L""); }

std::wstring ProgressText(const CopyState& state, const std::wstring& from)
{
    if (state.broken) return L"Connection lost. Trying again...";
    return GettingText(state) + (from.empty() ? L"" : L" from " + from);
}

std::wstring ReadyText(const CopyInfo& info, const std::wstring& from, bool isInClipboard)
{
    const std::wstring what = CountText(info) + (from.empty() ? L"" : L" from " + from);
    if (isInClipboard) return L"Here now: " + what + L". Paste once more.";
    return L"Here now, but not in the clipboard any more: " + what + L". Press " + PutBackText + L", then paste once more.";
}

std::wstring WaitingText(const CopyState& state)
{
    if (!state.waiting) return {};
    return std::to_wstring(state.waiting) + (state.waiting == 1 ? L" more is waiting" : L" more are waiting");
}

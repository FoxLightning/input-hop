#include "Texts.h"

namespace
{
std::wstring Milliseconds(uint32_t us)
{
    const uint32_t tenths = (us + 50) / 100;
    return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10);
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

const wchar_t* StartText(bool isHost, bool running)
{
    if (isHost) return running ? L"Stop" : L"Start";
    return running ? L"Disconnect" : L"Connect";
}

std::wstring PingText(const PingStats& ping)
{
    if (!ping.count) return L"Ping: no reply in the last second";
    return L"Ping: " + Milliseconds(ping.lastUs) + L" ms. Last second: average " + Milliseconds(ping.averageUs) + L", maximum "
         + Milliseconds(ping.maxUs);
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

std::wstring PlaceText(const ClientState& client)
{
    std::wstring text = PositionText(client.client.side);
    if (client.version) text += L", " + VersionText(client.version) + TestMark(client.test);
    return text;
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

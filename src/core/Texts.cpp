#include "Texts.h"

const wchar_t* StatusText(Status status, bool isHost)
{
    switch (status)
    {
    case Status::Waiting: return L"Waiting for the client...";
    case Status::Connecting: return L"Connecting...";
    case Status::Connected: return isHost ? L"Connected. Move the cursor past the screen edge." : L"Connected.";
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
    const auto ms = [](uint32_t us)
    {
        const uint32_t tenths = (us + 50) / 100;
        return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10);
    };
    return L"Ping: " + ms(ping.lastUs) + L" ms. Last second: average " + ms(ping.averageUs) + L", maximum " + ms(ping.maxUs);
}

#include "Hotspot.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>
#include <chrono>
#include <memory>
#include <vector>

using namespace winrt::Windows::Networking::Connectivity;
using namespace winrt::Windows::Networking::NetworkOperators;

namespace
{
constexpr wchar_t NetworkName[] = L"InputHop";
constexpr std::chrono::seconds CheckInterval{10};

winrt::guid AdapterId(const ConnectionProfile& profile)
{
    const NetworkAdapter adapter = profile.NetworkAdapter();
    return adapter ? adapter.NetworkAdapterId() : winrt::guid{};
}

// The connection to share. Without internet any profile will do: the network between the two computers works anyway.
ConnectionProfile FindProfile()
{
    if (const auto internet = NetworkInformation::GetInternetConnectionProfile()) return internet;
    ConnectionProfile found{nullptr};
    for (const auto& profile : NetworkInformation::GetConnectionProfiles())
    {
        if (profile.GetNetworkConnectivityLevel() != NetworkConnectivityLevel::None) return profile;
        if (!found) found = profile;
    }
    return found;
}

// The hotspot belongs to Windows and stays on if InputHop crashes. This mark tells our hotspot from the user's own one.
// The key is volatile: it disappears when the computer restarts, and so does the hotspot.
namespace Mark
{
constexpr wchar_t Key[] = L"Software\\InputHop\\HotspotStarted";

void Set()
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, Key, 0, nullptr, REG_OPTION_VOLATILE, KEY_WRITE, nullptr, &key, nullptr)
        == ERROR_SUCCESS)
        RegCloseKey(key);
}

bool Exists()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, Key, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    RegCloseKey(key);
    return true;
}

void Clear() { RegDeleteKeyW(HKEY_CURRENT_USER, Key); }
}

// The Windows Mobile hotspot.
class AccessPoint
{
public:
    explicit AccessPoint(const ConnectionProfile& profile)
        : m_sharedAdapter(AdapterId(profile)), m_manager(NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile))
    {
    }

    ~AccessPoint()
    {
        if (!m_ours) return;
        try
        {
            if (!Off()) m_manager.StopTetheringAsync().get();
            if (Off()) Mark::Clear();
        }
        catch (const winrt::hresult_error&)
        {
        }
    }

    AccessPoint(const AccessPoint&) = delete;
    AccessPoint& operator=(const AccessPoint&) = delete;

    TetheringOperationStatus Start(const std::wstring& password)
    {
        if (m_manager.TetheringOperationalState() == TetheringOperationalState::On)
        {
            // Turned on by the user, maybe for a phone: not ours to stop.
            if (!Mark::Exists()) return TetheringOperationStatus::AlreadyOn;
            m_manager.StopTetheringAsync().get();
        }
        // Before the start: it may fail halfway or be cut off.
        Mark::Set();
        m_ours = true;

        if (winrt::Windows::Foundation::Metadata::ApiInformation::IsTypePresent(
                winrt::name_of<NetworkOperatorTetheringSessionAccessPointConfiguration>()))
        {
            m_name = NetworkName;
            m_password = password;
            const NetworkOperatorTetheringSessionAccessPointConfiguration config;
            config.Ssid(m_name);
            config.Passphrase(m_password);
            return m_manager.StartTetheringAsync(config).get().Status();
        }

        // Before Windows 11 24H2 a name and password cannot be set for one run only. The user's saved ones are used as they are.
        const auto config = m_manager.GetCurrentAccessPointConfiguration();
        m_name = config.Ssid();
        m_password = config.Passphrase();
        return m_manager.StartTetheringAsync().get().Status();
    }

    [[nodiscard]] const std::wstring& Name() const { return m_name; }
    [[nodiscard]] const std::wstring& Password() const { return m_password; }
    [[nodiscard]] bool Off() const { return m_manager.TetheringOperationalState() == TetheringOperationalState::Off; }

    // The hotspot keeps sharing the connection it started with, even if the internet now comes through another one.
    [[nodiscard]] bool InternetMoved() const
    {
        const auto internet = NetworkInformation::GetInternetConnectionProfile();
        if (!internet || AdapterId(internet) == m_sharedAdapter) return false;
        for (const auto& profile : NetworkInformation::GetConnectionProfiles())
        {
            if (profile.GetNetworkConnectivityLevel() == NetworkConnectivityLevel::InternetAccess
                && AdapterId(profile) == m_sharedAdapter)
                return false;
        }
        return true;
    }

private:
    winrt::guid m_sharedAdapter;
    NetworkOperatorTetheringManager m_manager;
    std::wstring m_name, m_password;
    bool m_ours = false;
};

const wchar_t* ErrorText(TetheringOperationStatus status)
{
    switch (status)
    {
    case TetheringOperationStatus::WiFiDeviceOff: return L"Wi-Fi is off, or this computer has no Wi-Fi adapter.";
    case TetheringOperationStatus::AlreadyOn:
        return L"Mobile hotspot is already on in Windows Settings. Turn it off there, InputHop will start its own.";
    default: return L"Windows did not allow the hotspot to start. Trying again...";
    }
}

// The hotspot adapter is a Wi-Fi adapter that is up and has no gateway.
std::wstring FindAddress()
{
    ULONG size = 64 * 1024;
    std::vector<uint8_t> buf(size);
    auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, list, &size) != NO_ERROR) return {};
    for (const auto* a = list; a; a = a->Next)
    {
        if (a->IfType != IF_TYPE_IEEE80211 || a->OperStatus != IfOperStatusUp || a->FirstGatewayAddress) continue;
        for (const auto* u = a->FirstUnicastAddress; u; u = u->Next)
        {
            const in_addr& ip = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr;
            if (ntohl(ip.s_addr) >> 16 == 0xA9FE) continue; // Temporary address, the real one is not assigned yet.
            wchar_t text[INET_ADDRSTRLEN]{};
            InetNtopW(AF_INET, &ip, text, INET_ADDRSTRLEN);
            return text;
        }
    }
    return {};
}
}

void Hotspot::Stop()
{
    if (!m_thread.joinable()) return;
    {
        std::scoped_lock lock(m_mutex);
        m_quit = true;
    }
    m_signal.notify_all();
    m_thread.join();
}

void Hotspot::Set(const std::wstring& password)
{
    {
        std::scoped_lock lock(m_mutex);
        m_password = password;
    }
    m_signal.notify_all();
    if (!password.empty() && !m_thread.joinable()) m_thread = std::thread([this] { ThreadMain(); });
}

std::wstring Hotspot::Text()
{
    std::scoped_lock lock(m_mutex);
    return m_text;
}

void Hotspot::SetText(const std::wstring& text)
{
    {
        std::scoped_lock lock(m_mutex);
        if (m_text == text) return;
        m_text = text;
    }
    m_onChange();
}

void Hotspot::ThreadMain()
{
    winrt::init_apartment();
    std::unique_ptr<AccessPoint> accessPoint;
    std::wstring password; // The one accessPoint is running with.
    std::unique_lock lock(m_mutex);
    while (!m_quit)
    {
        const std::wstring wanted = m_password;
        const auto changed = [&] { return m_password != wanted || m_quit; };
        auto nextCheck = CheckInterval;
        lock.unlock();
        try
        {
            // Windows turns the hotspot off by itself after sleep, or after 5 minutes without the second computer.
            // It comes back until the user unticks it here, even if it was turned off in Windows Settings.
            if (accessPoint && (wanted != password || accessPoint->Off() || accessPoint->InternetMoved())) accessPoint.reset();
            password = wanted;

            if (wanted.empty())
            {
                SetText(L"");
            }
            else if (!accessPoint)
            {
                SetText(L"Turning on Wi-Fi...");
                if (const auto profile = FindProfile())
                {
                    accessPoint = std::make_unique<AccessPoint>(profile);
                    const auto status = accessPoint->Start(wanted);
                    if (status == TetheringOperationStatus::Success)
                    {
                        nextCheck = std::chrono::seconds(0);
                    }
                    else
                    {
                        accessPoint.reset();
                        SetText(ErrorText(status));
                    }
                }
                else
                {
                    SetText(L"Windows has no network connection to create a hotspot from.");
                }
            }
            else
            {
                // The address does not appear immediately after the start.
                const std::wstring address = FindAddress();
                if (address.empty()) nextCheck = std::chrono::seconds(1);
                SetText(std::wstring(L"Network: ") + accessPoint->Name() + L"   Password: " + accessPoint->Password()
                        + L"\r\nThis computer's address on it: " + (address.empty() ? L"..." : address));
            }
        }
        catch (const winrt::hresult_error& e)
        {
            accessPoint.reset();
            SetText(L"Hotspot did not start: " + std::wstring(e.message()));
        }
        lock.lock();
        if (wanted.empty()) m_signal.wait(lock, changed);
        else m_signal.wait_for(lock, nextCheck, changed);
    }
}

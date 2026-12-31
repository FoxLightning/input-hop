#include "SystemProxy.h"

#include <windows.h>
#include <wininet.h>
#include <iterator>
#include <string>
#include <vector>

namespace
{
constexpr wchar_t BackupKey[] = L"Software\\InputHop\\SavedProxy";

struct Options
{
    DWORD flags = PROXY_TYPE_DIRECT;
    std::wstring server, bypass, script;
};

bool Apply(Options options)
{
    INTERNET_PER_CONN_OPTIONW items[4]{};
    items[0].dwOption = INTERNET_PER_CONN_FLAGS;
    items[0].Value.dwValue = options.flags;
    items[1].dwOption = INTERNET_PER_CONN_PROXY_SERVER;
    items[1].Value.pszValue = options.server.data();
    items[2].dwOption = INTERNET_PER_CONN_PROXY_BYPASS;
    items[2].Value.pszValue = options.bypass.data();
    items[3].dwOption = INTERNET_PER_CONN_AUTOCONFIG_URL;
    items[3].Value.pszValue = options.script.data();
    INTERNET_PER_CONN_OPTION_LISTW list{};
    list.dwSize = sizeof(list);
    list.dwOptionCount = static_cast<DWORD>(std::size(items));
    list.pOptions = items;
    if (!InternetSetOptionW(nullptr, INTERNET_OPTION_PER_CONNECTION_OPTION, &list, sizeof(list))) return false;
    InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0);
    InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
    return true;
}

std::wstring LoadText(const wchar_t* name)
{
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, BackupKey, name, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS) return {};
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1);
    if (RegGetValueW(HKEY_CURRENT_USER, BackupKey, name, RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS) return {};
    return buf.data();
}

// The flags are written last, so their presence means that the copy is complete.
bool LoadFlags(DWORD& flags)
{
    DWORD size = sizeof(flags);
    return RegGetValueW(HKEY_CURRENT_USER, BackupKey, L"flags", RRF_RT_REG_DWORD, nullptr, &flags, &size) == ERROR_SUCCESS;
}
}

void SystemProxy::Restore()
{
    Options saved;
    if (!LoadFlags(saved.flags)) return;
    saved.server = LoadText(L"server");
    saved.bypass = LoadText(L"bypass");
    saved.script = LoadText(L"script");
    if (Apply(saved)) RegDeleteTreeW(HKEY_CURRENT_USER, BackupKey);
}

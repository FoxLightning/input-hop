#include "WindowsUpdates.h"

#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <filesystem>
#include <fstream>
#include <thread>

namespace
{
namespace fs = std::filesystem;

// Where win/InputHop.wxs installs it.
fs::path InstalledExe()
{
    PWSTR folder = nullptr;
    fs::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder))) path = folder;
    CoTaskMemFree(folder);
    return path / L"Programs" / L"InputHop" / L"InputHop.exe";
}

std::string Download(const std::wstring& url)
{
    wchar_t host[256];
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.dwUrlPathLength = 1; // Not zero: then it points to the path inside url.
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return {};

    // It follows redirects, checks the certificate and gives up after 30 silent seconds.
    const HINTERNET session =
        WinHttpOpen(L"InputHop", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    const HINTERNET server = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    const HINTERNET request = WinHttpOpenRequest(server, L"GET", parts.lpszUrlPath, nullptr, WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    std::string out;
    char part[16 * 1024];
    DWORD size = 1;
    bool ok = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
           && WinHttpReceiveResponse(request, nullptr);
    while (ok && size)
    {
        ok = WinHttpReadData(request, part, sizeof(part), &size);
        if (ok) out.append(part, size);
    }
    for (const HINTERNET handle : {request, server, session}) WinHttpCloseHandle(handle);
    return ok ? out : std::string();
}
}

HANDLE PrepareInstall(const std::wstring& msi, const std::wstring& exe, const std::wstring& arguments)
{
    // InputHop has to end before its file is replaced, so a program of Windows waits for msiexec. It gets the paths as variables:
    // inside !..! no character has a special meaning.
    SetEnvironmentVariableW(L"INPUTHOP_MSI", msi.c_str());
    SetEnvironmentVariableW(L"INPUTHOP_EXE", exe.c_str());
    std::wstring command = L"cmd.exe /d /v:on /s /c \"start /wait \"\" msiexec.exe /i \"!INPUTHOP_MSI!\" /qn /norestart & "
                           L"start \"\" \"!INPUTHOP_EXE!\" "
                         + arguments + L"\"";
    wchar_t system[MAX_PATH];
    GetSystemDirectoryW(system, MAX_PATH);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW((std::wstring(system) + L"\\cmd.exe").c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, system, &startup, &process))
        return nullptr;
    CloseHandle(process.hProcess);
    return process.hThread;
}

// The MSI would put a second InputHop next to another copy, and the firewall and the autostart would still know only that one.
std::string WindowsUpdates::Package() const
{
    wchar_t own[MAX_PATH];
    GetModuleFileNameW(nullptr, own, MAX_PATH);
    std::error_code error;
    return fs::equivalent(own, InstalledExe(), error) ? "InputHop.msi" : "";
}

void WindowsUpdates::Fetch(const std::string& url, std::function<void(std::string)> done)
{
    std::thread(
        [address = std::wstring(url.begin(), url.end()), done = std::move(done), later = m_later]
        { later([done, file = Download(address)] { done(file); }); })
        .detach();
}

bool WindowsUpdates::Install(const std::string& package)
{
    std::error_code error;
    const fs::path msi = fs::temp_directory_path(error) / L"InputHop.msi";
    std::ofstream file(msi, std::ios::binary | std::ios::trunc);
    file << package;
    file.close();
    if (!file) return false;
    const HANDLE installer = PrepareInstall(msi, InstalledExe(), m_arguments());
    if (!installer) return false;
    m_quit();
    ResumeThread(installer);
    CloseHandle(installer);
    return true;
}

void WindowsUpdates::OpenPage(const std::string& url)
{
    ShellExecuteW(nullptr, L"open", std::wstring(url.begin(), url.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

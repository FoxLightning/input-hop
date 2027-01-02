#include "System.h"

#include <windows.h>
#include <bcrypt.h>

// With \\?\ in front Windows itself has no limit that matters. But the list for the Explorer has room for 259 characters.
const NameRules OwnNameRules{.windows = true, .longestPath = MAX_PATH - 1};

bool RandomBytes(void* out, size_t size)
{
    return BCRYPT_SUCCESS(
        BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

std::string OwnName()
{
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    if (!GetComputerNameW(name, &size)) return {};
    // Up to four bytes for each character.
    char out[MAX_COMPUTERNAME_LENGTH * 4];
    const int written = WideCharToMultiByte(CP_UTF8, 0, name, static_cast<int>(size), out, sizeof(out), nullptr, nullptr);
    return {out, static_cast<size_t>(written)};
}

int64_t ChangeTimeOf(const std::filesystem::path& file)
{
    // Whoever writes to it just now must not be in the way, and the other way round.
    const HANDLE handle = CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return 0;
    FILE_BASIC_INFO about{};
    const bool known = GetFileInformationByHandleEx(handle, FileBasicInfo, &about, sizeof(about));
    CloseHandle(handle);
    return known ? about.ChangeTime.QuadPart : 0;
}

void KeepThreadFast()
{
    // The thread with the hooks goes even higher. It hands its events to these threads, so they must not wait for a busy program.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    // InputHop mostly has no visible window. Then Windows 11 slows the whole program down, and a pause of 4 ms may take 16.
    // The second call takes the place of the first, so it names both. An older Windows refuses it and keeps the first.
    for (const ULONG what : {PROCESS_POWER_THROTTLING_EXECUTION_SPEED,
                             PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION})
    {
        PROCESS_POWER_THROTTLING_STATE never{PROCESS_POWER_THROTTLING_CURRENT_VERSION, what, 0};
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &never, sizeof(never));
    }
}

void KeepThreadSlow() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

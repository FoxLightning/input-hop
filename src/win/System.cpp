#include "System.h"

#include <windows.h>
#include <bcrypt.h>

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

// Windows does not slow these threads down. The thread with the hooks raises its own priority.
void KeepThreadFast() {}

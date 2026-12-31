#include "System.h"

#include <windows.h>
#include <bcrypt.h>

bool RandomBytes(void* out, size_t size)
{
    return BCRYPT_SUCCESS(
        BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

// Windows does not slow these threads down. The thread with the hooks raises its own priority.
void KeepThreadFast() {}

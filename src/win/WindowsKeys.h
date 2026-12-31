#pragma once
#include <windows.h>

#include "Keys.h"

// A key as Windows names it.
struct WindowsKey
{
    WORD scan = 0; // 0 if the key is known only by its virtual code.
    bool extended = false;
    WORD virtualCode = 0; // 0 if the scan code is enough.
};

// NoKey if there is no such key in the table.
KeyUsage UsageFromWindows(DWORD scan, bool extended, DWORD virtualCode);
// Empty if Windows has no such key.
WindowsKey WindowsFromUsage(KeyUsage usage);

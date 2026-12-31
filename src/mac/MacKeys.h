#pragma once
#include <cstdint>

#include "Keys.h"

constexpr int NoMacKey = -1;
constexpr int MacCapsLock = 0x39;

// The macOS code of the key (kVK_...), or NoMacKey. Both codes name the place of a key, so the layout stays the Mac's own.
int MacKeyFromUsage(KeyUsage usage);
// The macOS code of a media key (NX_KEYTYPE_...), or NoMacKey.
int MacMediaKeyFromUsage(KeyUsage usage);

// CGEventFlags that the key adds while it is held: the general one and the bit that tells left from right. 0 if not a modifier.
uint64_t MacModifierFlags(int key);
// CGEventFlags that a real keyboard sets for the key itself. Some shortcuts do not work without them.
uint64_t MacOwnFlags(int key);

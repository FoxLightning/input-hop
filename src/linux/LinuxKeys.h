#pragma once
#include <cstdint>

#include "Keys.h"

// A key as the Linux kernel names it (KEY_... in linux/input-event-codes.h). 0 is no key.
constexpr uint32_t NoLinuxKey = 0;

// NoKey if there is no such key in the table.
KeyUsage UsageFromLinux(uint32_t code);
// NoLinuxKey if Linux has no such key.
uint32_t LinuxFromUsage(KeyUsage usage);

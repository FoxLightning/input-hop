#pragma once
#include "Keys.h"

// Codes from the USB HID Usage Tables, written here by hand so that a mistake in the program is noticed.
constexpr KeyUsage UsageA = 0x0007'0004, UsageHome = 0x0007'004A, UsagePause = 0x0007'0048, UsageNumLock = 0x0007'0053;
constexpr KeyUsage UsagePageUp = 0x0007'004B, UsagePageDown = 0x0007'004E;
constexpr KeyUsage UsageLeftCtrl = 0x0007'00E0, UsageLeftAlt = 0x0007'00E2, UsageLeftWin = 0x0007'00E3;
constexpr KeyUsage UsageRightCtrl = 0x0007'00E4, UsageRightAlt = 0x0007'00E6;
constexpr KeyUsage UsageVolumeUp = 0x000C'00E9;

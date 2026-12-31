#pragma once
#include <cstdint>

// A key by its place on the keyboard, the same on every system: a code from the USB HID Usage Tables,
// the page in the high half and the key in the low one. Every system translates its own codes.
using KeyUsage = uint32_t;

constexpr KeyUsage KeyboardPage = 0x0007'0000; // Letters, digits, modifiers.
constexpr KeyUsage ConsumerPage = 0x000C'0000; // Volume, music, browser keys.

constexpr KeyUsage NoKey = 0;
constexpr KeyUsage KeyHome = KeyboardPage | 0x4A, KeyPageUp = KeyboardPage | 0x4B, KeyPageDown = KeyboardPage | 0x4E;
constexpr KeyUsage KeyLeftCtrl = KeyboardPage | 0xE0, KeyLeftAlt = KeyboardPage | 0xE2;
constexpr KeyUsage KeyRightCtrl = KeyboardPage | 0xE4, KeyRightAlt = KeyboardPage | 0xE6;
constexpr KeyUsage KeyLeftWin = KeyboardPage | 0xE3, KeyRightWin = KeyboardPage | 0xE7; // Command on a Mac.

constexpr KeyUsage SwapCtrlAndWin(KeyUsage key)
{
    switch (key)
    {
    case KeyLeftCtrl: return KeyLeftWin;
    case KeyLeftWin: return KeyLeftCtrl;
    case KeyRightCtrl: return KeyRightWin;
    case KeyRightWin: return KeyRightCtrl;
    default: return key;
    }
}

// The other computer may send anything.
constexpr bool IsPossibleKey(KeyUsage key)
{
    const uint32_t page = key & 0xFFFF'0000, id = key & 0xFFFF;
    return (page == KeyboardPage && id >= 0x04 && id <= 0xE7) || (page == ConsumerPage && id >= 0x01 && id <= 0x3FF);
}

#include "LinuxKeys.h"

#include <linux/input-event-codes.h>
#include <algorithm>
#include <iterator>

namespace
{
struct Row
{
    KeyUsage usage;
    uint16_t code;
};

constexpr Row Key(uint16_t id, uint16_t code) { return {KeyboardPage | id, code}; }
constexpr Row Media(uint16_t id, uint16_t code) { return {ConsumerPage | id, code}; }

// The same pairs as in the kernel (drivers/hid/hid-input.c). If a code has several, the first row is the one that is sent.
// clang-format off
constexpr Row Table[] = {
    Key(0x04, KEY_A), Key(0x05, KEY_B), Key(0x06, KEY_C), Key(0x07, KEY_D), Key(0x08, KEY_E), Key(0x09, KEY_F), Key(0x0A, KEY_G),
    Key(0x0B, KEY_H), Key(0x0C, KEY_I), Key(0x0D, KEY_J), Key(0x0E, KEY_K), Key(0x0F, KEY_L), Key(0x10, KEY_M), Key(0x11, KEY_N),
    Key(0x12, KEY_O), Key(0x13, KEY_P), Key(0x14, KEY_Q), Key(0x15, KEY_R), Key(0x16, KEY_S), Key(0x17, KEY_T), Key(0x18, KEY_U),
    Key(0x19, KEY_V), Key(0x1A, KEY_W), Key(0x1B, KEY_X), Key(0x1C, KEY_Y), Key(0x1D, KEY_Z),
    Key(0x1E, KEY_1), Key(0x1F, KEY_2), Key(0x20, KEY_3), Key(0x21, KEY_4), Key(0x22, KEY_5),
    Key(0x23, KEY_6), Key(0x24, KEY_7), Key(0x25, KEY_8), Key(0x26, KEY_9), Key(0x27, KEY_0),
    Key(0x28, KEY_ENTER), Key(0x29, KEY_ESC), Key(0x2A, KEY_BACKSPACE), Key(0x2B, KEY_TAB), Key(0x2C, KEY_SPACE),
    Key(0x2D, KEY_MINUS), Key(0x2E, KEY_EQUAL), Key(0x2F, KEY_LEFTBRACE), Key(0x30, KEY_RIGHTBRACE), Key(0x31, KEY_BACKSLASH),
    Key(0x32, KEY_BACKSLASH), // The same place on European keyboards.
    Key(0x33, KEY_SEMICOLON), Key(0x34, KEY_APOSTROPHE), Key(0x35, KEY_GRAVE),
    Key(0x36, KEY_COMMA), Key(0x37, KEY_DOT), Key(0x38, KEY_SLASH), Key(0x39, KEY_CAPSLOCK),
    Key(0x3A, KEY_F1), Key(0x3B, KEY_F2), Key(0x3C, KEY_F3), Key(0x3D, KEY_F4), Key(0x3E, KEY_F5), Key(0x3F, KEY_F6),
    Key(0x40, KEY_F7), Key(0x41, KEY_F8), Key(0x42, KEY_F9), Key(0x43, KEY_F10), Key(0x44, KEY_F11), Key(0x45, KEY_F12),
    Key(0x46, KEY_SYSRQ), Key(0x47, KEY_SCROLLLOCK), Key(0x48, KEY_PAUSE), Key(0x49, KEY_INSERT), Key(0x4A, KEY_HOME),
    Key(0x4B, KEY_PAGEUP), Key(0x4C, KEY_DELETE), Key(0x4D, KEY_END), Key(0x4E, KEY_PAGEDOWN),
    Key(0x4F, KEY_RIGHT), Key(0x50, KEY_LEFT), Key(0x51, KEY_DOWN), Key(0x52, KEY_UP),
    Key(0x53, KEY_NUMLOCK), Key(0x54, KEY_KPSLASH), Key(0x55, KEY_KPASTERISK), Key(0x56, KEY_KPMINUS), Key(0x57, KEY_KPPLUS),
    Key(0x58, KEY_KPENTER), Key(0x59, KEY_KP1), Key(0x5A, KEY_KP2), Key(0x5B, KEY_KP3), Key(0x5C, KEY_KP4), Key(0x5D, KEY_KP5),
    Key(0x5E, KEY_KP6), Key(0x5F, KEY_KP7), Key(0x60, KEY_KP8), Key(0x61, KEY_KP9), Key(0x62, KEY_KP0), Key(0x63, KEY_KPDOT),
    Key(0x64, KEY_102ND), Key(0x65, KEY_COMPOSE), Key(0x67, KEY_KPEQUAL),
    Key(0x68, KEY_F13), Key(0x69, KEY_F14), Key(0x6A, KEY_F15), Key(0x6B, KEY_F16), Key(0x6C, KEY_F17), Key(0x6D, KEY_F18),
    Key(0x6E, KEY_F19), Key(0x6F, KEY_F20), Key(0x70, KEY_F21), Key(0x71, KEY_F22), Key(0x72, KEY_F23), Key(0x73, KEY_F24),
    Key(0x85, KEY_KPCOMMA), Key(0x87, KEY_RO), Key(0x88, KEY_KATAKANAHIRAGANA), Key(0x89, KEY_YEN), // Brazil, Japan
    Key(0x8A, KEY_HENKAN), Key(0x8B, KEY_MUHENKAN),
    Key(0x90, KEY_HANGEUL), Key(0x91, KEY_HANJA), // Korea
    Key(0xE0, KEY_LEFTCTRL), Key(0xE1, KEY_LEFTSHIFT), Key(0xE2, KEY_LEFTALT), Key(0xE3, KEY_LEFTMETA),
    Key(0xE4, KEY_RIGHTCTRL), Key(0xE5, KEY_RIGHTSHIFT), Key(0xE6, KEY_RIGHTALT), Key(0xE7, KEY_RIGHTMETA),

    Media(0xE2, KEY_MUTE), Media(0xEA, KEY_VOLUMEDOWN), Media(0xE9, KEY_VOLUMEUP),
    Media(0xB5, KEY_NEXTSONG), Media(0xB6, KEY_PREVIOUSSONG), Media(0xB7, KEY_STOPCD), Media(0xCD, KEY_PLAYPAUSE),
    Media(0x18A, KEY_MAIL), Media(0x183, KEY_CONFIG), Media(0x194, KEY_FILE), Media(0x192, KEY_CALC),
    Media(0x221, KEY_SEARCH), Media(0x223, KEY_HOMEPAGE), Media(0x224, KEY_BACK), Media(0x225, KEY_FORWARD),
    Media(0x226, KEY_STOP), Media(0x227, KEY_REFRESH), Media(0x22A, KEY_BOOKMARKS),
};
// clang-format on
}

KeyUsage UsageFromLinux(uint32_t code)
{
    const auto* row = std::ranges::find(Table, code, &Row::code);
    return row == std::end(Table) ? NoKey : row->usage;
}

uint32_t LinuxFromUsage(KeyUsage usage)
{
    const auto* row = std::ranges::find(Table, usage, &Row::usage);
    return row == std::end(Table) ? NoLinuxKey : row->code;
}

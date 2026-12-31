#pragma once
#include <cstdint>

enum class MsgType : uint8_t { Hello = 1, Ping, Enter, Leave, Move, Button, Wheel, Pong, Key };

// The side of the first computer where the second one stands.
enum class Side : uint8_t { Right = 0, Left, Top, Bottom };

struct Msg
{
    MsgType type = MsgType::Ping;
    uint8_t a = 0; // Enter: Side; Button: index; Wheel: 1 = horizontal; Key: 1 = extended
    uint8_t b = 0; // Button, Key: 1 = pressed
    uint8_t reserved = 0;
    // Move: dx; Wheel: delta; Enter/Leave: position along the edge, 0..EdgeScale; Ping/Pong: time the Ping was sent, us;
    // Key: scan code
    int32_t x = 0;
    int32_t y = 0; // Move: dy; Pong: how long the reply waited to be sent, us; Key: virtual code
};
static_assert(sizeof(Msg) == 12, "wire format");

constexpr int32_t EdgeScale = 65535;

// Left, right, middle, back, forward.
constexpr uint8_t ButtonCount = 5;

// Windows codes, on every system.
struct KeyCode
{
    int32_t scan = 0; // The place of the key. 0 if it has none, like some media keys.
    int32_t virtualCode = 0;
    bool extended = false;
};

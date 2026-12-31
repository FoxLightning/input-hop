#pragma once
#include <cstdint>

enum class MsgType : uint8_t { Hello = 1, Ping, Enter, Leave, Move, Button, Wheel, Pong, Key };

// The side of the first computer where the second one stands.
enum class Side : uint8_t { Right = 0, Left, Top, Bottom };

struct Msg
{
    MsgType type = MsgType::Ping;
    uint8_t a = 0; // Enter: Side or NoSide; Button: index; Wheel: 1 = horizontal
    uint8_t b = 0; // Button, Key: 1 = pressed
    uint8_t reserved = 0;
    // Move: dx; Wheel: delta; Enter/Leave: position along the edge, 0..EdgeScale; Ping/Pong: time the Ping was sent, us;
    // Key: KeyUsage
    int32_t x = 0;
    int32_t y = 0; // Move: dy; Pong: how long the reply waited to be sent, us
};
static_assert(sizeof(Msg) == 12, "wire format");

constexpr int32_t EdgeScale = 65535;

// Enter: the cursor has not come through an edge.
constexpr uint8_t NoSide = 4;

// Left, right, middle, back, forward.
constexpr uint8_t ButtonCount = 5;

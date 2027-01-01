#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

enum class MsgType : uint8_t { Hello = 1, Ping, Enter, Leave, Move, Button, Wheel, Pong, Key, Version, Channel };

// The side of the first computer where the second one stands.
enum class Side : uint8_t { Right = 0, Left, Top, Bottom };

struct Msg
{
    MsgType type = MsgType::Ping;
    // Enter: Side or NoSide; Button: index; Wheel: 1 = horizontal; Version: UpdateState;
    // Channel: where the version to install is, 1 = test, 0 = release
    uint8_t a = 0;
    // Button, Key: 1 = pressed; Enter: 1 = to the middle of the screen. 4.1.1 and older do not know that and use x
    uint8_t b = 0;
    uint8_t reserved = 0;
    // Move: dx; Wheel: delta; Enter/Leave: position along the edge, 0..EdgeScale; Ping/Pong: time the Ping was sent, us;
    // Key: KeyUsage; Version: the version of the client; Channel: the version to install. 4.1.0 and 4.1.1 also
    // send 0, for the channel alone: it is ignored
    int32_t x = 0;
    int32_t y = 0; // Move: dy; Pong: how long the reply waited to be sent, us
};
static_assert(sizeof(Msg) == 12, "wire format");

constexpr int32_t EdgeScale = 65535;

// Enter: the client has no side, so no edge returns the cursor.
constexpr uint8_t NoSide = 4;

// Left, right, middle, back, forward.
constexpr uint8_t ButtonCount = 5;

// What is with the update of a client. It tells this together with its version, after connecting and after every change.
enum class UpdateState : uint8_t { Ready, Working, Failed, ByHand };

// Which computer it is. A client makes it once and keeps it: addresses change, and names may repeat.
using ClientId = std::array<uint8_t, 16>;

// How a client introduces itself to the host.
struct ClientInfo
{
    ClientId id{};
    std::string name; // UTF-8, not longer than MaxNameSize.
};
constexpr size_t MaxNameSize = 64;

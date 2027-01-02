#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

enum class MsgType : uint8_t {
    Hello = 1,
    Ping,
    Enter,
    Leave,
    Move,
    Button,
    Wheel,
    Pong,
    Key,
    Version,
    Channel,

    // The clipboard, see Copy.h. These five go from a client to the host.
    // x: the port where the client takes connections for the clipboard, 0: none, -1: the clipboard is off there.
    Listening,
    // Somebody has copied something there. a: CopyKind; x: how many; y: its own number for this copy. None with x = 1: something
    // that InputHop cannot send, with x = 0: the clipboard is empty now.
    Copied,
    // It is getting something. a: CopyKind, None: no longer; b: CopyProblem; reserved: how many wait behind it;
    // x: the file that is on its way << 16 | how many; y: percent.
    Getting,
    // It is giving something. a: CopyKind, None: no longer; x: how many.
    Giving,
    // It cannot reach the computer with this copy, so that one has to connect to it. x and y: the ticket.
    // The host passes it on, after a Ticket. Then x and y are the address and the port, address 0: the host itself.
    Call,

    // These three go from the host to a client.
    // The ticket that the next message is about, or 0: the host sends one before every Grant, Offer and Call. Whoever shows it gets
    // the copy. x and y: the ticket.
    Ticket,
    // The ticket is for the copy with the number x. Without a ticket: give nothing to anybody any more, and end what is going on.
    // Or x = 1: there is a newer copy, and only who has pasted just before that may still have this one. Then y is the number of
    // the newer one if it was made here and cannot be sent, like a picture, otherwise 0.
    Grant,
    // The ticket is for a copy on another computer. a: CopyKind; x: its address, 0: the host itself; y: how many << 16 | its
    // port, 0: it has to be called; b = 1: fetch it now, see Settings::textAhead. Without a ticket: what was offered is gone. Then
    // x = 1: this computer was paused, and what it is getting ends too.
    Offer,

    // 5.0.0 and the published 5.0.1 do not know these two and ignore them.
    // From a client to the host, after Getting: how fast it comes. x: KB per second, 0: not known.
    Speed,
    // From the host to every client, before the first Offer and after every change. x: GB, y: files, see CopyLimits.
    Limits,
};

constexpr bool IsAboutClipboard(MsgType type) { return type >= MsgType::Listening && type <= MsgType::Limits; }

// The side of the first computer where the second one stands.
enum class Side : uint8_t { Right = 0, Left, Top, Bottom };

struct Msg
{
    MsgType type = MsgType::Ping;
    // Hello: Purpose; Enter: Side or NoSide; Button: index; Wheel: 1 = horizontal; Version: UpdateState;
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

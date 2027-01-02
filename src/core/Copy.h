#pragma once
#include <cstdint>
#include <optional>

#include "Message.h"

// What somebody has copied. The numbers travel between the computers.
enum class CopyKind : uint8_t {
    None,
    Text,
    Files, // Several, or one file.
    Folder // Exactly one.
};

struct CopyInfo
{
    CopyKind kind = CopyKind::None;
    uint16_t count = 0; // Of files and folders. What is inside a folder does not count.
    bool operator==(const CopyInfo&) const = default;
};

// Why something was not inserted. The numbers travel between the computers.
enum class CopyProblem : uint8_t {
    None,
    Unreachable, // Neither of the two computers can connect to the other.
    Gone,        // The copy is not there any more.
    Lost,        // The connection has ended or stands still.
    TooLarge,
    NoSpace,
    Changed,  // A file changed while it was read.
    Disk,     // This computer cannot write the files.
    Refused,  // The other computer does not keep to the rules.
    Nothing,  // All of it had to be left out.
    LeftOut,  // It was inserted, but without some of the files.
    Cancelled // By the user.
};

// What the window shows about the clipboard of one computer.
struct CopyState
{
    CopyInfo copied = {}; // It has the last copy.
    CopyInfo giving = {};
    CopyInfo getting = {};
    uint16_t current = 0; // Of getting.count, from 1 on.
    uint8_t percent = 0, waiting = 0;
    bool broken = false; // The connection has ended, and it waits for a new one.
    CopyProblem problem = CopyProblem::None; // Of the last thing that was inserted there.
    bool operator==(const CopyState&) const = default;
};

// The two messages about it that a client sends. Apply: false if the message is another one or has nonsense in it.
Msg GettingMessage(const CopyState& state);
Msg GivingMessage(const CopyInfo& info);
bool Apply(CopyState& state, const Msg& msg);

// None if this version does not know it.
CopyKind ToCopyKind(uint8_t number);

// A ticket is a random number that the host makes for every copy. 0 is none.
Msg TicketMessage(MsgType type, uint64_t ticket);
uint64_t TicketOf(const Msg& msg);

// The rest of Offer.
struct Place
{
    uint32_t address = 0;
    uint16_t port = 0;
};
// ahead: a text has to be there before somebody pastes it.
Msg OfferMessage(const CopyInfo& info, Place place, bool ahead = false);
bool IsAhead(const Msg& offer);
CopyInfo OfferedCopy(const Msg& msg);
Place OfferedPlace(const Msg& msg);

#include "Copy.h"

#include <algorithm>

namespace
{
constexpr uint32_t High(uint32_t pair) { return pair >> 16; }
constexpr uint32_t Low(uint32_t pair) { return pair & 0xFFFF; }
// Of the kind in Getting.
constexpr uint8_t BrokenBit = 0x80;
int32_t Pair(uint16_t high, uint16_t low) { return static_cast<int32_t>(uint32_t{high} << 16 | low); }
}

CopyKind ToCopyKind(uint8_t number)
{
    return number <= static_cast<uint8_t>(CopyKind::Folder) ? static_cast<CopyKind>(number) : CopyKind::None;
}

bool IsGoingOn(const CopyState& state)
{
    return state.getting.kind != CopyKind::None || state.giving.kind != CopyKind::None;
}

Msg GettingMessage(const CopyState& state)
{
    Msg msg;
    msg.type = MsgType::Getting;
    msg.a = static_cast<uint8_t>(static_cast<uint8_t>(state.getting.kind) | (state.broken ? BrokenBit : 0));
    msg.b = static_cast<uint8_t>(state.problem);
    msg.reserved = state.waiting;
    msg.x = Pair(state.current, state.getting.count);
    msg.y = state.percent;
    return msg;
}

Msg SpeedMessage(uint32_t speed)
{
    Msg msg;
    msg.type = MsgType::Speed;
    msg.x = static_cast<int32_t>(std::min<uint32_t>(speed, INT32_MAX));
    return msg;
}

Msg GivingMessage(const CopyInfo& info)
{
    Msg msg;
    msg.type = MsgType::Giving;
    msg.a = static_cast<uint8_t>(info.kind);
    msg.x = info.count;
    return msg;
}

bool Apply(CopyState& state, const Msg& msg)
{
    const auto x = static_cast<uint32_t>(msg.x);
    if (msg.type == MsgType::Giving)
    {
        state.giving = {ToCopyKind(msg.a), static_cast<uint16_t>(Low(x))};
        return true;
    }
    const auto isComing = [&] { return state.getting.kind != CopyKind::None && !state.broken; };
    if (msg.type == MsgType::Speed)
    {
        state.speed = isComing() ? static_cast<uint32_t>(std::max(msg.x, 0)) : 0;
        return true;
    }
    if (msg.type != MsgType::Getting || msg.b > static_cast<uint8_t>(CopyProblem::Cancelled)) return false;
    state.getting = {ToCopyKind(msg.a & ~BrokenBit), static_cast<uint16_t>(Low(x))};
    state.broken = msg.a & BrokenBit;
    state.current = static_cast<uint16_t>(High(x));
    state.percent = static_cast<uint8_t>(std::clamp(msg.y, 0, 100));
    state.waiting = msg.reserved;
    state.problem = static_cast<CopyProblem>(msg.b);
    if (!isComing()) state.speed = 0;
    return true;
}

Msg TicketMessage(MsgType type, uint64_t ticket)
{
    Msg msg;
    msg.type = type;
    msg.x = static_cast<int32_t>(static_cast<uint32_t>(ticket));
    msg.y = static_cast<int32_t>(static_cast<uint32_t>(ticket >> 32));
    return msg;
}

uint64_t TicketOf(const Msg& msg) { return static_cast<uint32_t>(msg.x) | uint64_t{static_cast<uint32_t>(msg.y)} << 32; }

Msg OfferMessage(const CopyInfo& info, Place place, bool ahead)
{
    Msg msg;
    msg.type = MsgType::Offer;
    msg.a = static_cast<uint8_t>(info.kind);
    msg.x = static_cast<int32_t>(place.address);
    msg.y = Pair(info.count, place.port);
    msg.b = ahead && info.kind == CopyKind::Text;
    return msg;
}

// Never files: they may be large, and the disk is not ours to fill.
bool IsAhead(const Msg& offer) { return offer.b == 1 && OfferedCopy(offer).kind == CopyKind::Text; }

CopyInfo OfferedCopy(const Msg& msg) { return {ToCopyKind(msg.a), static_cast<uint16_t>(High(static_cast<uint32_t>(msg.y)))}; }

Place OfferedPlace(const Msg& msg)
{
    return {static_cast<uint32_t>(msg.x), static_cast<uint16_t>(Low(static_cast<uint32_t>(msg.y)))};
}

Msg LimitsMessage(const CopyLimits& limits)
{
    Msg msg;
    msg.type = MsgType::Limits;
    msg.x = limits.gigabytes;
    msg.y = limits.files;
    return msg;
}

CopyLimits LimitsOf(const Msg& msg)
{
    return {.gigabytes = std::clamp(msg.x, 1, LargestLimits.gigabytes), .files = std::clamp(msg.y, 1, LargestLimits.files)};
}

#include "CopyRouter.h"

#include <algorithm>
#include <utility>

#include "System.h"

namespace
{
constexpr std::chrono::milliseconds CallInterval{50};
// As in SharedClipboard.
constexpr std::chrono::seconds LateTime{10};
}

CopyRouter::Member* CopyRouter::Find(uint32_t number)
{
    const auto it = std::ranges::find_if(m_members, [&](const Member& m) { return m.computer.number == number; });
    return it == m_members.end() ? nullptr : &*it;
}

bool CopyRouter::SetComputers(const std::vector<Computer>& computers)
{
    const std::scoped_lock lock(m_mutex);
    std::vector<Member> members;
    for (const Computer& computer : computers)
    {
        const Member* const old = Find(computer.number);
        members.push_back(old ? *old : Member{});
        members.back().computer = computer;
    }
    std::vector<uint32_t> paused;
    for (const Member& member : members)
        if (const Member* const old = Find(member.computer.number); member.computer.paused && (!old || !old->computer.paused))
            paused.push_back(member.computer.number);
    m_members = std::move(members);
    // Before every offer.
    const CopyLimits limits = m_limits;
    for (Member& member : m_members)
        if (std::exchange(member.limits, limits) != limits) member.computer.post(LimitsMessage(limits));
    bool changed = !paused.empty();
    // First this: the others need a computer with the copy.
    if (m_copy && !Find(m_copy->from))
    {
        m_copy.reset();
        changed = true;
    }
    for (const uint32_t number : paused) EndAll(*Find(number));
    for (auto it = m_early.begin(); it != m_early.end();)
    {
        Member* const member = Find(it->first);
        if (member && !member->computer.paused) TakeCopy(*member, it->second);
        changed = changed || member;
        it = member ? m_early.erase(it) : it + 1;
    }
    Offer();
    return changed;
}

// A paused computer gives nothing and gets nothing, also nothing that has begun already.
void CopyRouter::EndAll(Member& paused)
{
    const Computer& c = paused.computer;
    const bool gives = m_copy && m_copy->from == c.number, knows = m_copy && paused.offered == m_copy->ticket;
    paused.offered = paused.before = 0;
    if (m_late && m_late->from == c.number) m_late.reset();
    paused.state.copied = {};
    c.post(TicketMessage(MsgType::Ticket, 0));
    Msg grant;
    grant.type = MsgType::Grant;
    c.post(grant);
    c.post(TicketMessage(MsgType::Ticket, 0));
    c.post(OfferMessage({}, {.address = 1, .port = 0}));
    if (gives) m_copy.reset();
    // Otherwise it could still show the old one.
    else if (knows) GiveTicket();
}

// A new one for the last copy. Those who have pasted nothing yet hear about it from Offer.
void CopyRouter::GiveTicket()
{
    const uint64_t old = m_copy->ticket;
    do
        if (!RandomBytes(&m_copy->ticket, sizeof(m_copy->ticket))) return m_copy.reset();
    while (!m_copy->ticket || m_copy->ticket == old);
    Member* const source = Find(m_copy->from);
    source->computer.post(TicketMessage(MsgType::Ticket, m_copy->ticket));
    Msg grant;
    grant.type = MsgType::Grant;
    grant.x = m_copy->number;
    source->computer.post(grant);
}

// There is a newer one.
void CopyRouter::Forget()
{
    if (!m_copy) return;
    if (Member* const source = Find(m_copy->from))
    {
        source->state.copied = {};
        source->computer.post(TicketMessage(MsgType::Ticket, 0));
        Msg grant;
        grant.type = MsgType::Grant;
        grant.x = 1;
        source->computer.post(grant);
    }
    for (Member& member : m_members)
    {
        if (member.offered != m_copy->ticket) continue;
        member.before = member.offered;
        member.calledBefore = member.called;
    }
    m_late = std::exchange(m_copy, std::nullopt);
    m_lateUntil = std::chrono::steady_clock::now() + LateTime;
}

void CopyRouter::TakeCopy(Member& from, const Msg& msg)
{
    const CopyInfo info{ToCopyKind(msg.a), static_cast<uint16_t>(std::clamp(msg.x, 0, 0xFFFF))};
    if (info.kind == CopyKind::None)
    {
        // It is still the last copy of all computers, only nobody else can have it. But an empty clipboard is no copy: some
        // programs take a password away again after a while.
        if (m_copy && (info.count || m_copy->from == from.computer.number)) Forget();
        if (!info.count) return;
        // Until it knows that the host has heard of it, it ignores every offer.
        from.computer.post(TicketMessage(MsgType::Ticket, 0));
        Msg grant;
        grant.type = MsgType::Grant;
        grant.x = 1;
        grant.y = msg.y;
        from.computer.post(grant);
        return;
    }
    Forget();
    from.state.copied = info;
    // Nobody wants to know any more what was with the one before.
    for (Member& member : m_members) member.state.problem = CopyProblem::None;
    m_copy = LastCopy{.from = from.computer.number, .ticket = 0, .number = msg.y, .info = info};
    GiveTicket();
}

void CopyRouter::PassCall(Member& from, uint64_t ticket)
{
    const auto now = std::chrono::steady_clock::now();
    const bool late = m_late && m_late->ticket == ticket && from.before == ticket && now < m_lateUntil;
    // Only for the one that knows this ticket from here.
    if (!late && (!m_copy || ticket != m_copy->ticket || from.offered != ticket)) return;
    if (from.computer.number != Host && !from.computer.port) return;
    // Each one makes the other computer go through its files. Nobody needs more than one for a paste.
    auto& called = late ? from.calledBefore : from.called;
    if (now - called < CallInterval) return;
    called = now;
    Msg call;
    call.type = MsgType::Call;
    call.x = static_cast<int32_t>(from.computer.address);
    call.y = from.computer.port;
    const Member* const source = Find(late ? m_late->from : m_copy->from);
    if (!source) return;
    source->computer.post(TicketMessage(MsgType::Ticket, ticket));
    source->computer.post(call);
}

void CopyRouter::Offer()
{
    for (Member& member : m_members)
    {
        const Computer& c = member.computer;
        const bool gets = m_copy && !c.paused && m_copy->from != c.number;
        const Member* const source = gets ? Find(m_copy->from) : nullptr;
        // No client can be reached from the host: there the client connects, as for the mouse.
        const uint16_t port = source && c.number != Host ? source->computer.port : 0;
        // The source may have found a port only now.
        if (gets && (member.offered == m_copy->ticket ? member.port != port : c.active))
        {
            if (std::exchange(member.offered, m_copy->ticket) != m_copy->ticket) member.called = {};
            member.port = port;
            c.post(TicketMessage(MsgType::Ticket, m_copy->ticket));
            c.post(OfferMessage(m_copy->info, {source->computer.address, port}, m_textAhead));
        }
        else if (member.offered && (!gets || member.offered != m_copy->ticket))
        {
            member.offered = 0;
            c.post(TicketMessage(MsgType::Ticket, 0));
            c.post(OfferMessage({}, {}));
        }
    }
}

bool CopyRouter::Handle(uint32_t from, const Msg& msg)
{
    const std::scoped_lock lock(m_mutex);
    Member* const member = Find(from);
    if (!member)
    {
        constexpr size_t MaxEarly = 16;
        if (msg.type != MsgType::Copied) return false;
        if (m_early.size() >= MaxEarly) m_early.erase(m_early.begin());
        m_early.emplace_back(from, msg);
        return false;
    }
    const CopyState old = member->state;
    switch (msg.type)
    {
    case MsgType::Copied:
        if (member->computer.paused) return false;
        TakeCopy(*member, msg);
        Offer();
        // Also for the computer that had the copy before.
        return true;
    case MsgType::Call:
        if (!member->computer.paused) PassCall(*member, TicketOf(msg));
        return false;
    default: Apply(member->state, msg); return member->state != old;
    }
}

CopyState CopyRouter::StateOf(uint32_t number) const
{
    const std::scoped_lock lock(m_mutex);
    const auto it = std::ranges::find_if(m_members, [&](const Member& m) { return m.computer.number == number; });
    return it == m_members.end() ? CopyState{} : it->state;
}

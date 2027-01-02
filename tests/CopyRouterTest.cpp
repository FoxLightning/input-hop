#include "CopyRouter.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using testing::ElementsAre;
using testing::IsEmpty;

constexpr CopyInfo OneText{CopyKind::Text, 1}, ThreeFiles{CopyKind::Files, 3}, OneFolder{CopyKind::Folder, 1};

std::string Text(const CopyInfo& info)
{
    static constexpr const char* Names[] = {"nothing", "text", "files", "folder"};
    const std::string name = Names[static_cast<size_t>(info.kind)];
    return info.kind == CopyKind::None ? name : std::to_string(info.count) + " " + name;
}

TEST(Copy, GettingArrivesAsItWasSent)
{
    const CopyState states[] = {
        {},
        {.copied = {}, .giving = {}, .getting = ThreeFiles, .current = 2, .percent = 90, .waiting = 1},
        // The largest numbers have the sign bit of the message.
        {.copied = {},
         .giving = {},
         .getting = {CopyKind::Files, 65535},
         .current = 65535,
         .percent = 100,
         .waiting = 255,
         .problem = CopyProblem::Cancelled},
        {.copied = {}, .giving = {}, .getting = OneFolder, .percent = 57, .broken = true},
    };
    for (const CopyState& state : states)
    {
        CopyState arrived;
        EXPECT_TRUE(Apply(arrived, GettingMessage(state)));
        EXPECT_EQ(arrived, state);
    }
}

TEST(Copy, TheSpeedArrivesAsItWasSent)
{
    const CopyState before{.copied = OneText, .giving = OneText, .getting = ThreeFiles, .current = 1, .percent = 5};
    for (const uint32_t speed : {0U, 1U, 114'688U, static_cast<uint32_t>(INT32_MAX)})
    {
        CopyState arrived = before;
        EXPECT_TRUE(Apply(arrived, SpeedMessage(speed)));
        EXPECT_EQ(arrived.speed, speed);
        // The next percent do not take it away.
        EXPECT_TRUE(Apply(arrived, GettingMessage(before)));
        EXPECT_EQ(arrived.speed, speed);
        arrived.speed = 0;
        EXPECT_EQ(arrived, before);
    }
    CopyState state = before;
    EXPECT_TRUE(Apply(state, SpeedMessage(UINT32_MAX)));
    EXPECT_EQ(state.speed, static_cast<uint32_t>(INT32_MAX));
    Msg wrong = SpeedMessage(1);
    wrong.x = -1;
    EXPECT_TRUE(Apply(state, wrong));
    EXPECT_EQ(state.speed, 0U);
}

TEST(Copy, WithoutATransferThereIsNoSpeed)
{
    CopyState state;
    EXPECT_TRUE(Apply(state, SpeedMessage(5)));
    EXPECT_EQ(state, CopyState{});
    for (const CopyState& end : {CopyState{}, CopyState{.getting = ThreeFiles, .broken = true}})
    {
        state = {.getting = ThreeFiles, .speed = 5};
        EXPECT_TRUE(Apply(state, GettingMessage(end)));
        EXPECT_EQ(state, end);
        EXPECT_TRUE(Apply(state, SpeedMessage(5)));
        EXPECT_EQ(state, end);
    }
}

TEST(Copy, TheLimitsArriveAsTheyWereSent)
{
    for (const CopyLimits& limits : {CopyLimits{}, LargestLimits, CopyLimits{.gigabytes = 1, .files = 1}})
    {
        const Msg msg = LimitsMessage(limits);
        EXPECT_EQ(msg.type, MsgType::Limits);
        EXPECT_TRUE(IsAboutClipboard(msg.type));
        EXPECT_EQ(LimitsOf(msg), limits);
    }
    EXPECT_EQ(LimitsOf(LimitsMessage({.gigabytes = INT32_MAX, .files = INT32_MAX})), LargestLimits);
    for (const int nonsense : {0, -1, INT32_MIN})
        EXPECT_EQ(LimitsOf(LimitsMessage({.gigabytes = nonsense, .files = nonsense})), (CopyLimits{.gigabytes = 1, .files = 1}));
}

TEST(Copy, GivingArrivesAsItWasSent)
{
    for (const CopyInfo& info : {CopyInfo{}, OneText, OneFolder, CopyInfo{CopyKind::Files, 65535}})
    {
        CopyState arrived;
        EXPECT_TRUE(Apply(arrived, GivingMessage(info)));
        EXPECT_EQ(arrived, (CopyState{.copied = {}, .giving = info}));
    }
}

TEST(Copy, GettingAndGivingDoNotTouchEachOther)
{
    const CopyState before{.copied = OneText, .giving = OneFolder, .getting = ThreeFiles, .current = 1, .percent = 5};
    CopyState state = before;
    EXPECT_TRUE(Apply(state, GivingMessage({})));
    EXPECT_EQ(state.getting, before.getting);
    EXPECT_EQ(state.copied, before.copied);
    state.broken = true;
    EXPECT_TRUE(Apply(state, GettingMessage({})));
    EXPECT_EQ(state, (CopyState{.copied = OneText}));
}

TEST(Copy, ATicketArrivesAsItWasSent)
{
    for (const uint64_t ticket : {uint64_t{0}, uint64_t{1}, uint64_t{0x80000000}, uint64_t{0xFFFFFFFF}, uint64_t{1} << 32,
                                  uint64_t{1} << 63, uint64_t{0x89ABCDEF01234567}, uint64_t{0x01234567FEDCBA98}, UINT64_MAX})
    {
        const Msg msg = TicketMessage(MsgType::Call, ticket);
        EXPECT_EQ(msg.type, MsgType::Call);
        EXPECT_EQ(TicketOf(msg), ticket);
    }
}

TEST(Copy, AnOfferArrivesAsItWasSent)
{
    const std::pair<CopyInfo, Place> offers[] = {
        {{}, {}}, {OneText, {0, 24800}}, {ThreeFiles, {0xC0A8000B, 0}}, {{CopyKind::Files, 65535}, {UINT32_MAX, 65535}}};
    for (const auto& [info, place] : offers)
    {
        const Msg msg = OfferMessage(info, place);
        EXPECT_EQ(msg.type, MsgType::Offer);
        EXPECT_EQ(OfferedCopy(msg), info);
        EXPECT_EQ(OfferedPlace(msg).address, place.address);
        EXPECT_EQ(OfferedPlace(msg).port, place.port);
    }
}

TEST(Copy, OnlyTextIsSentAhead)
{
    EXPECT_TRUE(IsAhead(OfferMessage(OneText, {}, true)));
    EXPECT_FALSE(IsAhead(OfferMessage(OneText, {})));
    EXPECT_FALSE(IsAhead(OfferMessage(ThreeFiles, {}, true)));
    EXPECT_FALSE(IsAhead(OfferMessage({}, {}, true)));
    Msg files = OfferMessage(ThreeFiles, {});
    files.b = 1;
    EXPECT_FALSE(IsAhead(files));
}

TEST(Copy, UnknownKindsAreNothing)
{
    for (const CopyKind kind : {CopyKind::None, CopyKind::Text, CopyKind::Files, CopyKind::Folder})
        EXPECT_EQ(ToCopyKind(static_cast<uint8_t>(kind)), kind);
    for (int number = static_cast<int>(CopyKind::Folder) + 1; number <= UINT8_MAX; ++number)
    {
        EXPECT_EQ(ToCopyKind(static_cast<uint8_t>(number)), CopyKind::None);
        Msg msg = OfferMessage(OneText, {});
        msg.a = static_cast<uint8_t>(number);
        EXPECT_EQ(OfferedCopy(msg).kind, CopyKind::None);
    }
}

TEST(Copy, OtherMessagesAndUnknownProblemsChangeNothing)
{
    const CopyState before{.copied = OneText, .giving = OneText, .getting = ThreeFiles, .current = 1, .percent = 5};
    CopyState state = before;
    Msg msg = GettingMessage({});
    for (int type = 0; type <= UINT8_MAX; ++type)
    {
        msg.type = static_cast<MsgType>(type);
        if (msg.type == MsgType::Getting || msg.type == MsgType::Giving || msg.type == MsgType::Speed) continue;
        EXPECT_FALSE(Apply(state, msg)) << type;
    }
    msg.type = MsgType::Getting;
    for (int problem = static_cast<int>(CopyProblem::Cancelled) + 1; problem <= UINT8_MAX; ++problem)
    {
        msg.b = static_cast<uint8_t>(problem);
        EXPECT_FALSE(Apply(state, msg)) << problem;
    }
    EXPECT_EQ(state, before);
}

TEST(Copy, PercentStayBetweenZeroAndAHundred)
{
    const std::pair<int32_t, int> cases[] = {{INT32_MIN, 0}, {-1, 0},    {0, 0},          {100, 100},
                                             {101, 100},     {256, 100}, {INT32_MAX, 100}};
    for (const auto& [sent, shown] : cases)
    {
        Msg msg = GettingMessage({.copied = {}, .giving = {}, .getting = OneText});
        msg.y = sent;
        CopyState state;
        EXPECT_TRUE(Apply(state, msg));
        EXPECT_EQ(state.percent, shown) << sent;
    }
}

// The host and two clients. The cursor is on the host.
class CopyRouterTest : public testing::Test
{
protected:
    // The numbers of the connections are not those of the places in the list.
    static constexpr uint32_t Host = CopyRouter::Host, First = 11, Second = 12, Stranger = 99;
    // As large as they can be, because in a message they are numbers with a sign.
    static constexpr Ip4 FirstAddress = 0xC0A8000B, SecondAddress = 0xC0A8000C;
    static constexpr uint16_t HostPort = 40000, FirstPort = 50011, SecondPort = 50012;

    CopyRouterTest()
    {
        computers = {Make(Host, 0, HostPort), Make(First, FirstAddress, FirstPort), Make(Second, SecondAddress, SecondPort)};
        GoTo(Host);
    }

    // What one computer has been told. It understands the messages as SharedClipboard does.
    struct Ear
    {
        std::vector<std::string> all;
        uint64_t next = 0; // For the message after it.
        bool hasNext = false;
        std::atomic<uint64_t> granted{0}, offered{0};
        std::vector<CopyLimits> limits; // Not in all: every computer hears them as soon as it is there.
    };

    CopyRouter::Computer Make(uint32_t number, Ip4 address, uint16_t port)
    {
        CopyRouter::Computer computer;
        computer.number = number;
        computer.address = address;
        computer.port = port;
        computer.post = [this, ear = &ears[number]](const Msg& msg) { Hear(*ear, msg); };
        return computer;
    }

    // Has no lock of its own: the router never calls two at once, and tsan would see it.
    void Hear(Ear& ear, const Msg& msg)
    {
        if (msg.type == MsgType::Limits)
        {
            EXPECT_FALSE(ear.hasNext) << "between a ticket and its message";
            ear.limits.push_back(LimitsOf(msg));
            return;
        }
        EXPECT_FALSE(ear.limits.empty()) << "they come before everything else";
        std::string text;
        switch (msg.type)
        {
        case MsgType::Ticket:
            ear.next = TicketOf(msg);
            text = "Ticket " + (ear.next ? std::to_string(NumberOf(ear.next)) : "none");
            break;
        case MsgType::Grant:
            EXPECT_TRUE(ear.hasNext) << "a grant without its ticket";
            ear.granted = ear.next;
            text = ear.next ? "Grant " + std::to_string(msg.x) : "Grant nothing";
            if (!ear.next && msg.y) text += " after " + std::to_string(msg.y);
            break;
        case MsgType::Offer:
            EXPECT_TRUE(ear.hasNext) << "an offer without its ticket";
            EXPECT_EQ(ear.next != 0, OfferedCopy(msg).kind != CopyKind::None);
            ear.offered = ear.next;
            text = "Offer " + Text(OfferedCopy(msg));
            if (ear.next) text += " at " + PlaceText(OfferedPlace(msg));
            break;
        case MsgType::Call: text = "Call " + PlaceText({static_cast<uint32_t>(msg.x), static_cast<uint16_t>(msg.y)}); break;
        default: text = "? " + std::to_string(static_cast<int>(msg.type)); break;
        }
        ear.hasNext = msg.type == MsgType::Ticket;
        ear.all.push_back(text);
    }
    // The first copy of a test has the ticket 1, the next one 2. The one with the copy hears about it first.
    size_t NumberOf(uint64_t ticket)
    {
        const auto it = std::ranges::find(tickets, ticket);
        if (it != tickets.end()) return static_cast<size_t>(it - tickets.begin()) + 1;
        tickets.push_back(ticket);
        return tickets.size();
    }
    static std::string PlaceText(Place place)
    {
        const std::string name = place.address == 0             ? "host"
                               : place.address == FirstAddress  ? "first"
                               : place.address == SecondAddress ? "second"
                                                                : "?";
        return name + ":" + std::to_string(place.port);
    }

    // Since the last time.
    std::vector<std::string> Heard(uint32_t number) { return std::exchange(ears[number].all, {}); }
    void HeardAll()
    {
        for (auto& [number, ear] : ears) ear.all.clear();
    }
    // Which copy this computer may give or paste, 0: none.
    size_t Granted(uint32_t number) { return ears[number].granted ? NumberOf(ears[number].granted) : 0; }
    size_t Offered(uint32_t number) { return ears[number].offered ? NumberOf(ears[number].offered) : 0; }

    bool Tell() { return router.SetComputers(computers); }
    CopyRouter::Computer& Of(uint32_t number) { return *std::ranges::find(computers, number, &CopyRouter::Computer::number); }
    bool GoTo(uint32_t number)
    {
        for (CopyRouter::Computer& c : computers) c.active = c.number == number;
        return Tell();
    }
    bool Pause(uint32_t number, bool paused = true)
    {
        Of(number).paused = paused;
        return Tell();
    }
    bool Disconnect(uint32_t number)
    {
        std::erase_if(computers, [&](const CopyRouter::Computer& c) { return c.number == number; });
        return Tell();
    }

    // own: the number that the computer itself has for its copy.
    bool Copy(uint32_t from, const CopyInfo& info, int32_t own = 1)
    {
        Msg msg;
        msg.type = MsgType::Copied;
        msg.a = static_cast<uint8_t>(info.kind);
        msg.x = info.count;
        msg.y = own;
        return router.Handle(from, msg);
    }
    void Call(uint32_t from, uint64_t ticket)
    {
        EXPECT_FALSE(router.Handle(from, TicketMessage(MsgType::Call, ticket))) << "nothing new for the window";
    }

    // What the window has to show in this row.
    std::string Shown(uint32_t number)
    {
        const CopyState s = router.StateOf(number);
        std::string out;
        const auto add = [&](const std::string& text) { out += (out.empty() ? "" : ", ") + text; };
        if (s.copied.kind != CopyKind::None) add("copied " + Text(s.copied));
        if (s.giving.kind != CopyKind::None) add("giving " + Text(s.giving));
        if (s.getting.kind != CopyKind::None)
            add("getting " + std::to_string(s.current) + "/" + Text(s.getting) + " " + std::to_string(s.percent) + "% +"
                + std::to_string(s.waiting));
        if (s.problem != CopyProblem::None) add("problem");
        return out;
    }

    // What has to be true at any time, whatever has happened before.
    void CheckWhatEverybodyKnows()
    {
        uint64_t last = 0;
        for (const CopyRouter::Computer& c : computers)
        {
            const uint64_t granted = ears[c.number].granted;
            EXPECT_EQ(granted != 0, router.StateOf(c.number).copied.kind != CopyKind::None) << c.number;
            EXPECT_TRUE(!granted || !last) << "two computers have the last copy";
            if (granted) last = granted;
        }
        for (const CopyRouter::Computer& c : computers)
        {
            const Ear& ear = ears[c.number];
            EXPECT_TRUE(!ear.offered || ear.offered == last) << c.number << " was offered a copy that is gone";
            EXPECT_TRUE(!ear.offered || !ear.granted) << c.number << " was offered its own copy";
            EXPECT_TRUE(!c.paused || (!ear.offered && !ear.granted)) << c.number << " is paused";
            if (c.active && !c.paused && !ear.granted)
            {
                EXPECT_EQ(ear.offered, last) << c.number << " has the cursor";
            }
        }
    }

    std::map<uint32_t, Ear> ears;
    std::vector<uint64_t> tickets;
    std::vector<CopyRouter::Computer> computers;
    CopyRouter router;
};

TEST_F(CopyRouterTest, OnlyTheComputerWithTheCursorIsOfferedTheCopy)
{
    EXPECT_TRUE(Copy(First, ThreeFiles, 7));
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Grant 7"));
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket 1", "Offer 3 files at first:0"));
    EXPECT_THAT(Heard(Second), IsEmpty());
}

TEST_F(CopyRouterTest, TheOfferComesWithTheCursor)
{
    Copy(Host, OneText, 7);
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket 1", "Grant 7"));
    EXPECT_THAT(Heard(First), IsEmpty());
    EXPECT_FALSE(GoTo(First)) << "the window shows the same";
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Offer 1 text at host:40000"));
    EXPECT_THAT(Heard(Second), IsEmpty());
    EXPECT_THAT(Heard(Host), IsEmpty());
}

TEST_F(CopyRouterTest, TheOfferStaysWhenTheCursorLeaves)
{
    Copy(Host, OneText);
    GoTo(First);
    HeardAll();
    GoTo(Second);
    EXPECT_THAT(Heard(First), IsEmpty());
    EXPECT_EQ(Offered(First), 1U);
    EXPECT_EQ(Offered(Second), 1U);
    GoTo(First);
    EXPECT_THAT(Heard(First), IsEmpty()) << "it knows it already";
}

TEST_F(CopyRouterTest, TheComputerWithTheCopyIsNotOfferedIt)
{
    GoTo(First);
    Copy(First, OneText, 7);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Grant 7"));
    GoTo(Host);
    GoTo(First);
    EXPECT_THAT(Heard(First), IsEmpty());
}

TEST_F(CopyRouterTest, TheSameComputersAgainAndAgainAreToldNothing)
{
    for (int i = 0; i < 3; ++i) EXPECT_FALSE(Tell());
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty()) << "nobody has copied anything";
    Copy(First, OneText);
    GoTo(Second);
    Pause(Host);
    HeardAll();
    for (int i = 0; i < 3; ++i) EXPECT_FALSE(Tell());
    std::ranges::reverse(computers);
    EXPECT_FALSE(Tell());
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty());
}

TEST_F(CopyRouterTest, AClientLearnsWhereTheOtherOneTakesConnections)
{
    Copy(First, OneFolder);
    GoTo(Second);
    EXPECT_THAT(Heard(Second), ElementsAre("Ticket 1", "Offer 1 folder at first:50011"));
}

TEST_F(CopyRouterTest, WithoutAPortTheOtherOneHasToBeCalled)
{
    Of(First).port = 0;
    Copy(First, OneText);
    GoTo(Second);
    EXPECT_THAT(Heard(Second), ElementsAre("Ticket 1", "Offer 1 text at first:0"));
}

// The port of a client was taken at first, and it has tried again some seconds later.
TEST_F(CopyRouterTest, APortThatIsOpenLaterIsToldToo)
{
    Of(First).port = 0;
    Copy(First, OneText);
    GoTo(Second);
    Heard(Second);
    Of(First).port = FirstPort;
    Tell();
    EXPECT_THAT(Heard(Second), ElementsAre("Ticket 1", "Offer 1 text at first:50011"));
}

TEST_F(CopyRouterTest, ANewCopyTakesThePlaceOfTheOldOne)
{
    Copy(First, ThreeFiles);
    GoTo(Second);
    HeardAll();
    EXPECT_TRUE(Copy(Host, OneText, 8));
    EXPECT_THAT(Heard(First), ElementsAre("Ticket none", "Grant nothing"));
    EXPECT_THAT(Heard(Host), testing::IsSupersetOf({"Ticket 2", "Grant 8"}));
    EXPECT_THAT(Heard(Second), ElementsAre("Ticket 2", "Offer 1 text at host:40000"));
    EXPECT_EQ(Shown(First), "");
    EXPECT_EQ(Shown(Host), "copied 1 text");
    EXPECT_EQ(Offered(Host), 0U) << "it was offered the files before";
}

TEST_F(CopyRouterTest, TheOldSourceIsOfferedTheNewCopy)
{
    GoTo(First);
    Copy(First, OneText);
    Copy(Second, OneText);
    EXPECT_EQ(Granted(First), 0U);
    EXPECT_EQ(Offered(First), 2U);
    EXPECT_EQ(Granted(Second), 2U);
}

TEST_F(CopyRouterTest, TheNextCopyOfTheSameComputerHasAnotherTicket)
{
    Copy(First, OneText, 1);
    HeardAll();
    EXPECT_TRUE(Copy(First, ThreeFiles, 2));
    EXPECT_EQ(Granted(First), 2U);
    EXPECT_EQ(Heard(First).back(), "Grant 2");
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket 2", "Offer 3 files at first:0"));
    EXPECT_EQ(Shown(First), "copied 3 files");
}

TEST_F(CopyRouterTest, EveryCopyHasATicketOfItsOwn)
{
    for (int i = 0; i < 100; ++i) Copy(i % 2 ? First : Second, OneText, i);
    EXPECT_EQ(tickets.size(), 100U);
}

TEST_F(CopyRouterTest, AnOutdatedOfferIsWithdrawnWhereTheCursorIsNot)
{
    Copy(Host, OneText);
    GoTo(First);
    GoTo(Second);
    HeardAll();
    Copy(Host, ThreeFiles);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket none", "Offer nothing"));
    EXPECT_THAT(Heard(Second), ElementsAre("Ticket 2", "Offer 3 files at host:40000"));
    GoTo(First);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 2", "Offer 3 files at host:40000"));
}

TEST_F(CopyRouterTest, TheCopyIsGoneWhenItsComputerDisconnects)
{
    Copy(First, OneText);
    GoTo(Second);
    HeardAll();
    EXPECT_TRUE(Disconnect(First)) << "the window has to clear the field";
    EXPECT_THAT(Heard(First), IsEmpty()) << "there is nobody any more";
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket none", "Offer nothing"));
    EXPECT_THAT(Heard(Second), ElementsAre("Ticket none", "Offer nothing"));
    EXPECT_EQ(Shown(First), "");
    EXPECT_FALSE(Tell());
    Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), IsEmpty());
}

TEST_F(CopyRouterTest, TheCopyIsGoneWhenItsComputerConnectsOnceMore)
{
    constexpr uint32_t Again = 13;
    Copy(First, OneText);
    // Between two looks of the host: the old connection is gone and the new one is there.
    std::erase_if(computers, [](const CopyRouter::Computer& c) { return c.number == First; });
    computers.push_back(Make(Again, FirstAddress, FirstPort));
    EXPECT_TRUE(Tell());
    EXPECT_EQ(Offered(Host), 0U);
    EXPECT_EQ(Shown(Again), "");
    EXPECT_THAT(Heard(Again), IsEmpty());
    Copy(Again, ThreeFiles);
    EXPECT_EQ(Offered(Host), 2U);
}

TEST_F(CopyRouterTest, TheCopyStaysWhenAnotherComputerDisconnects)
{
    Copy(First, OneText);
    HeardAll();
    EXPECT_FALSE(Disconnect(Second));
    EXPECT_THAT(Heard(First), IsEmpty());
    EXPECT_THAT(Heard(Host), IsEmpty());
    EXPECT_EQ(Shown(First), "copied 1 text");
}

TEST_F(CopyRouterTest, NothingIsLeftWhenTheHostStops)
{
    Copy(Host, OneText);
    Copy(First, OneText);
    HeardAll();
    const std::vector<CopyRouter::Computer> all = std::exchange(computers, {});
    EXPECT_TRUE(Tell());
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty());
    // The host has the same number when it starts again.
    computers = {all.front()};
    EXPECT_FALSE(Tell());
    EXPECT_THAT(Heard(Host), IsEmpty());
    EXPECT_EQ(Shown(Host), "");
}

TEST_F(CopyRouterTest, APausedComputerGivesNothing)
{
    Copy(First, OneText);
    HeardAll();
    EXPECT_TRUE(Pause(First));
    EXPECT_THAT(Heard(First), ElementsAre("Ticket none", "Grant nothing", "Ticket none", "Offer nothing"));
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket none", "Offer nothing"));
    EXPECT_EQ(Shown(First), "");

    EXPECT_FALSE(Copy(First, ThreeFiles));
    EXPECT_FALSE(Pause(First, false)) << "what it has copied before does not come back";
    EXPECT_THAT(Heard(First), IsEmpty());
    EXPECT_THAT(Heard(Host), IsEmpty());

    EXPECT_TRUE(Copy(First, ThreeFiles));
    EXPECT_EQ(Offered(Host), Granted(First));
    EXPECT_EQ(Shown(First), "copied 3 files");
}

TEST_F(CopyRouterTest, ACopyOnAPausedComputerLeavesTheLastOneAlone)
{
    Pause(First);
    Copy(Second, OneText);
    HeardAll();
    EXPECT_FALSE(Copy(First, ThreeFiles));
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty());
    EXPECT_EQ(Shown(Second), "copied 1 text");
}

TEST_F(CopyRouterTest, APausedComputerGetsNothing)
{
    Pause(First);
    GoTo(First);
    HeardAll();
    Copy(Host, OneText);
    EXPECT_THAT(Heard(First), IsEmpty());
    Pause(First, false);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Offer 1 text at host:40000"));
    HeardAll();
    Pause(First);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket none", "Grant nothing", "Ticket none", "Offer nothing"));
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket 2", "Grant 1")) << "the same copy, but the old ticket is worth nothing";
    EXPECT_EQ(Shown(Host), "copied 1 text");
}

// Both between two looks of the host.
TEST_F(CopyRouterTest, OneGoesWhileAnotherIsPaused)
{
    Copy(First, OneText);
    GoTo(Second);
    std::erase_if(computers, [](const CopyRouter::Computer& c) { return c.number == First; });
    EXPECT_TRUE(Pause(Second));
    EXPECT_EQ(Offered(Second), 0U);
    EXPECT_EQ(Offered(Host), 0U);
    EXPECT_TRUE(Copy(Host, OneText));
}

// It has connected a moment ago, and the host has not looked yet.
TEST_F(CopyRouterTest, AVeryEarlyCopyIsNotLost)
{
    const CopyRouter::Computer first = Of(First);
    std::erase_if(computers, [](const CopyRouter::Computer& c) { return c.number == First; });
    Tell();
    Copy(First, OneText);
    computers.push_back(first);
    EXPECT_TRUE(Tell());
    EXPECT_EQ(Shown(First), "copied 1 text");
    EXPECT_EQ(Offered(Host), Granted(First));
}

TEST_F(CopyRouterTest, WhenTheClipboardIsTurnedOffNobodyHasAnything)
{
    Copy(First, OneText);
    for (CopyRouter::Computer& c : computers) c.paused = true;
    EXPECT_TRUE(Tell());
    for (const uint32_t number : {Host, First, Second})
    {
        EXPECT_EQ(Granted(number), 0U);
        EXPECT_EQ(Offered(number), 0U);
    }
}

TEST_F(CopyRouterTest, SomethingThatCannotBeSentTakesThePlaceOfWhatTheComputerHad)
{
    Copy(First, OneText);
    HeardAll();
    EXPECT_TRUE(Copy(First, {}));
    EXPECT_THAT(Heard(First), ElementsAre("Ticket none", "Grant nothing"));
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket none", "Offer nothing"));
    EXPECT_EQ(Shown(First), "");
}

// There is one last copy for all computers, also when nobody else can have it.
TEST_F(CopyRouterTest, SomethingThatCannotBeSentTakesThePlaceOfTheCopyOfAnotherComputer)
{
    Copy(First, OneText);
    HeardAll();
    EXPECT_TRUE(Copy(Second, {CopyKind::None, 1}));
    EXPECT_THAT(Heard(First), ElementsAre("Ticket none", "Grant nothing"));
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket none", "Offer nothing"));
    EXPECT_EQ(Shown(First), "");
}

// Until then it ignores every offer.
TEST_F(CopyRouterTest, TheHostAnswersWhatCannotBeSent)
{
    Copy(Second, {CopyKind::None, 1}, 7);
    EXPECT_THAT(Heard(Second), ElementsAre("Ticket none", "Grant nothing after 7"));
    Copy(Second, {}, 8);
    EXPECT_THAT(Heard(Second), IsEmpty());
}

// Some programs empty the clipboard after a while because a password was in it.
TEST_F(CopyRouterTest, AnEmptyClipboardLeavesTheCopyOfAnotherComputer)
{
    Copy(First, OneText);
    HeardAll();
    Copy(Second, {});
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty());
    EXPECT_EQ(Shown(First), "copied 1 text");
    EXPECT_EQ(Shown(Second), "");
}

// A laptop has a keyboard of its own: a picture can be copied there while the cursor is elsewhere. An offer would throw it away.
TEST_F(CopyRouterTest, AnOlderCopyDoesNotReplaceSomethingThatCannotBeSent)
{
    Copy(First, OneText);
    Copy(Second, {CopyKind::None, 1});
    Heard(Second);
    GoTo(Second);
    EXPECT_THAT(Heard(Second), IsEmpty());
    Copy(First, ThreeFiles);
    EXPECT_EQ(Offered(Second), 2U) << "but a newer one does";
}

TEST_F(CopyRouterTest, ACallTellsTheComputerWithTheCopyWhereToConnect)
{
    Copy(First, OneText);
    GoTo(Second);
    HeardAll();
    Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Call second:50012"));
    Call(Host, tickets[0]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Call host:40000"));
    EXPECT_THAT(Heard(Second), IsEmpty());
    EXPECT_THAT(Heard(Host), IsEmpty());
}

TEST_F(CopyRouterTest, ACallIsPassedOnlyForTheRightTicket)
{
    Copy(First, OneText);
    GoTo(Second);
    Copy(First, OneText);
    HeardAll();
    for (const uint64_t ticket : {uint64_t{0}, tickets[0] + 1, tickets[1] + 1, tickets[1] ^ uint64_t{1} << 63})
        Call(Second, ticket);
    EXPECT_THAT(Heard(First), IsEmpty());
    Call(Second, tickets[1]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 2", "Call second:50012"));
}

// The user has pasted, and in the same moment there is a newer copy.
TEST_F(CopyRouterTest, AWhileAfterANewCopyTheOldOneCanStillBeCalled)
{
    Copy(First, OneText);
    GoTo(Second);
    Copy(Host, ThreeFiles);
    HeardAll();
    Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Call second:50012"));
    EXPECT_THAT(Heard(Host), IsEmpty());
    Call(Host, tickets[0]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Call host:40000")) << "it was offered there too";

    Pause(First);
    HeardAll();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), IsEmpty()) << "a paused computer gives nothing";
}

// Nobody needs two for the same paste. But they may be for two different ones.
TEST_F(CopyRouterTest, CallsAtTheSameTimeArePassedOncePerCopy)
{
    Copy(First, OneText);
    GoTo(Second);
    HeardAll();
    for (int i = 0; i < 3; ++i) Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Call second:50012"));
    Copy(Host, ThreeFiles);
    HeardAll();
    for (int i = 0; i < 3; ++i)
    {
        Call(Second, tickets[1]);
        Call(Second, tickets[0]);
    }
    EXPECT_THAT(Heard(Host), ElementsAre("Ticket 2", "Call second:50012"));
    EXPECT_THAT(Heard(First), IsEmpty()) << "it was called for that a moment ago";
}

TEST_F(CopyRouterTest, NobodyCanCallForWhatItWasNotOffered)
{
    Call(Second, 0);
    Copy(First, OneText);
    HeardAll();
    Call(Second, tickets[0]);
    Call(First, tickets[0]);
    Call(Stranger, tickets[0]);
    EXPECT_THAT(Heard(First), IsEmpty());
    GoTo(Second);
    Pause(Second);
    HeardAll();
    for (const uint64_t ticket : std::vector(tickets)) Call(Second, ticket);
    EXPECT_THAT(Heard(First), IsEmpty());
}

TEST_F(CopyRouterTest, ACallIsAlsoPassedWhenTheCursorHasLeft)
{
    Copy(First, OneText);
    GoTo(Second);
    GoTo(Host);
    Heard(First);
    Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Call second:50012"));
}

TEST_F(CopyRouterTest, WhoTakesNoConnectionsCannotCall)
{
    Of(Second).port = 0;
    Copy(First, OneText);
    GoTo(Second);
    Heard(First);
    Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), IsEmpty());
    Of(Second).port = SecondPort;
    Tell();
    Call(Second, tickets[0]);
    EXPECT_THAT(Heard(First), ElementsAre("Ticket 1", "Call second:50012"));
}

TEST_F(CopyRouterTest, TheWindowShowsATransfer)
{
    Copy(First, ThreeFiles);
    GoTo(Second);
    HeardAll();
    EXPECT_TRUE(router.Handle(First, GivingMessage(ThreeFiles)));
    CopyState progress{.copied = {}, .giving = {}, .getting = ThreeFiles, .current = 2, .percent = 90, .waiting = 1};
    EXPECT_TRUE(router.Handle(Second, GettingMessage(progress)));
    EXPECT_EQ(Shown(First), "copied 3 files, giving 3 files");
    EXPECT_EQ(Shown(Second), "getting 2/3 files 90% +1");
    EXPECT_EQ(Shown(Host), "");

    EXPECT_FALSE(router.Handle(Second, GettingMessage(progress))) << "the same once more";
    progress.percent = 91;
    EXPECT_TRUE(router.Handle(Second, GettingMessage(progress)));

    EXPECT_TRUE(router.Handle(Second, GettingMessage({})));
    EXPECT_TRUE(router.Handle(First, GivingMessage({})));
    EXPECT_EQ(Shown(First), "copied 3 files");
    EXPECT_EQ(Shown(Second), "");
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty()) << "only the window shows it";
}

TEST_F(CopyRouterTest, TheWindowShowsHowFastATransferIs)
{
    Copy(First, ThreeFiles);
    GoTo(Second);
    EXPECT_FALSE(router.Handle(Second, SpeedMessage(500))) << "nothing is coming there";
    router.Handle(Second, GettingMessage({.copied = {}, .giving = {}, .getting = ThreeFiles, .current = 2, .percent = 90}));
    EXPECT_TRUE(router.Handle(Second, SpeedMessage(500)));
    EXPECT_FALSE(router.Handle(Second, SpeedMessage(500))) << "the same once more";
    EXPECT_EQ(router.StateOf(Second).speed, 500U);
    EXPECT_EQ(router.StateOf(First).speed, 0U);
    router.Handle(Second, GettingMessage({}));
    EXPECT_EQ(router.StateOf(Second).speed, 0U);
}

TEST_F(CopyRouterTest, EveryComputerKnowsTheLimits)
{
    const auto expect = [&](const std::vector<CopyLimits>& limits)
    {
        for (const uint32_t number : {Host, First, Second}) EXPECT_EQ(ears[number].limits, limits) << number;
    };
    expect({CopyLimits{}});
    Tell();
    GoTo(Second);
    expect({CopyLimits{}});

    constexpr CopyLimits More{.gigabytes = 2000, .files = 500'000};
    router.SetLimits(More);
    // Also who is paused now: nobody tells it later.
    Pause(First);
    Pause(First, false);
    expect({CopyLimits{}, More});

    // It has connected again, and this may be another one.
    Disconnect(Second);
    computers.push_back(Make(Stranger, SecondAddress, SecondPort));
    Tell();
    EXPECT_EQ(ears[Stranger].limits, std::vector{More});
    EXPECT_EQ(ears[First].limits.size(), 2U);
}

TEST_F(CopyRouterTest, AnOldTransferIsStillShownAfterANewCopy)
{
    Copy(First, ThreeFiles);
    router.Handle(First, GivingMessage(ThreeFiles));
    router.Handle(Host, GettingMessage({.copied = {}, .giving = {}, .getting = ThreeFiles, .current = 1, .percent = 5}));
    Copy(Second, OneText);
    EXPECT_EQ(Shown(First), "giving 3 files");
    EXPECT_EQ(Shown(Second), "copied 1 text");
    EXPECT_EQ(Shown(Host), "getting 1/3 files 5% +0");
}

TEST_F(CopyRouterTest, AProblemIsShownUntilSomebodyCopiesSomething)
{
    Copy(First, OneText);
    EXPECT_TRUE(router.Handle(Host, GettingMessage({.problem = CopyProblem::Unreachable})));
    GoTo(Second);
    EXPECT_EQ(Shown(Host), "problem");
    EXPECT_EQ(router.StateOf(Host).problem, CopyProblem::Unreachable);
    Copy(First, OneText);
    EXPECT_EQ(Shown(Host), "") << "nobody wants the old one any more";
}

TEST_F(CopyRouterTest, WhatAComputerWasDoingIsGoneWithIt)
{
    router.Handle(First, GivingMessage(OneText));
    router.Handle(First, GettingMessage({.problem = CopyProblem::Disk}));
    EXPECT_EQ(Shown(First), "giving 1 text, problem");
    Disconnect(First);
    EXPECT_EQ(Shown(First), "");
    EXPECT_EQ(Shown(Stranger), "");
}

TEST_F(CopyRouterTest, AnUnknownComputerChangesNothing)
{
    Copy(First, OneText);
    HeardAll();
    EXPECT_FALSE(Copy(Stranger, ThreeFiles));
    EXPECT_FALSE(Copy(Stranger, {}));
    EXPECT_FALSE(router.Handle(Stranger, GivingMessage(OneText)));
    EXPECT_FALSE(router.Handle(Stranger, GettingMessage({.problem = CopyProblem::Disk})));
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty());
    EXPECT_EQ(Shown(Stranger), "");
    EXPECT_EQ(Shown(First), "copied 1 text");
}

TEST_F(CopyRouterTest, AnUnknownKindIsSomethingThatCannotBeSent)
{
    Msg msg;
    msg.type = MsgType::Copied;
    msg.x = 1;
    for (const int kind : {4, 127, 128, 255})
    {
        Copy(First, OneText);
        msg.a = static_cast<uint8_t>(kind);
        router.Handle(First, msg);
        EXPECT_EQ(Granted(First), 0U) << kind;
        EXPECT_EQ(Offered(Host), 0U) << kind;
        EXPECT_EQ(Shown(First), "") << kind;
    }
}

TEST_F(CopyRouterTest, TheNumberOfFilesStaysInItsLimits)
{
    Msg msg;
    msg.type = MsgType::Copied;
    msg.a = static_cast<uint8_t>(CopyKind::Files);
    const std::pair<int32_t, int> cases[] = {{INT32_MIN, 0}, {-1, 0}, {65535, 65535}, {65536, 65535}, {INT32_MAX, 65535}};
    for (const auto& [sent, shown] : cases)
    {
        msg.x = sent;
        router.Handle(First, msg);
        EXPECT_EQ(Heard(Host).back(), "Offer " + std::to_string(shown) + " files at first:0") << sent;
        EXPECT_EQ(Shown(First), "copied " + std::to_string(shown) + " files") << sent;
    }
}

// Whoever knows the code can send anything.
TEST_F(CopyRouterTest, AClientCannotPretendToBeTheHost)
{
    Copy(First, OneText);
    GoTo(Second);
    HeardAll();
    for (const MsgType type : {MsgType::Ticket, MsgType::Grant, MsgType::Offer, MsgType::Limits, MsgType::Listening, MsgType::Enter})
        EXPECT_FALSE(router.Handle(Second, TicketMessage(type, tickets[0])));
    for (const uint32_t number : {Host, First, Second}) EXPECT_THAT(Heard(number), IsEmpty());
    EXPECT_EQ(Shown(First), "copied 1 text");
    EXPECT_EQ(Shown(Second), "");
}

TEST_F(CopyRouterTest, NonsenseDoesNotReachTheWindow)
{
    GoTo(Second);
    constexpr std::array Numbers{INT32_MIN, -1, 0, 65536, INT32_MAX};
    for (int type = 0; type <= static_cast<int>(MsgType::Limits) + 1; ++type)
        for (const int a : {0, 3, 4, 255})
            for (const int b : {0, 9, 10, 255})
                for (const int32_t x : Numbers)
                    for (const int32_t y : Numbers)
                    {
                        Msg msg;
                        msg.type = static_cast<MsgType>(type);
                        msg.a = static_cast<uint8_t>(a);
                        msg.b = msg.reserved = static_cast<uint8_t>(b);
                        msg.x = x;
                        msg.y = y;
                        router.Handle(First, msg);
                        const CopyState state = router.StateOf(First);
                        for (const CopyInfo& info : {state.copied, state.giving, state.getting})
                            ASSERT_LE(info.kind, CopyKind::Folder);
                        ASSERT_LE(state.percent, 100);
                        ASSERT_LE(state.speed, static_cast<uint32_t>(INT32_MAX));
                        ASSERT_LE(state.problem, CopyProblem::Cancelled);
                    }
    CheckWhatEverybodyKnows();
}

// No order of events leaves anybody with a ticket that it should not have, or the cursor without the last copy.
TEST_F(CopyRouterTest, EverybodyKnowsTheRightThingAfterAnyOrderOfEvents)
{
    std::mt19937 random(1); // Always the same one, so that a failure comes again.
    const auto below = [&](size_t end) { return random() % end; };
    uint32_t nextNumber = 100;
    for (int step = 0; step < 3000 && !HasFailure(); ++step)
    {
        CopyRouter::Computer& some = computers[below(computers.size())];
        switch (below(6))
        {
        case 0: GoTo(some.number); break;
        case 1: Pause(some.number, !some.paused); break;
        case 2:
            // It connects once more. The host is always there.
            if (some.number == Host) break;
            some = Make(++nextNumber, some.address, some.port);
            Tell();
            break;
        case 3:
            if (Granted(some.number)) Copy(some.number, {});
            break;
        default: Copy(some.number, ThreeFiles, step); break;
        }
        SCOPED_TRACE(step);
        CheckWhatEverybodyKnows();
    }
}

// As in the host: every connection has its own thread, and so have the window and the one that knows where the cursor is.
TEST_F(CopyRouterTest, ManyThreadsAtOnce)
{
    constexpr int Rounds = 300;
    std::atomic<bool> over{false};
    std::vector<std::thread> threads;
    for (const uint32_t number : {Host, First, Second})
        threads.emplace_back(
            [this, number]
            {
                CopyState progress{.copied = {}, .giving = {}, .getting = ThreeFiles};
                const Ear& ear = ears.at(number);
                for (int i = 0; i < Rounds; ++i)
                {
                    Copy(number, i % 5 ? OneText : CopyInfo{}, i);
                    Call(number, ear.offered);
                    progress.percent = static_cast<uint8_t>(i % 100);
                    router.Handle(number, GettingMessage(progress));
                }
            });
    std::thread window(
        [&]
        {
            while (!over)
                for (const uint32_t number : {Host, First, Second}) EXPECT_LE(router.StateOf(number).percent, 100);
        });
    for (int i = 0; i < Rounds; ++i)
    {
        Of(Second).paused = i % 7 == 0;
        GoTo(std::array{Host, First, Second}[static_cast<size_t>(i) % 3]);
    }
    for (std::thread& thread : threads) thread.join();
    over = true;
    window.join();

    Of(Second).paused = false;
    GoTo(Second);
    Copy(First, OneText);
    CheckWhatEverybodyKnows();
    EXPECT_EQ(Offered(Second), Granted(First));
}
}

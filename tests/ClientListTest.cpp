#include "ClientList.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "FakeStore.h"

namespace
{
using testing::ElementsAre;
using testing::IsEmpty;
using testing::Pair;

ClientId Id(uint8_t n)
{
    ClientId id{};
    id.back() = n;
    return id;
}

ClientInfo Client(uint8_t n) { return {Id(n), "PC-" + std::to_string(n)}; }

std::vector<std::optional<Side>> Sides(const ClientList& list)
{
    std::vector<std::optional<Side>> out;
    for (const KnownClient& client : list.All()) out.push_back(client.side);
    return out;
}

constexpr std::optional<Side> Manual;

TEST(ClientListTest, EveryNewClientGetsAFreeSide)
{
    ClientList list;
    for (uint8_t n = 1; n <= 6; ++n) list.Meet(Client(n), Side::Top);
    EXPECT_THAT(Sides(list), ElementsAre(Side::Top, Side::Right, Side::Left, Side::Bottom, Manual, Manual));
    EXPECT_EQ(list.All()[1].id, Id(2));
    EXPECT_EQ(list.All()[1].name, "PC-2");
}

TEST(ClientListTest, AKnownClientKeepsItsPlace)
{
    ClientList list;
    list.Meet(Client(1), Side::Right);
    list.Meet(Client(2), Side::Right);
    list.SetStopped(Id(1), true);
    list.Meet({Id(1), "New name"}, Side::Top);
    EXPECT_THAT(list.All(),
                ElementsAre(KnownClient{Id(1), "New name", Side::Right, true}, KnownClient{Id(2), "PC-2", Side::Left, false}));
}

TEST(ClientListTest, WhoeverStandsThereTakesTheOldSide)
{
    ClientList list;
    for (uint8_t n = 1; n <= 3; ++n) list.Meet(Client(n), Side::Right);
    list.Place(Id(1), Side::Left);
    EXPECT_THAT(Sides(list), ElementsAre(Side::Left, Side::Right, Side::Top));
    list.Place(Id(1), Side::Bottom);
    EXPECT_THAT(Sides(list), ElementsAre(Side::Bottom, Side::Right, Side::Top));
    list.Place(Id(2), {});
    EXPECT_THAT(Sides(list), ElementsAre(Side::Bottom, Manual, Side::Top));
    list.Place(Id(2), Side::Top);
    EXPECT_THAT(Sides(list), ElementsAre(Side::Bottom, Side::Top, Manual));
    list.Place(Id(9), Side::Top);
    EXPECT_THAT(Sides(list), ElementsAre(Side::Bottom, Side::Top, Manual)) << "there is no such client";
}

TEST(ClientListTest, AForgottenClientLeavesItsSide)
{
    ClientList list;
    for (uint8_t n = 1; n <= 3; ++n) list.Meet(Client(n), Side::Right);
    list.Forget(Id(2));
    list.Meet(Client(4), Side::Right);
    EXPECT_THAT(Sides(list), ElementsAre(Side::Right, Side::Top, Side::Left));
}

TEST(ClientListTest, LoadsWhatWasSaved)
{
    ClientList list;
    list.Meet({Id(1), "desk-1.a_b"}, Side::Right);
    list.Meet({Id(2), "\xD0\x91\xD0\xBE\xD0\xB3 100% \"PC\""}, Side::Right); // Two Cyrillic letters and more.
    list.Meet({Id(3), ""}, Side::Right);
    list.SetStopped(Id(2), true);
    list.SetSwap(Id(2), true);
    list.SetSwap(Id(3), true);
    list.Place(Id(3), {});
    list.SetRate(Id(1), 60);
    list.SetRate(Id(3), 1000);
    FakeStore store;
    SaveClients(store, list);
    EXPECT_EQ(LoadClients(store), list);
}

// If this test fails, people lose their clients.
TEST(ClientListTest, KeepsTheFormat)
{
    ClientList list;
    list.Meet({{0x01, 0xAB}, "PC \xC3\xA9"}, Side::Bottom);
    list.Meet(Client(2), Side::Right);
    list.SetStopped(Id(2), true);
    list.Place(Id(2), {});
    for (const uint8_t n : {3, 4}) list.Meet(Client(n), Side::Right);
    for (const uint8_t n : {3, 4}) list.SetSwap(Id(n), true);
    list.SetStopped(Id(4), true);
    list.SetRate(Id(3), 144);
    FakeStore store;
    SaveClients(store, list);
    EXPECT_THAT(store.texts, ElementsAre(Pair(L"client1", L"01ab0000000000000000000000000000 3 0 PC%20%c3%a9"),
                                         Pair(L"client2", L"00000000000000000000000000000002 4 1 PC-2"),
                                         Pair(L"client3", L"00000000000000000000000000000003 0 2 PC-3"),
                                         Pair(L"client4", L"00000000000000000000000000000004 1 3 PC-4"),
                                         Pair(L"rate1", L"00000000000000000000000000000003 144")));
}

// The settings file of Windows is read in pieces of 255 characters.
TEST(ClientListTest, TheLongestNameFitsIntoTheFile)
{
    ClientList list;
    list.Meet({Id(1), std::string(MaxNameSize, '\xFF')}, Side::Right);
    FakeStore store;
    SaveClients(store, list);
    EXPECT_LE(store.texts[L"client1"].size(), 255U);
}

TEST(ClientListTest, AShorterListLeavesNothingBehind)
{
    ClientList list;
    for (uint8_t n = 1; n <= 4; ++n) list.Meet(Client(n), Side::Right);
    FakeStore store;
    SaveClients(store, list);
    for (const uint8_t n : {1, 2, 4}) list.Forget(Id(n));
    SaveClients(store, list);
    EXPECT_EQ(LoadClients(store), list);
    EXPECT_THAT(store.texts, testing::Contains(Pair(L"client4", L"")));
}

TEST(ClientListTest, TheUsualRateLeavesNothingBehind)
{
    ClientList list;
    for (uint8_t n = 1; n <= 3; ++n) list.Meet(Client(n), Side::Right);
    for (uint8_t n = 1; n <= 3; ++n) list.SetRate(Id(n), 60 * n);
    FakeStore store;
    SaveClients(store, list);
    list.SetRate(Id(1), DefaultRate);
    list.Forget(Id(2));
    SaveClients(store, list);
    EXPECT_EQ(LoadClients(store), list);
    EXPECT_THAT(store.texts, testing::IsSupersetOf({Pair(L"rate1", L"00000000000000000000000000000003 180"), Pair(L"rate2", L""),
                                                    Pair(L"rate3", L"")}));
}

// 4.1.3 and older change the list, but not the rates.
TEST(ClientListTest, ARateStaysWithItsClient)
{
    FakeStore store;
    store.texts = {{L"client1", L"00000000000000000000000000000002 0 0 PC-2"},
                   {L"rate1", L"00000000000000000000000000000001 60"},
                   {L"rate2", L"nonsense"},
                   {L"rate3", L"00000000000000000000000000000002 9999"}};
    const ClientList list = LoadClients(store);
    ASSERT_EQ(list.All().size(), 1U);
    EXPECT_EQ(list.All()[0].rate, 1000);
}

TEST(ClientListTest, WritesOnlyWhatHasChanged)
{
    ClientList list;
    list.Meet(Client(1), Side::Right);
    FakeStore store;
    SaveClients(store, list);
    store.writes = 0;
    SaveClients(store, list);
    EXPECT_EQ(store.writes, 0);
}

TEST(ClientListTest, SurvivesAFileThatWasChangedByHand)
{
    FakeStore store;
    store.texts = {{L"client1", L"nonsense"},
                   {L"client2", L"00000000000000000000000000000002 0 0 PC%2"},
                   {L"client3", L"00000000000000000000000000000003 0 0 The same side"},
                   {L"client4", L"00000000000000000000000000000002 1 0 The same number"},
                   {L"client5", L"00000000000000000000000000000005 7 0 No such side"},
                   {L"client6", L"00000000000000000000000000000006 1 0"},
                   {L"client8", L"00000000000000000000000000000008 2 0 After a gap"}};
    EXPECT_THAT(LoadClients(store).All(),
                ElementsAre(KnownClient{Id(2), "PC%2", Side::Right, false}, KnownClient{Id(3), "The same side", Manual, false},
                            KnownClient{Id(6), "", Side::Left, false}));
    EXPECT_THAT(LoadClients(FakeStore{}).All(), IsEmpty());
}
}

#include "Settings.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>
#include <utility>

#include "FakeStore.h"

namespace
{
using testing::ElementsAre;
using testing::Pair;

constexpr const wchar_t* GoodCode = L"ABCD-EFGH-JKLM-NP";

TEST(SettingsTest, NothingIsStoredOnTheFirstStart)
{
    const FakeStore store;
    const Settings s = LoadSettings(store);
    EXPECT_TRUE(s.isHost);
    EXPECT_EQ(s.side, Side::Right);
    EXPECT_EQ(s.code, L"");
    EXPECT_EQ(s.address, L"");
    EXPECT_EQ(s.speedPercent, 100);
    EXPECT_EQ(s.keepMinutes, 10);
    EXPECT_EQ(s.leaveFreeGb, 3);
}

TEST(SettingsTest, LoadsWhatWasSaved)
{
    FakeStore store;
    Settings saved;
    saved.isHost = false;
    saved.side = Side::Bottom;
    saved.code = GoodCode;
    saved.address = L"192.168.1.10";
    saved.speedPercent = 150;
    saved.id = {1, 2, 0xFE};
    saved.keepMinutes = 0;
    saved.leaveFreeGb = 20;
    SaveSettings(store, saved);

    const Settings s = LoadSettings(store);
    EXPECT_FALSE(s.isHost);
    EXPECT_EQ(s.side, Side::Bottom);
    EXPECT_EQ(s.code, GoodCode);
    EXPECT_EQ(s.address, L"192.168.1.10");
    EXPECT_EQ(s.speedPercent, 150);
    EXPECT_EQ(s.id, saved.id);
    EXPECT_EQ(s.keepMinutes, 0);
    EXPECT_EQ(s.leaveFreeGb, 20);
}

// The names and values of InputHop 3.0.0, and the id of 4.0.0. If this test fails, people lose their settings.
TEST(SettingsTest, KeepsTheNames)
{
    FakeStore store;
    Settings s;
    s.isHost = false;
    s.side = Side::Top;
    s.code = GoodCode;
    s.address = L"desk";
    s.id = {0x0A, 0xB1};
    SaveSettings(store, s);
    s.testChannel = true;
    SaveSettings(store, s);
    EXPECT_THAT(store.texts,
                ElementsAre(Pair(L"address", L"desk"), Pair(L"channel", L"test"), Pair(L"clipboard", L"1"),
                            Pair(L"code", GoodCode), Pair(L"id", L"0ab10000000000000000000000000000"),
                            Pair(L"keepMinutes", L"10"), Pair(L"leaveFreeGb", L"3"), Pair(L"limitFiles", L"100000"),
                            Pair(L"limitGb", L"256"), Pair(L"role", L"guest"), Pair(L"side", L"2"),
                            Pair(L"speed", L"100"), Pair(L"textAhead", L"0"), Pair(L"updates", L"1")));
}

// A copied password must not go anywhere by itself. Only if somebody has chosen it.
TEST(SettingsTest, TextIsNotSentAheadUnlessSomebodyWantsIt)
{
    FakeStore store;
    EXPECT_FALSE(LoadSettings(store).textAhead);
    Settings s;
    SaveSettings(store, s);
    EXPECT_FALSE(LoadSettings(store).textAhead);
    s.textAhead = true;
    SaveSettings(store, s);
    EXPECT_TRUE(LoadSettings(store).textAhead);
}

TEST(SettingsTest, TheLimitsCanBeChanged)
{
    FakeStore store;
    EXPECT_EQ(LoadSettings(store).limits, (CopyLimits{.gigabytes = 256, .files = 100'000})) << "until somebody changes them";
    Settings s;
    s.limits = {.gigabytes = 2000, .files = 7};
    SaveSettings(store, s);
    EXPECT_EQ(LoadSettings(store).limits, s.limits);

    store.texts = {{L"limitGb", L"0"}, {L"limitFiles", L"99999999999999999999"}};
    EXPECT_EQ(LoadSettings(store).limits, (CopyLimits{.gigabytes = 1, .files = 500'000}));
    store.texts = {{L"limitGb", L"all"}, {L"limitFiles", L""}};
    EXPECT_EQ(LoadSettings(store).limits, CopyLimits{});
}

TEST(SettingsTest, ParsesTheLimits)
{
    const std::pair<const wchar_t*, int> gigabytes[] = {{L"512", 512}, {L" 512 GB", 512}, {L"0", 1},  {L"-5", 1},
                                                        {L"1", 1},     {L"10001", 10'000}, {L"", 70}, {L"all", 70}};
    for (const auto& [text, expected] : gigabytes)
        EXPECT_EQ(ParseLimitGigabytes(text, 70), expected) << testing::PrintToString(text);
    const std::pair<const wchar_t*, int> files[] = {
        {L"250000", 250'000}, {L"0", 1}, {L"500000", 500'000}, {L"500001", 500'000}, {L"", 70}, {L"all", 70}};
    for (const auto& [text, expected] : files) EXPECT_EQ(ParseLimitFiles(text, 70), expected) << testing::PrintToString(text);
}

TEST(SettingsTest, RepairsImpossibleValues)
{
    FakeStore store;
    store.texts = {{L"role", L"?"}, {L"side", L"4"}, {L"speed", L"9999"}};
    Settings s = LoadSettings(store);
    EXPECT_TRUE(s.isHost);
    EXPECT_EQ(s.side, Side::Bottom);
    EXPECT_EQ(s.speedPercent, 500);

    store.texts = {{L"side", L"-1"}, {L"speed", L"fast"}};
    s = LoadSettings(store);
    EXPECT_EQ(s.side, Side::Right);
    EXPECT_EQ(s.speedPercent, 100);
}

TEST(SettingsTest, MakesANewIdUntilOneIsSaved)
{
    FakeStore store;
    const Settings first = LoadSettings(store);
    EXPECT_NE(first.id, ClientId{});
    EXPECT_NE(first.id, LoadSettings(store).id);
    SaveSettings(store, first);
    EXPECT_EQ(LoadSettings(store).id, first.id);
    for (const wchar_t* broken : {L"0ab1", L"0ab1000000000000000000000000000g", L"0AB10000000000000000000000000000"})
    {
        store.texts[L"id"] = broken;
        EXPECT_NE(LoadSettings(store).id, LoadSettings(store).id) << testing::PrintToString(broken);
    }
}

TEST(SettingsTest, CleansTheNameOfAnotherComputer)
{
    EXPECT_EQ(CleanName("My PC"), "My PC");
    EXPECT_EQ(CleanName(std::string("a\0b\n\x1B[31m\x7F", 10)), "ab[31m");
    EXPECT_EQ(CleanName(std::string(100, 'x')), std::string(64, 'x'));
    // A letter of two bytes that would be cut in half.
    EXPECT_EQ(CleanName(std::string(63, 'x') + "\xD0\x91"), std::string(63, 'x'));
    EXPECT_EQ(CleanName(std::string(62, 'x') + "\xD0\x91"), std::string(62, 'x') + "\xD0\x91");
    EXPECT_EQ(CleanName(std::string(100, '\x80')), "") << "not a letter at all";
}

TEST(SettingsTest, ParsesTheSpeed)
{
    const std::pair<const wchar_t*, int> cases[] = {
        {L"150", 150}, {L" 150 %", 150}, {L"9", 10},   {L"0", 10}, {L"-20", 10}, {L"501", 500}, {L"99999999999999999999", 500},
        {L"", 70},     {L"  ", 70},      {L"fast", 70}};
    for (const auto& [text, expected] : cases) EXPECT_EQ(ParseSpeed(text, 70), expected) << testing::PrintToString(text);
}

TEST(SettingsTest, ParsesTheRate)
{
    const std::pair<const wchar_t*, int> cases[] = {{L"144", 144},   {L" 60 Hz", 60}, {L"0", 30},
                                                    {L"8000", 1000}, {L"", 70},       {L"fast", 70}};
    for (const auto& [text, expected] : cases) EXPECT_EQ(ParseRate(text, 70), expected) << testing::PrintToString(text);
}

TEST(SettingsTest, ParsesTheRulesForFiles)
{
    const std::pair<const wchar_t*, int> minutes[] = {{L"30", 30}, {L"0", 0}, {L"-5", 0}, {L"99999", 1440}, {L"", 70}};
    for (const auto& [text, expected] : minutes) EXPECT_EQ(ParseKeepMinutes(text, 70), expected) << testing::PrintToString(text);
    const std::pair<const wchar_t*, int> free[] = {{L"5", 5}, {L"0", 1}, {L"99999", 1000}, {L"", 70}, {L"all", 70}};
    for (const auto& [text, expected] : free) EXPECT_EQ(ParseLeaveFree(text, 70), expected) << testing::PrintToString(text);
}

TEST(SettingsTest, SaysWhatIsMissing)
{
    Settings s;
    s.isHost = false;
    EXPECT_EQ(FindMissing(s), Missing::Code);
    s.address = L"desk";
    EXPECT_EQ(FindMissing(s), Missing::Code);
    s.code = L"ABCD-EFGH"; // InputHop 1.0.0
    EXPECT_EQ(FindMissing(s), Missing::Code);
    s.code = L"abcd efgh jklm np";
    EXPECT_EQ(FindMissing(s), Missing::Nothing);
    s.address.clear();
    EXPECT_EQ(FindMissing(s), Missing::Address);
    s.isHost = true;
    EXPECT_EQ(FindMissing(s), Missing::Nothing) << "the computer with the mouse needs no address";
}
}

#include "Texts.h"

#include <gtest/gtest.h>

#include <set>
#include <string>

namespace
{
TEST(TextsTest, EveryStatusHasItsOwnText)
{
    std::set<std::wstring> texts;
    for (int s = 0; s <= static_cast<int>(Status::HookFailed); ++s) texts.insert(StatusText(static_cast<Status>(s), true));
    EXPECT_EQ(texts.size(), static_cast<size_t>(Status::HookFailed) + 1);
    EXPECT_STREQ(StatusText(Status::Stopped, true), L"Stopped.");
}

TEST(TextsTest, OnlyTheHostIsToldToMoveTheCursor)
{
    EXPECT_STREQ(StatusText(Status::Connected, true), L"Connected. Move the cursor past the screen edge.");
    EXPECT_STREQ(StatusText(Status::Connected, false), L"Connected.");
}

TEST(TextsTest, SaysWhatIsMissing)
{
    EXPECT_STREQ(MissingText(Missing::Nothing), L"");
    EXPECT_NE(std::wstring(MissingText(Missing::Code)).find(L"pairing code"), std::wstring::npos);
    EXPECT_NE(std::wstring(MissingText(Missing::Address)).find(L"ID or IP"), std::wstring::npos);
}

TEST(TextsTest, TheHostStartsAndTheClientConnects)
{
    EXPECT_STREQ(StartText(true, false), L"Start");
    EXPECT_STREQ(StartText(true, true), L"Stop");
    EXPECT_STREQ(StartText(false, false), L"Connect");
    EXPECT_STREQ(StartText(false, true), L"Disconnect");
}

TEST(TextsTest, RoundsThePing)
{
    EXPECT_EQ(PingText({10, 1249, 950, 12'050}), L"Ping: 1.2 ms. Last second: average 1.0, maximum 12.1");
    EXPECT_EQ(PingText({1, 0, 49, 50}), L"Ping: 0.0 ms. Last second: average 0.0, maximum 0.1");
    EXPECT_EQ(PingText({}), L"Ping: no reply in the last second");
}
}

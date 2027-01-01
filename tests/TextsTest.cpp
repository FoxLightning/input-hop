#include "Texts.h"

#include <gtest/gtest.h>

#include <optional>
#include <set>
#include <string>

namespace
{
TEST(TextsTest, EveryStatusHasItsOwnText)
{
    std::set<std::wstring> texts;
    for (int s = 0; s <= static_cast<int>(Status::HookFailed); ++s) texts.insert(StatusText(static_cast<Status>(s)));
    EXPECT_EQ(texts.size(), static_cast<size_t>(Status::HookFailed) + 1);
    EXPECT_STREQ(StatusText(Status::Stopped), L"Stopped.");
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

TEST(TextsTest, SaysWhereAClientStands)
{
    std::set<std::wstring> texts;
    for (const std::optional<Side> side : {std::optional{Side::Right}, {Side::Left}, {Side::Top}, {Side::Bottom}, {}})
        texts.insert(PositionText(side));
    EXPECT_EQ(texts.size(), 5U);
    EXPECT_STREQ(PositionText(Side::Left), L"On the left");
    EXPECT_STREQ(PositionText({}), L"Manual");
}

TEST(TextsTest, SaysWhatIsWithAClient)
{
    const PingStats ping{10, 1249, 2149, 12'050};
    ClientState client;
    EXPECT_EQ(ClientText(client, {}, true), L"Offline");
    client.connected = true;
    EXPECT_EQ(ClientText(client, {}, true), L"Connected");
    EXPECT_EQ(ClientText(client, ping, true), L"Connected, 2.1 ms");
    EXPECT_EQ(ClientText(client, ping, false), L"Connected, out of reach");
    client.active = true;
    EXPECT_EQ(ClientText(client, ping, false), L"Active, 2.1 ms") << "it was reached";
    client = {.client = {}, .connected = true, .active = false};
    client.client.stopped = true;
    EXPECT_EQ(ClientText(client, ping, true), L"Stopped");
}

TEST(TextsTest, RoundsThePing)
{
    EXPECT_EQ(PingText({10, 1249, 950, 12'050}), L"Ping: 1.2 ms. Last second: average 1.0, maximum 12.1");
    EXPECT_EQ(PingText({1, 0, 49, 50}), L"Ping: 0.0 ms. Last second: average 0.0, maximum 0.1");
    EXPECT_EQ(PingText({}), L"Ping: no reply in the last second");
}
}

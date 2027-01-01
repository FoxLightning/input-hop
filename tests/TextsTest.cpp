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

TEST(TextsTest, TheTitleNamesATestVersion)
{
    EXPECT_EQ(TitleText(false), L"InputHop " INPUTHOP_VERSION);
    EXPECT_EQ(TitleText(true), L"InputHop " INPUTHOP_VERSION L" Test");
}

TEST(TextsTest, SaysWhatIsMissing)
{
    EXPECT_STREQ(MissingText(Missing::Nothing), L"");
    EXPECT_NE(std::wstring(MissingText(Missing::Code)).find(L"pairing code"), std::wstring::npos);
    EXPECT_NE(std::wstring(MissingText(Missing::Address)).find(L"ID or IP"), std::wstring::npos);
}

TEST(TextsTest, TheButtonLeadsToTheOtherRole)
{
    EXPECT_STREQ(RoleText(true), L"Host");
    EXPECT_STREQ(SwitchRoleText(true), L"Switch to client");
    EXPECT_STREQ(RoleText(false), L"Client");
    EXPECT_STREQ(SwitchRoleText(false), L"Switch to host");
    EXPECT_STRNE(RoleHintText(true), RoleHintText(false));
    EXPECT_STRNE(HostLabelText(true), HostLabelText(false));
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
    EXPECT_EQ(ClientText(client, ping, true), L"Paused");
}

TEST(TextsTest, AClientIsPausedNotStopped)
{
    EXPECT_STREQ(PauseText(false), L"Pause");
    EXPECT_STREQ(PauseText(true), L"Resume");
}

TEST(TextsTest, SaysWhatIsWithTheHost)
{
    EXPECT_EQ(HostText(Status::Stopped, true), L"Stopped");
    EXPECT_EQ(HostText(Status::Waiting, true), L"Active");
    EXPECT_EQ(HostText(Status::Connected, false), L"Running") << "the cursor is on a client";
    EXPECT_EQ(HostText(Status::WrongCode, true), L"Active") << "only that client has the problem";
    EXPECT_EQ(HostText(Status::PortBusy, true), L"Not working");
    EXPECT_EQ(HostText(Status::HookFailed, true), L"Not working");
}

TEST(TextsTest, SaysWhatIsWithTheConnection)
{
    const PingStats ping{10, 1249, 2149, 12'050};
    EXPECT_EQ(ConnectionText(Status::Stopped, ping), L"Not connected");
    EXPECT_EQ(ConnectionText(Status::Connecting, ping), L"Connecting...");
    EXPECT_EQ(ConnectionText(Status::WrongCode, ping), L"Connecting...") << "it keeps trying";
    EXPECT_EQ(ConnectionText(Status::Connected, {}), L"Connected");
    EXPECT_EQ(ConnectionText(Status::Connected, ping), L"Connected, 2.1 ms");
}

TEST(TextsTest, OnlyProblemsNeedMoreWords)
{
    for (const Status s : {Status::Stopped, Status::Waiting, Status::Connecting, Status::Connected}) EXPECT_FALSE(IsProblem(s));
    for (const Status s : {Status::WrongVersion, Status::WrongCode, Status::HostNotFound, Status::Unreachable, Status::PortBusy,
                           Status::HookFailed})
        EXPECT_TRUE(IsProblem(s));
}

TEST(TextsTest, WritesAnAddress)
{
    EXPECT_EQ(AddressText(ThisComputer), L"127.0.0.1");
    EXPECT_EQ(AddressText(0xC0A80003), L"192.168.0.3");
    ClientState client{.client = {}, .connected = true, .address = 0xC0A80003, .version = 0x04010000};
    EXPECT_EQ(AddressText(client), L"192.168.0.3, v4.1.0");
    client.test = true;
    EXPECT_EQ(AddressText(client), L"192.168.0.3, v4.1.0 Test");
    client.version = 0;
    EXPECT_EQ(AddressText(client), L"192.168.0.3") << "4.0.0 does not tell it";
    EXPECT_EQ(AddressText(ClientState{}), L"");
}

TEST(TextsTest, SaysWhatIsWithAnUpdate)
{
    constexpr Version Own = 0x04010000;
    EXPECT_EQ(UpdateText(0x04020000, Own, UpdateState::Ready), L"Version 4.2.0 is available.");
    EXPECT_EQ(UpdateText(0x04000900, Own, UpdateState::ByHand), L"Version 4.0.2304 is available. It is older than this one.");
    EXPECT_EQ(UpdateText(0x04020000, Own, UpdateState::Failed), L"The update to 4.2.0 did not work.");
    EXPECT_EQ(UpdateText(Own, Own, UpdateState::Ready), L"Some clients do not have version 4.1.0.");
    EXPECT_NE(UpdateText(0x05000000, Own, UpdateState::Ready).find(L"first update the clients"), std::wstring::npos);

    ClientState client;
    client.connected = true;
    client.update = UpdateState::Ready;
    EXPECT_EQ(ClientText(client, {}, true), L"Connected");
    client.update = UpdateState::Working;
    EXPECT_EQ(ClientText(client, {}, true), L"Updating...");
    client.update = UpdateState::Failed;
    EXPECT_EQ(ClientText(client, {}, true), L"Update failed");
    client.update = UpdateState::ByHand;
    EXPECT_EQ(ClientText(client, {}, true), L"Update by hand");
}

TEST(TextsTest, RoundsThePing)
{
    EXPECT_EQ(ConnectionText(Status::Connected, {1, 0, 49, 50}), L"Connected, 0.0 ms");
    EXPECT_EQ(ConnectionText(Status::Connected, {10, 1249, 950, 12'050}), L"Connected, 1.0 ms");
    EXPECT_EQ(ConnectionText(Status::Connected, {10, 1249, 12'050, 12'050}), L"Connected, 12.1 ms");
}
}

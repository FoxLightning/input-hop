#include "Texts.h"

#include <gtest/gtest.h>

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

// The tables in docs/ADR/008_Clipboard.md.
TEST(TextsTest, SaysWhatIsWithTheClipboard)
{
    CopyState state;
    EXPECT_EQ(CopyText(state), L"");
    state.copied = {CopyKind::Files, 3};
    EXPECT_EQ(CopyText(state), L"Copied 3 files");
    state.giving = state.copied;
    EXPECT_EQ(CopyText(state), L"Copying 3 files");
    state.getting = {CopyKind::Files, 3};
    state.current = 2;
    state.percent = 90;
    EXPECT_EQ(CopyText(state), L"Inserting 2/3 files 90%");
    state.waiting = 1;
    EXPECT_EQ(CopyText(state), L"Inserting 2/3 files 90%, +1");
    state.speed = 112 * 1024;
    EXPECT_EQ(CopyText(state), L"Inserting 2/3 files 90%, 112 MB/s, +1");
    EXPECT_LE(CopyText(state).size(), std::wstring_view(LongestCopyText).size()) << "then the column is wide enough";
    state.waiting = 0;
    EXPECT_EQ(CopyText(state), L"Inserting 2/3 files 90%, 112 MB/s");

    state = {.copied = {CopyKind::Text, 1}};
    EXPECT_EQ(CopyText(state), L"Copied text");
    state.copied = {CopyKind::Folder, 1};
    EXPECT_EQ(CopyText(state), L"Copied folder");
    state.getting = state.copied;
    state.current = 1;
    state.percent = 90;
    EXPECT_EQ(CopyText(state), L"Inserting folder 90%");
    state.getting = {CopyKind::Files, 1};
    EXPECT_EQ(CopyText(state), L"Inserting 1 file 90%");
    state.broken = true;
    EXPECT_EQ(CopyText(state), L"Connection lost, 90%");
    state.getting = {};
    EXPECT_EQ(CopyText(state), L"Copied folder") << "nothing is inserted there any more";
}

TEST(TextsTest, SaysWhyNothingWasInserted)
{
    CopyState state;
    std::set<std::wstring> texts;
    for (uint8_t p = 1; p < static_cast<uint8_t>(CopyProblem::LeftOut); ++p)
    {
        state.problem = static_cast<CopyProblem>(p);
        EXPECT_EQ(CopyText(state), L"Not inserted");
        texts.insert(CopyProblemText(state.problem));
        EXPECT_TRUE(CopyProblemText(state.problem).starts_with(L"Not inserted")) << int{p};
    }
    EXPECT_EQ(texts.size(), static_cast<size_t>(CopyProblem::LeftOut) - 1) << "every problem has its own text";

    // These two are no failures.
    state.problem = CopyProblem::LeftOut;
    EXPECT_EQ(CopyText(state), L"");
    EXPECT_NE(CopyProblemText(state.problem), L"");
    state.problem = CopyProblem::Cancelled;
    EXPECT_EQ(CopyText(state), L"");
    EXPECT_EQ(CopyProblemText(state.problem), L"");
}

TEST(TextsTest, NamesTheComputerWithTheProblem)
{
    const auto name = [](const KnownClient&) { return std::wstring(L"laptop"); };
    std::vector<ClientState> clients(2);
    EXPECT_EQ(CopyProblemText({}, clients, name), L"");
    clients[1].copy.problem = CopyProblem::NoSpace;
    EXPECT_EQ(CopyProblemText({}, clients, name), L"laptop: " + CopyProblemText(CopyProblem::NoSpace));
    clients[0].copy.problem = CopyProblem::LeftOut;
    EXPECT_EQ(CopyProblemText({}, clients, name), L"laptop: " + CopyProblemText(CopyProblem::NoSpace)) << "the worse one first";
    const CopyState own{.problem = CopyProblem::TooLarge};
    EXPECT_EQ(CopyProblemText(own, clients, name), CopyProblemText(CopyProblem::TooLarge));
}

TEST(TextsTest, SaysHowMuchIsOnTheDisk)
{
    constexpr uint64_t Mb = 1 << 20, Gb = 1 << 30;
    const std::pair<uint64_t, const wchar_t*> cases[] = {{0, L"Received files: none"},
                                                         {1, L"Received files: 0.1 MB"},
                                                         {3 * Mb / 2, L"Received files: 1.5 MB"},
                                                         {999 * Mb, L"Received files: 999.0 MB"},
                                                         {1000 * Mb, L"Received files: 1.0 GB"},
                                                         {47 * Gb / 10, L"Received files: 4.7 GB"}};
    for (const auto& [size, text] : cases) EXPECT_EQ(ReceivedFilesText(size), text);
    EXPECT_EQ(CleanedText(0), L"Received files: none");
    EXPECT_EQ(CleanedText(2 * Gb), L"Received files: 2.0 GB, in use");
}

TEST(TextsTest, TheProgressSaysWhereItComesFrom)
{
    CopyState state{.getting = {CopyKind::Files, 3}, .current = 2, .percent = 90, .waiting = 1};
    EXPECT_EQ(ProgressText(state, L"second-pc"), L"Inserting 2/3 files from second-pc");
    EXPECT_EQ(WaitingText(state), L"1 more is waiting");
    state.waiting = 0;
    EXPECT_EQ(WaitingText(state), L"");
    EXPECT_EQ(ProgressText(state, L""), L"Inserting 2/3 files");
    state.broken = true;
    EXPECT_EQ(ProgressText(state, L"second-pc"), L"Connection lost. Trying again...");
}

TEST(TextsTest, SaysHowFastItComes)
{
    const std::pair<uint32_t, const wchar_t*> cases[] = {{0, L"90%"},
                                                         {1, L"90%, 1 KB/s"},
                                                         {1023, L"90%, 1023 KB/s"},
                                                         {1024, L"90%, 1.0 MB/s"},
                                                         {4300, L"90%, 4.2 MB/s"},
                                                         {10'188, L"90%, 9.9 MB/s"},
                                                         {10'189, L"90%, 10 MB/s"},
                                                         {112 * 1024 + 511, L"90%, 112 MB/s"},
                                                         {112 * 1024 + 512, L"90%, 113 MB/s"},
                                                         {1200 * 1024, L"90%, 1200 MB/s"},
                                                         {UINT32_MAX, L"90%, 4194304 MB/s"}};
    for (const auto& [speed, text] : cases)
        EXPECT_EQ(AmountText({.getting = {CopyKind::Files, 3}, .percent = 90, .speed = speed}), text) << speed;
}

// Only a Mac shows it. After an hour nobody remembers what it was.
TEST(TextsTest, WhatHasComeLateHasAName)
{
    EXPECT_EQ(ReadyText({CopyKind::Files, 3}, L"second-pc", true), L"Here now: 3 files from second-pc. Paste once more.");
    EXPECT_EQ(ReadyText({CopyKind::Folder, 1}, L"", true), L"Here now: folder. Paste once more.");
    EXPECT_EQ(ReadyText({CopyKind::Files, 1}, L"second-pc", false),
              L"Here now, but not in the clipboard any more: 1 file from second-pc. Press Put back, then paste once more.");
}
}

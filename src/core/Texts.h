#pragma once
#include <array>
#include <optional>
#include <string>

#include "Bridge.h"
#include "Version.h"

// What the window says on every system. A system may add its own words.

// The title of the window. test: this version is not released yet.
std::wstring TitleText(bool test);
const wchar_t* StatusText(Status status);
const wchar_t* MissingText(Missing missing);
// The top of the window: the role, what it means, and the button for the other one.
const wchar_t* RoleText(bool isHost);
const wchar_t* RoleHintText(bool isHost);
const wchar_t* SwitchRoleText(bool isHost);
const wchar_t* HostLabelText(bool isHost); // Above the row of the host.
constexpr const wchar_t* CodeLabelText = L"Pairing code (the same on all computers):";
constexpr const wchar_t* NewCodeText = L"Generate new code";
constexpr const wchar_t* ThisPcText = L"This PC";
constexpr const wchar_t* ThisPcLabelText = L"This PC:"; // Above the row of the client on the client itself.
constexpr const wchar_t* SettingsText = L"Settings...";
constexpr const wchar_t* ClientHintText = L"Ctrl+Alt+Home on the host brings the cursor back.";
const wchar_t* StartText(bool isHost, bool running); // For the button that starts and stops.
// Short, for one row. active: the cursor is on the host.
std::wstring HostText(Status status, bool active);
// The same on the client: its connection to the host.
std::wstring ConnectionText(Status status, const PingStats& ping);
// In place of these two, while the system has not allowed the mouse and keyboard.
constexpr const wchar_t* NotAllowedText = L"Not allowed yet";
// Needs more words than fit in a row: then the window shows StatusText too.
bool IsProblem(Status status);
std::wstring AddressText(Ip4 address);
// With its version, if that is known. Empty while it is not connected.
std::wstring AddressText(const ClientState& client);

// The list of the clients on the host.
const wchar_t* ClientsTitle(bool empty);
const wchar_t* PositionText(const std::optional<Side>& side);
// What is with a client. reachable: something leads there, an edge or a shortcut.
std::wstring ClientText(const ClientState& client, const PingStats& ping, bool reachable);
const wchar_t* PauseText(bool paused); // For the button that keeps the cursor away from a client.

// The updates. offer: what the channel has. state: of this computer.
std::wstring UpdateText(Version offer, Version own, UpdateState state);
// The question on a host before it gets another protocol.
std::wstring ProtocolText(Version offer, Version own);
constexpr const wchar_t* NotYetText = L"\n\nStill another version:";
constexpr const wchar_t* UpdateAnywayText = L"\n\nUpdate this computer now?";
constexpr const wchar_t* UpdateButtonText = L"Update";
constexpr const wchar_t* DownloadText = L"Download...";
constexpr const wchar_t* UpdateClientsText = L"Update clients";
constexpr const wchar_t* CheckUpdatesText = L"Check for updates";
constexpr const wchar_t* ChannelText = L"Update channel:";
// The list next to it. The index is Settings::testChannel.
constexpr std::array<const wchar_t*, 2> ChannelNames{L"Release", L"Test"};

constexpr const wchar_t* UnnamedText = L"Unnamed";
constexpr const wchar_t* SwapText = L"Swap Ctrl and Win (Command on a Mac)";
constexpr const wchar_t* RateText = L"Mouse refresh rate, Hz (30-1000):";
constexpr const wchar_t* ManualText = L"Manual: no edge leads there, only Ctrl+Alt+Page Up and Page Down.";
constexpr const wchar_t* StillConnectedText = L"This client is connected and would come back at once. Disconnect it there first.";

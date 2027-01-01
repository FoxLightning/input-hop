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
const wchar_t* StartText(bool isHost, bool running); // For the button that starts and stops.
std::wstring PingText(const PingStats& ping);
// Short, for one row. active: the cursor is on the host.
std::wstring HostText(Status status, bool active);
// The same on the client: its connection to the host.
std::wstring ConnectionText(Status status, const PingStats& ping);
// Needs more words than fit in a row: then the window shows StatusText too.
bool IsProblem(Status status);
std::wstring AddressText(Ip4 address);
// With its version, if that is known. Empty while it is not connected.
std::wstring AddressText(const ClientState& client);

// The list of the clients on the host.
const wchar_t* ClientsTitle(bool empty);
const wchar_t* PositionText(const std::optional<Side>& side);
// Its position, and its version if that is known.
std::wstring PlaceText(const ClientState& client);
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
constexpr const wchar_t* ManualText = L"Manual: no edge leads there, only Ctrl+Alt+Page Up and Page Down.";
constexpr const wchar_t* StillConnectedText = L"This client is connected and would come back at once. Disconnect it there first.";

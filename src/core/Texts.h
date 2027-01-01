#pragma once
#include <optional>
#include <string>

#include "Bridge.h"
#include "Version.h"

// What the window says on every system. A system may add its own words.
constexpr const wchar_t* WindowTitle = L"InputHop " INPUTHOP_VERSION;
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

// The list of the clients on the host.
const wchar_t* ClientsTitle(bool empty);
const wchar_t* PositionText(const std::optional<Side>& side);
// What is with a client. reachable: something leads there, an edge or a shortcut.
std::wstring ClientText(const ClientState& client, const PingStats& ping, bool reachable);
const wchar_t* PauseText(bool paused); // For the button that keeps the cursor away from a client.
constexpr const wchar_t* UnnamedText = L"Unnamed";
constexpr const wchar_t* ManualText = L"Manual: no edge leads there, only Ctrl+Alt+Page Up and Page Down.";
constexpr const wchar_t* StillConnectedText = L"This client is connected and would come back at once. Disconnect it there first.";

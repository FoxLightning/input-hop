#pragma once
#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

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

// The shared clipboard.
// For the column of its own in every row. Mostly empty.
std::wstring CopyText(const CopyState& state);
// As wide as the column has to be. More is cut off.
constexpr const wchar_t* LongestCopyText = L"Inserting 20/30 files 90%, 112 MB/s, +1";
// Why something was not inserted. Empty if nothing is wrong.
std::wstring CopyProblemText(CopyProblem problem);
// The same for the whole window of a host: the first problem, and on which computer. Empty if nothing is wrong.
std::wstring CopyProblemText(const CopyState& own, const std::vector<ClientState>& clients,
                             const std::function<std::wstring(const KnownClient&)>& nameOf);
// For the small window on the computer that gets something: what, from where, and what else is waiting.
std::wstring ProgressText(const CopyState& state, const std::wstring& from);
// How much of it is here, and how fast it comes, if that is known.
std::wstring AmountText(const CopyState& state);
std::wstring WaitingText(const CopyState& state);
// Only a Mac needs these: Finder does not wait long.
constexpr const wchar_t* LateText = L"When it is ready, paste once more.";
// What has come then. Something else may have been copied meanwhile.
std::wstring ReadyText(const CopyInfo& info, const std::wstring& from, bool isInClipboard);
constexpr const wchar_t* PutBackText = L"Put back";
// No program waits long for a text. The others say this next to the clock.
constexpr const wchar_t* ReadyTextText = L"The copied text is here now. Paste once more.";
constexpr const wchar_t* ShareClipboardText = L"Shared clipboard";
constexpr const wchar_t* TextAheadText = L"Send text before it is pasted";
constexpr const wchar_t* TextAheadHintText =
    L"A paste never waits then. But a copied password goes to the computer with the cursor too, even if nobody pastes it there.";
// The limits for files, next to their fields.
constexpr const wchar_t* LimitGigabytesText = L"Largest paste, GB (1-10000):";
constexpr const wchar_t* LimitFilesText = L"Largest paste, files (1-500000):";
// The files from other computers that are on the disk of this one.
constexpr const wchar_t* KeepFilesText = L"Delete received files after, minutes (0: only at the next copy):";
constexpr const wchar_t* LeaveFreeText = L"Always leave free on the disk, GB:";
constexpr const wchar_t* CleanText = L"Clean";
std::wstring ReceivedFilesText(uint64_t size);
// After Clean. left: what is still coming or being read.
std::wstring CleanedText(uint64_t left);
// Only Windows: elsewhere the window with the progress has a button that always works.
constexpr const wchar_t* BrokenHintText =
    L"The connection has ended. Inserting goes on when it is back. To cancel: right-click the icon next to the clock.";
constexpr const wchar_t* CancelText = L"Cancel";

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

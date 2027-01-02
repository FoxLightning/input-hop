#pragma once
#include <string>

#include "Copy.h"
#include "Message.h"

struct Settings
{
    bool isHost = true;
    Side side = Side::Right; // Of the first new client on the host. The rest is in ClientList.
    std::wstring code;
    std::wstring address;
    int speedPercent = 100; // Matters only on the second computer.
    ClientId id{};          // Of this computer when it is a client.
    bool checkUpdates = true;
    bool testChannel = false; // Every computer has its own.
    bool shareClipboard = true; // On a host it is for all computers, on a client only for this one.
    // A text goes to the computer with the cursor before somebody pastes it. Matters only on the host, and is for all computers.
    bool textAhead = false;
    CopyLimits limits; // Matters only on the host too, and is for all computers.
    // The files from other computers on this one. Every computer has its own.
    int keepMinutes = 10; // After nobody has read them for so long they are deleted. 0: only at the next copy.
    int leaveFreeGb = 3; // They never take the last of the disk.
};

// Keeps texts by their names. Every system has its own place for them.
class SettingsStore
{
public:
    SettingsStore() = default;
    virtual ~SettingsStore() = default;
    SettingsStore(const SettingsStore&) = delete;
    SettingsStore& operator=(const SettingsStore&) = delete;

    // Empty if there is nothing under this name.
    [[nodiscard]] virtual std::wstring Read(const wchar_t* name) const = 0;
    virtual void Write(const wchar_t* name, const std::wstring& text) = 0;
};

// Makes a new id if none is stored: SaveSettings has to follow before it is used.
Settings LoadSettings(const SettingsStore& store);
void SaveSettings(SettingsStore& store, const Settings& settings);

std::wstring ToHex(const uint8_t* data, size_t size);
// False if the text is not exactly this long or has other characters. Then out is not usable.
bool FromHex(const std::wstring& text, uint8_t* out, size_t size);

// Without control characters and not longer than MaxNameSize. The name comes from another computer.
std::string CleanName(const std::string& name);

// The entered speed within the limits, or the old one if this is not a number.
int ParseSpeed(const std::wstring& text, int old);
// The same for the two numbers of CopyLimits.
int ParseLimitGigabytes(const std::wstring& text, int old);
int ParseLimitFiles(const std::wstring& text, int old);

// How many times a second the movements of the mouse go to a client at most.
constexpr int DefaultRate = 250;
// The same as ParseSpeed.
int ParseRate(const std::wstring& text, int old);
// See Settings. The same as ParseSpeed.
int ParseKeepMinutes(const std::wstring& text, int old);
int ParseLeaveFree(const std::wstring& text, int old);

// What still has to be entered before Start.
enum class Missing { Nothing, Code, Address };
Missing FindMissing(const Settings& settings);

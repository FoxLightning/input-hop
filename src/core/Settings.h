#pragma once
#include <string>

#include "Message.h"

struct Settings
{
    bool isHost = true;
    Side side = Side::Right; // Matters only on the computer with the mouse.
    std::wstring code;
    std::wstring address;
    int speedPercent = 100;      // These two matter only on the second computer.
    bool swapCtrlAndWin = false; // Win is Command on a Mac.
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

Settings LoadSettings(const SettingsStore& store);
void SaveSettings(SettingsStore& store, const Settings& settings);

// The entered speed within the limits, or the old one if this is not a number.
int ParseSpeed(const std::wstring& text, int old);

// What still has to be entered before Start.
enum class Missing { Nothing, Code, Address };
Missing FindMissing(const Settings& settings);

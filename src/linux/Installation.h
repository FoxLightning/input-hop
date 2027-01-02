#pragma once
#include <QString>

// InputHop in the folder of the user. So nobody needs the administrator, and it can replace itself.

// Also the name of the .desktop files: this is how the desktop finds the name and the icon for its questions.
inline const QString AppId = QStringLiteral("io.github.foxlightning.inputhop");
inline const QString AppName = QStringLiteral("InputHop");
// Older versions start the new one with this argument, so it may never change.
inline constexpr const char* InstallArgument = "--install";

// ~/.local/bin/InputHop, whether it is there or not.
QString InstalledExe();
// This program runs from there, and may replace it.
bool IsInstalled();
// Copies this program there and puts it into the application menu. Whoever runs from there goes on with the old file. What
// starts at login stays as the user has it.
bool InstallThis();

bool AutostartEnabled();
// Of this program.
void SetAutostart(bool enable);

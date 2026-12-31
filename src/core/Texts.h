#pragma once
#include <string>

#include "Bridge.h"

// What the window says on every system. A system may add its own words.
const wchar_t* StatusText(Status status, bool isHost);
const wchar_t* MissingText(Missing missing);
const wchar_t* StartText(bool isHost, bool running); // For the button that starts and stops.
std::wstring PingText(const PingStats& ping);

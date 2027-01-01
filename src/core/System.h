#pragma once
#include <cstddef>
#include <string>

// Small things that the core needs from the system. Every system has its own System.cpp.

// From the secure random generator.
bool RandomBytes(void* out, size_t size);
// How this computer is called, in UTF-8.
std::string OwnName();
// Which names of files this system takes.
struct NameRules
{
    bool windows = false; // No colon, no CON, no dot at the end and so on.
    size_t longestPath = 0; // Inside the folder where the files go, in UTF-16. 0: as long as the system takes it.
};
extern const NameRules OwnNameRules;
// The calling thread handles the mouse: the system must not slow it down to save energy.
void KeepThreadFast();
// The calling thread handles the clipboard, perhaps for minutes: the mouse comes first.
void KeepThreadSlow();

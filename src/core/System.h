#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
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
// When anything about this file has changed last, as its disk counts it. Programs put back the time of the last write, but not this
// one. It also changes with a new name or a tag. 0: the disk does not know it.
int64_t ChangeTimeOf(const std::filesystem::path& file);
// The calling thread handles the mouse: the system must not slow it down to save energy.
void KeepThreadFast();
// The calling thread handles the clipboard, perhaps for minutes: the mouse comes first.
void KeepThreadSlow();

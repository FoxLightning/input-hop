#pragma once
#include <cstddef>
#include <string>

// Small things that the core needs from the system. Every system has its own System.cpp.

// From the secure random generator.
bool RandomBytes(void* out, size_t size);
// How this computer is called, in UTF-8.
std::string OwnName();
// The calling thread handles the mouse: the system must not slow it down to save energy.
void KeepThreadFast();

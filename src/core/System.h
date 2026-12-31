#pragma once
#include <cstddef>

// Small things that the core needs from the system. Every system has its own System.cpp.

// From the secure random generator.
bool RandomBytes(void* out, size_t size);
// The calling thread handles the mouse: the system must not slow it down to save energy.
void KeepThreadFast();

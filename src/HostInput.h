#pragma once
#include <atomic>

#include "Link.h"

// Computer with the mouse: captures the mouse and keyboard and sends the input to the second one while the cursor is past the edge.
namespace HostInput
{
// The side may change while the capture is running.
bool Start(Link& link, const std::atomic<Side>& side);
void Stop();
void OnGuestLeave(int32_t ratio);
}

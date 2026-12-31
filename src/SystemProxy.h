#pragma once

// InputHop 1.0.0 gave the second computer internet through a proxy and saved the user's own proxy settings in the registry.
namespace SystemProxy
{
// If 1.0.0 was cut off and its proxy is still on, puts the user's settings back. Otherwise does nothing.
void Restore();
}

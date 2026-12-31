#pragma once

// InputHop 1.0.0 gave the second computer internet through a proxy and saved the user's own proxy settings in the registry.
namespace SystemProxy
{
// If 1.0.0 was cut off before it could put the user's settings back, does it now. Otherwise does nothing.
void Restore();
}

# 002. One core for every system

- Status: accepted, in progress
- Date: 2026-12-31

## Context

InputHop should do the same on Windows, on a Mac and later on Linux: every computer can have the mouse or be the second one, with the same settings.

Now it does not. A Mac can only be the second computer. The connection, the encryption and the replaying of input are written twice, in C++ and in Swift. What happens at the screen edge is mixed with Windows hooks and has no tests.

## Decision

1. `src/core` holds everything that does not depend on the system: the connection, the edges, both roles. It includes no system headers.
2. `src/win`, later `src/mac` and `src/linux`, only do what the core asks: catch input, replay it, tell about the screens, show the window.
3. The core talks to them through `Desktop` and `Capture`. The capture reports events and does not decide anything, because on Wayland the system itself decides when the cursor has crossed the edge.
4. Old versions are not supported. Both computers are updated together, see [001](001_ProtocolVersion.md).

## Can a Mac have the mouse?

Yes. In an experiment on a real Mac (branch `mac-host-check`), a program in the background caught the mouse and ordinary typing and hid them from other programs. It could also freeze the cursor and hide it.

It also showed what the Mac app must do:

- Watch the Accessibility permission with `AXIsProcessTrusted` and stop catching as soon as it is gone. The other two checks, `CGPreflightPostEventAccess` and `CGEventTapIsEnabled`, still said yes after it was taken away.

## Known limits

- **Password fields on a Mac with the mouse.** While a password field is active, macOS gives the keys only to that field, and no other program can catch them. So the cursor does not go to the second computer until the field is left. If a field becomes active later, the cursor comes back. Otherwise the text would be typed on the wrong computer. Some programs keep this mode on all the time, so the window must say why the cursor does not cross.
- The lock screen, the UAC prompt and `Ctrl+Alt+Del` stay out of reach, as before.

These go to the README when a Mac can have the mouse.

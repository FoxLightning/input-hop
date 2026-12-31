# 002. One core for every system

- Status: accepted, in progress
- Date: 2026-12-31

## Context

InputHop should do the same on Windows, on a Mac and later on Linux: every computer can have the mouse or be the second one, with the same settings.

In InputHop 2 it did not. A Mac could only be the second computer. The connection, the encryption and the replaying of input were written twice, in C++ and in Swift. What happens at the screen edge was mixed with Windows hooks and had no tests.

## Decision

1. `src/core` holds everything that does not depend on the system: the connection, the edges, both roles. It includes no system headers.
2. `src/win`, `src/mac` and later `src/linux` only do what the core asks: catch input, replay it, tell about the screens, show the window. The Mac and Linux share `src/posix`. The Mac part is Objective-C++, because it calls the C++ core directly. Swift would need a layer in between.
3. The core talks to them through `Desktop` and `Capture`. The capture reports events and does not decide anything, because on Wayland the system itself decides when the cursor has crossed the edge.
4. Old versions are not supported. Both computers are updated together, see [001](001_ProtocolVersion.md).

## State

| | Windows | Mac | Linux |
|---|---|---|---|
| Second computer | works | works | on KDE Plasma, see [004](004_Linux.md) |
| Has the mouse | works | **to be done, put off** | on KDE Plasma, see [004](004_Linux.md) |

## Can a Mac have the mouse?

It can, but it is put off for now. The results are kept here for later. In an experiment on a real Mac (branch `mac-host-check`), a program in the background caught the mouse and ordinary typing and hid them from other programs. It could also freeze the cursor and hide it.

It also showed what the Mac app will have to do:

- Watch the Accessibility permission with `AXIsProcessTrusted` and stop catching as soon as it is gone. The other two checks, `CGPreflightPostEventAccess` and `CGEventTapIsEnabled`, still said yes after it was taken away.

## Known limits of a Mac with the mouse

- **Password fields.** While a password field is active, macOS gives the keys only to that field, and no other program can catch them. So the cursor must not go to the second computer until the field is left. If a field becomes active later, the cursor must come back. Otherwise the text would be typed on the wrong computer. Some programs keep this mode on all the time, so the window must say why the cursor does not cross.

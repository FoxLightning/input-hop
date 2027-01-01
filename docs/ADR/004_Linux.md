# 004. Linux: KDE Plasma on Wayland, portals and Qt

- Status: accepted
- Date: 2026-12-31
- Version: InputHop 3.0.0

## Context

On Wayland a program cannot catch the mouse or move the cursor by itself. It has to ask the desktop, and every desktop supports this to a different degree. "Any Linux" cannot be promised, so one desktop had to be the first.

## Decision

1. **KDE Plasma on Wayland first.** The owner uses it. X11 is not supported.
2. **Portals and libei.** The second computer uses the RemoteDesktop portal, the computer with the mouse the InputCapture portal. The input itself goes through libei. No root and no driver.
3. **Qt 6 for the window and D-Bus.** It is native to KDE and has a tray icon. The app stays small, because Qt comes from the system.
4. **Permission first, connection second.** Otherwise the cursor would leave the first computer and get stuck. The question is asked once per **Start**, not once per connection.

GTK 3 was considered: the app would be as small, but would look foreign in KDE and need another library for the tray.

## How it works

| Part | What it does |
|---|---|
| `PortalSession` | one permission of the user: asks, waits, notices the end |
| `RemoteControl` | second computer: gets the permission, connects `LinuxDesktop` |
| `LinuxDesktop` | replays the input, knows the screens |
| `LinuxCapture` | computer with the mouse: gets the permission, places barriers at the edge, runs on its own thread |
| `CapturedInput` | passes the caught input to `HostInput` |
| `Barriers` | finds the edges with no other screen behind them |

## What KDE 6.6 does differently

This comes from its source code. The held button, the held key, the layout and the exact position were also seen in tests.

- **`Disable` enables.** The portal calls the wrong function, so the capture is stopped with an empty list of barriers.
- **A barrier must cover the whole edge of a screen.** So there is no guard near the corners, and an edge that is covered in part by another monitor has no barrier.
- **A held button or key does not stop the crossing**, and the first computer never hears that it was released. InputHop cannot see or repair this.
- **Caps Lock, Num Lock and layout keys also change the host.** KDE updates its own keyboard before it gives the key to InputHop. InputHop cannot prevent this.
- **The lock screen does not stop the crossing.** The host stays locked, but the client can be used.
- **Another keyboard keeps the held keys.** When its settings change, KDE takes the keyboard back and gives a new one, and still expects the releases.
- **An exact position is not a movement.** Games that hold the mouse do not notice it. So every step is sent twice: as a movement, then as a position.
- **No answer is remembered for InputCapture.** KDE has version 1 of the portal, and only version 2 can restore a permission. RemoteDesktop can.
- **The first question decides the name.** The portals remember who asked first, so Qt must introduce InputHop before that. They also ignore a `.desktop` file if they cannot find the program in it, so the file has the whole path.

## Consequences

- `Ctrl+Alt+Home` only brings the cursor back: a program cannot start the capture itself.
- A portal that has crashed says nothing, and before Plasma 6.6.7 the input could stay caught ([KDE bug](https://bugs.kde.org/show_bug.cgi?id=523515)). So `PortalSession` watches the portal and treats its end as the end of the session. That closes the libei connection, and KWin gives the input back.
- The portal ends the whole session if barriers are placed for screens that have just changed. So `LinuxCapture` waits for the new screens first.
- If the portal of the client crashes, InputHop asks for a new session by itself, up to five times in a row. The stored permission makes this possible without a question. If the user stops the session in KDE, it stays stopped. The host would have to ask, so it waits for **Start**.
- Wayland does not tell where the cursor is. If the mouse of the second computer has moved it, the cursor jumps back at the next movement.
- Building needs Qt 6 and libei, since 5.0.0 also libfuse, libwayland and wayland-protocols, the tests also libeis.
- The same portals exist in GNOME. It has not been tried.

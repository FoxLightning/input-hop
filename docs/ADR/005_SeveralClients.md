# 005. Several clients

- Status: accepted
- Date: 2026-12-31
- Version: InputHop 4.0.0

## Context

One host works with one client. `Bridge` handles connections one at a time, `HostInput` knows one side and one connection, and the window shows one status. The owner wants to use several computers from one mouse, see them in a list, stop each of them and choose where it stands.

## Decision

1. **The host is in the middle, a client stands at one of its four sides or has the position Manual.** One side, one client. If a chosen side is taken, the two clients swap.
2. **Manual means that no edge leads there and no edge leads back**, only the keyboard. There may be several such clients. A new client gets the first free side, and Manual if there is none, so nobody has to be refused.
3. **Shortcuts on the host:**

   | Keys | From the host | From a client |
   |---|---|---|
   | `Ctrl+Alt+Home` | to the client that had the cursor last | back to the host |
   | `Ctrl+Alt+Page Down` | to the first client | to the next client, from the last one to the host |
   | `Ctrl+Alt+Page Up` | to the last client | to the previous client, from the first one to the host |

   The order is that of the list in the window. A client that is offline or paused is left out. After a shortcut the cursor is in the middle of the main screen, on a client and on the host. On Linux nothing works from the host, see below. In 4.0.0 to 4.1.1 Page Up and Page Down led only to Manual clients.

4. **The window of the host shows the known clients**, connected or not. Every row has a name, a status, **Pause** and **Settings**:

   | Status | Meaning |
   |---|---|
   | Active | the cursor is there, so the input goes there. One client at most |
   | Connected | the cursor can go there |
   | Offline | not connected now |
   | Paused | the host does not let the cursor go there |

5. **Pause closes the edge and keeps the connection.** A client connects again by itself, so without this it would be back in a moment. If the cursor is there, it comes back. **Stop** of the whole host still ends everything.
6. **The settings of a client on the host** are its position (right, left, above, below, Manual), **Swap Ctrl and Win** and **Forget**. The host swaps the keys before it sends them, so this works with a client of any version. Up to 4.1.1 every client had this setting itself. If an older client still swaps too, the two cancel each other out. The speed stays on the client: it is used there. **Mouse refresh rate** came after 4.1.3: how many times a second the host sends movements there at most, from 30 to 1000, usually 250. Only the host needs it, so it works with a client of any version too. Clicks and keys do not wait for it.
7. **One pairing code for all clients.**
8. **A client introduces itself** with a random number that it keeps, and its computer name. This needs protocol 4.

## How it works

| Part | What it does |
|---|---|
| `ClientList`, new | the known clients: number, name, position, stopped or not, swapped Ctrl and Win or not. No threads |
| `HostServer`, new, from `Bridge::HostLoop` | accepts connections. Every client has its own `Link` and thread, so a slow one does not stop the others. Decides which clients `HostInput` gets |
| `HostInput` | one for all clients. Gets the whole list at once, knows who has the cursor, and sends the input only there |
| `Capture::Run` | does something on the thread of the events |
| `Capture::SetSides` | tells the system where the cursor may leave. On Linux it has to know in advance |
| `Bridge` | starts the role, gives the window the list |

**One thread decides where the cursor is:** the thread of the events. Whatever comes from elsewhere goes there through `Capture::Run`. So `HostInput` needs no locks.

**`HostServer` compares instead of reacting.** A new or lost connection, another side, **Pause**: they only change what is stored. Twenty times a second one thread looks whether `HostInput` still has the right clients, and if not, gives it the new list. So it does not matter in which order things happen.

**`HostInput` knows connections, not computers.** Every connection gets a number that never repeats. If the cursor has moved on, or the same computer has connected again, a late message of the old connection changes nothing.

**The capture runs while there is a client where the cursor may go.** Otherwise nothing is caught. If the system does not allow it, `HostServer` tries again every two seconds, and the clients stay connected.

**The same computer connects once more** before the host has noticed that the old connection is dead: the newest one counts.

**From one client to another the input stays caught.** The first one gets `Leave`, the second one `Enter`, and the cursor of the host does not appear in between. A shortcut puts it back in the middle of the main screen. If the client is gone, it comes back to where it left the host.

**`Enter` tells a Manual client that there is no side.** The client does not return the cursor at any edge.

**`Enter` after a shortcut has `b` = 1:** the client puts the cursor in the middle. Clients with 4.1.1 and older do not know that. There it comes to the middle of the edge, and on a Manual client it stays where it was.

**Windows on the host does not know about Ctrl and Alt that were pressed on a client,** because the hook has swallowed them. So after the way back `RegisterHotKey` does not work until they are released. `HookedInput` remembers them and finds the next shortcut itself, so the round does not stop at the host. It forgets them when the cursor comes back through an edge: after `Ctrl+Alt+Del` on a client it has not seen the release, and a plain Page Down would count as a shortcut.

**Protocol 4** adds one encrypted message: after its Hello the client sends its number, 16 bytes, and its name, 64 bytes of UTF-8. The host removes control characters from the name.

**The list is stored** as `client1`, `client2` and so on: number, side, a digit, name. The digit is 1 for stopped, 2 for swapped Ctrl and Win, 3 for both. 4.1.1 and older know only 0 and 1, and take the others as not stopped. The number of a client itself is `id`. A client with another refresh rate than usual also has a text in `rate1`, `rate2` and so on: number, rate. It is not in `client1`, because older versions would take it for a part of the name.

## What KDE 6.6 does

This comes from its source code.

- **It does not tell which edge was crossed.** The portal has `barrier_id` for this, but KDE sends only a point: the place at the edge plus the last movement. So `CrossedSide` finds the side from the point.
- **New barriers take the input away from the client that has it.** Another client that connects at this moment would throw the cursor back to the host. So `LinuxCapture` waits with new sides until the cursor has come back.
- **A program cannot start the capture itself**, see [004](004_Linux.md). So on a Linux host the way to a Manual client leads through a client with a side. If all clients are Manual, nothing leads to them.

## Why this way

- **Four sides, not a free layout.** A client only needs to know the side it was entered from, as now. Rows of computers would need clients that know about each other. Whoever has more computers uses Manual.
- **Page Up and Page Down go round all computers.** First they led only to Manual clients, because the others have an edge. The owner wanted the same keys for all, the host too.
- **A number, not an address or a name.** The router changes addresses, and two computers can both be called `fedora`.
- **One code.** A code for each client is safer, but then every new client needs its own code from the host.
- **Pause does not disconnect.** So it is not called Stop, as the button that ends the whole host. It works at once in both directions and needs nothing new in the protocol.

## Consequences

- InputHop 3 and 4 do not connect. They say "Different InputHop versions".
- **A client can read what is typed on another client**, if it records the network traffic: the same code opens both connections. Whoever does not trust one of the clients should not use one code for all of them. See [Security.md](../Security.md).
- **A copy of the settings file makes two computers look like one:** they take the connection away from each other. Delete the line `id` on one of them.
- A client that was installed again, or whose settings file cannot be written, is a new computer for the host. The old one keeps its side until **Forget**.
- If a client has another code while others are connected, only that client says so.
- A single client cannot be locked out. **Forget** only removes it from the list, and it comes back when it connects. A new code locks out everyone.
- The list in the window may be longer than four rows.
- While there is a client where the cursor may go, other programs on a Windows host do not get `Ctrl+Alt+Home`, `Ctrl+Alt+Page Up` and `Ctrl+Alt+Page Down`.
- The setting `side` stays and becomes the side of the first new client, so nothing changes for people with one client.

## Steps

| Step | State |
|---|---|
| 1. `HostInput` and `Capture` for several sides, Manual and the shortcuts. Still one client with a side, the protocol and the windows stay the same | done on Linux and Windows, also built and tested on a Mac |
| 2. Protocol 4, `ClientList`, `HostServer`, `Enter` without a side in `GuestInput` | done on Linux and Windows, also built and tested on a Mac |
| 3. The list and the settings of a client in the windows of Windows and Linux. The Mac only introduces itself | done on Linux and Windows |
| 4. README | done |

On a Linux host a row says "Connected, out of reach" when no connected client has a side: then nothing leads to the Manual ones.

**The window on Windows was changed on 2027-01-01:** one row for every computer, the host too, with its name, IP, place and status. The host tells the window the IP of a client, the protocol stays the same. A client does not see the other clients and cannot pause them: it would need a new protocol, and every client could control the others. Since the same day the windows on Linux and the Mac look the same. Three things differ. On Linux the shortcuts work only from a client, and the window says so. A Mac cannot be the host yet, so **Switch to host** is gray there. And what the system has to allow first stands below the row of the host, with the status "Not allowed yet".

On Windows the list shows eight clients, because the window has to fit on the screen. The others appear when one of these is forgotten. On Linux the list scrolls.

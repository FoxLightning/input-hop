# Roadmap

What is done, what comes next, and what you need to know to continue. Written on 2026-12-31 so that another person or agent can take over without the earlier conversation. When a step is finished, update this page in the same commit.

## Goal

Windows, the Mac and Linux can do the same: be the computer with the mouse (the *host*) or the second computer (the *guest*, called *client* in the window), with the same settings. The app logic does not depend on the window, on how input is caught, or on how it is sent. Old versions do not have to work with new ones.

## State

| Step | State |
|---|---|
| 0. Can a Mac be the host? | done: yes, with one limit |
| 1. Shared core on Windows | done, in `main` |
| 2. Protocol 3: USB HID keys, Monocypher | done, in `main` |
| 3. Mac guest on the shared core, no Swift | done, in `main` |
| 4. The same settings and windows | done, in `main`. One open question |
| 5. Linux | written for KDE Plasma on Wayland. Works as the second computer. **Next: try it as the computer with the mouse** |
| 6. Mac as the host | **put off by the owner. Do not start it unless asked** |
| 7. Several clients | written, see [ADR 005](ADR/005_SeveralClients.md). Built for all three systems. On Windows the new window was only tried with invented clients. **Next: build the last change on a Mac, and try it with a real mouse** |

A Windows host was tried on real computers with a Mac guest and with a Linux guest, all on 3.0.0. Both work.

Why things are the way they are: [001 protocol version](ADR/001_ProtocolVersion.md), [002 shared core](ADR/002_SharedCore.md), [003 protocol 3](ADR/003_Protocol3.md), [004 Linux](ADR/004_Linux.md), [005 several clients](ADR/005_SeveralClients.md), [006 builds on a Mac](ADR/006_BuildsOnAMac.md). How the connection is protected: [Security.md](Security.md).

## How the code fits together

| Part | What it does |
|---|---|
| `src/core/Bridge` | starts and stops the host or the client. The client connects and reconnects |
| `src/core/HostServer`, `ClientList` | host: the connections of all clients, and who stands where |
| `src/core/HostInput` | host: when the cursor leaves and to which client, what is sent |
| `src/core/GuestInput` | guest: replays the input, returns the cursor, swaps Ctrl and Win |
| `src/core/Link`, `Crypto` | connection and encryption |
| `src/core/Settings`, `Texts` | what both windows share: the settings with their limits, and the texts |
| `src/core/Desktop.h`, `Capture` in `HostInput.h`, `SettingsStore` in `Settings.h`, `Net.h`, `System.h` | what every system has to provide |
| `src/win` | all of it for Windows. Window: `main.cpp`, settings dialog: `res/app.rc` |
| `src/mac` | all of it for a Mac except the capture: `NoCapture` in `main.mm` refuses to be the host |
| `src/linux` | all of it for Linux, see [ADR 004](ADR/004_Linux.md). Window: `main.cpp` |
| `src/posix` | sockets, random numbers and threads for the Mac and Linux |

Rules that keep it working:

- `src/core` includes no system headers.
- `Capture` reports events, `HostInput` decides. On Linux the system decides when the edge is crossed, and then the capture calls `HostInput::Enter` itself.
- Threads: `Capture` calls `HostInput` always on one thread. Whoever else wants something from `HostInput` passes it over with `Capture::Run`.
- Keys travel as USB HID usages (`Keys.h`). Every system translates its own codes in one table.
- Raise `ProtocolVersion` in `Link.cpp` when an older InputHop cannot work with the new one, and the first number of the app version with it (`src/core/Version.h`, `res/app.manifest`).

## Step 4. The same settings and windows

Done. The owner built it on a Mac and tried it as the guest of a Windows host on 2026-12-31. That host still ran the 3.0.0 build from before this step. The new Windows dialog was only tried alone, not while connected to a Mac.

What both windows share:

| | Where |
|---|---|
| Loading, saving, limits, what has to be entered before Start | `src/core/Settings`, over a small `SettingsStore` |
| Status and ping texts | `src/core/Texts`. The Mac adds a line about Local Network in `StatusLine` |
| Speed, swapped Ctrl and Win | in the settings window of both, a change works while connected |
| The texts for the list of the clients | `src/core/Texts` |

The names in the store must stay: `role`, `side`, `code`, `address`, `speed`, `ctrlAsCommand`, `id`, and on a host `client1`, `client2` and so on. The Mac also has `running`, see the question below, and Linux has `restoreToken`, the permission of the RemoteDesktop portal.

The role and the side are not shown on a Mac: they matter only on the computer with the mouse.

Open question for the owner: should both systems connect by themselves after a restart if they were running before? Now the Mac does. Windows and Linux connect only when started with `--tray`, as "Start with Windows" and "Start at login" do.

## Step 5. Linux

Written for KDE Plasma on Wayland, both as the computer with the mouse and as the second one. The owner chose Qt 6 for the window. Why it is built this way, and what KDE does differently: [ADR 004](ADR/004_Linux.md). How to build and install it: [README](../README.md#linux).

Tried on 2026-12-31 between two separate KDE Plasma 6.6 desktops without a screen, on one computer: crossing and returning, buttons, wheel, keys and their repeat, `Ctrl+Alt+Home`, `Meta+Shift+Esc`, a game that holds the mouse, another side and another screen scale while connected, a refused permission, reconnecting, a screen that changes while the client leaves, and a crash of the portal.

On the same day the owner tried it on real computers: Linux as the second computer of a Windows host. Mouse and keyboard work. That host ran a 3.0.0 build from before this step.

**Not tried yet:**

1. Linux as the computer with a real mouse, keyboard and touchpad.
2. Linux together with a Mac. The protocol is the same, so version 3.0.0 has to work.
3. Several monitors.
4. GNOME. The portals are the same, but [turning a session on again](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.InputCapture.html) had a problem in xdg-desktop-portal-gnome 46.0.

### Known problems on Linux

1. **A game on the client loses the mouse** after a long turn towards the host. `GuestInput` adds up the movement and thinks that the cursor has reached the edge, but the game holds the cursor in place, and Wayland does not tell where it is. The owner wants to come back to this. A Manual client does not have the problem, because no edge returns the cursor.
2. **A button or key that is held while crossing** stays pressed on the host until it is pressed again. The cause is in KDE. Nothing is planned.
3. **Caps Lock, Num Lock and layout keys like `Alt+Shift` change the host too** when they are pressed for the client. The cause is in KDE. Nothing is planned.
4. **The cursor crosses from the lock screen of the host.** The owner accepts this: the host itself stays locked.

When KDE gets version 2 of the InputCapture portal, `LinuxCapture` can use `CreateSession2` and `Start` with a restore token. Then the computer with the mouse will not ask after every **Start**.

## Step 6. Mac as the host

Put off. It is possible: the branch `mac-host-check` has the experiment (`mac/HostCheck`), and the results are in [ADR 002](ADR/002_SharedCore.md). When it is asked for:

1. Write `MacCapture` in place of `NoCapture`: an active `CGEventTap` on its own thread, `CGAssociateMouseAndMouseCursorPosition(false)` to hold the cursor, `CGDisplayHideCursor` with the undocumented `SetsCursorInBackground` to hide it.
2. Do not cross while `IsSecureEventInputEnabled()` is true, and return the cursor if it becomes true. Say why in the window.
3. Watch `AXIsProcessTrusted()` and remove the tap as soon as it is false. Otherwise the input may hang.
4. Turn the tap on again after `kCGEventTapDisabledByTimeout`.
5. Add the way back to `MacKeys`, from Mac codes to USB HID. Some Mac codes stand for two keys, like F13 and Print Screen: choose one.
6. Add the role, the side, the IP, the ID and "Generate new code" to the window.

Not known: which macOS version the experiment ran on. [Reports about macOS 27.3](https://developer.apple.com/forums/thread/857997) say that active taps did not work in its test versions, so try the released one first.

## Step 7. Several clients

The plan and the four steps are in [ADR 005](ADR/005_SeveralClients.md). **Step 1:** `HostInput` and `Capture` can do several sides, Manual clients and the shortcuts for them.

**Step 2:** the host takes several clients at once, knows them again and stores their sides. The version is 4.0.0 and does not connect to 3.0.0. A new client gets a free side by itself: first the right, then the left, above, below, then Manual.

**Step 3:** the window of the host shows the clients, on Linux with `ClientTable`, on Windows with rows of controls in `main.cpp`. The side is no longer in the general settings. `side` in the store is only for the first new client, so that people keep it after the update from 3.0.0.

Steps 2 and 3 were built and tested on Linux, with invented mice, and on Windows. The real Linux window was driven by a program against an imitation of the portal. The Windows window was driven by a program too, with invented clients, without the hooks and only at a screen scale of 125%. Since 2027-01-01 both steps are also built on a Mac, where the tests pass.

Step 1 was built and tested on Linux and on Windows. On Windows the real hooks and shortcuts were tried with input from `SendInput`, also with two Manual clients, and the host connected to a real second computer. Since 2027-01-01 it is also built on a Mac, and the tests pass there. To be done by hand:

1. Run `./build.sh test` and `./build.sh all` on a Mac: the new window on Windows also changed `src/posix/Net.cpp` and `src/linux/ClientTable.cpp`, and they have not been built since. Try the app on the Mac. On Windows look at the dialog of a client and at another screen scale.
2. With a real mouse and keyboard, on a Windows host and on a Linux host: cross and return, `Ctrl+Alt+Home`, another side while connected, disconnect while the cursor is on the client.
3. Two clients at once: each at its own edge, one goes while the cursor is on the other, **Pause**, a swap of the sides, Manual, and the sides stay after a restart.
4. Give Linux and the Mac the rows that the window on Windows has, see [ADR 005](ADR/005_SeveralClients.md). The texts are in `src/core/Texts`.

## Not checked, small things

- `dist/InputHop.exe` is made by another compiler (mingw-w64) than the one from Visual Studio. It was only tried in Wine: the window opens, and 157 of 162 tests pass. The other five need what Wine cannot do: some scan codes, and `CancelIoEx` for a waiting `recv`. Run `InputHopTests.exe` on a real Windows.
- `dist/InputHop-linux.deb` was installed and started on Ubuntu 26.04 without a screen. It has not been tried in a real KDE.
- On a Mac, try by hand: Caps Lock, media keys, double click, an ISO keyboard.
- Two Windows computers have not been tried with protocol 3.
- On a Windows host, `Ctrl+Alt+Home` with the keypad (Num Lock off) goes to the client but does not come back.
- On a Windows host, if `Ctrl+Alt` were pressed on the client and stay pressed after `Ctrl+Alt+Home`, the next Home goes to the host as a plain key. Release them first.
- On Linux, if the screens change in the same moment as a client connects, KDE refuses the barriers and ends the session. Press **Start** again.
- The cursor comes back up to two pixels higher or further left after a round trip: the place along the edge is rounded down on both computers.
- There is no ready 3.0.0 to download. The link in the README leads to 1.0.0 in the original repository.
- Nothing builds the code automatically. The owner chose builds on a Mac over GitHub Actions, see [ADR 006](ADR/006_BuildsOnAMac.md).
- The Mac app has no permanent signature, so macOS forgets the Accessibility permission of an installed InputHop after an update. The owner wants to solve this together with updates from inside the app. Do not start it unless asked.

## How to work here

- **Keep the app small.** Leave to the system what it can do, and offer the smallest solution first. A Wi-Fi hotspot, Wi-Fi Direct and a proxy were removed on purpose.
- **Repositories.** `FoxLightning/input-hop` is where the work goes. `Eamirus/input-hop` is the original, and `gh` may choose it by itself: always pass `-R FoxLightning/input-hop`.
- **Commit, push and merge only when the owner asks.**
- **Texts** in the app, the code and the documents are in simple English.

Before a commit on Windows, in a Developer PowerShell with `LLVM_ROOT` set (see the README), all of these must pass:

```powershell
cmake --preset msvc; cmake --build --preset msvc; ctest --preset msvc
cmake --preset clang; cmake --build --preset clang; ctest --preset clang
cmake --preset clang-asan; cmake --build --preset clang-asan; ctest --preset clang-asan
cmake --build --preset clang --target format-check
cmake --build --preset clang --target tidy
```

On Linux, with the packages from the README:

```sh
cmake -S . -B build/linux -G Ninja -DINPUTHOP_TESTS=ON
cmake --build build/linux
ctest --test-dir build/linux --output-on-failure -j 4
clang-format --dry-run --Werror src/linux/*.cpp src/linux/*.h tests/*.cpp tests/*.h
```

On a Mac, this builds the code of all three systems and runs the tests for the Mac and Linux:

```sh
./build.sh test
./build.sh all
```

The Mac code can only be compiled on a Mac, so a change in `src/mac` or `src/posix` is not finished until it was built there.

Traps that already cost time:

- Apple's headers have their own `Point` and `Rect`, so the core says `ScreenPoint` and `ScreenRect`.
- `template` is a keyword in Objective-C++: write `[image setTemplate:YES]`.
- After every build macOS may ignore the old Accessibility permission. Remove InputHop from the list and allow it again. `./build.sh run` does not have this problem: it uses the permission of the terminal.
- `clang-format` must be 23 or newer. Older ones cannot read `.clang-format`, or want other spaces.
- The expected values in `CryptoTest.cpp` come from OpenSSL and Python. If they stop matching, the code is wrong, not the test.
- `kwin_wayland --virtual` with its own `dbus-run-session` and `XDG_RUNTIME_DIR` is a whole KDE desktop without a screen. InputHop can be tried there without losing your own mouse.
- Tests listen only on 127.0.0.1. Otherwise the Windows firewall asks about them.

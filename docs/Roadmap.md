# Roadmap

What is done, what comes next, and what you need to know to continue. Written on 2026-12-31 so that another person or agent can take over without the earlier conversation. When a step is finished, update this page in the same commit.

## Goal

Windows, the Mac and later Linux can do the same: be the computer with the mouse (the *host*) or the second computer (the *guest*), with the same settings. The app logic does not depend on the window, on how input is caught, or on how it is sent. Old versions do not have to work with new ones.

## State

| Step | State |
|---|---|
| 0. Can a Mac be the host? | done: yes, with one limit |
| 1. Shared core on Windows | done, in `main` |
| 2. Protocol 3: USB HID keys, Monocypher | done, in `main` |
| 3. Mac guest on the shared core, no Swift | done, in `main` |
| 4. The same settings and windows | **next** |
| 5. Linux | after that |
| 6. Mac as the host | **put off by the owner. Do not start it unless asked** |

A Windows host and a Mac guest, both on 3.0.0, were tried on real computers and work together.

Why things are the way they are: [001 protocol version](ADR/001_ProtocolVersion.md), [002 shared core](ADR/002_SharedCore.md), [003 protocol 3](ADR/003_Protocol3.md). How the connection is protected: [Security.md](Security.md).

## How the code fits together

| Part | What it does |
|---|---|
| `src/core/Bridge` | starts, stops, reconnects, reports `Status`. The only thing a window talks to |
| `src/core/HostInput` | host: when the cursor leaves, what is sent |
| `src/core/GuestInput` | guest: replays the input, returns the cursor, swaps Ctrl and Win |
| `src/core/Link`, `Crypto` | connection and encryption |
| `src/core/Desktop.h`, `Capture` in `HostInput.h`, `Net.h`, `System.h` | what every system has to provide |
| `src/win` | all of it for Windows. Window: `main.cpp`, settings dialog: `res/app.rc` |
| `src/mac` | all of it for a Mac except the capture: `NoCapture` in `main.mm` refuses to be the host |
| `src/posix` | sockets, random numbers and threads for the Mac and Linux |

Rules that keep it working:

- `src/core` includes no system headers.
- `Capture` reports events, `HostInput` decides. On Wayland the system decides when the edge is crossed, and then the capture calls `HostInput::Enter` itself.
- Threads: `Capture` calls `HostInput` always on one thread. `Capture::GuestLeft` comes from another one and must pass the event over.
- Keys travel as USB HID usages (`Keys.h`). Every system translates its own codes in one table.
- Raise `ProtocolVersion` in `Link.cpp` when an older InputHop cannot work with the new one, and the first number of the app version with it (`res/app.rc`, `res/app.manifest`, `mac/Info.plist`).

## Step 4. The same settings and windows

Now they differ:

| | Windows | Mac |
|---|---|---|
| Swap Ctrl and Win/Command | not in the window, the core can do it (`Settings::swapCtrlAndWin`) | has it |
| Cursor speed | changes while connected | only while stopped, although `Bridge::Update` can do it |
| Settings window | separate dialog | everything in one window |
| After a restart | connects only when started with `--tray`, as "Start with Windows" does | connects if it was running before |
| Loading, limits, texts | `LoadSettings`, `StatusText`, `ShowPing` in `src/win/main.cpp` | the same once more in `src/mac/main.mm` |

To do:

1. Move loading, saving and limits of `Settings` to the core, behind a small interface that reads and writes a text by its name. Windows keeps `settings.ini`, the Mac keeps its preferences (`code`, `address`, `speed`, `ctrlAsCommand`, `running`), so nobody types the code again.
2. Move what is the same in both windows to the core: checking the code and the address before Start, the status and ping texts. Leave room for a text that only one system needs, like Local Network on a Mac.
3. Windows: add the Ctrl and Win checkbox to the settings dialog. It matters only on the second computer, like the speed.
4. Mac: move the speed, the checkbox and "Start at login" to a settings window, and let the speed change while connected.
5. Do not show the role and the side on a Mac: they only matter for a host.

Open question for the owner: should both systems connect by themselves after a restart if they were running before, as the Mac does now?

Done when: both windows offer the same for a second computer, the settings and the texts exist once, the settings logic has tests, and a Windows host with a Mac guest was tried by hand.

## Step 5. Linux

Ready: the core and `src/posix`. **Nothing has been compiled on Linux yet.** So first build the core and the tests there:

```sh
cmake -S . -B build/linux -DINPUTHOP_TESTS=ON
cmake --build build/linux -j
ctest --test-dir build/linux --output-on-failure
```

Then:

1. A table from USB HID to evdev codes.
2. `Desktop` for the guest: the RemoteDesktop portal with libei on Wayland. It may not tell where the cursor is. `ReadCursor` is allowed to change nothing.
3. `Capture` for the host: the InputCapture portal. The app places a barrier at the edge, the system says when it was crossed.
4. A window and a tray icon.

Know before you start:

- Support depends on the desktop, so do not promise "any Linux". Begin with one.
- GNOME: [the portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.InputCapture.html) had a problem with turning a session on again in xdg-desktop-portal-gnome 46.0. KDE: [input can stay captured](https://bugs.kde.org/show_bug.cgi?id=523515) if the portal crashes.

Open questions for the owner: which desktop first, whether X11 matters, what the window is made with. Flutter for all systems was discussed and not chosen: the windows are small, and the input, autostart and permissions stay native anyway.

## Step 6. Mac as the host

Put off. It is possible: the branch `mac-host-check` has the experiment (`mac/HostCheck`), and the results are in [ADR 002](ADR/002_SharedCore.md). When it is asked for:

1. Write `MacCapture` in place of `NoCapture`: an active `CGEventTap` on its own thread, `CGAssociateMouseAndMouseCursorPosition(false)` to hold the cursor, `CGDisplayHideCursor` with the undocumented `SetsCursorInBackground` to hide it.
2. Do not cross while `IsSecureEventInputEnabled()` is true, and return the cursor if it becomes true. Say why in the window.
3. Watch `AXIsProcessTrusted()` and remove the tap as soon as it is false. Otherwise the input may hang.
4. Turn the tap on again after `kCGEventTapDisabledByTimeout`.
5. Add the way back to `MacKeys`, from Mac codes to USB HID. Some Mac codes stand for two keys, like F13 and Print Screen: choose one.
6. Add the role, the side, the addresses and "New code" to the window.

Not known: which macOS version the experiment ran on. [Reports about macOS 27.3](https://developer.apple.com/forums/thread/857997) say that active taps did not work in its test versions, so try the released one first.

## Not checked, small things

- The tests have never run on a Mac: they need CMake there. `tests/MacDesktopTest.mm` has never been compiled.
- On a Mac, try by hand: Caps Lock, media keys, double click, an ISO keyboard.
- Two Windows computers have not been tried with protocol 3.
- The cursor comes back up to two pixels higher or further left after a round trip: the place along the edge is rounded down on both computers.
- There is no ready 3.0.0 to download. The link in the README leads to 1.0.0 in the original repository.
- Nothing builds the code automatically. The owner was not convinced by GitHub Actions, so ask before adding it.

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

On a Mac: `mac/build.sh`. The Mac code cannot be compiled on Windows, so a change in `src/mac` or `src/posix` is not finished until it was built on a Mac.

Traps that already cost time:

- Apple's headers have their own `Point` and `Rect`, so the core says `ScreenPoint` and `ScreenRect`.
- `template` is a keyword in Objective-C++: write `[image setTemplate:YES]`.
- After every build macOS may ignore the old Accessibility permission. Remove InputHop from the list and allow it again.
- The expected values in `CryptoTest.cpp` come from OpenSSL and Python. If they stop matching, the code is wrong, not the test.
- Tests listen only on 127.0.0.1. Otherwise the Windows firewall asks about them.

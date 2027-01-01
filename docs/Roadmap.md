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
| 7. Several clients | written, see [ADR 005](ADR/005_SeveralClients.md). Built for all three systems, and works on a Mac as a client. On Windows the new window was only tried with invented clients. **Next: build the last change on a Mac, and try it with a real mouse, see below** |
| 8. Auto-update | planned, not started. **Do not start it unless asked.** Whether a Mac keeps its permissions is answered: yes, with a certificate of our own |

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

Step 1 was built and tested on Linux and on Windows. On Windows the real hooks and shortcuts were tried with input from `SendInput`, also with two Manual clients, and the host connected to a real second computer. Since 2027-01-01 it is also built on a Mac, and the tests pass there. The Mac app, built from `0a8eff2`, works as a client of a host with protocol 4. To be done by hand:

1. Run `./build.sh test` and `./build.sh all` on a Mac: the new window on Windows also changed `src/posix/Net.cpp` and `src/linux/ClientTable.cpp`, and they have not been built since. On Windows look at the dialog of a client and at another screen scale.
2. With a real mouse and keyboard, on a Windows host and on a Linux host: cross and return, `Ctrl+Alt+Home`, another side while connected, disconnect while the cursor is on the client.
3. Two clients at once: each at its own edge, one goes while the cursor is on the other, **Pause**, a swap of the sides, Manual, and the sides stay after a restart.
4. Give Linux and the Mac the rows that the window on Windows has, see [ADR 005](ADR/005_SeveralClients.md). The texts are in `src/core/Texts`.

## Step 8. Auto-update

Planned, not started. On 2026-12-31 the owner chose the way of Telegram Desktop: InputHop downloads the new version from GitHub Releases, replaces itself and starts again. No store, no installer, no second program.

### How it will work

1. At the start and once a day InputHop reads `update.bin` of the latest release in `FoxLightning/input-hop`: `releases/latest/download/update.bin`.
2. If the signature is right and the version is newer, it downloads the file for its system from `releases/download/vX.Y.Z/` into memory and compares size and hash. Only then it writes anything.
3. The old file stays next to the new one as `.old` until the next update. The path does not change, so autostart, settings and the firewall rule stay.
4. If the new version does not start or ends in the first 10 seconds, the old one comes back.

`update.bin` always has 376 bytes: a label, the version, size and BLAKE2b hash for each system, and one signature. There is no text in it, so there is nothing to parse. The signature matters because InputHop sees everything that is typed: a stolen GitHub account must not be enough to hand out another program.

### When it updates

Often nobody sits at the client: its mouse is on the host. And two versions with different protocols do not connect. So:

| | The same protocol (4.0 to 4.1) | A new protocol (4.x to 5.0) |
|---|---|---|
| Client | by itself, after 5 minutes without input | by itself if the host is already newer, otherwise with the button |
| Host on Windows | by itself, after 5 minutes without input | with the button. It advises to update the clients first |
| Host on Linux | with the button: KDE asks after every **Start** | with the button |

The first number of the version tells whether the protocol is new, see [ADR 001](ADR/001_ProtocolVersion.md).

### The steps

Each one is useful alone and can be merged alone.

| Step | What | Finished when |
|---|---|---|
| 1 | The window says which computer is older: `Link.cpp` sees it, but returns only `WrongVersion`. The version is only in `Version.h` | both roles name the right computer, one file to change for a new version |
| 2 | Releases: a small program that signs, a release script, the check of `update.bin` in `src/core` with tests | every changed byte is refused |
| 3 | The button "Update to 4.1.0" on all systems. It opens the page of the release | an older build shows it, without network nothing happens |
| 4 | Windows: the button installs | a build that crashes at its start leaves the old one running |
| 5 | Windows: by itself, with the checkbox "Update automatically" in the settings | two computers update and connect again without a touch |
| 6 | Mac: the permanent certificate, then the button, then by itself | two updates in a row without a question from macOS |
| 7 | Linux: first only the notice. Replacing the file after the ready program was tried on several distributions | the program starts on Arch too |

A program that somebody has built from the source only shows the notice. It never replaces itself.

### What the owner does by hand

- Two signing codes: one in the password manager, the spare one on paper. Both public keys have to be in the first release.
- In the repository: turn on immutable releases, and two-factor login for the account.
- The permanent certificate for the Mac, with a copy in a second place. With another one everybody has to give the permissions again.
- The first version with the updater has to be installed by hand on every computer.

Assumed, the owner has not objected: updating is on by default, and the releases are in `FoxLightning/input-hop`. Decided on 2027-01-01: the identifier of the app is `io.github.foxlightning.inputhop`. After the first release the repository and the identifier cannot be renamed without losing the updates or the permissions.

### Tried on a Mac

The owner ran the script `mac/update-check.sh` (not in the repository yet) on 2027-01-01, on Apple silicon with macOS 26.0 (25A5338b). It replaces 4.0.1 by 4.0.2 in an app of its own:

| Signature | Accessibility | Local Network |
|---|---|---|
| one self-signed certificate for both | stays | stays |
| ad hoc, as `./build.sh mac` does now | lost: "Failed to match existing code requirement" | not known: without Accessibility the app does not connect |

So the updates need no paid certificate from Apple, but they need one that stays the same. Without it a Mac would stop connecting after every update, and macOS would not say anything.

Not tried: an app that replaces itself, a download from a browser, a restart of the Mac, and macOS 27, where these permissions have changed. Run the script there before the first release. If Local Network is lost there, `sh mac/update-check.sh uuid` tries a way around it.

### What to know before writing it

On Windows this was tried with small test programs on 2027-01-01. For the Mac and Linux it comes from documentation, source code and reports of others.

**Signing**
- `crypto_eddsa_sign` of Monocypher is not Ed25519: OpenSSL and minisign cannot make this signature. So the program that signs has to use Monocypher too.
- A public key of zeros accepts forged signatures. No placeholder for the spare key, and a test for it.
- Order of a release: build on all systems, sign last, upload as a draft, publish as a pre-release, try it, then make it the latest. To stop a bad one, make the previous release the latest again.
- An update that was interrupted must be tried again later, but not without end.

**Windows**
- A running exe cannot be overwritten. What works: `CreateHardLinkW` to `.old`, or a rename where links are not possible, then `MoveFileExW` over the exe.
- Create the new process suspended while the old one is still connected. If that fails, nothing is lost.
- `SetErrorMode(SEM_FAILCRITICALERRORS)` before it. Otherwise Windows shows a message about a broken file, and on a client nobody can close it.
- `bInheritHandles` must be `FALSE`, otherwise the port stays busy. Give up the mutex before the new process goes on.
- `--tray` starts the connection but hides the window. An open window needs one more argument.
- Use WinHTTP, not ShellExecute or a browser: then the new file has no mark that SmartScreen asks about.
- DLLs next to the exe must not be loaded: `/DEPENDENTLOADFLAG:0x800` and `SetDefaultDllDirectories`.
- The exe grows by 25 to 50 KB.

**Mac**
- Sign with `--options runtime`. Without it another program can run its code inside InputHop and use its permission.
- Stop the connection first, then swap the whole app with `renamex_np` and `RENAME_SWAP`, then quit. Keep the old one until the new one runs.
- Check `LSMinimumSystemVersion` of the new app, and raise `CFBundleVersion` with every release.
- The permission has another name since macOS 27: "Device Control and Data Access", and from 27.3 on "System & App Protection Override". There macOS does not ask by itself, and `AXIsProcessTrusted` may say yes although the input is dropped. The text in `main.mm` has to change.

**Linux**
- One program for all distributions: build it on Debian 13 with `-mno-direct-extern-access`. Without this it may not start on Arch.
- The new file needs the rights of the old one: `main.cpp` sets a strict `umask`.
- Replace with `rename`, start with `execv` as the last thing in `main`. The sockets in `src/posix/Net.cpp` have to be closed on exec, on the Mac too.
- KDE recognizes the program by the name of its `.desktop` file, so a client keeps its permission.

### What stays a risk

- The exe has no certificate. An antivirus or Smart App Control may block a new version. Then the old one goes on.
- Whoever has both the signing code and the GitHub account can hand out any program.
- Whoever controls the connection to GitHub can hide new versions. InputHop does not notice it.
- GitHub sees the IP address once a day. [Security.md](Security.md) says that there is no server: change it in step 3.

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
- **Repository.** `FoxLightning/input-hop`. Until 2027-01-01 it was a fork of `Eamirus/input-hop`. The first eight pull requests are also in [PullRequests.md](PullRequests.md).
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

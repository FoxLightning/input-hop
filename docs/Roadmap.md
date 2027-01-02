# Roadmap

What is done, what comes next, and what you need to know to continue. Written on 2026-12-31, last changed on 2027-01-02, so that another person or agent can take over without the earlier conversation. When a step is finished, update this page in the same commit.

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
| 7. Several clients | written, see [ADR 005](ADR/005_SeveralClients.md). Built for all three systems, and works on a Mac as a client. On Windows the new window was only tried with invented clients. **Next: try it with a real mouse, see below** |
| 8. Installers and updates | written for 4.1.0, on Linux after 5.0.0, see [ADR 007](ADR/007_Updates.md). The branch `updates` shows which version each channel has. **Next: try it on real computers** |
| 9. Shared clipboard | text and files are written for 5.0.0 with protocol 5, see [ADR 008](ADR/008_Clipboard.md). **Next: try it on real computers, see below.** Then pictures and formatted text |

A Windows host was tried on real computers with a Mac guest and with a Linux guest, all on 3.0.0. Both work.

Why things are the way they are: [001 protocol version](ADR/001_ProtocolVersion.md), [002 shared core](ADR/002_SharedCore.md), [003 protocol 3](ADR/003_Protocol3.md), [004 Linux](ADR/004_Linux.md), [005 several clients](ADR/005_SeveralClients.md), [006 builds on a Mac](ADR/006_BuildsOnAMac.md), [007 installers and updates](ADR/007_Updates.md), [008 shared clipboard](ADR/008_Clipboard.md). How the connection is protected: [Security.md](Security.md).

## How the code fits together

| Part | What it does |
|---|---|
| `src/core/Bridge` | starts and stops the host or the client. The client connects and reconnects |
| `src/core/HostServer`, `ClientList` | host: the connections of all clients, and who stands where |
| `src/core/HostInput` | host: when the cursor leaves and to which client, what is sent |
| `src/core/GuestInput` | guest: replays the input, returns the cursor |
| `src/core/Session`, `Crypto` | the beginning of every connection, and encryption |
| `src/core/Link` | the connection for the mouse and keyboard |
| `src/core/CopyRouter` | host: which computer has the last copy, and who may get it |
| `src/core/SharedClipboard` | every computer: tells what was copied here, promises what was copied elsewhere, connects for a paste |
| `src/core/Transfer`, `FileList` | one transfer: the list of files with its checks, the blocks, the hash |
| `src/core/Updater`, `Release` | which version the channel has, and how this computer and the clients get it |
| `src/core/Settings`, `Texts` | what both windows share: the settings with their limits, and the texts |
| `src/core/Desktop.h`, `Capture` in `HostInput.h`, `SystemClipboard` in `Clipboard.h`, `SettingsStore` in `Settings.h`, `UpdateSystem` in `Updater.h`, `Net.h`, `System.h` | what every system has to provide |
| `src/win` | all of it for Windows. Window: `main.cpp`, settings dialog: `res/app.rc` |
| `src/mac` | all of it for a Mac except the capture: `NoCapture` in `main.mm` refuses to be the host |
| `src/linux` | all of it for Linux, see [ADR 004](ADR/004_Linux.md). Window: `main.cpp` |
| `src/posix` | sockets, random numbers and threads for the Mac and Linux |

Rules that keep it working:

- `src/core` includes no system headers.
- `Capture` reports events, `HostInput` decides. On Linux the system decides when the edge is crossed, and then the capture calls `HostInput::Enter` itself.
- `Updater` is used only on the thread of the window.
- What [may never change](ADR/007_Updates.md#what-may-never-change), because installed versions look for it.
- Threads: `Capture` calls `HostInput` always on one thread. Whoever else wants something from `HostInput` passes it over with `Capture::Run`.
- Keys travel as USB HID usages (`Keys.h`). Every system translates its own codes in one table.
- Raise `ProtocolVersion` in `Session.cpp` when an older InputHop cannot work with the new one, and the first number of the app version with it (`src/core/Version.h`, `res/app.manifest`).

## Step 4. The same settings and windows

Done. The owner built it on a Mac and tried it as the guest of a Windows host on 2026-12-31. That host still ran the 3.0.0 build from before this step. The new Windows dialog was only tried alone, not while connected to a Mac.

What both windows share:

| | Where |
|---|---|
| Loading, saving, limits, what has to be entered before Start | `src/core/Settings`, over a small `SettingsStore` |
| The words of the window, status and ping texts | `src/core/Texts`. The Mac adds a line about Local Network in `StatusLine` |
| The layout: the role, the code, one row for every computer, the shortcuts or the update | `Controls` in `src/win/main.cpp`, `ComputerRow` and `Window` in `src/linux`, `buildWindow` in `src/mac/main.mm`. Change all three together |
| Speed | in the settings window of both, a change works while connected |
| Swapped Ctrl and Win | on the host, in the settings of each client. `HostInput` swaps them |
| The texts for the list of the clients | `src/core/Texts` |

The names in the store must stay: `role`, `side`, `code`, `address`, `speed`, `id`, `updates`, `channel`, `issueTest`, `issueRelease`, `updating`, `released`, `clipboard`, `textAhead`, and on a host `client1`, `client2` and so on. The Mac also has `running`, see the question below, and Linux has `restoreToken`, the permission of the RemoteDesktop portal. `ctrlAsCommand` was used up to 4.1.1, do not give this name another meaning.

On a Mac the window is the one of a client, and **Switch to host** is gray: see step 6.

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

Put off. It is possible: an experiment showed it, and the results are in [ADR 002](ADR/002_SharedCore.md). The code of the experiment was not kept. When it is asked for:

1. Write `MacCapture` in place of `NoCapture`: an active `CGEventTap` on its own thread, `CGAssociateMouseAndMouseCursorPosition(false)` to hold the cursor, `CGDisplayHideCursor` with the undocumented `SetsCursorInBackground` to hide it.
2. Do not cross while `IsSecureEventInputEnabled()` is true, and return the cursor if it becomes true. Say why in the window.
3. Watch `AXIsProcessTrusted()` and remove the tap as soon as it is false. Otherwise the input may hang.
4. Turn the tap on again after `kCGEventTapDisabledByTimeout`.
5. Add the way back to `MacKeys`, from Mac codes to USB HID. Some Mac codes stand for two keys, like F13 and Print Screen: choose one.
6. Turn on **Switch to host** in the window, and add "Generate new code" and the list of the clients.

Not known: which macOS version the experiment ran on. [Reports about macOS 27.3](https://developer.apple.com/forums/thread/857997) say that active taps did not work in its test versions, so try the released one first.

## Step 7. Several clients

The plan and the four steps are in [ADR 005](ADR/005_SeveralClients.md). **Step 1:** `HostInput` and `Capture` can do several sides, Manual clients and the shortcuts for them.

**Step 2:** the host takes several clients at once, knows them again and stores their sides. The version is 4.0.0 and does not connect to 3.0.0. A new client gets a free side by itself: first the right, then the left, above, below, then Manual.

**Step 3:** the window of the host shows the clients, on Linux with `ClientTable`, on Windows with rows of controls in `main.cpp`. The side is no longer in the general settings. `side` in the store is only for the first new client, so that people keep it after the update from 3.0.0.

Steps 2 and 3 were built and tested on Linux, with invented mice, and on Windows. The real Linux window was driven by a program against an imitation of the portal. The Windows window was driven by a program too, with invented clients, without the hooks and only at a screen scale of 125%. Since 2027-01-01 both steps are also built on a Mac, where the tests pass.

Step 1 was built and tested on Linux and on Windows. On Windows the real hooks and shortcuts were tried with input from `SendInput`, also with two Manual clients, and the host connected to a real second computer. Since 2027-01-01 it is also built on a Mac, and the tests pass there. The Mac app, built from `0a8eff2`, works as a client of a host with protocol 4. To be done by hand:

1. On Windows look at the dialog of a client and at another screen scale.
2. With a real mouse and keyboard, on a Windows host and on a Linux host: cross and return, `Ctrl+Alt+Home`, `Ctrl+Alt+Page Up` and `Page Down` round all computers while Ctrl and Alt stay held, another side while connected, disconnect while the cursor is on the client.
3. Two clients at once: each at its own edge, one goes while the cursor is on the other, **Pause**, a swap of the sides, Manual, and the sides stay after a restart.

## Step 8. Installers and updates

How it works, how to publish and why it is this way: [ADR 007](ADR/007_Updates.md). An earlier plan without installers, where every computer updates by itself once a day, was given up for it on 2027-01-01. It is in the history of this page, in commit `c2dd8b5`.

Checked on 2027-01-01: the tests on the Mac and on Linux, and in Wine the MSI (install, update, go back, uninstall, open it while an older InputHop runs) and the command that runs it during an update. On the Mac the app takes only a DMG that is signed with the certificate. **Not tried yet:** a whole update from GitHub, on any system. To be done by hand, in this order:

1. Keep a copy of [both keys](ADR/007_Updates.md#the-two-keys) outside the Mac. They were made on 2027-01-01, and the public key is in `src/core/Release.cpp`.
2. Windows: run `InputHopTests.exe`. Open the MSI while an older exe runs, 1.0.0 too: InputHop takes its place and connects again, and the shortcut is in the Start menu.
3. Publish 4.1.1 and install it everywhere by hand: on Windows, Defender blocks 4.1.0. Then publish 4.1.2 into the test channel. Then **Update clients** and **Update** on the host, with a Windows and with a Mac client. On the Mac the Accessibility permission has to stay.
4. Back to the released version: choose the channel **Release** in the settings, on every computer.
5. An update that fails. On Windows: pull the network cable, and break the installation, for example with a file in the folder that is in use. The old version has to come back. In Wine it did not. On a Mac: stop the host while the new app starts.

Linux, since 2027-01-02: the program installs itself into the folder of the user and updates itself. Tried on Ubuntu 26.04 with two test versions and a server on the same computer, without a screen and with an imitation of the portal: install, **Update**, and the new one starts as the old one was. The changes of `UpdateSystem` for Windows and the Mac were not built. To be done by hand:

1. Publish a version after 5.0.0. It is the first one with `InputHop-linux`, and the link in the README works only when it is in the release channel.
2. In a real KDE: remove the package, install the new one, connect. KDE must ask for the mouse and keyboard with the name and the icon of InputHop.
3. Publish the next one. **Update** on a Linux host and **Update clients** with a Linux client: it has to connect again without a question.

### What is known for later

From the earlier plan. The part about the certificate was tried, the rest comes from documentation and reports of others.

- **One certificate keeps the permissions.** On 2027-01-01 the owner replaced one signed app by the next on macOS 26.0: Accessibility and Local Network stayed. With the ad hoc signature Accessibility was lost, and macOS did not say anything.
- **macOS 27 has another name for the permission:** "Device Control and Data Access", and from 27.3 on "System & App Protection Override". There macOS does not ask by itself, and `AXIsProcessTrusted` may say yes although the input is dropped. The text in `main.mm` has to change. Nobody has tried an update there.
- **A public key of zeros accepts forged signatures.** Never put a placeholder into `PublicKey`.
- **Only one key signs the channels.** A spare one could be added in any later version, as long as the first one is not lost.
- **Whoever controls the connection to GitHub can hide new versions.** InputHop does not notice it.

## Step 9. Shared clipboard

How it works, and why: [ADR 008](ADR/008_Clipboard.md). Written on 2027-01-01 for 5.0.0: text and files. The owner wanted the files before the pictures.

Tried on 2027-01-01 and 02:

- **The tests** on a Mac and on Linux, with a host and two clients inside one program.
- **Linux** in a KDE session without a screen: Plasma 6.6.7 with Dolphin, KWrite and Klipper, on ARM. Text and files in both directions, a folder with umlauts, 500 MB at a limited speed, 20,000 small files, Cancel, a broken connection, a new copy during a paste, the end of InputHop during a paste, a restart of KWin. Not tried: a real computer, a newer kernel, GTK programs, programs through Xwayland, KDE Connect.
- **The owner, with a Mac and a Windows host:** 7 GB from Windows to the Mac in 74 seconds, and text from the Mac to Windows. Files from the Mac to Windows failed, because C: was full. Since then they go straight to Explorer in that case, and a transfer goes on after a broken connection. Both of these have not been tried on real computers.
- **Finder on macOS 26.0** with the real clipboard, but with a slow transfer inside one computer: it waited 75 seconds for a folder and a file, and both were the same as the originals. After a failure and after `kill -9` it said that an item cannot be found, and left no file. Moving instead of copying (`Cmd+Option+V`) does nothing.
- **Mac** otherwise only with a pasteboard of its own.
- **Windows** otherwise only in Wine, where `InputHopTests.exe` runs. Some tests fail there because of Wine: it does not reset a connection after `shutdown`, so those that break one see it too late, and it does not know some scan codes. Under Rosetta it also ends now and then with `invalid gdt selector`. The part that Explorer asks was therefore also run on a Mac, with AddressSanitizer and ThreadSanitizer and with four programs that paste at the same time while the files change.

To be done by hand, in this order:

1. **Windows.** Run `InputHopTests.exe`. Then paste text from another computer in **Notepad**, not only in Word: both ask in different ways. Paste files in Explorer: one, a folder, one of some gigabytes. Cancel in its window. Look whether `Win+V` stays empty. Then with less free space on C: than the file needs: nothing may come to `%LOCALAPPDATA%\InputHop\Clipboard`. There also press **Pause** in the window of Explorer for a minute, paste where there is no room, and press **Try again** after an error.
2. **Mac.** Copy files on another computer and open the menu **Edit** in Finder without a paste: nothing may begin. Paste a small and a large one. With macOS 26 Finder waits for a large one in its own copy window, and one paste is enough. Look whether the window of InputHop covers that one. Cancel once in each of the two windows, and paste again. In another program, like Mail, the window of InputHop says `Paste once more` for a large one, and closes when you have done it. Paste a large one there again and copy a text meanwhile: the text stays, and when the files are there, **Put back** brings them into the clipboard. After more than a minute the window has to wait for you. Quit InputHop while a promise is in the clipboard: it must not wait.
3. **Linux with KDE.** The same in Dolphin, with its progress and Cancel. Paste text in Firefox, Kate and Konsole. Select more than 20,000 files in one folder, not the folder itself, and paste them on another computer: all of them have to come. Paste several files where one of them exists already, and answer the question of Dolphin only after two minutes: the rest has to come, and the files before it must not come again.
4. **Two clients,** once with the firewall of one of them closed. Windows may ask about the firewall on a client now.
5. Move the mouse on a client during a large transfer, on Wi-Fi: it has to stay smooth.
6. **Turn the Wi-Fi off for ten seconds** during a large paste, in both directions. The paste has to go on by itself, and the file has to be the same as the original. Once with a file of 20 GB or more, near its end, and with Windows as the computer with the copy: the percent have to move again after a few seconds, not after a minute. That shows that reading a file on a real NTFS does not count as a change of it.
7. **The files that have come.** Written on 2027-01-02. The tests pass on all three systems, and nobody has tried it by hand. Set 1 minute in the settings on each system, paste a file, wait, and look whether it has gone from the folder of InputHop. Paste it again. Press **Clean** during a long paste in Explorer and in Dolphin: that paste must not notice it. On a Mac also after **Put back**, while another computer pastes these files.
8. **More than 64 GB at once,** from Windows to a Mac and back. Nobody has tried it yet. Compare the speed in the window of the host with the one that Explorer shows.
9. **The limits** in the settings of the host, on Windows and on Linux: set 1 GB, and a larger paste has to fail on every computer. Set it back, and it has to work without a restart.

## Not checked, small things

- `InputHop.exe` in the MSI is made with clang-cl on a Mac since 4.1.1. Before, it was made with mingw-w64, and Microsoft Defender blocked it, see [ADR 006](ADR/006_BuildsOnAMac.md#why-not-mingw-w64-any-more). The new one was only tried in Wine: the MSI installs, the window opens, and 215 of 216 tests pass. The other one needs scan codes that Wine does not know. On a real Windows, open the MSI with Defender on and run `InputHopTests.exe`.
- On a Mac, try by hand: Caps Lock, media keys, double click, an ISO keyboard.
- The lower latency that came with 4.1.3 was only tried with the tests, on the Mac and Linux, and built for Windows. To be tried by hand:
  - On Windows 11 as the host: close the window, then move the cursor on a client. It must be as smooth as with the window open. `KeepThreadFast` forbids Windows to slow InputHop down, otherwise a pause of 4 ms may take 16.
  - On Wi-Fi: move the cursor on a client during a large download, with this version and the one before. `Prioritize` asks for the way of voice calls. Nobody has measured yet whether it helps. Both computers need the new version, because each one marks only what it sends itself. On Windows it needs the service qWAVE.
  - The ping in the window shows the second one, because it contains the way through the Wi-Fi card. It does not show the first: the wait in the send queue is not in it.
- The refresh rate of a client was only tried with the tests. To be tried by hand, on a Windows host and on a Linux host: the field in the dialog of a client, and how 60, 250 and 1000 feel. Windows waits in steps of a millisecond, so 1000 may be less there.
- Two Windows computers have not been tried with protocol 3.
- On a Windows host, `Ctrl+Alt+Home` with the keypad (Num Lock off) goes to the client but does not come back.
- On Linux, if the screens change in the same moment as a client connects, KDE refuses the barriers and ends the session. Press **Start** again.
- The cursor comes back up to two pixels higher or further left after a round trip: the place along the edge is rounded down on both computers.
- The links in the README work after the first `./build.sh promote`.
- Nothing builds the code automatically. The owner chose builds on a Mac over GitHub Actions, see [ADR 006](ADR/006_BuildsOnAMac.md).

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
- After every build without the certificate `InputHop` macOS ignores the old Accessibility permission. Remove InputHop from the list and allow it again. `./build.sh run` does not have this problem: it uses the permission of the terminal.
- `wixl` ignores what it does not know, without a word. Look at the result with `msiinfo export dist/InputHop.msi CustomAction`.
- In Wine on Apple silicon the app crashes when it looks for updates, because of Rosetta. Put `updates=0` into `settings.ini` there.
- In Wine, set `LC_ALL=C.UTF-8`. Otherwise `WindowsUpdatesTest` fails: Wine cannot make its folder.
- `clang-format` must be 23 or newer. Older ones cannot read `.clang-format`, or want other spaces.
- The expected values in `CryptoTest.cpp` come from OpenSSL and Python. If they stop matching, the code is wrong, not the test.
- `kwin_wayland --virtual` with its own `dbus-run-session` and `XDG_RUNTIME_DIR` is a whole KDE desktop without a screen. InputHop can be tried there without losing your own mouse.
- Tests listen only on 127.0.0.1. Otherwise the Windows firewall asks about them.

# The first pull requests

InputHop began as a fork of `Eamirus/input-hop`. GitHub deletes the pull requests of a fork when it becomes a repository of its own, so the descriptions of the first eight are kept here. None of them had comments or reviews. Numbers like `(#8)` in the commits up to 4.0.0 mean these.

The texts are as they were. Only the links to branches now lead to the commit in `main`, and the headings are one level lower.

## 1. InputHop 2.0.0: 14-character pairing code and protocol version

By FoxLightning from `pairing-code-14`, merged on 2026-12-31 as [`7a9cb97`](https://github.com/FoxLightning/input-hop/commit/7a9cb9724ea5247a00338146486d0385a74f41f3).

InputHop 2.0.0. It does not work together with 1.0.0, so update both computers.

- **Pairing code:** 14 characters instead of 8, 70 bits of randomness instead of 40. It looks like `ABCD-EFGH-JKLM-NP`.
- **Protocol version:** the fourth byte of the greeting (`MBR1` before, `MBR2` now) is checked on its own. If it differs, the app says "Different InputHop versions. Install the same one on both computers." See `docs/ADR/001_ProtocolVersion.md`.
- **Start with Windows:** if the saved code or address is not valid, InputHop shows its window and a message. Before, it stayed in the tray and said nothing.
- **Version 2.0.0** in the manifest, the Mac app and the properties of the exe, which had no version before.
- **Docs:** `docs/Security.md` explains how the connection is protected and where that ends. README covers the new message.

### After the update

- Old codes stop working. The PC with the mouse creates a new code at the first start. Type it on the second computer.
- InputHop 1.0.0 does not know the new message. Next to 2.0.0 it shows "No connection" as the second computer, or keeps waiting as the PC with the mouse.
- The password of the `InputHop` Wi-Fi network is made from the code, so it changes too. That will be handled in another PR.
- README links to the 1.0.0 release and the code in `Eamirus/input-hop`. Until 2.0.0 is there too, they do not work with this version.

### Checked

- Windows: clang-cl and MSVC builds, 59 of 59 tests with each, `format-check` and `tidy`. A new test covers the greeting of 1.0.0 in both roles.
- Not checked: the new message at Windows startup was not tried in the running app.
- Not checked: the Mac app and its checks (`InputHopChecks`, `fake-host.mjs`) were changed but not built or run, because there was no Mac.
- `docs/window.png` still shows a code of the old length.

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 2. Remove the option to create a Wi-Fi network

By FoxLightning from `wifi-hotspot`, merged on 2026-12-31 as [`10bd6f6`](https://github.com/FoxLightning/input-hop/commit/10bd6f68ed1b69d55c445519aff255d0ac14a2ff).

The checkbox "Create a Wi-Fi network for the second computer" is gone, with everything behind it: the Wi-Fi Direct access point, the HTTP proxy and the Wi-Fi password made from the pairing code. Windows can create such a network itself, so InputHop only shares the mouse and keyboard.

The first commit moves the feature to the Windows Mobile hotspot, the next ones remove it and tidy up. Only the total matters, so squash is a good fit.

### What changes for the user

- No checkbox, and the window is shorter.
- Without a router, README suggests a phone's hotspot. Not the Mobile hotspot of Windows: Windows treats it as a public network, so the firewall steps in README do not work there.
- A second PC no longer gets internet through InputHop. The app does not say so, it belongs in the release notes.

### Good to know for review

- `SystemProxy::Restore` stays. If InputHop 1.0.0 was cut off with its proxy on, the second PC would have no internet after the update without it.
- `MsgType::Proxy` is removed without raising the protocol version: both sides ignore unknown messages, and 2.0.0 has no release tag yet.
- The `hotspot` line in an old `settings.ini` is ignored.
- `bugprone-empty-catch` is on again in clang-tidy: only the hotspot needed the exception.

### Tested

- 51 tests pass with MSVC, clang and clang with ASan. clang-tidy and clang-format are clean. The proxy tests are removed together with the proxy.
- The window was checked in both roles, in a copy with made-up settings.

### Not tested

- [ ] Two computers connected with this build
- [ ] Two computers connected over a phone's hotspot
- [ ] The Mac build: one unused message type is removed there

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 3. Move the settings to their own window

By FoxLightning from `claude/settings-menu-refactor-2811bb`, merged on 2026-12-31 as [`9533967`](https://github.com/FoxLightning/input-hop/commit/9533967216b89b3b3f9b72a125ea3e57c5f2a66f).

The settings move from the main window to their own window, and two of them no longer need **Stop**.

### What changes for the user

- A **Settings...** button next to **Start** opens a window with the position of the second computer, the cursor speed and **Start with Windows**. **OK** saves, **Cancel** changes nothing.
- The position and the speed apply as soon as **OK** is pressed, also while connected. Before, they were locked until **Stop**.
- The position can be changed only on the computer with the mouse, the speed only on the second one. The other field is gray.
- An empty speed field keeps the old speed. Before, it became 10%.
- The status line moved below the buttons.
- While the settings window is open, a click on the tray icon shows that window, not the menu with Start and Exit.

![The main window](https://raw.githubusercontent.com/FoxLightning/input-hop/9533967216b89b3b3f9b72a125ea3e57c5f2a66f/docs/window.png)

### What changes in the code

- The settings window is a plain Windows dialog: its look is in `app.rc`, its code is `SettingsProc` in `main.cpp`.
- `Bridge::Update` takes a new position and speed at any moment. `HostInput` and `GuestInput` read the current values at every event, so nothing reconnects. The protocol does not change.

### Tested

- 52 tests pass with MSVC, one of them new: the speed changes without reconnecting. The clang build passes, clang-tidy and clang-format are clean.
- The settings window was checked in a copy of the app with its own settings: both roles, OK and Cancel, wrong numbers, after Start, after a restart.

### Not tested

- [ ] Changing the position and the speed while two real computers are connected

The Mac app is not changed: there the speed still needs **Stop**.

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 4. InputHop 3.0.0: one core for Windows and the Mac

By FoxLightning from `shared-core`, merged on 2026-12-31 as [`e2f719c`](https://github.com/FoxLightning/input-hop/commit/e2f719c33915ae4904660fca2da7faa258e95a8e).

Windows and the Mac now run the same C++ core, and InputHop speaks protocol 3. One commit per step:

1. **Shared core.** `src/core` holds both roles, the screen edges and the connection, without system headers. `src/win` catches and replays the input and shows the window. The hooks only report events, so what the host does at the edge now has tests. The proxy cleanup after 1.0.0 and the import of MouseBridge settings are gone.
2. **Protocol 3.** Keys are sent as USB HID codes. [Monocypher](https://monocypher.org) 4.0.3 replaces the encryption of Windows and macOS: Argon2id, BLAKE2b, ChaCha20-Poly1305.
3. **Mac app on the core.** Objective-C++ instead of Swift. `mac/build.sh` still needs only the Xcode Command Line Tools.

**Both computers must be updated.** InputHop 2 and 3 do not connect and say "Different InputHop versions".

A Mac with the mouse is put off. What an experiment on a real Mac showed, and the limit with password fields, is in `docs/ADR/002_SharedCore.md`.

#### Checked

- 82 tests pass on Windows with MSVC, clang and AddressSanitizer. clang-tidy and clang-format are clean.
- The results of the encryption are compared with OpenSSL and Python.
- A real Windows PC and a real Mac, both on 3.0.0, connect and work together.
- Not run: the tests on a Mac, and anything on Linux.

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 5. The same settings on Windows and the Mac

By FoxLightning from `claude/roadmap-docs-d928ad`, merged on 2026-12-31 as [`804ca74`](https://github.com/FoxLightning/input-hop/commit/804ca749e76a7a467f6a43f26aa9cd8d378ba23f).

Step 4 of [docs/Roadmap.md](https://github.com/FoxLightning/input-hop/blob/804ca749e76a7a467f6a43f26aa9cd8d378ba23f/docs/Roadmap.md): both windows offer the same settings, and the logic behind them exists once.

### What changes

- **Core:** `Settings` loads, saves and limits the settings over a small `SettingsStore`, and says what is missing before Start. `Texts` has the status and ping texts. The stored names stay the same, so nobody has to type the code again.
- **Windows:** the settings dialog has a new checkbox, "Swap Ctrl and Win". Like the speed, it works only on the second computer.
- **Mac:** the speed, "Use Ctrl as Command" and "Start at login" move to a separate settings window.
- **Both:** the speed and the swap change while connected. The swap waits until no key is held, so no key gets stuck.
- **Texts on Windows:** the second computer now shows only "Connected.". The ping hint "Update InputHop on the second computer" is gone: different protocol versions do not connect anyway.

The protocol does not change.

### Tested

- MSVC, clang and clang with AddressSanitizer: 94 of 94 tests pass in each. `format-check` and `tidy` are clean.
- The Windows dialog, in a separate test copy: both roles, wrong and empty speed, missing code and address, a change while running.

### Tried on a Mac

`src/mac/main.mm` was written on Windows. The owner built it on a Mac and tried it with a Windows host, which still ran the 3.0.0 build from before this change:

- [x] `mac/build.sh` builds
- [x] The code, the address, the speed and the checkbox from the previous version are still there
- [x] The speed changes while connected: on Enter, when clicking another window, when closing the settings window
- [x] "Use Ctrl as Command" can be switched while connected
- [x] "Start at login" works from the settings window

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 6. Call the two roles host and client in the window

By FoxLightning from `claude/host-client-refactor-4c3106`, merged on 2026-12-31 as [`f43b43e`](https://github.com/FoxLightning/input-hop/commit/f43b43eba71e840d776ca6df3dd3d4ec5b2bbd28).

The window called the two roles "the computer with the mouse" and "the second computer". Now it says **host** and **client** everywhere.

![The new window: host on the left, client on the right](https://github.com/FoxLightning/input-hop/blob/f43b43eba71e840d776ca6df3dd3d4ec5b2bbd28/docs/window.png?raw=true)

### What changes

- **Role:** "Host: the mouse and keyboard are connected here" and "Client: controlled from the host".
- **Host:** the IP and the ID (the computer name) are in two separate fields, "Current IP" and "Current ID". "New code" is now "Generate new code".
- **Client:** the field is called "Input host ID or IP". The button says Connect and Disconnect instead of Start and Stop, in the tray menu too.
- **Settings and messages:** the same words, for example "Client position" and "No computer with this ID. Try its IP."
- **Mac:** the same labels and button. The Mac has no role to choose, so its hint explains what the host is.
- **README, Security and Roadmap:** the steps and the picture match the new window.

The code and the stored settings still say `guest`, so the saved role stays. The protocol does not change.

### Tested

- MSVC, clang and clang with AddressSanitizer: 95 of 95 tests pass in each. `format-check` and `tidy` are clean.
- The Windows window, in a separate test copy: both roles, the IP and ID fields, a new code, Connect and Disconnect with an address that does not answer.

### Not tested yet

- [ ] `mac/build.sh` builds: `src/mac/main.mm` was changed on Windows
- [ ] The Mac window shows the new labels and Connect / Disconnect
- [ ] Two real computers connect with this build, by ID and by IP

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 7. Add Linux: KDE Plasma on Wayland, as the host and as the client

By FoxLightning from `linux-kde`, merged on 2026-12-31 as [`cdcce0a`](https://github.com/FoxLightning/input-hop/commit/cdcce0ad2bd2a71fa27fdc221cb912bc141e30ed).

InputHop now runs on Linux, as the host and as the client. The first desktop is KDE Plasma on Wayland. This is step 5 of the [roadmap](https://github.com/FoxLightning/input-hop/blob/cdcce0ad2bd2a71fa27fdc221cb912bc141e30ed/docs/Roadmap.md).

### What is new

- **Input** goes through the desktop portals and libei: `RemoteDesktop` on the client, `InputCapture` on the host. No root, no driver.
- **Permission first.** KDE asks the user, and only then does InputHop connect. Otherwise the cursor would leave the host and get stuck.
- **Window, settings and tray** are Qt 6 and use the same words as #6. The app is about 0.5 MB, because Qt comes from the system.
- **Shared core:** only a comment changed. The protocol is the same, so 3.0.0 on Windows works with it.
- `tidy` on Windows skips the Linux tests, because they cannot be compiled there.

Why it is built this way: [ADR 004](https://github.com/FoxLightning/input-hop/blob/cdcce0ad2bd2a71fa27fdc221cb912bc141e30ed/docs/ADR/004_Linux.md). How to build it: the Linux section of the README.

### Limits that come from KDE

- The host asks for permission after every **Start**. The client asks once.
- Crossing the edge with a mouse button or a key held is not stopped, and the host does not notice the release. Pressing it once more helps.
- The cursor can cross from the lock screen of the host.
- Caps Lock, Num Lock and layout keys like `Alt+Shift` change the host too.
- `Ctrl+Alt+Home` only brings the cursor back.

The [known problems](https://github.com/FoxLightning/input-hop/blob/cdcce0ad2bd2a71fa27fdc221cb912bc141e30ed/docs/Roadmap.md#known-problems-on-linux) are in the roadmap. One of them is ours and not solved yet: a game on the client may lose the mouse after a long turn towards the host.

### Tested

- All 107 tests pass with GCC 15, 23 of them are new. They also pass with AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer.
- Two separate KDE Plasma 6.6 desktops without a screen: crossing and returning, buttons, wheel, keys and their repeat, both shortcuts, a game that holds the mouse, a new side and scale while connected, a refused permission, reconnecting at once, a screen that changes while the client leaves, a crash of the portal on the host and on the client. Older versions of KDE's portal were imitated by freezing it.
- Real computers: Linux as the client of a Windows host, mouse and keyboard.

### Not tested

- Linux as the host on a real computer
- Linux together with a Mac
- Several monitors, touchpad, GNOME
- The Windows and Mac builds with this change. In their code only a comment in `src/core/Desktop.h` is different; the build files also changed.

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 8. Several clients at once: InputHop 4.0.0

By FoxLightning from `claude/multi-computer-connection-arch-900b38`, merged on 2027-01-01 as [`d9521f8`](https://github.com/FoxLightning/input-hop/commit/d9521f8a19ee10a232fe1036620345d0913940b8).

The host works with several clients at once and shows them in a list. This is all of [ADR 005](https://github.com/FoxLightning/input-hop/blob/d9521f8a19ee10a232fe1036620345d0913940b8/docs/ADR/005_SeveralClients.md).

**The version is 4.0.0 and does not connect to 3.0.0.** Update all computers together.

### What is new

- **Several clients at once.** Each has its own connection, so a slow or silent one does not stop the others.
- **A list in the window of the host.** Every client has its name, its side, a status (Active, Connected, Offline, Stopped), the ping, **Stop** and **Settings**.
- **Stop** in a row keeps the cursor away without disconnecting the client.
- **Settings** in a row choose the side. If it is taken, the two clients swap. **Forget** removes a client that is not connected.
- **Manual** instead of a side: no edge leads there or back, only `Ctrl+Alt+Page Up` and `Page Down`. There may be several such clients.
- `Ctrl+Alt+Home` goes back to the client that had the cursor last.
- **The host knows a client again** by a number that the client keeps, and stores its side. A new client gets a free side: right, left, above, below. After that it is Manual.

### What to know

- The side is no longer in the general settings. The one that was chosen in 3.0.0 goes to the first client that connects.
- All clients use the same pairing code. One of them can read what is typed on another if it records the network traffic. See [Security.md](https://github.com/FoxLightning/input-hop/blob/d9521f8a19ee10a232fe1036620345d0913940b8/docs/Security.md).
- On a Linux host the shortcuts for Manual clients work only while the cursor is on a client. If no client has a side, nothing leads to them, and the list says so.
- KDE takes the input away when the barriers at the edges change. So on Linux new sides wait until the cursor is back.

### Tested

- All 177 tests pass on Linux with GCC 15. Before the last small fixes they also passed with clang 21 and AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer. In them one host and two clients connect through the network of one computer, with invented mice.
- The real Linux window and the real capture, driven by programs against an imitation of the KDE portal. These programs are not in this pull request.
- Step 1 on Windows: built with MSVC and clang, all tests, the real hooks with input from `SendInput`, and a real second computer.

### Not tested

- **Steps 2 and 3 on Windows.** They were not compiled there yet, and nobody has seen the new window.
- **The Mac:** none of the steps was compiled there.
- A real mouse and keyboard, and two real clients at once.
- `docs/window.png` in the README still shows the old window.

What to try by hand is in the [roadmap](https://github.com/FoxLightning/input-hop/blob/d9521f8a19ee10a232fe1036620345d0913940b8/docs/Roadmap.md#step-7-several-clients).

🤖 Generated with [Claude Code](https://claude.com/claude-code)

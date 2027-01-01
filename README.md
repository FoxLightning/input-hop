# InputHop

**Push your cursor past the screen edge. Now you control your other computer.**

One mouse. One keyboard. Your Windows or Linux PC, plus other PCs and MacBooks.

![Animation: the cursor crosses from the first PC to the second, and the keyboard types there](docs/demo.gif)

## Start (3 minutes)

For two Windows PCs. Is one of them a Mac or a Linux PC? See [MacBook as the second computer](#macbook-as-the-second-computer) and [Linux](#linux).

1. [Download `InputHop.exe`](https://github.com/Eamirus/input-hop/releases/latest/download/InputHop.exe) and run it on both PCs.
2. PC with the mouse: it is the **Host** already, press **Start**.
3. Second PC: press **Switch to client**, type the code and the ID or IP from the first PC, press **Connect**.

Now move the cursor past the right edge. Is the second PC on another side? On the PC with the mouse, press **Settings** next to its name and choose the side.

![InputHop windows: first PC on the left, second PC on the right](docs/window.png)

**Cursor stuck on the other computer?** Press `Ctrl+Alt+Home`.

After **Start** or **Connect**, closing the window leaves InputHop running in the tray. To exit, right-click its icon.

## More than two computers

Connect each one the same way, with the same code. The PC with the mouse shows them in a list:

- **Active** is the one that has the cursor now.
- **Pause** keeps the cursor away from a computer without disconnecting it.
- **Settings** is where you choose its side: right, left, above, below or **Manual**. If the side is taken, the two computers swap. **Forget** removes a computer that is not connected.

No edge leads to a **Manual** computer, and none leads back. `Ctrl+Alt+Page Down` and `Ctrl+Alt+Page Up` go from one to the next, `Ctrl+Alt+Home` brings the cursor back. This is good for games, and for more than four computers.

## MacBook as the second computer

The mouse and keyboard stay on the Windows PC. There is no ready-made Mac app to download yet: you build it with one script.

1. Windows PC: run `InputHop.exe`, press **Start**. It must have the same version as the Mac app. The download above is still 1.0.0 and does not work with it, so [build the exe](#build) too. You can do that on the Mac.
2. Mac: install the Xcode Command Line Tools with `xcode-select --install`, and [Homebrew](https://brew.sh). Then run this in Terminal:

```sh
brew install cmake ninja
git clone https://github.com/FoxLightning/input-hop.git
cd input-hop
./build.sh mac
```

3. Open `dist/InputHop-mac.zip`, move InputHop to Applications and open it. Type the code and the ID or IP from the Windows PC, press **Connect**.
4. Allow InputHop in **System Settings > Privacy & Security > Accessibility**. If macOS asks about the local network, allow that too.

| Windows keyboard | Mac |
|---|---|
| Win | Command |
| Alt | Option |
| Ctrl | Control |

**Want `Ctrl+C` to copy?** Tick **Use Ctrl as Command** in **Settings**. Win then becomes Control.

InputHop stays in the menu bar and reconnects by itself. In **Settings** you can also change the cursor speed and start it at login.

## Linux

Works as either computer. Tried with KDE Plasma 6.6 on Wayland. Other desktops and X11 have not been tried. There is no package to download yet: you build it.

1. Install what the build needs. On Ubuntu:

```sh
sudo apt install build-essential cmake ninja-build pkg-config libei-dev qt6-base-dev
```

2. Build and install InputHop for your user:

```sh
git clone https://github.com/FoxLightning/input-hop.git
cd input-hop
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build/linux
cmake --install build/linux
```

3. Open **InputHop** from the application menu. PC with the mouse: leave **Host** selected, press **Start**. Second PC: choose **Client**, type the code and the ID or IP from the host, press **Connect**.
4. KDE asks whether InputHop may use the mouse and keyboard: allow it. The second computer asks only once. The computer with the mouse asks after every **Start**, because KDE cannot remember this answer yet.

## You need

- The computer with the mouse: Windows 10 or 11, or Linux with KDE Plasma 6 on Wayland.
- The second computer: the same, or macOS 13 or newer.
- The same network. **No router?** Connect both to a phone's hotspot. This usually works too.

## You get

- On Windows, one small exe. No installer, no account.
- An encrypted connection.
- Live ping in the window.

## More

<details>
<summary><b>It does not connect</b></summary>

**"The codes on the two computers do not match"**: type the code again.

**"Different InputHop versions"**: install the same version on all computers, the Mac too. The version is in the title of the window. 4.0.0 does not connect to 3.0.0. InputHop 1.0.0 does not know this message: it shows "No connection" or keeps waiting. Its codes are also shorter: 8 characters, not 14.

**"No connection"**:

1. Check the ID or IP. If one does not work, try the other.
2. Turn off the VPN and leave the guest Wi-Fi.
3. Set the network to **Private** on the PC with the mouse.
4. On a Mac, allow InputHop in **System Settings > Privacy & Security > Local Network**.
5. Still nothing? Run this on the PC with the mouse, in PowerShell as administrator:

```powershell
New-NetFirewallRule -DisplayName InputHop -Direction Inbound -Protocol TCP -LocalPort 45871 -Profile Private -Action Allow
```

</details>

<details>
<summary><b>Mac: good to know</b></summary>

- **The cursor does not move after a rebuild?** macOS may ignore the old permission. Remove InputHop from the Accessibility list and allow it again.
- `Win+L` locks the Windows PC. For `Cmd+L`, tick **Use Ctrl as Command** in **Settings** and press `Ctrl+L`.
- The keyboard layout is the Mac's own. The Mac's keypad has no Num Lock: it always types digits.
- The app is not signed with an Apple certificate, so macOS may warn about it.

</details>

<details>
<summary><b>Linux: good to know</b></summary>

- **Do not cross the edge with a mouse button or a key held.** KDE does not stop the cursor then, and the first computer does not notice that you let go: a held key keeps typing there. Press the same button or key there once more to stop it.
- **Caps Lock, Num Lock and layout keys like `Alt+Shift` work on both computers at once** when Linux is the first one: KDE sees them before InputHop does. Check the layout when you come back.
- **Locking the first computer does not lock the second one.** The cursor can still cross from the lock screen. Lock both when you leave.
- A game on the second computer may lose the mouse if you turn far towards the first computer. If the first computer runs Windows, choose **Manual** for the second one while you play. If it runs Linux, this helps only when another computer stands at an edge: nothing else leads to a **Manual** one.
- The cursor crosses near the screen corners too.
- `Ctrl+Alt+Home` only brings the cursor back. To go to the second computer, cross the edge.
- `Ctrl+Alt+Page Down` and `Page Up` work only while the cursor is on another computer. So the way to a **Manual** one begins at an edge.
- `Meta+Shift+Esc` is KDE's own way to get the cursor back.
- KDE shows a notification every time the cursor crosses.
- With several monitors, the cursor crosses only where no other monitor touches that edge of the screen.
- Your firewall may block the connection. The computer with the mouse needs TCP port 45871 open.

</details>

<details>
<summary><b>Limits</b></summary>

- A Mac can only be the second computer. It cannot control another one.
- All computers use the same code, so connect only those that you trust equally. See [Security.md](docs/Security.md).
- No clipboard or sound sharing.
- `Ctrl+Alt+Del`, `Win+L`, the UAC prompt and the lock screen do not work on a second Windows PC.
- The cursor does not cross while a button is held, near a screen corner, or while a game holds it. Linux is different, see above.
- Windows that run as administrator need InputHop as administrator on both PCs.
- The exe is not signed, so SmartScreen or an antivirus may warn about it.

Keyboard layout, Caps Lock and Num Lock follow the second computer. If the first one runs Linux, they change there too.

How the connection is protected: [docs/Security.md](docs/Security.md). Settings and the code are stored unencrypted: on Windows in `%LOCALAPPDATA%\InputHop\settings.ini`, on a Mac in the app's preferences (`io.github.foxlightning.inputhop`), on Linux in `~/.config/InputHop/settings.ini`.

</details>

<details>
<summary><b>How the code is organized</b></summary>

C++20 with a shared core. The window is plain Win32 on Windows, AppKit on a Mac and Qt 6 on Linux. The only third-party library inside the app is [Monocypher](https://monocypher.org), for encryption. On Linux it also uses Qt and libei from the system. The tests use GoogleTest.

- `src/core`: everything that does not depend on the system. It includes no system headers.
  - `HostInput`: decides when the cursor leaves the first PC, and sends the input.
  - `GuestInput`: replays it on the second computer.
  - `Link`: connection over TCP 45871, encrypted. `Crypto`: the keys and the encryption.
  - `Bridge`: starts the host or the client. The client connects and reconnects.
  - `HostServer`, `ClientList`: the host's connections to all clients, and who stands where.
  - `Settings`, `Texts`: what the windows of all systems share.
  - `Desktop`, `Capture`, `SettingsStore`, `Net`, `System`: what the core needs from the system.
- `src/win`: the same for Windows. `WindowsCapture` sets the hooks, `HookedInput` decides who gets each event. `WindowsKeys`: Windows keys to USB HID codes and back. `main.cpp`: window and tray.
- `src/mac`: the same for a Mac, but only as the second computer. `src/posix`: what the Mac shares with Linux.
- `src/linux`: the same for Linux. `LinuxDesktop` replays the input, `LinuxCapture` catches it, `PortalSession` asks the desktop for permission. `ClientTable`: the list in the window. `main.cpp`: window and tray.
- `tests/`: everything that works without a real mouse and keyboard.
- [docs/Roadmap.md](docs/Roadmap.md): what is done and what comes next. Start here to continue the work.
- `docs/ADR/`: why things are the way they are. [001: protocol version](docs/ADR/001_ProtocolVersion.md), [002: one core for every system](docs/ADR/002_SharedCore.md), [003: protocol 3](docs/ADR/003_Protocol3.md), [004: Linux](docs/ADR/004_Linux.md), [005: several clients](docs/ADR/005_SeveralClients.md), [006: builds on a Mac](docs/ADR/006_BuildsOnAMac.md).

</details>

## Build

**Windows.** Install Visual Studio 2022 or newer with C++ and the Windows SDK. Then run:

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

The exe is in `build\Release`. For Visual Studio 2026, use the CMake that comes with it.

<details>
<summary><b>Tests, clang, clang-format and clang-tidy</b></summary>

Run these in a Developer PowerShell for Visual Studio (x64). The first run downloads GoogleTest.

```powershell
cmake --preset msvc
cmake --build --preset msvc
ctest --preset msvc
```

For clang, unpack [LLVM](https://github.com/llvm/llvm-project/releases) 23 or newer and set `LLVM_ROOT` to its folder. The clang inside Visual Studio is older and is refused. Clang still needs Visual Studio for the C++ library and the Windows SDK.

| Preset | What it does |
|---|---|
| `msvc` | the same compiler as the released exe |
| `clang` | a second compiler finds other mistakes |
| `clang-asan` | the tests also catch memory errors |
| `clang-debug` | for a debugger |
| `clang-coverage` | shows which lines the tests run |

Before a commit:

```powershell
cmake --build --preset clang --target format
cmake --build --preset clang --target tidy
```

Test coverage, the report is `build\clang-coverage\coverage\html\index.html`:

```powershell
cmake --preset clang-coverage
cmake --build --preset clang-coverage --target coverage
```

To keep the reformatting commit out of `git blame`, run `git config blame.ignoreRevsFile .git-blame-ignore-revs`.

</details>

**Mac, and from a Mac for Windows and Linux.** Install the Xcode Command Line Tools with `xcode-select --install`, and [Homebrew](https://brew.sh). Then install the tools:

```sh
brew install cmake ninja mingw-w64 colima docker
```

`mingw-w64` is only for Windows, `colima` and `docker` are only for Linux. On Apple silicon, Linux also needs Rosetta: `softwareupdate --install-rosetta`.

| Command | What it does |
|---|---|
| `./build.sh run` | builds InputHop Dev and starts it, `Ctrl+C` stops it |
| `./build.sh test` | runs the tests on the Mac and looks for memory errors |
| `./build.sh mac` | makes `dist/InputHop-mac.zip`, for Apple silicon and Intel |
| `./build.sh windows` | makes `dist/InputHop.exe` |
| `./build.sh linux` | makes `dist/InputHop-linux.deb`, for Ubuntu 26.04 and newer |
| `./build.sh all` | makes all three |

<details>
<summary><b>Good to know</b></summary>

- InputHop Dev is another app for macOS: it has its own settings and does not touch the installed InputHop.
- `./build.sh run` uses the Accessibility permission of your terminal, so you allow it once and not after every build. Everything you start in that terminal can then control the Mac too. If you do not want that, start `build/mac-debug/InputHop.app` from Finder and allow it again after each build.
- The tests run on the Mac and on Linux. For Windows, copy `build/windows/tests/InputHopTests.exe` to a Windows PC and run it there.
- Linux is built in a small virtual machine. The first time takes a few minutes. The script starts the machine and stops it at the end. To keep it running after the first build, run `colima start inputhop --activate=false`. To remove it, run `colima delete inputhop --data`.
- The Linux build works only if the repository is inside your home folder: the machine does not see other folders.
- To install the package: `sudo apt install ./InputHop-linux.deb`.

</details>

**Linux.** See [Linux](#linux) above. The tests play the desktop themselves and do not touch your mouse. They need one more package:

```sh
sudo apt install libeis-dev
cmake -S . -B build/linux -G Ninja -DINPUTHOP_TESTS=ON
cmake --build build/linux
ctest --test-dir build/linux --output-on-failure -j 4
```

## License

[MIT](LICENSE)

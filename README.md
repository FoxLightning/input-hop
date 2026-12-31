# InputHop

**Push your cursor past the screen edge. Now you control your other computer.**

One mouse. One keyboard. Your Windows PC, plus a second PC or a MacBook.

![Animation: the cursor crosses from the first PC to the second, and the keyboard types there](docs/demo.gif)

## Start (3 minutes)

For two Windows PCs. Is the second one a Mac? See [MacBook as the second computer](#macbook-as-the-second-computer).

1. [Download `InputHop.exe`](https://github.com/Eamirus/input-hop/releases/latest/download/InputHop.exe) and run it on both PCs.
2. PC with the mouse: press **Start**.
3. Second PC: choose **This is the second computer**, type the code and address from the first PC, press **Start**.

Now move the cursor past the edge.

![InputHop windows: first PC on the left, second PC on the right](docs/window.png)

**Cursor stuck on the other computer?** Press `Ctrl+Alt+Home`.

## MacBook as the second computer

The mouse and keyboard stay on the Windows PC. There is no ready-made Mac app to download yet: you build it with one script.

1. Windows PC: run `InputHop.exe`, press **Start**.
2. Mac: install the Xcode Command Line Tools with `xcode-select --install`. Then run this in Terminal:

```sh
git clone https://github.com/Eamirus/input-hop.git
cd input-hop
mac/build.sh
```

3. Move `mac/build/InputHop.app` to Applications and open it. Type the code and address from the Windows PC, press **Start**.
4. Allow InputHop in **System Settings > Privacy & Security > Accessibility**. If macOS asks about the local network, allow that too.

| Windows keyboard | Mac |
|---|---|
| Win | Command |
| Alt | Option |
| Ctrl | Control |

**Want `Ctrl+C` to copy?** Tick **Use Ctrl as Command**. Win then becomes Control.

InputHop stays in the menu bar and reconnects by itself. It can also start at login.

## You need

- The computer with the mouse: Windows 10 or 11.
- The second computer: Windows 10 or 11, or macOS 13 or newer.
- The same router. **No router?** A Wi-Fi adapter in both computers.

## You get

- On Windows, one small exe. No installer, no account.
- An encrypted connection.
- Live ping in the window.
- Its own Wi-Fi network that shares the internet with the second computer.

## More

<details>
<summary><b>It does not connect</b></summary>

**"The codes on the two computers do not match"**: type the code again.

**"Different InputHop versions"**: install the same version on both computers, the Mac too. InputHop 1.0.0 does not know this message: it shows "No connection" or keeps waiting. Its codes are also shorter: 8 characters, not 14.

**"No connection"**:

1. Check the address.
2. Turn off the VPN and leave the guest Wi-Fi.
3. Set the network to **Private** on the PC with the mouse.
4. On a Mac, allow InputHop in **System Settings > Privacy & Security > Local Network**.
5. Still nothing? Run this on the PC with the mouse, in PowerShell as administrator:

```powershell
New-NetFirewallRule -DisplayName InputHop -Direction Inbound -Protocol TCP -LocalPort 45871 -Profile Private -Action Allow
```

</details>

<details>
<summary><b>Connect without a router</b></summary>

1. PC with the mouse: tick **Create a Wi-Fi network for the second computer**, press **Start**.
2. Second PC: join the network shown in the window. The password is there too.
3. Second PC: enter the address shown under the password.

This is the Mobile hotspot built into Windows. If the PC with the mouse has internet, the second computer gets it too. Without internet, the mouse and keyboard still work.

- **"Mobile hotspot is already on"**: turn it off in Windows Settings. InputHop then starts its own.
- The network is called `InputHop`. Before Windows 11 24H2, it has the hotspot name and password from Windows Settings. InputHop never changes those settings.
- **On a Mac** this should work too, but nobody has tested it.

</details>

<details>
<summary><b>Mac: good to know</b></summary>

- **The cursor does not move after a rebuild?** macOS may ignore the old permission. Remove InputHop from the Accessibility list and allow it again.
- `Win+L` locks the Windows PC. For `Cmd+L`, tick **Use Ctrl as Command** and press `Ctrl+L`.
- The keyboard layout is the Mac's own. The Mac's keypad has no Num Lock: it always types digits.
- The app is not signed with an Apple certificate, so macOS may warn about it.

</details>

<details>
<summary><b>Limits</b></summary>

- A Mac can only be the second computer. It cannot control a Windows PC.
- No clipboard or sound sharing.
- `Ctrl+Alt+Del`, `Win+L`, the UAC prompt and the lock screen do not work on a second Windows PC.
- The cursor does not cross while a button is held, near a screen corner, or while a game holds it.
- Windows that run as administrator need InputHop as administrator on both PCs.
- The exe is not signed, so SmartScreen or an antivirus may warn about it.

Keyboard layout, Caps Lock and Num Lock follow the second computer.

How the connection is protected: [docs/Security.md](docs/Security.md). Settings and the code are stored unencrypted: on Windows in `%LOCALAPPDATA%\InputHop\settings.ini`, on a Mac in the app's preferences (`io.github.eamirus.inputhop`).

</details>

<details>
<summary><b>How the code is organized</b></summary>

Windows: C++20, plain Win32. Mac: Swift. No third-party libraries in the apps; the Windows tests use GoogleTest.

- `HostInput`: catches the mouse and keyboard on the first PC.
- `GuestInput`: replays them on the second PC. `Desktop`: what it needs from Windows, so that tests can replace it.
- `Link`: connection over TCP 45871, AES-256-GCM.
- `Hotspot`: own Wi-Fi network with shared internet, through the Windows Mobile hotspot.
- `SystemProxy`: only cleans up after InputHop 1.0.0, which shared the internet through a proxy.
- `Bridge`: connects and reconnects. `main.cpp`: window and tray.
- `tests/`: everything that works without a real mouse, keyboard and Wi-Fi.
- `mac/`: the app for a Mac as the second computer. It speaks the same protocol, so change `Link` and `Crypto` in both places.
- `docs/ADR/`: why things are the way they are. [001: protocol version](docs/ADR/001_ProtocolVersion.md).

</details>

## Build

**Windows.** Install Visual Studio 2022 or newer with C++ and the Windows SDK 10.0.26100 or newer. Then run:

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

**Mac.** Run `mac/build.sh`. To run the checks, you also need Node.js:

```sh
cd mac
swift build
.build/debug/InputHopChecks
node test/fake-host.mjs
```

## License

[MIT](LICENSE)

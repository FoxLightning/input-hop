# InputHop

**Push your cursor past the screen edge. Now you control your other computer.**

One mouse. One keyboard. Your Windows or Linux PC, plus other PCs and MacBooks.

![Animation: the cursor crosses from the first PC to the second, and the keyboard types there](docs/demo.gif)

## How to install

Run the command for your system on each computer. It downloads the latest InputHop and installs it, without administrator rights. Then connect the computers: [Start](#start-3-minutes).

**Windows** 10 or 11, in PowerShell. InputHop starts by itself:

```powershell
curl.exe -fLo "$env:TEMP\InputHop.msi" https://github.com/FoxLightning/input-hop/releases/latest/download/InputHop.msi; if ($?) { msiexec /i "$env:TEMP\InputHop.msi" }
```

**macOS** 13 or newer, in Terminal. InputHop starts by itself, and macOS does not ask for **Open Anyway**. A Mac can only be the [second computer](#macbook-as-the-second-computer):

```sh
curl -fLo /tmp/InputHop.dmg https://github.com/FoxLightning/input-hop/releases/latest/download/InputHop-mac.dmg &&
  hdiutil attach -quiet -nobrowse -mountpoint /tmp/InputHop /tmp/InputHop.dmg &&
  rm -rf /Applications/InputHop.app &&
  ditto /tmp/InputHop/InputHop.app /Applications/InputHop.app &&
  open /Applications/InputHop.app; hdiutil detach -quiet /tmp/InputHop
```

**Linux**: Ubuntu 26.04 or newer with KDE Plasma, in a terminal. Then open InputHop from the application menu:

```sh
wget -O InputHop-linux https://github.com/FoxLightning/input-hop/releases/latest/download/InputHop-linux &&
  chmod +x InputHop-linux && ./InputHop-linux --install && rm InputHop-linux
```

## Start (3 minutes)

For two Windows PCs. Is one of them a Mac or a Linux PC? See [MacBook as the second computer](#macbook-as-the-second-computer) and [Linux](#linux).

1. [Download `InputHop.msi`](https://github.com/FoxLightning/input-hop/releases/latest/download/InputHop.msi) and open it on both PCs. It installs InputHop without administrator rights and starts it.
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
- **Settings** is where you choose its side: right, left, above, below or **Manual**. If the side is taken, the two computers swap. **Swap Ctrl and Win** changes the two keys only for this computer. **Mouse refresh rate** is how many times a second the mouse moves there at most: 250 is usual, more suits a fast screen, less suits a weak Wi-Fi. **Forget** removes a computer that is not connected.

`Ctrl+Alt+Page Down` and `Ctrl+Alt+Page Up` go round all computers: the PC with the mouse, then the others in the order of the list. `Ctrl+Alt+Home` brings the cursor back, and then to the last one again. After these keys the cursor is in the middle of the main screen.

No edge leads to a **Manual** computer, and none leads back, only these keys. This is good for games, and for more than four computers.

## Copy and paste between computers

Copy a text or files on one computer, move the cursor to another one and paste. There is one last copy for all computers, and the window of the host shows where it was made.

- **The content is sent only when you paste.** Names and sizes of files may go earlier, because some file managers look at them. The data goes straight from one computer to the other, encrypted.
- **Files and folders** can have up to 256 GB together and 100,000 files. You can change both in **Settings** on the host, for all computers. A text can have up to 1 MB. Links are left out, and so are names that the other system does not allow. The window says so.
- **The window of the host shows how far a paste is and how fast,** like `Inserting 2/3 files 90%, 112 MB/s`. The computer where you paste shows it too.
- **Cancel** is in the copy window of Explorer, on Linux in that of the file manager, and on a Mac in a small window of InputHop.
- **If the connection breaks,** a paste of files waits and goes on by itself when it is back. After two minutes it fails, and you can paste again. On Windows you can cancel meanwhile with a right click on the icon next to the clock.
- **A text that does not come within two seconds** is not inserted, so that the program does not stand still. InputHop tells you when it is there: then paste again. If you never want to wait, turn on **Send text before it is pasted** in **Settings** on the host. Then a copied password goes to the computer with the cursor too, even if you do not paste it there.
- **On a Mac with macOS 26, Finder waits for the files** in its own copy window, as long as it takes. Its bar stands still until a file is complete, so look at the small window of InputHop. To stop, press **Cancel** there: Finder then says that an item cannot be found. Cancel in the window of Finder deletes only its copy, and the files still come.
- **Other programs on a Mac do not wait long,** and neither does Finder with more than 1000 files or another macOS. If the files need more than about 15 seconds, InputHop says when they are there. Then paste once more. If you have copied something else meanwhile, press **Put back** in its small window first.
- **Two clients** connect to each other directly. Windows or macOS may ask on a client whether InputHop may accept connections: allow it. If the window says that the two cannot connect, allow InputHop in the firewall of one of them, as [below](#more).
- Pictures are not sent yet. Of a formatted text only the plain text is sent.
- **Files that have come take room on the disk**, so that a second paste does not send them again. InputHop deletes them 10 minutes after they were read last, and always leaves 3 GB of the disk free. Every computer has its own numbers for this in **Settings**, and there **Clean** deletes the files at once.

Do not want this? Turn **Shared clipboard** off in **Settings**: on the host it is off for all computers, on a client only there. What you copy may be a password: see [Security.md](docs/Security.md).

## MacBook as the second computer

The mouse and keyboard stay on the Windows PC. For these first steps the Mac still needs its own trackpad or mouse.

1. Windows PC: install InputHop as above, press **Start**.
2. Mac: [download `InputHop-mac.dmg`](https://github.com/FoxLightning/input-hop/releases/latest/download/InputHop-mac.dmg), open it and move InputHop to Applications.
3. Open InputHop there. The first time macOS refuses, because the app has no certificate from Apple. Open **System Settings > Privacy & Security**, scroll down and press **Open Anyway**.
4. Type the code and the ID or IP from the Windows PC, press **Connect**.
5. Allow InputHop in **System Settings > Privacy & Security > Accessibility**. If macOS asks about the local network, allow that too.

| Windows keyboard | Mac |
|---|---|
| Win | Command |
| Alt | Option |
| Ctrl | Control |

**Want `Ctrl+C` to copy?** On the PC with the mouse, press **Settings** next to the name of the Mac and tick **Swap Ctrl and Win**. Win then becomes Control. Was **Use Ctrl as Command** ticked on a Mac with 4.1.1 or older? Update the Mac, and tick it here instead.

InputHop stays in the menu bar and reconnects by itself. In **Settings** you can also change the cursor speed and start it at login.

## Linux

Works as either computer. Tried with KDE Plasma 6.6 on Wayland. Other desktops and X11 have not been tried.

1. On Ubuntu 26.04 or newer, install InputHop for your user with the [Linux command above](#how-to-install). No administrator rights are needed.
2. Open **InputHop** from the application menu. PC with the mouse: it is the **Host** already, press **Start**. Second PC: press **Switch to client**, type the code and the ID or IP from the host, press **Connect**.
3. KDE asks whether InputHop may use the mouse and keyboard: allow it. The second computer asks only once. The computer with the mouse asks after every **Start**, because KDE cannot remember this answer yet.

<details>
<summary><b>Another Linux: build it yourself</b></summary>

Install what the build needs. This is for Ubuntu and Debian:

```sh
sudo apt install build-essential cmake ninja-build pkg-config fuse3 libei-dev libfuse3-dev libwayland-dev qt6-base-dev \
    wayland-protocols
```

Then build InputHop and install it for your user:

```sh
git clone https://github.com/FoxLightning/input-hop.git
cd input-hop
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux
build/linux/InputHop --install
```

</details>

## Updates

InputHop looks for a new version at the start and every hour. Nothing is installed before you press a button.

- **Update** brings this computer to the new version. InputHop closes, starts again and connects.
- **Update clients** on the PC with the mouse does the same on all connected computers. They need the internet for it.
- **Download...** instead of **Update** means that this copy of InputHop cannot replace itself, because it is not the installed one. Install what your browser downloads by hand.
- **Is the first number of the version another one?** Then the old and the new InputHop do not connect to each other. Press **Update clients** first, then **Update** on the PC with the mouse.

In **Settings** you can turn the check off and choose the **Update channel**: **Release** or **Test**. Every computer has its own. After a change back to **Release**, InputHop offers the released version, also if it is older: you press **Update** there as well. While a version is not released yet, the title of the window says **Test**, and so does the list of the clients.

**Update clients** installs the version from the channel of the PC with the mouse. The clients keep their own channel.

Do you have InputHop from before 4.1.0? Install 4.1.0 by hand once on every computer. On Windows, delete the old `InputHop.exe` afterwards: only the installed InputHop can update itself. On a Mac, 4.1.0 is a new app for macOS: type the code and allow Accessibility once more.

## You need

- The computer with the mouse: Windows 10 or 11, or Linux with KDE Plasma 6 on Wayland.
- The second computer: the same, or macOS 13 or newer.
- The same network. **No router?** Connect both to a phone's hotspot. This usually works too.

## You get

- A small app. No account, and no administrator rights.
- [Updates](#updates) for all computers with one button.
- An encrypted connection.
- [A shared clipboard](#copy-and-paste-between-computers) for text and files.
- Live ping in the window.

## More

<details>
<summary><b>It does not connect</b></summary>

**"The codes on the two computers do not match"**: type the code again.

**"Different InputHop versions"**: install the same version on all computers, the Mac too. The version is in the title of the window. 5.0.0 does not connect to 4.x. InputHop 1.0.0 does not know this message: it shows "No connection" or keeps waiting. Its codes are also shorter: 8 characters, not 14.

**"No connection"**:

1. Check the ID or IP. If one does not work, try the other.
2. Turn off the VPN and leave the guest Wi-Fi.
3. Set the network to **Private** on the PC with the mouse.
4. On a Mac, allow InputHop in **System Settings > Privacy & Security > Local Network**.
5. Still nothing? Run this on the PC with the mouse, in PowerShell as administrator. If only the clipboard between two clients does not work, run it on one of them:

```powershell
New-NetFirewallRule -DisplayName InputHop -Direction Inbound -Protocol TCP -LocalPort 45871 -Profile Private -Action Allow
```

</details>

<details>
<summary><b>Mac: good to know</b></summary>

- **The cursor does not move after you installed your own build?** macOS ignores the old permission. Remove InputHop from the Accessibility list and allow it again. Updates from inside the app keep the permission.
- `Win+L` locks the Windows PC. For `Cmd+L`, tick **Swap Ctrl and Win** in the settings of the Mac and press `Ctrl+L`.
- The keyboard layout is the Mac's own. The Mac's keypad has no Num Lock: it always types digits.
- The app is not signed with a certificate from Apple, so macOS warns before the first start. It does not ask again after an update.
- InputHop updates itself only if it is in a folder that you can change, like Applications. Otherwise it shows **Download...**.

</details>

<details>
<summary><b>Linux: good to know</b></summary>

- InputHop is one file, `~/.local/bin/InputHop`. To remove it, turn off **Start at login**, exit InputHop, delete this file and `~/.local/share/applications/io.github.foxlightning.inputhop.desktop`.
- **InputHop does not start, and the terminal says that a library is missing?** Install what it needs from the system: `sudo apt install fuse3 libei1 libqt6network6 libqt6widgets6`. With KDE Plasma it is usually there.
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
- Your firewall may block the connection. The computer with the mouse needs TCP port 45871 open. For files and text between two clients, one of these two needs it too.
- The shared clipboard needs KDE Plasma 6.4 or newer. Programs in a Snap or Flatpak, like Firefox on Ubuntu, usually do not see the pasted files: paste into a folder first.

</details>

<details>
<summary><b>Limits</b></summary>

- A Mac can only be the second computer. It cannot control another one.
- All computers use the same code, so connect only those that you trust equally. See [Security.md](docs/Security.md).
- No sound sharing, and the clipboard takes only text and files.
- On Windows, files from another computer can be pasted in Explorer and in programs that take files which are not on the disk, like Outlook. Others, like Chrome, do not see them: paste into a folder first.
- `Ctrl+Alt+Del`, `Win+L`, the UAC prompt and the lock screen do not work on a second Windows PC.
- The cursor does not cross while a button is held, near a screen corner, or while a game holds it. Linux is different, see above.
- Windows that run as administrator need InputHop as administrator on both PCs.
- The installer is not signed by a company that Windows knows, so SmartScreen or an antivirus may warn about it.

Keyboard layout, Caps Lock and Num Lock follow the second computer. If the first one runs Linux, they change there too.

How the connection is protected: [docs/Security.md](docs/Security.md). Settings and the code are stored unencrypted: on Windows in `%LOCALAPPDATA%\InputHop\settings.ini`, on a Mac in the app's preferences (`io.github.foxlightning.inputhop`), on Linux in `~/.config/InputHop/settings.ini`.

Files from other computers are also kept unencrypted, until the next copy or until nobody has read them for 10 minutes: on Windows in `%LOCALAPPDATA%\InputHop\Clipboard`, on a Mac in `~/Library/Caches/io.github.foxlightning.inputhop/Clipboard`, on Linux in `~/.cache/InputHop/Clipboard`. On a Mac large ones stay longer, because Finder may still be copying them: 17 minutes for 5 GB. What came too late for Finder stays there until you paste it or press **Close** in the small window, also after **Clean**. What is left there is deleted at the next start. Uninstalling InputHop does not delete it: press **Clean** in **Settings** first. If Windows has too little room on that drive, the files go straight to where you paste them, and nothing is kept. A Mac and Linux cannot do that: there files of more than 64 MB are not inserted then.

</details>

<details>
<summary><b>How the code is organized</b></summary>

C++20 with a shared core. The window is plain Win32 on Windows, AppKit on a Mac and Qt 6 on Linux. The only third-party library inside the app is [Monocypher](https://monocypher.org), for encryption. On Linux it also uses Qt, libei, libfuse and libwayland from the system. The tests use GoogleTest.

- `src/core`: everything that does not depend on the system. It includes no system headers.
  - `HostInput`: decides when the cursor leaves the first PC, and sends the input.
  - `GuestInput`: replays it on the second computer.
  - `Session`: how every connection over TCP 45871 begins. `Link`: the one for the mouse and keyboard. `Crypto`: the keys and the encryption.
  - `Bridge`: starts the host or the client. The client connects and reconnects.
  - `HostServer`, `ClientList`: the host's connections to all clients, and who stands where.
  - `SharedClipboard`: tells what was copied here, and fetches what was copied elsewhere. `CopyRouter`: knows on the host who has the last copy. `Transfer`, `FileList`: the way of the files.
  - `Updater`: looks for new versions and brings this computer and the clients there. `Release`: reads the signed file of a channel.
  - `Settings`, `Texts`: what the windows of all systems share.
  - `Desktop`, `Capture`, `Clipboard`, `SettingsStore`, `Net`, `System`: what the core needs from the system.
- `src/win`: the same for Windows. `WindowsCapture` sets the hooks, `HookedInput` decides who gets each event. `WindowsKeys`: Windows keys to USB HID codes and back. `WindowsClipboard`, `WindowsPromise`: the clipboard, and the files for Explorer. `WindowsUpdates`: downloads and starts the installer. `main.cpp`: window and tray.
- `src/mac`: the same for a Mac, but only as the second computer. `MacClipboard`, `MacGuard`, `MacProgress`: the clipboard, how Finder waits for files, and the window that shows a transfer. `MacUpdates`: replaces the app. `src/posix`: what the Mac shares with Linux.
- `src/linux`: the same for Linux. `LinuxDesktop` replays the input, `LinuxCapture` catches it, `PortalSession` asks the desktop for permission. `LinuxClipboard`: the clipboard of Wayland, `CopiedData`: what another program has put into it, `FileMount`: the small file system with the files of another computer. `ClientTable`: the list in the window, `ComputerRow`: one row of it. `Installation`: copies InputHop into the folder of the user, `LinuxUpdates`: replaces it there. `main.cpp`: window and tray.
- `win/InputHop.wxs`: the installer for Windows. `tools/channel.cpp`: signs the files of the channels.
- `tests/`: everything that works without a real mouse and keyboard.
- [docs/Roadmap.md](docs/Roadmap.md): what is done and what comes next. Start here to continue the work.
- `docs/ADR/`: why things are the way they are. [001: protocol version](docs/ADR/001_ProtocolVersion.md), [002: one core for every system](docs/ADR/002_SharedCore.md), [003: protocol 3](docs/ADR/003_Protocol3.md), [004: Linux](docs/ADR/004_Linux.md), [005: several clients](docs/ADR/005_SeveralClients.md), [006: builds on a Mac](docs/ADR/006_BuildsOnAMac.md), [007: installers and updates](docs/ADR/007_Updates.md), [008: shared clipboard](docs/ADR/008_Clipboard.md).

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
| `msvc` | a second compiler finds other mistakes |
| `clang` | the same compiler as the released exe |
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
brew install cmake ninja llvm lld xwin msitools colima docker
```

`llvm`, `lld`, `xwin` and `msitools` are only for Windows, `colima` and `docker` are only for Linux. On Apple silicon, Linux also needs Rosetta: `softwareupdate --install-rosetta`.

Windows also needs the C++ library and the Windows SDK of Microsoft. Download them once. `xwin` asks you to accept the licence of Microsoft:

```sh
xwin --cache-dir "$HOME/.xwin-cache" splat --output "$HOME/.xwin"
```

Afterwards you can delete `~/.xwin-cache`. If the libraries are in another folder, set `XWIN_ROOT` to it. LLVM must be 23 or newer. If it is not the one from Homebrew, set `LLVM_ROOT` to its folder.

| Command | What it does |
|---|---|
| `./build.sh run` | builds InputHop Dev and starts it, `Ctrl+C` stops it |
| `./build.sh test` | runs the tests on the Mac and looks for memory errors |
| `./build.sh mac` | makes `dist/InputHop-mac.dmg`, for Apple silicon and Intel |
| `./build.sh windows` | makes `dist/InputHop.msi` |
| `./build.sh linux` | makes `dist/InputHop-linux`, for Ubuntu 26.04 and newer |
| `./build.sh all` | makes all three |
| `./build.sh keys`, `publish`, `promote` | only for the owner of the project: how a new version gets to everybody, see [ADR 007](docs/ADR/007_Updates.md#how-to-publish) |

<details>
<summary><b>Good to know</b></summary>

- InputHop Dev is another app for macOS: it has its own settings and does not touch the installed InputHop.
- `./build.sh run` uses the Accessibility permission of your terminal, so you allow it once and not after every build. Everything you start in that terminal can then control the Mac too. If you do not want that, start `build/mac-debug/InputHop.app` from Finder and allow it again after each build.
- The tests run on the Mac and on Linux. For Windows, copy `build/windows/tests/InputHopTests.exe` to a Windows PC and run it there.
- Linux is built in a small virtual machine. The first time takes a few minutes. The script starts the machine and stops it at the end. To keep it running after the first build, run `colima start inputhop --activate=false`. To remove it, run `colima delete inputhop --data`.
- The Linux build works only if the repository is inside your home folder: the machine does not see other folders.
- To install it on Linux: `./InputHop-linux --install`.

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

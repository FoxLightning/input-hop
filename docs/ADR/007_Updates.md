# 007. Installers and updates

- Status: accepted
- Date: 2027-01-01
- Version: InputHop 4.1.0

## Context

All computers need the same protocol, so a new version has to reach every one of them. Until now somebody had to copy a file to each computer by hand, and on a Mac allow Accessibility again. There are often two or more clients, and some have no mouse of their own.

## Decision

1. **Installers.** Windows gets an MSI for one user, without administrator rights. The Mac gets a DMG with the app. A PKG would ask for a password at every update. On Linux the download is the program itself, and `InputHop-linux --install` copies it into the folder of the user. Up to 5.0.0 it was a `.deb`.
2. **The builds are in GitHub Releases** of `FoxLightning/input-hop`. They are made on the owner's Mac with `build.sh`, see [006](006_BuildsOnAMac.md).
3. **A version is only X.Y.Z.** X is the protocol, see [001](001_ProtocolVersion.md).
4. **Two channels, test and release.** Each is one small file, `test.json` and `release.json`, in the branch `updates`. It names one version. The channel only decides which file the app reads. The app offers what is there whenever it is not its own version, also an older one: this is how a bad version is taken back.
5. **The app looks at the start and every hour.** This can be turned off. Nothing is installed without a click.
6. **Every computer has its own channel.** In 4.1.0 and 4.1.1 the channel of the host applied to all clients. **Update clients** on the host gives all that are connected the version from the channel of the host, also if theirs is another one. They keep their channel, and so they may offer another version afterwards.
7. **Linux updates itself like the others.** Up to 5.0.0 it was only told that there is another version, because a `.deb` needs the administrator password. In the folder of the user nothing needs it. A copy that is not the installed one shows **Download...** on every system: it opens the address of the package itself, so the browser downloads it at once.
8. **The title says Test** while the version is newer than the one in `release.json`. The host shows the same next to the version of a client. The same file goes from one channel into the other, so the app itself cannot know it. In the test channel the app therefore reads both files. A released version that was taken back says Test too. Without the check for updates nothing is marked.
9. **Another X: first the clients, then the host.** The old host can still tell them to update. Afterwards they wait for the new host. The window says so, and the host asks before it goes on.

## How it works

The file of a channel, two lines:

```
{"signature":"<128 hex digits>",
"channel":"test","issue":1798800000,"version":"4.1.0","InputHop.msi":"<hash>","InputHop-mac.dmg":"<hash>","InputHop-linux":"<hash>"}
```

- The signature is EdDSA from Monocypher, over everything after the first line. The hashes are BLAKE2b with 32 bytes. Both were in the app already, so there is no new library.
- `issue` is the time of publishing, and always larger than the one before. The app ignores a file with a smaller one.
- The app reads the channel again after a click. It installs only the version that was clicked.

Two messages of protocol 4 are new. 4.0.0 ignores both, and the host shows it as **Update by hand**.

| Message | From | Content |
|---|---|---|
| `Version` | client | its version, and whether it is ready, working, has failed or is updated by hand |
| `Channel` | host | the version to install now, and the channel that has it: test or release |

4.1.0 and 4.1.1 also send `Channel` without a version, after every connect, to choose the channel of the client. Later versions ignore that. A client with 4.1.0 or 4.1.1 still takes over the channel that comes with a version.

`Version` does not say which version has failed. So the host remembers what it has asked each client for, and shows **Update failed** only while it still offers that version.

**Windows.** The app downloads the MSI, starts a hidden `cmd.exe` and ends. That one waits for `msiexec` and starts InputHop again, also if the installation has failed. Bringing the old version back then is the job of the MSI. Only an installed InputHop updates itself: for an exe in another folder there is **Download...**.

**Mac.** The app is signed with the hardened runtime of macOS, so that another program cannot run its code inside InputHop and use its permission. For an update the app unpacks the DMG next to itself, checks that the new app is signed with the same certificate, and lets the two change places. Then it ends its connection and starts the new one. If that does not reach the host within half a minute, the old one takes its place back. Without this nobody could help: a client may have no mouse.

**Linux.** InputHop is one file, `~/.local/bin/InputHop`, and uses Qt and libei from the system. For an update the app writes the new one next to itself and starts it with `--install`. The new one puts itself in the place of the old one, and its name and icon into the application menu. So it has to run on this system before the old one is gone: if a library is missing, nothing changes, and the window says that the update did not work. Then the app ends its connection, gives its name on D-Bus back and starts the new one with the same window and connection. Whether the new one reaches the host is not checked. A release up to 5.0.0 has no `InputHop-linux`, so the app opens its page instead.

## The two keys

Both are in the login keychain of the owner's Mac. `./build.sh keys` makes them once.

| Key | What for | If it is lost |
|---|---|---|
| Certificate `InputHop`, made by ourselves | macOS knows a new version of the app by it and keeps the Accessibility permission | every Mac needs the new version and the permission by hand |
| `InputHop updates` | signs the files of the channels | every computer needs the new version by hand |

**Keep a copy of both outside this Mac.** In Keychain Access, export the certificate with its key as a `.p12` file, and copy the password of `InputHop updates`. Whoever has both can put any program on all computers with InputHop.

When `build.sh` reads `InputHop updates`, macOS asks for the password of the keychain. Press **Allow**, not **Always Allow**: otherwise every program of this user can sign an update.

## How to publish

1. Raise the version in `src/core/Version.h` and `res/app.manifest`, commit and push to `main`.
2. `./build.sh publish` builds all three, runs the tests, asks, makes a release on GitHub and puts it into the test channel.
3. Try it on computers that get test versions.
4. `./build.sh promote 4.1.0` puts the same files into the release channel. Nothing is built again.

To take a version back, promote the one before: if 4.1.1 is bad, `./build.sh promote 4.1.0` or, for the test channel, `./build.sh promote 4.1.0 test`. Do not go back to a smaller X: clients that already have the larger one do not connect to the host any more, and have to be updated at their own mouse.

If `publish` stops before the channel has the new version, look at GitHub. Is the release there, and not a draft? Then `./build.sh promote X.Y.Z test` does the rest. Delete a draft and run `publish` again.

## What may never change

Installed versions look for these. Whoever changes one cuts them off from updates.

- The public key in `src/core/Release.cpp` and the certificate `InputHop`.
- On Linux: the argument `--install` and the path `~/.local/bin/InputHop`. The old version starts the new one with the first and looks for it at the second.
- The name of the repository, the branch `updates`, the names of its files and of the packages, and the format of these files.
- In `win/InputHop.wxs`: `UpgradeCode`, the Guid of the component and the folder.
- The identifier of the Mac app, `io.github.foxlightning.inputhop`.
- The numbers and the meaning of the messages `Version` and `Channel`, as long as the protocol stays.
- The names in the store: `updates`, `channel`, `issueTest`, `issueRelease`, `updating`, `released`.

## Why not something else

- **Updating by itself**, after some minutes without input, was planned first. The owner wants to decide when, and one button on the host is enough for the clients that nobody sits at.
- **Sparkle and WinSparkle** are larger than InputHop itself, and the clients would still need a way to hear from the host.
- **A package on Linux that a helper installs as the administrator** without asking for the password. Whoever has the key of the channels would be the administrator of every Linux with InputHop. An AppImage would bring its own Qt and be many times larger.
- **The GitHub API** allows 60 questions an hour for one address, and does not sign anything.
- **The host sends the package to the clients.** It would save downloads, but the host would need the packages of all systems. Every computer that can connect usually has the internet too.
- **A certificate from Apple or for Windows** costs money every year. Without it there is a warning at the first installation, but not at updates.

## Consequences

- Whoever knows the pairing code can make a client install the test or the released version, but nothing else. See [Security.md](../Security.md#updates).
- On Linux nobody installs the libraries that InputHop needs. On KDE Plasma they are there anyway.
- A client without the internet cannot be updated. The host shows **Update failed**.
- GitHub keeps old files for about five minutes, so a new version may not be there at once.

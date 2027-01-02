# 006. Builds for all systems on a Mac

- Status: accepted
- Date: 2027-01-01

## Context

The owner works on a Mac, but InputHop also runs on Windows and Linux. A change in the shared core had to be built on three computers before anyone knew that it compiles. The Mac app had its own script next to CMake, which built everything again each time, and after each build macOS forgot the Accessibility permission.

## Decision

1. **One script, `build.sh`, builds all three systems on the Mac.** The owner chose this over GitHub Actions: nothing has to be pushed to get a build.
2. **CMake builds the app on every system.** The separate `mac/build.sh` is gone.
3. **Windows: clang-cl** with the C++ library and the Windows SDK of Microsoft, which `xwin` downloads. `wixl` from msitools makes the MSI. Up to 4.1.0 the compiler was mingw-w64, see [below](#why-not-mingw-w64-any-more). The release can still be made with Visual Studio, the presets for it have not changed.
4. **Linux: Ubuntu 26.04 in Docker, with Colima.** The result is the program for x86-64, up to 5.0.0 a `.deb` package. The machine is a Colima profile of its own, `inputhop`, so other work with Docker is not touched.
5. **A debug build is another app, InputHop Dev.** It has its own identifier, so it does not touch the settings and the permission of the installed InputHop.
6. **No signing certificate yet.** The owner wants it together with updates from inside the app. Both came with 4.1.0, see [007](007_Updates.md).

## Why Ubuntu 26.04

- Ubuntu 24.04 has no Plasma 6. Its Qt packages also have other names, and newer systems refuse a package that was built there.
- Debian 13 has libei 1.3.901. It crashes when the desktop closes the connection while InputHop is connecting. A test found this, and a program without any InputHop code crashes in the same way. libei 1.5 in Ubuntu 26.04 does not.

## Why not mingw-w64 any more

mingw-w64 was the first choice because it needs no Windows SDK and no licence to accept. But Microsoft Defender blocks `InputHop.msi` 4.1.0 as `Trojan:Win32/Wacatac.B!ml`, because of the `InputHop.exe` in it. This is a false alarm: `!ml` means that a model guessed it from how the file looks. Defender lets the same code pass when clang-cl has built it. So 4.1.1 changes the compiler and not the code.

## Consequences

- **Whoever builds for Windows has to accept the licence of Microsoft** for the C++ library and the Windows SDK. `xwin` shows it and asks. The files stay in `~/.xwin`, outside the repository.
- Defender can change its mind about any new version. Try the MSI on a real Windows with Defender before it goes into the release channel.
- clang-cl must be 23 or newer, the same as on Windows. `cmake/ClangCl.cmake` looks for it in the folder of Homebrew, because Homebrew does not put it into the PATH.
- The Windows tests do not run on the Mac. Wine in Docker starts them, but five fail because of Wine itself, so they are not part of the script.
- The Ubuntu image is fixed by its number in `linux/Dockerfile`, because Docker without Buildx may take the image for the wrong processor.

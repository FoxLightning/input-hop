#!/bin/sh
# Builds InputHop on a Mac: for the Mac itself, for Windows and for Linux.
set -eu
cd "$(dirname "$0")"

usage()
{
    cat <<END
Usage: ./build.sh run | test | mac | windows | linux | all

  run      build InputHop Dev and start it here, Ctrl+C stops it
  test     run the tests on this Mac and look for memory errors
  mac      make dist/InputHop-mac.zip
  windows  make dist/InputHop.exe
  linux    make dist/InputHop-linux.deb
  all      make all three
END
}

need() # the command and its Homebrew package
{
    command -v "$1" > /dev/null && return
    echo "$1 is missing. Run: brew install $2" >&2
    exit 1
}

build() # the preset and, if not everything is needed, the target
{
    need cmake cmake
    need ninja ninja
    cmake --preset "$1"
    cmake --build --preset "$1" ${2:+--target "$2"}
}

run()
{
    build mac-debug InputHop
    # Editors with clangd look for it here.
    ln -sf mac-debug/compile_commands.json build/compile_commands.json
    # Not with "open": started from here, it uses the Accessibility permission of the terminal, and that one
    # stays after a rebuild.
    exec build/mac-debug/InputHop.app/Contents/MacOS/InputHop
}

tests()
{
    build mac-asan
    ctest --preset mac-asan
}

# What is in dist is always from the last run: an old file must not look like a new one after an error.
mac()
{
    rm -f dist/InputHop-mac.zip
    build mac-release
    ctest --preset mac-release
    # Without the extra attributes of macOS: unzip makes files of them, and they break the signature.
    ditto -c -k --norsrc --noextattr --keepParent build/mac-release/InputHop.app dist/InputHop-mac.zip
}

windows()
{
    rm -f dist/InputHop.exe
    need x86_64-w64-mingw32-g++ mingw-w64
    build windows
    cp build/windows/InputHop.exe dist/
}

linux()
{
    rm -f dist/InputHop-linux.deb
    need docker docker
    need colima colima
    if [ "$(uname -m)" = arm64 ] && ! pgrep -q oahd; then
        echo "Rosetta is missing. Run: softwareupdate --install-rosetta" >&2
        exit 1
    fi
    # A machine of its own, so that other work with Colima or Docker is not touched.
    export DOCKER_CONTEXT=colima-inputhop
    if ! docker info > /dev/null 2>&1; then
        # Stopped again at the end, because it takes memory.
        trap 'colima stop inputhop' EXIT
        colima start inputhop --activate=false --vz-rosetta --cpu "$(sysctl -n hw.ncpu)" --memory 4 --disk 20
    fi
    docker build --platform linux/amd64 -t inputhop-linux linux
    # With a terminal Ctrl+C stops the compiler at once, not only after everything is compiled.
    terminal=
    if [ -t 0 ] && [ -t 1 ]; then terminal=-it; fi
    docker run --rm $terminal --platform linux/amd64 -v "$PWD:$PWD" -w "$PWD" inputhop-linux sh -c '
        cmake --preset linux && cmake --build --preset linux && ctest --preset linux &&
        cpack --config build/linux/CPackConfig.cmake -B build/linux'
    cp build/linux/InputHop-linux.deb dist/
}

mkdir -p dist
case "${1:-}" in
    run) run ;;
    test) tests ;;
    mac) mac ;;
    windows) windows ;;
    linux) linux ;;
    all) rm -f dist/InputHop*; mac; windows; linux ;;
    *) usage; exit 1 ;;
esac

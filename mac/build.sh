#!/bin/sh
# Builds mac/build/InputHop.app. Needs only the Xcode Command Line Tools.
set -eu
cd "$(dirname "$0")/.."
out=mac/build
app=$out/InputHop.app
flags="-O2 -mmacosx-version-min=13.0 -Wall -Wextra"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS"
clang $flags -c third_party/monocypher/monocypher.c -o $out/monocypher.o
clang++ $flags -std=c++20 -fobjc-arc -Wno-unused-command-line-argument \
    -Isrc/core -Isrc/mac -isystem third_party/monocypher \
    src/core/*.cpp src/posix/*.cpp src/mac/*.cpp src/mac/*.mm $out/monocypher.o \
    -framework AppKit -framework ApplicationServices -framework Carbon -framework IOKit -framework ServiceManagement \
    -o "$app/Contents/MacOS/InputHop"
cp mac/Info.plist "$app/Contents/"
codesign --force --sign - "$app"
echo "Built $PWD/$app"

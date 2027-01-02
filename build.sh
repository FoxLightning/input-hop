#!/bin/sh
# Builds InputHop on a Mac: for the Mac itself, for Windows and for Linux.
set -eu
cd "$(dirname "$0")"

certificate="InputHop"
channel_key="InputHop updates"
repository=FoxLightning/input-hop

usage()
{
    cat <<END
Usage: ./build.sh run | test | mac | windows | linux | all | keys | publish | promote X.Y.Z [test]

  run      build InputHop Dev and start it here, Ctrl+C stops it
  test     run the tests on this Mac and look for memory errors
  mac      make dist/InputHop-mac.dmg
  windows  make dist/InputHop.msi
  linux    make dist/InputHop-linux
  all      make all three
  keys     once: make the certificate for the Mac app and the key for the update channels
  publish  make all three and put them on GitHub, in the test channel
  promote  put a published version into the release channel, or back into the test channel. Builds nothing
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

version()
{
    sed -n 's/^#define INPUTHOP_VERSION "\(.*\)"$/\1/p' src/core/Version.h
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
    rm -f dist/InputHop-mac.dmg
    build mac-release
    ctest --preset mac-release
    image=build/mac-release/image
    rm -rf "$image"
    mkdir "$image"
    # Without the extra attributes of macOS: they break the signature.
    ditto --norsrc --noextattr build/mac-release/InputHop.app "$image/InputHop.app"
    # Always the same certificate: this is how macOS knows a new version and keeps the Accessibility permission.
    if has_certificate; then
        # With the hardened runtime: otherwise another program could run its code inside InputHop and use this permission.
        codesign --force --options runtime --sign "$certificate" "$image/InputHop.app"
    else
        echo "No certificate \"$certificate\": macOS will forget the Accessibility permission with every new version." >&2
    fi
    # Here the user drops InputHop.
    ln -s /Applications "$image/Applications"
    hdiutil create -quiet -volname InputHop -srcfolder "$image" -fs HFS+ -format ULMO dist/InputHop-mac.dmg
}

windows()
{
    rm -f dist/InputHop.msi
    # clang-cl is not in the PATH: cmake/ClangCl.cmake looks for it.
    need lld-link lld
    need xwin xwin
    need wixl msitools
    build windows
    wixl -a x64 -D Version="$(version)" -D Exe=build/windows/InputHop.exe -o dist/InputHop.msi win/InputHop.wxs
}

linux()
{
    rm -f dist/InputHop-linux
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
    # The tests of FileMount mount a folder with FUSE. Without these rights they would be skipped.
    fuse="--device /dev/fuse --cap-add SYS_ADMIN --security-opt apparmor=unconfined"
    docker run --rm $terminal $fuse --platform linux/amd64 -v "$PWD:$PWD" -w "$PWD" inputhop-linux sh -c '
        cmake --preset linux && cmake --build --preset linux && ctest --preset linux &&
        strip -o build/linux/InputHop-linux build/linux/InputHop'
    cp build/linux/InputHop-linux dist/
}

fail()
{
    echo "$1" >&2
    exit 1
}

ask()
{
    printf '%s [y/N] ' "$1"
    read -r answer
    [ "$answer" = y ] || fail "Nothing was changed on GitHub."
}

has_certificate()
{
    security find-identity -p codesigning | grep -q "\"$certificate\""
}

# Both stay in the login keychain of the owner. Keep a copy of both somewhere else: without them nobody gets an update any more.
keys()
{
    if has_certificate; then
        echo "The certificate \"$certificate\" is there already."
    else
        folder=$(mktemp -d)
        trap 'rm -rf "$folder"' EXIT
        cat > "$folder/certificate.cnf" <<END
[req]
distinguished_name = name
x509_extensions = use
prompt = no
[name]
CN = $certificate
[use]
basicConstraints = critical,CA:false
keyUsage = critical,digitalSignature
extendedKeyUsage = critical,codeSigning
END
        # It is in this folder only for a moment.
        password=$(openssl rand -hex 16)
        (
            umask 077
            /usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -days 7300 -config "$folder/certificate.cnf" \
                -keyout "$folder/key.pem" -out "$folder/certificate.pem" 2> /dev/null
            /usr/bin/openssl pkcs12 -export -inkey "$folder/key.pem" -in "$folder/certificate.pem" -out "$folder/both.p12" \
                -passout "pass:$password"
        )
        security import "$folder/both.p12" -P "$password" -T /usr/bin/codesign
        rm -rf "$folder"
    fi
    if security find-generic-password -s "$channel_key" > /dev/null 2>&1; then
        echo "The key \"$channel_key\" is there already."
    else
        build mac-release channel > /dev/null
        secret=$(openssl rand -hex 32)
        # Through the input, because other programs can see the arguments. -T "": macOS asks every time somebody reads it.
        printf 'add-generic-password -a "%s" -s "%s" -T "" -w %s\n' "$(id -un)" "$channel_key" "$secret" | security -i
        echo "The public key for PublicKey in src/core/Release.cpp:"
        printf '%s\n' "$secret" | build/mac-release/channel key
    fi
}

# The arguments of tools/channel.cpp. macOS asks for the password of the keychain. Press Allow, never Always Allow: otherwise every
# program of this user could sign an update.
channel()
{
    build mac-release channel > /dev/null
    security find-generic-password -s "$channel_key" -w | build/mac-release/channel "$@"
}

prepare() # the channel and a published version: makes the new file of the channel
{
    folder=build/mac-release/channels
    mkdir -p "$folder"
    # Without a login, as the apps do it: a release that is only a draft is not there for them.
    curl -fsSL --retry 3 --retry-all-errors -o "$folder/build.json" \
        "https://github.com/$repository/releases/download/v$2/build.json" || fail "Version $2 is not public on GitHub."
    gh api "repos/$repository/contents/$1.json?ref=updates" --jq '.sha, .content' > "$folder/old" \
        || fail "The branch updates has no $1.json. Was anything published already?"
    old=$(head -n 1 "$folder/old")
    tail -n +2 "$folder/old" | base64 -d > "$folder/old.json"
    channel "$1" "$2" "$folder/build.json" "$folder/old.json" > "$folder/$1.json"
}

put() # the channel and the version, after prepare
{
    # With the number of the old file: GitHub refuses if somebody else has changed it in the meantime.
    gh api -X PUT "repos/$repository/contents/$1.json" --silent -f branch=updates -f message="$1: $2" -f sha="$old" \
        -f content="$(base64 -i "$folder/$1.json")"
    echo "The $1 channel has $2 now. Everybody sees it within an hour, or after a start."
}

# The files of the channels are alone in their own branch. Nothing here is checked out for this.
make_branch()
{
    code=0
    git ls-remote --exit-code origin refs/heads/updates > /dev/null || code=$?
    [ $code != 0 ] || return 0
    [ $code = 2 ] || fail "GitHub does not answer."
    blob=$(echo '{}' | git hash-object -w --stdin)
    tree=$(printf '100644 blob %s\trelease.json\n100644 blob %s\ttest.json\n' "$blob" "$blob" | git mktree)
    git push -q origin "$(git commit-tree "$tree" -m 'The update channels'):refs/heads/updates"
}

check_checkout() # what is built is what is on GitHub
{
    [ -z "$(git status --porcelain)" ] || fail "Commit everything first."
    [ "$(git rev-parse HEAD)" = "$commit" ] || fail "This is not the main branch on GitHub. Push it first."
}

publish()
{
    need gh gh
    number=$(version)
    git fetch -q origin main
    commit=$(git rev-parse FETCH_HEAD)
    check_checkout
    grep -q "name=\"InputHop\" version=\"$number.0\"" res/app.manifest || fail "res/app.manifest has another version."
    ! gh release view "v$number" -R "$repository" > /dev/null 2>&1 \
        || fail "GitHub has $number already. Take a new number. If it is only a draft that was not finished, delete it there first."
    has_certificate || fail "The certificate \"$certificate\" is missing. Run: ./build.sh keys"
    rm -f dist/InputHop* dist/build.json
    mac
    windows
    linux
    # Somebody may have changed a file while the three were built.
    check_checkout
    channel build "$number" dist/InputHop.msi dist/InputHop-mac.dmg dist/InputHop-linux > dist/build.json
    set -- dist/InputHop.msi dist/InputHop-mac.dmg dist/InputHop-linux dist/build.json
    ls -l "$@"
    ask "Publish $number and put it into the test channel?"
    make_branch
    gh release create "v$number" -R "$repository" --target "$commit" --prerelease --title "InputHop $number" --generate-notes "$@"
    prepare test "$number"
    put test "$number"
}

promote() # the version and, if it is not release, the channel
{
    need gh gh
    to=${2:-release}
    case "$to" in release | test) ;; *) fail "There is no channel $to." ;; esac
    prepare "$to" "$1"
    ask "Put $1 into the $to channel?"
    put "$to" "$1"
    # Where the link in the README leads.
    if [ "$to" = release ]; then gh release edit "v$1" -R "$repository" --prerelease=false --latest; fi
}

mkdir -p dist
case "${1:-}" in
    run) run ;;
    test) tests ;;
    mac) mac ;;
    windows) windows ;;
    linux) linux ;;
    all) rm -f dist/InputHop*; mac; windows; linux ;;
    keys) keys ;;
    publish) publish ;;
    promote) [ $# -ge 2 ] || { usage; exit 1; }; promote "$2" "${3:-}" ;;
    *) usage; exit 1 ;;
esac

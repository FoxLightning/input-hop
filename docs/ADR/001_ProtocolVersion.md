# 001. Protocol version in the greeting

- Status: accepted
- Date: 2026-12-31
- Version: InputHop 2.0.0

## Context

InputHop runs on two computers, and they are updated separately. Version 2.0.0 makes the pairing code longer, 14 characters instead of 8, so it cannot work with 1.0.0.

Until now the apps could not tell "another version" from other failures. The user saw "The codes do not match" or "No connection" and looked for the problem in the wrong place.

The first message of a connection, the greeting, starts with `MBR1`. The `1` was meant as a version, but any difference was treated as "this is not InputHop".

## Decision

The fourth byte of the greeting is the protocol version:

| Bytes | Meaning |
|---|---|
| 0-2 | `MBR`: this is InputHop |
| 3 | protocol version: `1` in InputHop 1.0.0, `2` in 2.0.0 |
| 4-19 | random bytes for this connection |

1. Each side sends its greeting first, then reads the other one.
2. If the versions differ, the connection ends there. The app says: "Different InputHop versions. Install the same one on both computers."
3. Versions must be equal. There is no list of supported versions and no fallback to an older one.
4. The size and layout of the greeting never change, so any two versions can recognize each other.

**When to raise it:** when an older InputHop cannot work with the new one. Examples: another message format, another code length, another way to make keys. Raise it in `src/core/Link.cpp`, `mac/Sources/InputHopCore/Link.swift` and `mac/test/fake-host.mjs` together, and raise the first number of the app version too.

**The app version** is separate. It is in `res/app.rc`, `res/app.manifest` and `mac/Info.plist`. A release that keeps the protocol does not touch the protocol version.

## Why this way

- **Before encryption.** With different code lengths or key rules, nothing encrypted can be read by the other side. An encrypted version number would look like a wrong code.
- **No fallback.** Supporting old versions means keeping the short code alive, and an attacker could ask for it on purpose.
- **Not the app version.** Then 2.0.1 would refuse 2.0.0 for no reason.

## Consequences

- From 2.0.0 on, both sides name the real problem.
- InputHop 1.0.0 cannot be fixed from here. Next to 2.0.0, it shows "No connection" as the second computer, or keeps waiting as the computer with the mouse. The 2.0.0 side shows the right message.
- The version is not secret and not protected. Someone on the network can change it, but that only breaks the connection, which they could do anyway.
- Both computers must be updated together when the protocol changes.

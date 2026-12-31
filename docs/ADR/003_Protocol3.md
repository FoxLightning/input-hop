# 003. Protocol 3: keys and encryption for every system

- Status: accepted
- Date: 2026-12-31
- Version: InputHop 3.0.0

## Context

Protocol 2 sends keys as Windows codes, so a Mac with the mouse would have to pretend to be a Windows keyboard. Its encryption, AES-256-GCM, comes from the system. On a Mac that means Swift only: the public C interface does not have it. The [shared core](002_SharedCore.md) would need a separate version for each system.

## Decision

1. A key is sent as a **USB HID usage**: the page in the high half, the key in the low one. It names the place of the key, so the layout stays that of the computer that receives it. Every system has one table: `WindowsKeys.cpp`, `MacKeys.cpp`.
2. The encryption is [Monocypher](https://monocypher.org) 4.0.3, two files in `third_party/monocypher`, compiled into the app:

| For | Protocol 2 | Protocol 3 |
|---|---|---|
| the pairing code | PBKDF2, 1,000,000 rounds | Argon2id, 64 MB, 3 passes |
| the keys of a connection | HMAC-SHA256 | keyed BLAKE2b |
| the messages | AES-256-GCM | ChaCha20-Poly1305, a new key after every message |

3. Random numbers still come from the system.

## Why this way

- **One implementation instead of three.** A mistake can hide in the differences between them.
- **Argon2id needs memory**, so guessing codes on graphics cards is much more expensive than with PBKDF2.
- **Monocypher** has no dependencies and was [audited by Cure53](https://monocypher.org/quality-assurance/audit) in June 2020, with no serious problems in its code. The audit is older than version 4, so the tests also compare its results with OpenSSL and Python.
- **In the repository, not downloaded.** The app builds without a network, and the code cannot change unnoticed.

## Consequences

- This is the first third-party library in the app. Its [list of known bugs](https://monocypher.org/bugs) has to be watched.
- InputHop 2 and 3 do not connect. They say "Different InputHop versions".
- The Mac app moves from Swift to the shared core in the same version, so there is no second implementation to keep in step.
- A key that is not in the table is not sent.

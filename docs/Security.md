# How InputHop protects the connection

InputHop sends everything you type to another computer, passwords included. This page explains how that is protected, and where the protection ends.

## In short

- Both computers know the same **pairing code**. The code itself is never sent.
- Everything after the first greeting is **encrypted**, and any change to it is noticed.
- There is no account, and your input never goes through a server. The computers talk directly over your local network.
- InputHop asks GitHub once an hour whether there is a [new version](#updates). You can turn this off.
- Whoever knows the code can connect. **Treat it like a password.**

## Step by step

```mermaid
sequenceDiagram
    participant H as PC with the mouse
    participant G as Second computer
    Note over H,G: Both turn the pairing code into the same master key
    G->>H: connects to TCP port 45871
    H->>G: greeting: version + random bytes
    G->>H: greeting: version + random bytes
    Note over H,G: Different versions? Stop here
    Note over H,G: Master key + random bytes = keys for this connection
    H->>G: encrypted Hello
    G->>H: encrypted Hello, then its number and name
    Note over H,G: Cannot decrypt it? The codes differ, stop here
    H->>G: encrypted mouse and keyboard input
```

1. **Code.** The computer with the mouse makes it from the secure random generator of the system: 14 characters out of 32 possible, or 70 bits. Similar-looking characters (`I`, `O`, `0`, `1`) are not used.
2. **Master key.** The code goes through Argon2id with 64 MB of memory and 3 passes. You wait a fraction of a second once. An attacker pays that price, in time and memory, for every guess.
3. **Greeting.** Each side sends its [protocol version](ADR/001_ProtocolVersion.md) and 16 random bytes. This is the only part that is not encrypted.
4. **Connection keys.** Keyed BLAKE2b mixes the master key with the random bytes of both sides. Every connection gets new keys, one for each direction.
5. **Proof.** Each side sends an encrypted Hello. Only someone with the same code can make it. Then the second computer tells its name and a random number, so that the first one knows it again. The number is no proof: whoever knows the code can send any.
6. **Input.** Every message is encrypted with ChaCha20-Poly1305, and the key changes after every message. A changed, repeated, skipped or reordered message ends the connection.

The code is in `src/core/Crypto.cpp` and `src/core/Link.cpp`. The algorithms come from [Monocypher](https://monocypher.org), a small library that Cure53 [audited](https://monocypher.org/quality-assurance/audit) in 2020. Why it was chosen: [ADR 003](ADR/003_Protocol3.md).

## What someone can do

| Who | What they can do |
|---|---|
| Listens on your network | Sees that InputHop is running, its protocol version, and when and how much you type or move the mouse. Not what you type. |
| Records traffic and guesses codes later | Has to try up to 2^70 codes, each with 64 MB of memory. |
| Changes the traffic | Can break the connection. Cannot add a click or a key. |
| Connects without the code | Is refused. Eight such attempts at the same time keep new computers out. Those that are connected already are not disturbed. |
| Knows the code | Can pretend to be either computer: control the second one or receive your typing. Can also read traffic recorded earlier with the same code, and fill the list of known clients. A new code does not empty that list. Can make the second computer install the test or the released version, but nothing that the owner of InputHop has not signed. |

The PC with the mouse also refuses connections from public internet addresses.

## Updates

InputHop reads a small file from GitHub over HTTPS at the start and every hour, or two in the test channel. It names a version and the hashes of its packages. GitHub sees your internet address, as with any page that you open there. InputHop sends nothing else about you.

- **The file is signed** with a key that is not on GitHub. The app knows the public half and ignores every other file. So someone who takes over the GitHub account cannot give an installed InputHop another program.
- **The package has to match the hash** in that file before it is opened.
- **Every file has a number that only grows.** InputHop remembers the last one, so nobody can show it an old file again. A new installation does not know a number yet: until its first check an old signed file would be accepted.
- **On a Mac the new app also needs the same certificate** as the one before. Otherwise it does not replace it.
- **The first download is not protected by this.** Take it only from the project page.
- **Whoever has the two keys** of the owner can put any program on every computer with InputHop, after a click on **Update** there or on the PC with the mouse. They are in the keychain of the owner's Mac.

## What is not protected

- **Several second computers from each other.** All of them know the same code. One that records the network traffic can read what you type on another, and it can pretend to be the PC with the mouse. Connect only computers that you trust equally.
- **The saved code is not encrypted.** On Windows it is in `%LOCALAPPDATA%\InputHop\settings.ini`, on a Mac in the app's preferences, on Linux in `~/.config/InputHop/settings.ini`. Any program running as you can read it. On Linux the same file keeps the token that lets InputHop control this computer without asking again. Delete the line `restoreToken` there, and it will ask.
- **A locked host on Linux.** KDE lets the cursor cross from the lock screen, so whoever sits there can use the second computer. The host itself stays locked. Lock both.
- **An infected computer.** If either computer has malware, InputHop does not help.
- **The past, if the code leaks.** There is no forward secrecy: the code opens old recorded traffic too.
- **The installers are not signed by a company that Windows or macOS knows.** Download them only from the project page.

## What to do

- Press **Generate new code** if someone may have seen the code, then type it on the second computer.
- Do not send the code by chat or email. Type it by hand.
- Keep the network set to **Private** in Windows.
- Install the same InputHop version on all computers, and install updates.

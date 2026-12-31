# How InputHop protects the connection

InputHop sends everything you type to another computer, passwords included. This page explains how that is protected, and where the protection ends.

## In short

- Both computers know the same **pairing code**. The code itself is never sent.
- Everything after the first greeting is **encrypted**, and any change to it is noticed.
- There is no server and no account. The computers talk directly over your local network.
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
    G->>H: encrypted Hello
    Note over H,G: Cannot decrypt it? The codes differ, stop here
    H->>G: encrypted mouse and keyboard input
```

1. **Code.** The PC with the mouse makes it from the Windows secure random generator: 14 characters out of 32 possible, or 70 bits. Similar-looking characters (`I`, `O`, `0`, `1`) are not used.
2. **Master key.** The code goes through PBKDF2-HMAC-SHA256 with 1,000,000 rounds. You wait a fraction of a second once. An attacker pays that price for every guess.
3. **Greeting.** Each side sends its [protocol version](ADR/001_ProtocolVersion.md) and 16 random bytes. This is the only part that is not encrypted.
4. **Connection keys.** HMAC-SHA256 mixes the master key with the random bytes of both sides. Every connection gets new keys, one for each direction.
5. **Proof.** Each side sends an encrypted Hello. Only someone with the same code can make it.
6. **Input.** Every message is encrypted with AES-256-GCM and numbered. A changed, repeated, skipped or reordered message ends the connection.

The code is in `src/Crypto.cpp` and `src/Link.cpp`, and for the Mac in `Crypto.swift` and `Link.swift`. The algorithms come from Windows (CNG) and macOS (CryptoKit, CommonCrypto).

## Own Wi-Fi network

- The password of the `InputHop` network is 10 characters calculated from the master key. A new pairing code means a new Wi-Fi password.
- Before Windows 11 24H2, the network has the hotspot name and password from Windows Settings instead. A new pairing code does not change them.
- Knowing the Wi-Fi password does not reveal the pairing code, except by guessing codes one by one.
- The network is the Mobile hotspot built into Windows. **Anyone who knows its password** can use the internet of the PC with the mouse, and may reach that PC and other devices on its network, like on a home Wi-Fi. Windows Firewall still protects the PC.
- InputHop does not add encryption to this internet traffic. The Wi-Fi and the sites' own HTTPS protect it.

## What someone can do

| Who | What they can do |
|---|---|
| Listens on your network | Sees that InputHop is running, its protocol version, and when and how much you type or move the mouse. Not what you type. |
| Records traffic and guesses codes later | Has to try up to 2^70 codes, each with a million rounds. |
| Changes the traffic | Can break the connection. Cannot add a click or a key. |
| Connects without the code | Is refused. Can get in the way while trying, because connections are handled one at a time. |
| Knows the code | Can pretend to be either computer: control the second one or receive your typing. Can also read traffic recorded earlier with the same code. |

The PC with the mouse also refuses connections from public internet addresses.

## What is not protected

- **The saved code is not encrypted.** On Windows it is in `%LOCALAPPDATA%\InputHop\settings.ini`, on a Mac in the app's preferences. Any program running as you can read it.
- **An infected computer.** If either computer has malware, InputHop does not help.
- **The past, if the code leaks.** There is no forward secrecy: the code opens old recorded traffic too.
- **The exe is not signed.** Download it only from the project page.

## What to do

- Press **New code** if someone may have seen the code, then type it on the second computer.
- Do not send the code by chat or email. Type it by hand.
- Keep the network set to **Private** in Windows.
- Install the same InputHop version on both computers.

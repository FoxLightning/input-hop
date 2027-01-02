# How InputHop protects the connection

InputHop sends everything you type to another computer, and what you copy, passwords included. This page explains how that is protected, and where the protection ends.

## In short

- Both computers know the same **pairing code**. The code itself is never sent.
- Everything after the first greeting is **encrypted**, and any change to it is noticed.
- There is no account, and neither your input nor what you copy goes through a server. The computers talk directly over your local network.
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

The code is in `src/core/Crypto.cpp`, `src/core/Session.cpp` and `src/core/Link.cpp`. The algorithms come from [Monocypher](https://monocypher.org), a small library that Cure53 [audited](https://monocypher.org/quality-assurance/audit) in 2020. Why it was chosen: [ADR 003](ADR/003_Protocol3.md).

## The shared clipboard

What you copy on one computer can be pasted on the others, see [ADR 008](ADR/008_Clipboard.md).

- **The content is sent only when a program on the other computer asks for it.** Normally that is your paste. Before that the other computer knows that there is a text, or how many files there are. Explorer, and file managers on Linux, also ask for the names and sizes of files when they only look at the clipboard.
- **Unless you turn on Send text before it is pasted** on the host. Then every copied text goes to the computer with the cursor at once, passwords included. It is off until somebody turns it on.
- **The data goes straight from one computer to the other**, over a connection of its own. It begins like every connection, with the same greeting, keys and proof, and is encrypted in the same way.
- **Only the computer that the host has named gets it.** For every copy the host makes a random number, the ticket, and tells it only to the computer with the copy and to the one with the cursor. Whoever connects without the ticket gets nothing, also with the code. After a broken connection a transfer can go on for about two minutes, also if the computer with the copy has lost the host. That needs the same ticket.
- **Every computer accepts connections now, not only the host.** The same rules apply to all: the code is needed, and public internet addresses are refused. A client listens on TCP port 45871 from its first connection to the host until you press **Disconnect**. With **Shared clipboard** off it does not listen.
- **Files go only into a folder of InputHop.** A name that leads out of it, like `../x`, ends the transfer. Links and devices are not sent. InputHop does not look for viruses, that is the job of your antivirus. The files have no mark that they come from another computer. So Windows and macOS do not warn before you open a program among them.

## What someone can do

| Who | What they can do |
|---|---|
| Listens on your network | Sees that InputHop is running, its protocol version, when and how much you type or move the mouse, and when and how much you paste. Not what. |
| Records traffic and guesses codes later | Has to try up to 2^70 codes, each with 64 MB of memory. |
| Changes the traffic | Can break the connection. Cannot add a click or a key. |
| Connects without the code | Is refused. Eight such attempts at the same time keep new computers out. On a client about 30 of them keep other transfers out, each for a few seconds. Those that are connected already are not disturbed. |
| Knows the code | Can pretend to be either computer: control the second one or receive your typing. Can also get what you copied last, and can send you something to paste. Can also read traffic recorded earlier with the same code, and fill the list of known clients. A new code does not empty that list. Can make the second computer install the test or the released version, but nothing that the owner of InputHop has not signed. |

All computers also refuse connections from public internet addresses.

## Updates

InputHop reads a small file from GitHub over HTTPS at the start and every hour, or two in the test channel. It names a version and the hashes of its packages. GitHub sees your internet address, as with any page that you open there. InputHop sends nothing else about you.

- **The file is signed** with a key that is not on GitHub. The app knows the public half and ignores every other file. So someone who takes over the GitHub account cannot give an installed InputHop another program.
- **The package has to match the hash** in that file before it is opened.
- **Every file has a number that only grows.** InputHop remembers the last one, so nobody can show it an old file again. A new installation does not know a number yet: until its first check an old signed file would be accepted.
- **On a Mac the new app also needs the same certificate** as the one before. Otherwise it does not replace it.
- **On Linux and Windows InputHop is in a folder of yours**, so it can replace itself without the administrator. Any program running as you could replace it too.
- **The first download is not protected by this.** Take it only from the project page.
- **Whoever has the two keys** of the owner can put any program on every computer with InputHop, after a click on **Update** there or on the PC with the mouse. They are in the keychain of the owner's Mac.

## What is not protected

- **Several second computers from each other.** All of them know the same code. One that records the network traffic can read what you type on another, and it can pretend to be the PC with the mouse. Connect only computers that you trust equally.
- **Copied passwords.** What you copy goes to the computer where you paste it, passwords included. InputHop marks it there, so that `Win+V`, Klipper and Spotlight do not keep it. Other programs may ignore the mark: KDE Connect sends a copied text to a connected phone, also before you paste. On the computer where you copied it, the history works as always. All computers know the same code, so one that records the network traffic can read it too. Do not want that? Turn **Shared clipboard** off in the settings: on the host it is off for all computers, on a client only for that one.
- **Files from other computers are not encrypted on the disk.** They stay in a folder of InputHop until the next copy, but not longer than 10 minutes after they were read last. On a Mac large ones stay longer, because Finder does not tell when it has copied them, and what came too late for Finder stays until you paste it or press **Close** in the small window, also after **Clean**. You can change this time in the settings of each computer, and **Clean** deletes them at once. Where the folder is: [README](../README.md#more).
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

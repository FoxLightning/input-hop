# 008. Shared clipboard

- Status: accepted, nothing is written yet
- Date: 2027-01-01
- Version: InputHop 5.0.0, protocol 5

## Context

`Ctrl+C` on one computer and `Ctrl+V` on another does nothing today: InputHop sends only the mouse and the keyboard. Windows, the Mac and Linux can all copy the same kinds of data, but each keeps them in its own format.

## Decided by the owner

1. **There is one last copy for all computers.** A new copy anywhere takes the place of the one before.
2. **The window shows where it was made, and how far the transfer is in percent**, see [below](#the-window).
3. **It is pasted on the active computer**, the one that has the cursor.
4. **The data goes straight from the computer with the copy to the active one.** No other computer passes it on, the host neither.
5. **The clipboard has its own connection.** Otherwise a movement of the mouse would wait behind a large picture, because TCP delivers in order.
6. **A new protocol version is fine.** So 5.0.0 does not connect to 4.x, see [001](001_ProtocolVersion.md).
7. **Data travels in one common format**, in blocks that are put together at the end. A hash of the whole confirms it.
8. **Files are checked on both sides**, see [below](#files).
9. **Passwords: the risk is accepted.** A copied password goes to the other computer like any other text. This has to be in [Security.md](../Security.md) in the same commit as the feature, see [below](#text-for-securitymd).
10. **InputHop does not look for viruses.** A file can bring one in any other way too, and that is the job of the antivirus.
11. **The computer that gets the data shows the progress with Cancel**: on Windows and KDE in the window of the system, on a Mac in a small window of InputHop, see [below](#what-the-computer-that-gets-the-files-shows).
12. **Nothing is sent before the paste**, neither text nor pictures nor files. Until then the active computer only knows that there is a copy.
13. **A copy is a change of the clipboard, not the keys.** Then a copy from a menu counts too. What InputHop itself has put there does not count. Otherwise two computers would pass it to each other forever.
14. **Two clients try both directions.** If the active one cannot connect to the other, the other connects to it. Then one open firewall of the two is enough. If neither works, the window says so. The data never takes the way through the host instead.
15. **The computer with the copy gives it only to the one that the host has named.**
16. **If the computer with the copy disconnects, its field is empty again.** What was fetched before stays, the rest can no longer be pasted.
17. **A paused client gives nothing and gets nothing.**
18. **Cut files are only copied.** InputHop never deletes the originals.
19. **The hash is BLAKE2b** from Monocypher, which is in the app already. Every message is protected against changes on the way anyway. The hash finds a mistake in putting the blocks together, or a file that changed while it was read.
20. **Short transfers show no progress.** Under half a second the column would only flicker.
21. **If a transfer fails**, the row of the active computer says `Not inserted`, and the window says why.
22. **The order:** plain text up to 1 MB with the new column and the direct connection first, then pictures, formatted text, files. And a setting that turns the clipboard off.

| Data | Common format |
|---|---|
| Plain text, links | UTF-8, lines end with `\n` |
| Formatted text | HTML in UTF-8, and the plain text next to it |
| Pictures | PNG |
| Files and folders | a list of names and sizes, then the content |
| Formats of single programs | not sent, the text or the picture is used |

## The window

A new column between the status and the buttons, in the row of the host too. Here the laptop is getting three files from second-pc:

| Name | Place | Status | Copied | |
|---|---|---|---|---|
| my-pc.local | This PC | Running | | Stop, Settings |
| second-pc | On the right | Connected, 0.4 ms | **Copying 3 files** | Pause, Settings |
| laptop | On the left | Active, 0.4 ms | **Inserting 2/3 files 90%** | Pause, Settings |

| Text | In which row | When |
|---|---|---|
| `Copied 3 files` | the computer with the last copy, only one | nothing is being sent |
| `Copying 3 files` | the same one | it is sending the data |
| `Inserting 2/3 files 90%` | the active computer | it is getting the data |

- So usually at most two rows have something in this column, for more see [below](#twice-and-at-the-same-time). Afterwards the first one says `Copied 3 files` again, and the second one is empty.
- `2/3` is the file that is on its way now. The percent are those of all bytes together, so they never go back.
- Other data: `Copied text`, `Copied picture`, `Copied folder`, and `Inserting picture 90%`, `Inserting folder 90%`.
- The window of a client has no list of the others, so it shows only what belongs in its own row. For the progress there, see [below](#what-the-computer-that-gets-the-files-shows).

The computer that gets the data counts it and tells the host the numbers, a few times a second. The data itself does not go through the host.

### What the computer that gets the files shows

The user looks at the computer that has the cursor, and there the window of InputHop is mostly closed. So the progress has to be there too, not only on the host:

| System | Where | Why |
|---|---|---|
| Windows | the copy window of the system, `IOperationsProgressDialog` | looks like every other copy. Notifications have a progress bar too, but they can be turned off |
| KDE | the notifications, like the progress of Dolphin: `org.kde.JobViewServerV2` over D-Bus | the same |
| Mac | a small window of InputHop | notifications have no progress bar, no other program can open the copy window of Finder, and InputHop has no icon in the Dock |

The window on a Mac:

```
+- InputHop ----------------------------+
| Inserting 2/3 files from second-pc    |
| [##################--]  90%           |
| 1 more is waiting            [Cancel] |
+---------------------------------------+
```

- It does not take the keyboard away from the program in front, and closes by itself.

On every system:

- The progress comes when a transfer takes longer than a second, for every kind of data. Text is nearly always faster.
- **Cancel** ends this transfer and deletes what has come so far. The next one begins.
- It is the same when the host gets the data.

## How a copy gets to the other computer

```mermaid
sequenceDiagram
    participant S as Computer with the copy
    participant H as Host
    participant A as Active computer
    S->>H: new copy: 3 files
    Note over H: clears the field of the others
    Note over H,A: the cursor goes to A
    H->>A: the last copy is on S, at this address
    Note over A: Ctrl+V
    A->>S: connects, asks for it
    S->>A: the data, in blocks
    A->>H: 2 of 3 files, 90%
```

The host only tells who has the copy and what kind it is, and shows the progress. If one of the two is the host itself, the client connects to it, as for the mouse.

**Two clients are new to each other.** Today a client only connects and never accepts a connection, and it does not know the addresses of the others. Now the host tells the address, and every computer has to listen. So the firewall of a client may ask, or block without asking.

## Files

| Check | Sender | Receiver |
|---|---|---|
| symbolic links, devices, sockets: skip and say so | yes | yes |
| total size against the limit | yes | yes |
| free space | | yes |
| `..`, absolute paths, separators inside a name | | yes |
| names that Windows does not allow: `CON`, `a:b`, a dot at the end | | yes |
| two names that differ only in case | | yes |

Only the receiver knows the rules of its own system. And whoever knows the code can send files without the check of the sender. Files go into a new folder of InputHop. What was not finished is deleted.

## Twice, and at the same time

| What happens | What InputHop does |
|---|---|
| The same copy is pasted again on the same computer | Nothing is sent again. What was fetched stays until the next copy. Only files that have changed on the other computer since then are fetched again |
| It is pasted again while the first transfer is still going | No second transfer. Both pastes wait for the same one |
| It is pasted on a third computer | That one fetches it from the computer with the copy, not from the second one |
| The cursor leaves during a transfer | The transfer goes on, and its row keeps the progress |
| Something new is copied during a transfer | The old transfer goes on to its end. `Copied` is already at the new place, and the old row says `Copying` until it is done |
| Several copies, one after another, without a paste | Only the last one can be pasted. InputHop keeps no history |
| Files of several copies are pasted on the same computer | One transfer after another, in the order of the pastes. The row shows the one that is going and how many wait: `Inserting 2/3 files 90%, +1` |
| Text or a picture is pasted while files are on their way | It does not wait for the files |
| Two computers fetch from the same one | Both at the same time. Its row says `Copying` until the last one is done |
| Two files with the same name in one folder | The file manager decides, as always: it asks or adds a number |

## Open questions

- Programs that keep a history of the clipboard, like `Win+V` and Klipper, read every copy at once. That would start the transfer without a paste. Windows has a mark against it, `ExcludeClipboardContentFromMonitorProcessing`, and Klipper has `x-kde-passwordManagerHint`. Then data from another computer is not in these histories. What does a Mac need?
- The program that pastes waits until the data is there. How long do programs wait for a large picture?
- Do Finder and Dolphin wait at the paste until large files are there? To be tried before the step with the files. If not, files need another way to start.
- Does Explorer open its copy window by itself at the paste? Then InputHop must not open a second one.
- Other desktops on Linux may not have `org.kde.JobViewServerV2`. What do they show?
- May a program in the background read the clipboard on KDE with Wayland? To be tried before anything else on Linux.
- `HostServer::Meet` ends the old connection when the same client connects again. The connection for the clipboard has to say what it is, or use another port.

## Text for Security.md

To be added together with the feature. Under "What is not protected":

> **Copied passwords.** What you copy goes to the computer where you paste it, passwords included. It may stay there in the history of the clipboard, for example `Win+V` in Windows or Klipper in KDE. All computers know the same code, so one that records the network traffic can read it too. Do not want that? Turn the shared clipboard off.

In the table, under "Knows the code": can also get what you copied last, and can send you something to paste.

And: every computer accepts connections now, not only the host. The same rules apply to all: the code is needed, and public internet addresses are refused.

# 008. Shared clipboard

- Status: accepted. Text and files are written, see [the state](#state). Pictures and formatted text are not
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
9. **Passwords: the risk is accepted.** A copied password goes to the other computer like any other text. This has to be in [Security.md](../Security.md) in the same commit as the feature.
10. **InputHop does not look for viruses.** A file can bring one in any other way too, and that is the job of the antivirus.
11. **The computer that gets the data shows the progress with Cancel**: on Windows and KDE in the window of the system, on a Mac in a small window of InputHop, see [below](#what-the-computer-that-gets-the-files-shows).
12. **Nothing is sent before the paste**, neither text nor pictures nor files. Since decision 26 there is a setting for text, and it is off. Until then the active computer only knows that there is a copy. Some programs look at the names and sizes of files earlier, see [below](#how-it-is-written).
13. **A copy is a change of the clipboard, not the keys.** Then a copy from a menu counts too. What InputHop itself has put there does not count. Otherwise two computers would pass it to each other forever.
14. **Two clients try both directions.** If the active one cannot connect to the other, the other connects to it. Then one open firewall of the two is enough. If neither works, the window says so. The data never takes the way through the host instead.
15. **The computer with the copy gives it only to the one that the host has named.**
16. **If the computer with the copy disconnects, its field is empty again.** What was fetched before stays, the rest can no longer be pasted.
17. **A paused client gives nothing and gets nothing.**
18. **Cut files are only copied.** InputHop never deletes the originals.
19. **The hash is BLAKE2b** from Monocypher, which is in the app already. Every message is protected against changes on the way anyway. The hash finds a mistake in putting the blocks together, or a file that changed while it was read.
20. **Short transfers show no progress.** Under half a second the column would only flicker.
21. **If a transfer fails**, the row of the active computer says `Not inserted`, and the window says why.
22. **The order:** plain text up to 1 MB with the new column and the direct connection first, then pictures, formatted text, files. And a setting that turns the clipboard off. Later the owner asked for the files first, so pictures and formatted text come last.
23. **Files go straight to Explorer when the drive C: has little room**, see [below](#windows). Decided on 2027-01-02, after a large video had failed for that reason.
24. **A transfer goes on after a broken connection**, see [below](#when-the-connection-breaks). Only the same paste: another paste after a failure begins with the file that was not complete from its start.
25. **A program must not stand still for a text.** Decided on 2027-01-02. It waits two seconds at most. The text still comes, and the next paste has it at once. InputHop says so: on a Mac in its small window, elsewhere with a message next to the clock.
26. **A setting sends text before it is pasted**, and it is off. Decided on 2027-01-02. With it a paste never waits: the text goes to the computer with the cursor as soon as that one hears about the copy. The price: a copied password goes there too, also if nobody pastes it. So only the user can turn it on. It is on the host and holds for all computers, like **Shared clipboard**. Files never go ahead.
27. **Files that have come do not stay for ever.** Decided on 2027-01-02, because they took the last room on C:. They are deleted when nobody has read them for 10 minutes, and some of the disk always stays free, 3 GB at first. Both numbers and a button **Clean** are in the settings of every computer: its disk is its own matter, so the host does not decide it for the others. See [below](#how-long-files-stay).
28. **Up to 256 GB can be pasted at once**, not only 64. Decided on 2027-01-02.
29. **The window shows how fast a paste is**, see [below](#the-window). Decided on 2027-01-02.
30. **The limits for files are in the settings**, see [Limits](#how-it-is-written). Decided on 2027-01-02.
31. **After a broken connection a large file is not read from its start again**, see [below](#when-the-connection-breaks). Decided on 2027-01-02. The price: on a few kinds of disks a change that leaves the time and the size as they were is not always noticed then.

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
| laptop | On the left | Active, 0.4 ms | **Inserting 2/3 files 90%, 112 MB/s** | Pause, Settings |

| Text | In which row | When |
|---|---|---|
| `Copied 3 files` | the computer with the last copy, only one | nothing is being sent |
| `Copying 3 files` | the same one | it is sending the data |
| `Inserting 2/3 files 90%` | the active computer | it is getting the data, for about a second |
| `Inserting 2/3 files 90%, 112 MB/s` | the same one | and how fast |
| `Connection lost, 90%` | the same one | its connection has broken, and it waits for a new one |

- So usually at most two rows have something in this column, for more see [below](#twice-and-at-the-same-time). Afterwards the first one says `Copied 3 files` again, and the second one is empty.
- `2/3` is the file that is on its way now. The percent are those of all bytes together, so they never go back.
- The speed is that of the last five seconds, and there is a new number once a second. If nothing has come for five seconds, there is none. It counts what has come over the network. If Explorer writes more slowly than that to another drive, its own window shows less. 1 MB are 1024 KB, as on Windows.
- `Not inserted` stays until the next copy on any computer, or the next paste there.
- Other data: `Copied text`, `Copied picture`, `Copied folder`, and `Inserting picture 90%`, `Inserting folder 90%`.
- The window of a client has no list of the others, so it shows only what belongs in its own row. For the progress there, see [below](#what-the-computer-that-gets-the-files-shows).

The computer that gets the data counts it and tells the host the numbers, a few times a second. The data itself does not go through the host. The speed has a message of its own: 5.0.0 and the published 5.0.1 ignore it, and would misunderstand another number in the old one.

### What the computer that gets the files shows

The user looks at the computer that has the cursor, and there the window of InputHop is mostly closed. So the progress has to be there too, not only on the host:

| System | Where | Why |
|---|---|---|
| Windows | the copy window of Explorer. It opens it by itself, see [below](#windows) | looks like every other copy |
| KDE | the notifications. Dolphin puts its progress there by itself, see [below](#linux) | the same |
| Mac | a small window of InputHop | notifications have no progress bar, no other program can open the copy window of Finder, and InputHop has no icon in the Dock |

The window on a Mac:

```
+- InputHop ----------------------------+
| Inserting 2/3 files from second-pc    |
| [##############--]  90%, 112 MB/s     |
| 1 more is waiting            [Cancel] |
+---------------------------------------+
```

- It does not take the keyboard away from the program in front, and closes by itself, except for what has come [too late](#mac).

On every system:

- The progress comes when a transfer takes longer than a second. For text only a Mac shows it: on Windows and KDE the program just waits, at most two seconds.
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

**Two clients are new to each other.** Up to 4.x a client only connected and never accepted a connection, and it did not know the addresses of the others. Now the host tells the address, and every computer has to listen. So the firewall of a client may ask, or block without asking.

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
| The same copy is pasted again on the same computer | Nothing is sent again. What was fetched stays for a while, see [below](#how-long-files-stay). Only files that have changed on the other computer since then are fetched again |
| It is pasted again while the first transfer is still going | No second transfer. Both pastes wait for the same one |
| It is pasted on a third computer | That one fetches it from the computer with the copy, not from the second one |
| The cursor leaves during a transfer | The transfer goes on, and its row keeps the progress |
| Something new is copied during a transfer | The old transfer goes on to its end. `Copied` is already at the new place, and the old row says `Copying` until it is done |
| Several copies, one after another, without a paste | Only the last one can be pasted. InputHop keeps no history |
| Files of several copies are pasted on the same computer | One transfer after another, in the order of the pastes. The row shows the one that is going and how many wait: `Inserting 2/3 files 90%, 112 MB/s, +1` |
| Text or a picture is pasted while files are on their way | It does not wait for the files |
| Two computers fetch from the same one | Both at the same time. Its row says `Copying` until the last one is done |
| Two files with the same name in one folder | The file manager decides, as always: it asks or adds a number |

## How it is written

| Part | What it does |
|---|---|
| `Session` | the greeting, the keys and the proof of the code, for every connection. The first message says what the connection is for: the input or the clipboard. So both use the same port, 45871 |
| `CopyRouter` | on the host: who has the last copy, and who may get it. The host is one of the computers, with the number 0 |
| `SharedClipboard` | on every computer: tells the host about a copy, puts the promise of another computer into the clipboard, and gets the data when somebody pastes |
| `Transfer` | one transfer, mostly over one connection: the list, what is wanted of it, the blocks, a hash for every file. `Transfer.h` describes every message |
| `FileList` | goes through the copied files, and checks the list on the other side |
| `Clipboard.h` | what every system has to provide |

**A ticket for every copy.** The host makes a random number of 64 bits for each new copy. It tells it to the computer with the copy, and to the one that has the cursor. Whoever connects has to show it. So "only to the one that the host has named" also holds against somebody who knows the code.

**First the list, then the content.** Some programs look at the names without a paste: Explorer, and file managers on Linux. That brings only the names and sizes. The content begins to come when a program reads it.

**A text ahead** is an ordinary fetch that nobody has asked for. So the window does not show it, and says nothing if it fails: then the paste tries again. The host says it with the offer, so the clients need no setting of their own.

**Both directions.** The active computer tries to connect for one second. Then it asks the host, and the computer with the copy connects to it. What did not work is not tried again until the next connection with the host.

**A copy without the host** is told when it is there again, if that takes less than a minute. Later somebody else may have copied something newer.

**What cannot be sent is a copy too.** If somebody copies a picture, the text of another computer is not the last copy any more, and nothing can be pasted elsewhere. An emptied clipboard does not count: some programs take a password away after a while.

**Limits:** 1 MB of text. For files 256 GB and 100,000 entries at once, and both can be changed: up to 10,000 GB and 500,000 entries. A folder is an entry too, and so is everything in it.

- **They are in the settings of the host and hold for all computers.** Both sides check them, so with a setting on every computer the smaller one would count, and nobody would know where it is. The host tells them to every client when it connects and after every change.
- A change counts from the next paste on. What has begun goes on, also after a broken connection.
- 5.0.0 and the published 5.0.1 do not know that message, and keep 64 GB. So all computers need the same version here too.
- They are only there against a mistake, like a whole disk that was copied. Whether there is room is checked anyway.

**Two copied files with the same name,** from a search for example: the second one becomes `a (2).txt`.

**Pause** ends what this computer gives and gets, as decision 17 says. Its ticket is worth nothing afterwards: the host makes a new one for the others.

**No computer falls asleep while it gives or gets something.** 256 GB need most of an hour, and the user may work on another computer meanwhile. A Mac and Linux stay awake for three more minutes, and Windows begins to count anew: the connection may only have broken. On Linux the desktop is asked through `org.freedesktop.PowerManagement`, which KDE knows.

**A paste at the moment of a new copy** still gets the old one: the computer with it keeps the old ticket for ten seconds.

**What has come is kept for a while,** so the same paste again sends only what has changed. After Cancel it is deleted at once. After a failure the files that were complete stay, and the next paste fetches only the others.

### How long files stay

They go at the next copy, or earlier when nobody has read them for the time in the settings. 0 minutes: only at the next copy. **Clean** does not wait for that time.

- **Never while they are being read.** Windows says when Explorer begins and ends a paste, and for other programs an open stream counts. On Linux an open file counts. So a paused copy keeps its files.
- **Finder does not tell.** So on a Mac large files stay longer: as long as a disk with 5 MB a second needs for them, 17 minutes for 5 GB. **Clean** does not look at that, and may be too early after a paste to a slow disk. What has come [too late](#mac) for Finder stays until somebody has pasted it or does not want it any more, and only then the time begins. After **Put back** it stays until the next copy, because it cannot come again. **Clean** leaves it alone meanwhile. With 0 minutes a Mac does not delete files right at the next copy either: for an hour, or 15 minutes if there are others too, and as long as a slow disk needs besides.
- **Not while they are given on.** After **Put back** they are a copy of this computer, and another one may be getting them.
- **They can still be pasted afterwards,** and then they come once more. But if the computer with the copy has gone, its copy disappears from the clipboard together with them.
- **Too little room:** Windows gives the files straight to Explorer, see [below](#windows). A Mac and Linux need them on the disk, so there the paste fails. Files up to 64 MB come all the same: they make no difference, and otherwise nothing could be pasted on a disk that is nearly full.

### When the connection breaks

The program that pastes only waits. Meanwhile the computer that had made the connection makes another one, every half a second for two minutes:

- **It goes on from the right byte.** The list comes again first. If one of the files has another size or time now, the paste fails: half of a file must never be from another version. So the list has the time as exactly as the other computer knows it, not only in seconds: some programs save several times a second.
- **The hash at the end is that of the whole file,** also of what came before the break. For that the computer with the copy keeps the state of the hash after every GB, 224 bytes each. So it reads at most one GB again: a second or two from an SSD, about ten from a hard disk. The protocol is the same, and only the computer with the copy needs this version.
- **These states are only for a file that nobody has touched.** A program can give a file its old time back. But most disks also keep the time of the last change of any kind, and programs do not put that one back. If it is another one now, the whole file is read again. Then a file with other content is still noticed, and the paste fails.
- **The computer with the copy remembers what it gives**, also after a newer copy or without the host: for a little longer than these two minutes, and for ten after the end. Otherwise a short break of the Wi-Fi, which takes both connections away, would end every transfer.
- **Who comes back shows the ticket.** If that is the computer with the copy, also the number of the first connection. It comes from the greeting of both sides, and tells which of several pastes it is for.
- **Who stops says so, and the other side answers.** That also holds when a file has changed, after Pause, after Cancel, and when InputHop ends. A connection that ends without these words has broken. Without the answer they may have been lost, and are said once more.
- **Cancel works meanwhile,** in the window of the system or of InputHop.
- **What is not noticed:** exFAT and FAT do not keep this other time, and some network drives neither. If a file there gets other content during the break, with the same size and time as before, the paste does not fail. What came before the break is then from the old version, and the rest from the new one.
- **A new name or a tag for the file looks like a change too.** Then reading it again takes a while: with 200 GB some minutes from an SSD and more than 20 from a hard disk. Meanwhile the percent stand still, and no speed is shown. The same with an older version on the computer with the copy.
- After two minutes in which nothing has come the paste fails. Two minutes are enough for a router that starts again, and a program that waits longer looks as if it hangs.
- Text does not go on: a program that asks for it stands still, and it comes within a moment anyway.
- **If another computer is paused meanwhile,** the last copy gets a new ticket. Then a transfer whose connection breaks after that cannot go on, and says that the other computer does not have it any more. Pasting again works.
- The first builds of 5.0.0 know nothing of it. So all computers need the same one.

### Windows

The clipboard gets an OLE data object. Text is `CF_UNICODETEXT`. Files are `FileGroupDescriptorW` and `FileContents`, a list and a stream for each file, which Explorer reads while the files still arrive.

- **Explorer opens its own copy window then, with Cancel.** InputHop must not open a second one.
- **No `CF_HDROP` next to it.** Explorer would take that first and wait for all files without a window. The price: programs that only know paths, like Chrome, cannot paste these files.
- **Every thread may call the object.** Otherwise COM refuses the call while Windows asks for the text for a program like Notepad, and nothing is inserted there. Word and Explorer would still work, so test with Notepad.
- **The history of Windows (`Win+V`) and its cloud leave it out:** three marks are next to the data, `ExcludeClipboardContentFromMonitorProcessing` and two more.
- Windows itself would wait 30 seconds for a text. InputHop answers after two: with the text, or with nothing. Firefox asks several times for one paste, and gets these two seconds only once.
- **A list keeps its numbers while somebody uses it.** Explorer asks for each file by its place in the list. If the folder on the other computer has changed meanwhile, another list would put the content of one file under the name of another. So that paste fails, and InputHop puts a new promise into the clipboard for the next one.
- **While the connection is broken, the window of Explorer does not hear its own Cancel:** it waits for the next bytes. So the menu of InputHop next to the clock has a Cancel too.

**Files normally come to the disk twice.** InputHop writes them to `%LOCALAPPDATA%\InputHop\Clipboard`, and Explorer copies them from there. So a second paste sends nothing again. But a video of 20 GB needs 20 GB on C:, also if it goes to another drive, and 40 GB if it stays on C:.

**With little room they go straight to Explorer.** InputHop compares the free space on C: with twice the size of the files, and counts what other transfers still need. Besides, as much has to stay free as the settings say, 3 GB at first. If that is not there, nothing is written to C:

- Explorer gets the bytes from the network through 17 MB of memory. If it stands still, because of Pause or a question, the other computer waits. Programs that read many files at once get about 80 MB for all together.
- A second paste sends everything again, because nothing was kept.
- If there is no room at the destination, Explorer says so itself.
- The others do not need this. A Mac and Linux get files by their path, so these have to exist.

Not taken: a file that grows at the destination, as a browser does it. Explorer does not tell where the user pastes.

### Mac

The pasteboard gets one promise for each file. The program that pastes waits for it, and InputHop shows its small window.

- **A program stands still while it waits for the promise, and Finder gives up after 60 seconds for each file.** So InputHop decides after 3 seconds how long it will take. More than about 15 seconds: the program gets nothing, the transfer goes on, and then the files lie ready. The window says so, and the user pastes once more. Only Finder does not need this, see [below](#finder-waits-for-the-files-themselves).
- **A newer copy meanwhile does not lose them.** A large paste can take hours, and nobody leaves the clipboard alone for so long. The transfer goes on, the newer copy stays in the clipboard, and then the window has a button **Put back**. The same holds if something is copied after the files have come and before the second paste.
- **Put back is a copy, made on this Mac,** for all computers, although InputHop puts it there itself. The user wants it, and no two computers can pass it to each other. Without this another computer that pastes what was copied on this Mac before would get these files for it.
- **After more than a minute the window stays** until somebody pastes the files or presses a button: nobody may be looking any more. Otherwise it closes after 15 seconds, and then files that are not in the clipboard are lost. If another transfer is going on, the window shows both. If several pastes were late, it shows them one after another.
- **Close** gives the files up. They are deleted, at the latest with the next copy. Until then they need their room on the disk. They are also lost when InputHop ends.
- So that InputHop knows when somebody pastes, the files that are ready are a promise too, only one that is kept at once. A program that reads every change and does not look at the marks below counts as a paste.
- A late text has no **Put back**: it came within seconds, and can be copied once more.
- The mark `com.apple.is-remote-clipboard` keeps Finder from fetching the files when somebody only opens its menu.
- **Finder does not say when it has copied the files out of the folder of InputHop.** So large files stay longer, also after a newer copy, see [above](#how-long-files-stay).
- macOS does not ask twice for a promise that was not kept. After Cancel or a failure InputHop writes it again.
- Spotlight and other programs that keep a history leave out what has the mark `org.nspasteboard.TransientType`.
- At its end a program is asked for everything that it has promised. InputHop takes the promise back before that.
- `NSFilePromiseProvider` is only for dragging. Finder ignores it at a paste.

#### Finder waits for the files themselves

Since 2027-01-02, at the wish of the owner: nobody should have to paste twice. Finder gets the paths after a second, while the files are still on their way. It opens its own copy window and waits there, without standing still and without a limit.

- **How:** Finder reads every file through an `NSFileCoordinator`, and that one first asks whoever presents the file (`NSFilePresenter`). InputHop answers when the file is complete. Apple describes both, but not that Finder does this.
- **Files have their full size from the beginning,** filled with zeros, so that Finder can look for room. They take no room on the disk before their content comes.
- **Every file is presented on its own.** For a folder Finder asks nobody, and copies the zeros in it.
- **Another process answers, the guard.** It is InputHop too, started with `--guard-files`. If the one who answers ends, Finder goes on at once and copies zeros without a word, and that looks like a good file. So the guard only waits for the end of InputHop, also after a crash. Then it deletes what is not complete, and Finder says that an item cannot be found. Only `killall -9 InputHop` ends both at the same moment.
- **Only Finder gets the paths early.** Other programs do not ask, and would read zeros. macOS remembers the answer to a promise and would give it to them too, so there is a new promise as soon as Finder has the paths. InputHop takes the program in front for the one that pastes: macOS does not tell.
- **Only with macOS 26,** where it was tried. With another one everything is as before. The number is `FinderThatWaits` in `MacClipboard.mm`. Before it is changed: paste a file that needs more than a minute, compare it with the original, and end InputHop with `kill -9` during a paste. No file full of zeros may be left.
- **Not with more than 1000 files.** With 10,000 the system service behind it (`filecoordinationd`) was busy for more than 20 seconds.
- **The bar of Finder stands still until a file is complete.** So the window of InputHop shows the progress as before.
- **Cancel in the window of Finder** deletes its copy, but InputHop does not hear of it: the files still come, and can be pasted again. Cancel in the window of InputHop ends both.
- If the other computer cannot read one of the files, Finder ends the copy there with an error. Other programs just do not get that file.

Not taken: placeholders that nobody may read until they are complete. Finder asks for the password of an administrator then.

### Linux

Tried in KDE Plasma 6.6, without a screen. InputHop speaks the protocol `ext-data-control` itself, on its own connection and thread. KDE has it since Plasma 6.4. Without it the window says that this desktop cannot share the clipboard.

- **Not Qt and not KDE's `KSystemClipboard`.** With Qt a program without the focus hears nothing. With `KSystemClipboard` everything stands still while one promise is being kept, Plasma too.
- **Dolphin asks for the list of files long before a paste,** as soon as its window comes to the front. At the paste it asks nobody any more, and it gives up after one second of silence. So the list has paths that exist at once.
- **The paths lead into a small file system of InputHop** (FUSE, in `$XDG_RUNTIME_DIR/inputhop`). Names and sizes are there at once. Whoever reads a file waits until its bytes have come, and the first read begins the transfer. So only names and sizes travel before the paste.
- **Dolphin shows its own progress with Cancel.** InputHop hears about Cancel because the file is closed before its end. If only the first 16 KB were read, it is no Cancel: Dolphin does that to find out what a file is.
- **Dolphin may ask its user something between two files,** for example whether to replace one, and InputHop does not hear about that. A minute after the last file was closed the transfer stops, but the files that are complete stay. When Dolphin opens the next one, another transfer brings only the rest. So if somebody presses Cancel in such a question, these files stay for a while, [like all others](#how-long-files-stay). If they are gone before the answer comes, everything comes once more. And if something else is copied while Dolphin asks, the rest cannot come any more: a minute later its folder is gone.
- A read is answered with its whole size or with an error, never with less. Some programs would take less for the end of the file, and report a good copy of a part of it.
- Klipper keeps nothing of it: the data has the mark `x-kde-passwordManagerHint`. KDE Connect ignores this mark: if a phone is connected and the sharing of the clipboard is on there, the text goes to the phone without a paste.
- **It needs twice the room,** because the files come into `~/.cache/InputHop/Clipboard` first, and Dolphin copies them from there. InputHop only looks whether they fit once: they may go to another disk. So a paste of 256 GB into the home folder can fail after a long time.
- **A second paste brings what has come already,** also if a file has changed on the other computer since then: programs know the names and sizes, and do not ask again. If a file changes before the first paste, that paste fails, and the next one brings the new file.
- After a crash the folder stays there until InputHop starts again. A program that reads from it gets an error at once.
- When a clipboard becomes empty, Klipper puts its last entry back. That has a mark too, and is no copy.
- What was copied on Linux is read at once and kept in InputHop, because on Wayland it is gone when its program ends.
- **What cannot be read as a whole is not used.** The program gives the list of the selected files through a pipe. InputHop takes up to 500 MB of it, 1 KB for each of the files that anybody can allow, and waits up to five seconds while nothing comes, two for a text. If there is more, or the rest does not come, the other computers hear about the copy all the same, and a paste there fails and says why. A part would be worse than nothing: files would be missing without a word, and the last line could be half a path, which may be a folder with much more in it.

## State

| Part | State |
|---|---|
| The core: text and files, both directions, waiting in line, Cancel, checks | written. Tested with whole computers inside one program, on a Mac and on Linux |
| Mac | written. Tested with a pasteboard of its own. The owner pasted 7 GB and 18 GB in a real Finder, the second one with two pastes. Since then the second paste gets a promise too, and **Put back** is new: both never in a real Finder |
| Finder waits for the files themselves | written, and tried in a real Finder of macOS 26.0 with a slow transfer inside one computer: 75 seconds, a folder, a failure, and `kill -9`. Not with a second computer |
| Windows | written. The owner pasted text from the Mac, and copied there what the Mac got. Files were never pasted there with success: C: was full |
| Little room on C:, and going on after a broken connection | written and tested, never with a real Explorer |
| Linux | written, and tried in KDE without a screen. Details are in the [Roadmap](../Roadmap.md#step-9-shared-clipboard) |
| The column, the setting, the progress on a Mac | written |
| Pictures, formatted text | not begun. A copy that has plain text too is sent as plain text |

## Open questions

Answered since the decision: Finder waits only 60 seconds, Dolphin one second, Explorer opens its own copy window, a program in the background may read the clipboard on KDE, and both connections use the same port. Still open:

- **Finder with another macOS than 26:** does it wait for the files too? See [above](#finder-waits-for-the-files-themselves).
- **The mark `com.apple.is-remote-clipboard`** keeps Finder from fetching the files when somebody only opens its menu. Apple does not describe it. To be tried on macOS 13 to 27.
- **Files for programs like Chrome on Windows.** They need paths, and so real files or a file system as on Linux.
- **Files from another computer carry no mark of their origin.** Windows would ask for one (`ZoneIdentifier`), and a Mac knows `com.apple.quarantine`. With it the system would warn before it opens a program.
- Other desktops on Linux. GNOME does not have `ext-data-control`.
- **Very many files.** The limit can be set to 500,000, but nobody has pasted so many. Explorer and Finder may need very long for them.

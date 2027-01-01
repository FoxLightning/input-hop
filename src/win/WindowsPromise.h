#pragma once
#include <windows.h>
#include <ole2.h>
#include <functional>
#include <memory>

#include "Clipboard.h"

// What OLE asks when somebody pastes what another computer has copied. Text comes as CF_UNICODETEXT. Files come as a list of names
// and a stream for each: this is what Explorer takes for files that are not on the disk. It shows its own copy window then, with
// Cancel. Programs that only know paths (CF_HDROP) cannot paste them. Both together do not work: Explorer would take the paths
// first, and wait for all files before it shows anything.
//
// For a thread with OleInitialize. Any thread may use the object: Explorer reads the files on threads of COM, so that a read that
// waits for the network holds up nobody else. Older programs like Notepad ask through the thread that has put the object into
// the clipboard, and then that one waits.
IDataObject* MakePromise(const CopyInfo& info, SystemClipboard::GetCopy get);

// Marks everything that InputHop has put into the clipboard.
UINT OwnClipboardFormat();

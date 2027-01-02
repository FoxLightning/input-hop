#pragma once
#import <AppKit/AppKit.h>

#include "MacClipboard.h"
#include "SharedClipboard.h"

// The small window that shows how far a transfer to this Mac is, with Cancel, and below it what has come too late for the program
// that has pasted it. No other program can open the copy window of Finder, and a notification has no progress bar. Only for the
// main thread.
@interface MacProgress : NSObject
- (instancetype)initWithClipboard:(SharedClipboard&)clipboard pasteboard:(MacClipboard&)pasteboard;
// Shows, changes or hides it. To be called a few times a second while something may be going on, and when MacClipboard::Ready has
// changed.
- (void)refresh;
@end

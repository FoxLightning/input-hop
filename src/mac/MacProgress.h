#pragma once
#import <AppKit/AppKit.h>

#include "SharedClipboard.h"

// The small window that shows how far a transfer to this Mac is, with Cancel. No other program can open the copy window of
// Finder, and a notification has no progress bar. Only for the main thread.
@interface MacProgress : NSObject
- (instancetype)initWithClipboard:(SharedClipboard&)clipboard;
// Shows, changes or hides it. To be called a few times a second while something may be going on.
// late: the program that pastes did not wait any longer.
- (void)refresh:(BOOL)late;
// What was late can be pasted now.
- (void)showReady;
@end

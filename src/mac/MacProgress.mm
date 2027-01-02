#include "MacProgress.h"

#include <string>

#include "MacText.h"
#include "Texts.h"

namespace
{
constexpr CGFloat Width = 320, Margin = 16;
// What is faster does not need a window.
constexpr std::chrono::seconds ShowAfter{1};
constexpr int64_t ShowReadyFor = 15 * NSEC_PER_SEC;
// What was wrong is known a moment after the transfer has ended.
constexpr std::chrono::seconds WrongSoonAfter{2};
}

// InputHop is never the program in front, and then the first click would only bring the window there.
@interface FirstClickButton : NSButton
@end

@implementation FirstClickButton
- (BOOL)acceptsFirstMouse:(NSEvent*)event
{
    (void)event;
    return YES;
}
@end

@implementation MacProgress {
    SharedClipboard* _clipboard;
    NSPanel* _panel;
    NSTextField* _text;
    NSTextField* _percent;
    NSTextField* _waiting;
    NSProgressIndicator* _bar;
    NSStackView* _progress;
    NSButton* _button;
    int _ready; // Counts how often something was ready. 0: the window shows a transfer.
    int _lastReady;
    std::chrono::steady_clock::time_point _shownAt; // When a transfer was shown here for the last time.
}

- (instancetype)initWithClipboard:(SharedClipboard&)clipboard
{
    self = [super init];
    if (!self) return nil;
    _clipboard = &clipboard;

    _text = [NSTextField wrappingLabelWithString:@""];
    _text.selectable = NO;
    _text.preferredMaxLayoutWidth = Width;
    _percent = [NSTextField labelWithString:@""];
    // Otherwise the bar would change its length with every number.
    _percent.font = [NSFont monospacedDigitSystemFontOfSize:NSFont.systemFontSize weight:NSFontWeightRegular];
    _waiting = [NSTextField labelWithString:@""];
    _waiting.textColor = NSColor.secondaryLabelColor;
    _bar = [[NSProgressIndicator alloc] init];
    _bar.indeterminate = NO;
    _button = [FirstClickButton buttonWithTitle:FromWide(CancelText) target:self action:@selector(press)];

    _progress = [NSStackView stackViewWithViews:@[ _bar, _percent ]];
    NSStackView* last = [[NSStackView alloc] init];
    [last addView:_waiting inGravity:NSStackViewGravityLeading];
    [last addView:_button inGravity:NSStackViewGravityTrailing];
    NSStackView* lines = [NSStackView stackViewWithViews:@[ _text, _progress, last ]];
    lines.orientation = NSUserInterfaceLayoutOrientationVertical;
    lines.alignment = NSLayoutAttributeLeading;
    lines.edgeInsets = NSEdgeInsetsMake(Margin, Margin, Margin, Margin);
    for (NSView* line in @[ _text, _progress, last ]) [line.widthAnchor constraintEqualToConstant:Width].active = YES;

    // It does not take the keyboard away from the program that is waiting for the data.
    const NSWindowStyleMask style =
        NSWindowStyleMaskTitled | NSWindowStyleMaskUtilityWindow | NSWindowStyleMaskNonactivatingPanel;
    _panel = [[NSPanel alloc] initWithContentRect:NSZeroRect styleMask:style backing:NSBackingStoreBuffered defer:YES];
    _panel.title = @"InputHop";
    _panel.releasedWhenClosed = NO;
    _panel.becomesKeyOnlyIfNeeded = YES;
    _panel.hidesOnDeactivate = NO;
    _panel.level = NSFloatingWindowLevel;
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _panel.contentView = lines;
    [_panel setContentSize:lines.fittingSize];
    return self;
}

- (void)refresh:(BOOL)late
{
    const SharedClipboard::Progress now = _clipboard->Now();
    const auto time = std::chrono::steady_clock::now();
    if (now.state.getting.kind == CopyKind::None || now.time < ShowAfter)
    {
        if (_ready) return;
        // The window has said that it goes on, and the program that pasted has given up long ago: nobody else would say it.
        const std::wstring wrong =
            now.state.problem == CopyProblem::LeftOut ? std::wstring() : CopyProblemText(now.state.problem);
        if (!wrong.empty() && time - _shownAt < WrongSoonAfter) [self showLast:wrong];
        else [_panel orderOut:nil];
        return;
    }
    _ready = 0;
    _shownAt = time;
    const std::wstring from = Wide([NSString stringWithUTF8String:now.from.c_str()] ?: @"");
    _text.stringValue = FromWide(ProgressText(now.state, from));
    _percent.stringValue = FromWide(AmountText(now.state));
    _waiting.stringValue = FromWide(late ? LateText : WaitingText(now.state));
    _bar.doubleValue = now.state.percent;
    _progress.hidden = NO;
    _button.title = FromWide(CancelText);
    [self show];
}

// There is no transfer any more. Until somebody presses the button or another one begins.
- (void)showLast:(const std::wstring&)text
{
    _ready = ++_lastReady;
    _shownAt = {};
    _text.stringValue = FromWide(text);
    _waiting.stringValue = @"";
    _progress.hidden = YES;
    _button.title = @"OK";
    [self show];
}

- (void)showReady
{
    [self showLast:ReadyText];
    const int number = _ready;
    __weak MacProgress* weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ShowReadyFor), dispatch_get_main_queue(), ^{
      [weakSelf hideReady:number];
    });
}

- (void)hideReady:(int)number
{
    if (_ready != number) return;
    _ready = 0;
    [_panel orderOut:nil];
}

- (void)show
{
    [_panel setContentSize:_panel.contentView.fittingSize];
    if (_panel.visible) return;
    [_panel center];
    [_panel orderFrontRegardless];
}

- (void)press
{
    if (_ready) return [self hideReady:_ready];
    _clipboard->Cancel();
    [self refresh:NO];
}

@end

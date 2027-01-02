#include "MacProgress.h"

#include <string>

#include "MacText.h"
#include "Texts.h"

namespace
{
constexpr CGFloat Width = 320, Margin = 16;
// What is faster does not need a window.
constexpr std::chrono::seconds ShowAfter{1};
// What was wrong is known a moment after the transfer has ended.
constexpr std::chrono::seconds WrongSoonAfter{2};

NSStackView* Lines(NSArray<NSView*>* views)
{
    NSStackView* lines = [NSStackView stackViewWithViews:views];
    lines.orientation = NSUserInterfaceLayoutOrientationVertical;
    lines.alignment = NSLayoutAttributeLeading;
    for (NSView* line in views) [line.widthAnchor constraintEqualToConstant:Width].active = YES;
    return lines;
}

NSTextField* LongText()
{
    NSTextField* text = [NSTextField wrappingLabelWithString:@""];
    text.selectable = NO;
    text.preferredMaxLayoutWidth = Width;
    return text;
}

std::wstring ComputerName(const std::string& name) { return Wide([NSString stringWithUTF8String:name.c_str()] ?: @""); }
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
    MacClipboard* _pasteboard;
    NSPanel* _panel;
    // The transfer, or what was wrong with the last one.
    NSStackView* _transfer;
    NSTextField* _text;
    NSTextField* _percent;
    NSTextField* _waiting;
    NSProgressIndicator* _bar;
    NSStackView* _progress;
    NSButton* _button;
    BOOL _isWrong; // There is no transfer any more. Until somebody presses the button or another one begins.
    // What has come too late.
    NSBox* _between;
    NSStackView* _ready;
    NSTextField* _readyText;
    NSButton* _putBack;
    NSButton* _dismiss;
    std::chrono::steady_clock::time_point _shownAt; // When a transfer was shown here for the last time.
}

- (instancetype)initWithClipboard:(SharedClipboard&)clipboard pasteboard:(MacClipboard&)pasteboard
{
    self = [super init];
    if (!self) return nil;
    _clipboard = &clipboard;
    _pasteboard = &pasteboard;

    _text = LongText();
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
    _transfer = Lines(@[ _text, _progress, last ]);

    _readyText = LongText();
    _dismiss = [FirstClickButton buttonWithTitle:@"" target:self action:@selector(dismiss)];
    _putBack = [FirstClickButton buttonWithTitle:FromWide(PutBackText) target:self action:@selector(putBack)];
    NSStackView* buttons = [[NSStackView alloc] init];
    [buttons addView:_dismiss inGravity:NSStackViewGravityTrailing];
    [buttons addView:_putBack inGravity:NSStackViewGravityTrailing];
    _ready = Lines(@[ _readyText, buttons ]);

    _between = [[NSBox alloc] init];
    _between.boxType = NSBoxSeparator;
    NSStackView* lines = Lines(@[ _transfer, _between, _ready ]);
    lines.edgeInsets = NSEdgeInsetsMake(Margin, Margin, Margin, Margin);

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

- (void)refresh
{
    const BOOL transfer = [self refreshTransfer], ready = [self refreshReady];
    _transfer.hidden = !transfer;
    _ready.hidden = !ready;
    _between.hidden = !transfer || !ready;
    if (!transfer && !ready) return [_panel orderOut:nil];
    [_panel setContentSize:_panel.contentView.fittingSize];
    if (_panel.visible) return;
    [_panel center];
    [_panel orderFrontRegardless];
}

// Whether there is something to show.
- (BOOL)refreshTransfer
{
    const SharedClipboard::Progress now = _clipboard->Now();
    const auto time = std::chrono::steady_clock::now();
    if (now.state.getting.kind == CopyKind::None || now.time < ShowAfter)
    {
        if (_isWrong) return YES;
        // The window has said that it goes on, and the program that pasted has given up long ago: nobody else would say it.
        const std::wstring wrong =
            now.state.problem == CopyProblem::LeftOut ? std::wstring() : CopyProblemText(now.state.problem);
        if (wrong.empty() || time - _shownAt >= WrongSoonAfter) return NO;
        _isWrong = YES;
        _shownAt = {};
        _text.stringValue = FromWide(wrong);
        _waiting.stringValue = @"";
        _progress.hidden = YES;
        _button.title = @"OK";
        return YES;
    }
    _isWrong = NO;
    _shownAt = time;
    _text.stringValue = FromWide(ProgressText(now.state, ComputerName(now.from)));
    _percent.stringValue = FromWide(AmountText(now.state));
    _waiting.stringValue = FromWide(_pasteboard->IsLate() ? LateText : WaitingText(now.state));
    _bar.doubleValue = now.state.percent;
    _progress.hidden = NO;
    _button.title = FromWide(CancelText);
    return YES;
}

- (BOOL)refreshReady
{
    const std::optional<MacClipboard::Late> ready = _pasteboard->Ready();
    if (!ready) return NO;
    _readyText.stringValue = FromWide(ReadyText(ready->info, ComputerName(ready->from), ready->isInPasteboard));
    _putBack.hidden = ready->isInPasteboard;
    _dismiss.title = ready->isInPasteboard ? @"OK" : @"Close";
    return YES;
}

- (void)press
{
    if (_isWrong) _isWrong = NO;
    else _clipboard->Cancel();
    [self refresh];
}

- (void)putBack
{
    _pasteboard->PutBack();
    [self refresh];
}

- (void)dismiss
{
    _pasteboard->Dismiss();
    [self refresh];
}

@end

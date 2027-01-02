#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ServiceManagement/ServiceManagement.h>
#import <SystemConfiguration/SystemConfiguration.h>
#include <memory>
#include <string>

#include "Bridge.h"
#include "MacClipboard.h"
#include "MacDesktop.h"
#include "MacGuard.h"
#include "MacProgress.h"
#include "MacText.h"
#include "MacUpdates.h"
#include "System.h"
#include "Texts.h"

namespace
{
NSString* const KeyRunning = @"running";
// The columns of a row, as in the windows on Windows and Linux: who and where, what is with it, its clipboard, and two buttons.
constexpr CGFloat FieldWidth = 268, StatusWidth = 140, CopyWidth = 250, ActionWidth = 100, SettingsWidth = 92, Gap = 6;
constexpr CGFloat RowHeight = 40, RowWidth = FieldWidth + StatusWidth + CopyWidth + ActionWidth + SettingsWidth + 4 * Gap;
constexpr CGFloat SettingsWindowWidth = 300;

// To be done: a Mac can only be the second computer for now. See docs/ADR/002_SharedCore.md.
class NoCapture final : public Capture
{
public:
    bool Start(HostInput& /*host*/) override { return false; }
    void Stop() override {}
    void Run(std::function<void()> /*task*/) override {}
    void SetSides(const std::vector<Side>& /*sides*/) override {}
    [[nodiscard]] bool AnyButtonDown() const override { return false; }
    [[nodiscard]] bool CursorIsCaptured() const override { return false; }
    void Hold() override {}
    void Release(ScreenPoint /*p*/) override {}
};

class PreferencesStore final : public SettingsStore
{
public:
    // Also reads the numbers and yes or no that older versions have written: as "100" and "1".
    [[nodiscard]] std::wstring Read(const wchar_t* name) const override
    {
        return Wide([NSUserDefaults.standardUserDefaults stringForKey:FromWide(name)]);
    }
    void Write(const wchar_t* name, const std::wstring& text) override
    {
        [NSUserDefaults.standardUserDefaults setObject:FromWide(text) forKey:FromWide(name)];
    }
};

NSString* StatusLine(Status status)
{
    NSString* text = FromWide(StatusText(status));
    // Only macOS asks whether a program may use the local network.
    if (status != Status::Unreachable) return text;
    return [text stringByAppendingString:@" Also check System Settings > Privacy & Security > Local Network."];
}

// Only networks with a router: this leaves out the virtual ones of Docker and of virtual machines.
NSString* LocalIps()
{
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    SCDynamicStoreRef store = SCDynamicStoreCreate(nullptr, CFSTR("InputHop"), nullptr, nullptr);
    if (!store) return @"";
    NSArray* all = @[ @"State:/Network/Service/[^/]+/IPv4" ];
    NSDictionary* networks = CFBridgingRelease(SCDynamicStoreCopyMultiple(store, nullptr, (__bridge CFArrayRef)all));
    CFRelease(store);
    for (NSDictionary* network in networks.allValues)
        if (network[@"Router"]) [out addObjectsFromArray:network[@"Addresses"] ?: @[]];
    return [[out sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@"   "];
}

NSTextField* Label(const wchar_t* text) { return [NSTextField labelWithString:FromWide(text)]; }

// A long text goes on in the next line.
NSTextField* LongLabel()
{
    NSTextField* label = [NSTextField wrappingLabelWithString:@""];
    label.preferredMaxLayoutWidth = RowWidth;
    return label;
}

void SetWidth(NSView* view, CGFloat width) { [view.widthAnchor constraintEqualToConstant:width].active = YES; }

// One view at the left end and one at the right end.
NSStackView* Ends(NSView* left, NSView* right, CGFloat width)
{
    NSStackView* row = [[NSStackView alloc] init];
    [row addView:left inGravity:NSStackViewGravityLeading];
    [row addView:right inGravity:NSStackViewGravityTrailing];
    SetWidth(row, width);
    return row;
}

NSStackView* Lines(NSArray<NSView*>* views)
{
    NSStackView* lines = [NSStackView stackViewWithViews:views];
    lines.orientation = NSUserInterfaceLayoutOrientationVertical;
    lines.alignment = NSLayoutAttributeLeading;
    lines.spacing = 1;
    return lines;
}
}

@interface AppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation AppDelegate {
    NSStatusItem* _statusItem;
    NSMenuItem* _menuStatus;
    NSMenuItem* _menuToggle;

    NSWindow* _window;
    NSTextField* _codeLabel;
    NSTextField* _codeField;
    NSTextField* _addressField;
    NSTextField* _statusLabel;
    NSButton* _startButton;
    NSTextField* _problemLabel;
    NSString* _connectionProblem; // nil: none.
    NSTextField* _nameLabel;
    NSTextField* _ipLabel;
    NSTextField* _copyLabel;
    NSTextField* _hintLabel;
    NSTextField* _updateLabel;
    NSButton* _updateButton;

    NSWindow* _settingsWindow;
    NSTextField* _speedField;
    NSButton* _loginBox;
    NSButton* _clipboardBox;
    NSTextField* _keepField;
    NSTextField* _leaveFreeField;
    NSTextField* _receivedLabel;
    NSButton* _updatesBox;
    NSPopUpButton* _channelList;

    PreferencesStore _store;
    std::unique_ptr<MacDesktop> _desktop;
    NoCapture _capture;
    std::unique_ptr<MacClipboard> _clipboard;
    std::unique_ptr<Bridge> _bridge;
    MacProgress* _progress;
    NSTimer* _progressTimer;
    std::unique_ptr<MacUpdates> _updates;
    std::unique_ptr<Updater> _updater;
    BOOL _running;
    BOOL _connected;
    id<NSObject> _activity;
    id<NSObject> _transfer; // While something is copied from or to this Mac, and a bit longer.
    NSTimer* _transferEnd;
    NSTimer* _timer;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification
{
    (void)notification;
    _desktop = std::make_unique<MacDesktop>();
    _clipboard = std::make_unique<MacClipboard>();
    __weak AppDelegate* weakSelf = self;
    // Called from the thread of the connection.
    _bridge = std::make_unique<Bridge>(
        *_desktop, _capture, *_clipboard,
        [weakSelf](Status status)
        {
            dispatch_async(dispatch_get_main_queue(), ^{
              [weakSelf bridgeStatus:status];
            });
        },
        [weakSelf]
        {
            dispatch_async(dispatch_get_main_queue(), ^{
              [weakSelf takeNews];
            });
        });

    _progress = [[MacProgress alloc] initWithClipboard:_bridge->Clipboard() pasteboard:*_clipboard];
    _clipboard->OnReady([weakSelf] { [weakSelf showReady]; });
    [self buildMainMenu];
    [self buildStatusItem];
    [self buildWindow];
    [self buildSettingsWindow];
    [self show:Status::Stopped notice:nil];
    _updates = std::make_unique<MacUpdates>([weakSelf] { return static_cast<bool>([weakSelf stopForUpdate]); },
                                            [weakSelf] { return static_cast<bool>([weakSelf newVersionWorks]); },
                                            [weakSelf]
                                            {
                                                if ([NSUserDefaults.standardUserDefaults boolForKey:KeyRunning]) [weakSelf start];
                                            });
    _updater = std::make_unique<Updater>(*_bridge, _store, *_updates, [weakSelf] { [weakSelf showUpdate]; });
    [self showUpdate];
    _updater->Look();
    [NSTimer scheduledTimerWithTimeInterval:3600
                                    repeats:YES
                                      block:^(NSTimer* timer) {
                                        (void)timer;
                                        [weakSelf look];
                                      }];
    if ([NSUserDefaults.standardUserDefaults boolForKey:KeyRunning]) [self start];
    else [self showWindow];
}

// At the end macOS wants all data that was promised, and that would begin a transfer. applicationWillTerminate comes after it.
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app
{
    (void)app;
    // A program may be waiting for a paste just now.
    [self halt];
    _clipboard->End();
    return NSTerminateNow;
}

- (void)applicationWillTerminate:(NSNotification*)notification
{
    (void)notification;
    // Waits until the held keys are released.
    [self halt];
}

- (BOOL)applicationShouldHandleReopen:(NSApplication*)app hasVisibleWindows:(BOOL)visible
{
    (void)app;
    (void)visible;
    [self showWindow];
    return NO;
}

// MARK: Window

// Without this menu Cmd+V does not work in the text fields.
- (void)buildMainMenu
{
    NSMenu* edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [edit addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    NSMenuItem* item = [[NSMenuItem alloc] init];
    item.submenu = edit;
    NSMenu* main = [[NSMenu alloc] init];
    [main addItem:[[NSMenuItem alloc] init]];
    [main addItem:item];
    NSApp.mainMenu = main;
}

- (void)buildStatusItem
{
    _statusItem = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    NSImage* image = [NSImage imageWithSystemSymbolName:@"cursorarrow.motionlines" accessibilityDescription:@"InputHop"];
    [image setTemplate:YES]; // Not image.template: that is a C++ keyword.
    _statusItem.button.image = image;

    _menuStatus = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    _menuToggle = [[NSMenuItem alloc] initWithTitle:FromWide(StartText(false, false)) action:@selector(toggle) keyEquivalent:@""];
    _menuToggle.target = self;
    NSMenuItem* open = [[NSMenuItem alloc] initWithTitle:@"Open InputHop" action:@selector(showWindow) keyEquivalent:@""];
    open.target = self;
    NSMenu* menu = [[NSMenu alloc] init];
    [menu addItem:_menuStatus];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItem:open];
    [menu addItem:_menuToggle];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
    _statusItem.menu = menu;
}

- (NSWindow*)windowWithTitle:(NSString*)title width:(CGFloat)width stack:(NSStackView*)stack
{
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.edgeInsets = NSEdgeInsetsMake(16, 16, 16, 16);
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    SetWidth(stack, width + 32);

    const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSZeroRect styleMask:style backing:NSBackingStoreBuffered defer:NO];
    window.title = title;
    window.releasedWhenClosed = NO;
    window.contentView = stack;
    [window setContentSize:stack.fittingSize];
    [window center];
    return window;
}

// The same as on Windows and Linux. Without the list of the clients: see NoCapture.
- (void)buildWindow
{
    const Settings settings = [self settings];
    NSTextField* role = Label(RoleText(false));
    role.font = [NSFont systemFontOfSize:NSFont.systemFontSize weight:NSFontWeightSemibold];
    NSButton* switchButton = [NSButton buttonWithTitle:FromWide(SwitchRoleText(false)) target:nil action:nil];
    switchButton.enabled = NO;
    switchButton.toolTip = @"A Mac can only be a client for now.";

    _codeLabel = Label(CodeLabelText);
    _codeField = [NSTextField textFieldWithString:FromWide(settings.code)];
    _codeField.placeholderString = @"ABCD-EFGH-JKLM-NP";
    SetWidth(_codeField, FieldWidth);

    NSTextField* hostLabel = Label(HostLabelText(false));
    _addressField = [NSTextField textFieldWithString:FromWide(settings.address)];
    _addressField.placeholderString = @"192.168.1.10";
    SetWidth(_addressField, FieldWidth);
    _statusLabel = Label(L"");
    SetWidth(_statusLabel, StatusWidth);
    _startButton = [NSButton buttonWithTitle:FromWide(StartText(false, false)) target:self action:@selector(toggle)];
    _startButton.keyEquivalent = @"\r";
    SetWidth(_startButton, ActionWidth);
    NSStackView* state = [NSStackView stackViewWithViews:@[ _addressField, _statusLabel ]];
    state.spacing = Gap;
    NSView* noSettings = [[NSView alloc] init];
    SetWidth(noSettings, SettingsWidth);
    NSStackView* start = [NSStackView stackViewWithViews:@[ _startButton, noSettings ]];
    start.spacing = Gap;
    NSStackView* hostRow = Ends(state, start, RowWidth);
    _problemLabel = LongLabel();

    // Not "This PC": nobody calls a Mac so.
    NSTextField* ownLabel = [NSTextField labelWithString:@"This Mac:"];
    _nameLabel = Label(L"");
    _ipLabel = Label(L"");
    for (NSTextField* label in @[ _nameLabel, _ipLabel ]) label.selectable = YES;
    NSButton* settingsButton = [NSButton buttonWithTitle:FromWide(SettingsText) target:self action:@selector(showSettings)];
    SetWidth(settingsButton, SettingsWidth);
    _copyLabel = Label(L"");
    _copyLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    SetWidth(_copyLabel, CopyWidth);
    NSView* noAction = [[NSView alloc] init];
    SetWidth(noAction, ActionWidth);
    NSStackView* copyAndSettings = [NSStackView stackViewWithViews:@[ _copyLabel, noAction, settingsButton ]];
    copyAndSettings.spacing = Gap;
    NSStackView* ownRow = Ends(Lines(@[ _nameLabel, _ipLabel ]), copyAndSettings, RowWidth);
    for (NSStackView* row in @[ hostRow, ownRow ]) [row.heightAnchor constraintEqualToConstant:RowHeight].active = YES;

    _hintLabel = LongLabel();
    _hintLabel.stringValue = FromWide(ClientHintText);
    _updateLabel = LongLabel();
    _updateButton = [NSButton buttonWithTitle:@"" target:self action:@selector(update)];

    NSStackView* stack = [NSStackView stackViewWithViews:@[
        Ends(Lines(@[ role, Label(RoleHintText(false)) ]), switchButton, RowWidth),
        _codeLabel,
        _codeField,
        hostLabel,
        hostRow,
        _problemLabel,
        ownLabel,
        ownRow,
        _hintLabel,
        _updateLabel,
        _updateButton,
    ]];
    stack.spacing = 4;
    for (NSView* last in @[ stack.arrangedSubviews.firstObject, _codeField, ownRow ]) [stack setCustomSpacing:16 afterView:last];
    [stack setCustomSpacing:8 afterView:_problemLabel];
    _window = [self windowWithTitle:FromWide(TitleText(false)) width:RowWidth stack:stack];
}

- (void)buildSettingsWindow
{
    _speedField = [NSTextField textFieldWithString:@""];
    _keepField = [NSTextField textFieldWithString:@""];
    _leaveFreeField = [NSTextField textFieldWithString:@""];
    for (NSTextField* field in @[ _speedField, _keepField, _leaveFreeField ]) SetWidth(field, 60);
    NSTextField* keepLabel = [NSTextField wrappingLabelWithString:FromWide(KeepFilesText)];
    keepLabel.preferredMaxLayoutWidth = SettingsWindowWidth - 70;
    SetWidth(keepLabel, SettingsWindowWidth - 70);
    _receivedLabel = Label(L"");
    NSButton* clean = [NSButton buttonWithTitle:FromWide(CleanText) target:self action:@selector(cleanFiles)];
    _loginBox = [NSButton checkboxWithTitle:@"Start at login" target:nil action:nil];
    _clipboardBox = [NSButton checkboxWithTitle:FromWide(ShareClipboardText) target:nil action:nil];
    _updatesBox = [NSButton checkboxWithTitle:FromWide(CheckUpdatesText) target:nil action:nil];
    _channelList = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (const wchar_t* name : ChannelNames) [_channelList addItemWithTitle:FromWide(name)];
    NSButton* cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(closeSettings)];
    cancel.keyEquivalent = @"\033";
    NSButton* ok = [NSButton buttonWithTitle:@"OK" target:self action:@selector(saveSettings)];
    ok.keyEquivalent = @"\r";

    NSStackView* stack = [NSStackView stackViewWithViews:@[
        [NSStackView stackViewWithViews:@[ [NSTextField labelWithString:@"Cursor speed, %:"], _speedField ]],
        _loginBox,
        _clipboardBox,
        Ends(keepLabel, _keepField, SettingsWindowWidth),
        Ends(Label(LeaveFreeText), _leaveFreeField, SettingsWindowWidth),
        Ends(_receivedLabel, clean, SettingsWindowWidth),
        _updatesBox,
        [NSStackView stackViewWithViews:@[ Label(ChannelText), _channelList ]],
        Ends([[NSView alloc] init], [NSStackView stackViewWithViews:@[ cancel, ok ]], SettingsWindowWidth),
    ]];
    stack.spacing = 10;
    _settingsWindow = [self windowWithTitle:@"InputHop settings" width:SettingsWindowWidth stack:stack];
}

- (void)showSettings
{
    // If it is open already, it may have something that is not saved yet.
    if (!_settingsWindow.visible)
    {
        const Settings settings = [self settings];
        _speedField.stringValue = FromWide(std::to_wstring(settings.speedPercent));
        _loginBox.state = [self startsAtLogin] ? NSControlStateValueOn : NSControlStateValueOff;
        _clipboardBox.state = settings.shareClipboard ? NSControlStateValueOn : NSControlStateValueOff;
        _keepField.stringValue = FromWide(std::to_wstring(settings.keepMinutes));
        _leaveFreeField.stringValue = FromWide(std::to_wstring(settings.leaveFreeGb));
        _updatesBox.state = settings.checkUpdates ? NSControlStateValueOn : NSControlStateValueOff;
        [_channelList selectItemAtIndex:settings.testChannel];
        [_settingsWindow makeFirstResponder:_speedField];
    }
    _receivedLabel.stringValue = FromWide(ReceivedFilesText(_bridge->Clipboard().SizeOfFiles()));
    [_settingsWindow makeKeyAndOrderFront:nil];
}

// Finder does not tell whether it is still copying them. So after a paste to a slow disk this is too early.
- (void)cleanFiles
{
    _bridge->Clipboard().CleanFiles();
    _receivedLabel.stringValue = FromWide(CleanedText(_bridge->Clipboard().SizeOfFiles()));
}

- (void)closeSettings
{
    [_settingsWindow close];
}

- (void)showWindow
{
    _nameLabel.stringValue = [NSString stringWithUTF8String:OwnName().c_str()] ?: @"";
    _ipLabel.stringValue = LocalIps();
    [NSApp activateIgnoringOtherApps:YES];
    [_window makeKeyAndOrderFront:nil];
}

// notice: what macOS wants from the user. It needs more words than fit in the row.
- (void)show:(Status)status notice:(NSString*)notice
{
    NSString* line = notice ?: StatusLine(status);
    _statusLabel.stringValue = FromWide(notice ? NotAllowedText : ConnectionText(status, {}));
    _connectionProblem = notice || IsProblem(status) ? line : nil;
    [self showProblem];
    _menuStatus.title = line;
    _statusItem.button.toolTip = [@"InputHop: " stringByAppendingString:line];
}

// The connection first: without it nothing can be inserted.
- (void)showProblem
{
    NSString* text = _connectionProblem ?: FromWide(CopyProblemText(_bridge->Clipboard().Now().state.problem));
    if ([_problemLabel.stringValue isEqualToString:text]) return;
    _problemLabel.stringValue = text;
    [_window setContentSize:_window.contentView.fittingSize];
}

- (void)updateControls
{
    for (NSControl* control in @[ _codeLabel, _codeField, _addressField ]) control.enabled = !_running;
    _startButton.title = FromWide(StartText(false, _running));
    _menuToggle.title = _startButton.title;
    _statusItem.button.appearsDisabled = !_running;
}

- (BOOL)startsAtLogin
{
    return SMAppService.mainAppService.status == SMAppServiceStatusEnabled;
}

- (void)setStartsAtLogin:(BOOL)enable
{
    NSError* error = nil;
    SMAppService* service = SMAppService.mainAppService;
    const BOOL ok = enable ? [service registerAndReturnError:&error] : [service unregisterAndReturnError:&error];
    if (!ok && error) [[NSAlert alertWithError:error] runModal];
}

// MARK: Settings

- (Settings)settings
{
    Settings settings = LoadSettings(_store);
    settings.isHost = false; // See NoCapture.
    return settings;
}

- (void)saveSettings
{
    // Read again: Connect may have been pressed while the window was open.
    Settings settings = [self settings];
    settings.speedPercent = ParseSpeed(Wide(_speedField.stringValue), settings.speedPercent);
    settings.checkUpdates = _updatesBox.state == NSControlStateValueOn;
    settings.shareClipboard = _clipboardBox.state == NSControlStateValueOn;
    settings.keepMinutes = ParseKeepMinutes(Wide(_keepField.stringValue), settings.keepMinutes);
    settings.leaveFreeGb = ParseLeaveFree(Wide(_leaveFreeField.stringValue), settings.leaveFreeGb);
    SaveSettings(_store, settings);
    _bridge->Update(settings);
    _updater->SetChannel(_channelList.indexOfSelectedItem == 1);
    _updater->Look();
    const BOOL login = _loginBox.state == NSControlStateValueOn;
    [self closeSettings];
    if (login != [self startsAtLogin]) [self setStartsAtLogin:login];
}

// MARK: Updates

- (void)look
{
    _updater->Look();
}

- (void)update
{
    _updater->Press();
}

// Tells whether it was connected.
- (BOOL)stopForUpdate
{
    const BOOL connected = _connected;
    [self halt];
    return connected;
}

// The new version has called Updater::Works.
- (BOOL)newVersionWorks
{
    return _store.Read(Updater::Updating).empty();
}

- (void)takeNews
{
    _updater->TakeNews();
    [self showCopy];
}

- (void)showReady
{
    [_progress refresh];
}

// What is with the clipboard of this Mac.
- (void)showCopy
{
    const CopyState copy = _bridge->Clipboard().Now().state;
    _copyLabel.stringValue = FromWide(CopyText(copy));
    [self showProblem];
    [_progress refresh];
    // The user may work on another computer meanwhile, and then this one would fall asleep.
    __weak AppDelegate* weakSelf = self;
    if (IsGoingOn(copy))
    {
        [_transferEnd invalidate];
        _transferEnd = nil;
        if (!_transfer)
            _transfer = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated
                                                                     reason:@"Copying to another computer"];
    }
    else if (_transfer && !_transferEnd)
        _transferEnd = [NSTimer scheduledTimerWithTimeInterval:std::chrono::duration<double>(AwakeTime).count()
                                                       repeats:NO
                                                         block:^(NSTimer* timer) {
                                                           (void)timer;
                                                           [weakSelf endTransfer];
                                                         }];
    // The transfer may stop sending news: then nobody else would show the window or hide it.
    const BOOL getting = copy.getting.kind != CopyKind::None;
    if (getting == (_progressTimer != nil)) return;
    [_progressTimer invalidate];
    _progressTimer = nil;
    if (!getting) return;
    _progressTimer = [NSTimer scheduledTimerWithTimeInterval:0.5
                                                     repeats:YES
                                                       block:^(NSTimer* timer) {
                                                         (void)timer;
                                                         [weakSelf showCopy];
                                                       }];
}

- (void)endTransfer
{
    _transferEnd = nil;
    [NSProcessInfo.processInfo endActivity:_transfer];
    _transfer = nil;
}

- (void)showUpdate
{
    // Also called while the updater is being made.
    if (!_updater) return;
    const UpdateView view = _updater->View();
    _window.title = FromWide(TitleText(view.test));
    // In the place of the hint.
    _hintLabel.hidden = !view.text.empty();
    _updateLabel.hidden = view.text.empty();
    _updateButton.hidden = view.button.empty();
    _updateLabel.stringValue = FromWide(view.text);
    _updateButton.title = FromWide(view.button);
    _updateButton.enabled = view.enabled;
    [_window setContentSize:_window.contentView.fittingSize];
}

// MARK: Connection

- (void)toggle
{
    if (!_running) return [self start];
    [self halt];
    [NSUserDefaults.standardUserDefaults setBool:NO forKey:KeyRunning];
    [self show:Status::Stopped notice:nil];
}

- (void)start
{
    Settings settings = [self settings];
    settings.code = Wide(_codeField.stringValue);
    settings.address =
        Wide([_addressField.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
    const Missing missing = FindMissing(settings);
    if (missing != Missing::Nothing)
        return [self refuse:FromWide(MissingText(missing)) field:missing == Missing::Code ? _codeField : _addressField];

    Key256 master;
    if (!DeriveMasterKey(NormalizePairingCode(settings.code), master))
        return [self refuse:@"Not enough memory to start." field:_codeField];
    SaveSettings(_store, settings);
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:KeyRunning];

    _running = YES;
    [self updateControls];
    // Otherwise macOS slows a background program down, and the cursor stutters.
    _activity = [NSProcessInfo.processInfo
        beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                          reason:@"Replaying the mouse and keyboard"];

    // Without the permission the cursor would leave the first computer and get stuck here.
    NSDictionary* prompt = @{(__bridge NSString*)kAXTrustedCheckOptionPrompt : @YES};
    if (AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)prompt)) return [self connect:master];
    [self show:Status::Stopped notice:@"Allow InputHop in System Settings > Privacy & Security > Accessibility."];
    __weak AppDelegate* weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:1
                                             repeats:YES
                                               block:^(NSTimer* timer) {
                                                 (void)timer;
                                                 if (AXIsProcessTrusted()) [weakSelf connect:master];
                                               }];
}

- (void)refuse:(NSString*)text field:(NSTextField*)field
{
    [self showWindow];
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = text;
    [alert beginSheetModalForWindow:_window completionHandler:nil];
    [_window makeFirstResponder:field];
}

- (void)connect:(const Key256&)master
{
    [_timer invalidate];
    // Read again: they may have changed while macOS was asking for the permission.
    _bridge->Start([self settings], master);
    __weak AppDelegate* weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:1
                                             repeats:YES
                                               block:^(NSTimer* timer) {
                                                 (void)timer;
                                                 [weakSelf showPing];
                                               }];
}

- (void)halt
{
    [_timer invalidate];
    _timer = nil;
    _bridge->Stop();
    if (_activity) [NSProcessInfo.processInfo endActivity:_activity];
    _activity = nil;
    _running = NO;
    _connected = NO;
    [self updateControls];
}

- (void)bridgeStatus:(Status)status
{
    // Reported before Stop, but arrived after it.
    if (!_running) return;
    _connected = status == Status::Connected;
    // Also with another protocol: then the host is updated next.
    if (_connected || status == Status::WrongVersion) _updater->Works();
    [self show:status notice:nil];
}

- (void)showPing
{
    if (_connected) _statusLabel.stringValue = FromWide(ConnectionText(Status::Connected, _bridge->TakePing()));
}

@end

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == MacGuard::Argument) return MacGuard::Run();
    @autoreleasepool
    {
        NSApplication* app = NSApplication.sharedApplication;
        AppDelegate* delegate = [[AppDelegate alloc] init];
        app.delegate = delegate;
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [app run];
    }
    return 0;
}

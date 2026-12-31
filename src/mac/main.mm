#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ServiceManagement/ServiceManagement.h>
#include <algorithm>
#include <memory>
#include <string>

#include "Bridge.h"
#include "MacDesktop.h"

namespace
{
NSString* const KeyCodeText = @"code";
NSString* const KeyAddress = @"address";
NSString* const KeySpeed = @"speed";
NSString* const KeySwapCtrl = @"ctrlAsCommand";
NSString* const KeyRunning = @"running";
constexpr CGFloat FieldWidth = 340;

// To be done: a Mac can only be the second computer for now. See docs/ADR/002_SharedCore.md.
class NoCapture final : public Capture
{
public:
    bool Start(HostInput& /*host*/) override { return false; }
    void Stop() override {}
    void GuestLeft(int32_t /*ratio*/) override {}
    [[nodiscard]] bool AnyButtonDown() const override { return false; }
    [[nodiscard]] bool CursorIsCaptured() const override { return false; }
    void Hold() override {}
    void Release(ScreenPoint /*p*/) override {}
};

std::wstring Wide(NSString* text)
{
    std::wstring out;
    for (NSUInteger i = 0; i < text.length; ++i) out += static_cast<wchar_t>([text characterAtIndex:i]);
    return out;
}

NSString* StatusText(Status status)
{
    switch (status)
    {
    case Status::Connecting: return @"Connecting...";
    case Status::Connected: return @"Connected.";
    case Status::WrongVersion: return @"Different InputHop versions. Install the same one on both computers.";
    case Status::WrongCode: return @"The codes on the two computers do not match.";
    case Status::HostNotFound: return @"No computer with this name. Try its IP address.";
    case Status::Unreachable:
        return @"No connection. Check the address, the firewall on the other computer, and System Settings > "
               @"Privacy & Security > Local Network.";
    default: return @"Stopped.";
    }
}

NSString* PingText(const PingStats& ping)
{
    if (!ping.count) return @"Ping: no reply in the last second";
    return [NSString stringWithFormat:@"Ping: %.1f ms. Average %.1f, maximum %.1f", ping.lastUs / 1000.0, ping.averageUs / 1000.0,
                                      ping.maxUs / 1000.0];
}
}

@interface AppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation AppDelegate {
    NSStatusItem* _statusItem;
    NSMenuItem* _menuStatus;
    NSMenuItem* _menuToggle;

    NSWindow* _window;
    NSTextField* _codeField;
    NSTextField* _addressField;
    NSTextField* _speedField;
    NSButton* _swapBox;
    NSButton* _loginBox;
    NSButton* _startButton;
    NSTextField* _statusLabel;
    NSTextField* _pingLabel;

    std::unique_ptr<MacDesktop> _desktop;
    NoCapture _capture;
    std::unique_ptr<Bridge> _bridge;
    BOOL _running;
    BOOL _connected;
    id<NSObject> _activity;
    NSTimer* _timer;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification
{
    (void)notification;
    _desktop = std::make_unique<MacDesktop>();
    __weak AppDelegate* weakSelf = self;
    // Called from the thread of the connection.
    _bridge = std::make_unique<Bridge>(*_desktop, _capture,
                                       [weakSelf](Status status)
                                       {
                                           dispatch_async(dispatch_get_main_queue(), ^{
                                             [weakSelf bridgeStatus:status];
                                           });
                                       });

    [self buildMainMenu];
    [self buildStatusItem];
    [self buildWindow];
    [self show:StatusText(Status::Stopped)];
    if ([NSUserDefaults.standardUserDefaults boolForKey:KeyRunning]) [self start];
    else [self showWindow];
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
    _menuToggle = [[NSMenuItem alloc] initWithTitle:@"Start" action:@selector(toggle) keyEquivalent:@""];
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

- (void)buildWindow
{
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    _codeField = [NSTextField textFieldWithString:[defaults stringForKey:KeyCodeText] ?: @""];
    _codeField.placeholderString = @"ABCD-EFGH-JKLM-NP";
    _addressField = [NSTextField textFieldWithString:[defaults stringForKey:KeyAddress] ?: @""];
    _addressField.placeholderString = @"192.168.1.10";
    const NSInteger speed = [defaults objectForKey:KeySpeed] ? [defaults integerForKey:KeySpeed] : 100;
    _speedField = [NSTextField textFieldWithString:[NSString stringWithFormat:@"%ld", static_cast<long>(speed)]];
    _swapBox = [NSButton checkboxWithTitle:@"Use Ctrl as Command (Ctrl+C copies)" target:nil action:nil];
    _swapBox.state = [defaults boolForKey:KeySwapCtrl] ? NSControlStateValueOn : NSControlStateValueOff;
    _loginBox = [NSButton checkboxWithTitle:@"Start at login" target:self action:@selector(toggleLogin)];
    [self updateLoginBox];
    _startButton = [NSButton buttonWithTitle:@"Start" target:self action:@selector(toggle)];
    _startButton.keyEquivalent = @"\r";
    _statusLabel = [NSTextField wrappingLabelWithString:@""];
    _statusLabel.preferredMaxLayoutWidth = FieldWidth;
    _pingLabel = [NSTextField labelWithString:@""];
    _pingLabel.textColor = NSColor.secondaryLabelColor;

    NSTextField* hint =
        [NSTextField wrappingLabelWithString:@"Ctrl+Alt+Home on the computer with the mouse switches it manually. "
                                             @"Closing the window leaves InputHop in the menu bar."];
    hint.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    hint.textColor = NSColor.secondaryLabelColor;
    hint.preferredMaxLayoutWidth = FieldWidth;

    NSStackView* speedRow = [NSStackView stackViewWithViews:@[ [NSTextField labelWithString:@"Cursor speed, %:"], _speedField ]];
    NSStackView* stack = [NSStackView stackViewWithViews:@[
        [NSTextField labelWithString:@"Pairing code from the computer with the mouse:"],
        _codeField,
        [NSTextField labelWithString:@"Address of the computer with the mouse:"],
        _addressField,
        speedRow,
        _swapBox,
        _loginBox,
        _startButton,
        _statusLabel,
        _pingLabel,
        hint,
    ]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 10;
    stack.edgeInsets = NSEdgeInsetsMake(20, 20, 20, 20);
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [_codeField.widthAnchor constraintEqualToConstant:FieldWidth],
        [_addressField.widthAnchor constraintEqualToConstant:FieldWidth],
        [_speedField.widthAnchor constraintEqualToConstant:60],
        [stack.widthAnchor constraintEqualToConstant:FieldWidth + 40],
    ]];

    const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    _window = [[NSWindow alloc] initWithContentRect:NSZeroRect styleMask:style backing:NSBackingStoreBuffered defer:NO];
    _window.title = @"InputHop";
    _window.releasedWhenClosed = NO;
    _window.contentView = stack;
    [_window setContentSize:stack.fittingSize];
    [_window center];
}

- (void)showWindow
{
    [NSApp activateIgnoringOtherApps:YES];
    [_window makeKeyAndOrderFront:nil];
}

- (void)show:(NSString*)status
{
    _statusLabel.stringValue = status;
    _menuStatus.title = status;
    _statusItem.button.toolTip = [@"InputHop: " stringByAppendingString:status];
    [_window setContentSize:_window.contentView.fittingSize];
}

- (void)updateControls
{
    for (NSControl* control in @[ _codeField, _addressField, _speedField, _swapBox ]) control.enabled = !_running;
    _startButton.title = _running ? @"Stop" : @"Start";
    _menuToggle.title = _startButton.title;
    _statusItem.button.appearsDisabled = !_running;
}

- (void)updateLoginBox
{
    const BOOL enabled = SMAppService.mainAppService.status == SMAppServiceStatusEnabled;
    _loginBox.state = enabled ? NSControlStateValueOn : NSControlStateValueOff;
}

- (void)toggleLogin
{
    NSError* error = nil;
    SMAppService* service = SMAppService.mainAppService;
    const BOOL ok = _loginBox.state == NSControlStateValueOn ? [service registerAndReturnError:&error]
                                                             : [service unregisterAndReturnError:&error];
    if (!ok && error) [[NSAlert alertWithError:error] runModal];
    [self updateLoginBox];
}

// MARK: Connection

- (void)toggle
{
    if (!_running) return [self start];
    [self halt];
    [NSUserDefaults.standardUserDefaults setBool:NO forKey:KeyRunning];
    [self show:StatusText(Status::Stopped)];
}

- (void)start
{
    Settings settings;
    settings.isHost = false;
    settings.code = Wide(_codeField.stringValue);
    NSString* address =
        [_addressField.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    settings.address = Wide(address);
    const std::string code = NormalizePairingCode(settings.code);
    if (code.empty())
        return [self refuse:@"Enter the pairing code from the computer with the mouse: 14 letters and digits. "
                            @"If the code there is shorter, update InputHop on that computer."
                      field:_codeField];
    if (settings.address.empty()) return [self refuse:@"Enter the address of the computer with the mouse." field:_addressField];
    const int entered = _speedField.intValue;
    settings.speedPercent = entered ? std::clamp(entered, 10, 500) : 100;
    _speedField.stringValue = [NSString stringWithFormat:@"%d", settings.speedPercent];
    settings.swapCtrlAndWin = _swapBox.state == NSControlStateValueOn;

    Key256 master;
    if (!DeriveMasterKey(code, master)) return [self refuse:@"Not enough memory to start." field:_codeField];

    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    [defaults setObject:_codeField.stringValue forKey:KeyCodeText];
    [defaults setObject:address forKey:KeyAddress];
    [defaults setInteger:settings.speedPercent forKey:KeySpeed];
    [defaults setBool:settings.swapCtrlAndWin forKey:KeySwapCtrl];
    [defaults setBool:YES forKey:KeyRunning];

    _running = YES;
    [self updateControls];
    // Otherwise macOS slows a background program down, and the cursor stutters.
    _activity = [NSProcessInfo.processInfo
        beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                          reason:@"Replaying the mouse and keyboard"];

    // Without the permission the cursor would leave the first computer and get stuck here.
    NSDictionary* prompt = @{(__bridge NSString*)kAXTrustedCheckOptionPrompt : @YES};
    if (AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)prompt)) return [self connect:settings key:master];
    [self show:@"Allow InputHop in System Settings > Privacy & Security > Accessibility."];
    __weak AppDelegate* weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:1
                                             repeats:YES
                                               block:^(NSTimer* timer) {
                                                 (void)timer;
                                                 if (AXIsProcessTrusted()) [weakSelf connect:settings key:master];
                                               }];
}

- (void)refuse:(NSString*)text field:(NSTextField*)field
{
    [self show:text];
    [self showWindow];
    [_window makeFirstResponder:field];
}

- (void)connect:(const Settings&)settings key:(const Key256&)master
{
    [_timer invalidate];
    _bridge->Start(settings, master);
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
    _pingLabel.stringValue = @"";
    [self updateControls];
}

- (void)bridgeStatus:(Status)status
{
    // Reported before Stop, but arrived after it.
    if (!_running) return;
    _connected = status == Status::Connected;
    _pingLabel.stringValue = @"";
    [self show:StatusText(status)];
}

- (void)showPing
{
    if (_connected) _pingLabel.stringValue = PingText(_bridge->TakePing());
}

@end

int main()
{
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

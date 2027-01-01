#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ServiceManagement/ServiceManagement.h>
#include <memory>
#include <string>

#include "Bridge.h"
#include "MacDesktop.h"
#include "MacUpdates.h"
#include "Texts.h"

namespace
{
NSString* const KeyRunning = @"running";
constexpr CGFloat FieldWidth = 340;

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

std::wstring Wide(NSString* text)
{
    NSData* data = [text dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
    return {static_cast<const wchar_t*>(data.bytes), data.length / sizeof(wchar_t)};
}

NSString* FromWide(const std::wstring& text)
{
    return [[NSString alloc] initWithBytes:text.data()
                                    length:text.size() * sizeof(wchar_t)
                                  encoding:NSUTF32LittleEndianStringEncoding];
}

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
}

@interface AppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@end

@implementation AppDelegate {
    NSStatusItem* _statusItem;
    NSMenuItem* _menuStatus;
    NSMenuItem* _menuToggle;

    NSWindow* _window;
    NSTextField* _codeField;
    NSTextField* _addressField;
    NSButton* _startButton;
    NSTextField* _statusLabel;
    NSTextField* _pingLabel;
    NSTextField* _updateLabel;
    NSButton* _updateButton;

    NSWindow* _settingsWindow;
    NSTextField* _speedField;
    NSButton* _swapBox;
    NSButton* _loginBox;
    NSButton* _updatesBox;
    NSPopUpButton* _channelList;

    PreferencesStore _store;
    std::unique_ptr<MacDesktop> _desktop;
    NoCapture _capture;
    std::unique_ptr<Bridge> _bridge;
    std::unique_ptr<MacUpdates> _updates;
    std::unique_ptr<Updater> _updater;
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
    _bridge = std::make_unique<Bridge>(
        *_desktop, _capture,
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

    [self buildMainMenu];
    [self buildStatusItem];
    [self buildWindow];
    [self buildSettingsWindow];
    [self show:StatusLine(Status::Stopped)];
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

- (NSWindow*)windowWithTitle:(NSString*)title views:(NSArray<NSView*>*)views
{
    NSStackView* stack = [NSStackView stackViewWithViews:views];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 10;
    stack.edgeInsets = NSEdgeInsetsMake(20, 20, 20, 20);
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [stack.widthAnchor constraintEqualToConstant:FieldWidth + 40].active = YES;

    const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSZeroRect styleMask:style backing:NSBackingStoreBuffered defer:NO];
    window.title = title;
    window.releasedWhenClosed = NO;
    window.contentView = stack;
    [window setContentSize:stack.fittingSize];
    [window center];
    return window;
}

- (void)buildWindow
{
    const Settings settings = [self settings];
    _codeField = [NSTextField textFieldWithString:FromWide(settings.code)];
    _codeField.placeholderString = @"ABCD-EFGH-JKLM-NP";
    _addressField = [NSTextField textFieldWithString:FromWide(settings.address)];
    _addressField.placeholderString = @"192.168.1.10";
    _startButton = [NSButton buttonWithTitle:FromWide(StartText(false, false)) target:self action:@selector(toggle)];
    _startButton.keyEquivalent = @"\r";
    NSButton* settingsButton = [NSButton buttonWithTitle:@"Settings..." target:self action:@selector(showSettings)];
    _statusLabel = [NSTextField wrappingLabelWithString:@""];
    _statusLabel.preferredMaxLayoutWidth = FieldWidth;
    _pingLabel = [NSTextField labelWithString:@""];
    _pingLabel.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    _pingLabel.textColor = NSColor.secondaryLabelColor;

    _updateLabel = [NSTextField wrappingLabelWithString:@""];
    _updateLabel.preferredMaxLayoutWidth = FieldWidth;
    _updateButton = [NSButton buttonWithTitle:@"" target:self action:@selector(update)];

    NSTextField* hint = [NSTextField
        wrappingLabelWithString:@"The host is the computer with the mouse. Ctrl+Alt+Home there switches between the computers. "
                                @"Closing the window leaves InputHop in the menu bar."];
    hint.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    hint.textColor = NSColor.secondaryLabelColor;
    hint.preferredMaxLayoutWidth = FieldWidth;

    [NSLayoutConstraint activateConstraints:@[
        [_codeField.widthAnchor constraintEqualToConstant:FieldWidth],
        [_addressField.widthAnchor constraintEqualToConstant:FieldWidth],
    ]];
    _window = [self windowWithTitle:FromWide(TitleText(false))
                              views:@[
                                  [NSTextField labelWithString:@"Pairing code from the host:"],
                                  _codeField,
                                  [NSTextField labelWithString:@"Input host ID or IP:"],
                                  _addressField,
                                  [NSStackView stackViewWithViews:@[ _startButton, settingsButton ]],
                                  _statusLabel,
                                  _pingLabel,
                                  _updateLabel,
                                  _updateButton,
                                  hint,
                              ]];
}

// The role and the side are not here: they matter only on the computer with the mouse.
- (void)buildSettingsWindow
{
    const Settings settings = [self settings];
    _speedField = [NSTextField textFieldWithString:FromWide(std::to_wstring(settings.speedPercent))];
    _speedField.target = self;
    _speedField.action = @selector(applySettings);
    // Not only on Enter, but also when the cursor leaves the field.
    [_speedField.cell setSendsActionOnEndEditing:YES];
    [_speedField.widthAnchor constraintEqualToConstant:60].active = YES;
    _swapBox = [NSButton checkboxWithTitle:@"Use Ctrl as Command (Ctrl+C copies)" target:self action:@selector(applySettings)];
    _swapBox.state = settings.swapCtrlAndWin ? NSControlStateValueOn : NSControlStateValueOff;
    _loginBox = [NSButton checkboxWithTitle:@"Start at login" target:self action:@selector(toggleLogin)];

    _updatesBox = [NSButton checkboxWithTitle:FromWide(CheckUpdatesText) target:self action:@selector(applySettings)];
    _updatesBox.state = settings.checkUpdates ? NSControlStateValueOn : NSControlStateValueOff;
    _channelList = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (const wchar_t* name : ChannelNames) [_channelList addItemWithTitle:FromWide(name)];
    [_channelList selectItemAtIndex:settings.testChannel];
    _channelList.target = self;
    _channelList.action = @selector(chooseChannel);

    NSTextField* speedLabel = [NSTextField labelWithString:@"Cursor speed, %:"];
    NSTextField* channelLabel = [NSTextField labelWithString:FromWide(ChannelText)];
    _settingsWindow = [self windowWithTitle:@"InputHop settings"
                                      views:@[
                                          [NSStackView stackViewWithViews:@[ speedLabel, _speedField ]],
                                          _swapBox,
                                          _loginBox,
                                          _updatesBox,
                                          [NSStackView stackViewWithViews:@[ channelLabel, _channelList ]],
                                      ]];
    _settingsWindow.delegate = self;
}

- (void)chooseChannel
{
    _updater->SetChannel(_channelList.indexOfSelectedItem == 1);
}

- (void)showSettings
{
    [self updateLoginBox];
    [_settingsWindow makeKeyAndOrderFront:nil];
}

// The settings window was closed or left: take over the speed that is still being typed.
- (void)windowDidResignKey:(NSNotification*)notification
{
    (void)notification;
    [_settingsWindow makeFirstResponder:nil];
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
    for (NSControl* control in @[ _codeField, _addressField ]) control.enabled = !_running;
    _startButton.title = FromWide(StartText(false, _running));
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

// MARK: Settings

- (Settings)settings
{
    Settings settings = LoadSettings(_store);
    settings.isHost = false; // See NoCapture.
    return settings;
}

- (void)applySettings
{
    Settings settings = [self settings];
    settings.speedPercent = ParseSpeed(Wide(_speedField.stringValue), settings.speedPercent);
    settings.swapCtrlAndWin = _swapBox.state == NSControlStateValueOn;
    settings.checkUpdates = _updatesBox.state == NSControlStateValueOn;
    SaveSettings(_store, settings);
    _bridge->Update(settings);
    _updater->Look();
    _speedField.stringValue = FromWide(std::to_wstring(settings.speedPercent));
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
}

- (void)showUpdate
{
    // Also called while the updater is being made.
    if (!_updater) return;
    const UpdateView view = _updater->View();
    _window.title = FromWide(TitleText(view.test));
    _updateLabel.hidden = _updateButton.hidden = view.button.empty();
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
    [self show:StatusLine(Status::Stopped)];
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
    [self show:@"Allow InputHop in System Settings > Privacy & Security > Accessibility."];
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
    [self show:text];
    [self showWindow];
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
    _pingLabel.stringValue = @"";
    [self updateControls];
}

- (void)bridgeStatus:(Status)status
{
    // Reported before Stop, but arrived after it.
    if (!_running) return;
    _connected = status == Status::Connected;
    // Also with another protocol: then the host is updated next.
    if (_connected || status == Status::WrongVersion) _updater->Works();
    _pingLabel.stringValue = @"";
    [self show:StatusLine(status)];
}

- (void)showPing
{
    if (_connected) _pingLabel.stringValue = FromWide(PingText(_bridge->TakePing()));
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

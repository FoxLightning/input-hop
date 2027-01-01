#include "MacDesktop.h"

#import <AppKit/AppKit.h>
#include <Carbon/Carbon.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <IOKit/hidsystem/IOHIDParameter.h>
#include <IOKit/hidsystem/IOHIDShared.h>
#include <IOKit/hidsystem/IOHIDTypes.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

#include "MacKeys.h"

namespace
{
constexpr double WheelNotch = 120, LinesPerNotch = 3;
constexpr int32_t ClickSlop = 4;
constexpr uint64_t ScreensAgeMs = 500, OwnMoveAgeMs = 100, ActivityMs = 5000;

bool Contains(const ScreenRect& r, ScreenPoint p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }

long long Distance(const ScreenRect& r, ScreenPoint p)
{
    const long long dx = p.x - std::clamp(p.x, r.left, r.right - 1), dy = p.y - std::clamp(p.y, r.top, r.bottom - 1);
    return dx * dx + dy * dy;
}

std::vector<ScreenRect> ReadScreens()
{
    std::array<CGDirectDisplayID, 16> ids{};
    uint32_t count = 0;
    std::vector<ScreenRect> out;
    if (CGGetActiveDisplayList(static_cast<uint32_t>(ids.size()), ids.data(), &count) == kCGErrorSuccess)
    {
        for (uint32_t i = 0; i < count; ++i)
        {
            const CGRect r = CGDisplayBounds(ids[i]);
            const auto left = static_cast<int32_t>(r.origin.x), top = static_cast<int32_t>(r.origin.y);
            out.push_back({left, top, left + static_cast<int32_t>(r.size.width), top + static_cast<int32_t>(r.size.height)});
        }
    }
    if (out.empty()) out.push_back({0, 0, 1, 1});
    return out;
}
}

MacDesktop::MacDesktop(std::function<void(CGEventRef)> post)
    : m_post(std::move(post)), m_source(CGEventSourceCreate(kCGEventSourceStateHIDSystemState)),
      // On ISO keyboards macOS swaps the codes of the key under Esc and the key next to the left Shift.
      m_isoKeyboard(KBGetLayoutType(static_cast<SInt16>(LMGetKbdType())) == kKeyboardISO)
{
    // Otherwise the trackpad would freeze for a moment after every artificial event.
    if (m_source) CGEventSourceSetLocalEventsSuppressionInterval(m_source, 0);

    if (const io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kIOHIDSystemClass)))
    {
        IOServiceOpen(service, mach_task_self(), kIOHIDParamConnectType, &m_hidSystem);
        IOObjectRelease(service);
    }
}

MacDesktop::~MacDesktop()
{
    if (m_hidSystem) IOServiceClose(m_hidSystem);
    if (m_source) CFRelease(m_source);
}

// MARK: Screens

const std::vector<ScreenRect>& MacDesktop::Screens() const
{
    const uint64_t now = NowMs();
    if (m_screens.empty() || now - m_screensReadAt > ScreensAgeMs)
    {
        m_screens = ReadScreens();
        m_screensReadAt = now;
    }
    return m_screens;
}

ScreenRect MacDesktop::VirtualScreen() const
{
    const std::vector<ScreenRect>& screens = Screens();
    ScreenRect all = screens.front();
    for (const ScreenRect& r : screens)
    {
        all.left = std::min(all.left, r.left);
        all.top = std::min(all.top, r.top);
        all.right = std::max(all.right, r.right);
        all.bottom = std::max(all.bottom, r.bottom);
    }
    return all;
}

ScreenRect MacDesktop::MonitorRect(ScreenPoint p) const
{
    const std::vector<ScreenRect>& screens = Screens();
    return *std::min_element(screens.begin(), screens.end(),
                             [p](const ScreenRect& a, const ScreenRect& b) { return Distance(a, p) < Distance(b, p); });
}

bool MacDesktop::HasMonitor(ScreenPoint p) const
{
    const std::vector<ScreenRect>& screens = Screens();
    return std::any_of(screens.begin(), screens.end(), [p](const ScreenRect& r) { return Contains(r, p); });
}

void MacDesktop::ReadCursor(ScreenPoint& p) const
{
    CGEventRef event = CGEventCreate(nullptr);
    if (!event) return;
    const CGPoint at = CGEventGetLocation(event);
    CFRelease(event);
    p = {static_cast<int32_t>(std::floor(at.x)), static_cast<int32_t>(std::floor(at.y))};
}

uint64_t MacDesktop::NowMs() const { return static_cast<uint64_t>(NSProcessInfo.processInfo.systemUptime * 1000); }

// MARK: Mouse

void MacDesktop::MoveCursor(ScreenPoint p, int32_t dx, int32_t dy)
{
    m_position = p;
    m_movedAt = NowMs();
    // macOS has separate events for dragging.
    const int held = m_heldButtons.empty() ? -1 : m_heldButtons.front();
    const CGEventType type = held < 0  ? kCGEventMouseMoved
                           : held == 0 ? kCGEventLeftMouseDragged
                           : held == 1 ? kCGEventRightMouseDragged
                                       : kCGEventOtherMouseDragged;
    CGEventRef event =
        CGEventCreateMouseEvent(m_source, type, CGPointMake(p.x, p.y), static_cast<CGMouseButton>(std::max(held, 0)));
    if (!event) return;
    // Games and 3D editors read the movement, not the position.
    CGEventSetIntegerValueField(event, kCGMouseEventDeltaX, dx);
    CGEventSetIntegerValueField(event, kCGMouseEventDeltaY, dy);
    Send(event, HeldFlags());
}

void MacDesktop::PressButton(uint8_t index, bool down)
{
    const uint64_t now = NowMs();
    // The trackpad may have moved the cursor during the pause.
    if (now - m_movedAt > OwnMoveAgeMs) ReadCursor(m_position);

    std::erase(m_heldButtons, index);
    if (down)
    {
        m_heldButtons.push_back(index);
        // macOS does not count clicks of artificial events by itself.
        const auto interval = static_cast<uint64_t>(NSEvent.doubleClickInterval * 1000);
        const bool again = m_click.button == index && now - m_click.time <= interval
                        && std::abs(m_position.x - m_click.at.x) <= ClickSlop
                        && std::abs(m_position.y - m_click.at.y) <= ClickSlop;
        m_click = {index, now, m_position, again ? m_click.count + 1 : 1};
    }

    const CGEventType type = index == 0 ? (down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp)
                           : index == 1 ? (down ? kCGEventRightMouseDown : kCGEventRightMouseUp)
                                        : (down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp);
    CGEventRef event =
        CGEventCreateMouseEvent(m_source, type, CGPointMake(m_position.x, m_position.y), static_cast<CGMouseButton>(index));
    if (!event) return;
    CGEventSetIntegerValueField(event, kCGMouseEventButtonNumber, index);
    CGEventSetIntegerValueField(event, kCGMouseEventClickState, m_click.button == index ? m_click.count : 1);
    Send(event, HeldFlags());
}

void MacDesktop::TurnWheel(int32_t delta, bool horizontal)
{
    // Precise wheels send parts of a notch.
    (horizontal ? m_scrollRight : m_scrollUp) += delta / WheelNotch * LinesPerNotch;
    const double up = std::trunc(m_scrollUp), right = std::trunc(m_scrollRight);
    if (up == 0 && right == 0) return;
    m_scrollUp -= up;
    m_scrollRight -= right;
    const auto lines = [](double value) { return static_cast<int32_t>(std::clamp(value, -10000.0, 10000.0)); };
    Send(CGEventCreateScrollWheelEvent2(m_source, kCGScrollEventUnitLine, 2, lines(up), -lines(right), 0), HeldFlags());
}

// MARK: Keyboard

uint64_t MacDesktop::HeldFlags() const
{
    uint64_t flags = 0;
    for (const KeyUsage key : m_heldKeys) flags |= MacModifierFlags(MacKeyFromUsage(key));
    return flags;
}

void MacDesktop::PressKey(KeyUsage key, bool down)
{
    const bool wasHeld = std::find(m_heldKeys.begin(), m_heldKeys.end(), key) != m_heldKeys.end();
    const bool repeat = down && wasHeld;
    if (!down) std::erase(m_heldKeys, key);
    else if (!wasHeld) m_heldKeys.push_back(key);

    if (const int media = MacMediaKeyFromUsage(key); media != NoMacKey) return PressMediaKey(media, down, repeat);
    int code = MacKeyFromUsage(key);
    if (code == NoMacKey) return;
    if (code == MacCapsLock)
    {
        if (down && !repeat) ToggleCapsLock();
        return;
    }
    if (MacModifierFlags(code))
    {
        if (repeat) return;
        CGEventRef event = CGEventCreateKeyboardEvent(m_source, static_cast<CGKeyCode>(code), true);
        if (event) CGEventSetType(event, kCGEventFlagsChanged);
        return Send(event, HeldFlags());
    }

    const uint64_t flags = HeldFlags() | MacOwnFlags(code);
    if (m_isoKeyboard && (code == kVK_ANSI_Grave || code == kVK_ISO_Section))
        code = code == kVK_ANSI_Grave ? int{kVK_ISO_Section} : int{kVK_ANSI_Grave};
    CGEventRef event = CGEventCreateKeyboardEvent(m_source, static_cast<CGKeyCode>(code), down);
    if (event) CGEventSetIntegerValueField(event, kCGKeyboardEventAutorepeat, repeat ? 1 : 0);
    Send(event, flags);
}

void MacDesktop::PressMediaKey(int key, bool down, bool repeat)
{
    const NSInteger state = down ? 0xA : 0xB;
    NSEvent* event = [NSEvent otherEventWithType:NSEventTypeSystemDefined
                                        location:NSZeroPoint
                                   modifierFlags:static_cast<NSEventModifierFlags>(state << 8)
                                       timestamp:0
                                    windowNumber:0
                                         context:nil
                                         subtype:8 // NX_SUBTYPE_AUX_CONTROL_BUTTONS
                                           data1:key << 16 | state << 8 | (repeat ? 1 : 0)data2:-1];
    KeepAwake();
    if (event.CGEvent) m_post(event.CGEvent);
}

void MacDesktop::ReadCapsLock() { IOHIDGetModifierLockState(m_hidSystem, kIOHIDCapsLockState, &m_capsLock); }

void MacDesktop::ToggleCapsLock()
{
    ReadCapsLock();
    IOHIDSetModifierLockState(m_hidSystem, kIOHIDCapsLockState, !m_capsLock);
}

// MARK: Sending

void MacDesktop::Send(CGEventRef event, uint64_t flags)
{
    if (!event) return;
    KeepAwake();
    const CGEventType type = CGEventGetType(event);
    if (type == kCGEventKeyDown || type == kCGEventKeyUp || type == kCGEventFlagsChanged) ReadCapsLock();
    if (m_capsLock) flags |= kCGEventFlagMaskAlphaShift;
    CGEventSetFlags(event, static_cast<CGEventFlags>(flags));
    m_post(event);
    CFRelease(event);
}

// Artificial events do not wake the display.
void MacDesktop::KeepAwake()
{
    const uint64_t now = NowMs();
    if (m_lastActivity && now - m_lastActivity <= ActivityMs) return;
    m_lastActivity = now;
    IOPMAssertionDeclareUserActivity(CFSTR("InputHop"), kIOPMUserActiveLocal, &m_activity);
}

#pragma once
#include <ApplicationServices/ApplicationServices.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <functional>
#include <vector>

#include "Desktop.h"

// Sends artificial input to macOS. Needs the Accessibility permission, otherwise macOS silently drops the events.
// Create it on the main thread, then use it from one thread at a time.
class MacDesktop final : public Desktop
{
public:
    // The tests look at the events instead of posting them.
    explicit MacDesktop(std::function<void(CGEventRef)> post = [](CGEventRef event) { CGEventPost(kCGHIDEventTap, event); });
    ~MacDesktop() override;

    [[nodiscard]] ScreenRect VirtualScreen() const override;
    [[nodiscard]] ScreenRect MonitorRect(ScreenPoint p) const override;
    [[nodiscard]] bool HasMonitor(ScreenPoint p) const override;
    void ReadCursor(ScreenPoint& p) const override;
    [[nodiscard]] uint64_t NowMs() const override;

    void MoveCursor(ScreenPoint p, int32_t dx, int32_t dy) override;
    void PressButton(uint8_t index, bool down) override;
    void TurnWheel(int32_t delta, bool horizontal) override;
    void PressKey(KeyUsage key, bool down) override;

private:
    // Never empty.
    const std::vector<ScreenRect>& Screens() const;
    [[nodiscard]] uint64_t HeldFlags() const;
    void PressMediaKey(int key, bool down, bool repeat);
    void ToggleCapsLock();
    void ReadCapsLock();
    void KeepAwake();
    // Takes the event over. It may be null.
    void Send(CGEventRef event, uint64_t flags);

    std::function<void(CGEventRef)> m_post;
    CGEventSourceRef m_source = nullptr;
    io_connect_t m_hidSystem = 0;
    IOPMAssertionID m_activity = 0;
    uint64_t m_lastActivity = 0;
    bool m_isoKeyboard = false;
    bool m_capsLock = false;

    mutable std::vector<ScreenRect> m_screens;
    mutable uint64_t m_screensReadAt = 0;

    ScreenPoint m_position{};
    uint64_t m_movedAt = 0;
    std::vector<uint8_t> m_heldButtons;
    std::vector<KeyUsage> m_heldKeys;
    double m_scrollUp = 0, m_scrollRight = 0;

    struct
    {
        int button = -1;
        uint64_t time = 0;
        ScreenPoint at{};
        int count = 0;
    } m_click;
};

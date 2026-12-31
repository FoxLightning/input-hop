#include "CapturedInput.h"

#include <linux/input-event-codes.h>
#include <cmath>

#include "LinuxKeys.h"

namespace
{
// A touchpad scrolls by pixels. KDE and GTK move this many pixels for a notch of a wheel.
constexpr double PixelsPerNotch = 15, WheelNotch = 120;

int32_t TakeWhole(double& rest, double more)
{
    rest += more;
    const double whole = std::trunc(rest);
    rest -= whole;
    return static_cast<int32_t>(whole);
}

// ButtonCount if InputHop does not know the button.
uint8_t ButtonIndex(uint32_t code)
{
    switch (code)
    {
    case BTN_LEFT: return 0;
    case BTN_RIGHT: return 1;
    case BTN_MIDDLE: return 2;
    case BTN_SIDE: return 3;
    case BTN_EXTRA: return 4;
    default: return ButtonCount;
    }
}
}

bool CapturedInput::Connect(int fd)
{
    m_ei = ConnectEi(ei_new_receiver(nullptr), fd);
    return m_ei != nullptr;
}

bool CapturedInput::Dispatch(HostInput* host)
{
    if (!m_ei) return false;
    ei_dispatch(m_ei.get());
    while (const EiEvent event{ei_get_event(m_ei.get())})
    {
        switch (ei_event_get_type(event.get()))
        {
        case EI_EVENT_SEAT_ADDED: BindMouseAndKeyboard(ei_event_get_seat(event.get())); break;
        case EI_EVENT_DEVICE_START_EMULATING: m_restX = m_restY = m_restRight = m_restDown = 0; break;
        case EI_EVENT_DISCONNECT: return false;
        default:
            if (host && host->Remote()) Pass(event.get(), *host);
        }
    }
    return true;
}

void CapturedInput::Pass(ei_event* event, HostInput& host)
{
    switch (ei_event_get_type(event))
    {
    case EI_EVENT_POINTER_MOTION:
    {
        const int32_t dx = TakeWhole(m_restX, ei_event_pointer_get_dx(event));
        const int32_t dy = TakeWhole(m_restY, ei_event_pointer_get_dy(event));
        host.Move(dx, dy);
        break;
    }
    case EI_EVENT_BUTTON_BUTTON:
        if (const uint8_t index = ButtonIndex(ei_event_button_get_button(event)); index < ButtonCount)
            host.Button(index, ei_event_button_get_is_press(event));
        break;
    case EI_EVENT_SCROLL_DISCRETE:
        Scroll(ei_event_scroll_get_discrete_dx(event), ei_event_scroll_get_discrete_dy(event), host);
        break;
    case EI_EVENT_SCROLL_DELTA:
        Scroll(ei_event_scroll_get_dx(event) / PixelsPerNotch * WheelNotch,
               ei_event_scroll_get_dy(event) / PixelsPerNotch * WheelNotch, host);
        break;
    case EI_EVENT_KEYBOARD_KEY:
    {
        const KeyUsage key = UsageFromLinux(ei_event_keyboard_get_key(event));
        if (host.Key(key, ei_event_keyboard_get_key_is_press(event))) host.Toggle();
        break;
    }
    default: break;
    }
}

void CapturedInput::Scroll(double right, double down, HostInput& host)
{
    // In the messages up is positive.
    if (const int32_t delta = TakeWhole(m_restDown, down)) host.Wheel(-delta, false);
    if (const int32_t delta = TakeWhole(m_restRight, right)) host.Wheel(delta, true);
}

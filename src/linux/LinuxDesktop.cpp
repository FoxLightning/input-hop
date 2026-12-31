#include "LinuxDesktop.h"

#include <linux/input-event-codes.h>
#include <algorithm>
#include <chrono>
#include <utility>

#include "LinuxKeys.h"

namespace
{
constexpr ei_device_capability Capabilities[] = {EI_DEVICE_CAP_POINTER, EI_DEVICE_CAP_POINTER_ABSOLUTE, EI_DEVICE_CAP_BUTTON,
                                                 EI_DEVICE_CAP_SCROLL, EI_DEVICE_CAP_KEYBOARD};

bool Contains(const ScreenRect& r, ScreenPoint p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }

long long Distance(const ScreenRect& r, ScreenPoint p)
{
    const long long dx = p.x - std::clamp(p.x, r.left, r.right - 1), dy = p.y - std::clamp(p.y, r.top, r.bottom - 1);
    return dx * dx + dy * dy;
}

std::vector<ScreenRect> ReadScreens(ei_device* device)
{
    std::vector<ScreenRect> out;
    for (size_t i = 0; ei_region* r = ei_device_get_region(device, i); ++i)
    {
        const auto left = static_cast<int32_t>(ei_region_get_x(r)), top = static_cast<int32_t>(ei_region_get_y(r));
        const auto width = static_cast<int32_t>(ei_region_get_width(r)), height = static_cast<int32_t>(ei_region_get_height(r));
        out.push_back({left, top, left + width, top + height});
    }
    return out;
}
}

bool LinuxDesktop::Connect(int fd)
{
    Disconnect();
    const std::scoped_lock lock(m_mutex);
    m_ei = ConnectEi(ei_new_sender(nullptr), fd);
    return m_ei != nullptr;
}

void LinuxDesktop::Disconnect()
{
    const std::scoped_lock lock(m_mutex);
    for (EiDevice& device : m_devices) device.reset();
    m_heldKeys.clear();
    m_ei.reset();
}

int LinuxDesktop::Descriptor() const
{
    const std::scoped_lock lock(m_mutex);
    return m_ei ? ei_get_fd(m_ei.get()) : -1;
}

bool LinuxDesktop::Dispatch()
{
    const std::scoped_lock lock(m_mutex);
    if (!m_ei) return false;
    ei_dispatch(m_ei.get());
    while (const EiEvent event{ei_get_event(m_ei.get())})
    {
        switch (ei_event_get_type(event.get()))
        {
        case EI_EVENT_SEAT_ADDED: BindMouseAndKeyboard(ei_event_get_seat(event.get())); break;
        case EI_EVENT_DEVICE_RESUMED: Add(ei_event_get_device(event.get())); break;
        case EI_EVENT_DEVICE_PAUSED:
        case EI_EVENT_DEVICE_REMOVED: Remove(ei_event_get_device(event.get())); break;
        case EI_EVENT_DISCONNECT: return false;
        default: break;
        }
    }
    return true;
}

// Also called with new screens: then the desktop takes the device back and gives another one.
void LinuxDesktop::Add(ei_device* device)
{
    ei_device_start_emulating(device, ++m_sequence);
    for (size_t role = 0; role < RoleCount; ++role)
        if (!m_devices[role] && ei_device_has_capability(device, Capabilities[role]))
            m_devices[role].reset(ei_device_ref(device));

    if (m_devices[Position].get() != device) return;
    if (std::vector<ScreenRect> screens = ReadScreens(device); !screens.empty()) m_screens = std::move(screens);
}

// The held keys stay in the list: KDE keeps them pressed on the next keyboard, so they still have to be released.
void LinuxDesktop::Remove(ei_device* device)
{
    for (EiDevice& d : m_devices)
        if (d.get() == device) d.reset();
}

bool LinuxDesktop::Ready() const
{
    const std::scoped_lock lock(m_mutex);
    return m_devices[Position] && m_devices[Buttons] && m_devices[Wheel] && m_devices[Keyboard];
}

void LinuxDesktop::SetScreens(std::vector<ScreenRect> screens)
{
    const std::scoped_lock lock(m_mutex);
    if (!screens.empty()) m_screens = std::move(screens);
}

ScreenRect LinuxDesktop::VirtualScreen() const
{
    const std::scoped_lock lock(m_mutex);
    ScreenRect all = m_screens.front();
    for (const ScreenRect& r : m_screens)
    {
        all.left = std::min(all.left, r.left);
        all.top = std::min(all.top, r.top);
        all.right = std::max(all.right, r.right);
        all.bottom = std::max(all.bottom, r.bottom);
    }
    return all;
}

ScreenRect LinuxDesktop::MonitorRect(ScreenPoint p) const
{
    const std::scoped_lock lock(m_mutex);
    return *std::ranges::min_element(m_screens, {}, [p](const ScreenRect& r) { return Distance(r, p); });
}

bool LinuxDesktop::HasMonitor(ScreenPoint p) const
{
    const std::scoped_lock lock(m_mutex);
    return std::ranges::any_of(m_screens, [p](const ScreenRect& r) { return Contains(r, p); });
}

uint64_t LinuxDesktop::NowMs() const
{
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// The desktop handles the events when the whole group has arrived.
void LinuxDesktop::EndEvent(Role role) { ei_device_frame(m_devices[role].get(), ei_now(m_ei.get())); }

void LinuxDesktop::MoveCursor(ScreenPoint p, int32_t dx, int32_t dy)
{
    const std::scoped_lock lock(m_mutex);
    // Games that hold the mouse need the movement: KDE does not tell them about a new position.
    if (m_devices[Movement] && (dx || dy))
    {
        ei_device_pointer_motion(m_devices[Movement].get(), dx, dy);
        EndEvent(Movement);
    }
    // The desktop may have moved the cursor in its own way, for example slower between two monitors.
    if (m_devices[Position])
    {
        ei_device_pointer_motion_absolute(m_devices[Position].get(), p.x, p.y);
        EndEvent(Position);
    }
}

void LinuxDesktop::PressButton(uint8_t index, bool down)
{
    static constexpr uint32_t Codes[ButtonCount] = {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA};
    const std::scoped_lock lock(m_mutex);
    if (!m_devices[Buttons] || index >= ButtonCount) return;
    ei_device_button_button(m_devices[Buttons].get(), Codes[index], down);
    EndEvent(Buttons);
}

void LinuxDesktop::TurnWheel(int32_t delta, bool horizontal)
{
    const std::scoped_lock lock(m_mutex);
    if (!m_devices[Wheel]) return;
    // Here a notch is 120 too, but down is positive.
    ei_device_scroll_discrete(m_devices[Wheel].get(), horizontal ? delta : 0, horizontal ? 0 : -delta);
    EndEvent(Wheel);
}

void LinuxDesktop::PressKey(KeyUsage key, bool down)
{
    const std::scoped_lock lock(m_mutex);
    const uint32_t code = LinuxFromUsage(key);
    if (!m_devices[Keyboard] || code == NoLinuxKey) return;
    // Programs repeat a held key by themselves.
    const bool held = std::ranges::find(m_heldKeys, code) != m_heldKeys.end();
    if (held == down) return;
    if (down) m_heldKeys.push_back(code);
    else std::erase(m_heldKeys, code);
    ei_device_keyboard_key(m_devices[Keyboard].get(), code, down);
    EndEvent(Keyboard);
}

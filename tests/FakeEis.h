#pragma once
#include <libeis.h>
#include <poll.h>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Desktop.h"

// The desktop's end of the connection, as in KDE: gives a mouse, an absolute mouse and a keyboard to whoever connects.
// Writes down the input that it gets, and sends input like the InputCapture portal.
class FakeEis
{
public:
    std::vector<ScreenRect> screens{{0, 0, 1000, 800}};
    eis_device* mouse = nullptr;
    eis_device* keyboard = nullptr;

    FakeEis() { eis_setup_backend_fd(m_eis); }
    ~FakeEis()
    {
        TakeDevices();
        if (m_seat) eis_seat_unref(m_seat);
        eis_unref(m_eis);
    }
    FakeEis(const FakeEis&) = delete;
    FakeEis& operator=(const FakeEis&) = delete;

    // For the program's end. It takes the descriptor over.
    int Connect() { return eis_backend_fd_add_client(m_eis); }
    std::vector<std::string> Take() { return std::exchange(m_log, {}); }

    void Dispatch()
    {
        eis_dispatch(m_eis);
        while (eis_event* event = eis_get_event(m_eis))
        {
            Handle(event);
            eis_event_unref(event);
        }
    }

    void Disconnect() { eis_client_disconnect(m_client); }

    void TakeDevices()
    {
        for (eis_device** device : {&mouse, &m_absolute, &keyboard})
        {
            if (!*device) continue;
            eis_device_remove(*device);
            eis_device_unref(std::exchange(*device, nullptr));
        }
    }

    void GiveDevices()
    {
        mouse = Give({EIS_DEVICE_CAP_POINTER, EIS_DEVICE_CAP_BUTTON, EIS_DEVICE_CAP_SCROLL});
        m_absolute = Give({EIS_DEVICE_CAP_POINTER_ABSOLUTE, EIS_DEVICE_CAP_BUTTON, EIS_DEVICE_CAP_SCROLL});
        keyboard = Give({EIS_DEVICE_CAP_KEYBOARD});
    }

private:
    eis_device* Give(const std::vector<eis_device_capability>& capabilities)
    {
        eis_device* device = eis_seat_new_device(m_seat);
        for (const eis_device_capability capability : capabilities) eis_device_configure_capability(device, capability);
        if (capabilities.front() == EIS_DEVICE_CAP_POINTER_ABSOLUTE)
        {
            for (const ScreenRect& s : screens)
            {
                eis_region* region = eis_device_new_region(device);
                eis_region_set_offset(region, static_cast<uint32_t>(s.left), static_cast<uint32_t>(s.top));
                eis_region_set_size(region, static_cast<uint32_t>(s.right - s.left), static_cast<uint32_t>(s.bottom - s.top));
                eis_region_add(region);
                eis_region_unref(region);
            }
        }
        eis_device_add(device);
        eis_device_resume(device);
        return device;
    }

    void Handle(eis_event* event)
    {
        switch (eis_event_get_type(event))
        {
        case EIS_EVENT_CLIENT_CONNECT:
            m_client = eis_event_get_client(event);
            eis_client_connect(m_client);
            m_seat = eis_client_new_seat(m_client, "seat");
            for (const auto capability : {EIS_DEVICE_CAP_POINTER, EIS_DEVICE_CAP_POINTER_ABSOLUTE, EIS_DEVICE_CAP_BUTTON,
                                          EIS_DEVICE_CAP_SCROLL, EIS_DEVICE_CAP_KEYBOARD})
                eis_seat_configure_capability(m_seat, capability);
            eis_seat_add(m_seat);
            break;
        case EIS_EVENT_SEAT_BIND:
            if (eis_event_seat_has_capability(event, EIS_DEVICE_CAP_POINTER)) GiveDevices();
            break;
        case EIS_EVENT_POINTER_MOTION: Log("by %g,%g", eis_event_pointer_get_dx(event), eis_event_pointer_get_dy(event)); break;
        case EIS_EVENT_POINTER_MOTION_ABSOLUTE:
            Log("to %g,%g", eis_event_pointer_get_absolute_x(event), eis_event_pointer_get_absolute_y(event));
            break;
        case EIS_EVENT_BUTTON_BUTTON:
            Log("button %g %g", eis_event_button_get_button(event), eis_event_button_get_is_press(event));
            break;
        case EIS_EVENT_SCROLL_DISCRETE:
            Log("scroll %g,%g", eis_event_scroll_get_discrete_dx(event), eis_event_scroll_get_discrete_dy(event));
            break;
        case EIS_EVENT_KEYBOARD_KEY:
            Log("key %g %g", eis_event_keyboard_get_key(event), eis_event_keyboard_get_key_is_press(event));
            break;
        default: break;
        }
    }

    void Log(const char* format, double a, double b)
    {
        char text[64];
        std::snprintf(text, sizeof(text), format, a, b);
        m_log.emplace_back(text);
    }

    eis* m_eis = eis_new(nullptr);
    eis_client* m_client = nullptr;
    eis_seat* m_seat = nullptr;
    eis_device* m_absolute = nullptr;
    std::vector<std::string> m_log;
};

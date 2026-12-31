#pragma once
#include <libei.h>
#include <memory>

// libei carries the mouse and keyboard between a program and the desktop, in both directions.
struct EiUnref
{
    void operator()(ei* context) const { ei_unref(context); }
    void operator()(ei_event* event) const { ei_event_unref(event); }
    void operator()(ei_device* device) const { ei_device_unref(device); }
    void operator()(ei_region* region) const { ei_region_unref(region); }
};
using EiContext = std::unique_ptr<ei, EiUnref>;
using EiEvent = std::unique_ptr<ei_event, EiUnref>;
using EiDevice = std::unique_ptr<ei_device, EiUnref>;

// Takes the descriptor over, also if it fails. context comes from ei_new_sender or ei_new_receiver.
inline EiContext ConnectEi(ei* context, int fd)
{
    EiContext connected(context);
    ei_configure_name(context, "InputHop");
    if (ei_setup_backend_fd(context, fd) != 0) connected.reset();
    return connected;
}

// Without touch: InputHop does not send it.
inline void BindMouseAndKeyboard(ei_seat* seat)
{
    ei_seat_bind_capabilities(seat, EI_DEVICE_CAP_POINTER, EI_DEVICE_CAP_POINTER_ABSOLUTE, EI_DEVICE_CAP_BUTTON,
                              EI_DEVICE_CAP_SCROLL, EI_DEVICE_CAP_KEYBOARD, nullptr);
}

#pragma once
#include "Ei.h"
#include "HostInput.h"

// Reads the caught mouse and keyboard from the desktop. The InputCapture portal gives the connection for it.
// Use it from one thread.
class CapturedInput
{
public:
    // Takes the descriptor over. False if it is not a connection to the desktop.
    bool Connect(int fd);
    // Can be read when there is something for Dispatch.
    [[nodiscard]] int Descriptor() const { return m_ei ? ei_get_fd(m_ei.get()) : -1; }
    // Passes the input on while the cursor is on the second computer. host may be null: then the input is thrown away.
    // False if the desktop has ended the connection.
    bool Dispatch(HostInput* host);

private:
    void Pass(ei_event* event, HostInput& host);
    void Scroll(double right, double down, HostInput& host);

    EiContext m_ei;
    // The desktop also reports parts of a pixel and of a wheel notch.
    double m_restX = 0, m_restY = 0, m_restRight = 0, m_restDown = 0;
};

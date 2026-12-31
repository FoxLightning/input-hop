#pragma once
#include <array>
#include <mutex>
#include <vector>

#include "Desktop.h"
#include "Ei.h"

// Sends artificial input to the desktop. The RemoteDesktop portal gives the connection for it, see RemoteControl.
// The computer with the mouse uses only the screens: they come from the InputCapture portal, see LinuxCapture.
// May be used from several threads.
class LinuxDesktop final : public Desktop
{
public:
    // Takes the descriptor over. False if it is not a connection to the desktop.
    bool Connect(int fd);
    void Disconnect();
    // Can be read when there is something for Dispatch.
    [[nodiscard]] int Descriptor() const;
    // Takes over what the desktop has sent. False if it has ended the connection.
    bool Dispatch();
    // The desktop gives the mouse and the keyboard one by one, a moment after Connect.
    [[nodiscard]] bool Ready() const;
    void SetScreens(std::vector<ScreenRect> screens);

    [[nodiscard]] ScreenRect VirtualScreen() const override;
    [[nodiscard]] ScreenRect MonitorRect(ScreenPoint p) const override;
    [[nodiscard]] bool HasMonitor(ScreenPoint p) const override;
    // Wayland does not tell where the cursor is.
    void ReadCursor(ScreenPoint& /*p*/) const override {}
    [[nodiscard]] uint64_t NowMs() const override;

    void MoveCursor(ScreenPoint p, int32_t dx, int32_t dy) override;
    void PressButton(uint8_t index, bool down) override;
    void TurnWheel(int32_t delta, bool horizontal) override;
    void PressKey(KeyUsage key, bool down) override;

private:
    enum Role { Movement, Position, Buttons, Wheel, Keyboard, RoleCount };

    void Add(ei_device* device);
    void Remove(ei_device* device);
    void EndEvent(Role role);

    mutable std::mutex m_mutex;
    std::vector<ScreenRect> m_screens{{0, 0, 1, 1}}; // Never empty.
    EiContext m_ei;
    // One device may have several roles. Empty while the desktop does not take input for the role.
    std::array<EiDevice, RoleCount> m_devices;
    uint32_t m_sequence = 0;
    std::vector<uint32_t> m_heldKeys;
};

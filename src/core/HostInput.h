#pragma once
#include <atomic>
#include <bitset>
#include <cstdint>
#include <functional>

#include "Desktop.h"
#include "Message.h"

class HostInput;

// Catches the mouse and keyboard. Every system has its own.
class Capture
{
public:
    Capture() = default;
    virtual ~Capture() = default;
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    // From now until Stop, host gets the events, always on the same thread. False if the system did not allow it.
    virtual bool Start(HostInput& host) = 0;
    virtual void Stop() = 0;
    // The cursor came back. Called on another thread: must lead to HostInput::Leave on the thread of the events.
    virtual void GuestLeft(int32_t ratio) = 0;

    // The rest is called by HostInput, on the thread of the events.
    [[nodiscard]] virtual bool AnyButtonDown() const = 0;
    // A game or an editor viewport holds the mouse.
    [[nodiscard]] virtual bool CursorIsCaptured() const = 0;
    // Hide the cursor and hide the input from this computer.
    virtual void Hold() = 0;
    // Give the input back and put the cursor at p.
    virtual void Release(Point p) = 0;
};

// Computer with the mouse: decides when the cursor goes to the second computer and sends the input there.
class HostInput
{
public:
    // post sends a message to the second computer. The side may change at any moment.
    HostInput(const Desktop& desktop, Capture& capture, std::function<void(const Msg&)> post, const std::atomic<Side>& side)
        : m_desktop(desktop), m_capture(capture), m_post(std::move(post)), m_side(side)
    {
    }

    // Is the cursor on the second computer?
    [[nodiscard]] bool Remote() const { return m_remote; }

    // The cursor at from tries to reach to. True if it has gone to the second computer.
    bool TryEnter(Point from, Point to);
    void Enter(int32_t ratio);
    void Leave(int32_t ratio);
    // When the connection ends: the cursor returns to where it left.
    void Reset() { Leave(m_ratio); }
    // Ctrl+Alt+Home.
    void Toggle();

    // The input, while the cursor is on the second computer.
    void Move(int32_t dx, int32_t dy);
    void Button(uint8_t index, bool down);
    void Wheel(int32_t delta, bool horizontal);
    // True if this is Ctrl+Alt+Home. It is not sent, and the caller must call Toggle, now or a little later.
    [[nodiscard]] bool Key(const KeyCode& key, bool down);

private:
    const Desktop& m_desktop;
    Capture& m_capture;
    std::function<void(const Msg&)> m_post;
    const std::atomic<Side>& m_side;
    bool m_remote = false;
    int32_t m_ratio = 0;
    std::bitset<256> m_sentKeys; // Virtual codes of the keys currently held on the second computer.
};

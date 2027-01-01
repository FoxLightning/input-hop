#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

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
    // Does the task on the thread of the events, in turn, and does not wait for it. For the other threads.
    // Drops it before Start and after Stop.
    virtual void Run(std::function<void()> task) = 0;

    // The rest is called by HostInput, on the thread of the events.
    // Where the cursor may leave. Before Start and after Stop it comes from the thread that calls those.
    virtual void SetSides(const std::vector<Side>& sides) = 0;
    [[nodiscard]] virtual bool AnyButtonDown() const = 0;
    // A game or an editor viewport holds the mouse.
    [[nodiscard]] virtual bool CursorIsCaptured() const = 0;
    // Hide the cursor and hide the input from this computer.
    virtual void Hold() = 0;
    // Give the input back and put the cursor at p.
    virtual void Release(ScreenPoint p) = 0;
};

// Together with Ctrl and Alt.
enum class Shortcut : uint8_t {
    None,
    Toggle,  // Home: back to this computer, or to the client that had the cursor last.
    Next,    // Page Down: to the next computer, round and round: this one, then the clients in their order.
    Previous // Page Up: the other way round.
};

// Computer with the mouse: decides to which client the cursor goes and sends the input there. A client stands at a side, one at
// each, or has no side (Manual): then only a shortcut leads there. A shortcut puts the cursor in the middle of the screen.
// Not for several threads at once: while the capture runs, everything here happens on the thread of the events.
class HostInput
{
public:
    struct Client
    {
        uint32_t connection = 0; // Must not repeat: then nothing that comes late from an old one can touch a new one.
        std::optional<Side> side;
        std::function<void(const Msg&)> post; // Sends a message to the client.
        ClientId id{};
        bool swapCtrlAndWin = false; // Ctrl works there as Win and the other way round.
    };

    // onActive: the cursor has gone to this connection, or came back: 0. Must not wait.
    HostInput(
        const Desktop& desktop, Capture& capture, std::function<void(uint32_t)> onActive = [](uint32_t) {})
        : m_desktop(desktop), m_capture(capture), m_onActive(std::move(onActive))
    {
    }

    // All who are there now, in the order for Next and Previous. If the cursor is on one who is not, it comes back.
    void SetClients(std::vector<Client> clients);

    // Is the cursor on a client?
    [[nodiscard]] bool Remote() const { return m_remote; }

    // The cursor at from tries to reach to. True if it has gone to a client.
    bool TryEnter(ScreenPoint from, ScreenPoint to);
    // False if nobody is at this side.
    bool Enter(Side side, int32_t ratio);
    // The client has returned the cursor. Changes nothing if the cursor is not there any more.
    void Leave(uint32_t connection, int32_t ratio);
    // When the capture ends: the cursor returns to where it left, and the client releases its keys.
    void Reset();
    void Toggle();
    void Do(Shortcut shortcut);

    // The input, while the cursor is on a client.
    void Move(int32_t dx, int32_t dy);
    void Button(uint8_t index, bool down);
    void Wheel(int32_t delta, bool horizontal);
    // A shortcut is not sent, and the caller must call Do, now or a little later. Also finds one when the cursor has just come
    // back and Ctrl and Alt are still held: then nothing is sent at all.
    [[nodiscard]] Shortcut Key(KeyUsage key, bool down);
    // A key that was pressed before the cursor left. It is not sent, but Ctrl and Alt still count for the next shortcut.
    void HeldBefore(KeyUsage key, bool down);

private:
    [[nodiscard]] const Client* Find(uint32_t connection) const;
    // ratio: the place along the edge. None: a shortcut leads there.
    void Go(const Client& client, std::optional<int32_t> ratio);
    void ComeBack();
    void Switch(bool forward);
    void Send(const Msg& msg);
    void SendLeave();
    void Return(ScreenPoint p);
    [[nodiscard]] bool Held(KeyUsage key) const;

    const Desktop& m_desktop;
    Capture& m_capture;
    std::function<void(uint32_t)> m_onActive;
    std::vector<Client> m_clients;
    bool m_remote = false;
    uint32_t m_last = 0; // The connection that has the cursor, or had it last.
    ClientId m_lastId{}; // Its computer, which may have connected once more.
    ScreenPoint m_left{}; // Where the cursor was when it left this computer.
    std::vector<KeyUsage> m_heldKeys; // On the client.
    KeyUsage m_shortcutKey = NoKey; // Still held.
    bool m_swapping = false; // For the client with the cursor, until it leaves: a key has to be released as the same key.
};

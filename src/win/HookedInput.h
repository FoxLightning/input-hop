#pragma once
#include <windows.h>
#include <set>
#include <utility>
#include <vector>

#include "HostInput.h"

// Decides who gets each event that the hooks catch: this computer, the second one or nobody.
// Use it from one thread.
class HookedInput
{
public:
    // What Windows knows at the moment of the event. The tests have an invented one.
    class State
    {
    public:
        State() = default;
        virtual ~State() = default;
        State(const State&) = delete;
        State& operator=(const State&) = delete;

        // False if Windows does not tell.
        virtual bool ReadCursor(POINT& p) const = 0;
        [[nodiscard]] virtual bool IsHeld(int virtualCode) const = 0;
        [[nodiscard]] virtual ULONGLONG NowMs() const = 0;
    };

    explicit HookedInput(const State& windows) noexcept : m_windows(windows) {}

    // Before the first event. The time of the last return stays: a late event may still be on its way.
    void Start(HostInput& host);

    // True if this computer must not get the event.
    [[nodiscard]] bool Mouse(WPARAM message, const MSLLHOOKSTRUCT& e);
    // The same. If there is a shortcut, the caller must call Do a little later, when the hook has returned.
    [[nodiscard]] bool Key(const KBDLLHOOKSTRUCT& e, Shortcut& shortcut);
    void Do(Shortcut shortcut);

    // The cursor leaves this computer. It will wait at park.
    void Hold(POINT park);
    [[nodiscard]] POINT Park() const { return m_park; }
    // The cursor comes back to p.
    void Release(POINT p);

private:
    void Move(POINT to);
    void ForgetReleasedKeys();

    const State& m_windows;
    HostInput* m_host = nullptr;
    POINT m_park{};
    POINT m_edge{};             // Where the cursor was before parking, or where it returned afterwards.
    bool m_parkSettled = false; // The first event calculated from the parking point has arrived.
    DWORD m_shortcutKey = 0;    // The key of the last shortcut that the hook has swallowed, while it is held.
    std::vector<std::pair<int, KeyUsage>> m_heldBefore; // Ctrl and Alt that were pressed before the cursor left.
    // Ctrl and Alt that are held, but were pressed on a client: Windows does not know it. Empty after a return through an edge.
    std::set<KeyUsage> m_unseen;
    ULONGLONG m_leftAt = 0;
};

#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "Copy.h"
#include "Net.h"

// On the host: knows which computer has the last copy, and tells the one with the cursor where to get it. The data itself does
// not come here. The host is one of the computers, with the number 0. For several threads at once.
class CopyRouter
{
public:
    static constexpr uint32_t Host = 0;

    struct Computer
    {
        uint32_t number = Host; // Of its connection.
        Ip4 address = 0;
        uint16_t port = 0; // Where it takes connections, 0: nowhere.
        bool active = false; // The cursor is there.
        bool paused = false; // Gives nothing and gets nothing.
        std::function<void(const Msg&)> post; // Must not wait and must not call the router.
    };

    // All who are there now. Can be called again and again: only what has changed is told.
    // True if the window has to show something new.
    bool SetComputers(const std::vector<Computer>& computers);
    // See Settings::textAhead. From the next offer on.
    void SetTextAhead(bool ahead) { m_textAhead = ahead; }
    // All computers hear about it with the next SetComputers, this one too.
    void SetLimits(const CopyLimits& limits) { m_limits = limits; }
    // A message from this computer. True if the window has to show something new.
    bool Handle(uint32_t from, const Msg& msg);
    [[nodiscard]] CopyState StateOf(uint32_t number) const;

private:
    struct Member
    {
        Computer computer;
        uint64_t offered = 0; // The ticket that it knows.
        uint64_t before = 0;  // The one that it knew until there was a newer copy.
        uint16_t port = 0; // Of the source, as it was told then.
        std::optional<CopyLimits> limits; // That it knows.
        std::chrono::steady_clock::time_point called = {}, calledBefore = {}; // When it has last called the source of each.
        CopyState state;
    };
    struct LastCopy
    {
        uint32_t from = Host;
        uint64_t ticket = 0;
        int32_t number = 0; // Of the computer with the copy, for it.
        CopyInfo info;
    };

    Member* Find(uint32_t number);
    void Forget();
    void TakeCopy(Member& from, const Msg& msg);
    void PassCall(Member& from, uint64_t ticket);
    void EndAll(Member& paused);
    void GiveTicket();
    void Offer();

    std::atomic<bool> m_textAhead{false};
    std::atomic<CopyLimits> m_limits{CopyLimits{}};
    mutable std::mutex m_mutex;
    std::vector<Member> m_members;
    std::optional<LastCopy> m_copy;
    // The one before. Somebody may have pasted it in that moment, and is only on the way.
    std::optional<LastCopy> m_late;
    std::chrono::steady_clock::time_point m_lateUntil;
    // From computers that SetComputers has not named yet: they have connected a moment ago.
    std::vector<std::pair<uint32_t, Msg>> m_early;
};

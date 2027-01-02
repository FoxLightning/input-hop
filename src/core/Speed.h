#pragma once
#include <chrono>
#include <cstdint>
#include <deque>

// How fast something comes. Networks and disks are never even, so it is the average of the last seconds, and there is a new number
// only once a second: otherwise nobody could read it. For one thread at a time.
class SpeedMeter
{
public:
    using Clock = std::chrono::steady_clock;
    // So many bytes have come just now.
    void Add(Clock::time_point now, uint64_t bytes);
    // In KB per second. 0: not known yet, or nothing has come for a while.
    [[nodiscard]] uint32_t Get(Clock::time_point now) const;

private:
    struct Sample
    {
        Clock::time_point at;
        uint64_t bytes = 0; // All until then.
    };
    std::deque<Sample> m_samples; // Not more than one a second.
    uint64_t m_bytes = 0;
    uint32_t m_speed = 0;
};

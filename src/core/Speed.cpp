#include "Speed.h"

#include <algorithm>

namespace
{
using namespace std::chrono_literals;

constexpr auto Interval = 1s, Window = 5s;
// Nothing has come for so long. What comes afterwards begins anew: the break must not count.
constexpr auto Silence = 5s;
}

void SpeedMeter::Add(Clock::time_point now, uint64_t bytes)
{
    if (!m_samples.empty() && now - m_samples.back().at > Silence) *this = {};
    m_bytes += bytes;
    if (!m_samples.empty() && now - m_samples.back().at < Interval) return;
    m_samples.push_back({now, m_bytes});
    while (m_samples.size() > 2 && now - m_samples[1].at >= Window) m_samples.pop_front();
    if (m_samples.size() < 2) return;
    const Sample& first = m_samples.front();
    const auto time = std::chrono::duration_cast<std::chrono::milliseconds>(now - first.at);
    const uint64_t speed = (m_bytes - first.bytes) * 1000 / 1024 / static_cast<uint64_t>(time.count());
    m_speed = static_cast<uint32_t>(std::min<uint64_t>(speed, INT32_MAX));
}

uint32_t SpeedMeter::Get(Clock::time_point now) const
{
    return m_samples.empty() || now - m_samples.back().at > Silence ? 0 : m_speed;
}

#include "Speed.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>

namespace
{
using namespace std::chrono_literals;

constexpr uint64_t Mb = 1 << 20;

class SpeedTest : public testing::Test
{
protected:
    // So much comes evenly, in blocks as in a transfer.
    void Run(std::chrono::milliseconds time, uint64_t bytesPerSecond)
    {
        constexpr auto Step = 50ms;
        for (auto end = now + time; now < end;)
        {
            now += Step;
            meter.Add(now, bytesPerSecond / (1s / Step));
        }
    }
    [[nodiscard]] uint32_t Get() const { return meter.Get(now); }

    SpeedMeter meter;
    SpeedMeter::Clock::time_point now{1h};
};

TEST_F(SpeedTest, IsNotKnownAtFirst)
{
    EXPECT_EQ(Get(), 0U);
    Run(900ms, 100 * Mb);
    EXPECT_EQ(Get(), 0U) << "too early for a good number";
    Run(200ms, 100 * Mb);
    EXPECT_EQ(Get(), 100U * 1024);
}

TEST_F(SpeedTest, FollowsWithinAFewSeconds)
{
    Run(20s, 100 * Mb);
    EXPECT_EQ(Get(), 100U * 1024);
    Run(2s, 20 * Mb);
    EXPECT_LT(Get(), 100U * 1024);
    EXPECT_GT(Get(), 20U * 1024);
    Run(5s, 20 * Mb);
    EXPECT_EQ(Get(), 20U * 1024);
}

// Otherwise nobody could read it.
TEST_F(SpeedTest, ChangesOnlyOnceASecond)
{
    Run(10s, 10 * Mb);
    int changes = 0;
    for (uint64_t i = 1; i <= 100; ++i)
    {
        const uint32_t before = Get();
        Run(50ms, (10 + i) * Mb);
        changes += Get() != before;
    }
    EXPECT_GE(changes, 4);
    EXPECT_LE(changes, 5);
}

TEST_F(SpeedTest, IsNotKnownWhenNothingComes)
{
    Run(10s, 100 * Mb);
    now += 2s;
    EXPECT_NE(Get(), 0U) << "a short break is none";
    now += 4s;
    EXPECT_EQ(Get(), 0U);
}

TEST_F(SpeedTest, ABreakDoesNotCount)
{
    Run(10s, 100 * Mb);
    now += 10min;
    Run(50ms, 50 * Mb);
    EXPECT_EQ(Get(), 0U);
    Run(1s, 50 * Mb);
    EXPECT_EQ(Get(), 50U * 1024);
}

TEST_F(SpeedTest, IsAlsoRightForVeryMuch)
{
    // More than 10,000 GB, and faster than any network.
    Run(1h, 4000 * Mb);
    EXPECT_EQ(Get(), 4000U * 1024);
    meter.Add(now += 1s, UINT64_MAX / 2000);
    EXPECT_EQ(Get(), static_cast<uint32_t>(INT32_MAX)) << "as much as a message can have";
}
}

#include "Screen.h"

#include <gtest/gtest.h>

#include "FakeDesktop.h"

namespace
{
constexpr Side AllSides[] = {Side::Right, Side::Left, Side::Top, Side::Bottom};

TEST(Screen, OppositeSides)
{
    EXPECT_EQ(Opposite(Side::Right), Side::Left);
    EXPECT_EQ(Opposite(Side::Top), Side::Bottom);
    for (const Side side : AllSides) EXPECT_EQ(Opposite(Opposite(side)), side);
}

TEST(Screen, TheMiddleIsOnTheMainMonitor)
{
    FakeDesktop desktop;
    EXPECT_EQ(MiddleOfScreen(desktop), (ScreenPoint{500, 400}));
    desktop.monitors = {{-800, 100, 0, 700}, {0, 0, 1000, 800}, {1000, 0, 3000, 1000}};
    EXPECT_EQ(MiddleOfScreen(desktop), (ScreenPoint{500, 400})) << "not between two monitors";
}

TEST(Screen, EdgeRatioRunsFromZeroToScale)
{
    const FakeDesktop desktop;
    EXPECT_EQ(EdgeRatio(desktop, {999, 0}, Side::Right), 0);
    EXPECT_EQ(EdgeRatio(desktop, {999, 799}, Side::Right), EdgeScale);
    EXPECT_EQ(EdgeRatio(desktop, {0, 0}, Side::Top), 0);
    EXPECT_EQ(EdgeRatio(desktop, {999, 0}, Side::Top), EdgeScale);
    EXPECT_EQ(EdgeRatio(desktop, {0, -50}, Side::Left), 0);
    EXPECT_EQ(EdgeRatio(desktop, {0, 5000}, Side::Left), EdgeScale);
}

TEST(Screen, EdgePointIsSlightlyInside)
{
    const FakeDesktop desktop;
    const auto at = [&](Side side)
    {
        const ScreenPoint p = EdgePoint(desktop, side, EdgeScale / 2);
        return std::pair{p.x, p.y};
    };
    EXPECT_EQ(at(Side::Left), (std::pair{4, 399}));
    EXPECT_EQ(at(Side::Right), (std::pair{995, 399}));
    EXPECT_EQ(at(Side::Top), (std::pair{499, 4}));
    EXPECT_EQ(at(Side::Bottom), (std::pair{499, 795}));
}

TEST(Screen, EdgePointIgnoresBadRatio)
{
    const FakeDesktop desktop;
    for (const Side side : AllSides)
    {
        EXPECT_TRUE(desktop.HasMonitor(EdgePoint(desktop, side, -1000)));
        EXPECT_TRUE(desktop.HasMonitor(EdgePoint(desktop, side, INT32_MAX)));
    }
}

TEST(Screen, CrossesOnlyTheChosenEdge)
{
    const FakeDesktop desktop;
    EXPECT_TRUE(CrossesEdge(desktop, {990, 400}, {999, 400}, Side::Right, 40));
    EXPECT_FALSE(CrossesEdge(desktop, {990, 400}, {998, 400}, Side::Right, 40));
    EXPECT_FALSE(CrossesEdge(desktop, {990, 400}, {1050, 400}, Side::Left, 40));
    EXPECT_TRUE(CrossesEdge(desktop, {5, 400}, {0, 400}, Side::Left, 40));
    EXPECT_TRUE(CrossesEdge(desktop, {500, 5}, {500, -3}, Side::Top, 40));
    EXPECT_TRUE(CrossesEdge(desktop, {500, 795}, {500, 799}, Side::Bottom, 40));
}

TEST(Screen, DoesNotCrossNearACorner)
{
    const FakeDesktop desktop;
    EXPECT_FALSE(CrossesEdge(desktop, {990, 39}, {999, 39}, Side::Right, 40));
    EXPECT_TRUE(CrossesEdge(desktop, {990, 40}, {999, 40}, Side::Right, 40));
    EXPECT_TRUE(CrossesEdge(desktop, {990, 759}, {999, 759}, Side::Right, 40));
    EXPECT_FALSE(CrossesEdge(desktop, {990, 760}, {999, 760}, Side::Right, 40));
}

TEST(Screen, DoesNotCrossIntoAnotherMonitor)
{
    FakeDesktop desktop;
    desktop.monitors.push_back({1000, 0, 2000, 800});
    EXPECT_FALSE(CrossesEdge(desktop, {990, 400}, {1005, 400}, Side::Right, 40));
    EXPECT_TRUE(CrossesEdge(desktop, {1990, 400}, {2005, 400}, Side::Right, 40));
}
}

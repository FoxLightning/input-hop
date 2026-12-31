#include "Barriers.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

using testing::ElementsAre;
using testing::IsEmpty;

namespace
{
// The numbers for one screen are the example from the documentation of the portal.
TEST(Barriers, StandAtTheEdgeOfTheOnlyScreen)
{
    const std::vector<ScreenRect> one{{0, 0, 1920, 1080}};
    EXPECT_THAT(BarriersAt(Side::Right, one), ElementsAre(Barrier{1920, 0, 1920, 1079}));
    EXPECT_THAT(BarriersAt(Side::Left, one), ElementsAre(Barrier{0, 0, 0, 1079}));
    EXPECT_THAT(BarriersAt(Side::Top, one), ElementsAre(Barrier{0, 0, 1919, 0}));
    EXPECT_THAT(BarriersAt(Side::Bottom, one), ElementsAre(Barrier{0, 1080, 1919, 1080}));
}

TEST(Barriers, DoNotStandBetweenScreens)
{
    const std::vector<ScreenRect> two{{0, 0, 1920, 1080}, {1920, 0, 3840, 1080}};
    EXPECT_THAT(BarriersAt(Side::Right, two), ElementsAre(Barrier{3840, 0, 3840, 1079}));
    EXPECT_THAT(BarriersAt(Side::Left, two), ElementsAre(Barrier{0, 0, 0, 1079}));
    EXPECT_THAT(BarriersAt(Side::Top, two), ElementsAre(Barrier{0, 0, 1919, 0}, Barrier{1920, 0, 3839, 0}));
}

TEST(Barriers, SkipAnEdgeThatIsCoveredInPart)
{
    const std::vector<ScreenRect> two{{0, 0, 1920, 1080}, {1920, 500, 3840, 1580}};
    EXPECT_THAT(BarriersAt(Side::Right, two), ElementsAre(Barrier{3840, 500, 3840, 1579}));
}

TEST(Barriers, ScreensThatTouchOnlyWithACornerAreNotNeighbours)
{
    const std::vector<ScreenRect> two{{0, 0, 1920, 1080}, {1920, 1080, 3840, 2160}};
    EXPECT_THAT(BarriersAt(Side::Right, two), ElementsAre(Barrier{1920, 0, 1920, 1079}, Barrier{3840, 1080, 3840, 2159}));
}

TEST(Barriers, NothingWithoutScreens) { EXPECT_THAT(BarriersAt(Side::Right, {}), IsEmpty()); }

// KDE reports the place at the edge plus the last movement: at least 1919 on the right, and less than 0 on the left.
TEST(CrossedSide, IsTheOneBehindTheEdge)
{
    const std::vector<ScreenRect> one{{0, 0, 1920, 1080}};
    const std::vector<Side> all{Side::Right, Side::Left, Side::Top, Side::Bottom};
    EXPECT_EQ(CrossedSide({1919, 500}, all, one), Side::Right) << "less than a pixel";
    EXPECT_EQ(CrossedSide({2100, 500}, all, one), Side::Right);
    EXPECT_EQ(CrossedSide({-1, 500}, all, one), Side::Left);
    EXPECT_EQ(CrossedSide({900, -30}, all, one), Side::Top);
    EXPECT_EQ(CrossedSide({900, 1079}, all, one), Side::Bottom);
}

TEST(CrossedSide, OnlyWhereAClientIs)
{
    const std::vector<ScreenRect> one{{0, 0, 1920, 1080}};
    EXPECT_EQ(CrossedSide({1925, 500}, {Side::Left}, one), std::nullopt) << "an old barrier";
    EXPECT_EQ(CrossedSide({1925, 500}, {}, one), std::nullopt);
    EXPECT_EQ(CrossedSide({1925, -3}, {Side::Top}, one), Side::Top) << "in the corner";
    EXPECT_EQ(CrossedSide({1925, -3}, {Side::Right}, one), Side::Right);
}

TEST(CrossedSide, InACornerWhereTheMouseMovesMore)
{
    const std::vector<ScreenRect> one{{0, 0, 1920, 1080}};
    EXPECT_EQ(CrossedSide({1950, -3}, {Side::Right, Side::Top}, one), Side::Right);
    EXPECT_EQ(CrossedSide({1922, -40}, {Side::Right, Side::Top}, one), Side::Top);
}

TEST(CrossedSide, SeesOnlyEdgesWithABarrier)
{
    // The second screen stands lower and to the right, they touch only with a corner.
    const std::vector<ScreenRect> two{{0, 0, 1920, 1080}, {1920, 1080, 3840, 2160}};
    EXPECT_EQ(CrossedSide({1930, 500}, {Side::Top, Side::Right}, two), Side::Right) << "not the top of the other screen";
    EXPECT_EQ(CrossedSide({1949, 1100}, {Side::Right}, two), Side::Right) << "a fast movement ends inside the other screen";
    const std::vector<ScreenRect> neighbours{{0, 0, 1920, 1080}, {1920, 0, 3840, 1080}};
    EXPECT_EQ(CrossedSide({1919, 500}, {Side::Right}, neighbours), std::nullopt);
    EXPECT_EQ(CrossedSide({3845, 500}, {Side::Left, Side::Right}, neighbours), Side::Right);
}
}

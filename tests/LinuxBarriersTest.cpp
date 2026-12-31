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
}

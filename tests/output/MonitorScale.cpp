#include <output/MonitorScale.hpp>

#include <hyprutils/math/Vector2D.hpp>
#include <gtest/gtest.h>
#include <algorithm>

using Hyprutils::Math::Vector2D;

TEST(MonitorScale, UsesCurrentResolution) {
    const Vector2D size{2560, 1600};
    const auto     scales = Monitor::availableScales(size);
    EXPECT_TRUE(std::ranges::contains(scales, 128.F / 120.F));
    EXPECT_TRUE(std::ranges::contains(scales, 1.25F));
    EXPECT_FALSE(std::ranges::contains(scales, 1.5F));
    EXPECT_EQ(scales, Monitor::availableScales({1600, 2560}));

    const auto fullHD = Monitor::availableScales({1920, 1080});
    EXPECT_FALSE(std::ranges::contains(fullHD, 128.F / 120.F));
    EXPECT_TRUE(std::ranges::contains(fullHD, 1.5F));
}

TEST(MonitorScale, ListsCleanScalesInOrder) {
    EXPECT_EQ(Monitor::availableScales({13, 7}), (std::vector<float>{0.25F, 1.F / 3.F, 0.5F, 1.F}));
    EXPECT_TRUE(Monitor::availableScales({1920, 0}).empty());
    EXPECT_TRUE(Monitor::availableScales({0, 1080}).empty());
}

TEST(MonitorScale, PreservesExactAndSnappedScales) {
    const Vector2D size{2560, 1600};
    EXPECT_EQ(Monitor::cleanScale(size, 1.07F), 128.F / 120.F);
    EXPECT_FALSE(Monitor::cleanScale(size, 1.1F));

    // An exact divisor also works between adjacent 1/120 steps.
    EXPECT_EQ(Monitor::cleanScale(size, 0.3125F), 0.3125F);
    EXPECT_TRUE(std::ranges::contains(Monitor::availableScales(size), 0.3125F));
}

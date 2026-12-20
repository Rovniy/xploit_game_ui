// What changed in a frame, as a few rectangles: nothing may get lost when they are
// joined, and an element with a backdrop-filter is in one of them as a whole.

#include "render/DisplayList.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

namespace {

using xgu::render::DamageRegion;

constexpr int kSize = 2000; // of the surface

SkIRect randomRect(std::mt19937& random, int largest) {
    const auto below = [&random](int limit) { return static_cast<int>(random() % static_cast<unsigned>(limit)); };
    return SkIRect::MakeXYWH(below(kSize), below(kSize), 1 + below(largest), 1 + below(largest));
}

bool covers(const DamageRegion& region, const SkIRect& rect) {
    return std::any_of(region.rects().begin(), region.rects().end(),
                       [&rect](const SkIRect& part) { return part.contains(rect); });
}

} // namespace

TEST(DamageRegionTest, ChangesFarApartStayApart) {
    DamageRegion region;
    EXPECT_TRUE(region.isEmpty());
    region.add(SkIRect::MakeEmpty());
    EXPECT_TRUE(region.isEmpty());
    region.add(SkIRect::MakeXYWH(0, 0, 20, 20));
    region.add(SkIRect::MakeXYWH(1900, 1000, 20, 20));
    EXPECT_EQ(region.rects().size(), 2u);
    EXPECT_EQ(region.area(), 800);
    EXPECT_EQ(region.bounds(), SkIRect::MakeLTRB(0, 0, 1920, 1020));
    EXPECT_TRUE(region.contains(1905, 1010));
    EXPECT_FALSE(region.contains(500, 500));
}

TEST(DamageRegionTest, NeighboursBecomeOne) {
    DamageRegion region;
    region.add(SkIRect::MakeXYWH(0, 0, 20, 20));
    region.add(SkIRect::MakeXYWH(30, 10, 20, 20));
    ASSERT_EQ(region.rects().size(), 1u);
    EXPECT_EQ(region.bounds(), SkIRect::MakeLTRB(0, 0, 50, 30));
    region.add(SkIRect::MakeXYWH(5, 5, 3, 3));
    EXPECT_EQ(region.area(), 1500) << "what is inside adds nothing";
}

TEST(DamageRegionTest, ManyChangesMakeFewRectanglesThatCoverThemAll) {
    std::mt19937 random(7);
    for (int round = 0; round < 200; ++round) {
        DamageRegion region;
        std::vector<SkIRect> added;
        const size_t count = 1 + random() % 60;
        for (size_t i = 0; i < count; ++i) {
            added.push_back(randomRect(random, 200));
            region.add(added.back());
            ASSERT_LE(region.rects().size(), DamageRegion::kMaxRects);
        }
        for (const SkIRect& rect : added) {
            ASSERT_TRUE(covers(region, rect)) << round;
        }
    }
}

TEST(DamageRegionTest, ABackdropIsInOneRectangleOrInNone) {
    std::mt19937 random(8);
    for (int round = 0; round < 200; ++round) {
        xgu::render::DisplayList frame;
        for (size_t i = random() % 6; i > 0; --i) {
            frame.backdrops.push_back(randomRect(random, 500));
        }
        DamageRegion changed;
        for (size_t i = 1 + random() % 12; i > 0; --i) {
            changed.add(randomRect(random, 100));
        }
        const DamageRegion region = frame.withBackdrops(changed);
        for (const SkIRect& rect : changed.rects()) {
            ASSERT_TRUE(covers(region, rect)) << round;
        }
        for (const SkIRect& part : region.rects()) {
            for (const SkIRect& backdrop : frame.backdrops) {
                ASSERT_TRUE(part.contains(backdrop) || !SkIRect::Intersects(part, backdrop)) << round;
            }
        }
    }
}

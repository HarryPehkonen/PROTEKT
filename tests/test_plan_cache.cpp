// WHAT IS STILL IN THE FIRST STEP (G61). On his map the first tick's step took 4.6 s: five units
// each ordered across the map, four of them planning TEN searches (the way round friends, the way
// out of each of the eight tiles beside them, two budget tiers) -- about 26 000 closed tiles a
// unit. Callgrind put 78% of the step in those searches and a third of THAT in `ground.factor`,
// which scans every unit for a building on the tile: asked about 24 times a closed tile, and
// every one of the ten searches working out the same heights, slopes and presses over again.
//
// The searches are not what was wrong -- their answers are the planner's, and a bound on them
// would change where units walk. What was wrong is that the ground was ASKED the same question
// again and again. So the fact pinned here is a COUNT of questions, not a clock: a plan asks the
// ground about a tile at most once, and plans that share a `PlanCache` ask it once between them.
// The routes must be the same either way.
#include "protekt/sim/route.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace protekt::sim {
namespace {

/// An open map with a wall across it and a gap at one end: a plan must go round, closing many
/// tiles. Counts every question it is asked.
struct CountingGround {
    mutable std::uint64_t factor_calls{};
    mutable std::uint64_t height_calls{};
    mutable std::vector<std::uint16_t> asked; // per tile, how often `factor` was asked about it
    CountingGround() : asked(static_cast<std::size_t>(kRouteTiles) * kRouteTiles, 0) {}
    [[nodiscard]] std::int64_t factor(int x, int y) const noexcept {
        ++factor_calls;
        if (x >= 0 && y >= 0 && x < kRouteTiles && y < kRouteTiles) {
            ++asked[(static_cast<std::size_t>(y) * kRouteTiles) + static_cast<std::size_t>(x)];
        }
        return (y == 40 && x < 70) ? 0 : Fixed::kOne;
    }
    [[nodiscard]] int height(int /*x*/, int /*y*/) const noexcept {
        ++height_calls;
        return 0;
    }
};

[[nodiscard]] std::uint16_t most_asked(const CountingGround& ground) {
    std::uint16_t most = 0;
    for (const std::uint16_t n : ground.asked) {
        most = std::max(most, n);
    }
    return most;
}

TEST(PlanCache, OnePlanAsksTheGroundAboutATileAtMostOnce) {
    CountingGround ground;
    Route route{};
    ASSERT_TRUE(plan_route(ground, TileXY{10, 10}, TileXY{10, 70}, route));
    EXPECT_GT(route.count, 0);
    EXPECT_LE(most_asked(ground), 1)
        << "a tile was asked about " << most_asked(ground) << " times in ONE plan";
}

TEST(PlanCache, PlansSharingACacheAskTheGroundOnceBetweenThem) {
    CountingGround ground;
    PlanCache cache;
    Route a{};
    Route b{};
    ASSERT_TRUE(plan_route(ground, TileXY{10, 10}, TileXY{10, 70}, a, 0x7FFFFFFF, &cache));
    const std::uint64_t after_first = ground.factor_calls;
    const std::uint64_t heights_after_first = ground.height_calls;
    ASSERT_TRUE(plan_route(ground, TileXY{11, 10}, TileXY{10, 70}, b, 0x7FFFFFFF, &cache));
    EXPECT_LE(most_asked(ground), 1) << "a tile was asked about again by the second plan";
    // The second search covers nearly the same tiles: it may reach a few the first did not.
    EXPECT_LT(ground.factor_calls - after_first, after_first / 4);
    EXPECT_LT(ground.height_calls - heights_after_first, heights_after_first / 4 + 1);
}

TEST(PlanCache, TheRouteIsTheSameWithOrWithoutTheCache) {
    for (const int budget : {300, 2048, 0x7FFFFFFF}) {
        CountingGround plain_ground;
        CountingGround cached_ground;
        PlanCache cache;
        // A plan first, to leave the cache full of the tiles the next one will meet.
        Route warm{};
        (void)plan_route(cached_ground, TileXY{12, 12}, TileXY{60, 70}, warm, budget, &cache);
        Route plain{};
        Route cached{};
        const bool found_plain
            = plan_route(plain_ground, TileXY{10, 10}, TileXY{10, 70}, plain, budget);
        const bool found_cached
            = plan_route(cached_ground, TileXY{10, 10}, TileXY{10, 70}, cached, budget, &cache);
        ASSERT_EQ(found_plain, found_cached) << "budget " << budget;
        ASSERT_EQ(plain.failure, cached.failure) << "budget " << budget;
        ASSERT_EQ(plain.count, cached.count) << "budget " << budget;
        for (int i = 0; i < plain.count; ++i) {
            EXPECT_EQ(plain.points.at(static_cast<std::size_t>(i)).x,
                      cached.points.at(static_cast<std::size_t>(i)).x);
            EXPECT_EQ(plain.points.at(static_cast<std::size_t>(i)).y,
                      cached.points.at(static_cast<std::size_t>(i)).y);
        }
    }
}

} // namespace
} // namespace protekt::sim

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
#include <iostream>
#include <string>
#include <vector>

#include "protekt/app/map_file.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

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

// ------------------------------------------------------------------ what a long order costs (G62)
//
// HIS STALLS IN BATTLE. Tick 7005 of his dump took 1426 ms (254 ms replayed, in the same build): a
// scavenger beside a standing crowd was ordered across the map. The step planned it EIGHT times --
// the way round its friends from its own tile at the building's budget (2048 tiles), then from each
// of the seven open tiles beside it at the same budget, each running out the same way, and then the
// mountain range's budget (16384) from its own tile, which found the route in 8399 tiles. 22 735
// tiles closed for a route that 8399 found. The seven searches in the middle are THE WAY OUT: for a
// unit hemmed in by friends, where the plan from its tile has no way at all. A unit whose own
// search ran out of BUDGET has not been hemmed in -- it reached 2048 tiles -- and the tiles beside
// it search the same ground. So the way out is tried only after a search that ran out of GROUND,
// and what is pinned here is the COUNT: how many searches a long order's plan runs, and how many
// tiles they close.

/// His map, a scavenger on the base's side of the range with a friend parked beside it (so the
/// plan goes round friends, and climbs the tiers), ordered to the far side. Returns what the
/// first step's plans cost.
[[nodiscard]] DetourTally cost_of_a_long_order(int sx, int sy, int gx, int gy) {
    const app::MapParse map
        = app::load_map_file(std::string{PROTEKT_SOURCE_DIR} + "/tests/data/g24/his-map.map");
    EXPECT_TRUE(map.ok) << map.error;
    const world::ScopedGround ground(app::map_ground(map.map));
    Scenario scenario{};
    scenario.seed = map.map.seed;
    Spawn scavenger{};
    scavenger.side = Side::Player;
    scavenger.kind = UnitKind::Scavenger;
    scavenger.tile_x = sx;
    scavenger.tile_y = sy;
    scenario.spawns.push_back(scavenger);
    Spawn friend_tank{};
    friend_tank.side = Side::Player;
    friend_tank.kind = UnitKind::Tank;
    friend_tank.tile_x = sx + 2;
    friend_tank.tile_y = sy;
    scenario.spawns.push_back(friend_tank);
    Spawn base{};
    base.side = Side::Enemy;
    base.kind = UnitKind::Factory;
    base.tile_x = 2;
    base.tile_y = 60;
    scenario.spawns.push_back(base);
    Sim sim = Sim::create(scenario);
    const UnitId id = sim.units().front().id;
    sim.enqueue(Order{id, orders::MoveTo{Fixed::from_raw((gx * Fixed::kOne) + (Fixed::kOne / 2)),
                                         Fixed::from_raw((gy * Fixed::kOne) + (Fixed::kOne / 2))}});
    sim.step();
    return sim.detour_tally();
}

TEST(LadderCost, ALongOrderPlansOnceATierNotOnceATierAndOnceBesideEachTile) {
    const DetourTally tally = cost_of_a_long_order(58, 50, 14, 4);
    std::cout << "[ ladder ] searches " << tally.searches << ", tiles closed " << tally.expanded
              << ", found at tier 1 " << tally.found_at[0] << ", at tier 2 " << tally.found_at[1]
              << ", no way " << tally.no_way << ", over budget " << tally.over_budget << '\n';
    ASSERT_EQ(tally.found_at[1], 1U) << "this order is the one the building's budget gives up on";
    EXPECT_EQ(tally.searches, 2U) << "one search a tier it climbed; none from the tiles beside";
    // The two searches close the building's budget (2048) and what the range's finds (about 2100
    // here); before the fix eight searches closed 16 404.
    EXPECT_LE(tally.expanded, 4300U);
}

} // namespace
} // namespace protekt::sim

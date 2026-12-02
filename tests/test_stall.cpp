// G33: A STALL MUST REPLAN. His tick-17491 dump: a scavenger held a three-waypoint route it could
// not drive for 266 ticks, `strays` zero. `route_stalled` ended the order at 300 ticks and nothing
// ever asked for another plan; `strays` counts a different thing (the route stopped serving the
// unit) so a unit that simply cannot move was never a stray.
//
// His dump does not replay to his hash on this tree (units 22, not 27: the planner changed under
// it, G31), so the acceptance is a RIG on his map, from where the dump has the unit: a scavenger at
// tile (38,12) sent to (33,30). It is the place the dump shows: a ridge at (38.3, 13.x) the slope's
// press holds a unit on, crawling a hundredth of a tile a tick inside one stall circle.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>

#include "protekt/app/dump.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/sim/route.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] Fixed centre(int tile_index) {
    return Fixed::from_raw((tile_index * Fixed::kOne) + (Fixed::kOne / 2));
}

struct Drive {
    int worst_stall{}; ///< the longest the stall count ever got
    bool arrived{false};
    bool gave_up{false};
    int ticks_to_arrive{};
};

/// His scavenger from the tile the dump has it on, sent to (33,30); `ticks` of it.
[[nodiscard]] Drive his_scavenger(int ticks) {
    std::string text;
    const fs::path path = fs::path(PROTEKT_SOURCE_DIR) / "tests" / "data" / "g30"
                          / "protekt-dump-seed42-tick17491.txt";
    Drive drive;
    if (!app::read_file(path, text)) {
        ADD_FAILURE() << "the dump is not readable";
        return drive;
    }
    const auto dump = app::parse_dump(text);
    if (!dump) {
        ADD_FAILURE() << "the dump does not parse";
        return drive;
    }
    const app::MapParse map = app::parse_map(dump->map.text);
    if (!map.ok) {
        ADD_FAILURE() << map.error;
        return drive;
    }
    const world::ScopedGround ground(app::map_ground(map.map));
    Scenario scenario{};
    scenario.seed = dump->seed;
    scenario.spawns.push_back(Spawn{UnitKind::Scavenger, Side::Player, 38, 12});
    Sim sim = Sim::create(scenario);
    const UnitId id = sim.units().front().id;
    sim.enqueue(Order{id, orders::MoveTo{centre(33), centre(30)}});
    for (int i = 0; i < ticks && !drive.arrived && !drive.gave_up; ++i) {
        sim.step();
        const Unit& u = sim.units().front();
        drive.worst_stall = std::max(drive.worst_stall, static_cast<int>(u.route.stall_ticks));
        drive.gave_up = u.route.failure == RouteFailure::NoProgress;
        const double dx = static_cast<double>(u.x.raw) / Fixed::kOne - 33.5;
        const double dy = static_cast<double>(u.y.raw) / Fixed::kOne - 30.5;
        if (dx * dx + dy * dy < 4.0) {
            drive.arrived = true;
            drive.ticks_to_arrive = i;
        }
    }
    return drive;
}

TEST(Stall, AUnitHeldOnARouteItCannotDriveReplansLongBeforeTheOrderEnds) {
    // RED before G33: on that tree the stall count climbed past 140 with `strays` at 1 and no plan
    // (the measured worst was 162 in this rig) -- nothing was asking for another route.
    const Drive drive = his_scavenger(1200);
    EXPECT_LE(drive.worst_stall, 130) << "stalled that long and never planned again";
}

TEST(Stall, HisScavengerLeavesTheRidgeAndReachesTheGoal) {
    // NOT a red test: on the tree before G33 this rig also arrives (the press lets go after ~250
    // ticks, the stall circle is left, and the order is never ended). What G33 changes is how long
    // it sat there, the test above.
    const Drive drive = his_scavenger(1200);
    EXPECT_TRUE(drive.arrived);
    EXPECT_FALSE(drive.gave_up);
}

TEST(Stall, TheReplanIsGrantedAtTheThresholdAndOnlyToTheBound) {
    Route route{};
    route.stall_ticks = kStallReplanTicks - 1;
    EXPECT_FALSE(stall_wants_replan(route)) << "one tick short";
    route.stall_ticks = kStallReplanTicks;
    EXPECT_TRUE(stall_wants_replan(route));
    for (int i = 1; i < kStallReplanBudget; ++i) {
        route.stall_ticks = kStallReplanTicks; // a plan restarts the count; the unit is still held
        EXPECT_TRUE(stall_wants_replan(route));
    }
    route.stall_ticks = kStallReplanTicks;
    EXPECT_FALSE(stall_wants_replan(route)) << "the bound: the order's own stall rule has the rest";
    EXPECT_EQ(route.stall_replans, kStallReplanBudget);
}

TEST(Stall, WhenNoReplanHelpsTheStallStillEndsTheOrderWithinTheNamedBound) {
    // A unit that never leaves its circle, whatever it is planned: every plan restarts the count
    // (`plan_route` zeroes it), the budget runs out, and the old rule ends the order. Driven here
    // by the same two calls `update_route` and `steer` make.
    Route route{};
    route.has_goal = true;
    const std::int32_t x = 5 * Fixed::kOne;
    const std::int32_t y = 5 * Fixed::kOne;
    int ticks = 0;
    int plans = 0;
    bool ended = false;
    while (!ended && ticks < 5000) {
        ++ticks;
        if (stall_wants_replan(route)) {
            ++plans;
            route.stall_ticks = 0; // what `plan_route` does
        }
        ended = route_stalled(route, x, y);
    }
    EXPECT_TRUE(ended);
    EXPECT_EQ(route.failure, RouteFailure::NoProgress);
    EXPECT_EQ(plans, kStallReplanBudget);
    EXPECT_LE(ticks, kStallReplanBudget * kStallReplanTicks + kStallTicks);
}

} // namespace
} // namespace protekt::sim

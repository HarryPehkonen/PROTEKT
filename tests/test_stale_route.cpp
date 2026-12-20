// G113: A BUILDER STUCK FOR FIFTY-FOUR MINUTES. His dump (seed 42, tick 165765, unit 130, a player
// constructor): the power plant it had just raised stood between it and its next site, and for
// 97,000 ticks it pressed against the plant ("want:impassable@23,41") and wobbled a fiftieth of a
// tile -- "it kept going back and forth".
//
// WHAT THE TRACE SHOWED (not what the brief supposed): the route was NOT stale. It was planned
// with the plant standing and went round it, (24,38) then (19,38). The unit popped the FIRST
// waypoint on arrival and the SECOND at once, unreached, because `steer` treats "the last waypoint
// is the goal's own tile" and pops it. For a RING goal -- a site, whose tile is solid -- the last
// waypoint is only a tile BESIDE the goal; popping it sent the unit straight at the goal from
// (24,38), through the plant. And the no-progress rule never fired because the mover's escape
// lurched the unit a hair over a tile every 240 ticks, which re-anchored the stall circle.
//
// So three rules, each with its own test: (1) a ring route's last waypoint is DRIVEN to, and a
// held route that a footprint comes to cross is planned again; (2) a unit whose stall replans are
// spent ends its order with `NoRoute` instead of waiting; (3) real progress gives the replans back.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>

#include "protekt/app/dump.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/route.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace fs = std::filesystem;

namespace {

/// Whole tiles as the raw distance `note_progress` is given.
[[nodiscard]] constexpr std::int64_t tiles(int n) {
    return static_cast<std::int64_t>(n) * Fixed::kOne;
}

constexpr std::uint64_t kSeed = 42;
constexpr int kBlockW = 30;
constexpr int kBlockH = 14;

struct Block {
    int x{};
    int y{};
};

[[nodiscard]] Block open_block() {
    for (int by = 20; by < 200; by += 2) {
        for (int bx = 20; bx < 200; bx += 2) {
            bool clear = true;
            for (int dy = 0; dy < kBlockH && clear; ++dy) {
                for (int dx = 0; dx < kBlockW && clear; ++dx) {
                    clear = tile_passable(kSeed, bx + dx, by + dy);
                }
            }
            if (clear) {
                return Block{bx, by};
            }
        }
    }
    return Block{-1, -1};
}

/// His dump, as a rig on his own map (`tests/data/g113`, the dump's map text): the constructor at
/// (30,43) raises a plant (centre 22,41), then is asked for a second site (centre 16,41) straight
/// beyond it. Returns the ticks the second plant took to stand, or -1.
struct Job {
    int ticks_to_second{-1};
    bool first_stood{false};
    RouteFailure failure{RouteFailure::None};
    double plant_x{};
    double plant_y{};
    int spent_far{}; ///< ticks the route was spent while 6+ tiles from the site
};

constexpr int kFirstTile = 20;  ///< the plant of his dump: centre (22.0, 41.0)
constexpr int kSecondTile = 14; ///< the site he sent it to: centre (16, 41)
constexpr int kRowTile = 39;

[[nodiscard]] Job his_builder(int ticks) {
    Job job;
    std::string text;
    const fs::path path
        = fs::path(PROTEKT_SOURCE_DIR) / "tests" / "data" / "g113" / "easy-seed42.map";
    if (!app::read_file(path, text)) {
        ADD_FAILURE() << "the map is not readable";
        return job;
    }
    const app::MapParse map = app::parse_map(text);
    if (!map.ok) {
        ADD_FAILURE() << map.error;
        return job;
    }
    const world::ScopedGround ground(app::map_ground(map.map));
    // The builder beside the east face of the plant it raised (24.9, 41.7 in his dump), the plant
    // (centre 22,41), and a second standing plant under it so that the only way round is NORTH, as
    // his route went: the planner's corner (24,38), then the ring tile (19,38), then the site.
    Scenario scenario{42,
                      {{UnitKind::Constructor, Side::Player, 25, 42},
                       {UnitKind::Power, Side::Player, kFirstTile, kRowTile},
                       {UnitKind::Power, Side::Player, kFirstTile, kRowTile + 4}}};
    scenario.store_capacity = 400;
    scenario.start_ore = 200;
    Sim sim = Sim::create(scenario);
    const UnitId builder = sim.units().at(0).id;
    job.first_stood = sim.units().size() == 3;
    job.plant_x = static_cast<double>(sim.units().at(1).x.raw) / Fixed::kOne;
    job.plant_y = static_cast<double>(sim.units().at(1).y.raw) / Fixed::kOne;
    sim.enqueue(Order{builder, orders::Place{UnitKind::Power, kSecondTile, kRowTile, false}});
    for (int t = 0; t < ticks; ++t) {
        sim.step();
        const Unit* b = sim.find(builder);
        const double gx = (static_cast<double>(b->x.raw) / Fixed::kOne) - 16.0;
        const double gy = (static_cast<double>(b->y.raw) / Fixed::kOne) - 41.0;
        if (b->route.ring_goal && !b->route.following() && !b->route.partial
            && gx * gx + gy * gy > 36.0) {
            ++job.spent_far; // his symptom: spent 6+ tiles from a goal it cannot enter
        }
        for (const Unit& u : sim.units()) {
            if (u.alive && u.kind == UnitKind::Power && u.x.floor_int() < kFirstTile - 3
                && !under_construction(u)) {
                job.ticks_to_second = t;
            }
        }
        if (job.ticks_to_second >= 0) {
            break;
        }
    }
    job.failure = sim.find(builder)->route.failure;
    return job;
}

TEST(StaleRoute, HisBuilderSentBeyondThePlantItJustRaisedGoesRoundAndBuildsThere) {
    // RED before G113: the builder pops the ring route's last waypoint unreached, steers at the
    // site through the plant and presses against it for ever (97,000 ticks in his dump).
    const Job job = his_builder(6000);
    ASSERT_TRUE(job.first_stood);
    EXPECT_DOUBLE_EQ(job.plant_x, 22.0) << "the rig's plant is not the one of his dump";
    EXPECT_DOUBLE_EQ(job.plant_y, 41.0);
    EXPECT_EQ(job.spent_far, 0) << "the route was spent far from the site: it steers at it live";
    EXPECT_GE(job.ticks_to_second, 0) << "the second plant never stood: the builder is stuck";
}

TEST(StaleRoute, ARingRoutesLastWaypointIsDrivenToNotPoppedAtOnce) {
    // The mechanism: one MoveTo-free probe -- the builder's route to the far site holds a waypoint
    // BESIDE the goal; the route must not be spent while the unit is still far from it.
    const Block b = open_block();
    Scenario scenario{kSeed, {{UnitKind::Constructor, Side::Player, b.x + 22, b.y + 6}}};
    scenario.start_ore = 200;
    Sim sim = Sim::create(scenario);
    const UnitId builder = sim.units().at(0).id;
    sim.enqueue(Order{builder, orders::Place{UnitKind::Power, b.x + 6, b.y + 6, false}});
    int far_spent = 0;
    for (int t = 0; t < 40; ++t) {
        sim.step();
        const Unit* u = sim.find(builder);
        const double dx = static_cast<double>(u->x.raw) / Fixed::kOne - (b.x + 6);
        if (u->route.ring_goal && !u->route.following() && !u->route.partial && dx > 6.0) {
            ++far_spent;
        }
    }
    EXPECT_EQ(far_spent, 0) << "a route ending beside a solid goal was spent 6+ tiles away";
}

TEST(StaleRoute, ASpentRoutesStraightLineThroughANewFootprintIsPlannedAgain) {
    const Block b = open_block();
    Scenario scenario{kSeed,
                      {{UnitKind::Tank, Side::Player, b.x + 22, b.y + 6},
                       {UnitKind::Constructor, Side::Player, b.x + 3, b.y + 12}}};
    scenario.start_ore = 200;
    Sim sim = Sim::create(scenario);
    const UnitId tank = sim.units().at(0).id;
    const UnitId builder = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(b.x + 4), Fixed::from_int(b.y + 6)}});
    for (int t = 0; t < 30; ++t) {
        sim.step(); // the route is laid across open ground
    }
    // A wall of sites goes up across the tank's line (`Place` is the builder's to ask, anywhere):
    // three footprints, 12 tiles of it, solid from the tick they are placed.
    for (int dy = 0; dy <= 8; dy += 4) {
        sim.enqueue(Order{builder, orders::Place{UnitKind::Power, b.x + 12, b.y + dy, false}});
    }
    bool arrived = false;
    for (int t = 0; t < 4000 && !arrived; ++t) {
        sim.step();
        const Unit* u = sim.find(tank);
        const double dx = static_cast<double>(u->x.raw) / Fixed::kOne - (b.x + 4.5);
        const double dy = static_cast<double>(u->y.raw) / Fixed::kOne - (b.y + 6.5);
        arrived = dx * dx + dy * dy < 4.0;
    }
    EXPECT_TRUE(arrived) << "the held route ran through the new site and the tank sat against it";
}

TEST(StaleRoute, ASiteNoRoadReachesEndsTheOrderWithNoRouteRatherThanStandingSilent) {
    // The acceptance's other half: where the builder truly cannot get there, the order ends and
    // says so. Here the replans are spent and the stall rule's last word names it.
    Route route{};
    route.has_goal = true;
    route.stall_replans = kStallReplanBudget;
    route.stall_ticks = kStallReplanTicks - 1;
    EXPECT_FALSE(stall_gives_up(route)) << "one tick short";
    EXPECT_EQ(route.failure, RouteFailure::None);
    route.stall_ticks = kStallReplanTicks;
    EXPECT_TRUE(stall_gives_up(route));
    EXPECT_EQ(route.failure, RouteFailure::NoRoute);
}

TEST(StaleRoute, ReplansLeftMeansTheUnitIsNotYetGivenUpOn) {
    Route route{};
    route.stall_replans = kStallReplanBudget - 1;
    route.stall_ticks = kStallReplanTicks;
    EXPECT_FALSE(stall_gives_up(route));
}

TEST(StaleRoute, AUnitThatGetsAWholeTileNearerThanEverGetsItsReplansBack) {
    Route route{};
    route.stall_replans = kStallReplanBudget;
    note_progress(route, tiles(10)); // the first look only sets the mark
    EXPECT_EQ(route.stall_replans, kStallReplanBudget);
    note_progress(route, tiles(10) - Fixed::kOne / 2);
    EXPECT_EQ(route.stall_replans, kStallReplanBudget) << "half a tile is a wobble, not progress";
    note_progress(route, tiles(9));
    EXPECT_EQ(route.stall_replans, 0) << "a tile nearer than ever: the budget refills";
    route.stall_replans = kStallReplanBudget;
    note_progress(route, tiles(12));
    EXPECT_EQ(route.stall_replans, kStallReplanBudget) << "going back out earns nothing";
    note_progress(route, tiles(9) - 1);
    EXPECT_EQ(route.stall_replans, kStallReplanBudget)
        << "the mark is the best so far, not the last";
}

TEST(StaleRoute, ALurchingUnitThatNeverGetsNearerIsGivenUpOnAtTheEndOfItsReplans) {
    // His builder: stall 8 -> 208 every 240 ticks (a lurch a hair over the circle re-anchors it),
    // 8 tiles from the goal throughout. Driven by the calls `update_route` makes.
    Route route{};
    route.has_goal = true;
    int ticks = 0;
    bool given_up = false;
    while (!given_up && ticks < 5000) {
        ++ticks;
        note_progress(route, tiles(8));
        if (route.stall_ticks < 200) {
            ++route.stall_ticks;
        } else {
            route.stall_ticks = 1; // the lurch re-anchors the circle
        }
        if (stall_wants_replan(route)) {
            route.stall_ticks = 0;
        } else if (stall_gives_up(route)) {
            given_up = true;
        }
    }
    EXPECT_TRUE(given_up);
    EXPECT_EQ(route.failure, RouteFailure::NoRoute);
    EXPECT_LE(ticks, (kStallReplanBudget + 1) * kStallReplanTicks + 200);
}

} // namespace
} // namespace protekt::sim

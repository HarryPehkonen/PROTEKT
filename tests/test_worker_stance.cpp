// G166: WORK IS A TARGET -- `seek`, `hunt` and `leash` for a unit with no gun.
//
// Harri: "scrap that needs to be picked up" and "friend that needs mending" would all be work, or
// targets, just like an enemy vehicle is to a tank. His acceptance: a scavenger on `hunt` crosses
// the map, bounces off what it cannot cross and works what it finds; on `leash` it works round the
// spot he sent it to and comes back; a truck on `seek` drives to a hurt friend it can see and comes
// home after. One test per rule, on level ground, so nothing here is the hill's doing:
//
//  * THE TARGET: a scavenger's nearest of a pile and a pool, a full store's piles left out; a
//    truck's nearest hurt friend on its own radar;
//  * `seek` and `leash` go home when nothing is left, and a move order moves home;
//  * `hunt` keeps its heading, turns left, else right, else back, the same way every time, and no
//    corner or crowd holds it;
//  * a side's `stance` is its guns': a worker never takes it;
//  * the pod and the tug, which have no work, are not offered the rows that ask for some.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRow = 128;
constexpr std::size_t kSide = 256;

using Tile = std::pair<int, int>;

/// Level ground with the tiles of [x0, x1] x [y0, y1] solid.
void wall(world::MapGround& ground, int x0, int x1, int y0, int y1) {
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            ground.solid.at((static_cast<std::size_t>(y) * kSide) + static_cast<std::size_t>(x))
                = 1;
        }
    }
}

[[nodiscard]] Spawn on(UnitKind kind, int x, int y, Posture posture) {
    Spawn spawn{kind, Side::Player, x, y};
    spawn.posture = posture;
    spawn.posture_written = true; // as a group's `stance`, or the menu's
    return spawn;
}

[[nodiscard]] Scrap pile(int x, int y) {
    const Fixed half = Fixed::from_raw(Fixed::kOne / 2);
    return Scrap{fixed_add(Fixed::from_int(x), half), fixed_add(Fixed::from_int(y), half)};
}

[[nodiscard]] Scenario field(std::vector<Spawn> spawns, std::vector<Scrap> scrap = {},
                             std::vector<Pool> pools = {}) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = std::move(spawns);
    scenario.scrap = std::move(scrap);
    scenario.pools = std::move(pools);
    scenario.bases = {{{10, kRow}, {245, kRow}}};
    return scenario;
}

[[nodiscard]] Tile tile_at(const Unit& unit) { return {unit.x.floor_int(), unit.y.floor_int()}; }

void run(Sim& sim, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
    }
}

/// What a worker sets off for first within `ticks`: the errand's stance and the tile it is at.
struct Errand {
    Stance stance{Stance::Idle};
    Tile at{-1, -1};
};

[[nodiscard]] Errand first_errand(Sim& sim, UnitId id, int ticks = 120) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
        const Unit& unit = *sim.find(id);
        if (unit.stance == Stance::Fetch || unit.stance == Stance::Deploy) {
            return {unit.stance, {unit.guard_x.floor_int(), unit.guard_y.floor_int()}};
        }
        if (unit.stance == Stance::Repair && sim.find(unit.target) != nullptr) {
            return {unit.stance, tile_at(*sim.find(unit.target))};
        }
    }
    return {};
}

[[nodiscard]] Errand first_errand_on(const Scenario& scenario, std::size_t index = 0) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = Sim::create(scenario);
    return first_errand(sim, sim.units().at(index).id);
}

/// The squared raw distance of `unit` from the middle of tile `from`.
[[nodiscard]] std::int64_t gap2(const Unit& unit, Fixed x, Fixed y) {
    const std::int64_t dx = static_cast<std::int64_t>(unit.x.raw) - x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(unit.y.raw) - y.raw;
    return (dx * dx) + (dy * dy);
}

// --- THE TARGET ---------------------------------------------------------------------------------

TEST(WorkTarget, ASeekScavengerTakesTheNearerOfAPileAndAPoolEachWayRound) {
    const Spawn seeker = on(UnitKind::Scavenger, 100, kRow, Posture::Seek);
    const Errand pool = first_errand_on(field({seeker}, {pile(120, kRow)}, {Pool{90, kRow}}));
    EXPECT_EQ(pool.stance, Stance::Deploy) << "the pool was the nearer";
    EXPECT_EQ(pool.at, (Tile{90, kRow}));
    const Errand litter = first_errand_on(field({seeker}, {pile(110, kRow)}, {Pool{80, kRow}}));
    EXPECT_EQ(litter.stance, Stance::Fetch) << "the pile was the nearer";
    EXPECT_EQ(litter.at, (Tile{110, kRow}));
}

TEST(WorkTarget, WithTheStoreFullAPileIsNoWorkAndAPoolStillIs) {
    const Spawn seeker = on(UnitKind::Scavenger, 100, kRow, Posture::Seek);
    Scenario full = field({seeker}, {pile(106, kRow)}, {Pool{80, kRow}});
    full.start_ore = full.store_capacity;
    EXPECT_EQ(first_errand_on(full).stance, Stance::Deploy);
    full.pools.clear();
    const Errand none = first_errand_on(full);
    EXPECT_EQ(none.stance, Stance::Idle) << "it went for scrap there is no room for";
}

TEST(WorkTarget, WhatItsOwnRadarDoesNotReachIsNoWork) {
    const Spawn seeker = on(UnitKind::Scavenger, 100, kRow, Posture::Seek);
    EXPECT_EQ(first_errand_on(field({seeker}, {pile(145, kRow)}, {Pool{55, kRow}})).stance,
              Stance::Idle);
    const Spawn truck = on(UnitKind::ServiceTruck, 100, kRow, Posture::Seek);
    Spawn hurt = on(UnitKind::Tank, 145, kRow, Posture::Stand);
    hurt.hp = 50;
    EXPECT_EQ(first_errand_on(field({truck, hurt})).stance, Stance::Idle);
}

TEST(WorkTarget, TwoSeekersDoNotTakeTheSamePile) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = Sim::create(field({on(UnitKind::Scavenger, 100, kRow, Posture::Seek),
                                 on(UnitKind::Scavenger, 100, kRow + 4, Posture::Seek)},
                                {pile(120, kRow + 2)}, {Pool{70, kRow + 2}}));
    run(sim, 60);
    const Stance a = sim.units().at(0).stance;
    const Stance b = sim.units().at(1).stance;
    EXPECT_TRUE((a == Stance::Fetch && b == Stance::Deploy)
                || (a == Stance::Deploy && b == Stance::Fetch))
        << to_string(a) << " and " << to_string(b);
}

TEST(WorkTarget, EqualTargetsResolveAlikeInBothUnitOrders) {
    // A unit stands on its tile's corner and a pile on its tile's middle: 90 and 109 are as near.
    // A bystander before or after it in the table changes its id and its beat, and nothing else.
    const Spawn seeker = on(UnitKind::Scavenger, 100, kRow, Posture::Seek);
    const Spawn truck = on(UnitKind::ServiceTruck, 100, kRow, Posture::Seek);
    const Spawn other = on(UnitKind::Tank, 60, 60, Posture::Stand);
    Spawn west = on(UnitKind::Tank, 85, kRow, Posture::Stand);
    Spawn east = on(UnitKind::Tank, 115, kRow, Posture::Stand);
    west.hp = 50;
    east.hp = 50;
    for (const bool swapped : {false, true}) {
        const std::size_t at = swapped ? 1 : 0;
        const auto with = [&](const Spawn& unit) {
            return swapped ? std::vector<Spawn>{other, unit} : std::vector<Spawn>{unit, other};
        };
        const Errand piles
            = first_errand_on(field(with(seeker), {pile(109, kRow), pile(90, kRow)}), at);
        EXPECT_EQ(piles.at, (Tile{109, kRow})) << "a tie of piles goes to the first laid";
        const Errand pools
            = first_errand_on(field(with(seeker), {}, {Pool{90, kRow}, Pool{109, kRow}}), at);
        EXPECT_EQ(pools.at, (Tile{90, kRow})) << "a tie of pools goes to the map's first";
        const Errand both
            = first_errand_on(field(with(seeker), {pile(109, kRow)}, {Pool{90, kRow}}), at);
        EXPECT_EQ(both.stance, Stance::Fetch) << "a tie of the two is the pile, which costs less";
        std::vector<Spawn> ward = with(truck);
        ward.push_back(east);
        ward.push_back(west);
        EXPECT_EQ(first_errand_on(field(ward), at).at, (Tile{115, kRow})) << "the lower id";
    }
}

// --- SEEK ---------------------------------------------------------------------------------------

TEST(WorkerSeek, AScavengerWorksWhatItSeesAndGoesHome) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = Sim::create(field({on(UnitKind::Scavenger, 100, kRow, Posture::Seek)},
                                {pile(120, kRow), pile(130, kRow)}));
    const UnitId id = sim.units().at(0).id;
    run(sim, 1500);
    EXPECT_TRUE(sim.scraps().empty()) << "it left work in sight undone";
    EXPECT_NEAR(sim.find(id)->x.floor_int(), 100, 2) << "it did not come home";
    EXPECT_EQ(sim.find(id)->stance, Stance::Idle);
}

TEST(WorkerSeek, ATruckDrivesToAHurtFriendItCanSeeAndComesHomeAfter) {
    const world::ScopedGround level(testing::level_ground());
    Spawn hurt = on(UnitKind::Tank, 130, kRow, Posture::Stand);
    hurt.hp = 60;
    Sim sim = Sim::create(field({on(UnitKind::ServiceTruck, 100, kRow, Posture::Seek), hurt}));
    const UnitId truck = sim.units().at(0).id;
    const UnitId tank = sim.units().at(1).id;
    run(sim, 1800);
    EXPECT_EQ(sim.find(tank)->hp, profile(UnitKind::Tank).hp) << "it was not mended";
    EXPECT_NEAR(sim.find(truck)->x.floor_int(), 100, 2) << "it did not come home";
    EXPECT_EQ(sim.find(truck)->stance, Stance::Idle);
}

TEST(WorkerSeek, AMoveOrderMovesHome) {
    // The order is obeyed first: the pile beside the way is passed by until it has arrived.
    const world::ScopedGround level(testing::level_ground());
    Sim sim = Sim::create(
        field({on(UnitKind::Scavenger, 60, kRow, Posture::Seek)}, {pile(120, kRow + 15)}));
    const UnitId id = sim.units().at(0).id;
    sim.enqueue(Order{id, orders::MoveTo{Fixed::from_int(140), Fixed::from_int(kRow)}});
    int reached = -1;
    for (int t = 0; t < 2400; ++t) {
        sim.step();
        if (reached < 0 && sim.find(id)->x.floor_int() >= 138) {
            reached = t;
            EXPECT_EQ(sim.scraps().size(), 1U) << "it stopped to work on the way";
        }
    }
    ASSERT_GE(reached, 0) << "it did not go where it was sent";
    EXPECT_TRUE(sim.scraps().empty()) << "the order ended its stance";
    EXPECT_NEAR(sim.find(id)->x.floor_int(), 140, 2) << "home is where he sent it";
    EXPECT_NEAR(sim.find(id)->y.floor_int(), kRow, 2);
}

TEST(WorkerSeek, AStanceSetWhileItDrivesIsPostedWhereItWasSent) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = Sim::create(field({Spawn{UnitKind::Scavenger, Side::Player, 60, kRow}}));
    const UnitId id = sim.units().at(0).id;
    sim.enqueue(Order{id, orders::MoveTo{Fixed::from_int(140), Fixed::from_int(kRow)}});
    run(sim, 100);
    sim.enqueue(Order{id, orders::SetPosture{Posture::Leash}});
    run(sim, 1200);
    EXPECT_NEAR(sim.find(id)->x.floor_int(), 140, 2);
    EXPECT_EQ(sim.find(id)->post_x.floor_int(), 140) << "posted half way there";
}

TEST(WorkerSeek, WorkItCannotReachIsGivenUpAndNotPlannedToEveryBeat) {
    world::MapGround ground = testing::level_ground();
    wall(ground, 108, 116, kRow - 4, kRow - 4);
    wall(ground, 108, 116, kRow + 4, kRow + 4);
    wall(ground, 108, 108, kRow - 4, kRow + 4);
    wall(ground, 116, 116, kRow - 4, kRow + 4);
    const world::ScopedGround level(std::move(ground));
    Spawn hurt = on(UnitKind::Tank, 112, kRow, Posture::Stand);
    hurt.hp = 60;
    Sim mine = Sim::create(
        field({on(UnitKind::Scavenger, 100, kRow, Posture::Seek)}, {}, {Pool{112, kRow}}));
    Sim mend = Sim::create(field({on(UnitKind::ServiceTruck, 100, kRow, Posture::Seek), hurt}));
    for (Sim* sim : {&mine, &mend}) {
        run(*sim, 1500);
        EXPECT_LE(sim->route_plans(), 10U);
        EXPECT_EQ(sim->units().at(0).stance, Stance::Idle);
        EXPECT_NEAR(sim->units().at(0).x.floor_int(), 100, 2);
    }
}

// --- LEASH --------------------------------------------------------------------------------------

/// The furthest a leash scavenger posted at (100, kRow) got from its post in `ticks`, squared raw.
[[nodiscard]] std::int64_t furthest(Sim& sim, int ticks) {
    const UnitId id = sim.units().at(0).id;
    const Fixed x = sim.units().at(0).x;
    const Fixed y = sim.units().at(0).y;
    std::int64_t out = 0;
    for (int t = 0; t < ticks; ++t) {
        sim.step();
        out = std::max(out, gap2(*sim.find(id), x, y));
    }
    return out;
}

TEST(WorkerLeash, ItWorksInsideItsLeashNeverPassesItAndReturns) {
    // 20 tiles of leash: the pile at 18 is work, those at 24 and 30 are in plain sight and are not.
    const world::ScopedGround level(testing::level_ground());
    Sim sim
        = Sim::create(field({on(UnitKind::Scavenger, 100, kRow, Posture::Leash)},
                            {pile(118, kRow), pile(124, kRow), pile(70, kRow)}, {Pool{100, 153}}));
    const std::int64_t leash = sim.units().at(0).leash_raw;
    const std::int64_t far2 = furthest(sim, 1500);
    EXPECT_GT(far2, leash * leash / 2) << "it never went to work";
    EXPECT_LE(far2, leash * leash) << "it passed its leash";
    EXPECT_EQ(sim.scraps().size(), 2U);
    EXPECT_NEAR(sim.units().at(0).x.floor_int(), 100, 2) << "it did not come back";
    EXPECT_EQ(sim.units().at(0).kind, UnitKind::Scavenger);
}

TEST(WorkerLeash, WorkOnlyReachedByGoingRoundOutsideTheLeashIsLeft) {
    // The pile is 10 tiles off behind a wall 60 long: the way round leaves the leash.
    world::MapGround ground = testing::level_ground();
    wall(ground, 105, 106, kRow - 30, kRow + 30);
    const world::ScopedGround level(std::move(ground));
    Sim sim = Sim::create(
        field({on(UnitKind::Scavenger, 100, kRow, Posture::Leash)}, {pile(110, kRow)}));
    const std::int64_t leash = sim.units().at(0).leash_raw;
    EXPECT_LE(furthest(sim, 2400), leash * leash) << "it passed its leash going round";
    EXPECT_NEAR(sim.units().at(0).x.floor_int(), 100, 2);
    EXPECT_NEAR(sim.units().at(0).y.floor_int(), kRow, 2);
    EXPECT_EQ(sim.scraps().size(), 1U);
}

TEST(WorkerLeash, ATruckLeavesAPatientPastItsLeash) {
    const world::ScopedGround level(testing::level_ground());
    Spawn hurt = on(UnitKind::Tank, 125, kRow, Posture::Stand);
    hurt.hp = 60;
    Sim sim = Sim::create(field({on(UnitKind::ServiceTruck, 100, kRow, Posture::Leash), hurt}));
    EXPECT_EQ(furthest(sim, 600), 0) << "the patient is 25 tiles off, the leash 20";
}

// --- HUNT ---------------------------------------------------------------------------------------

/// The compass of a hunt: which way the unit went over each second, one letter per change of way.
[[nodiscard]] std::string ways(Sim& sim, UnitId id, int ticks, std::vector<Tile>* path = nullptr) {
    std::string out;
    Unit before = *sim.find(id);
    for (int t = 1; t <= ticks; ++t) {
        sim.step();
        if (t % 30 != 0) {
            continue;
        }
        const Unit now = *sim.find(id);
        const int dx = now.x.raw - before.x.raw;
        const int dy = now.y.raw - before.y.raw;
        before = now;
        if (path != nullptr) {
            path->push_back(tile_at(now));
        }
        if (std::max(std::abs(dx), std::abs(dy)) < 3 * Fixed::kOne
            || std::min(std::abs(dx), std::abs(dy)) * 4 > std::max(std::abs(dx), std::abs(dy))) {
            continue; // turning
        }
        const char way = std::abs(dx) > std::abs(dy) ? (dx > 0 ? 'E' : 'W') : (dy > 0 ? 'N' : 'S');
        if (out.empty() || out.back() != way) {
            out += way;
        }
    }
    return out;
}

TEST(WorkerHunt, WithABareRadarItCrossesTheMapAndTurnsLeftAtEachEdgeTheSameWayTwice) {
    // It has never moved, so it sets off away from its own base (10, 128): due east.
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : {UnitKind::Scavenger, UnitKind::ServiceTruck}) {
        std::vector<Tile> first;
        std::vector<Tile> second;
        Sim sim = Sim::create(field({on(kind, 40, kRow, Posture::Hunt)}));
        Sim again = sim;
        const std::string way = ways(sim, sim.units().at(0).id, 4500, &first);
        EXPECT_EQ(way.substr(0, 3), "ENW") << way;
        EXPECT_EQ(ways(again, again.units().at(0).id, 4500, &second), way);
        EXPECT_EQ(first, second);
        const bool crossed = std::any_of(first.begin(), first.end(),
                                         [](const Tile& at) { return at.first > 245; });
        EXPECT_TRUE(crossed) << "it never reached the far side of the map";
    }
}

/// A hunt east along y 128 into a dead end at x 100, its sides closed as asked.
[[nodiscard]] std::string dead_end(bool left, bool right) {
    world::MapGround ground = testing::level_ground();
    wall(ground, 100, 101, 90, 170);
    if (left) {
        wall(ground, 60, 100, kRow + 2, kRow + 3);
    }
    if (right) {
        wall(ground, 60, 100, kRow - 3, kRow - 2);
    }
    const world::ScopedGround level(std::move(ground));
    Sim sim = Sim::create(field({on(UnitKind::Scavenger, 50, kRow, Posture::Hunt)}));
    return ways(sim, sim.units().at(0).id, 660).substr(0, 2);
}

TEST(WorkerHunt, AtGroundItCannotEnterItTurnsLeftElseRightElseBack) {
    EXPECT_EQ(dead_end(false, false), "EN");
    EXPECT_EQ(dead_end(true, false), "ES");
    EXPECT_EQ(dead_end(true, true), "EW");
}

TEST(WorkerHunt, ItGoesOnInItsLastHeading) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = Sim::create(field({Spawn{UnitKind::Scavenger, Side::Player, 128, 100}}));
    const UnitId id = sim.units().at(0).id;
    sim.enqueue(Order{id, orders::MoveTo{Fixed::from_int(128), Fixed::from_int(70)}});
    run(sim, 400);
    ASSERT_EQ(sim.find(id)->stance, Stance::Idle);
    sim.enqueue(Order{id, orders::SetPosture{Posture::Hunt}});
    EXPECT_EQ(ways(sim, id, 240), "S") << "it was last going south";
}

TEST(WorkerHunt, ItLeavesACorner) {
    const world::ScopedGround level(testing::level_ground());
    Scenario scenario = field({on(UnitKind::Scavenger, 252, 252, Posture::Hunt)});
    scenario.bases = {{{128, 128}, {10, 10}}}; // so it sets off straight into the corner
    Sim sim = Sim::create(scenario);
    run(sim, 900);
    const Tile at = tile_at(sim.units().at(0));
    EXPECT_LT(std::min(at.first, at.second), 230) << at.first << "," << at.second;
}

TEST(WorkerHunt, AParkedCrowdDoesNotHoldIt) {
    // Three parked friends fill the lane: no ground is shut, and it must not stand behind them.
    world::MapGround ground = testing::level_ground();
    wall(ground, 60, 130, kRow + 3, kRow + 4);
    wall(ground, 60, 130, kRow - 4, kRow - 3);
    const world::ScopedGround level(std::move(ground));
    Sim sim = Sim::create(field({on(UnitKind::Scavenger, 66, kRow, Posture::Hunt),
                                 on(UnitKind::Tank, 90, kRow - 2, Posture::Stand),
                                 on(UnitKind::Tank, 90, kRow, Posture::Stand),
                                 on(UnitKind::Tank, 90, kRow + 2, Posture::Stand)}));
    const UnitId id = sim.units().at(0).id;
    bool met = false;
    bool left = false;
    for (int t = 0; t < 1800; ++t) {
        sim.step();
        const int x = sim.find(id)->x.floor_int();
        met = met || (x >= 84 && x < 90);
        left = left || (met && x < 60) || x > 95;
    }
    EXPECT_TRUE(met) << "the rig never held it";
    EXPECT_TRUE(left) << "it stood behind them for ever, at x " << sim.find(id)->x.floor_int();
}

TEST(WorkerHunt, HeldToOneTileForTenSecondsItTakesTheNextTurn) {
    // Rock on every side but one crooked way west. There is open ground 16 tiles off to the east
    // and the north, sealed: the planner refuses the first, and only the clock moves it on to the
    // next turn, and then to the one that has a way.
    world::MapGround ground = testing::level_ground();
    wall(ground, 95, 130, 100, 156);
    const auto clear = [&ground](int x0, int x1, int y0, int y1) {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                ground.solid.at((static_cast<std::size_t>(y) * kSide) + static_cast<std::size_t>(x))
                    = 0;
            }
        }
    };
    clear(100, 100, kRow, kRow + 1);
    clear(95, 100, kRow + 1, kRow + 1);
    clear(115, 117, kRow - 1, kRow + 1);
    clear(99, 101, kRow + 15, kRow + 17);
    const world::ScopedGround level(std::move(ground));
    Sim sim = Sim::create(field({on(UnitKind::Scavenger, 100, kRow, Posture::Hunt)}));
    run(sim, 20 * kTicksPerSecond - 30);
    EXPECT_GE(sim.units().at(0).x.floor_int(), 99) << "it did not wait out its ten seconds";
    EXPECT_LE(sim.route_plans(), 4U) << "a no is a search of the whole map, asked every beat";
    run(sim, 10 * kTicksPerSecond);
    EXPECT_LT(sim.units().at(0).x.floor_int(), 95) << "nothing moved it on";
}

TEST(WorkerHunt, OnTheSeedsOwnGroundNoSteepFaceShutsItInForGood) {
    // Seed 1's base stands under a face that no straight way leaves on any of the four sides: only
    // the planner's slant does. Seed 42's roamer met one after three minutes and stood on it.
    for (const auto& [seed, ticks] : {std::pair{1ULL, 3000}, std::pair{42ULL, 9000}}) {
        const std::array<std::array<int, 2>, 2> bases = skirmish(seed).bases;
        Scenario scenario
            = field({on(UnitKind::Scavenger, bases[0][0] + 6, bases[0][1] + 6, Posture::Hunt)});
        scenario.seed = seed;
        scenario.bases = bases;
        Sim sim = Sim::create(scenario);
        Tile last{-1, -1};
        int still = 0;
        int longest = 0;
        for (int t = 0; t < ticks; ++t) {
            sim.step();
            const Tile at = tile_at(sim.units().at(0));
            still = at == last ? still + 1 : 0;
            longest = std::max(longest, still);
            last = at;
        }
        EXPECT_LE(longest, 2 * 10 * kTicksPerSecond) << "seed " << seed;
    }
}

TEST(WorkerHunt, AScavengerWorksAPileOnTheWayAndRoamsOnAndAPoolEndsIt) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = Sim::create(field({on(UnitKind::Scavenger, 40, kRow, Posture::Hunt)},
                                {pile(100, kRow + 20)}, {Pool{200, kRow}}));
    const UnitId id = sim.units().at(0).id;
    bool worked = false;
    for (int t = 0; t < 3000 && sim.find(id)->kind == UnitKind::Scavenger; ++t) {
        sim.step();
        worked = worked || (sim.scraps().empty() && sim.find(id)->x.floor_int() < 110);
    }
    EXPECT_TRUE(worked) << "it drove past a pile on its radar";
    EXPECT_EQ(sim.find(id)->kind, UnitKind::DeployedScavenger) << "it never found the pool";
    EXPECT_EQ(tile_at(*sim.find(id)), (Tile{200, kRow}));
}

TEST(WorkerHunt, ATruckMendsWhomItFindsAndRoamsOn) {
    const world::ScopedGround level(testing::level_ground());
    Spawn hurt = on(UnitKind::Tank, 110, kRow + 12, Posture::Stand);
    hurt.hp = 60;
    Sim sim = Sim::create(field({on(UnitKind::ServiceTruck, 40, kRow, Posture::Hunt), hurt}));
    int mended = -1;
    for (int t = 0; t < 3000; ++t) {
        sim.step();
        if (mended < 0 && sim.units().at(1).hp == profile(UnitKind::Tank).hp) {
            mended = t;
        }
        if (mended >= 0 && t == mended + 600) {
            break;
        }
    }
    ASSERT_GE(mended, 0) << "it drove past a hurt friend";
    EXPECT_GT(sim.units().at(0).x.floor_int(), 150) << "it kept its heading and went on";
}

// --- AN ORDER, A SIDE, A DUMP -------------------------------------------------------------------

TEST(WorkerOrders, AScavengerSentToAPoolIsNotReAimed) {
    const world::ScopedGround level(testing::level_ground());
    for (const Posture posture : {Posture::Seek, Posture::Leash, Posture::Hunt}) {
        Sim sim = Sim::create(field({on(UnitKind::Scavenger, 60, kRow, posture)},
                                    {pile(70, kRow + 3), pile(100, kRow)},
                                    {Pool{80, kRow + 6}, Pool{140, kRow}}));
        const UnitId id = sim.units().at(0).id;
        sim.enqueue(Order{id, orders::Deploy{140, kRow}});
        for (int t = 0; t < 1800 && sim.find(id)->kind == UnitKind::Scavenger; ++t) {
            sim.step();
        }
        EXPECT_EQ(sim.find(id)->kind, UnitKind::DeployedScavenger);
        EXPECT_EQ(tile_at(*sim.find(id)), (Tile{140, kRow})) << posture_row(posture).name;
    }
}

[[nodiscard]] std::string file(const std::string& side, const std::string& group = "") {
    return side + R"(
[[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[alien.group]]
kind = "scavenger"
count = 1
dx = 4
dy = 4
)" + group;
}

/// The aliens' first unit of `kind` in `text`'s battle.
[[nodiscard]] Unit alien(const std::string& text, UnitKind kind) {
    const app::ScenarioParse parse = app::load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    for (const Unit& unit : sim.units()) {
        if (unit.side == Side::Enemy && unit.kind == kind) {
            return unit;
        }
    }
    ADD_FAILURE() << "the file laid none";
    return {};
}

TEST(WorkerSide, ASidesStanceIsForItsGunsAndNoWordOfItReachesAWorker) {
    // `missions/easy` says `[alien] stance = "stand"`: its guns stand, its economy works.
    for (const PostureRow& row : kPostures) {
        const std::string said = "[alien]\nstance = \"" + std::string{row.name} + "\"\n";
        const Unit scavenger = alien(file(said), UnitKind::Scavenger);
        EXPECT_EQ(posture_row(scavenger.posture).name, "withdraw") << "the side said " << row.name;
        EXPECT_FALSE(scavenger.posture_written);
        EXPECT_EQ(alien(file(said), UnitKind::Tank).posture, row.posture);
    }
    const Unit told
        = alien(file("[alien]\nstance = \"seek\"\n", "stance = \"stand\"\n"), UnitKind::Scavenger);
    EXPECT_EQ(told.posture, Posture::Stand) << "its group's word does";
    // Read past the comment fold: a reworded row moves the wrap.
    std::string words;
    for (const char c : app::scenario_template()) {
        const bool gap = c == '\n' || c == '#' || c == ' ';
        if (!gap || (!words.empty() && words.back() != ' ')) {
            words += gap ? ' ' : c;
        }
    }
    EXPECT_NE(words.find("It is for its GUNS"), std::string::npos) << "the template must say so";
    EXPECT_NE(words.find("never idles the side's economy"), std::string::npos);
}

TEST(WorkerDump, ABattleOfWorkersDumpedAndReplayedIsTheSameBattle) {
    const std::string text = file("", "stance = \"hunt\"\n");
    const app::ScenarioParse parse = app::load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    Sim sim = Sim::create(skirmish(kSeed, parse.data));
    const auto miner = std::find_if(sim.units().begin(), sim.units().end(),
                                    [](const Unit& u) { return u.kind == UnitKind::Scavenger; });
    ASSERT_NE(miner, sim.units().end());
    const UnitId id = miner->id;
    app::DumpContext context;
    context.scenario = app::DumpSource{"workers.toml", text};
    // Roaming; then told `leash` in play and sent somewhere, working round that spot.
    for (int t = 0; t < 1500; ++t) {
        if (t == 700) {
            sim.enqueue(Order{id, orders::SetPosture{Posture::Leash}});
            sim.enqueue(Order{id, orders::MoveTo{sim.find(id)->x, Fixed::from_int(120)}});
        }
        sim.step();
        if (t != 600 && t != 1499) {
            continue;
        }
        std::string error;
        const std::optional<app::Dump> dump
            = app::parse_dump(app::write_dump(sim, context), &error);
        ASSERT_TRUE(dump.has_value()) << error;
        const app::Dump read = dump.value_or(app::Dump{});
        const app::DumpReplay replay = app::replay_dump(read);
        ASSERT_TRUE(replay.ok) << replay.error;
        EXPECT_EQ(replay.hash, sim.state_hash()) << "at " << t;
        EXPECT_EQ(replay.state, read.state) << app::first_difference(read.state, replay.state);
    }
}

// --- THE MENU -----------------------------------------------------------------------------------

TEST(WorkerMenu, APodAndATugHaveNoWorkAndAreOfferedNoRowThatAsksForSome) {
    for (const UnitKind kind : {UnitKind::ServicePod, UnitKind::Tug}) {
        for (const Posture posture :
             {Posture::Seek, Posture::Hunt, Posture::Leash, Posture::Defend, Posture::Retaliate}) {
            EXPECT_FALSE(game::offers_stance(kind, posture))
                << to_string(kind) << " " << posture_row(posture).name;
        }
        for (const Posture posture : {Posture::Stand, Posture::Withdraw, Posture::Bolt}) {
            EXPECT_TRUE(game::offers_stance(kind, posture));
        }
    }
    for (const UnitKind kind : {UnitKind::Scavenger, UnitKind::ServiceTruck}) {
        for (const PostureRow& row : kPostures) {
            EXPECT_TRUE(game::offers_stance(kind, row.posture)) << row.name;
        }
    }
}

} // namespace
} // namespace protekt::sim

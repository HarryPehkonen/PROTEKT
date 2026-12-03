#include "protekt/sim/orders.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/sim/volume.hpp"
#include "protekt/world/world.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

/// SLICE G36: THE DEPLOYED SCAVENGER, the other two-form pair. The owner, 2026-12-02: "I can drive
/// right through the centre of a deployed scavenger. I shouldn't be able to."
///
/// `has_footprint` lists the deployed recycler, the factory, the power plant and round 18's
/// buildings; `DeployedScavenger` was never among them, so it was no solid to the mover
/// (`building_stops_units`) and none to the bolt (`advance_projectiles`). G26 fixed the recycler
/// pair and reported this one (memory: two-form-kinds-drive-through). Since G36 an extractor is a
/// SOLID BODY the size of its drawn hull (`extractor_body`, `extractor_solid_at`: the tiles the
/// 1.2 m square touches -- ONE tile on a pool's middle), not a footprint: a footprint would shut
/// the ground round the pool.
///
/// THIS FILE ASKS EVERY FORM ALONG EVERY PATH, as test_recycler_every_form.cpp does the recycler:
///   * Wheeled  -- a scavenger on wheels, an ordinary vehicle (a shoved body, not a wall);
///   * Counting -- a scavenger counting down to deploy on its pool (`deploy_ticks != 0`);
///   * Deployed -- the extractor.
/// The moving unit's centre must never come into the CORE, the square of the drawn hull round the
/// extractor's centre (`kExtractorBodyHalfRaw`), and must never stand on a tile the body is solid
/// on. Every form runs ONE hundred ticks (a count is 150): the Counting form must still be
/// counting when it ends (`holds`).
namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kPatch = 44;
constexpr int kTile = Fixed::kOne;
constexpr int kRunTicks = 100;
constexpr std::int64_t kCoreRaw = 3 * kTile / 10; ///< the drawn hull's half side, 0.3 tile

struct Level {
    int x{};
    int y{};
};

[[nodiscard]] Level find_open() {
    for (int y = 30; y < kMapTiles - 30 - kPatch; ++y) {
        for (int x = 30; x < kMapTiles - 60 - kPatch; ++x) {
            bool clear = true;
            for (int dy = 0; dy < kPatch && clear; ++dy) {
                for (int dx = 0; dx < kPatch && clear; ++dx) {
                    clear = world::sample(kSeed, x + dx, y + dy).terrain != world::Terrain::Crater;
                }
            }
            if (clear) {
                return Level{x, y};
            }
        }
    }
    return Level{-1, -1};
}

[[nodiscard]] Level centre_of(Level open) {
    return Level{open.x + (kPatch / 2), open.y + (kPatch / 2)};
}

[[nodiscard]] Spawn spawn(UnitKind kind, Side side, int x, int y) {
    Spawn s{};
    s.kind = kind;
    s.side = side;
    s.tile_x = x;
    s.tile_y = y;
    return s;
}

enum class Form : std::uint8_t { Wheeled, Counting, Deployed };

[[nodiscard]] std::string form_name(Form form) {
    switch (form) {
    case Form::Wheeled:
        return "Wheeled";
    case Form::Counting:
        return "CountingDown";
    case Form::Deployed:
        return "Deployed";
    }
    return "?";
}

/// The scavenger (unit 0) in `form`, on a pool at `c`; then `more`; then an enemy factory far off.
/// Counting and Deployed are made the way the game makes them: a Deploy order, stepped until the
/// count has begun (Counting) or has run out (Deployed).
[[nodiscard]] Sim rig(Form form, Level c, const std::vector<Spawn>& more) {
    Scenario scenario{};
    scenario.seed = kSeed;
    // A scavenger idle near a pool deploys on it by itself (`auto_deploy_step`), so the WHEELED
    // form is stood where no pool is.
    scenario.pools.push_back(form == Form::Wheeled ? Pool{c.x - 25, c.y} : Pool{c.x, c.y});
    scenario.spawns.push_back(spawn(UnitKind::Scavenger, Side::Player, c.x, c.y));
    scenario.spawns.insert(scenario.spawns.end(), more.begin(), more.end());
    scenario.spawns.push_back(spawn(UnitKind::Factory, Side::Enemy, 220, 220));
    Sim sim = Sim::create(scenario);
    if (form != Form::Wheeled) {
        sim.enqueue(Order{sim.units().at(0).id, orders::Deploy{c.x, c.y}});
        for (int t = 0; t < 400; ++t) {
            sim.step();
            const Unit& s = sim.units().at(0);
            if ((form == Form::Counting && s.deploy_ticks != 0)
                || (form == Form::Deployed && s.kind == UnitKind::DeployedScavenger)) {
                break;
            }
        }
    }
    return sim;
}

[[nodiscard]] bool holds(const Sim& sim, Form form) {
    const Unit& s = sim.units().at(0);
    switch (form) {
    case Form::Wheeled:
        return s.alive && s.kind == UnitKind::Scavenger && s.deploy_ticks == 0;
    case Form::Counting:
        return s.alive && s.kind == UnitKind::Scavenger && s.deploy_ticks != 0;
    case Form::Deployed:
        return s.alive && s.kind == UnitKind::DeployedScavenger;
    }
    return false;
}

/// How far `unit` is from the extractor body's centre, as the larger of the two axis gaps (the
/// body is a square): inside `kCoreRaw` is inside the drawn hull.
[[nodiscard]] std::int64_t gap_raw(const Unit& body, const Unit& unit) {
    return std::max(std::abs(static_cast<std::int64_t>(unit.x.raw) - body.x.raw),
                    std::abs(static_cast<std::int64_t>(unit.y.raw) - body.y.raw));
}

[[nodiscard]] constexpr std::int64_t tile_and_a_half() { return 3 * kTile / 2; }

[[nodiscard]] double tiles(std::int64_t raw) { return static_cast<double>(raw) / kTile; }

/// Whether `unit` stands on a tile unit 0 is solid on (0 for a wheeled scavenger: it has no body).
[[nodiscard]] int on_solid(const Sim& sim, const Unit& unit) {
    return building_solid_at(sim.units().at(0), unit.x.floor_int(), unit.y.floor_int()) ? 1 : 0;
}

/// How far west of the pool's tile a unit is stood to be JUST OUTSIDE the body of `form`: a pool's
/// middle is half a tile past its tile's corner, and a counting scavenger stands (within the arrive
/// radius) on the corner itself, so its body reaches a tile further out on the west.
[[nodiscard]] int just_outside(Form form) { return form == Form::Counting ? 2 : 1; }

/// The tank is sent along the row of the scavenger's own centre (unit 0's, whichever form: a
/// tile's corner or a pool's middle) to six tiles past it.
[[nodiscard]] Order drive_through(const Sim& sim, UnitId tank, Level c) {
    return Order{tank, orders::MoveTo{Fixed::from_int(c.x + 6), sim.units().at(0).y}};
}

class EveryScavengerForm : public ::testing::TestWithParam<Form> {};

// --- PATH 1: THE DRIVEN MOVE
// ------------------------------------------------------------------

TEST_P(EveryScavengerForm, ADrivenMoveNeverEntersTheScavenger) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(GetParam(), c, {spawn(UnitKind::Tank, Side::Player, c.x - 8, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(drive_through(sim, tank, c));
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    int solid = 0;
    bool reached = false;
    for (int t = 0; t < kRunTicks; ++t) {
        sim.step();
        nearest = std::min(nearest, gap_raw(sim.units().at(0), *sim.find(tank)));
        solid += on_solid(sim, *sim.find(tank));
        reached = reached || sim.find(tank)->x.raw > (c.x - 1) * kTile;
    }
    ASSERT_TRUE(holds(sim, GetParam())) << "the scavenger changed form during the test";
    EXPECT_TRUE(reached) << "the rig must drive the tank up to the scavenger";
    EXPECT_GE(nearest, kCoreRaw) << "the tank came " << tiles(nearest)
                                 << " tiles from the scavenger's centre: inside its drawn hull";
    EXPECT_EQ(solid, 0) << "ticks the tank stood on a tile the scavenger is solid on";
}

// --- PATH 2: THE STRAFE (the helm, driving straight at it)
// ----------------------------------------

TEST_P(EveryScavengerForm, TheHelmDrivenStraightAtItStops) {
    if (GetParam() == Form::Wheeled) {
        GTEST_SKIP() << "NOT THIS CAUSE, reported in G36: the helm's strafe (`apply_strafe`) asks "
                        "no vehicle at all, of any kind, so it passes through every ordinary "
                        "vehicle -- a tank, a bike, a wheeled scavenger. Red before and after.";
    }
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    // The helm drifts slowly (a hundredth of a tile a tick), so the tank is stood a tile short of
    // the scavenger, and the strafe is aimed along the line to its centre.
    Sim sim = rig(GetParam(), c,
                  {spawn(UnitKind::Tank, Side::Player, c.x - just_outside(GetParam()), c.y)});
    const UnitId tank = sim.units().at(1).id;
    const Unit& body = sim.units().at(0);
    const std::int64_t run_x = body.x.raw - sim.find(tank)->x.raw;
    const std::int64_t run_y = body.y.raw - sim.find(tank)->y.raw;
    const Fixed aim_y = Fixed::from_raw(static_cast<std::int32_t>(run_y * kTile / run_x));
    sim.enqueue(Order{tank, orders::TakeControl{}});
    sim.step();
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    int solid = 0;
    // A count is 150 ticks long: the Counting form is not watched past 100 of them.
    const int ticks = GetParam() == Form::Counting ? kRunTicks : 2 * kRunTicks;
    for (int t = 0; t < ticks; ++t) {
        sim.enqueue(Order{tank, orders::Strafe{Fixed::from_int(1), aim_y}});
        sim.step();
        nearest = std::min(nearest, gap_raw(sim.units().at(0), *sim.find(tank)));
        solid += on_solid(sim, *sim.find(tank));
    }
    ASSERT_TRUE(holds(sim, GetParam()));
    EXPECT_LT(nearest, tile_and_a_half()) << "the rig must drive the tank up to the scavenger";
    EXPECT_GE(nearest, kCoreRaw) << "the driven tank came " << tiles(nearest)
                                 << " tiles from the scavenger's centre: through its drawn hull";
    EXPECT_EQ(solid, 0) << "ticks the driven tank stood on a tile the scavenger is solid on";
}

// --- PATH 3: A SHOVE'S CARRY (a foe pushed at it)
// -------------------------------------------------

/// Where the pusher's own plan (`MoveTo` along the scavenger's row) first comes within `reach_raw`
/// of the scavenger's centre: the tile corner a foe is stood on so the pusher drives into it right
/// where its route skims the body. (-1, -1) when the plan never comes that near.
[[nodiscard]] Level skim_point(Form form, Level c, std::int64_t reach_raw) {
    Sim sim = rig(form, c, {spawn(UnitKind::Tank, Side::Player, c.x - 8, c.y)});
    const UnitId tank = sim.units().at(1).id;
    const Unit& body = sim.units().at(0);
    sim.enqueue(drive_through(sim, tank, c));
    std::int64_t ax = sim.find(tank)->x.raw;
    std::int64_t ay = sim.find(tank)->y.raw;
    sim.step();
    const Route& route = sim.find(tank)->route;
    for (std::uint8_t i = 0; i < route.count; ++i) {
        const std::int64_t bx
            = (static_cast<std::int64_t>(route.points.at(i).x) * kTile) + (kTile / 2);
        const std::int64_t by
            = (static_cast<std::int64_t>(route.points.at(i).y) * kTile) + (kTile / 2);
        for (int s = 0; s <= 64; ++s) {
            Unit probe{};
            probe.x = Fixed::from_raw(static_cast<std::int32_t>(ax + ((bx - ax) * s / 64)));
            probe.y = Fixed::from_raw(static_cast<std::int32_t>(ay + ((by - ay) * s / 64)));
            if (gap_raw(body, probe) < reach_raw) {
                return Level{static_cast<int>((probe.x.raw + (kTile / 2)) >> 16),
                             static_cast<int>((probe.y.raw + (kTile / 2)) >> 16)};
            }
        }
        ax = bx;
        ay = by;
    }
    return Level{-1, -1};
}

TEST_P(EveryScavengerForm, AVehicleShovedAtItIsNotCarriedIntoIt) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    // An unarmed enemy scavenger is stood ON the pusher's own planned route, where it first comes
    // within two and a half tiles of the body (`skim_point`), and the pusher is sent along it: it
    // drives into the foe beside the body and shoves it.
    const Level from{c.x - 8, c.y};
    const Level at = skim_point(GetParam(), c, (5 * kTile) / 2);
    ASSERT_GE(at.x, 0) << "the pusher's plan never comes near the scavenger";
    Sim sim = rig(GetParam(), c,
                  {spawn(UnitKind::Tank, Side::Player, from.x, from.y),
                   spawn(UnitKind::Scavenger, Side::Enemy, at.x, at.y)});
    const UnitId pusher = sim.units().at(1).id;
    const UnitId foe = sim.units().at(2).id;
    const std::int32_t foe_x = sim.find(foe)->x.raw;
    const std::int32_t foe_y = sim.find(foe)->y.raw;
    sim.enqueue(drive_through(sim, pusher, c));
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    std::int64_t carried = 0;
    int solid = 0;
    for (int t = 0; t < kRunTicks; ++t) {
        sim.step();
        const Unit& f = *sim.find(foe);
        if (f.alive) {
            nearest = std::min(nearest, gap_raw(sim.units().at(0), f));
            const std::int64_t dx = f.x.raw - foe_x;
            const std::int64_t dy = f.y.raw - foe_y;
            carried = std::max(carried, isqrt((dx * dx) + (dy * dy)));
            solid += on_solid(sim, f);
        }
    }
    ASSERT_TRUE(holds(sim, GetParam()));
    EXPECT_GT(carried, kTile / 4) << "the rig must actually shove the foe";
    EXPECT_GE(nearest, kCoreRaw) << "the shoved foe was carried " << tiles(nearest)
                                 << " tiles from the scavenger's centre: into its drawn hull";
    EXPECT_EQ(solid, 0) << "ticks the shoved foe stood on a tile the scavenger is solid on";
}

// --- PATH 4: A JUMP'S LANDING
// ---------------------------------------------------------------------

TEST_P(EveryScavengerForm, AJumpAtItNeverLandsInIt) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    bool any_flew = false;
    // The jump is made from each of several distances out, so one of them lands on the body.
    for (int out = 2; out <= 6; ++out) {
        Sim sim = rig(GetParam(), c, {spawn(UnitKind::Tank, Side::Player, c.x - 9, c.y)});
        const UnitId tank = sim.units().at(1).id;
        sim.enqueue(drive_through(sim, tank, c));
        bool jumped = false;
        int solid = 0;
        std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
        for (int t = 0; t < kRunTicks; ++t) {
            const Unit& u = *sim.find(tank);
            if (!jumped && u.x.raw >= (c.x - out) * kTile) {
                sim.enqueue(Order{tank, orders::Jump{}});
                jumped = true;
            }
            sim.step();
            any_flew = any_flew || airborne(*sim.find(tank));
            nearest = std::min(nearest, gap_raw(sim.units().at(0), *sim.find(tank)));
            // On the ground only: a jump may CLEAR a low body (a counting scavenger is 1.8 m tall,
            // G16) and is over its tile in the air; what it may not do is LAND on one.
            solid += airborne(*sim.find(tank)) ? 0 : on_solid(sim, *sim.find(tank));
        }
        ASSERT_TRUE(holds(sim, GetParam()));
        EXPECT_GE(nearest, kCoreRaw) << "jumping from " << out << " tiles out the tank came "
                                     << tiles(nearest) << " tiles from the scavenger's centre";
        EXPECT_EQ(solid, 0) << "jumping from " << out << " tiles out: ticks on a solid tile";
    }
    EXPECT_TRUE(any_flew) << "the rig must actually jump";
}

// --- PATH 5: THE ROUTE PLANNER
// --------------------------------------------------------------------

TEST_P(EveryScavengerForm, ARoutePlannedPastItGoesRoundIt) {
    if (GetParam() == Form::Wheeled) {
        GTEST_SKIP() << "A vehicle is not a wall: the planner plans through every ordinary vehicle "
                        "(a wheeled scavenger included) and the mover steps aside for it or "
                        "shoves it, so a plan through one is the design. Red before and after.";
    }
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(GetParam(), c, {spawn(UnitKind::Tank, Side::Player, c.x - 8, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(drive_through(sim, tank, c));
    std::int64_t ax = sim.find(tank)->x.raw;
    std::int64_t ay = sim.find(tank)->y.raw;
    sim.step();
    const Route& route = sim.find(tank)->route;
    ASSERT_TRUE(route.has_goal);
    ASSERT_GT(route.count, 0) << "a plan was made";
    const Unit& body = sim.units().at(0);
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    int solid = 0;
    for (std::uint8_t i = 0; i < route.count; ++i) {
        const std::int64_t bx
            = (static_cast<std::int64_t>(route.points.at(i).x) * kTile) + (kTile / 2);
        const std::int64_t by
            = (static_cast<std::int64_t>(route.points.at(i).y) * kTile) + (kTile / 2);
        for (int s = 0; s <= 64; ++s) {
            Unit probe{};
            probe.x = Fixed::from_raw(static_cast<std::int32_t>(ax + ((bx - ax) * s / 64)));
            probe.y = Fixed::from_raw(static_cast<std::int32_t>(ay + ((by - ay) * s / 64)));
            nearest = std::min(nearest, gap_raw(body, probe));
            solid += building_solid_at(body, probe.x.floor_int(), probe.y.floor_int()) ? 1 : 0;
        }
        ax = bx;
        ay = by;
    }
    ASSERT_TRUE(holds(sim, GetParam()));
    EXPECT_GE(nearest, kCoreRaw) << "the planned route runs " << tiles(nearest)
                                 << " tiles from the scavenger's centre: through its drawn hull";
    EXPECT_EQ(solid, 0) << "points of the plan on a tile the scavenger is solid on";
}

// --- PATH 6: THE BOLT
// -----------------------------------------------------------------------------

[[nodiscard]] Unit unit_at(std::uint32_t id, UnitKind kind, Side side, Level at, int dx_raw,
                           int dy_raw = 0) {
    Unit unit{};
    unit.id = UnitId{id};
    unit.kind = kind;
    unit.side = side;
    unit.x = Fixed::from_raw(at.x * kTile + dx_raw);
    unit.y = Fixed::from_raw(at.y * kTile + dy_raw);
    unit.hp = spec_of(kind).hp;
    return unit;
}

[[nodiscard]] Level find_level() {
    for (int y = 40; y < kMapTiles - 40; ++y) {
        for (int x = 40; x < kMapTiles - 60; ++x) {
            const int h0 = world::sample(kSeed, x, y).height;
            bool level = true;
            for (int dy = -5; dy <= 5 && level; ++dy) {
                for (int dx = 0; dx <= 20 && level; ++dx) {
                    const world::Tile t = world::sample(kSeed, x + dx, y + dy);
                    level = t.terrain != world::Terrain::Crater && std::abs(t.height - h0) <= 30;
                }
            }
            if (level) {
                return Level{x, y};
            }
        }
    }
    return Level{-1, -1};
}

/// The scavenger of `form` as a bare unit on a pool's middle, 8 tiles east of `at`, for the bolt.
[[nodiscard]] Unit scavenger_unit(Form form, Level at) {
    Unit s = unit_at(2, form == Form::Deployed ? UnitKind::DeployedScavenger : UnitKind::Scavenger,
                     Side::Player, at, (8 * kTile) + (kTile / 2), kTile / 2);
    if (form == Form::Counting) {
        s.stance = Stance::Deploy;
        s.guard_x = s.x;
        s.guard_y = s.y;
        s.deploy_ticks = 5;
    }
    return s;
}

TEST_P(EveryScavengerForm, ABoltAcrossItHitsItAndNotTheTankBehindIt) {
    const Level at = find_level();
    ASSERT_GE(at.x, 0);
    // Lanes through the body's middle and a quarter tile off it: both inside the drawn hull
    // (0.3 tile each way), and both outside the half-tile bolt circle only up to a point.
    for (const int lane : {kTile / 2, (kTile / 2) + (kTile / 4)}) {
        std::vector<Unit> units{unit_at(1, UnitKind::Turret, Side::Enemy, at, 0, lane),
                                scavenger_unit(GetParam(), at),
                                unit_at(3, UnitKind::Tank, Side::Player, at, 15 * kTile, lane)};
        Projectile bolt = launch(units[0], units[2], 10, kSeed);
        bolt.learns = false;
        std::vector<Projectile> flight{bolt};
        std::vector<Impact> impacts;
        std::vector<Landing> landings;
        for (int tick = 0; tick < 400 && !flight.empty(); ++tick) {
            advance_projectiles(flight, units, impacts, landings, kSeed);
        }
        const bool tank_hurt = units[2].hp < spec_of(units[2].kind).hp;
        const bool scavenger_hurt = units[1].hp < spec_of(units[1].kind).hp;
        EXPECT_FALSE(tank_hurt) << "lane " << lane << ": the bolt flew through the "
                                << form_name(GetParam()) << " scavenger into the tank behind it";
        EXPECT_TRUE(scavenger_hurt) << "lane " << lane << ": the scavenger takes the bolt";
    }
}

/// A bolt level at `z` height units across the extractor (the lane through its middle), and
/// whether the extractor took it and the tank behind did not.
struct Crossing {
    bool scavenger_hurt{};
    bool tank_hurt{};
};

[[nodiscard]] Crossing bolt_across(Form form, std::int64_t z_units) {
    const Level at = find_level();
    std::vector<Unit> units{unit_at(1, UnitKind::Turret, Side::Enemy, at, 0, kTile / 2),
                            scavenger_unit(form, at),
                            unit_at(3, UnitKind::Tank, Side::Player, at, 15 * kTile, kTile / 2)};
    Projectile bolt = launch(units[0], units[2], 10, kSeed);
    bolt.learns = false;
    // `z` is measured from the terrain datum, so the height is taken above the ground under the
    // body.
    bolt.z = Fixed::from_raw(ground_height(kSeed, units[1].x, units[1].y).raw
                             + static_cast<std::int32_t>(z_units * kTile));
    bolt.vz = Fixed{};
    bolt.gravity = Fixed{};
    std::vector<Projectile> flight{bolt};
    std::vector<Impact> impacts;
    std::vector<Landing> landings;
    for (int tick = 0; tick < 400 && !flight.empty(); ++tick) {
        advance_projectiles(flight, units, impacts, landings, kSeed);
    }
    return Crossing{units[1].hp < spec_of(units[1].kind).hp,
                    units[2].hp < spec_of(units[2].kind).hp};
}

// The extractor is DRAWN 6.2 m tall (test_scene.cpp). A bolt hurt a unit only between 8 and 65.6
// height units (0.25 to 2.05 m: `body_bottom`, `body_top`), so before G36 one crossing the
// extractor at 3 m -- or at 5 m, a shell's height -- flew through the upper 4 m of the drawn hull.
// THIS is the red the owner's "shoot right through" had: a flat lane at the old band was already
// stopped by the ordinary hit circle, and `ABoltAcrossItHitsItAndNotTheTankBehindIt` passed on the
// tree before G36 in every form.
TEST(DeployedScavenger, ABoltCrossingAboveTheOldHitBandIsStoppedByTheDrawnHull) {
    ASSERT_GE(find_level().x, 0);
    for (const std::int64_t z : {100, 150, 190}) { // 3.1 m, 4.7 m, 5.9 m: under the 6.45 m top
        const Crossing crossing = bolt_across(Form::Deployed, z);
        EXPECT_FALSE(crossing.tank_hurt) << "the bolt crossing at " << z << " units flew through";
        EXPECT_TRUE(crossing.scavenger_hurt) << "the extractor takes the bolt at " << z << " units";
    }
}

INSTANTIATE_TEST_SUITE_P(G36, EveryScavengerForm,
                         ::testing::Values(Form::Wheeled, Form::Counting, Form::Deployed),
                         [](const ::testing::TestParamInfo<Form>& info) {
                             return form_name(info.param);
                         });

// --- THE DESIGN: A BODY THE SIZE OF THE HULL, NOT A FOOTPRINT
// ---------------------------------------

TEST(DeployedScavenger, TheTestsCoreIsTheSimsBodyHalfSide) {
    EXPECT_EQ(kCoreRaw, kExtractorBodyHalfRaw);
}

TEST(DeployedScavenger, ItIsNotOnAFootprintAndItsBodyIsTheOneTileItStandsOn) {
    Unit unit{};
    unit.kind = UnitKind::DeployedScavenger;
    unit.x = Fixed::from_raw((50 * kTile) + (kTile / 2));
    unit.y = Fixed::from_raw((60 * kTile) + (kTile / 2));
    EXPECT_FALSE(has_footprint(UnitKind::DeployedScavenger)) << "a footprint would shut the pool";
    EXPECT_TRUE(has_solid_body(unit.kind));
    int solid_tiles = 0;
    for (int ty = 55; ty <= 65; ++ty) {
        for (int tx = 45; tx <= 55; ++tx) {
            solid_tiles += building_solid_at(unit, tx, ty) ? 1 : 0;
        }
    }
    EXPECT_EQ(solid_tiles, 1) << "on a pool's middle the body is exactly the pool's own tile";
    EXPECT_TRUE(building_solid_at(unit, 50, 60));
    // Stood on a tile's corner (a scenario's spawn) the 1.2 m hull straddles four.
    unit.x = Fixed::from_int(50);
    unit.y = Fixed::from_int(60);
    solid_tiles = 0;
    for (int ty = 55; ty <= 65; ++ty) {
        for (int tx = 45; tx <= 55; ++tx) {
            solid_tiles += building_solid_at(unit, tx, ty) ? 1 : 0;
        }
    }
    EXPECT_EQ(solid_tiles, 4);
}

TEST(DeployedScavenger, ThePoolsOtherTilesStayOpenToEveryVehicle) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    const Sim sim = rig(Form::Deployed, c, {});
    ASSERT_TRUE(holds(sim, Form::Deployed));
    const std::vector<Unit>& units = sim.units();
    for (int ty = c.y - 3; ty <= c.y + 3; ++ty) {
        for (int tx = c.x - 3; tx <= c.x + 3; ++tx) {
            const bool own = tx == c.x && ty == c.y;
            EXPECT_EQ(building_stops_units(units, tx, ty), own)
                << "tile (" << tx - c.x << ", " << ty - c.y << ") from the pool";
        }
    }
}

TEST(DeployedScavenger, ALoneUnitStoodOnTheBodyDrivesOut) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    // A tank stood on the pool's own tile BEFORE the scavenger deploys on it (a scenario may):
    // the body must not hold it in.
    Sim sim = rig(Form::Deployed, c, {spawn(UnitKind::Tank, Side::Player, c.x, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(c.x - 8), Fixed::from_int(c.y)}});
    for (int t = 0; t < 120; ++t) {
        sim.step();
    }
    EXPECT_LT(sim.find(tank)->x.raw, (c.x - 3) * kTile) << "held inside the extractor's body";
}

TEST(DeployedScavenger, TheScavengerStillDeploysOnItsPoolWhereItIsSent) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    const Sim sim
        = rig(Form::Deployed, c, {spawn(UnitKind::Scavenger, Side::Player, c.x - 8, c.y)});
    EXPECT_TRUE(holds(sim, Form::Deployed)) << "its own body must not stop its own deploy";
}

} // namespace
} // namespace protekt::sim

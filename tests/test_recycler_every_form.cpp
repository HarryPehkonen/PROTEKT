#include "protekt/sim/orders.hpp"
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

/// SLICE G26: THE RECYCLER, ALL OF IT. The owner, 2026-11-29: "I can still go right through at
/// least an undeployed recycler. I thought that was fixed." and "Yes, you should not be able to
/// shoot through an undeployed recycler."
///
/// G14 made the DEPLOYED hull solid (`kDeployedRecyclerMask`) and said in its own report that the
/// wheeled recycler, and one counting down to deploy, could still be driven and shot through. That
/// is because, to the sim, a wheeled recycler was an ordinary vehicle: a body gap of three quarters
/// of a tile (`kBodyRadiusRaw`), a bolt circle of half a tile (`kProjectileHitRadius`) up to 2 m,
/// the strafe asking no vehicle at all, the shove's carry asking no vehicle at all, and a recycler
/// COUNTING DOWN not even a vehicle (`vehicle_in_the_way` skips `deploy_ticks != 0`). It was drawn
/// 9.4 m across and 20.8 m long. Since G26 every form of it is a solid in the ground
/// (`building_solid_at`), so every path that asks the ground (`WorldGround::factor`) and the bolt
/// (`for_each_solid_rect`) are refused by one shape.
///
/// THIS FILE ASKS EVERY FORM (`Form`) ALONG EVERY PATH, and asks it the same way: the moving unit's
/// centre must never come into the CORE, a disc of `kCoreTiles` round the recycler's centre. The
/// core is inside the drawn hull for every form at every heading, before G26's redraw (the hull
/// was 4.72 tiles across) and after it (3.3 tiles across): so a unit in the core is a unit inside
/// the drawing, whatever the sim then says the body is. The same test runs on the tree before G26
/// and after it, and the report names which were red there.
namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kPatch = 44;
constexpr int kTile = Fixed::kOne;
/// The core: a tile and a half round the centre, inside the drawn hull for every form.
constexpr std::int64_t kCoreRaw = static_cast<std::int64_t>(3) * kTile / 2;

struct Level {
    int x{};
    int y{};
};

/// The first kPatch x kPatch square of seed 42 with no crater in it.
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

/// The recycler's centre in the patch.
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

/// THE FORMS. There is no fourth: a recycler is never UN-deployed (`orders::Undeploy` is the
/// deployed turret's alone; `TheDeployedRecyclerHasNoUndeploy` pins it).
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

/// The recycler (unit 0) of `form`, centred on `c`, of the PLAYER's side; then `more`; then an
/// enemy factory far off so the war is not over. A COUNTING one is a wheeled recycler on `c` sent
/// to deploy on the site centred there: it counts from its first tick (it is already inside the
/// arrive radius), and `kDeployTicks` (300) is longer than any test here runs.
[[nodiscard]] Sim rig(Form form, Level c, const std::vector<Spawn>& more) {
    Scenario scenario{};
    scenario.seed = kSeed;
    if (form == Form::Deployed) {
        scenario.spawns.push_back(
            spawn(UnitKind::DeployedRecycler, Side::Player, c.x - 4, c.y - 4));
    } else {
        scenario.spawns.push_back(spawn(UnitKind::Recycler, Side::Player, c.x, c.y));
    }
    scenario.spawns.insert(scenario.spawns.end(), more.begin(), more.end());
    scenario.spawns.push_back(spawn(UnitKind::Factory, Side::Enemy, 220, 220));
    Sim sim = Sim::create(scenario);
    if (form == Form::Counting) {
        sim.enqueue(Order{sim.units().at(0).id, orders::Deploy{c.x - 4, c.y - 4}});
        sim.step();
    }
    return sim;
}

/// Whether unit 0 is still in `form` -- the counting one has not finished its count.
[[nodiscard]] bool holds(const Sim& sim, Form form) {
    const Unit& rec = sim.units().at(0);
    switch (form) {
    case Form::Wheeled:
        return rec.alive && rec.kind == UnitKind::Recycler && rec.deploy_ticks == 0;
    case Form::Counting:
        return rec.alive && rec.kind == UnitKind::Recycler && rec.deploy_ticks != 0;
    case Form::Deployed:
        return rec.alive && rec.kind == UnitKind::DeployedRecycler;
    }
    return false;
}

[[nodiscard]] std::int64_t distance_raw(const Unit& unit, Level c) {
    const std::int64_t dx = unit.x.raw - (static_cast<std::int64_t>(c.x) * kTile);
    const std::int64_t dy = unit.y.raw - (static_cast<std::int64_t>(c.y) * kTile);
    return isqrt((dx * dx) + (dy * dy));
}

[[nodiscard]] double tiles(std::int64_t raw) { return static_cast<double>(raw) / kTile; }

/// Whether `unit` stands on a tile the recycler (unit 0) is solid on. The stricter guard: before
/// G26 a wheeled recycler was solid on no tile at all, so this can only fail after it.
[[nodiscard]] int on_solid(const Sim& sim, const Unit& unit) {
    return building_solid_at(sim.units().at(0), unit.x.floor_int(), unit.y.floor_int()) ? 1 : 0;
}

class EveryForm : public ::testing::TestWithParam<Form> {};

// --- PATH 1: THE DRIVEN MOVE (an order: MoveTo straight through the recycler's centre)
// ------------

TEST_P(EveryForm, ADrivenMoveNeverEntersTheRecycler) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(GetParam(), c, {spawn(UnitKind::Tank, Side::Player, c.x - 12, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(c.x + 12), Fixed::from_int(c.y)}});
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    int solid = 0;
    for (int t = 0; t < 250; ++t) {
        sim.step();
        nearest = std::min(nearest, distance_raw(*sim.find(tank), c));
        solid += on_solid(sim, *sim.find(tank));
    }
    ASSERT_TRUE(holds(sim, GetParam())) << "the recycler changed form during the test";
    EXPECT_LT(nearest, 7 * kTile) << "the rig must drive the tank up to the recycler";
    EXPECT_GE(nearest, kCoreRaw) << "the tank came " << tiles(nearest)
                                 << " tiles from the recycler's centre: inside its drawn hull";
    EXPECT_EQ(solid, 0) << "ticks the tank stood on a tile the recycler is solid on";
}

// --- PATH 2: THE STRAFE (the helm, driving straight at it)
// ----------------------------------------

TEST_P(EveryForm, TheHelmDrivenStraightAtItStops) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(GetParam(), c, {spawn(UnitKind::Tank, Side::Player, c.x - 9, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::TakeControl{}});
    sim.step();
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    int solid = 0;
    for (int t = 0; t < 200; ++t) {
        sim.enqueue(Order{tank, orders::Strafe{Fixed::from_int(1), Fixed{}}});
        sim.step();
        nearest = std::min(nearest, distance_raw(*sim.find(tank), c));
        solid += on_solid(sim, *sim.find(tank));
    }
    ASSERT_TRUE(holds(sim, GetParam()));
    EXPECT_LT(nearest, 7 * kTile) << "the rig must drive the tank up to the recycler";
    EXPECT_GE(nearest, kCoreRaw) << "the driven tank came " << tiles(nearest)
                                 << " tiles from the recycler's centre: through its drawn hull";
    EXPECT_EQ(solid, 0) << "ticks the driven tank stood on a tile the recycler is solid on";
}

// --- PATH 3: A SHOVE'S CARRY (a foe pushed at it)
// -------------------------------------------------

/// Where the pusher's own plan (`MoveTo` from `from` east past the recycler) first comes within
/// `reach_raw` of the centre: the tile corner a foe is stood on so the pusher drives into it right
/// where its route skims the recycler. (-1, -1) when the plan never comes that near.
[[nodiscard]] Level skim_point(Form form, Level c, Level from, std::int64_t reach_raw) {
    Sim sim = rig(form, c, {spawn(UnitKind::Tank, Side::Player, from.x, from.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(c.x + 12), Fixed::from_int(c.y)}});
    std::int64_t ax = sim.find(tank)->x.raw;
    std::int64_t ay = sim.find(tank)->y.raw;
    sim.step();
    const Route& route = sim.find(tank)->route;
    const std::int64_t cx = static_cast<std::int64_t>(c.x) * kTile;
    const std::int64_t cy = static_cast<std::int64_t>(c.y) * kTile;
    for (std::uint8_t i = 0; i < route.count; ++i) {
        const std::int64_t bx
            = (static_cast<std::int64_t>(route.points.at(i).x) * kTile) + (kTile / 2);
        const std::int64_t by
            = (static_cast<std::int64_t>(route.points.at(i).y) * kTile) + (kTile / 2);
        for (int s = 0; s <= 64; ++s) {
            const std::int64_t px = ax + ((bx - ax) * s / 64);
            const std::int64_t py = ay + ((by - ay) * s / 64);
            const std::int64_t d = isqrt(((px - cx) * (px - cx)) + ((py - cy) * (py - cy)));
            if (d < reach_raw) {
                return Level{static_cast<int>((px + (kTile / 2)) >> 16),
                             static_cast<int>((py + (kTile / 2)) >> 16)};
            }
        }
        ax = bx;
        ay = by;
    }
    return Level{-1, -1};
}

TEST_P(EveryForm, AVehicleShovedAtItIsNotCarriedIntoIt) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    // An unarmed enemy scavenger is stood ON the pusher's own planned route, where that route
    // first comes within six tiles of the recycler's centre (`skim_point`), and the pusher is sent
    // along it: it drives into the foe beside the recycler and shoves it, the shove carrying it
    // along the step and half as much again to the side it lies on.
    //
    // ALREADY GREEN BEFORE G26, IN EVERY FORM: not one is red here. Before G26 the carry asked
    // nothing about a wheeled recycler, but it never got the foe into the core either: the shove
    // yields after `kShoveYieldTicks` and then the PUSHER drives on through the foe (an earlier
    // rig of this test measured the foe carried 1.6 tiles and the pusher ending 0.82 tiles from the
    // centre -- path 1's red, not this one's). Kept as a guard: since G26 the carry asks the
    // ground (`can_stand`), which refuses the body, and `on_solid` holds it to that.
    const Level from{c.x - 12, c.y};
    const Level at = skim_point(GetParam(), c, from, static_cast<std::int64_t>(6) * kTile);
    ASSERT_GE(at.x, 0) << "the pusher's plan never comes near the recycler";
    Sim sim = rig(GetParam(), c,
                  {spawn(UnitKind::Tank, Side::Player, from.x, from.y),
                   spawn(UnitKind::Scavenger, Side::Enemy, at.x, at.y)});
    const UnitId pusher = sim.units().at(1).id;
    const UnitId foe = sim.units().at(2).id;
    const std::int32_t foe_x = sim.find(foe)->x.raw;
    const std::int32_t foe_y = sim.find(foe)->y.raw;
    sim.enqueue(Order{pusher, orders::MoveTo{Fixed::from_int(c.x + 12), Fixed::from_int(c.y)}});
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    std::int64_t carried = 0;
    int solid = 0;
    for (int t = 0; t < 200; ++t) {
        sim.step();
        const Unit& f = *sim.find(foe);
        if (f.alive) {
            nearest = std::min(nearest, distance_raw(f, c));
            const std::int64_t dx = f.x.raw - foe_x;
            const std::int64_t dy = f.y.raw - foe_y;
            carried = std::max(carried, isqrt((dx * dx) + (dy * dy)));
            solid += on_solid(sim, f);
        }
    }
    ASSERT_TRUE(holds(sim, GetParam()));
    EXPECT_GT(carried, kTile / 4) << "the rig must actually shove the foe";
    EXPECT_GE(nearest, kCoreRaw) << "the shoved foe was carried " << tiles(nearest)
                                 << " tiles from the recycler's centre: into its drawn hull";
    EXPECT_EQ(solid, 0) << "ticks the shoved foe stood on a tile the recycler is solid on";
}

// --- PATH 4: A JUMP'S LANDING
// ---------------------------------------------------------------------

TEST_P(EveryForm, AJumpAtItNeverLandsInIt) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(GetParam(), c, {spawn(UnitKind::Tank, Side::Player, c.x - 18, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(c.x + 12), Fixed::from_int(c.y)}});
    bool jumped = false;
    bool flew = false;
    int solid = 0;
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    for (int t = 0; t < 250; ++t) {
        const Unit& u = *sim.find(tank);
        // Up to full speed first, then the jump, from seven tiles out: the flight is some four
        // tiles long (21 ticks at a tank's 0.2 a tick), so it comes down where the hull is.
        if (!jumped && u.x.raw >= (c.x - 7) * kTile) {
            sim.enqueue(Order{tank, orders::Jump{}});
            jumped = true;
        }
        sim.step();
        flew = flew || airborne(*sim.find(tank));
        nearest = std::min(nearest, distance_raw(*sim.find(tank), c));
        solid += on_solid(sim, *sim.find(tank));
    }
    ASSERT_TRUE(holds(sim, GetParam()));
    EXPECT_TRUE(flew) << "the rig must actually jump";
    EXPECT_GE(nearest, kCoreRaw) << "the jumping tank came " << tiles(nearest)
                                 << " tiles from the recycler's centre: it landed in its hull";
    EXPECT_EQ(solid, 0) << "ticks the tank stood (or flew) over a tile the recycler is solid on";
}

// --- PATH 5: THE ROUTE PLANNER
// --------------------------------------------------------------------

TEST_P(EveryForm, ARoutePlannedPastItGoesRoundIt) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(GetParam(), c, {spawn(UnitKind::Tank, Side::Player, c.x - 12, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(c.x + 12), Fixed::from_int(c.y)}});
    std::int64_t ax = sim.find(tank)->x.raw;
    std::int64_t ay = sim.find(tank)->y.raw;
    sim.step();
    const Route& route = sim.find(tank)->route;
    ASSERT_TRUE(route.has_goal);
    ASSERT_GT(route.count, 0) << "a plan was made";
    // Every leg, walked at a 64th of its length: the nearest any point of the plan comes.
    std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
    const std::int64_t cx = static_cast<std::int64_t>(c.x) * kTile;
    const std::int64_t cy = static_cast<std::int64_t>(c.y) * kTile;
    for (std::uint8_t i = 0; i < route.count; ++i) {
        const std::int64_t bx
            = (static_cast<std::int64_t>(route.points.at(i).x) * kTile) + (kTile / 2);
        const std::int64_t by
            = (static_cast<std::int64_t>(route.points.at(i).y) * kTile) + (kTile / 2);
        for (int s = 0; s <= 64; ++s) {
            const std::int64_t px = ax + ((bx - ax) * s / 64) - cx;
            const std::int64_t py = ay + ((by - ay) * s / 64) - cy;
            nearest = std::min(nearest, isqrt((px * px) + (py * py)));
        }
        ax = bx;
        ay = by;
    }
    ASSERT_TRUE(holds(sim, GetParam()));
    EXPECT_GE(nearest, kCoreRaw) << "the planned route runs " << tiles(nearest)
                                 << " tiles from the recycler's centre: through its drawn hull";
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

/// A strip of level, crater-free ground 21 tiles east and 11 across (as test_recycler_solid.cpp).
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

/// The recycler of `form` with its centre at (`at.x` + 8, `at.y`) as a bare unit, for the bolt.
[[nodiscard]] Unit recycler_unit(Form form, Level at) {
    if (form == Form::Deployed) {
        return unit_at(2, UnitKind::DeployedRecycler, Side::Player, at, 8 * kTile);
    }
    Unit rec = unit_at(2, UnitKind::Recycler, Side::Player, at, 8 * kTile);
    if (form == Form::Counting) {
        rec.stance = Stance::Deploy;
        rec.guard_x = rec.x;
        rec.guard_y = rec.y;
        rec.deploy_ticks = 5;
    }
    return rec;
}

TEST_P(EveryForm, ABoltAcrossItHitsItAndNotTheTankBehindIt) {
    const Level at = find_level();
    ASSERT_GE(at.x, 0);
    // The lane runs a tile and a fifth north of the recycler's centre: inside the drawn hull for
    // every form and heading, and outside the half-tile bolt circle a vehicle had.
    constexpr int kLane = -6 * kTile / 5;
    std::vector<Unit> units{unit_at(1, UnitKind::Turret, Side::Enemy, at, 0, kLane),
                            recycler_unit(GetParam(), at),
                            unit_at(3, UnitKind::Tank, Side::Player, at, 15 * kTile, kLane)};
    Projectile bolt = launch(units[0], units[2], 10, kSeed);
    bolt.learns = false;
    std::vector<Projectile> flight{bolt};
    std::vector<Impact> impacts;
    std::vector<Landing> landings;
    for (int tick = 0; tick < 400 && !flight.empty(); ++tick) {
        advance_projectiles(flight, units, impacts, landings, kSeed);
    }
    const bool tank_hurt = units[2].hp < spec_of(units[2].kind).hp;
    const bool recycler_hurt = units[1].hp < spec_of(units[1].kind).hp;
    EXPECT_FALSE(tank_hurt) << "the bolt flew through the " << form_name(GetParam())
                            << " recycler into the tank behind it";
    EXPECT_TRUE(recycler_hurt) << "the recycler takes the bolt";
}

INSTANTIATE_TEST_SUITE_P(G26, EveryForm,
                         ::testing::Values(Form::Wheeled, Form::Counting, Form::Deployed),
                         [](const ::testing::TestParamInfo<Form>& info) {
                             return form_name(info.param);
                         });

// --- THE FOURTH FORM DOES NOT EXIST
// ---------------------------------------------------------------

TEST(RecyclerForms, TheDeployedRecyclerHasNoUndeploy) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(Form::Deployed, c, {});
    sim.enqueue(Order{sim.units().at(0).id, orders::Undeploy{}});
    for (int t = 0; t < 120; ++t) {
        sim.step();
    }
    EXPECT_EQ(sim.units().at(0).kind, UnitKind::DeployedRecycler);
    EXPECT_EQ(sim.units().at(0).deploy_ticks, 0) << "nothing counts an un-deploy";
}

// --- WHAT THE SOLID BODY MUST NOT BREAK
// -----------------------------------------------------------

TEST(RecyclerForms, AWheeledRecyclerStillDrivesWhereItIsSent) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(Form::Wheeled, c, {});
    const UnitId rec = sim.units().at(0).id;
    sim.enqueue(Order{rec, orders::MoveTo{Fixed::from_int(c.x + 12), Fixed::from_int(c.y + 6)}});
    for (int t = 0; t < 600; ++t) {
        sim.step();
    }
    Level goal{c.x + 12, c.y + 6};
    EXPECT_LT(distance_raw(*sim.find(rec), goal), 2 * kTile) << "its own body must not stop it";
}

TEST(RecyclerForms, AUnitLeftInsideAWheeledRecyclersBodyCanDriveOut) {
    // A scenario may stand a unit inside the body (a hand-placed map); the body must not hold it.
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(Form::Wheeled, c, {spawn(UnitKind::Tank, Side::Player, c.x - 2, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(c.x - 14), Fixed::from_int(c.y)}});
    for (int t = 0; t < 200; ++t) {
        sim.step();
    }
    EXPECT_GT(distance_raw(*sim.find(tank), c), 10 * kTile) << "stuck inside the recycler";
}

TEST(RecyclerForms, NoSkirmishSpawnStandsInsideAWheeledRecyclersBody) {
    for (const std::uint64_t seed : {1ULL, 7ULL, 42ULL, 1234ULL}) {
        const Sim sim = Sim::create(skirmish(seed));
        for (const Unit& rec : sim.units()) {
            if (rec.kind != UnitKind::Recycler) {
                continue;
            }
            for (const Unit& other : sim.units()) {
                if (other.id == rec.id || has_footprint(other.kind)) {
                    continue;
                }
                EXPECT_FALSE(building_solid_at(rec, other.x.floor_int(), other.y.floor_int()))
                    << "seed " << seed << ": unit " << other.id.value << " spawned inside recycler "
                    << rec.id.value;
            }
        }
    }
}

TEST(RecyclerForms, RecyclingIntoAWheeledRecyclerStillArrives) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const Level c = centre_of(open);
    Sim sim = rig(Form::Wheeled, c, {spawn(UnitKind::Tank, Side::Player, c.x - 12, c.y)});
    const UnitId tank = sim.units().at(1).id;
    sim.enqueue(Order{tank, orders::Recycle{sim.units().at(0).id}});
    for (int t = 0; t < 400; ++t) {
        sim.step();
    }
    EXPECT_FALSE(sim.find(tank)->alive) << "it pressed on the wall and was never consumed";
}

} // namespace
} // namespace protekt::sim

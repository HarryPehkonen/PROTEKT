// G167: DEFEND IS TWO SHAPES -- the truck BEHIND the friend, the scavenger IN FRONT of it.
//
// Harri: '"DEFEND" makes a service truck go behind vehicles with weapons so they can keep firing
// and the service truck will try to keep it healthy. For scavengers, they will go in the middle of
// the firefight to draw fire.' His acceptance: a truck on `defend` sits behind the tank that is
// firing and keeps it alive; a scavenger on `defend` drives into the fight and is shot at.
//
// One test per rule, on level ground: the two spots on the line from the threat through the friend,
// the mending, a spot that is blocked, an unarmed friend, the way home, and a friend that drives.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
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
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRow = 128;
constexpr std::size_t kSide = 256;

/// Level ground with the tiles of [x0, x1] x [y0, y1] solid.
void wall(world::MapGround& ground, int x0, int x1, int y0, int y1) {
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            ground.solid.at((static_cast<std::size_t>(y) * kSide) + static_cast<std::size_t>(x))
                = 1;
        }
    }
}

[[nodiscard]] Spawn at(UnitKind kind, Side side, int x, int y = kRow, std::uint16_t hp = 0) {
    Spawn spawn{kind, side, x, y};
    spawn.posture = Posture::Stand;
    spawn.posture_written = true;
    if (hp != 0) {
        spawn.hp = hp;
    }
    return spawn;
}

[[nodiscard]] Spawn defender(UnitKind kind, int x, int y = kRow) {
    Spawn spawn = at(kind, Side::Player, x, y);
    spawn.posture = Posture::Defend; // as a group's `stance`, or the menu's
    return spawn;
}

/// The defender is always the first unit, the friend the second and the threat the third.
[[nodiscard]] Sim battle(std::vector<Spawn> spawns, std::vector<Scrap> scrap = {}) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = std::move(spawns);
    scenario.scrap = std::move(scrap);
    scenario.bases = {{{10, kRow}, {245, kRow}}};
    return Sim::create(scenario);
}

[[nodiscard]] const Unit& nth(const Sim& sim, std::size_t index) { return sim.units().at(index); }

void run(Sim& sim, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
    }
}

[[nodiscard]] int hits_on(const Sim& sim, UnitId victim) {
    return static_cast<int>(
        std::count_if(sim.impacts().begin(), sim.impacts().end(),
                      [victim](const Impact& impact) { return impact.victim == victim; }));
}

struct Spot {
    std::int32_t x{};
    std::int32_t y{};
};

/// Where the first unit sets off for within `ticks` of the battle's start, raw; none when it never
/// drives anywhere.
[[nodiscard]] std::optional<Spot> first_spot(Sim& sim, int ticks = 600) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
        const Unit& unit = nth(sim, 0);
        if (unit.stance == Stance::MoveTo) {
            return Spot{unit.guard_x.raw, unit.guard_y.raw};
        }
    }
    return std::nullopt;
}

/// How far along the line from `from` to `to` the spot lies, in tiles from `from` (negative is
/// behind it), and how far off that line.
struct OnLine {
    double along{};
    double off{};
};

[[nodiscard]] OnLine on_line(const Spot& spot, const Unit& from, const Unit& to) {
    constexpr double kTile = Fixed::kOne;
    const double lx = (to.x.raw - from.x.raw) / kTile;
    const double ly = (to.y.raw - from.y.raw) / kTile;
    const double sx = (spot.x - from.x.raw) / kTile;
    const double sy = (spot.y - from.y.raw) / kTile;
    const double length = std::hypot(lx, ly);
    return {((sx * lx) + (sy * ly)) / length, std::abs((sx * ly) - (sy * lx)) / length};
}

[[nodiscard]] double tiles_between(const Unit& a, const Unit& b) {
    return std::hypot(a.x.raw - b.x.raw, a.y.raw - b.y.raw) / Fixed::kOne;
}

// --- THE TWO SPOTS ------------------------------------------------------------------------------

/// The four ways round the same fight, so no answer is an axis's doing: where the threat stands
/// from a friend at (100, 128).
constexpr std::array<std::pair<int, int>, 4> kThreats{{{11, 0}, {0, 11}, {-8, -7}, {7, -8}}};

TEST(WorkerDefend, TheTrucksSpotHasTheFriendBetweenItAndTheThreat) {
    const world::ScopedGround level(testing::level_ground());
    for (const auto& [dx, dy] : kThreats) {
        Sim sim = battle({defender(UnitKind::ServiceTruck, 100 - (3 * dy), kRow + (3 * dx)),
                          at(UnitKind::Tank, Side::Player, 100),
                          at(UnitKind::Tank, Side::Enemy, 100 + dx, kRow + dy)});
        const std::optional<Spot> spot = first_spot(sim);
        ASSERT_TRUE(spot.has_value()) << "the tank was hit and the truck never went";
        const OnLine line = on_line(spot.value_or(Spot{}), nth(sim, 1), nth(sim, 2));
        EXPECT_NEAR(line.along, -kServiceRepairApproachTiles, 1.0) << dx << "," << dy;
        EXPECT_LT(line.off, 1.0) << dx << "," << dy;
    }
}

TEST(WorkerDefend, TheScavengersSpotIsHalfWayBetweenTheFriendAndTheThreat) {
    const world::ScopedGround level(testing::level_ground());
    for (const auto& [dx, dy] : kThreats) {
        Sim sim = battle({defender(UnitKind::Scavenger, 100 - (3 * dy), kRow + (3 * dx)),
                          at(UnitKind::Tank, Side::Player, 100),
                          at(UnitKind::Tank, Side::Enemy, 100 + dx, kRow + dy)});
        const std::optional<Spot> spot = first_spot(sim);
        ASSERT_TRUE(spot.has_value()) << "the tank was hit and the scavenger never went";
        const OnLine line = on_line(spot.value_or(Spot{}), nth(sim, 1), nth(sim, 2));
        EXPECT_NEAR(line.along, tiles_between(nth(sim, 1), nth(sim, 2)) / 2, 1.0)
            << dx << "," << dy;
        EXPECT_LT(line.off, 1.0) << dx << "," << dy;
    }
}

// --- HIS ACCEPTANCE -----------------------------------------------------------------------------

struct Fight {
    int lived{};   ///< ticks the friend stood
    int mended{};  ///< hit points it was given while the threat still fired
    bool behind{}; ///< at some beat the truck stood still with the friend before it
};

/// A walker under a rocket tank, with a truck on `posture` that starts on the threat's side of it:
/// it has to drive past and turn round.
[[nodiscard]] Fight fight(Posture posture) {
    const world::ScopedGround level(testing::level_ground());
    Spawn truck = defender(UnitKind::ServiceTruck, 110, kRow + 14);
    truck.posture = posture;
    Sim sim = battle({truck, at(UnitKind::Walker, Side::Player, 100, kRow, 120),
                      at(UnitKind::RocketTank, Side::Enemy, 112),
                      at(UnitKind::RocketTank, Side::Enemy, 113, kRow + 2)});
    Fight out;
    int hp = nth(sim, 1).hp;
    for (; out.lived < 3000 && nth(sim, 1).alive; ++out.lived) {
        sim.step();
        const bool fired_on = nth(sim, 2).alive || nth(sim, 3).alive;
        if (!fired_on) {
            break;
        }
        const Unit& unit = nth(sim, 0);
        if (nth(sim, 1).hp > hp) {
            out.mended += nth(sim, 1).hp - hp;
        }
        out.behind = out.behind
                     || (unit.vx.raw == 0 && unit.vy.raw == 0 && nth(sim, 2).alive
                         && on_line({unit.x.raw, unit.y.raw}, nth(sim, 1), nth(sim, 2)).along < -1);
        hp = nth(sim, 1).hp;
    }
    return out;
}

TEST(WorkerDefend, TheFriendsHullRisesWhileItIsUnderFire) {
    const Fight kept = fight(Posture::Defend);
    const Fight left = fight(Posture::Stand);
    EXPECT_EQ(left.mended, 0) << "the rig: a truck that stands mends nobody from there";
    EXPECT_TRUE(kept.behind) << "it never sat behind the walker";
    EXPECT_GE(kept.mended, 10) << "it sat there and mended nothing: is it facing the walker?";
}

TEST(WorkerDefend, AScavengerDrivesIntoTheFightAndIsShotAt) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = battle({defender(UnitKind::Scavenger, 88), at(UnitKind::Tank, Side::Player, 100),
                      at(UnitKind::Tank, Side::Enemy, 111)});
    int drawn = 0;
    bool between = false;
    for (int t = 0; t < 900 && nth(sim, 0).alive; ++t) {
        sim.step();
        const Unit& unit = nth(sim, 0);
        between = between || (unit.x > nth(sim, 1).x && unit.x < nth(sim, 2).x);
        drawn += hits_on(sim, unit.id);
        EXPECT_NE(unit.posture_leg, PostureLeg::Flee) << "a unit on `defend` does not flee";
    }
    EXPECT_TRUE(between);
    EXPECT_GE(drawn, 3) << "nobody shot at it";
}

// --- A BLOCKED SPOT -----------------------------------------------------------------------------

TEST(WorkerDefend, ABlockedSpotFallsToAStandableOneOnTheSameSide) {
    for (const UnitKind kind : {UnitKind::ServiceTruck, UnitKind::Scavenger}) {
        const bool truck = kind == UnitKind::ServiceTruck;
        world::MapGround ground = testing::level_ground();
        const int x0 = truck ? 95 : 103;
        const int x1 = truck ? 98 : 107;
        // The threat fires past the scavenger's block, which is south of the line but for its rim.
        wall(ground, x0, x1, truck ? kRow - 2 : kRow - 1, kRow + 2);
        const world::ScopedGround level(std::move(ground));
        Sim sim = battle({defender(kind, 100, 150), at(UnitKind::Tank, Side::Player, 100),
                          at(UnitKind::Tank, Side::Enemy, 111)});
        const std::optional<Spot> spot = first_spot(sim);
        ASSERT_TRUE(spot.has_value()) << to_string(kind);
        const int x = spot.value_or(Spot{}).x >> Fixed::kShift;
        const int y = spot.value_or(Spot{}).y >> Fixed::kShift;
        EXPECT_TRUE(tile_passable(kSeed, x, y)) << to_string(kind) << " " << x << "," << y;
        const double along = on_line(spot.value_or(Spot{}), nth(sim, 1), nth(sim, 2)).along;
        EXPECT_TRUE(truck ? along < 0 : along > 0)
            << to_string(kind) << " was sent to the wrong side: " << x << "," << y;
    }
}

TEST(WorkerDefend, WithNoSpotOnThatSideItStaysWhereItIs) {
    world::MapGround ground = testing::level_ground();
    wall(ground, 84, 100, kRow - 14, kRow + 14);                         // all of the friend's lee
    ground.solid.at((static_cast<std::size_t>(kRow) * kSide) + 100) = 0; // but its own tile
    const world::ScopedGround level(std::move(ground));
    Sim sim = battle({defender(UnitKind::ServiceTruck, 104, 146),
                      at(UnitKind::Tank, Side::Player, 100), at(UnitKind::Tank, Side::Enemy, 111)});
    const Spot was{nth(sim, 0).x.raw, nth(sim, 0).y.raw};
    int hits = 0;
    for (int t = 0; t < 400 && nth(sim, 1).alive; ++t) {
        sim.step();
        hits += hits_on(sim, nth(sim, 1).id);
        ASSERT_EQ(nth(sim, 0).x.raw, was.x) << t;
        ASSERT_EQ(nth(sim, 0).y.raw, was.y) << t;
    }
    EXPECT_GT(hits, 3) << "the rig: the tank was never hit";
    EXPECT_EQ(nth(sim, 0).posture_leg, PostureLeg::Approach) << "it never took the errand";
}

// --- WHOSE HIT IT IS ----------------------------------------------------------------------------

TEST(WorkerDefend, AHitOnAnUnarmedFriendMovesNobody) {
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : {UnitKind::ServiceTruck, UnitKind::Scavenger}) {
        for (const UnitKind friend_kind : {UnitKind::Tug, UnitKind::Tank}) {
            Sim sim = battle({defender(kind, 75), at(friend_kind, Side::Player, 100),
                              at(UnitKind::Tank, Side::Enemy, 111)});
            const std::int32_t was = nth(sim, 0).x.raw;
            int hits = 0;
            for (int t = 0; t < 200; ++t) {
                sim.step();
                hits += hits_on(sim, nth(sim, 1).id);
            }
            EXPECT_GT(hits, 3) << "the rig: the friend was never hit";
            EXPECT_EQ(nth(sim, 0).x.raw != was, friend_kind == UnitKind::Tank)
                << to_string(kind) << " and a hit " << to_string(friend_kind);
        }
    }
}

TEST(WorkerDefend, ItStaysWithAHurtFriendWhenAnotherIsHit) {
    const world::ScopedGround level(testing::level_ground());
    // Two fights thirty tiles apart, both on the truck's radar, hit turn and turn about.
    Sim sim = battle(
        {defender(UnitKind::ServiceTruck, 85, kRow + 15), at(UnitKind::Walker, Side::Player, 100),
         at(UnitKind::Walker, Side::Enemy, 113), at(UnitKind::Walker, Side::Player, 100, kRow + 30),
         at(UnitKind::Walker, Side::Enemy, 113, kRow + 30)});
    int turns = 0;
    std::optional<int> last;
    for (int t = 0; t < 500 && nth(sim, 2).alive && nth(sim, 4).alive; ++t) {
        sim.step();
        const Unit& unit = nth(sim, 0);
        if (unit.stance == Stance::MoveTo && last != unit.guard_y.floor_int()) {
            turns += last.has_value() ? 1 : 0;
            last = unit.guard_y.floor_int();
        }
    }
    ASSERT_TRUE(last.has_value()) << "it never went";
    EXPECT_EQ(turns, 0) << "it drove to and fro between two fights";
}

// --- KEEPING ITS PLACE, AND THE WAY HOME --------------------------------------------------------

TEST(WorkerDefend, AMovingFriendIsFollowedWithoutANewSpotEachTick) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = battle({defender(UnitKind::ServiceTruck, 90), at(UnitKind::Walker, Side::Player, 100),
                      at(UnitKind::Walker, Side::Enemy, 118)});
    const UnitId walker = nth(sim, 1).id;
    ASSERT_TRUE(first_spot(sim).has_value());
    run(sim, 60);
    const Unit from = nth(sim, 1);
    sim.enqueue(Order{walker, orders::MoveTo{Fixed::from_int(100), Fixed::from_int(kRow + 24)}});
    int spots = 0;
    int ticks = 0;
    Spot last{nth(sim, 0).guard_x.raw, nth(sim, 0).guard_y.raw};
    double furthest = 0;
    while (ticks < 400 && nth(sim, 1).alive && tiles_between(nth(sim, 1), from) < 20) {
        sim.step();
        ++ticks;
        const Unit& truck = nth(sim, 0);
        spots += truck.guard_x.raw != last.x || truck.guard_y.raw != last.y ? 1 : 0;
        last = {truck.guard_x.raw, truck.guard_y.raw};
        furthest = std::max(furthest, tiles_between(truck, nth(sim, 1)));
    }
    const double went = tiles_between(nth(sim, 1), from);
    ASSERT_GE(went, 12) << "the rig: the walker did not drive";
    EXPECT_GE(spots, 4) << "it was not followed";
    EXPECT_LE(spots, static_cast<int>(went)) << "a new spot more than once a tile, " << ticks;
    EXPECT_LT(furthest, 9) << "it was left behind";
}

TEST(WorkerDefend, BothGoHomeWhenTheRadarClears) {
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : {UnitKind::ServiceTruck, UnitKind::Scavenger}) {
        Sim sim
            = battle({defender(kind, 80, kRow + 6), at(UnitKind::AssaultTank, Side::Player, 100),
                      at(UnitKind::Walker, Side::Enemy, 111, kRow, 60)});
        const Unit post = nth(sim, 0);
        ASSERT_TRUE(first_spot(sim).has_value()) << to_string(kind);
        bool was_out = false;
        for (int t = 0; t < 2400; ++t) {
            sim.step();
            if (nth(sim, 2).alive) {
                EXPECT_NE(nth(sim, 0).posture_leg, PostureLeg::Return) << "home with it in sight";
            } else if (t % 400 == 399 && nth(sim, 0).posture_leg == PostureLeg::Free) {
                break;
            }
            was_out = was_out || tiles_between(nth(sim, 0), post) > 8;
        }
        ASSERT_FALSE(nth(sim, 2).alive) << "the rig: the threat lived";
        ASSERT_TRUE(nth(sim, 0).alive) << "the rig: the defender died";
        EXPECT_TRUE(was_out) << to_string(kind);
        EXPECT_EQ(nth(sim, 0).posture_leg, PostureLeg::Free) << to_string(kind);
        EXPECT_LE(tiles_between(nth(sim, 0), post), 1.5) << to_string(kind) << " is not home";
    }
}

TEST(WorkerDefend, AScavengerOnDefendStandsAtItsPostAndLeavesTheLitter) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = battle({defender(UnitKind::Scavenger, 80)},
                     {Scrap{Fixed::from_int(90), Fixed::from_int(kRow)}});
    const std::int32_t was = nth(sim, 0).x.raw;
    run(sim, 200);
    EXPECT_EQ(nth(sim, 0).x.raw, was);
}

TEST(WorkerDefend, AMoveOrderMovesThePost) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = battle({defender(UnitKind::ServiceTruck, 60), at(UnitKind::Tank, Side::Player, 100),
                      at(UnitKind::Tank, Side::Enemy, 160)});
    sim.enqueue(Order{nth(sim, 0).id, orders::MoveTo{Fixed::from_int(80), Fixed::from_int(kRow)}});
    run(sim, 400);
    EXPECT_NE(nth(sim, 0).posture_leg, PostureLeg::Ordered) << "the move ended its stance";
    EXPECT_EQ(nth(sim, 0).post_x.floor_int(), 80);
}

// --- WHO IS OFFERED IT, AND THE DUMP ------------------------------------------------------------

TEST(WorkerDefend, OnlyTheScavengerAndTheTruckAreOfferedItAmongTheUnarmed) {
    for (const UnitKind kind :
         {UnitKind::Constructor, UnitKind::Recycler, UnitKind::ServicePod, UnitKind::Tug}) {
        EXPECT_FALSE(game::offers_stance(kind, Posture::Defend)) << to_string(kind);
        EXPECT_FALSE(posture_governs(kind, Posture::Defend)) << to_string(kind);
    }
    for (const UnitKind kind : {UnitKind::Scavenger, UnitKind::ServiceTruck, UnitKind::Tank}) {
        EXPECT_TRUE(game::offers_stance(kind, Posture::Defend)) << to_string(kind);
        EXPECT_TRUE(posture_governs(kind, Posture::Defend)) << to_string(kind);
    }
}

TEST(WorkerDefend, ABattleWithDefendersDumpedAndReplayedIsTheSameBattle) {
    std::string text;
    for (const char* group :
         {"[[human.group]]\nkind = \"tank\"\ncount = 2\ndx = 30\ndy = 2\n",
          "[[human.group]]\nkind = \"service_truck\"\ncount = 1\ndx = 24\ndy = 2\n"
          "stance = \"defend\"\n",
          "[[human.group]]\nkind = \"scavenger\"\ncount = 1\ndx = 24\ndy = 6\n"
          "stance = \"defend\"\n",
          "[[alien.group]]\nkind = \"tank\"\ncount = 4\ndx = -30\ndy = 2\nstance = \"hunt\"\n"}) {
        text += group;
    }
    const app::ScenarioParse parse = app::load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    Sim sim = Sim::create(skirmish(kSeed, parse.data));
    app::DumpContext context;
    context.scenario = app::DumpSource{"defenders.toml", text};
    int dumped = 0;
    for (int t = 0; t < 6000 && dumped < 1; ++t) {
        sim.step();
        const bool by_a_friend = std::any_of(sim.units().begin(), sim.units().end(),
                                             [](const Unit& u) { return u.ward.valid(); });
        if (!by_a_friend || t % 40 != 0) {
            continue;
        }
        ++dumped;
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
    EXPECT_EQ(dumped, 1) << "the rig: no worker ever stood by a friend";
}

} // namespace
} // namespace protekt::sim

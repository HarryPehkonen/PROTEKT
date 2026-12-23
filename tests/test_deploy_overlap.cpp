#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/world.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

/// SLICE G137: TWO BUILDINGS ON ONE TILE. Harri, 2026-12-23: "I went around
/// with 'i'. I only saw the one turret. ... I think it's one of the three that
/// are supposed to be at mouth_north" and then "they are not firing at me. I
/// even shot at them, destroying one of them."
///
/// THE DEFECT. `vehicle_in_the_way` skips a unit mid-deploy ("a site, not a
/// body: it is not moved"), and a deployed turret has no footprint
/// (`building_blocks` is blind to it), so nothing stopped a second turret from
/// deploying on the tile of the first: two `DeployedTurret`s on one tile, drawn
/// as one, and (`shot_hurts_friend` flies the real bolt) each shielding the
/// other from every direction -- the pair fired at no one.
///
/// THE RULE. A deploy may not begin, or complete, on ground another unit's
/// footprint covers -- a deployed turret's tile, a deploying one's, a deploying
/// recycler's site, a building's. A turret whose spot is taken goes to the
/// nearest free tile on rings round the point, row-major, and the refusal is
/// SAID once (`DeployNote`). The rigs live on a patch of crater-free ground.
namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kPatch = 40;

struct Level {
    int x{};
    int y{};
};

[[nodiscard]] Level find_open() {
    for (int y = 40; y < kMapTiles - 40 - kPatch; ++y) {
        for (int x = 40; x < kMapTiles - 60 - kPatch; ++x) {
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

[[nodiscard]] Spawn spawn(UnitKind kind, Side side, int x, int y) {
    Spawn s{};
    s.kind = kind;
    s.side = side;
    s.tile_x = x;
    s.tile_y = y;
    return s;
}

struct Rig {
    Sim sim;
    std::vector<DeployNote> notes;
};

[[nodiscard]] std::unique_ptr<Rig> make(std::vector<Spawn> spawns) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = std::move(spawns);
    scenario.spawns.push_back(spawn(UnitKind::Factory, Side::Enemy, 200, 200));
    auto rig = std::make_unique<Rig>(Rig{Sim::create(scenario), {}});
    Rig* raw = rig.get();
    raw->sim.deploy_notes([raw](const DeployNote& note) { raw->notes.push_back(note); });
    return rig;
}

void run(Sim& sim, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
    }
}

[[nodiscard]] std::pair<int, int> tile(const Unit& unit) {
    return {unit.x.floor_int(), unit.y.floor_int()};
}

[[nodiscard]] std::size_t distinct_tiles(const Sim& sim, std::size_t first, std::size_t count) {
    std::set<std::pair<int, int>> tiles;
    for (std::size_t i = first; i < first + count; ++i) {
        tiles.insert(tile(sim.units().at(i)));
    }
    return tiles.size();
}

constexpr int kSettle = 1500; ///< long enough to drive a few tiles, relocate, and count 150 ticks

} // namespace

TEST(DeployOverlap, TheGroundIsOpen) { ASSERT_GE(find_open().x, 0); }

// A second turret ordered onto a tile a deployed turret already occupies does
// not deploy there, and finds the nearest free footprint.
TEST(DeployOverlap, ASecondTurretOrderedOntoADeployedTurretsTileDeploysBesideIt) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const int px = open.x + 20;
    const int py = open.y + 20;
    auto rig = make({spawn(UnitKind::DeployedTurret, Side::Player, px, py),
                     spawn(UnitKind::Turret, Side::Player, px, py + 2)});
    const UnitId second = rig->sim.units().at(1).id;
    rig->sim.enqueue(Order{second, orders::Deploy{px, py}});
    run(rig->sim, kSettle);
    const Unit& first = rig->sim.units().at(0);
    const Unit& later = rig->sim.units().at(1);
    ASSERT_EQ(first.kind, UnitKind::DeployedTurret);
    ASSERT_EQ(later.kind, UnitKind::DeployedTurret) << "it still deploys, on free ground";
    EXPECT_NE(tile(first), tile(later)) << "two deployed turrets on one tile is the defect";
    EXPECT_LE(std::abs(later.x.floor_int() - px), kDeployReachTiles + 1);
    EXPECT_LE(std::abs(later.y.floor_int() - py), kDeployReachTiles + 1);
    ASSERT_FALSE(rig->notes.empty()) << "a refusal is never silent";
    EXPECT_EQ(rig->notes.front().kind, DeployNote::Kind::Moved);
    EXPECT_EQ(rig->notes.front().unit, second);
}

// The trace names the refusal when no free footprint exists within the reach.
TEST(DeployOverlap, TheTraceNamesTheRefusalWhenNoFootprintIsFreeWithinTheReach) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const int px = open.x + 20;
    const int py = open.y + 20;
    std::vector<Spawn> spawns;
    for (int dy = -kDeployReachTiles; dy <= kDeployReachTiles; ++dy) {
        for (int dx = -kDeployReachTiles; dx <= kDeployReachTiles; ++dx) {
            spawns.push_back(spawn(UnitKind::DeployedTurret, Side::Player, px + dx, py + dy));
        }
    }
    const std::size_t crowd = spawns.size();
    spawns.push_back(spawn(UnitKind::Turret, Side::Player, px, py)); // already there
    auto rig = make(std::move(spawns));
    const Unit& newcomer = rig->sim.units().at(crowd);
    ASSERT_EQ(newcomer.kind, UnitKind::Turret);
    const UnitId id = newcomer.id;
    rig->sim.enqueue(Order{id, orders::Deploy{px, py}});
    run(rig->sim, 400);
    EXPECT_EQ(rig->sim.find(id)->kind, UnitKind::Turret) << "no room: it does not deploy";
    EXPECT_EQ(rig->sim.find(id)->stance, Stance::Idle) << "and the order ends, whole";
    ASSERT_EQ(rig->notes.size(), 1U) << "told ONCE per refusal, not every tick";
    EXPECT_EQ(rig->notes.front().kind, DeployNote::Kind::NoRoom);
    const std::string line = deploy_note_line(rig->notes.front());
    EXPECT_NE(line.find("deploy refused: footprint blocked by unit "), std::string::npos) << line;
    EXPECT_NE(line.find("no free footprint"), std::string::npos) << line;
    EXPECT_NE(rig->notes.front().blocker.value, 0U) << "the blocker is named";
}

// Three turrets at one point end on three distinct footprints.
TEST(DeployOverlap, ThreeTurretsSentToOnePointEndOnThreeFootprints) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const int px = open.x + 20;
    const int py = open.y + 20;
    auto rig = make({spawn(UnitKind::Turret, Side::Player, px + 9, py + 3),
                     spawn(UnitKind::Turret, Side::Player, px - 8, py - 2),
                     spawn(UnitKind::Turret, Side::Player, px + 1, py + 11)});
    for (std::size_t i = 0; i < 3; ++i) {
        rig->sim.enqueue(Order{rig->sim.units().at(i).id, orders::Deploy{px, py}});
    }
    run(rig->sim, kSettle * 2);
    for (std::size_t i = 0; i < 3; ++i) {
        EXPECT_EQ(rig->sim.units().at(i).kind, UnitKind::DeployedTurret) << "turret " << i;
    }
    EXPECT_EQ(distinct_tiles(rig->sim, 0, 3), 3U);
}

// A turret still driving is not refused: nothing is said until it is AT the
// spot and the spot is taken.
TEST(DeployOverlap, ATurretStillDrivingIsNotRefused) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const int px = open.x + 30;
    const int py = open.y + 10;
    auto rig = make({spawn(UnitKind::DeployedTurret, Side::Player, px, py),
                     spawn(UnitKind::Turret, Side::Player, px - 25, py)});
    const UnitId driver = rig->sim.units().at(1).id;
    rig->sim.enqueue(Order{driver, orders::Deploy{px, py}});
    run(rig->sim, 120); // a fraction of the way
    EXPECT_GT(std::abs(rig->sim.find(driver)->x.floor_int() - px), 5)
        << "the rig must still be driving";
    EXPECT_TRUE(rig->notes.empty());
    EXPECT_EQ(rig->sim.find(driver)->stance, Stance::Deploy);
}

// Deterministic: the same rig twice, the same battle -- the ring's order and
// the ties by unit id.
TEST(DeployOverlap, TheRingIsDeterministic) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const int px = open.x + 20;
    const int py = open.y + 20;
    const auto play = [&]() {
        auto rig = make({spawn(UnitKind::Turret, Side::Player, px + 9, py + 3),
                         spawn(UnitKind::Turret, Side::Player, px - 8, py - 2),
                         spawn(UnitKind::Turret, Side::Player, px + 1, py + 11)});
        for (std::size_t i = 0; i < 3; ++i) {
            rig->sim.enqueue(Order{rig->sim.units().at(i).id, orders::Deploy{px, py}});
        }
        run(rig->sim, kSettle * 2);
        std::vector<std::pair<int, int>> where;
        where.reserve(3);
        for (std::size_t i = 0; i < 3; ++i) {
            where.push_back(tile(rig->sim.units().at(i)));
        }
        return std::make_pair(where, rig->sim.state_hash());
    };
    EXPECT_EQ(play(), play());
}

// Two turrets on distinct neighbouring footprints can BOTH fire at a hostile
// beside them. (The stacked pair could not.) Shots, not positions.
TEST(DeployOverlap, TwoTurretsOnNeighbouringTilesBothFire) {
    const Level open = find_open();
    ASSERT_GE(open.x, 0);
    const int px = open.x + 20;
    const int py = open.y + 20;
    auto rig = make({spawn(UnitKind::DeployedTurret, Side::Player, px, py),
                     spawn(UnitKind::DeployedTurret, Side::Player, px + 1, py),
                     spawn(UnitKind::Constructor, Side::Enemy, px, py - 6)});
    std::vector<int> fired(2, 0);
    for (int t = 0; t < 400; ++t) {
        rig->sim.step();
        for (const Sim::Shot& shot : rig->sim.shots()) {
            for (std::size_t i = 0; i < 2; ++i) {
                fired.at(i) += shot.shooter == rig->sim.units().at(i).id ? 1 : 0;
            }
        }
    }
    EXPECT_GT(fired.at(0), 0) << "the west turret never fired";
    EXPECT_GT(fired.at(1), 0) << "the east turret never fired";
}

} // namespace protekt::sim
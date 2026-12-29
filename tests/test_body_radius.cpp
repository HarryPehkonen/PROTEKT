#include "protekt/app/map_file.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/vehicle_shape.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

/// SLICE G117: UNITS TAKE THEIR OWN ROOM. Harri: "I selected all of my turrets and told them to go
/// to a spot. There are ten turrets in a tiny area! They are OVERLAPPING. ... tanks seem to be
/// OK... but scavengers, especially their bucket scoops in the front, overlap too much as well."
///
/// There was ONE clearance for every kind (`kBodyRadiusRaw`, three quarters of a tile). Now each
/// kind has a `body_radius` taken from its drawing, and two vehicles keep the SUM of their radii
/// (`clearance`) between their centres. Every test runs on a flat, empty arena drawn here.
namespace protekt::sim {
namespace {

constexpr int kArena = 48;
constexpr int kGoalTile = 30;
/// A group sent to one tile spreads; this is how far from it a unit may end and still be "there".
constexpr double kSettledTiles = 4.0;

[[nodiscard]] app::MapDoc arena() {
    app::MapDoc map = app::generate_map(1, kArena);
    for (std::size_t i = 0; i < map.terrain.size(); ++i) {
        map.terrain[i] = world::Terrain::Flat;
        map.heights[i] = 0;
        map.solid[i] = 0;
    }
    map.spawns.clear();
    map.volumes.clear();
    return map;
}

struct Placed {
    UnitKind kind{UnitKind::Tank};
    int x{};
    int y{};
};

[[nodiscard]] Sim battle_of(const std::vector<Placed>& placed) {
    Scenario scenario{};
    scenario.seed = 0;
    for (const Placed& p : placed) {
        Spawn spawn{};
        spawn.side = Side::Player;
        spawn.kind = p.kind;
        spawn.tile_x = p.x;
        spawn.tile_y = p.y;
        scenario.spawns.push_back(spawn);
    }
    Spawn base{};
    base.side = Side::Enemy;
    base.kind = UnitKind::Factory;
    base.tile_x = 5;
    base.tile_y = 5;
    scenario.spawns.push_back(base);
    return Sim::create(scenario);
}

[[nodiscard]] double tiles(std::int64_t raw) { return static_cast<double>(raw) / Fixed::kOne; }

[[nodiscard]] std::int64_t gap2(const Unit& a, const Unit& b) {
    const std::int64_t dx = a.x.raw - b.x.raw;
    const std::int64_t dy = a.y.raw - b.y.raw;
    return (dx * dx) + (dy * dy);
}

/// What a group sent to one tile came to.
struct Outcome {
    std::vector<UnitId> arrived_order; ///< by the tick each first came inside the arrival radius
    int unarrived{};
    double spread{};        ///< the farthest any unit stands from the goal, in tiles
    double closest_ratio{}; ///< the closest pair, as a multiple of the clearance it owed
    bool on_map{true};
    bool settled{true}; ///< every unit stands still, within `kSettledTiles` of the goal
    std::vector<std::pair<double, double>> at; ///< where each ended, in tiles
};

/// Ten units (`kinds` in order, ids 1..), two rows of five starting 1 tile apart west of the goal,
/// all ordered to the one tile (kGoalTile, kGoalTile). Run until `ticks`.
[[nodiscard]] Outcome send_to_one_tile(const std::vector<UnitKind>& kinds, int ticks) {
    const world::ScopedGround guard(app::map_ground(arena()));
    std::vector<Placed> placed;
    placed.reserve(kinds.size());
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        placed.push_back(
            Placed{kinds[i], 8 + static_cast<int>(i % 5), 24 + static_cast<int>(i / 5)});
    }
    Sim sim = battle_of(placed);
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        sim.enqueue(Order{UnitId{static_cast<std::uint32_t>(i + 1)},
                          orders::MoveTo{Fixed::from_int(kGoalTile), Fixed::from_int(kGoalTile)}});
    }
    const std::int64_t goal = static_cast<std::int64_t>(kGoalTile) * Fixed::kOne;
    std::vector<bool> came(kinds.size(), false);
    Outcome out;
    for (int tick = 0; tick < ticks; ++tick) {
        sim.step();
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            const Unit& u = *sim.find(UnitId{static_cast<std::uint32_t>(i + 1)});
            const std::int64_t dx = u.x.raw - goal;
            const std::int64_t dy = u.y.raw - goal;
            if (!came[i]
                && (dx * dx) + (dy * dy)
                       < static_cast<std::int64_t>(kArriveRadiusRaw) * kArriveRadiusRaw) {
                came[i] = true;
                out.arrived_order.push_back(u.id);
            }
        }
    }
    out.closest_ratio = 1e9;
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const Unit& a = *sim.find(UnitId{static_cast<std::uint32_t>(i + 1)});
        out.unarrived += came[i] ? 0 : 1;
        const std::int64_t dx = a.x.raw - goal;
        const std::int64_t dy = a.y.raw - goal;
        out.spread = std::max(out.spread,
                              std::sqrt(static_cast<double>((dx * dx) + (dy * dy))) / Fixed::kOne);
        out.on_map = out.on_map && a.x.raw >= 0 && a.y.raw >= 0 && a.x.raw < kArena * Fixed::kOne
                     && a.y.raw < kArena * Fixed::kOne;
        out.settled = out.settled && a.vx.raw == 0 && a.vy.raw == 0
                      && std::sqrt(static_cast<double>((dx * dx) + (dy * dy))) / Fixed::kOne
                             < kSettledTiles;
        out.at.emplace_back(tiles(a.x.raw), tiles(a.y.raw));
        for (std::size_t j = i + 1; j < kinds.size(); ++j) {
            const Unit& b = *sim.find(UnitId{static_cast<std::uint32_t>(j + 1)});
            out.closest_ratio
                = std::min(out.closest_ratio,
                           std::sqrt(static_cast<double>(gap2(a, b))) / clearance(a.kind, b.kind));
        }
    }
    return out;
}

void print(const char* name, const Outcome& o) {
    std::cout << "  " << name << ": spread " << o.spread << " tiles, closest pair "
              << o.closest_ratio << " x its clearance, " << o.unarrived
              << " not inside the arrival radius\n    arrived:";
    for (const UnitId id : o.arrived_order) {
        std::cout << ' ' << id.value;
    }
    std::cout << "\n    ended:";
    for (const auto& [x, y] : o.at) {
        std::cout << " (" << x << "," << y << ")";
    }
    std::cout << "\n";
}

constexpr int kTicks = 1500;

} // namespace

TEST(BodyRadius, TanksKeepWhatTheyAlwaysKept) {
    EXPECT_EQ(clearance(UnitKind::Tank, UnitKind::Tank), kBodyRadiusRaw);
    const Outcome o = send_to_one_tile(std::vector<UnitKind>(10, UnitKind::Tank), kTicks);
    print("ten tanks", o);
    EXPECT_GE(o.closest_ratio, 1.0 - 1e-9);
    EXPECT_TRUE(o.settled) << "a unit was still driving, or ended far from the spot";
    EXPECT_TRUE(o.on_map);
}

TEST(BodyRadius, TenTurretsEndTheirRadiiApart) {
    EXPECT_GT(body_radius(UnitKind::Turret), body_radius(UnitKind::Tank));
    const Outcome o = send_to_one_tile(std::vector<UnitKind>(10, UnitKind::Turret), kTicks);
    print("ten turrets", o);
    EXPECT_GE(o.closest_ratio, 1.0 - 1e-9) << "two hulls inside each other";
    EXPECT_TRUE(o.settled) << "a unit was still driving, or ended far from the spot";
    EXPECT_TRUE(o.on_map);
}

TEST(BodyRadius, TenScavengersEndTheirRadiiApart) {
    EXPECT_GT(body_radius(UnitKind::Scavenger), body_radius(UnitKind::Tank));
    const Outcome o = send_to_one_tile(std::vector<UnitKind>(10, UnitKind::Scavenger), kTicks);
    print("ten scavengers", o);
    EXPECT_GE(o.closest_ratio, 1.0 - 1e-9) << "two scoops inside each other";
    EXPECT_TRUE(o.settled) << "a unit was still driving, or ended far from the spot";
    EXPECT_TRUE(o.on_map);
}

TEST(BodyRadius, ATurretAndATankAlsoKeepClear) {
    std::vector<UnitKind> kinds;
    for (int i = 0; i < 5; ++i) {
        kinds.push_back(UnitKind::Turret);
        kinds.push_back(UnitKind::Tank);
    }
    EXPECT_EQ(clearance(UnitKind::Turret, UnitKind::Tank),
              body_radius(UnitKind::Turret) + body_radius(UnitKind::Tank));
    const Outcome o = send_to_one_tile(kinds, kTicks);
    print("five turrets and five tanks", o);
    EXPECT_GE(o.closest_ratio, 1.0 - 1e-9);
    EXPECT_TRUE(o.settled) << "a unit was still driving, or ended far from the spot";
    EXPECT_TRUE(o.on_map);
}

/// The spreading does not let anyone cut in: the unit nearest the spot (unit 10, the front of the
/// block, ties by id) is the first inside the arrival radius, for every kind, as it was before.
TEST(BodyRadius, TheNearestUnitStillArrivesFirst) {
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::Turret, UnitKind::Scavenger}) {
        const Outcome o = send_to_one_tile(std::vector<UnitKind>(10, kind), kTicks);
        ASSERT_FALSE(o.arrived_order.empty());
        EXPECT_EQ(o.arrived_order.front().value, 10U) << "kind " << static_cast<int>(kind);
    }
}

TEST(BodyRadius, TheSpreadIsDeterministic) {
    const Outcome a = send_to_one_tile(std::vector<UnitKind>(10, UnitKind::Turret), kTicks);
    const Outcome b = send_to_one_tile(std::vector<UnitKind>(10, UnitKind::Turret), kTicks);
    EXPECT_EQ(a.at, b.at);
    EXPECT_EQ(a.arrived_order, b.arrived_order);
}

/// The radius is the DRAWING's: half the farthest the machine reaches from its centre in plan,
/// rounded up to an eighth of a tile. A model redrawn to reach past its radius fails here.
TEST(BodyRadius, EveryRadiusCoversItsDrawing) {
    constexpr double kTileM = kTileMetres;
    const auto covers = [&](UnitKind kind, double reach_metres) {
        const double pair_tiles = 2.0 * static_cast<double>(body_radius(kind)) / Fixed::kOne;
        std::cout << "  kind " << static_cast<int>(kind) << ": reach " << reach_metres
                  << " m = " << reach_metres / kTileM << " tiles, two of them keep " << pair_tiles
                  << " tiles\n";
        return pair_tiles * kTileM + 1e-4 >= reach_metres;
    };
    const auto hull = [](UnitKind kind) {
        const game::ShapeExtent e = game::shape_extent(kind);
        const double along = std::max(std::fabs(e.along_min), std::fabs(e.along_max));
        return std::hypot(along, e.across_max);
    };
    EXPECT_TRUE(covers(UnitKind::Tank, hull(UnitKind::Tank)));
    EXPECT_TRUE(covers(UnitKind::Scavenger, hull(UnitKind::Scavenger)));
    EXPECT_TRUE(covers(UnitKind::Turret, std::max(hull(UnitKind::Turret),
                                                  static_cast<double>(game::kTurretBarrelTip))));
    // ... and not by more than the eighth of a tile it is rounded up by.
    EXPECT_LT(2.0 * body_radius(UnitKind::Scavenger) / Fixed::kOne * kTileM
                  - hull(UnitKind::Scavenger),
              0.25 + 1e-4);
    EXPECT_LT(2.0 * body_radius(UnitKind::Turret) / Fixed::kOne * kTileM
                  - static_cast<double>(game::kTurretBarrelTip),
              0.25 + 1e-4);
}

/// G185: EVERY MOBILE KIND, by a loop over the table, so a kind added later cannot be forgotten.
/// The rule is the one above: two of a kind keep at least the farthest it is drawn to reach. A kind
/// with no authored shape must be a solid body in the ground instead, whose size test_scene.cpp
/// measures against its mesh (the wheeled recycler, the only one).
TEST(BodyRadius, EveryMobileKindsRadiusCoversItsDrawing) {
    int measured = 0;
    for (std::size_t k = 0; k < kUnitSpecs.size(); ++k) {
        const auto kind = static_cast<UnitKind>(k);
        if (!profile(kind).mobile) {
            continue;
        }
        const game::ShapeExtent e = game::shape_extent(kind);
        const double reach
            = std::hypot(std::max(std::fabs(e.along_min), std::fabs(e.along_max)), e.across_max);
        const double radius = static_cast<double>(body_radius(kind)) / Fixed::kOne;
        std::cout << "  " << kUnitSpecs.at(k).name << ": reach " << reach
                  << " m = " << reach / kTileMetres << " tiles, radius " << radius << ", two keep "
                  << 2.0 * radius << " tiles\n";
        if (reach == 0.0) {
            EXPECT_TRUE(has_solid_body(kind)) << kUnitSpecs.at(k).name << " has no drawn size";
            continue;
        }
        ++measured;
        EXPECT_GE((2.0 * radius * kTileMetres) + 1e-4, reach) << kUnitSpecs.at(k).name;
        EXPECT_GE(body_radius(kind), body_radius(UnitKind::Tank))
            << kUnitSpecs.at(k).name << " is packed closer than two tanks were";
    }
    EXPECT_GE(measured, 14);
}

/// G185: THE WALKER'S IS ITS WHOLE REACH, not half: two of them never touch, whichever way each
/// faces ("I built ten ... I only saw two"). It clears the gun arm too, which no extent counts.
TEST(BodyRadius, TwoWalkersNeverTouchWhicheverWayTheyFace) {
    const game::ShapeExtent e = game::shape_extent(UnitKind::Walker);
    const double reach
        = std::hypot(std::max(std::fabs(e.along_min), std::fabs(e.along_max)), e.across_max);
    const double pair
        = static_cast<double>(clearance(UnitKind::Walker, UnitKind::Walker)) / Fixed::kOne;
    EXPECT_GE(pair * kTileMetres, 2.0 * reach);
    EXPECT_GE(pair * kTileMetres, static_cast<double>(game::kWalkerGunTip));
}

} // namespace protekt::sim

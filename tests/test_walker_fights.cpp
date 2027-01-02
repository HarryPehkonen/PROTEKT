#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

#include "level_ground.hpp"
#include "protekt/world/ground.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>

/// THE WALKER FIGHTS LIKE THE HEAVY IT LOOKS LIKE (round 15, H2). Harri: "It moves very slowly, has
/// a ton of armour, and a very powerful and far-reaching weapon. Some of its downsides reloading
/// takes a long time, and it moves slowly. That includes turning." Armour, damage, reload and speed
/// were already so; REACH and TURNING are what this file adds, and the first test pins the four
/// that were not touched.
namespace protekt::sim {
namespace {

constexpr double kPi = 3.14159265358979323846;

Sim lone(UnitKind kind) {
    Scenario scenario{};
    scenario.seed = 7;
    Spawn spawn{};
    spawn.side = Side::Player;
    spawn.kind = kind;
    spawn.tile_x = 100;
    spawn.tile_y = 100;
    scenario.spawns.push_back(spawn);
    return Sim::create(scenario);
}

/// Sends the lone unit straight to -Y: 180 degrees from the +Y a hull that has never moved points
/// along. Returns the unit's id.
UnitId send_behind(Sim& sim) {
    const UnitId id = sim.units().front().id;
    sim.enqueue(Order{id, orders::MoveTo{Fixed::from_int(100), Fixed::from_int(70)}});
    return id;
}

/// Degrees from +Y (the way a hull that has never moved points) to the unit's velocity.
double velocity_degrees(const Unit& unit) {
    return std::abs(std::atan2(static_cast<double>(unit.vx.raw), static_cast<double>(unit.vy.raw)))
           * 180.0 / kPi;
}

TEST(WalkerFights, ArmourDamageReloadAndSpeedAreUnchanged) {
    const UnitSpec& s = spec_of(UnitKind::Walker);
    EXPECT_EQ(s.hp, 200);
    EXPECT_EQ(s.gun().damage, 16);
    EXPECT_EQ(s.gun().cooldown, 30);
    EXPECT_EQ(s.max_speed.raw, 6553);
}

TEST(WalkerFights, TheWalkersReachIsLongerThanTheTanksAndEveryOtherVehicles) {
    const std::int32_t walker = spec_of(UnitKind::Walker).range().raw;
    for (int i = 0; i < kUnitKindCount; ++i) {
        const UnitSpec& other = spec_of(static_cast<UnitKind>(i));
        if (static_cast<UnitKind>(i) == UnitKind::Walker || other.max_speed.raw == 0) {
            continue;
        }
        EXPECT_GT(walker, other.range().raw) << other.name;
    }
}

TEST(WalkerFights, AWalkerFacingTheWrongWayHasNotMovedInTwentyTicks) {
    // ON LEVEL GROUND (G7): seed 7's (100, 100) falls some 33 a tile east -- past friction (25.6),
    // so a walker standing there turning in place, which nobody is driving, ROLLS (1154 raw east
    // in 20 ticks, measured). This is about the turn, not the hill: it stands on drawn level
    // ground.
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    Sim sim = lone(UnitKind::Walker);
    const UnitId id = send_behind(sim);
    for (int i = 0; i < 20; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.find(id)->y, Fixed::from_int(100)) << "still turning, so still standing";
}

TEST(WalkerFights, ATankReversesAtOnce) {
    Sim sim = lone(UnitKind::Tank);
    const UnitId id = send_behind(sim);
    sim.step();
    EXPECT_NEAR(velocity_degrees(*sim.find(id)), 180.0, 0.5);
}

// ---- the symbols this slice adds: the Walker's OWN weapon, and a per-kind turn rate ----

TEST(WalkerFights, TheWalkerCarriesItsOwnGunAndNobodyElseDoes) {
    EXPECT_EQ(spec_of(UnitKind::Walker).weapon, WeaponId::WalkerGun);
    for (int i = 0; i < kUnitKindCount; ++i) {
        if (static_cast<UnitKind>(i) != UnitKind::Walker) {
            EXPECT_NE(spec_of(static_cast<UnitKind>(i)).weapon, WeaponId::WalkerGun)
                << spec_of(static_cast<UnitKind>(i)).name;
        }
    }
}

TEST(WalkerFights, TheRangesInTilesAreTankTwelveMortarFourteenRocketEighteenWalkerTwenty) {
    EXPECT_EQ(weapon_spec(WeaponId::TankGun).range.raw, 12 << 16) << "the tank's gun is untouched";
    EXPECT_EQ(weapon_spec(WeaponId::Mortar).range.raw, 14 << 16);
    EXPECT_EQ(weapon_spec(WeaponId::Rocket).range.raw, 18 << 16);
    EXPECT_EQ(weapon_spec(WeaponId::WalkerGun).range.raw, 20 << 16);
    EXPECT_EQ(spec_of(UnitKind::Walker).range().raw, 20 << 16);
    EXPECT_EQ(spec_of(UnitKind::Tank).range().raw, 12 << 16);
}

TEST(WalkerFights, TheWalkersBoltFliesAsFarAsItsReach) {
    const UnitSpec& s = spec_of(UnitKind::Walker);
    EXPECT_GE(s.gun().max_travel.raw, s.range().raw)
        << "or the bolt fizzles short of its own range";
}

TEST(WalkerFights, OnlyTheWalkerTurnsAtALimitedRateEveryOtherKindTurnsAtOnce) {
    for (int i = 0; i < kUnitKindCount; ++i) {
        const UnitKind kind = static_cast<UnitKind>(i);
        EXPECT_EQ(spec_of(kind).turn_decidegrees, kind == UnitKind::Walker ? 15 : 0)
            << spec_of(kind).name << " (0 is today's rate: no limit)";
    }
}

/// Degrees the unit's HEADING has turned from +Y.
double heading_degrees(const Unit& unit) {
    return std::abs(
               std::atan2(static_cast<double>(unit.heading_x), static_cast<double>(unit.heading_y)))
           * 180.0 / kPi;
}

TEST(WalkerFights, InTwentyTicksTheTankHasTurnedOneEightyAndTheWalkerThirty) {
    Sim tank = lone(UnitKind::Tank);
    const UnitId tank_id = send_behind(tank);
    Sim walker = lone(UnitKind::Walker);
    const UnitId walker_id = send_behind(walker);
    for (int i = 0; i < 20; ++i) {
        tank.step();
        walker.step();
    }
    // OLD tolerance 0.5 degrees. M1: the hill at (100,100) slides the tank sideways while it turns,
    // so by tick 20 it aims at the goal from a spot off the column and its velocity reads 179.32:
    // 0.68 degrees of slide, not of turning. The point -- a tank is not held back by a turn rate,
    // it faces the goal at once -- needs a degree, not half of one.
    EXPECT_NEAR(velocity_degrees(*tank.find(tank_id)), 180.0, 1.0);
    // 1.5 degrees a tick, 45 a second at 30 ticks a second.
    EXPECT_NEAR(heading_degrees(*walker.find(walker_id)), 30.0, 0.1);
}

TEST(WalkerFights, AWalkerSetsOffOnceItFacesItsFirstLegAndTakesAHundredAndTwentyTicksToDoIt) {
    // RE-RECORDED, G1 (go around): it took 120 ticks to turn the 180 degrees to a goal straight
    // behind it, because its route was one leg, straight at the goal -- through the hill at
    // (100, 100), whose slope slid it sideways. The route now bends round that hill (waypoints
    // (98, 97), (98, 95), (99, 93), (100, 70)), so the first leg is turned to sooner: it sets off
    // on tick 100. Old value 120 is the code at 20ec749; restored exactly by giving the planner
    // back its old edge rule (no slide, no clearance), which makes the route one leg again.
    // RE-MEASURED, G6 (the press): 120 again, and the route one leg again -- (100, 70), straight.
    // The hill at (100, 100) falls some 33 a tile to the east: past the old slide's threshold of
    // 32, so a parked unit slid there and the planner bent the route round it; under the press it
    // is gentler than the steepest grade (38.4), it holds a parked unit, and there is nothing to
    // go round. So the walker turns the whole 180 degrees at 1.5 a tick before it moves: it sets
    // off on tick 120. Old value 100 is the code at 896f2e5.
    // ON LEVEL GROUND (G7): seed 7's (100, 100) falls some 33 a tile east -- past friction (25.6),
    // so a walker standing there turning in place, which nobody is driving, ROLLS (1154 raw east
    // in 20 ticks, measured). This is about the turn, not the hill: it stands on drawn level
    // ground.
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    // Level, the route is one leg and the turn the whole 180 degrees: still 120.
    Sim sim = lone(UnitKind::Walker);
    const UnitId id = send_behind(sim);
    for (int i = 0; i < 119; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.find(id)->y, Fixed::from_int(100));
    for (int i = 0; i < 3; ++i) {
        sim.step();
    }
    EXPECT_LT(sim.find(id)->y, Fixed::from_int(100));
}

} // namespace
} // namespace protekt::sim

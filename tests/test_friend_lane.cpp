// G107: A FRIEND IN THE LANE IS A REASON TO MOVE.
//
// Harri: "If a non-turret is trying to shoot at an enemy asset, but something of ours is in the
// way, it should move to a different spot where it can shoot from."
//
// Before: `steer` moved an attacker only when the GROUND had no line (`has_line`); a friend in the
// lane was refused later, by `shot_hurts_friend`, and the gun stood loaded and silent behind it.
// The enemy is a SCAVENGER (unarmed), so every shot and every hp change is the tank's own; the
// friend is a CONSTRUCTOR (unarmed, never moves unless pushed), so it is only ever a body.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

#include "protekt/sim/projectile.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kWindow = 300;
/// A flat patch (found by scanning: a body left standing there does not drift), so a friend stays
/// where the test put it.
constexpr int kX = 20;
constexpr int kY = 20;

struct Lane {
    Sim sim;
    UnitId shooter{};
    UnitId friendly{};
    UnitId enemy{};
};

/// A shooter at (kX,kY), the enemy scavenger five tiles east, a friendly Constructor (`fx`, `fy`)
/// tiles from the shooter.
[[nodiscard]] Lane lane(UnitKind kind, int fx, int fy) {
    Scenario scenario{};
    scenario.seed = kSeed;
    Spawn gun{};
    gun.side = Side::Player;
    gun.kind = kind;
    gun.tile_x = kX;
    gun.tile_y = kY;
    Spawn body{};
    body.side = Side::Player;
    body.kind = UnitKind::Constructor;
    body.tile_x = kX + fx;
    body.tile_y = kY + fy;
    Spawn factory{};
    factory.side = Side::Enemy;
    factory.kind = UnitKind::Scavenger;
    factory.tile_x = kX + 5;
    factory.tile_y = kY;
    scenario.spawns = {gun, body, factory};
    Lane out{};
    out.sim = Sim::create(scenario);
    out.shooter = out.sim.units().at(0).id;
    out.friendly = out.sim.units().at(1).id;
    out.enemy = out.sim.units().at(2).id;
    return out;
}

[[nodiscard]] double travelled(const Fixed& x0, const Fixed& y0, const Unit& u) {
    return std::hypot(static_cast<double>(u.x.raw - x0.raw), static_cast<double>(u.y.raw - y0.raw))
           / Fixed::kOne;
}

struct Outcome {
    int shots = 0;
    int first_shot = -1;
    double moved = 0;
    double path = 0; ///< total length walked, every tick
    int last_move = -1;
};

[[nodiscard]] Outcome attack(Lane& l) {
    l.sim.enqueue(Order{l.shooter, orders::Attack{l.enemy}});
    const Unit& gun = *l.sim.find(l.shooter);
    const Fixed x0 = gun.x;
    const Fixed y0 = gun.y;
    Outcome out{};
    Fixed px = x0;
    Fixed py = y0;
    for (int tick = 0; tick < kWindow; ++tick) {
        l.sim.step();
        for (const Sim::Shot& shot : l.sim.shots()) {
            if (shot.shooter == l.shooter) {
                ++out.shots;
                out.first_shot = out.first_shot < 0 ? tick : out.first_shot;
            }
        }
        const Unit& now = *l.sim.find(l.shooter);
        if (now.x.raw != px.raw || now.y.raw != py.raw) {
            out.last_move = tick;
            out.path += travelled(px, py, now);
        }
        px = now.x;
        py = now.y;
    }
    out.moved = travelled(x0, y0, *l.sim.find(l.shooter));
    return out;
}

TEST(FriendLane, TheFriendIsReallyInTheLaneAndTheGroundIsClear) {
    Lane l = lane(UnitKind::Tank, 2, 0);
    const Unit& gun = *l.sim.find(l.shooter);
    const Unit& enemy = *l.sim.find(l.enemy);
    ASSERT_TRUE(has_line(gun, enemy, kSeed)) << "the ground blocks it: not this bug";
    EXPECT_TRUE(friend_in_lane(gun, gun.x, gun.y, enemy, l.sim.units()));
    EXPECT_FALSE(has_open_lane_from(gun, gun.x, gun.y, enemy, l.sim.units(), kSeed));
}

TEST(FriendLane, AShooterBehindAFriendStepsAsideAndFires) {
    Lane l = lane(UnitKind::Tank, 2, 0);
    const std::uint16_t friend_hp = l.sim.find(l.friendly)->hp;
    const Outcome out = attack(l);
    EXPECT_GT(out.shots, 0) << "stood loaded and silent behind its friend";
    EXPECT_GT(out.moved, 0.5) << "it did not step aside";
    EXPECT_LT(out.first_shot, 150) << "it took too long to find a lane";
    EXPECT_LT(l.sim.find(l.enemy)->hp, profile(UnitKind::Scavenger).hp);
    EXPECT_EQ(l.sim.find(l.friendly)->hp, friend_hp) << "it shot its friend on the way";
    // It kept the order: still attacking the same enemy.
    EXPECT_EQ(l.sim.find(l.shooter)->target.value, l.enemy.value);
}

TEST(FriendLane, AClearLaneMeansNoMoveAtAll) {
    Lane l = lane(UnitKind::Tank, 2, 3); // three tiles off the line
    const Unit& gun = *l.sim.find(l.shooter);
    ASSERT_TRUE(has_open_lane_from(gun, gun.x, gun.y, *l.sim.find(l.enemy), l.sim.units(), kSeed));
    const Outcome out = attack(l);
    EXPECT_GT(out.shots, 0);
    EXPECT_EQ(out.path, 0.0) << "a unit with a clear lane moved";
}

TEST(FriendLane, ATurretInTheSamePlaceDoesNotMove) {
    Lane l = lane(UnitKind::Turret, 2, 0);
    const Outcome out = attack(l);
    EXPECT_EQ(out.path, 0.0) << "a turret walked";
    Lane d = lane(UnitKind::DeployedTurret, 2, 0);
    const Outcome dep = attack(d);
    EXPECT_EQ(dep.path, 0.0) << "a deployed turret walked";
    EXPECT_EQ(d.sim.find(d.friendly)->hp, profile(UnitKind::Constructor).hp)
        << "a turret shot through its friend";
}

TEST(FriendLane, TheChosenSpotIsClearAndIsNotRepickedForever) {
    Lane l = lane(UnitKind::Tank, 2, 0);
    const Unit& gun = *l.sim.find(l.shooter);
    const Unit& enemy = *l.sim.find(l.enemy);
    const std::optional<ScootSpot> spot = firing_spot(kSeed, l.sim.units(), gun, enemy);
    if (!spot) {
        FAIL() << "no spot found";
    }
    EXPECT_TRUE(has_open_lane_from(gun, spot->x, spot->y, enemy, l.sim.units(), kSeed))
        << "the spot is as blocked as where it stands";
    // The walk: it settles. Once it has stopped it never moves again, and it did not wander.
    const Outcome out = attack(l);
    EXPECT_LT(out.last_move, 150) << "still moving at the end: it thrashes";
    EXPECT_LT(out.path, 8.0) << "it walked far more than a step aside";
}

TEST(FriendLane, TheSameBattleGivesTheSameSpotAndTheSameHash) {
    Lane a = lane(UnitKind::Tank, 2, 0);
    Lane b = lane(UnitKind::Tank, 2, 0);
    (void)attack(a);
    (void)attack(b);
    EXPECT_EQ(a.sim.state_hash(), b.sim.state_hash());
}

TEST(FriendLane, AFriendBeyondTheTargetOrBehindTheGunIsNotInTheLane) {
    Lane beyond = lane(UnitKind::Tank, 7, 0);
    const Unit& gun = *beyond.sim.find(beyond.shooter);
    EXPECT_FALSE(
        friend_in_lane(gun, gun.x, gun.y, *beyond.sim.find(beyond.enemy), beyond.sim.units()));
    Lane behind = lane(UnitKind::Tank, -2, 0);
    EXPECT_FALSE(friend_in_lane(
        *behind.sim.find(behind.shooter), behind.sim.find(behind.shooter)->x,
        behind.sim.find(behind.shooter)->y, *behind.sim.find(behind.enemy), behind.sim.units()));
}

TEST(FriendLane, TheLaneIsTheBoltsHitRadiusWideAndNoWider) {
    Lane l = lane(UnitKind::Tank, 2, 0);
    const Unit& gun = *l.sim.find(l.shooter);
    const Unit& enemy = *l.sim.find(l.enemy);
    std::vector<Unit> units(l.sim.units().begin(), l.sim.units().end());
    Unit& body = units.at(1);
    const std::int64_t line_y = gun.y.raw; // the gun and the enemy stand on the same row
    ASSERT_EQ(enemy.y.raw, line_y);
    const std::int32_t radius = kProjectileHitRadius.raw;
    body.y = Fixed::from_raw(static_cast<std::int32_t>(line_y + radius - 64));
    EXPECT_TRUE(friend_in_lane(gun, gun.x, gun.y, enemy, units)) << "just inside the hit radius";
    body.y = Fixed::from_raw(static_cast<std::int32_t>(line_y + radius + 64));
    EXPECT_FALSE(friend_in_lane(gun, gun.x, gun.y, enemy, units)) << "just outside it";
    body.y = Fixed::from_raw(static_cast<std::int32_t>(line_y - radius + 64));
    EXPECT_TRUE(friend_in_lane(gun, gun.x, gun.y, enemy, units)) << "the other side, inside";
}

TEST(FriendLane, ALobbingGunIsNotBlockedByAFriendUnderItsArc) {
    Lane l = lane(UnitKind::MortarBike, 2, 0);
    const Unit& gun = *l.sim.find(l.shooter);
    EXPECT_FALSE(friend_in_lane(gun, gun.x, gun.y, *l.sim.find(l.enemy), l.sim.units()));
}

} // namespace
} // namespace protekt::sim

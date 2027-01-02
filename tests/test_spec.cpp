#include "protekt/sim/projectile.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstring>

/// The spec table is the one place a kind's numbers live. Every stat of every kind is pinned here
/// to the constant the game has always used, so a wrong entry names itself.
namespace protekt::sim {
namespace {

TEST(Spec, TableCoversEveryKind) {
    EXPECT_EQ(kUnitSpecs.size(), static_cast<std::size_t>(kUnitKindCount));
}

TEST(Spec, EveryKindHasAName) {
    for (int i = 0; i < kUnitKindCount; ++i) {
        const UnitSpec& spec = spec_of(static_cast<UnitKind>(i));
        ASSERT_NE(spec.name, nullptr) << "kind " << i;
        EXPECT_GT(std::strlen(spec.name), 0U) << "kind " << i;
    }
}

TEST(Spec, TankStats) {
    const UnitSpec& s = spec_of(UnitKind::Tank);
    EXPECT_STREQ(s.name, "tank");
    EXPECT_EQ(s.hp, kTankHp);
    EXPECT_EQ(s.max_speed.raw, kTankSpeedRaw);
    EXPECT_EQ(s.range().raw, kTankRangeRaw);
    EXPECT_EQ(s.gun().damage, kTankDamage);
    EXPECT_EQ(s.gun().cooldown, kTankCooldownTicks);
}

TEST(Spec, HoverTankHasTheTanksNumbers) {
    const UnitSpec& s = spec_of(UnitKind::HoverTank);
    EXPECT_STREQ(s.name, "hovertank");
    EXPECT_EQ(s.hp, kTankHp);
    EXPECT_EQ(s.max_speed.raw, kTankSpeedRaw);
    EXPECT_EQ(s.range().raw, kTankRangeRaw);
    EXPECT_EQ(s.gun().damage, kTankDamage);
    EXPECT_EQ(s.gun().cooldown, kTankCooldownTicks);
}

TEST(Spec, TurretStats) {
    const UnitSpec& s = spec_of(UnitKind::Turret);
    EXPECT_STREQ(s.name, "turret");
    EXPECT_EQ(s.hp, kTurretHp);
    EXPECT_EQ(s.max_speed.raw, kTurretSpeedRaw);
    EXPECT_EQ(s.range().raw, kTurretRangeRaw);
    EXPECT_EQ(s.gun().damage, kTurretDamage);
    EXPECT_EQ(s.gun().cooldown, kTurretCooldownTicks);
}

TEST(Spec, FactoryStats) {
    const UnitSpec& s = spec_of(UnitKind::Factory);
    EXPECT_STREQ(s.name, "factory");
    EXPECT_EQ(s.hp, kFactoryHp);
    EXPECT_EQ(s.max_speed.raw, 0);
    EXPECT_EQ(s.range().raw, 0);
    EXPECT_EQ(s.gun().damage, 0);
    EXPECT_EQ(s.gun().cooldown, 0);
}

TEST(Spec, IndexedByTheUnchangedEnumValues) {
    EXPECT_EQ(static_cast<int>(UnitKind::Tank), 0);
    EXPECT_EQ(static_cast<int>(UnitKind::Turret), 1);
    EXPECT_EQ(static_cast<int>(UnitKind::Factory), 2);
    EXPECT_EQ(static_cast<int>(UnitKind::HoverTank), 3);
    EXPECT_STREQ(kUnitSpecs.at(1).name, "turret");
}

TEST(Spec, ProfileIsTheTableRead) {
    for (int i = 0; i < kUnitKindCount; ++i) {
        const UnitKind kind = static_cast<UnitKind>(i);
        const UnitSpec& s = spec_of(kind);
        const UnitProfile p = profile(kind);
        EXPECT_EQ(p.hp, s.hp) << s.name;
        EXPECT_EQ(p.max_speed.raw, s.max_speed.raw) << s.name;
        EXPECT_EQ(p.weapon_range.raw, s.range().raw) << s.name;
        EXPECT_EQ(p.damage, s.gun().damage) << s.name;
        EXPECT_EQ(p.cooldown_ticks, s.gun().cooldown) << s.name;
        EXPECT_EQ(p.mobile, s.max_speed.raw > 0) << s.name;
    }
}

// The weapon block. `bolt_speed` is the bolt's speed in raw tiles per tick; `arc` is the steepest
// climb the launch allows, in tiles of rise per tile of run, Q16.16 (today: 2.0 for every gun).
constexpr std::int32_t kTodaysArcRaw = 2 * Fixed::kOne;

TEST(SpecWeapon, EveryArmedKindKeepsTodaysBoltSpeedAndArc) {
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::Turret, UnitKind::HoverTank}) {
        const UnitSpec& s = spec_of(kind);
        EXPECT_EQ(s.gun().bolt_speed.raw, kProjectileSpeedRaw) << s.name;
        EXPECT_EQ(s.gun().arc.raw, kTodaysArcRaw) << s.name;
    }
}

TEST(SpecWeapon, FactoryWeaponColumnsAreAllZero) {
    const UnitSpec& s = spec_of(UnitKind::Factory);
    EXPECT_EQ(s.gun().bolt_speed.raw, 0);
    EXPECT_EQ(s.gun().arc.raw, 0);
    EXPECT_EQ(s.range().raw, 0);
    EXPECT_EQ(s.gun().damage, 0);
    EXPECT_EQ(s.gun().cooldown, 0);
}

namespace {
Unit gun_of(UnitKind kind) {
    Unit unit{};
    unit.id = UnitId{1};
    unit.kind = kind;
    unit.side = Side::Player;
    unit.x = Fixed::from_int(100);
    unit.y = Fixed::from_int(100);
    unit.hp = kTankHp;
    return unit;
}
constexpr std::uint64_t kSeed = 7;
} // namespace

TEST(SpecWeapon, LaunchSpeedComesFromTheShootersSpec) {
    Unit target = gun_of(UnitKind::Tank);
    target.id = UnitId{2};
    target.side = Side::Enemy;
    target.x = Fixed::from_int(112);
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::Turret, UnitKind::HoverTank}) {
        const Projectile bolt = launch(gun_of(kind), target, 8, kSeed);
        EXPECT_EQ(bolt.vx.raw, spec_of(kind).gun().bolt_speed.raw) << spec_of(kind).name;
    }
}

TEST(SpecWeapon, LaunchTowardsStraightUpIsTheSpecSpeedInHeightUnits) {
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::Turret, UnitKind::HoverTank}) {
        const Projectile bolt = launch_towards(gun_of(kind), Fixed::zero(), Fixed::zero(),
                                               Fixed::from_int(1), UnitId{}, 8, kSeed);
        EXPECT_EQ(bolt.vz.raw, spec_of(kind).gun().bolt_speed.raw * kHeightUnitsPerTile)
            << spec_of(kind).name;
    }
}

TEST(SpecWeapon, LaunchClampsTheClimbToTheSpecArc) {
    // A factory one raw unit away and much taller than the muzzle: the unclamped climb is huge.
    Unit target = gun_of(UnitKind::Factory);
    target.id = UnitId{2};
    target.side = Side::Enemy;
    target.x = Fixed::from_raw(Fixed::from_int(100).raw + 1);
    const UnitSpec& s = spec_of(UnitKind::Tank);
    const Projectile bolt = launch(gun_of(UnitKind::Tank), target, 8, kSeed);
    const std::int64_t steepest = static_cast<std::int64_t>(s.gun().arc.raw)
                                  * s.gun().bolt_speed.raw / Fixed::kOne * kHeightUnitsPerTile;
    EXPECT_EQ(bolt.vz.raw, steepest);
}

// THE FACTORY'S FOUR NEW KINDS (2026-10-30). Every number is PROVISIONAL -- Harri's to change once
// he has played it -- and pinned as a VALUE (not through the constant that builds it), so a later
// edit to the table has to be deliberate. The tank's: hp 100, damage 8, cooldown 15, speed 13107
// raw (0.2 tiles/tick), range 12.
TEST(SpecFactoryKinds, TheAssaultTankIsTheTanksGunOnThreeHalvesTheHull) {
    const UnitSpec& s = spec_of(UnitKind::AssaultTank);
    EXPECT_EQ(s.hp, 150);
    EXPECT_EQ(s.max_speed.raw, 13107);
    EXPECT_EQ(s.range().raw, 12 << 16);
    EXPECT_EQ(s.gun().damage, 12);
    EXPECT_EQ(s.gun().cooldown, 15);
    EXPECT_EQ(s.gun().splash_radius.raw, 0);
    EXPECT_EQ(s.gun().gravity.raw, 0) << "a straight bolt";
    EXPECT_EQ(s.cost(), 70);
    EXPECT_EQ(s.build_ticks, 1400);
}

TEST(SpecFactoryKinds, TheWalkerIsSlowHeavyAndTwiceTheTanksHitAndReload) {
    const UnitSpec& s = spec_of(UnitKind::Walker);
    EXPECT_EQ(s.hp, 200);
    EXPECT_EQ(s.max_speed.raw, 13107 / 2);
    EXPECT_EQ(s.range().raw, 20 << 16) << "its OWN gun now (was the tank's 12), H2";
    EXPECT_EQ(s.gun().damage, 16);
    EXPECT_EQ(s.gun().cooldown, 30);
    EXPECT_EQ(s.gun().splash_radius.raw, 0);
    EXPECT_EQ(s.gun().gravity.raw, 0) << "a straight bolt";
    EXPECT_EQ(s.cost(), 100);
    EXPECT_EQ(s.build_ticks, 2000);
}

TEST(SpecFactoryKinds, TheApcIsTheFastestGroundVehicleWithALightGun) {
    const UnitSpec& s = spec_of(UnitKind::Apc);
    EXPECT_EQ(s.hp, 100);
    EXPECT_EQ(s.max_speed.raw, 13107 * 3 / 2);
    EXPECT_EQ(s.range().raw, spec_of(UnitKind::Scout).range().raw) << "the scout's 10 tiles";
    EXPECT_EQ(s.gun().damage, 4);
    EXPECT_EQ(s.gun().cooldown, 7);
    EXPECT_EQ(s.gun().splash_radius.raw, 0);
    EXPECT_EQ(s.gun().gravity.raw, 0) << "a straight bolt";
    EXPECT_EQ(s.cost(), 50);
    EXPECT_EQ(s.build_ticks, 1000);
    EXPECT_GT(s.range().raw, 0) << "armed: it has no troops to carry yet, so it must fight";
}

TEST(SpecFactoryKinds, TheBomberDropsTheMortarsLobbedShellWithAOneAndAHalfTileSplash) {
    const UnitSpec& s = spec_of(UnitKind::Bomber);
    const WeaponSpec& mortar = weapon_spec(WeaponId::Mortar);
    EXPECT_EQ(s.hp, 75);
    EXPECT_EQ(s.max_speed.raw, 26214) << "twice the tank's 13107: the fastest vehicle";
    EXPECT_EQ(s.range().raw, 14 << 16);
    EXPECT_EQ(s.gun().damage, 16);
    EXPECT_EQ(s.gun().cooldown, 45);
    EXPECT_EQ(s.gun().splash_radius.raw, 3 * Fixed::kOne / 2) << "1.5 tiles";
    EXPECT_EQ(s.cost(), 75);
    EXPECT_EQ(s.build_ticks, 1500);
    // The bomb IS the existing lobbed shell: no ballistics of its own.
    EXPECT_EQ(s.gun().gravity.raw, mortar.gravity.raw);
    EXPECT_EQ(s.gun().arc.raw, mortar.arc.raw);
    EXPECT_EQ(s.gun().bolt_speed.raw, mortar.bolt_speed.raw);
    EXPECT_GT(s.gun().gravity.raw, 0);
}

TEST(SpecFactoryKinds, TheFourOldKindsNowCarryTheirPrices) {
    EXPECT_EQ(spec_of(UnitKind::MortarBike).cost(), 45);
    EXPECT_EQ(spec_of(UnitKind::MortarBike).build_ticks, 900);
    EXPECT_EQ(spec_of(UnitKind::Scout).cost(), 50) << "Harri's human list; it was 45";
    EXPECT_EQ(spec_of(UnitKind::Scout).build_ticks, 900) << "unchanged by the price";
    EXPECT_EQ(spec_of(UnitKind::Tank).cost(), 55) << "Harri's cost; it was 40";
    EXPECT_EQ(spec_of(UnitKind::Tank).build_ticks, 900) << "the one exception to 20 ticks a scrap";
    EXPECT_EQ(spec_of(UnitKind::RocketTank).cost(), 65);
    EXPECT_EQ(spec_of(UnitKind::RocketTank).build_ticks, 1300);
}

// PROVISIONAL, like every number of the factory kinds: Harri plays it and corrects it.
TEST(SpecFactoryKinds, TheMissileScoutIsTheScoutsHullCarryingTheRocketTanksRocket) {
    const UnitSpec& s = spec_of(UnitKind::MslScout);
    const UnitSpec& scout = spec_of(UnitKind::Scout);
    const UnitSpec& rocket = spec_of(UnitKind::RocketTank);
    EXPECT_EQ(s.hp, scout.hp);
    EXPECT_EQ(s.max_speed.raw, scout.max_speed.raw);
    EXPECT_EQ(s.range().raw, rocket.range().raw);
    EXPECT_EQ(s.gun().damage, rocket.gun().damage);
    EXPECT_EQ(s.gun().cooldown, rocket.gun().cooldown);
    EXPECT_EQ(s.gun().bolt_speed.raw, rocket.gun().bolt_speed.raw);
    EXPECT_GT(s.range().raw, 0) << "armed";
    EXPECT_EQ(s.cost(), 45);
    EXPECT_EQ(s.build_ticks, 900) << "20 ticks a scrap";
    EXPECT_NE(s.cost(), scout.cost()) << "two vehicles, two prices";
    EXPECT_TRUE(is_drivable(UnitKind::MslScout));
    EXPECT_FALSE(is_tank(UnitKind::MslScout));
}

TEST(SpecFactoryKinds, EveryFactoryKindIsQueueableAndTheUnpricedOnesAreNot) {
    for (const UnitKind kind : {UnitKind::MortarBike, UnitKind::Scout, UnitKind::Tank,
                                UnitKind::RocketTank, UnitKind::AssaultTank, UnitKind::Walker,
                                UnitKind::Apc, UnitKind::Bomber, UnitKind::MslScout}) {
        EXPECT_TRUE(is_queueable(kind)) << spec_of(kind).name;
    }
    // The scavenger keeps its own 20/300 row, and the recycler's list adds the turret and the four
    // support vehicles; the rest have no price and are not buildable.
    for (const UnitKind kind :
         {UnitKind::Scavenger, UnitKind::Turret, UnitKind::Tug, UnitKind::Constructor,
          UnitKind::ServiceTruck, UnitKind::ServicePod}) {
        EXPECT_TRUE(is_queueable(kind)) << spec_of(kind).name;
    }
    for (const UnitKind kind :
         {UnitKind::Factory, UnitKind::DeployedRecycler, UnitKind::Recycler,
          UnitKind::DeployedTurret, UnitKind::DeployedScavenger, UnitKind::HoverTank}) {
        EXPECT_FALSE(is_queueable(kind)) << spec_of(kind).name;
    }
}

TEST(SpecFactoryKinds, EveryNewKindIsDrivableAndNotATank) {
    for (const UnitKind kind :
         {UnitKind::AssaultTank, UnitKind::Walker, UnitKind::Apc, UnitKind::Bomber}) {
        EXPECT_TRUE(is_drivable(kind)) << spec_of(kind).name;
        EXPECT_FALSE(is_tank(kind)) << spec_of(kind).name;
    }
}

TEST(SpecScavenger, ItHasTwiceTheTanksHullAndTakesFiftyScoutShotsToKill) {
    EXPECT_EQ(spec_of(UnitKind::Scavenger).hp, 2 * kTankHp)
        << "heavy armour: twice the tank's hull (G104); it was the tank's, and 60 before";
    const int scout_damage = spec_of(UnitKind::Scout).gun().damage;
    ASSERT_EQ(scout_damage, 4);
    // Ceiling division: the shots it takes to bring 200 hp to zero or below.
    const int shots = (spec_of(UnitKind::Scavenger).hp + scout_damage - 1) / scout_damage;
    EXPECT_EQ(shots, 50) << "it was 25 at 100 hp, 15 at 60";
    // Everything else about it is as it was.
    EXPECT_EQ(spec_of(UnitKind::Scavenger).range().raw, 0) << "still unarmed";
    EXPECT_EQ(spec_of(UnitKind::Scavenger).cost(), 20);
    EXPECT_EQ(spec_of(UnitKind::Scavenger).build_ticks, 300);
}

// HARRI'S VEHICLE IDENTITIES (2026-11-03): "The bomber is the fastest-moving vehicle in the game.
// Next, much slower, but still quite fast, is the mortar bike. It has next to no shields. Walkers
// are the slowest ... very thick armour. Rocket tanks move fairly slowly, but not as slowly as
// walkers." The ranking is the claim; the numbers below are written out, not read from a constant.
TEST(SpecIdentity, SpeedRanksBomberThenMortarBikeThenRocketTankThenWalker) {
    const std::int32_t bomber = spec_of(UnitKind::Bomber).max_speed.raw;
    const std::int32_t bike = spec_of(UnitKind::MortarBike).max_speed.raw;
    const std::int32_t rocket = spec_of(UnitKind::RocketTank).max_speed.raw;
    const std::int32_t walker = spec_of(UnitKind::Walker).max_speed.raw;
    EXPECT_GT(bomber, bike);
    EXPECT_GT(bike, rocket);
    EXPECT_GT(rocket, walker);
    // "Much slower" than the bomber: the bike makes at most four fifths of its speed.
    EXPECT_LE(bike * 5, bomber * 4);
    // The tank is 13107 raw (0.2 tiles a tick); each rank in tank-speed terms.
    EXPECT_EQ(bomber, 26214);
    EXPECT_EQ(bike, 16383);
    EXPECT_EQ(rocket, 9830);
    EXPECT_EQ(walker, 6553);
}

TEST(SpecIdentity, TheBomberIsTheFastestKindInTheGame) {
    const std::int32_t bomber = spec_of(UnitKind::Bomber).max_speed.raw;
    for (int i = 0; i < kUnitKindCount; ++i) {
        const UnitKind kind = static_cast<UnitKind>(i);
        if (kind != UnitKind::Bomber) {
            EXPECT_GT(bomber, spec_of(kind).max_speed.raw) << spec_of(kind).name;
        }
    }
}

TEST(SpecIdentity, TheWalkerIsTheSlowestVehicleBarTheCrawlingTurret) {
    const std::int32_t walker = spec_of(UnitKind::Walker).max_speed.raw;
    for (int i = 0; i < kUnitKindCount; ++i) {
        const UnitKind kind = static_cast<UnitKind>(i);
        const std::int32_t speed = spec_of(kind).max_speed.raw;
        if (speed == 0 || kind == UnitKind::Walker || kind == UnitKind::Turret) {
            continue; // a building never moves; the turret is a deployable weapon that crawls
        }
        EXPECT_GT(speed, walker) << spec_of(kind).name;
    }
}

TEST(SpecIdentity, ArmourRanksWalkerThenRocketTankThenMortarBike) {
    const std::uint16_t walker = spec_of(UnitKind::Walker).hp;
    const std::uint16_t rocket = spec_of(UnitKind::RocketTank).hp;
    const std::uint16_t bike = spec_of(UnitKind::MortarBike).hp;
    EXPECT_GT(walker, rocket);
    EXPECT_GT(rocket, bike);
    EXPECT_GE(walker, bike * 4) << "the walker's armour is not merely more, it is far more";
    EXPECT_EQ(walker, 200);
    EXPECT_EQ(rocket, 100);
    EXPECT_EQ(bike, 40);
}

} // namespace
} // namespace protekt::sim

// G100: A GUN IS DANGEROUS ON ITS OWN -- an idle armed unit defends its ground.
//
// Harri: "If I place a tank, turret, whatever with a weapon, near a biometal pool, it should stop
// anything from the enemy from coming near the pool." The rule under test is ONE rule with no kind
// list: a unit with a weapon, not working an order, fires IN PLACE at the nearest hostile its own
// weapon reaches with a line of fire (and, with the knowledge model on, that its side SEES).
//
// The enemies are SCAVENGERS (unarmed), so every shot in the record is the gun under test's and
// "the hull fell" is the whole assertion.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include "protekt/sim/projectile.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kWindow = 240; ///< eight seconds: many tank cooldowns (15) and several beats (15)

[[nodiscard]] Sim build(std::vector<Spawn> spawns, bool sight = false) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.sight = sight;
    scenario.spawns = std::move(spawns);
    return Sim::create(scenario);
}

[[nodiscard]] UnitId nth(const Sim& sim, Side side, int index) {
    int seen = 0;
    for (const Unit& unit : sim.units()) {
        if (unit.side == side && seen++ == index) {
            return unit.id;
        }
    }
    return UnitId{};
}

[[nodiscard]] std::uint16_t hp_of(const Sim& sim, UnitId id) { return sim.find(id)->hp; }

/// Did `who` fire during `ticks` steps? (Read off the per-step shot record.)
[[nodiscard]] bool fires_within(Sim& sim, UnitId who, int ticks) {
    bool fired = false;
    for (int tick = 0; tick < ticks; ++tick) {
        sim.step();
        for (const Sim::Shot& shot : sim.shots()) {
            fired = fired || shot.shooter == who;
        }
    }
    return fired;
}

/// A place for a tank at (x, y) and a scavenger `gap` tiles east of it, where the bolt has a line
/// (`want_line`) or a hill is in the way (`!want_line`). Found by asking the sim, not by guessing;
/// `x` is -1 when there is none.
struct Pair {
    int x{};
    int y{};
    int gap{};
};
[[nodiscard]] Pair find_pair(bool want_line, int gap) {
    for (int y = 60; y < 200; y += 3) {
        for (int x = 60; x < 190; x += 3) {
            Sim sim = build({{UnitKind::Tank, Side::Player, x, y},
                             {UnitKind::Scavenger, Side::Enemy, x + gap, y}});
            const Unit& tank = *sim.find(nth(sim, Side::Player, 0));
            const Unit& prey = *sim.find(nth(sim, Side::Enemy, 0));
            const std::int64_t dx = prey.x.raw - tank.x.raw;
            const std::int64_t dy = prey.y.raw - tank.y.raw;
            const std::int64_t reach = std::int64_t{12} << 16;
            if (dx * dx + dy * dy > reach * reach) {
                continue; // placement nudged them out of range: not the pair asked for
            }
            if (has_line(tank, prey, kSeed) == want_line) {
                return Pair{x, y, gap};
            }
        }
    }
    return Pair{-1, -1, gap};
}

TEST(IdleGuns, AnIdleTankShootsTheScavengerThatWalksIntoItsRangeWithNoOrderGiven) {
    // HIS ACCEPTANCE: a tank parked, an enemy scavenger in range, and nobody presses anything.
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    ASSERT_EQ(sim.find(tank)->stance, Stance::Idle);
    const std::uint16_t before = hp_of(sim, prey);
    EXPECT_TRUE(fires_within(sim, tank, kWindow));
    EXPECT_LT(hp_of(sim, prey), before) << "the scavenger's hull did not fall";
}

TEST(IdleGuns, G104AScavengersHullIsTwiceTheTanksAndItsKillTakesTwiceTheHits) {
    // HIS RULING (G104): "double the armour on scavengers; they should take a heavy pounding".
    EXPECT_EQ(profile(UnitKind::Scavenger).hp, 2 * profile(UnitKind::Tank).hp);
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId prey = nth(sim, Side::Enemy, 0);
    int hits = 0;
    std::uint16_t last = hp_of(sim, prey);
    bool dead = false;
    for (int tick = 0; tick < 1200 && !dead; ++tick) {
        sim.step();
        const Unit* unit = sim.find(prey);
        if (unit == nullptr || unit->hp == 0) {
            ++hits; // the killing blow
            dead = true;
        } else if (unit->hp < last) {
            ++hits;
            last = unit->hp;
        }
    }
    EXPECT_TRUE(dead) << "still dies when focused";
    // 200 hp at the tank's 8 a hit: 25 hits (it was 13 at 100).
    EXPECT_EQ(hits, (2 * kTankHp + kTankDamage - 1) / kTankDamage);
}

TEST(IdleGuns, ADeployedTurretIsTheSameRuleNotAKindListEntry) {
    const Pair at = find_pair(true, 8);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::DeployedTurret, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::uint16_t before = hp_of(sim, prey);
    for (int tick = 0; tick < kWindow; ++tick) {
        sim.step();
    }
    EXPECT_LT(hp_of(sim, prey), before);
}

TEST(IdleGuns, ItDoesNotFireAtWhatItsWeaponCannotReach) {
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    // 20 tiles: beyond a tank's 12 (and the scavenger is not driven toward it).
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + 20, at.y}});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::uint16_t before = hp_of(sim, prey);
    EXPECT_FALSE(fires_within(sim, tank, kWindow));
    EXPECT_EQ(hp_of(sim, prey), before);
}

TEST(IdleGuns, ItDoesNotFireAtWhatIsBehindAHill) {
    const Pair at = find_pair(false, 8);
    ASSERT_GE(at.x, 0) << "no hill between a tank and a scavenger within reach on seed 42";
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::uint16_t before = hp_of(sim, prey);
    EXPECT_FALSE(fires_within(sim, tank, kWindow));
    EXPECT_EQ(hp_of(sim, prey), before);
}

TEST(IdleGuns, ItDoesNotFireAtItsOwnSide) {
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Player, at.x + at.gap, at.y}});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId friendly = nth(sim, Side::Player, 1);
    const std::uint16_t before = hp_of(sim, friendly);
    EXPECT_FALSE(fires_within(sim, tank, kWindow));
    EXPECT_EQ(hp_of(sim, friendly), before);
}

TEST(IdleGuns, AnAttackOrderKeepsItsNamedTargetWhenANearerHostileAppears) {
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    // Two prey in line: the NEAR one 4 tiles off, the NAMED one 9 -- both inside 12.
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + 4, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + 9, at.y}});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId near_prey = nth(sim, Side::Enemy, 0);
    const UnitId named = nth(sim, Side::Enemy, 1);
    const Unit& t = *sim.find(tank);
    if (!has_line(t, *sim.find(named), kSeed) || !has_line(t, *sim.find(near_prey), kSeed)) {
        GTEST_SKIP() << "the rig's ground does not give both a line";
    }
    sim.enqueue(Order{tank, orders::Attack{named}});
    std::vector<UnitId> aimed_at;
    for (int tick = 0; tick < 120; ++tick) {
        sim.step();
        for (const Sim::Shot& shot : sim.shots()) {
            if (shot.shooter == tank) {
                aimed_at.push_back(shot.target);
            }
        }
    }
    ASSERT_FALSE(aimed_at.empty());
    EXPECT_EQ(aimed_at.front(), named) << "the nearer hostile stole the named target";
}

TEST(IdleGuns, AUnitWithAMoveOrderFiresAtNothingOnTheWay) {
    const Pair at = find_pair(true, 5);
    ASSERT_GE(at.x, 0);
    // The prey is 5 tiles off the tank's line; the tank is told to drive on, 40 tiles west, away.
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::uint16_t before = hp_of(sim, prey);
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(at.x - 30), Fixed::from_int(at.y)}});
    sim.step();
    ASSERT_EQ(sim.find(tank)->stance, Stance::MoveTo);
    bool fired = false;
    for (int tick = 0; tick < 60; ++tick) { // while it is still on its way and in reach
        sim.step();
        if (sim.find(tank)->stance != Stance::MoveTo) {
            break;
        }
        for (const Sim::Shot& shot : sim.shots()) {
            fired = fired || shot.shooter == tank;
        }
    }
    EXPECT_FALSE(fired) << "a unit driving to a point shot at what it passed";
    EXPECT_EQ(hp_of(sim, prey), before);
}

TEST(IdleGuns, AnUndeployedTurretFiresOnceItHasStoodStillLongEnoughToMount) {
    const Pair at = find_pair(true, 8);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::Turret, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::uint16_t before = hp_of(sim, prey);
    for (int tick = 0; tick < kWindow; ++tick) {
        sim.step();
    }
    EXPECT_LT(hp_of(sim, prey), before);
}

TEST(IdleGuns, ADeployedScavengerOnItsPoolIsShotToo) {
    const Pair at = find_pair(true, 8);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::DeployedScavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::uint16_t before = hp_of(sim, prey);
    for (int tick = 0; tick < kWindow; ++tick) {
        sim.step();
    }
    EXPECT_LT(hp_of(sim, prey), before);
}

TEST(IdleGuns, WithFogOnATurretStillShootsAScavenger) {
    const Pair at = find_pair(true, 8);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::DeployedTurret, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}},
                    true);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::uint16_t before = hp_of(sim, prey);
    for (int tick = 0; tick < kWindow; ++tick) {
        sim.step();
    }
    EXPECT_LT(hp_of(sim, prey), before);
}

TEST(IdleGuns, TheDrivenUnitDoesNotAutoFire) {
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}});
    const UnitId tank = nth(sim, Side::Player, 0);
    sim.enqueue(Order{tank, orders::TakeControl{}});
    EXPECT_FALSE(fires_within(sim, tank, kWindow));
}

TEST(IdleGuns, WithFogOnItStillShootsWhatItsSideSeesAndItsOwnEyesAlwaysReachItsGun) {
    // A gun's reach is always inside its owner's radar (tank 12 in 40; sentries 16-18 in 20), so
    // an enemy in range is Seen by the shooter itself: the Sight::Seen gate cannot refuse one.
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    Sim sim = build({{UnitKind::Tank, Side::Player, at.x, at.y},
                     {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y}},
                    true);
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    ASSERT_EQ(sim.sighting(Side::Player, prey).sight, Sight::Seen);
    EXPECT_TRUE(fires_within(sim, tank, kWindow));
}

TEST(IdleGuns, TwoRunsOfOneSeedHashTheSameAndAReplayOfTheLogIsTheSameBattle) {
    const Pair at = find_pair(true, 6);
    ASSERT_GE(at.x, 0);
    const std::vector<Spawn> spawns{{UnitKind::Tank, Side::Player, at.x, at.y},
                                    {UnitKind::Scavenger, Side::Enemy, at.x + at.gap, at.y},
                                    {UnitKind::Scavenger, Side::Enemy, at.x + 3, at.y + 2}};
    Sim first = build(spawns);
    Sim second = build(spawns);
    const UnitId tank = nth(first, Side::Player, 0);
    for (int tick = 0; tick < 300; ++tick) {
        if (tick == 100) {
            first.enqueue(
                Order{tank, orders::MoveTo{Fixed::from_int(at.x - 5), Fixed::from_int(at.y)}});
        }
        first.step();
    }
    // The replay: the same scenario, the first run's command log applied at its ticks.
    for (int tick = 0; tick < 300; ++tick) {
        for (const Command& command : first.command_log()) {
            if (command.tick == static_cast<std::uint32_t>(tick)) {
                second.enqueue(command.order);
            }
        }
        second.step();
    }
    EXPECT_EQ(first.state_hash(), second.state_hash());
    Sim third = build(spawns);
    for (int tick = 0; tick < 300; ++tick) {
        if (tick == 100) {
            third.enqueue(
                Order{tank, orders::MoveTo{Fixed::from_int(at.x - 5), Fixed::from_int(at.y)}});
        }
        third.step();
    }
    EXPECT_EQ(first.state_hash(), third.state_hash());
}

} // namespace
} // namespace protekt::sim

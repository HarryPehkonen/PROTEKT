// G125: THE RETURN LEG -- leash, defend, retaliate and withdraw, and a posted unit comes back
// (protekt-plan/SCRIPT-LANGUAGE.md, "THE STANCE TABLE", ruled 2026-12-18). G124 built the table and
// the rows that need no walk home; this slice adds the walk home and the four rows that rest on it:
//
//     leash     = radar        / approach / leash         (the leash: 40 m unless the group says)
//     retaliate = damaged      / approach / radar_clear   (a hit latches it, for the battle)
//     defend    = ally_damaged / approach / radar_clear   (a friend on ITS OWN radar is hit)
//     withdraw  = damaged      / flee     / radar_clear   (at or below flee_on per cent)
//
// THE RETURN LEG is not an order: a unit's POST (`Unit::post`) is a remembered place, and the
// posture step drives the unit there with the MoveTo it posts for every errand (`PostureLeg::
// Return`). HIS ACCEPTANCE: a leash tank chases and comes back; a defend reserve goes to where its
// friend was shot FROM; a badly hurt withdraw unit leaves and returns when the ground is clear; a
// scavenger at a pool goes back to work after being shot at, unless he says otherwise.
//
// Every rig stands on LEVEL GROUND, on one row, and counts ticks and tiles -- never a clock.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRow = 128;

[[nodiscard]] Spawn at(UnitKind kind, Side side, int x, Posture posture = Posture::Stand,
                       int y = kRow) {
    Spawn spawn{kind, side, x, y};
    spawn.posture = posture;
    return spawn;
}

[[nodiscard]] Spawn hurt(Spawn spawn, std::uint16_t hp) {
    spawn.hp = hp;
    return spawn;
}

[[nodiscard]] Sim build(std::vector<Spawn> spawns, std::vector<Pool> pools = {}) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = std::move(spawns);
    scenario.pools = std::move(pools);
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

[[nodiscard]] bool alive(const Sim& sim, UnitId id) {
    const Unit* unit = sim.find(id);
    return unit != nullptr && unit->alive;
}

[[nodiscard]] bool hit_now(const Sim& sim, UnitId victim) {
    return std::any_of(sim.impacts().begin(), sim.impacts().end(),
                       [victim](const Impact& impact) { return impact.victim == victim; });
}

/// Whole tiles from the unit to a tile, the larger of the two axes.
[[nodiscard]] int tiles_from(const Unit& unit, int tx, int ty) {
    return std::max(std::abs(unit.x.floor_int() - tx), std::abs(unit.y.floor_int() - ty));
}

/// The distance from the unit to its post, in raw units, rounded down.
[[nodiscard]] std::int64_t raw_from_post(const Unit& unit) {
    const std::int64_t dx = static_cast<std::int64_t>(unit.x.raw) - unit.post_x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(unit.y.raw) - unit.post_y.raw;
    std::int64_t lo = 0;
    std::int64_t hi = std::int64_t{1} << 26;
    while (lo < hi) { // floor(sqrt), integers
        const std::int64_t mid = (lo + hi + 1) / 2;
        if (mid * mid <= dx * dx + dy * dy) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return lo;
}

// --- THE TABLE ----------------------------------------------------------------------------------

TEST(ReturnLeg, TheTableHoldsTheFourNewRowsAsTheRulingWritesThem) {
    ASSERT_GE(kPostures.size(), 7U); // G165 adds an eighth after these (test_unarmed_stance.cpp)
    const PostureRow& leash = posture_row(Posture::Leash);
    EXPECT_EQ(leash.name, "leash");
    EXPECT_EQ(leash.trigger, Trigger::Radar);
    EXPECT_EQ(leash.movement, Movement::Approach);
    EXPECT_EQ(leash.returns_on, ReturnsOn::Leash);
    const PostureRow& retaliate = posture_row(Posture::Retaliate);
    EXPECT_EQ(retaliate.name, "retaliate");
    EXPECT_EQ(retaliate.trigger, Trigger::Damaged);
    EXPECT_EQ(retaliate.movement, Movement::Approach);
    EXPECT_EQ(retaliate.returns_on, ReturnsOn::RadarClear);
    const PostureRow& defend = posture_row(Posture::Defend);
    EXPECT_EQ(defend.name, "defend");
    EXPECT_EQ(defend.trigger, Trigger::AllyDamaged);
    EXPECT_EQ(defend.movement, Movement::Approach);
    EXPECT_EQ(defend.returns_on, ReturnsOn::RadarClear);
    const PostureRow& withdraw = posture_row(Posture::Withdraw);
    EXPECT_EQ(withdraw.name, "withdraw");
    EXPECT_EQ(withdraw.trigger, Trigger::Damaged);
    EXPECT_EQ(withdraw.movement, Movement::Flee);
    EXPECT_EQ(withdraw.returns_on, ReturnsOn::RadarClear);
    // The numbers, as he wrote them: 40 METRES is 20 tiles; 25 is a whole per cent.
    EXPECT_EQ(kDefaultLeashMetres, 40);
    EXPECT_EQ(leash_raw_of(kDefaultLeashMetres), 20 * Fixed::kOne);
    EXPECT_EQ(kDefaultFleeOn, 25);
    EXPECT_EQ(Unit{}.leash_raw, 20 * Fixed::kOne);
    EXPECT_EQ(Unit{}.flee_on, 25);
}

TEST(ReturnLeg, FleeOnTwentyFiveIsAtOrBelowAQuarterInIntegers) {
    EXPECT_TRUE(hull_at_or_below(25, 100, 25));
    EXPECT_FALSE(hull_at_or_below(26, 100, 25));
    EXPECT_TRUE(hull_at_or_below(50, 200, 25)); // a scavenger's quarter
    EXPECT_FALSE(hull_at_or_below(51, 200, 25));
    EXPECT_TRUE(hull_at_or_below(99, 100, 100)) << "100 is the coward: a scratch is enough";
    EXPECT_TRUE(hull_at_or_below(100, 100, 100)) << "(not hit, it does not flee: no trigger)";
    EXPECT_FALSE(hull_at_or_below(2, 100, 1));
    EXPECT_TRUE(hull_at_or_below(1, 100, 1)) << "1 is a number, not NEVER: one per cent runs";
}

TEST(ReturnLeg, FleeOnZeroIsNeverWhateverTheHull) {
    // G148: 0 is NEVER, not "at nought per cent": no hull at all is low enough.
    for (const int hp : {100, 25, 1, 0}) {
        EXPECT_FALSE(hull_at_or_below(hp, 100, 0)) << hp;
    }
}

TEST(ReturnLeg, AUnitWithAReturningPostureIsPostedWhereItStartsAndHuntIsNot) {
    world::ScopedGround level(testing::level_ground());
    const Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Leash),
                           at(UnitKind::Tank, Side::Player, 64, Posture::Hunt),
                           at(UnitKind::Tank, Side::Player, 68, Posture::Stand)});
    const Unit& leash = *sim.find(nth(sim, Side::Player, 0));
    EXPECT_EQ(leash.post, PostKind::Place);
    EXPECT_EQ(leash.post_x.raw, leash.x.raw);
    EXPECT_EQ(leash.post_y.raw, leash.y.raw);
    EXPECT_EQ(sim.find(nth(sim, Side::Player, 1))->post, PostKind::None) << "hunt never returns";
    EXPECT_EQ(sim.find(nth(sim, Side::Player, 2))->post, PostKind::None) << "stand never leaves";
    EXPECT_FALSE(holds_return_state(*sim.find(nth(sim, Side::Player, 2))));
}

// --- THE RETURN LEG -----------------------------------------------------------------------------

TEST(ReturnLeg, SeekWalksBackAndTheLegEndsAtThePostTile) {
    world::ScopedGround level(testing::level_ground());
    // The scavenger is 30 tiles off: on the tank's radar (40), beyond its gun (12). The tank goes,
    // kills it 18 tiles out, and walks home: 18 tiles at 0.2 a tick is some 90 ticks of driving.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Scavenger, Side::Enemy, 90)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const int post_tx = sim.find(tank)->post_x.floor_int();
    const int post_ty = sim.find(tank)->post_y.floor_int();
    int killed_at = -1;
    int furthest = 0;
    for (int t = 0; t < 3000 && killed_at < 0; ++t) {
        sim.step();
        furthest = std::max(furthest, tiles_from(*sim.find(tank), post_tx, post_ty));
        if (!alive(sim, prey)) {
            killed_at = t;
        }
    }
    ASSERT_GE(killed_at, 0) << "the rig: the scavenger outlived it";
    ASSERT_GE(furthest, 10) << "the rig: it never left its post";
    int started_back = -1;
    int home_at = -1;
    for (int t = 0; t < 600 && home_at < 0; ++t) {
        sim.step();
        const Unit& unit = *sim.find(tank);
        if (started_back < 0 && unit.posture_leg == PostureLeg::Return) {
            started_back = t;
        }
        if (started_back >= 0 && unit.posture_leg == PostureLeg::Free) {
            home_at = t;
        }
    }
    ASSERT_GE(started_back, 0) << "the radar went clear and it never started back";
    EXPECT_LE(started_back, 2 * kThinkBeatTicks) << "it started back late";
    ASSERT_GE(home_at, 0) << "the return leg never ended";
    EXPECT_LE(home_at - started_back, 200) << "the return leg took too long for 18 tiles";
    const Unit& home = *sim.find(tank);
    EXPECT_LE(tiles_from(home, post_tx, post_ty), 1)
        << "the leg ended at (" << home.x.floor_int() << ',' << home.y.floor_int()
        << "), not at the post (" << post_tx << ',' << post_ty << ')';
    EXPECT_EQ(home.stance, Stance::Idle) << "resumed: it stands at its post as it did";
    const Fixed hx = home.x;
    for (int t = 0; t < 600; ++t) {
        sim.step();
    }
    EXPECT_EQ(sim.find(tank)->x.raw, hx.raw) << "it went on after it was home";
}

// --- LEASH --------------------------------------------------------------------------------------

TEST(Leash, ChasesAnIntruderButNeverPastFortyMetresAndComesBack) {
    world::ScopedGround level(testing::level_ground());
    // The intruder is 16 tiles out (inside the leash's 20, beyond the gun's 12) and drives away
    // east, slower than the tank: the chase would cross the line, and the LEASH ends it, not the
    // enemy -- the scavenger is still alive and still on the tank's radar when it turns back.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Leash),
                     at(UnitKind::Scavenger, Side::Enemy, 76)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    sim.enqueue(Order{prey, orders::MoveTo{Fixed::from_int(220), Fixed::from_int(kRow)}});
    const std::int64_t leash = sim.find(tank)->leash_raw;
    ASSERT_EQ(leash, 20 * Fixed::kOne);
    std::int64_t furthest = 0;
    int turned_at = -1;
    bool prey_alive_at_turn = false;
    bool prey_seen_at_turn = false;
    for (int t = 0; t < 1200 && turned_at < 0; ++t) {
        sim.step();
        const Unit& unit = *sim.find(tank);
        furthest = std::max(furthest, raw_from_post(unit));
        if (unit.posture_leg == PostureLeg::Return) {
            turned_at = t;
            prey_alive_at_turn = alive(sim, prey);
            prey_seen_at_turn = prey_alive_at_turn && on_own_radar(unit, *sim.find(prey), kSeed);
        }
    }
    ASSERT_GE(turned_at, 0) << "it never turned back";
    EXPECT_GT(furthest, 4 * Fixed::kOne) << "it never chased";
    EXPECT_TRUE(prey_alive_at_turn && prey_seen_at_turn)
        << "the chase ended for some reason other than the leash";
    for (int t = 0; t < 600; ++t) {
        sim.step();
        furthest = std::max(furthest, raw_from_post(*sim.find(tank)));
    }
    EXPECT_LE(furthest, leash) << "it crossed the leash: " << furthest << " raw from its post";
    const Unit& home = *sim.find(tank);
    EXPECT_EQ(home.posture_leg, PostureLeg::Free);
    EXPECT_LE(raw_from_post(home), Fixed::kOne) << "it did not come back to its post";
}

TEST(Leash, AGuardAtPostsItAndItComesBackToGuardThere) {
    world::ScopedGround level(testing::level_ground());
    // A [[script.holds]] entry is a GuardAt: it is the unit's post from then on. The scavenger is
    // 15 tiles from the hold (inside the leash, beyond the gun) and 55 from where the tank began.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Leash),
                     at(UnitKind::Scavenger, Side::Enemy, 115)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    sim.enqueue(Order{tank, orders::GuardAt{Fixed::from_int(100), Fixed::from_int(kRow)}});
    sim.step();
    EXPECT_EQ(sim.find(tank)->post, PostKind::Guard);
    EXPECT_EQ(sim.find(tank)->post_x.floor_int(), 100);
    EXPECT_NE(sim.find(tank)->posture_leg, PostureLeg::Ordered) << "a post is not the end of it";
    for (int t = 0; t < 3000 && alive(sim, prey); ++t) {
        sim.step();
    }
    ASSERT_FALSE(alive(sim, prey)) << "it never went after the intruder from its hold";
    for (int t = 0; t < 400; ++t) {
        sim.step();
    }
    const Unit& home = *sim.find(tank);
    EXPECT_EQ(home.posture_leg, PostureLeg::Free);
    EXPECT_EQ(home.stance, Stance::GuardAt) << "resumed: it guards its hold again";
    EXPECT_LE(tiles_from(home, 100, kRow), 1);
}

// --- RETALIATE ----------------------------------------------------------------------------------

TEST(Retaliate, IgnoresWhatItSeesUntilItIsHit) {
    world::ScopedGround level(testing::level_ground());
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Retaliate),
                     at(UnitKind::Scavenger, Side::Enemy, 90)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const Fixed x0 = sim.find(tank)->x;
    for (int t = 0; t < 600; ++t) {
        sim.step();
        ASSERT_EQ(sim.find(tank)->x.raw, x0.raw) << "a sighting moved it, tick " << t;
    }
    EXPECT_FALSE(sim.find(tank)->provoked);
}

TEST(Retaliate, AHitLatchesItForTheBattleAndThenItGoesAfterTheWholeFamily) {
    world::ScopedGround level(testing::level_ground());
    // A weak enemy tank 11 tiles off shoots it; the scavenger 30 tiles off it ignored until then.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Retaliate),
                     hurt(at(UnitKind::Tank, Side::Enemy, 71), 16),
                     at(UnitKind::Scavenger, Side::Enemy, 90)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId shooter = nth(sim, Side::Enemy, 0);
    const UnitId prey = nth(sim, Side::Enemy, 1);
    int hit_at = -1;
    for (int t = 0; t < 300 && hit_at < 0; ++t) {
        sim.step();
        if (hit_now(sim, tank)) {
            hit_at = t;
        }
    }
    ASSERT_GE(hit_at, 0) << "the rig: it was never hit";
    EXPECT_TRUE(sim.find(tank)->provoked);
    for (int t = 0; t < 3000 && alive(sim, prey); ++t) {
        sim.step();
        ASSERT_TRUE(sim.find(tank)->provoked) << "the latch let go, tick " << t;
    }
    EXPECT_FALSE(alive(sim, shooter));
    EXPECT_FALSE(alive(sim, prey)) << "provoked, it did not go after the rest of that side";
    for (int t = 0; t < 400; ++t) {
        sim.step();
    }
    EXPECT_TRUE(sim.find(tank)->provoked) << "the latch is for the battle";
    EXPECT_EQ(sim.find(tank)->posture_leg, PostureLeg::Free);
    EXPECT_LE(raw_from_post(*sim.find(tank)), Fixed::kOne) << "radar clear: back at its post";
}

// --- DEFEND -------------------------------------------------------------------------------------

TEST(Defend, GoesToTheTileTheFriendWasHitFromNotToTheFriend) {
    world::ScopedGround level(testing::level_ground());
    // The friend (a scavenger) is 35 tiles off, on the reserve's radar; the shooter is 10 beyond
    // it, 45 from the reserve: off its radar. The reserve must head for the SHOOTER's tile.
    Sim sim
        = build({at(UnitKind::Tank, Side::Player, 60, Posture::Defend),
                 at(UnitKind::Scavenger, Side::Player, 95), at(UnitKind::Tank, Side::Enemy, 105)});
    const UnitId reserve = nth(sim, Side::Player, 0);
    const UnitId friend_id = nth(sim, Side::Player, 1);
    const UnitId shooter = nth(sim, Side::Enemy, 0);
    ASSERT_FALSE(on_own_radar(*sim.find(reserve), *sim.find(shooter), kSeed));
    ASSERT_TRUE(on_own_radar(*sim.find(reserve), *sim.find(friend_id), kSeed));
    const Fixed x0 = sim.find(reserve)->x;
    const int shooter_tile = sim.find(shooter)->x.floor_int();
    const int friend_tile = sim.find(friend_id)->x.floor_int();
    int first_hit = -1;
    int goal_tile = -1;
    for (int t = 0; t < 600 && goal_tile < 0; ++t) {
        sim.step();
        if (first_hit < 0 && hit_now(sim, friend_id)) {
            first_hit = t;
        }
        const Unit& unit = *sim.find(reserve);
        if (first_hit < 0) {
            ASSERT_EQ(unit.x.raw, x0.raw) << "it moved before any friend was hit, tick " << t;
        }
        if (unit.stance == Stance::MoveTo) {
            goal_tile = unit.guard_x.floor_int();
        }
    }
    ASSERT_GE(first_hit, 0) << "the rig: the friend was never hit";
    ASSERT_GE(goal_tile, 0) << "the friend was hit on its radar and it never went";
    EXPECT_EQ(goal_tile, shooter_tile) << "it went to the friend (" << friend_tile
                                       << ") or somewhere else, not to where the shot came from";
}

TEST(Defend, IgnoresAFriendHitOutsideItsOwnRadar) {
    world::ScopedGround level(testing::level_ground());
    // The same, but the friend is 50 tiles off: beyond the reserve's own radar. Its side knows of
    // the hit; the reserve does not act on what its side knows.
    Sim sim
        = build({at(UnitKind::Tank, Side::Player, 60, Posture::Defend),
                 at(UnitKind::Scavenger, Side::Player, 110), at(UnitKind::Tank, Side::Enemy, 120)});
    const UnitId reserve = nth(sim, Side::Player, 0);
    const UnitId friend_id = nth(sim, Side::Player, 1);
    ASSERT_FALSE(on_own_radar(*sim.find(reserve), *sim.find(friend_id), kSeed));
    const Fixed x0 = sim.find(reserve)->x;
    bool friend_hit = false;
    for (int t = 0; t < 600; ++t) {
        sim.step();
        friend_hit = friend_hit || hit_now(sim, friend_id);
        ASSERT_EQ(sim.find(reserve)->x.raw, x0.raw) << "it answered a hit it cannot see, " << t;
    }
    EXPECT_TRUE(friend_hit) << "the rig: the friend was never hit";
    EXPECT_FALSE(sim.find(reserve)->alarm);
}

// --- WITHDRAW -----------------------------------------------------------------------------------
// MOVED, G155: the refuge in every rig below was a FACTORY, which no longer mends and is no longer
// run to; it is a SERVICE BAY on the same tiles.

/// A withdraw tank with `hp` hit points at x 60, an enemy tank 10 tiles east, a friendly bay 40
/// tiles west. Returns whether the first hit left it flagged to flee, and its hp after that hit.
[[nodiscard]] std::pair<bool, int> first_hit_flees(std::uint16_t hp, std::uint8_t flee_on = 25) {
    world::ScopedGround level(testing::level_ground());
    Spawn hurt_tank = hurt(at(UnitKind::Tank, Side::Player, 60, Posture::Withdraw), hp);
    hurt_tank.flee_on = flee_on;
    Sim sim = build({hurt_tank, at(UnitKind::ServiceBay, Side::Player, 20),
                     at(UnitKind::Tank, Side::Enemy, 70)});
    const UnitId tank = nth(sim, Side::Player, 0);
    for (int t = 0; t < 300; ++t) {
        sim.step();
        if (hit_now(sim, tank)) {
            return {sim.find(tank)->flee, sim.find(tank)->hp};
        }
    }
    return {false, -1};
}

TEST(Withdraw, FleeOnTwentyFiveFleesAtTwentyFivePerCentAndNotAtTwentySix) {
    // A tank is 100 hit points and a tank's bolt 8: 33 is left 25 after the first hit, 34 is 26.
    const auto [at_25, hp_25] = first_hit_flees(33);
    const auto [at_26, hp_26] = first_hit_flees(34);
    ASSERT_EQ(hp_25, 25) << "the rig";
    ASSERT_EQ(hp_26, 26) << "the rig";
    EXPECT_TRUE(at_25) << "25 per cent is at flee_on = 25: it must flee";
    EXPECT_FALSE(at_26) << "26 per cent is above flee_on = 25: it must not";
}

TEST(Withdraw, OneStillFleesAtOnePerCentAndAHundredAtTheFirstScratch) {
    // G148: NEVER is 0 and only 0. A bolt takes 8 of a tank's 100: 9 is left 1, 10 is left 2.
    EXPECT_EQ(first_hit_flees(9, 1), (std::pair<bool, int>{true, 1}));
    EXPECT_EQ(first_hit_flees(10, 1), (std::pair<bool, int>{false, 2}));
    EXPECT_EQ(first_hit_flees(100, 100), (std::pair<bool, int>{true, 92}));
}

/// G148: a withdraw tank of 33 hit points, `flee_on` as given, a service bay to run to 40 tiles
/// west and an enemy tank 10 tiles east. What it did until it died (or 600 ticks).
struct Stand {
    bool ran{false};        ///< it left its place, or was ever flagged or on its way
    int least_hp{1000};     ///< the lowest hull it was seen alive with
    int dealt_when_hurt{0}; ///< what the enemy lost while it was at or below a quarter
};

[[nodiscard]] Stand stand_or_run(std::uint8_t flee_on) {
    world::ScopedGround level(testing::level_ground());
    Spawn mine = hurt(at(UnitKind::Tank, Side::Player, 60, Posture::Withdraw), 33);
    mine.flee_on = flee_on;
    Sim sim = build(
        {mine, at(UnitKind::ServiceBay, Side::Player, 20), at(UnitKind::Tank, Side::Enemy, 70)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId foe = nth(sim, Side::Enemy, 0);
    const Fixed x0 = sim.find(tank)->x;
    Stand out;
    int foe_hp = sim.find(foe)->hp;
    for (int t = 0; t < 600 && alive(sim, tank) && alive(sim, foe); ++t) {
        const bool low = sim.find(tank)->hp <= 25;
        sim.step();
        if (low) {
            out.dealt_when_hurt += foe_hp - sim.find(foe)->hp;
        }
        foe_hp = sim.find(foe)->hp;
        if (!alive(sim, tank)) {
            break;
        }
        const Unit& unit = *sim.find(tank);
        out.least_hp = std::min(out.least_hp, static_cast<int>(unit.hp));
        out.ran
            = out.ran || unit.flee || unit.posture_leg != PostureLeg::Free || unit.x.raw != x0.raw;
    }
    return out;
}

TEST(Withdraw, FleeOnNeverStandsAndFightsDownToASliver) {
    ASSERT_TRUE(stand_or_run(25).ran) << "the rig: with the default it runs";
    const Stand never = stand_or_run(0);
    EXPECT_EQ(never.least_hp, 1) << "the rig: it was never shot down to a sliver";
    EXPECT_FALSE(never.ran) << "told NEVER to flee, it ran";
    EXPECT_GT(never.dealt_when_hurt, 0) << "it stood, but it did not fight";
}

TEST(Withdraw, FleeOnNeverStillObeysAnOrderToLeave) {
    world::ScopedGround level(testing::level_ground());
    Spawn mine = hurt(at(UnitKind::Tank, Side::Player, 60, Posture::Withdraw), 33);
    mine.flee_on = 0;
    Sim sim = build({mine});
    const UnitId tank = nth(sim, Side::Player, 0);
    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(40), Fixed::from_int(kRow)}});
    for (int t = 0; t < 400; ++t) {
        sim.step();
    }
    EXPECT_LE(tiles_from(*sim.find(tank), 40, kRow), 1) << "NEVER is about fleeing, not orders";
}

TEST(Withdraw, NeverSaidToAUnitAlreadyRunningTurnsItRoundToItsPost) {
    world::ScopedGround level(testing::level_ground());
    Sim sim
        = build({hurt(at(UnitKind::Tank, Side::Player, 60, Posture::Withdraw), 33),
                 at(UnitKind::ServiceBay, Side::Player, 20), at(UnitKind::Tank, Side::Enemy, 70)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const auto leg = [&] { return sim.find(tank)->posture_leg; };
    for (int t = 0; t < 300 && leg() != PostureLeg::Flee; ++t) {
        sim.step();
    }
    ASSERT_EQ(leg(), PostureLeg::Flee) << "the rig: it never ran";
    sim.enqueue(Order{tank, orders::SetFleeOn{0}});
    for (int t = 0; t < 2 * kThinkBeatTicks; ++t) {
        sim.step();
    }
    ASSERT_TRUE(alive(sim, tank)) << "the rig";
    EXPECT_NE(leg(), PostureLeg::Flee) << "told NEVER, it went on running";
}

TEST(Withdraw, ABadlyHurtUnitLeavesAndReturnsWhenTheGroundIsClear) {
    world::ScopedGround level(testing::level_ground());
    // Hit at its post, it runs for the bay 40 tiles west -- 50 from the shooter, beyond its own
    // radar -- and once there and clear, walks back to its post. The shooter is told to leave as
    // soon as it runs, so the post is quiet when it comes home.
    Sim sim
        = build({hurt(at(UnitKind::Tank, Side::Player, 60, Posture::Withdraw), 33),
                 at(UnitKind::ServiceBay, Side::Player, 20), at(UnitKind::Tank, Side::Enemy, 70)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId shooter = nth(sim, Side::Enemy, 0);
    const int post_tx = sim.find(tank)->post_x.floor_int();
    int fled_at = -1;
    int westmost = post_tx;
    int returned_at = -1;
    for (int t = 0; t < 3000 && returned_at < 0; ++t) {
        sim.step();
        const Unit& unit = *sim.find(tank);
        ASSERT_TRUE(unit.alive) << "it died, tick " << t;
        if (fled_at < 0 && unit.posture_leg == PostureLeg::Flee) {
            fled_at = t;
            sim.enqueue(
                Order{shooter, orders::MoveTo{Fixed::from_int(200), Fixed::from_int(kRow)}});
        }
        westmost = std::min(westmost, unit.x.floor_int());
        if (fled_at >= 0 && unit.posture_leg == PostureLeg::Free) {
            returned_at = t;
        }
    }
    ASSERT_GE(fled_at, 0) << "hurt to 25 per cent, it never ran";
    // The bay's platform is 8 tiles wide about x 24, and is driven onto.
    EXPECT_LE(westmost, 30) << "it did not reach the bay";
    ASSERT_GE(returned_at, 0) << "it never came back";
    EXPECT_LE(tiles_from(*sim.find(tank), post_tx, kRow), 1) << "it came back, but not to its post";
}

TEST(Withdraw, WithNoRefugeItStandsAndFightsAndTheLogSaysSo) {
    world::ScopedGround level(testing::level_ground());
    // Hit at its post, and its side has no service bay and no truck: nowhere to run.
    Sim sim = build({hurt(at(UnitKind::Tank, Side::Player, 60, Posture::Withdraw), 33),
                     at(UnitKind::Tank, Side::Enemy, 70)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const Fixed x0 = sim.find(tank)->x;
    bool cornered_event = false;
    for (int t = 0; t < 120; ++t) {
        const UnitSnapshot before = sim.units();
        sim.step();
        for (const BattleEvent& event : events_between(before, sim, sim.tick())) {
            cornered_event
                = cornered_event || (event.kind == EventKind::Cornered && event.actor == tank);
        }
        ASSERT_EQ(sim.find(tank)->x.raw, x0.raw) << "it ran with nowhere to go, tick " << t;
    }
    EXPECT_EQ(sim.find(tank)->posture_leg, PostureLeg::Cornered);
    EXPECT_TRUE(cornered_event) << "it stood silent: the log must say it has nowhere to go";
    BattleLog log;
    log.events.push_back(BattleEvent{7, EventKind::Cornered, tank, tank, 25});
    log.ticks = 7;
    EXPECT_NE(log.to_text(0).find("tick 7 cornered unit " + std::to_string(tank.value)),
              std::string::npos)
        << log.to_text(0);
}

// --- THE SCAVENGER AT A POOL --------------------------------------------------------------------

/// A scavenger with `hp` sent to a pool at x 84, past an enemy tank standing near it; a friendly
/// service bay 40 tiles west. The enemy tank is sent away once the scavenger runs (if it does).
struct PoolRun {
    bool fled{false};
    bool deployed{false}; ///< it ended the run deployed on its pool
    int westmost{1000};
};

[[nodiscard]] PoolRun pool_run(bool written_stand) {
    world::ScopedGround level(testing::level_ground());
    Spawn scav = hurt(at(UnitKind::Scavenger, Side::Player, 60), 66);
    scav.posture_written = written_stand; // `stance = "stand"` in its group: bait
    Sim sim = build({scav, at(UnitKind::ServiceBay, Side::Player, 20),
                     at(UnitKind::Tank, Side::Enemy, 78, Posture::Stand, kRow + 6)},
                    {Pool{84, kRow}});
    const UnitId id = nth(sim, Side::Player, 0);
    const UnitId shooter = nth(sim, Side::Enemy, 0);
    sim.enqueue(Order{id, orders::Deploy{84, kRow}});
    PoolRun run;
    bool sent_away = false;
    for (int t = 0; t < 4000; ++t) {
        sim.step();
        const Unit* unit = sim.find(id);
        if (unit == nullptr || !unit->alive) {
            break;
        }
        if (unit->posture_leg == PostureLeg::Flee) {
            run.fled = true;
            if (!sent_away) {
                sent_away = true;
                sim.enqueue(
                    Order{shooter, orders::MoveTo{Fixed::from_int(220), Fixed::from_int(kRow)}});
            }
        }
        run.westmost = std::min(run.westmost, unit->x.floor_int());
        if (unit->kind == UnitKind::DeployedScavenger) {
            run.deployed = unit->x.floor_int() == 84 && unit->y.floor_int() == kRow;
            break;
        }
    }
    return run;
}

TEST(PostedScavenger, ShotOnItsWayToAPoolItRunsAndThenGoesBackToWork) {
    const PoolRun run = pool_run(false);
    EXPECT_TRUE(run.fled) << "hurt to a quarter with no stance of its own, it did not run";
    EXPECT_LE(run.westmost, 30) << "it ran, but not to its bay";
    EXPECT_TRUE(run.deployed) << "being shot at cost it its job";
}

TEST(PostedScavenger, AStanceWrittenForItsGroupOverridesTheDefault) {
    const PoolRun run = pool_run(true);
    EXPECT_FALSE(run.fled) << "its group said stand (bait), and it ran anyway";
    EXPECT_GE(run.westmost, 59) << "its group said stand, and it turned back";
}

TEST(PostedScavenger, ASidesStanceDoesNotTakeItOffItsPool) {
    // The default outranks the SIDE's stance (only its group's may override it): a side set to
    // `hunt` leaves the scavenger posted, and it still runs and comes back.
    world::ScopedGround level(testing::level_ground());
    Spawn scav = hurt(at(UnitKind::Scavenger, Side::Player, 60, Posture::Hunt), 66);
    Sim sim = build({scav, at(UnitKind::ServiceBay, Side::Player, 20),
                     at(UnitKind::Tank, Side::Enemy, 78, Posture::Stand, kRow + 6)},
                    {Pool{84, kRow}});
    const UnitId id = nth(sim, Side::Player, 0);
    sim.enqueue(Order{id, orders::Deploy{84, kRow}});
    bool fled = false;
    for (int t = 0; t < 600 && !fled; ++t) {
        sim.step();
        fled = alive(sim, id) && sim.find(id)->posture_leg == PostureLeg::Flee;
    }
    EXPECT_TRUE(fled);
}

// --- THE FILE -----------------------------------------------------------------------------------

using app::load_scenario_data;
using app::ScenarioParse;

[[nodiscard]] std::string alien_group(const std::string& extra) {
    return std::string(R"([[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2
)") + extra;
}

TEST(ReturnLegFile, LeashAndFleeOnAreReadPerGroupAndDefaultTo40And25) {
    const ScenarioParse plain = load_scenario_data(alien_group("stance = \"leash\"\n"));
    ASSERT_TRUE(plain.ok) << plain.error;
    const ScenarioParse set
        = load_scenario_data(alien_group("stance = \"withdraw\"\nleash = 30\nflee_on = 100\n"));
    ASSERT_TRUE(set.ok) << set.error;
    const auto alien = [](const ScenarioParse& parse) {
        for (const Spawn& spawn : skirmish(kSeed, parse.data).spawns) {
            if (spawn.side == Side::Enemy) {
                return spawn;
            }
        }
        return Spawn{};
    };
    EXPECT_EQ(alien(plain).leash_raw, leash_raw_of(40));
    EXPECT_FALSE(alien(plain).flee_on.has_value()) << "left to the kind (G165)";
    EXPECT_EQ(default_flee_on(alien(plain).kind), 25);
    EXPECT_TRUE(alien(plain).posture_written) << "the group wrote it";
    EXPECT_EQ(alien(set).leash_raw, leash_raw_of(30));
    EXPECT_EQ(alien(set).leash_raw, 15 * Fixed::kOne) << "30 metres is 15 tiles";
    EXPECT_EQ(alien(set).flee_on, 100);
    EXPECT_EQ(alien(set).posture, Posture::Withdraw);
    // A side's stance is not the group's own.
    const ScenarioParse side
        = load_scenario_data("[alien]\nstance = \"leash\"\n\n" + alien_group(""));
    ASSERT_TRUE(side.ok) << side.error;
    EXPECT_EQ(alien(side).posture, Posture::Leash);
    EXPECT_FALSE(alien(side).posture_written);
}

TEST(ReturnLegFile, FleeOnZeroIsReadAndMeansNever) {
    // Both sides' groups take it, and it reaches the unit as the same integer.
    std::string both = alien_group("stance = \"withdraw\"\nflee_on = 0\n");
    both.replace(both.find("dy = 2\n"), 7, "dy = 2\nstance = \"withdraw\"\nflee_on = 0\n");
    const ScenarioParse parse = load_scenario_data(both);
    ASSERT_TRUE(parse.ok) << parse.error;
    int seen = 0;
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    for (const Unit& unit : sim.units()) {
        if (unit.posture == Posture::Withdraw) {
            EXPECT_EQ(unit.flee_on, 0);
            ++seen;
        }
    }
    EXPECT_EQ(seen, 2) << "one tank a side";
}

TEST(ReturnLegFile, TheTemplateSaysZeroIsNever) {
    const std::string text = app::scenario_template();
    EXPECT_NE(text.find("0 is NEVER"), std::string::npos);
}

TEST(ReturnLegFile, FleeOnRefusesAFractionNamingTheInteger) {
    const ScenarioParse parse = load_scenario_data(alien_group("flee_on = 0.25\n"));
    ASSERT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("flee_on = 25"), std::string::npos) << parse.error;
    EXPECT_NE(parse.error.find("per cent"), std::string::npos) << parse.error;
    for (const std::string bad : {"101", "-1", "-5", "\"25\"", "25.0", "0.0"}) {
        const ScenarioParse refused = load_scenario_data(alien_group("flee_on = " + bad + "\n"));
        EXPECT_FALSE(refused.ok) << bad;
        EXPECT_NE(refused.error.find("0..100"), std::string::npos) << bad << ": " << refused.error;
    }
    EXPECT_NE(load_scenario_data(alien_group("flee_on = 0.0\n")).error.find("flee_on = 0 "),
              std::string::npos)
        << "nought as a fraction names the integer it meant, as 0.25 does";
    EXPECT_TRUE(load_scenario_data(alien_group("flee_on = 0\n")).ok);
    EXPECT_TRUE(load_scenario_data(alien_group("flee_on = 1\n")).ok);
    EXPECT_TRUE(load_scenario_data(alien_group("flee_on = 100\n")).ok);
}

TEST(ReturnLegFile, LeashIsWholeMetresInItsRange) {
    for (const std::string bad : {"1", "513", "20.5", "\"40\""}) {
        const ScenarioParse refused = load_scenario_data(alien_group("leash = " + bad + "\n"));
        EXPECT_FALSE(refused.ok) << bad;
        EXPECT_NE(refused.error.find("metres"), std::string::npos) << bad << ": " << refused.error;
    }
    EXPECT_TRUE(load_scenario_data(alien_group("leash = 2\n")).ok);
    EXPECT_TRUE(load_scenario_data(alien_group("leash = 512\n")).ok);
}

TEST(ReturnLegFile, EveryRowIsAStanceTheFileMayName) {
    for (const PostureRow& row : kPostures) {
        const ScenarioParse parse
            = load_scenario_data(alien_group("stance = \"" + std::string(row.name) + "\"\n"));
        EXPECT_TRUE(parse.ok) << row.name << ": " << parse.error;
    }
    EXPECT_EQ(app::stance_names(),
              "stand, hunt, seek, leash, retaliate, defend, withdraw and bolt");
    const std::string text = app::scenario_template();
    EXPECT_NE(text.find("leash = "), std::string::npos);
    EXPECT_NE(text.find("flee_on = "), std::string::npos);
    EXPECT_TRUE(load_scenario_data(text).ok) << load_scenario_data(text).error;
}

// --- HIS ACCEPTANCE, through the file and the scripted commander -------------------------------

TEST(ReturnLegAcceptance, ALeashTankHeldAtTheNorthGateIsPostedThereNotOrderedOffItsStance) {
    // `[[script.holds]]` sends its tank a GuardAt to the gate: that is the tank's POST, and its
    // `leash` stance goes on from there (G124 made every such order end the stance for good).
    const std::string text = R"([[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2
stance = "leash"
leash = 30

[[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[script]

[script.points]
north_gate = [128, 60]

[[script.holds]]
at    = "north_gate"
units = ["tank"]
)";
    const ScenarioParse parse = load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    ScenarioData data = parse.data;
    ASSERT_TRUE(choose_script(data, false).empty());
    Sim sim = Sim::create(skirmish(kSeed, data));
    ai::ScriptedCommander enemy;
    enemy.set_script(data.script, observe(sim, Side::Enemy));
    const UnitId tank = nth(sim, Side::Enemy, 0);
    ASSERT_EQ(sim.find(tank)->posture, Posture::Leash);
    for (int t = 0; t < 120; ++t) {
        std::vector<Order> orders;
        enemy.think(observe(sim, Side::Enemy), orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
    }
    const Unit& held = *sim.find(tank);
    EXPECT_EQ(held.post, PostKind::Guard) << "the hold did not post it";
    EXPECT_EQ(held.post_x.floor_int(), 128);
    EXPECT_EQ(held.post_y.floor_int(), 60);
    EXPECT_NE(held.posture_leg, PostureLeg::Ordered) << "the hold ended its stance";
    EXPECT_EQ(held.leash_raw, leash_raw_of(30)) << "the group's leash";
}

} // namespace
} // namespace protekt::sim

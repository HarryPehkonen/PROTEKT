#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

#include "level_ground.hpp"
#include "protekt/world/ground.hpp"

#include <gtest/gtest.h>

#include "protekt/ai/utility.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/outcome.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

namespace {

using protekt::sim::Fixed;
using protekt::sim::Order;
using protekt::sim::Scenario;
using protekt::sim::Scrap;
using protekt::sim::Side;
using protekt::sim::Sim;
using protekt::sim::Spawn;
using protekt::sim::Stance;
using protekt::sim::Unit;
using protekt::sim::UnitId;
using protekt::sim::UnitKind;
using protekt::sim::WarOutcome;

constexpr std::uint64_t kSeed = 20261023;
/// A skirmish that ENDS with wreckage on the ground and nothing left to fight: the player's three
/// tanks against one of the enemy's, on the open ground east of the factory. The scavenger (unit 2,
/// tile (58, 40)) walks to the wreck and hauls it home to the factory at (52, 45).
Scenario fetch_battle() {
    Scenario s;
    s.seed = kSeed;
    // ROUND 19, L2: a factory is 8 x 8 and its spawn tile is its north-west corner. The factory
    // that stood at (52, 45) as a point does not fit there (the ground is not open), and the placer
    // moved it to (54, 46); it is spawned there now, so what the sim made of it is what the file
    // says.
    s.spawns = {Spawn{UnitKind::Factory, Side::Player, 54, 46},
                Spawn{UnitKind::Scavenger, Side::Player, 58, 40},
                Spawn{UnitKind::Tank, Side::Player, 57, 41},
                Spawn{UnitKind::Tank, Side::Player, 58, 41},
                Spawn{UnitKind::Tank, Side::Player, 59, 41},
                Spawn{UnitKind::Tank, Side::Enemy, 57, 43}};
    return s;
}

/// The same fight, with the hauler parked well back: eight tiles of open ground between it and the
/// wreckage, so that reaching a piece is work it visibly does rather than a step it is already
/// inside of.
Scenario walk_battle() {
    Scenario s = fetch_battle();
    s.spawns.at(1).tile_x = 49;
    s.spawns.at(1).tile_y = 44;
    return s;
}

/// A battle the player can LOSE a gun in and still win: a turret forward at (58, 45) against three
/// enemy tanks, its two tanks back at (50, 45)/(51, 45), and the hauler held out of the fight at
/// (48, 47) until it is over. The enemy's wrecks land near the front, the hauler banks them, and a
/// side that has lost a gun and can afford a tank gets one built.
// The player's tanks stand off each other's lines of fire and the factory's: a bolt hits a friendly
// in its way (friendly fire), so the old file along row 45 shot itself and the factory.
Scenario build_battle() {
    Scenario s;
    s.seed = kSeed;
    // ROUND 19, L2: the factory is 8 x 8 now, so it stands at (44, 38) (it was a point at (52, 45))
    // with the guns and the hauler clear of its 44..51 x 38..45.
    s.spawns = {Spawn{UnitKind::Factory, Side::Player, 44, 38},
                Spawn{UnitKind::Scavenger, Side::Player, 48, 47},
                Spawn{UnitKind::Turret, Side::Player, 58, 45},
                Spawn{UnitKind::Tank, Side::Player, 50, 46},
                Spawn{UnitKind::Tank, Side::Player, 51, 47},
                Spawn{UnitKind::Tank, Side::Player, 52, 49},
                Spawn{UnitKind::Tank, Side::Enemy, 60, 45},
                Spawn{UnitKind::Tank, Side::Enemy, 60, 46},
                Spawn{UnitKind::Tank, Side::Enemy, 61, 46}};
    return s;
}

/// How many living ARMED units a side has: the count the build rule looks at.
int armed_alive(const Sim& sim, Side side) {
    int n = 0;
    for (const Unit& unit : sim.units()) {
        if (unit.alive && unit.side == side && protekt::sim::spec_of(unit.kind).range().raw > 0) {
            ++n;
        }
    }
    return n;
}

/// Holds the hauler out of the fight for `ticks`, then lets it go: the rig has to lose a gun and
/// win the fight before anything is collected, and a fetch that starts mid-battle is a coin toss.
void hold_the_hauler(Sim& sim, int ticks) {
    sim.enqueue(Order{sim.units().at(1).id,
                      protekt::sim::orders::GuardAt{Fixed::from_int(48), Fixed::from_int(47)}});
    for (int i = 0; i < ticks; ++i) {
        sim.step();
    }
    sim.enqueue(Order{sim.units().at(1).id, protekt::sim::orders::Stop{}});
}

std::size_t living_sides(const Sim& sim, Side side) {
    std::size_t n = 0;
    for (const Unit& unit : sim.units()) {
        if (unit.alive && unit.side == side) {
            ++n;
        }
    }
    return n;
}

/// Steps until `done()` or the tick limit, and reports whether it became true.
template <typename Predicate> bool step_until(Sim& sim, int limit, Predicate done) {
    for (int i = 0; i < limit; ++i) {
        sim.step();
        if (done(sim)) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(Scavenger, TheGroundIsWorkUntilThereIsWreckageOnIt) {
    // ON LEVEL GROUND (G7): the rig's ground is a hillside, where a unit nobody drives now ROLLS
    // (friction holds only to 25.6 a tile). The idle hauler rolled 179 raw in 3 ticks there
    // (measured): this is about the sim not DRIVING it, not the hill.
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    // Before anything dies there is nothing to fetch: the hauler stands exactly where it was put,
    // and the sim is not driving it (Idle, not Fetch).
    Sim sim = Sim::create(fetch_battle());
    const Unit& before = sim.units().at(1);
    const auto x0 = before.x.raw;
    const auto y0 = before.y.raw;
    ASSERT_TRUE(sim.scraps().empty());
    ASSERT_EQ(before.stance, Stance::Idle);
    sim.step();
    sim.step();
    sim.step();
    const Unit& after = sim.units().at(1);
    EXPECT_EQ(after.x.raw, x0);
    EXPECT_EQ(after.y.raw, y0);
    EXPECT_EQ(after.stance, Stance::Idle) << "no wreckage: there is nothing to be sent to";
}

TEST(Scavenger, AWreckIsBankedPieceByPieceOnTrips) {
    // The whole loop, end to end: one wreck's four pieces, each driven to and taken, until the
    // ground is bare and the ledger reads four.
    Sim sim = Sim::create(fetch_battle());
    ASSERT_TRUE(step_until(sim, 600, [](const Sim& s) { return !s.scraps().empty(); }))
        << "the wreck never appeared";
    ASSERT_TRUE(step_until(sim, 4000, [](const Sim& s) {
        return s.ore(Side::Player) >= protekt::sim::kScrapPerWreck;
    })) << "the scavenger never banked the wreck";
    EXPECT_EQ(sim.ore(Side::Player), protekt::sim::kScrapPerWreck) << "one wreck, a unit a piece";
    EXPECT_TRUE(sim.scraps().empty()) << "everything on the ground was taken";
    EXPECT_EQ(sim.units().at(1).stance, Stance::Idle);
    EXPECT_EQ(living_sides(sim, Side::Player), 5U) << "the factory, the scavenger and three tanks";
}

TEST(Scavenger, AnOrderOutranksScavengingEvenOverScrap) {
    // Told to go somewhere, it goes there and takes NOTHING on the way: only an idle scavenger
    // collects. G145: the order ends when it arrives. G168: he PUT it there, so it stays, with the
    // litter beside it, until he says `Stop` ("3 Scavenge").
    Sim sim = Sim::create(fetch_battle());
    ASSERT_TRUE(step_until(sim, 600, [](const Sim& s) { return !s.scraps().empty(); }));
    const std::size_t pieces = sim.scraps().size();
    const Scrap target = sim.scraps().at(0);
    sim.enqueue(Order{sim.units().at(1).id, protekt::sim::orders::MoveTo{target.x, target.y}});
    sim.step();
    int driving = 0;
    for (; driving < 600 && sim.units().at(1).stance == Stance::MoveTo; ++driving) {
        ASSERT_EQ(sim.ore(Side::Player), 0) << "tick " << driving;
        ASSERT_EQ(sim.scraps().size(), pieces) << "it took litter on its way, tick " << driving;
        sim.step();
    }
    EXPECT_GT(driving, 0) << "it was there already: the setup is wrong";
    EXPECT_LT(driving, 600) << "it never arrived";
    // G168: it was put there, so it stays and takes nothing until `Stop` sets it working.
    for (int tick = 0; tick < 600; ++tick) {
        sim.step();
    }
    EXPECT_EQ(sim.scraps().size(), pieces) << "placed: it leaves what lies there";
    sim.enqueue(Order{sim.units().at(1).id, protekt::sim::orders::Stop{}});
    EXPECT_TRUE(step_until(sim, 600, [](const Sim& s) { return s.scraps().empty(); }))
        << "told to scavenge again: it collects what lies there";
}

TEST(Scavenger, TwoRunsOfTheSameBattleBankTheSameOre) {
    Sim a = Sim::create(fetch_battle());
    Sim b = Sim::create(fetch_battle());
    for (int i = 0; i < 3000; ++i) {
        a.step();
        b.step();
    }
    EXPECT_EQ(a.ore(Side::Player), b.ore(Side::Player));
    EXPECT_EQ(a.ore(Side::Enemy), b.ore(Side::Enemy));
    EXPECT_EQ(a.scraps().size(), b.scraps().size());
    EXPECT_EQ(a.state_hash(), b.state_hash());
    EXPECT_GT(a.ore(Side::Player), 0) << "and there was something to be deterministic about";
}

TEST(Scrap, WreckageNeverRestsOnGroundAVehicleCannotStandOn) {
    // The scatter is a pure hash, so it can drop a piece in a crater -- a tile no vehicle may
    // enter. A piece there can never be reached and the hauler would drive at the crater rim
    // forever; the battle's litter therefore SETTLES on ground a hauler can stand on. The anchor
    // below is a real case: the raw scatter for this very wreck puts a piece on tile (55, 41),
    // which is impassable.
    Sim sim = Sim::create(fetch_battle());
    ASSERT_TRUE(step_until(sim, 600, [](const Sim& s) { return !s.scraps().empty(); }));
    // The enemy's hull, exactly where it fell.
    const Unit* dead = nullptr;
    for (const Unit& unit : sim.units()) {
        if (!unit.alive && unit.side == Side::Enemy) {
            dead = &unit;
        }
    }
    ASSERT_NE(dead, nullptr) << "the enemy tank died, so there is a wreck";
    std::vector<Scrap> raw;
    protekt::sim::scatter(raw, kSeed, dead->id, dead->x, dead->y);
    ASSERT_EQ(raw.size(), static_cast<std::size_t>(protekt::sim::kScrapPerWreck));
    int off_ground = 0;
    for (const Scrap& piece : raw) {
        const int tx = piece.x.raw >> 16;
        const int ty = piece.y.raw >> 16;
        if (!protekt::sim::tile_passable(kSeed, tx, ty)) {
            ++off_ground;
        }
    }
    ASSERT_GT(off_ground, 0) << "the anchor is stale: the raw scatter no longer lands off-ground, "
                                "so this test would pass with the settling removed";
    // The battle's own litter, though, is never on a tile no vehicle may enter.
    for (const Scrap& piece : sim.scraps()) {
        const int tx = piece.x.raw >> 16;
        const int ty = piece.y.raw >> 16;
        EXPECT_TRUE(protekt::sim::tile_passable(kSeed, tx, ty))
            << "a piece settled on impassable ground at (" << tx << ", " << ty << ")";
    }
}

TEST(Build, NothingIsBuiltUntilItIsOrdered) {
    // ON LEVEL GROUND (G7): the rig's ground is a hillside, where a unit nobody drives now ROLLS
    // (friction holds only to 25.6 a tile). There the held hauler rolled off its post (48, 47) into
    // the fight and died at (52, 51) with every player gun, so no load ever came home (measured):
    // the rig is about production, not the hill.
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    // Pins the REMOVAL of the sim's automatic production beat. The player loses a gun, wins the
    // fight and hauls the wrecks home, so the bank fills past the removed beat's price while the
    // side sits short of its starting guns -- exactly the state the old beat replaced a tank in.
    // Many production beats go by and NOTHING is built; units come from a queued Build order alone
    // (the queue's own tests pin that). The bank is not asserted frozen (the haulers keep
    // delivering), only the units produced.
    Sim sim = Sim::create(build_battle());
    const std::size_t spawned = sim.units().size();
    const int armed_at_start = armed_alive(sim, Side::Player);
    hold_the_hauler(sim, 900);
    ASSERT_LT(armed_alive(sim, Side::Player), armed_at_start) << "the rig lost a gun to the enemy";

    int richest = sim.ore(Side::Player);
    for (int t = 0; t < 6000; ++t) {
        sim.step();
        richest = std::max(richest, static_cast<int>(sim.ore(Side::Player)));
        ASSERT_EQ(sim.units().size(), spawned)
            << "a unit appeared at tick " << sim.tick() << " with no Build order queued";
    }
    // The removed beat's price was 4 loads; the bank passed it, so the beat would have fired.
    constexpr int kRemovedBeatPrice = 4;
    EXPECT_GE(richest, kRemovedBeatPrice) << "the bank never held what the beat charged";
    EXPECT_LT(armed_alive(sim, Side::Player), armed_at_start) << "the lost gun is never replaced";
}

TEST(Ledger, RepairHappensAndTheLedgerPaysForNothing) {
    // The ruling: repairs and replenishment are always available, whatever the scrap says, and ore
    // is only ever spent on new items. This rig is a fight the player wins while being shot: a hull
    // takes a hit, mends 1 hp on the repair beat, takes the next. Every mend happens while the
    // ledger is still empty, and the ledger never goes down.
    // Round 19, L2: the factory mends what is within six tiles of its CENTRE, which is (58, 50) now
    // that it is 8 x 8, so the three tanks stand at y = 45 (they stood at 41, within six of the
    // point).
    Scenario battle = fetch_battle();
    for (std::size_t i = 2; i <= 4; ++i) {
        battle.spawns.at(i).tile_y = 45;
    }
    // MOVED, G155: the factory no longer mends, so a SERVICE BAY stands on its tiles.
    battle.spawns.at(0).kind = UnitKind::ServiceBay;
    Sim sim = Sim::create(battle);
    std::vector<std::uint16_t> last_hp(sim.units().size(), 0);
    for (std::size_t i = 0; i < sim.units().size(); ++i) {
        last_hp.at(i) = sim.units().at(i).hp;
    }
    bool mended = false;
    std::uint16_t ore_high = 0;
    for (int t = 0; t < 3000; ++t) {
        const std::uint16_t ore_before = sim.ore(Side::Player);
        sim.step();
        for (std::size_t i = 0; i < sim.units().size() && i < last_hp.size(); ++i) {
            const Unit& unit = sim.units().at(i);
            if (unit.alive && unit.hp > last_hp.at(i)) {
                mended = true;
                // The ruling in one line: a mend costs nothing. Ore can have ARRIVED this tick
                // (the hauler is still working), but the repair never takes any.
                EXPECT_GE(sim.ore(Side::Player), ore_before) << "a mended hull drew on the ledger";
            }
            last_hp.at(i) = unit.hp;
        }
        EXPECT_GE(sim.ore(Side::Player), ore_before) << "ore is never spent on repair or ammo";
        ore_high = std::max(ore_high, sim.ore(Side::Player));
    }
    EXPECT_TRUE(mended) << "no unit was ever mended, so the ruling was never at risk";
    // MOVED, G13 (THE MOVER STEPS ASIDE): kScrapPerWreck (4) -> 3. The three player tanks roll
    // down into a gully at x = 55 after the fight and come to rest stacked there, 0.4 to 0.5 of a
    // tile apart (the roll asks about no bodies); the wreck's fourth piece, at (55.5, 43.5), lies
    // under that stack. The hauler used to shove the tanks off it; a friend is no longer shoved,
    // so the piece waits for a tank to move. Three pieces banked is still ore to be tempted with,
    // which is what this line is for.
    EXPECT_GE(ore_high, 3U) << "the hauler banked the wreck, so there was ore to be tempted with";
}

TEST(Scavenger, EveryPieceOfAWreckIsTakenWhereverTheScatterDroppedIt) {
    // The wreck's scatter can drop a piece in a crater; with no walking, that piece is as good as
    // any other. Every piece is banked and the scavenger stands where it was.
    Sim sim = Sim::create(walk_battle());
    ASSERT_TRUE(step_until(sim, 4000, [](const Sim& s) {
        return s.scraps().empty() && s.ore(Side::Player) >= protekt::sim::kScrapPerWreck;
    })) << "a piece was left on the ground";
    EXPECT_EQ(sim.ore(Side::Player), protekt::sim::kScrapPerWreck);
    EXPECT_EQ(sim.units().at(1).stance, Stance::Idle);
}

/// OBJ-a -- THE WAR IS WON AND LOST ON RECYCLERS. C8 shipped an attrition verdict (no gun and no
/// factory able to build one); Harri retired it: destroy the enemy's recycler and you WIN, whatever
/// they have left; lose yours and you LOSE, instantly and completely. `war_outcome` is the one
/// place the rule lives, and it is derived, never stored and never hashed.
///
/// The rig: each side has a recycler and a gun, the player's gun two tiles from the enemy's
/// recycler and the enemy's gun far across the map, so the recycler can die with every other
/// enemy unit alive and armed.
Scenario a_recycler_war() {
    Scenario s;
    s.seed = 20261023;
    s.spawns = {Spawn{UnitKind::Tank, Side::Player, 60, 50},
                Spawn{UnitKind::Recycler, Side::Player, 55, 50},
                Spawn{UnitKind::Tank, Side::Enemy, 120, 120},
                Spawn{UnitKind::Recycler, Side::Enemy, 62, 50}};
    return s;
}

UnitId first_of(const Sim& sim, Side side, UnitKind kind) {
    for (const Unit& unit : sim.units()) {
        if (unit.side == side && unit.kind == kind) {
            return unit.id;
        }
    }
    return UnitId{};
}

TEST(Outcome, KillingTheEnemyRecyclerWinsAtOnceWhateverTheEnemyHasLeft) {
    Sim sim = Sim::create(a_recycler_war());
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided) << "both recyclers alive";
    const UnitId target = first_of(sim, Side::Enemy, UnitKind::Recycler);
    sim.enqueue(
        Order{first_of(sim, Side::Player, UnitKind::Tank), protekt::sim::orders::Attack{target}});
    ASSERT_TRUE(step_until(sim, 3000, [&](const Sim& s) { return !s.find(target)->alive; }))
        << "the rig must kill the enemy recycler";
    EXPECT_EQ(armed_alive(sim, Side::Enemy), 1)
        << "the enemy's gun is alive: this is not attrition";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::PlayerWon);
}

TEST(Outcome, LosingYourRecyclerLosesAtOnceWithYourGunsStillFiring) {
    Scenario s = a_recycler_war();
    // Mirror the fight: the enemy's gun is at the player's recycler, the player's gun is far away.
    s.spawns = {Spawn{UnitKind::Tank, Side::Player, 120, 120},
                Spawn{UnitKind::Recycler, Side::Player, 62, 50},
                Spawn{UnitKind::Tank, Side::Enemy, 60, 50},
                Spawn{UnitKind::Recycler, Side::Enemy, 130, 130}};
    Sim sim = Sim::create(s);
    const UnitId mine = first_of(sim, Side::Player, UnitKind::Recycler);
    sim.enqueue(
        Order{first_of(sim, Side::Enemy, UnitKind::Tank), protekt::sim::orders::Attack{mine}});
    ASSERT_TRUE(step_until(sim, 3000, [&](const Sim& w) { return !w.find(mine)->alive; }));
    EXPECT_EQ(armed_alive(sim, Side::Player), 1) << "the player still has a gun";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::PlayerLost);
}

TEST(Outcome, ASideWithNoGunAndNoFactoryHasNotLostWhileItsRecyclerLives) {
    // The direct retirement of the attrition rule: the player has only a recycler, the enemy only
    // a recycler and a gun. Under C8 the player read as lost; now nothing is decided.
    Scenario s;
    s.seed = 1;
    s.spawns = {Spawn{UnitKind::Recycler, Side::Player, 60, 50},
                Spawn{UnitKind::Recycler, Side::Enemy, 120, 120},
                Spawn{UnitKind::Tank, Side::Enemy, 125, 120}};
    const Sim sim = Sim::create(s);
    ASSERT_EQ(armed_alive(sim, Side::Player), 0);
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided);
}

TEST(Outcome, ARigThatNeverGaveAnyoneARecyclerIsUndecidedForEver) {
    // The guard C8 taught: a side that never HAD a recycler has not lost one. Without it every rig
    // whose scenario spawns none reads as a defeat on tick zero -- and as a victory, for the other.
    Scenario s;
    s.seed = 20261023;
    s.spawns
        = {Spawn{UnitKind::Tank, Side::Player, 60, 50}, Spawn{UnitKind::Tank, Side::Enemy, 62, 50},
           Spawn{UnitKind::Tank, Side::Enemy, 62, 51}, Spawn{UnitKind::Tank, Side::Enemy, 61, 51}};
    Sim sim = Sim::create(s);
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided);
    for (int i = 0; i < 3000; ++i) {
        sim.step();
    }
    ASSERT_EQ(armed_alive(sim, Side::Player), 0) << "the player's gun must have died";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided)
        << "annihilated, yet no recycler was ever lost";
}

TEST(Outcome, AOneSidedRecyclerRigOnlyDecidesForTheSideThatHadOne) {
    // Only the player was given a recycler: its enemy never had one, so cannot be "won against".
    Scenario s;
    s.seed = 1;
    s.spawns = {Spawn{UnitKind::Recycler, Side::Player, 60, 50},
                Spawn{UnitKind::Tank, Side::Enemy, 120, 120}};
    EXPECT_EQ(Sim::create(s).war_outcome(), WarOutcome::Undecided);
}

TEST(Outcome, TheOutcomeIsDerivedNotHashedAndAskingChangesNothing) {
    Sim asked = Sim::create(a_recycler_war());
    Sim silent = Sim::create(a_recycler_war());
    for (int i = 0; i < 400; ++i) {
        const WarOutcome first = asked.war_outcome();
        EXPECT_EQ(asked.war_outcome(), first) << "two reads disagree";
        asked.step();
        silent.step();
    }
    EXPECT_EQ(asked.state_hash(), silent.state_hash());
}

TEST(Outcome, AnEmptyBattleIsUndecided) {
    EXPECT_EQ(Sim::create(Scenario{}).war_outcome(), WarOutcome::Undecided);
}

// -------------------------------------------------------------- OBJ: win/lose as a LIST
//
// Harri's call: destroying the enemy recycler/matriarch wins INSTANTLY and TOTALLY whatever they
// have left, and losing yours loses instantly and completely. But win and lose are SCRIPTED
// conditions (an escort mission fails if the APC dies and wins when it arrives), so the rule is a
// list in the scenario's own data rather than a predicate compiled into the sim.
//
// A unit in the sim engages hostiles in range on its own (the commander owns goals and the helm,
// not the trigger), so these rigs place each side's units clear of what they must NOT touch: the
// one death a test asks for is the only one in reach. The orders below are what makes the death
// happen on the tick the test wants, not what makes it possible at all.

namespace {

namespace sim = protekt::sim;

using sim::Objective;
using sim::Scenario;
using sim::Side;
using sim::Sim;
using sim::Spawn;
using sim::UnitId;
using sim::UnitKind;
using sim::WarOutcome;

/// The player's gun two tiles from the enemy's recycler, the enemy's gun at the far edge.
[[nodiscard]] Scenario a_war_the_player_can_win(std::vector<Objective> objectives) {
    Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Tank, Side::Player, 60, 50},
                       Spawn{UnitKind::Recycler, Side::Player, 55, 50},
                       Spawn{UnitKind::Tank, Side::Enemy, 120, 120},
                       Spawn{UnitKind::Recycler, Side::Enemy, 62, 50}};
    scenario.objectives = std::move(objectives);
    return scenario;
}

/// Its mirror: the enemy's gun two tiles from the player's recycler, the player's gun far away.
[[nodiscard]] Scenario a_war_the_player_loses(std::vector<Objective> objectives) {
    Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Tank, Side::Player, 120, 120},
                       Spawn{UnitKind::Recycler, Side::Player, 62, 50},
                       Spawn{UnitKind::Tank, Side::Enemy, 60, 50},
                       Spawn{UnitKind::Recycler, Side::Enemy, 170, 170}};
    scenario.objectives = std::move(objectives);
    return scenario;
}

/// The player's hauler is the near one and the recycler stands clear of it, so the enemy's gun can
/// kill the hauler without touching the base the loss condition is not about.
[[nodiscard]] Scenario a_war_where_the_hauler_is_the_near_one(std::vector<Objective> objectives) {
    Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Scavenger, Side::Player, 62, 50},
                       Spawn{UnitKind::Recycler, Side::Player, 45, 50},
                       Spawn{UnitKind::Tank, Side::Enemy, 60, 50},
                       Spawn{UnitKind::Recycler, Side::Enemy, 170, 170}};
    scenario.objectives = std::move(objectives);
    return scenario;
}

/// The enemy's GUN is the near one, and its recycler stands at the far edge: what dies here is a
/// gun, and no condition about recyclers can fire by accident.
[[nodiscard]] Scenario a_war_where_the_enemy_gun_is_what_dies(std::vector<Objective> objectives) {
    Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Tank, Side::Player, 60, 50},
                       Spawn{UnitKind::Recycler, Side::Player, 55, 50},
                       Spawn{UnitKind::Tank, Side::Enemy, 62, 50},
                       Spawn{UnitKind::Recycler, Side::Enemy, 130, 130}};
    scenario.objectives = std::move(objectives);
    return scenario;
}

[[nodiscard]] UnitId the_only(const Sim& sim, Side side, UnitKind kind) {
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side == side && unit.kind == kind) {
            return unit.id;
        }
    }
    return UnitId{};
}

/// One order, aimed at a target two tiles away, and then as long as it takes. The sim fires nothing
/// on its own, so a unit dies here only because this order said so.
[[nodiscard]] bool kill_with(Sim& sim, Side shooter, UnitId target, int limit) {
    sim.enqueue(sim::Order{the_only(sim, shooter, UnitKind::Tank), sim::orders::Attack{target}});
    for (int tick = 0; tick < limit; ++tick) {
        sim.step();
        if (!sim.find(target)->alive) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(Objective, TheBuiltInCompositionCarriesTheRecyclerRuleAsItsOwnData) {
    // The rule is data now, and the data the game starts with is the rule Harri ruled: your own
    // recycler first, so a pair that dies together reads as a loss.
    const std::vector<Objective> built_in = sim::built_in_objectives();
    ASSERT_EQ(built_in.size(), 2U);
    EXPECT_EQ(built_in.at(0).verdict, WarOutcome::PlayerLost) << "the loss is checked first";
    EXPECT_EQ(built_in.at(0).side, Side::Player);
    EXPECT_EQ(built_in.at(0).kind, UnitKind::Recycler);
    EXPECT_EQ(built_in.at(1).verdict, WarOutcome::PlayerWon);
    EXPECT_EQ(built_in.at(1).side, Side::Enemy);
    EXPECT_EQ(built_in.at(1).kind, UnitKind::Recycler);
    EXPECT_EQ(sim::default_data().objectives, built_in);
    EXPECT_EQ(sim::skirmish(7ULL).objectives, built_in);
    // And a composition that says nothing about conditions plays the built-in ones, so a game
    // started from a scenario file that lists only units is still a war that can be won.
    EXPECT_EQ(sim::ScenarioData{}.objectives, built_in);
}

TEST(Objective, TheBuiltInListStillDecidesTheRecyclerWarBothWays) {
    Sim won = Sim::create(a_war_the_player_can_win(sim::built_in_objectives()));
    EXPECT_EQ(won.war_outcome(), WarOutcome::Undecided) << "both recyclers alive";
    ASSERT_TRUE(kill_with(won, Side::Player, the_only(won, Side::Enemy, UnitKind::Recycler), 3000));
    EXPECT_EQ(won.war_outcome(), WarOutcome::PlayerWon);

    Sim lost = Sim::create(a_war_the_player_loses(sim::built_in_objectives()));
    ASSERT_TRUE(
        kill_with(lost, Side::Enemy, the_only(lost, Side::Player, UnitKind::Recycler), 3000))
        << "the enemy gun must kill the player's recycler";
    EXPECT_EQ(lost.war_outcome(), WarOutcome::PlayerLost);
}

TEST(Objective, ALostHaulerCanBeWhatLosesTheWar) {
    // An escort in the pieces that exist: lose the hauler your economy runs on and you have lost,
    // whatever your recycler is doing.
    const std::vector<Objective> escort{
        Objective{WarOutcome::PlayerLost, Side::Player, UnitKind::Scavenger},
        Objective{WarOutcome::PlayerWon, Side::Enemy, UnitKind::Recycler}};
    Sim sim = Sim::create(a_war_where_the_hauler_is_the_near_one(escort));
    ASSERT_EQ(sim.war_outcome(), WarOutcome::Undecided);
    ASSERT_TRUE(
        kill_with(sim, Side::Enemy, the_only(sim, Side::Player, UnitKind::Scavenger), 4000));
    EXPECT_TRUE(sim.find(the_only(sim, Side::Player, UnitKind::Recycler))->alive)
        << "the recycler is alive: this is not the built-in rule";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::PlayerLost);
}

TEST(Objective, TheFirstConditionThatFiresHandsDownTheVerdict) {
    // The list is ordered and the order IS the meaning: the same death, with two conditions that
    // both watch it, hands down whichever verdict stands first.
    const Objective win_first{WarOutcome::PlayerWon, Side::Enemy, UnitKind::Tank};
    const Objective lose_first{WarOutcome::PlayerLost, Side::Enemy, UnitKind::Tank};

    Sim won = Sim::create(a_war_where_the_enemy_gun_is_what_dies({win_first, lose_first}));
    ASSERT_TRUE(kill_with(won, Side::Player, the_only(won, Side::Enemy, UnitKind::Tank), 4000));
    EXPECT_EQ(won.war_outcome(), WarOutcome::PlayerWon) << "the first of the two spoke";

    Sim lost = Sim::create(a_war_where_the_enemy_gun_is_what_dies({lose_first, win_first}));
    ASSERT_TRUE(kill_with(lost, Side::Player, the_only(lost, Side::Enemy, UnitKind::Tank), 4000));
    EXPECT_EQ(lost.war_outcome(), WarOutcome::PlayerLost)
        << "the same death, and the list's order turned it round";
}

TEST(Objective, AMissionWithNoConditionsIsASandboxNotACrash) {
    Sim sim = Sim::create(a_war_the_player_can_win({}));
    ASSERT_TRUE(kill_with(sim, Side::Player, the_only(sim, Side::Enemy, UnitKind::Recycler), 3000));
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided)
        << "a scenario that asks for no verdict gets none";
}

// ---------------------------------------------------------------- C0: the map starts with scrap
//
// His words for instant action: *"each side gets a non-deployed recycler, some scrap, some
// vehicles."* The units are there and the litter is there, but the map started CLEAN -- scrap only
// ever fell out of a wreck -- so the hauler had nothing to fetch and the ledger could only rise
// once a fight had already happened. A skirmish now begins with a field of it near each base.

namespace {

namespace sim = protekt::sim;

using sim::Scenario;
using sim::Side;
using sim::Sim;
using sim::Spawn;
using sim::UnitId;
using sim::UnitKind;

/// The tile a piece of ground scrap stands on: its centre is at `int + 1/2`, in Q16.16 raw units.
[[nodiscard]] bool at_a_tile_centre(const sim::Scrap& piece) {
    constexpr std::int32_t kHalf = sim::Fixed::kOne / 2;
    return piece.x.raw % sim::Fixed::kOne == kHalf && piece.y.raw % sim::Fixed::kOne == kHalf;
}

[[nodiscard]] int tile_of(std::int32_t raw) { return raw / sim::Fixed::kOne; }

/// How many pieces stand within `tiles` of a point, as whole tiles.
[[nodiscard]] int pieces_near(const Scenario& scenario, int tile_x, int tile_y, int tiles) {
    int count = 0;
    for (const sim::Scrap& piece : scenario.scrap) {
        const int dx = tile_of(piece.x.raw) - tile_x;
        const int dy = tile_of(piece.y.raw) - tile_y;
        if (std::max(std::abs(dx), std::abs(dy)) <= tiles) {
            ++count;
        }
    }
    return count;
}

/// Where the last unit of `side` stands in the roster: the base's own corner, near enough for a
/// "is the field near this side" count.
void last_spawn_tile(const Scenario& scenario, Side side, int* tile_x, int* tile_y) {
    for (const Spawn& spawn : scenario.spawns) {
        if (spawn.side == side) {
            *tile_x = spawn.tile_x;
            *tile_y = spawn.tile_y;
        }
    }
}

} // namespace

TEST(ScrapField, ASkirmishStartsWithScrapNearBothBases) {
    const Scenario scenario = sim::skirmish(42);
    ASSERT_FALSE(scenario.scrap.empty()) << "the map still starts clean";
    int player_x = 0;
    int player_y = 0;
    int enemy_x = 0;
    int enemy_y = 0;
    last_spawn_tile(scenario, Side::Player, &player_x, &player_y);
    last_spawn_tile(scenario, Side::Enemy, &enemy_x, &enemy_y);
    EXPECT_GE(pieces_near(scenario, player_x, player_y, 24), sim::kInitialScrapPerSide)
        << "the player's side of the map got less than a field";
    EXPECT_GE(pieces_near(scenario, enemy_x, enemy_y, 24), sim::kInitialScrapPerSide)
        << "the enemy's side of the map got less than a field";
    for (const sim::Scrap& piece : scenario.scrap) {
        EXPECT_TRUE(at_a_tile_centre(piece)) << "a piece must stand at a tile's centre";
        EXPECT_TRUE(sim::tile_passable(scenario.seed, tile_of(piece.x.raw), tile_of(piece.y.raw)))
            << "a field on impassable ground is a field nobody can fetch";
    }
}

TEST(ScrapField, AFieldIsAPureFunctionOfItsSeedAndItsCentre) {
    std::vector<sim::Scrap> once;
    std::vector<sim::Scrap> twice;
    sim::seed_field(once, 42ULL, sim::kInitialScrapPerSide, 40, 40);
    sim::seed_field(twice, 42ULL, sim::kInitialScrapPerSide, 40, 40);
    ASSERT_EQ(once.size(), twice.size());
    for (std::size_t i = 0; i < once.size(); ++i) {
        EXPECT_EQ(once.at(i).x.raw, twice.at(i).x.raw) << i;
        EXPECT_EQ(once.at(i).y.raw, twice.at(i).y.raw) << i;
    }
    std::vector<sim::Scrap> elsewhere;
    sim::seed_field(elsewhere, 42ULL, sim::kInitialScrapPerSide, 120, 120);
    ASSERT_EQ(elsewhere.size(), once.size());
    bool moved = false;
    for (std::size_t i = 0; i < once.size() && !moved; ++i) {
        moved = once.at(i).x.raw != elsewhere.at(i).x.raw
                || once.at(i).y.raw != elsewhere.at(i).y.raw;
    }
    EXPECT_TRUE(moved) << "the field ignored its centre";
}

TEST(ScrapField, NoStartingPieceOpensInsideABuilding) {
    // A vehicle is no problem -- it drives off and the piece is there when it goes. A BUILDING
    // never moves, so a piece inside one is lost for the rest of the war, and the rings start
    // outside the base cluster to keep that from happening; this checks the ground the sim actually
    // ended up with, after settling.
    const Sim sim = Sim::create(sim::skirmish(42));
    ASSERT_FALSE(sim.scraps().empty());
    for (const sim::Scrap& piece : sim.scraps()) {
        const int tile_x = tile_of(piece.x.raw);
        const int tile_y = tile_of(piece.y.raw);
        EXPECT_TRUE(sim::tile_passable(42ULL, tile_x, tile_y))
            << "a piece on a crater rim is a wall";
        EXPECT_FALSE(sim::building_blocks(sim.units(), tile_x, tile_y))
            << "a piece inside a building can never be fetched";
    }
}

TEST(ScrapField, AStartingPieceIsFetchableAndTheLedgerRises) {
    // A scavenger beside a starting piece: it takes it and the bank rises, which is the whole point
    // of the field -- the economy can move before anyone has died.
    Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Scavenger, Side::Player, 40, 40},
                       Spawn{UnitKind::Factory, Side::Player, 37, 40},
                       Spawn{UnitKind::Recycler, Side::Player, 34, 40}};
    scenario.objectives = {};
    const sim::Fixed centre
        = sim::fixed_add(sim::Fixed::from_int(40), sim::Fixed::from_raw(sim::Fixed::kOne / 2));
    scenario.scrap = {sim::Scrap{centre, centre}};
    Sim sim = Sim::create(scenario);
    ASSERT_EQ(sim.scraps().size(), 1U);
    EXPECT_EQ(sim.ore(Side::Player), 0);
    for (int tick = 0; tick < 1200 && sim.ore(Side::Player) == 0; ++tick) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 1) << "the scavenger did not take the field's own piece";
    EXPECT_TRUE(sim.scraps().empty()) << "the piece was taken, not duplicated";
}

TEST(ScrapField, ACompositionThatAsksForNoScrapStillGetsNone) {
    // The built-in composition carries a field; a composition that says nothing about scrap (or a
    // rig assembled by hand) starts on clean ground, so every existing rig is unchanged.
    EXPECT_GT(sim::ScenarioData{}.scrap_per_side, 0) << "the built-in amount is the dial";
    sim::ScenarioData bare;
    bare.scrap_per_side = 0;
    EXPECT_TRUE(sim::skirmish(42, bare).scrap.empty());
    EXPECT_TRUE(Scenario{}.scrap.empty()) << "a hand-built battle starts clean";
}

// ------------------------------------------------------------------------------- the build queue

namespace {

namespace sim = protekt::sim;

/// A player's factory at (52, 45) with three haulers and `pieces` loads of wreckage laid out in a
/// block west of it, and nothing else: no enemy, so nothing shoots, and no armed unit, so the
/// factory's own tank-replacement beat (C4) has nothing to replace. The ledger therefore rises by
/// the haulers' deliveries alone, which is the only way a test can put scrap in the bank.
Scenario queue_battle(int pieces) {
    Scenario s;
    s.seed = kSeed;
    s.objectives = {};
    // 2026-11-01 (POOLS): the scrap store is capped (40 at Instant Action), and these tests bank
    // several builds' price at once -- more than 40. They run in a scenario that supplies a bigger
    // store, as a story mission may; the capacity rule itself is pinned in test_pools.cpp.
    s.store_capacity = 400;
    s.spawns = {Spawn{UnitKind::Factory, Side::Player, 52, 45},
                Spawn{UnitKind::Scavenger, Side::Player, 48, 47},
                Spawn{UnitKind::Scavenger, Side::Player, 48, 48},
                Spawn{UnitKind::Scavenger, Side::Player, 48, 49}};
    const sim::Fixed half = sim::Fixed::from_raw(sim::Fixed::kOne / 2);
    for (int i = 0; i < pieces; ++i) {
        s.scrap.push_back(Scrap{sim::fixed_add(sim::Fixed::from_int(42 + (i % 10)), half),
                                sim::fixed_add(sim::Fixed::from_int(36 + (i / 10)), half)});
    }
    return s;
}

/// The player's factory in `sim`.
UnitId factory_of(const Sim& sim) {
    for (const Unit& unit : sim.units()) {
        if (unit.kind == UnitKind::Factory && unit.side == Side::Player) {
            return unit.id;
        }
    }
    return UnitId{};
}

/// A build order for `producer`; batch 0 is a lone build.
Order build(UnitId producer, UnitKind kind, std::uint32_t batch = 0) {
    return Order{producer, sim::orders::Build{kind, batch}};
}

/// Every unit with an id past `first`, in the order the sim made them: what the queue built.
std::vector<const Unit*> built_since(const Sim& sim, UnitId first) {
    std::vector<const Unit*> out;
    for (const Unit& unit : sim.units()) {
        if (unit.id.value > first.value) {
            out.push_back(&unit);
        }
    }
    return out;
}

UnitId last_id(const Sim& sim) { return sim.units().back().id; }

constexpr int kQueueLimit = 20000; ///< ticks a queue test may spend waiting for the haulers

} // namespace

TEST(BuildQueue, AnEntryPaysItsKindsCostWhenItStartsAndTakesItsKindsTicks) {
    Sim sim = Sim::create(queue_battle(30));
    const UnitId factory = factory_of(sim);
    const UnitId first = last_id(sim);
    const auto& spec = sim::spec_of(UnitKind::Scavenger);
    sim.enqueue(build(factory, UnitKind::Scavenger));

    // The entry waits for its scrap and pays NOTHING until it can pay it all: the bank only rises.
    std::uint16_t before = 0;
    ASSERT_TRUE(step_until(sim, kQueueLimit, [&before, factory](const Sim& s) {
        const bool started = s.find(factory)->queue.left > 0;
        if (!started) {
            before = s.ore(Side::Player);
        }
        return started;
    })) << "an affordable entry never started";
    EXPECT_EQ(before, spec.cost() - 1)
        << "it must start on the very tick the bank reached its cost, not before and not later";
    EXPECT_EQ(sim.ore(Side::Player), 0)
        << "it pays its cost when it STARTS: the whole " << spec.cost() << " leaves the one bank";

    // And it takes exactly its kind's ticks: nothing is built before, a hauler is built on the
    // tick the countdown ends.
    const sim::Tick started_at = sim.tick();
    ASSERT_TRUE(built_since(sim, first).empty()) << "nothing arrives on the tick it starts";
    ASSERT_TRUE(step_until(sim, 2 * spec.build_ticks,
                           [first](const Sim& s) { return !built_since(s, first).empty(); }));
    EXPECT_EQ(sim.tick() - started_at, spec.build_ticks) << "ten seconds for a scavenger, no less";
    const auto made = built_since(sim, first);
    ASSERT_EQ(made.size(), 1U);
    EXPECT_EQ(made.front()->kind, UnitKind::Scavenger);
    EXPECT_EQ(made.front()->side, Side::Player);
    EXPECT_EQ(sim.find(factory)->queue.count, 0U) << "the item leaves the queue when it is done";
}

TEST(BuildQueue, ABatchOfThreeDrainsOneAtATime) {
    Sim sim = Sim::create(queue_battle(90));
    const UnitId factory = factory_of(sim);
    const UnitId first = last_id(sim);
    for (int n = 0; n < 3; ++n) {
        sim.enqueue(build(factory, UnitKind::Scavenger, 5)); // one kind: a queue is one batch
    }

    std::vector<UnitKind> kinds;
    std::vector<sim::Tick> arrived;
    for (int tick = 0; tick < 3 * kQueueLimit && kinds.size() < 3; ++tick) {
        sim.step();
        const auto made = built_since(sim, first);
        if (made.size() > kinds.size()) {
            ASSERT_EQ(made.size(), kinds.size() + 1) << "two units arrived on one tick";
            kinds.push_back(made.back()->kind);
            arrived.push_back(sim.tick());
        }
    }
    ASSERT_EQ(kinds.size(), 3U) << "the queue never finished";
    for (const UnitKind kind : kinds) {
        EXPECT_EQ(kind, UnitKind::Scavenger);
    }
    EXPECT_GE(arrived.at(1) - arrived.at(0), sim::spec_of(UnitKind::Scavenger).build_ticks)
        << "the second hauler's countdown starts only once the first has arrived";
    EXPECT_GE(arrived.at(2) - arrived.at(1), sim::spec_of(UnitKind::Scavenger).build_ticks)
        << "one entry at a time: the third hauler's countdown waits for the second";
}

TEST(BuildQueue, AnEntryWithNoScrapPausesAndResumesTheTickTheScrapReturns) {
    // THE RULING: a queue that runs short of scrap PAUSES, it does not cancel. The bank starts at
    // nothing and climbs one load at a time; the entry must sit untouched all the way up and begin
    // on the very step the twentieth load lands.
    Sim sim = Sim::create(queue_battle(30));
    const UnitId factory = factory_of(sim);
    const auto cost = sim::spec_of(UnitKind::Scavenger).cost();
    sim.enqueue(build(factory, UnitKind::Scavenger));

    std::uint16_t held_at = 0;
    std::uint16_t before_start = 0;
    bool started = false;
    for (int tick = 0; tick < kQueueLimit && !started; ++tick) {
        before_start = sim.ore(Side::Player);
        sim.step();
        const sim::Unit& producer = *sim.find(factory);
        if (producer.queue.left > 0) {
            started = true;
            break;
        }
        ASSERT_EQ(producer.queue.count, 1U) << "a short queue must not cancel its entry";
        ASSERT_EQ(producer.queue.left, 0U) << "a short queue must not count down";
        held_at = std::max(held_at, sim.ore(Side::Player));
    }
    ASSERT_TRUE(started);
    EXPECT_GT(held_at, 0) << "the entry watched real scrap arrive and still held: nothing is "
                             "spent in part";
    EXPECT_LT(held_at, cost);
    EXPECT_EQ(before_start, cost - 1) << "it resumed on the tick the scrap was there";
    EXPECT_EQ(sim.ore(Side::Player), 0);
}

TEST(BuildQueue, ABatchIsQueuedOnADryBankAndEachUnitPaysOnItsOwnStart) {
    // Harri, 2026-10-28: "I must have the scrap to create the first, but I can add to the batch at
    // will after that. Each build started at the exact same time as the scrap cost is deducted from
    // my reserve." So the door never asks the bank: three can be ordered on a reserve that holds
    // nothing, NOTHING is paid at the order, and each unit pays its own cost on the tick it starts.
    // Scrap is on the GROUND and the reserve is empty: the batch is queued against a dry bank and
    // drains as the scavengers take it, which is the state this clause is about.
    Sim sim = Sim::create(queue_battle(90));
    const UnitId factory = factory_of(sim);
    const auto cost = sim::spec_of(UnitKind::Scavenger).cost();
    const UnitId before = last_id(sim);
    const std::size_t on_the_ground = sim.scraps().size();
    ASSERT_EQ(sim.ore(Side::Player), 0)
        << "the reserve starts dry: the scrap is still on the ground";
    sim.enqueue(build(factory, UnitKind::Scavenger, 5));
    sim.enqueue(build(factory, UnitKind::Scavenger, 5));
    sim.enqueue(build(factory, UnitKind::Scavenger, 5));
    sim.step();
    EXPECT_EQ(sim.find(factory)->queue.count, 3U)
        << "adding to a batch never asks the bank: the door took all three on an empty reserve";
    EXPECT_EQ(sim.ore(Side::Player), 0) << "nothing is paid when a batch is ordered";

    ASSERT_TRUE(step_until(sim, 20 * sim::spec_of(UnitKind::Scavenger).build_ticks,
                           [&before](const Sim& s) { return built_since(s, before).size() == 3; }))
        << "the batch never drained: queue " << sim.find(factory)->queue.count << " left "
        << sim.find(factory)->queue.left << " ore " << sim.ore(Side::Player) << " made "
        << built_since(sim, before).size();
    const auto made = built_since(sim, before);
    for (const Unit* unit : made) {
        EXPECT_EQ(unit->batch, 5U) << "every unit of the batch carries its token";
    }
    // The scavengers bank where they stand and the batch's own scavengers join in, so the bank is
    // no longer "under one cost" at the end; what is exact is the books: every piece taken is
    // either still in the bank or went to one of the three starts, each paying its own cost.
    const auto taken = static_cast<int>(on_the_ground - sim.scraps().size());
    EXPECT_EQ(static_cast<int>(sim.ore(Side::Player)) + (3 * static_cast<int>(cost)), taken)
        << "each unit took its own cost as it started, and nothing else left the bank";
}

TEST(BuildQueue, TheEleventhEntryIsRefusedAtTheCapOfTen) {
    Sim sim = Sim::create(queue_battle(0));
    const UnitId factory = factory_of(sim);
    for (std::uint32_t press = 0; press < 11; ++press) {
        sim.enqueue(build(factory, UnitKind::Scavenger, 7));
    }
    sim.step();
    EXPECT_EQ(sim.find(factory)->queue.count, sim::kBuildQueueDepth)
        << "ten shift-presses queue ten, and the eleventh is not an eleventh entry";
    EXPECT_EQ(sim::kBuildQueueDepth, 10U);

    const std::size_t logged = sim.command_log().size();
    sim.enqueue(build(factory, UnitKind::Scavenger, 7));
    EXPECT_EQ(sim.command_log().size(), logged)
        << "a press at the cap is refused at the door, so a replay never sees it";
}

TEST(BuildQueue, AnOrderThatNamesNothingBuildableOrNoProducerIsRefused) {
    Sim sim = Sim::create(queue_battle(0));
    const UnitId factory = factory_of(sim);
    const UnitId hauler = sim.units().at(1).id;
    sim.enqueue(build(factory, UnitKind::HoverTank)); // no cost, no time: not buildable
    sim.enqueue(build(factory, UnitKind::Factory));
    sim.enqueue(build(hauler, UnitKind::Scavenger)); // a hauler is not a producer
    sim.enqueue(build(factory, static_cast<UnitKind>(sim::kUnitKindCount)));   // not a kind at all
    sim.enqueue(build(factory, UnitKind::Scavenger, sim::kMaxBatchToken + 1)); // not a token
    EXPECT_TRUE(sim.command_log().empty())
        << "a refused order must not reach the log, or a replay would carry it";
    sim.enqueue(build(factory, UnitKind::Scavenger, sim::kMaxBatchToken));
    EXPECT_EQ(sim.command_log().size(), 1U) << "the largest token the order can carry is fine";
}

TEST(BuildQueue, ALoneBuildAndABatchMakeTheSameKindsUnderDifferentBatchIds) {
    // Three haulers: two shift-queued under one token, then -- once that batch is done, the only
    // time a producer takes another -- one lone. Same kind; what differs is the batch each arrives
    // in, which is what a function key will group by.
    Sim sim = Sim::create(queue_battle(90));
    const UnitId factory = factory_of(sim);
    const UnitId first = last_id(sim);
    sim.enqueue(build(factory, UnitKind::Scavenger, 9));
    sim.enqueue(build(factory, UnitKind::Scavenger, 9));
    ASSERT_TRUE(step_until(sim, 3 * kQueueLimit, [first, factory](const Sim& s) {
        return built_since(s, first).size() == 2 && s.find(factory)->queue.count == 0;
    }));
    sim.enqueue(build(factory, UnitKind::Scavenger));
    ASSERT_TRUE(step_until(sim, 3 * kQueueLimit,
                           [first](const Sim& s) { return built_since(s, first).size() == 3; }));
    const auto made = built_since(sim, first);
    for (const Unit* unit : made) {
        EXPECT_EQ(unit->kind, UnitKind::Scavenger);
    }
    EXPECT_EQ(made.at(0)->batch, 9U) << "a shift-queued run carries the order's shared token";
    EXPECT_EQ(made.at(1)->batch, 9U) << "...on every member, or the row cannot group them";
    EXPECT_NE(made.at(2)->batch, 0U) << "a lone build is a batch of one: it has an id of its own";
    EXPECT_NE(made.at(2)->batch, 9U) << "...which is not the batch's";
    EXPECT_EQ(sim.units().at(1).batch, 0U) << "a unit the scenario placed belongs to no batch";
}

TEST(BuildQueue, TwoLoneBuildsGetTwoDifferentBatchesAndNeitherIsAShiftToken) {
    Sim sim = Sim::create(queue_battle(90));
    const UnitId factory = factory_of(sim);
    const UnitId first = last_id(sim);
    for (std::size_t built = 1; built <= 2; ++built) {
        sim.enqueue(build(factory, UnitKind::Scavenger));
        ASSERT_TRUE(step_until(sim, 3 * kQueueLimit, [first, factory, built](const Sim& s) {
            return built_since(s, first).size() == built && s.find(factory)->queue.count == 0;
        })) << "a lone build is taken only once the one before it is done";
    }
    const auto made = built_since(sim, first);
    EXPECT_NE(made.at(0)->batch, made.at(1)->batch) << "each lone press is a batch of its own";
    EXPECT_GT(made.at(0)->batch, sim::kMaxBatchToken)
        << "the sim's own ids live above every token an order can carry, so they cannot collide";
    EXPECT_GT(made.at(1)->batch, sim::kMaxBatchToken);
}

TEST(BuildQueue, ABatchTakesOnlyItsOwnKindAndTokenUntilItIsDone) {
    // THE RULING (Harri, 2026-10-28): a batch is multiples of the SAME thing. A producer holding a
    // batch refuses another kind, another token, and a lone build, whatever room the cap leaves.
    Sim sim = Sim::create(queue_battle(0));
    const UnitId factory = factory_of(sim);
    sim.enqueue(build(factory, UnitKind::Scavenger, 7));
    ASSERT_EQ(sim.command_log().size(), 1U);
    sim.enqueue(build(factory, UnitKind::Tank, 7));
    sim.enqueue(build(factory, UnitKind::Scavenger, 8));
    sim.enqueue(build(factory, UnitKind::Scavenger));
    sim.enqueue(build(factory, UnitKind::Tank));
    EXPECT_EQ(sim.command_log().size(), 1U)
        << "another kind, another token, or a lone build must be refused at the door";
    sim.enqueue(build(factory, UnitKind::Scavenger, 7));
    EXPECT_EQ(sim.command_log().size(), 2U) << "the same kind under the same token still joins";
    sim.step();
    const sim::BuildQueue& queue = sim.find(factory)->queue;
    ASSERT_EQ(queue.count, 2U) << "the refused orders must not be in the queue either";
    EXPECT_EQ(queue.entries.at(0).kind, UnitKind::Scavenger);
    EXPECT_EQ(queue.entries.at(1).kind, UnitKind::Scavenger);
    EXPECT_EQ(queue.entries.at(1).batch, 7U);

    sim.enqueue(build(factory, UnitKind::Tank, 7)); // refused with the queue already stepped, too
    EXPECT_EQ(sim.command_log().size(), 2U);
}

TEST(BuildQueue, AnEmptyQueueTakesAnyKindAndItsFirstEntrySetsTheBatch) {
    // The consequence the ruling leaves deliberate: an empty queue refuses nothing, so the FIRST
    // entry of a batch fixes both its kind and its token, and every later entry must match them.
    Sim sim = Sim::create(queue_battle(0));
    const UnitId factory = factory_of(sim);
    sim.enqueue(build(factory, UnitKind::Tank, 5));
    sim.enqueue(build(factory, UnitKind::Scavenger, 5));
    sim.enqueue(build(factory, UnitKind::Tank, 6));
    EXPECT_EQ(sim.command_log().size(), 1U)
        << "the second order of a tick is judged against the first, which is still pending";
    sim.enqueue(build(factory, UnitKind::Tank, 5));
    EXPECT_EQ(sim.command_log().size(), 2U);
    sim.step();
    EXPECT_EQ(sim.find(factory)->queue.count, 2U);
    EXPECT_EQ(sim.find(factory)->queue.entries.at(0).kind, UnitKind::Tank);
}

TEST(BuildQueue, ALoneBuildClosesTheQueueAgainstEverythingUntilItIsDone) {
    // A lone build is a batch of one, with an id the order could not name: nothing can match it,
    // so a second lone press, or a token, waits for it -- in the same tick or a later one.
    Sim sim = Sim::create(queue_battle(0));
    const UnitId factory = factory_of(sim);
    sim.enqueue(build(factory, UnitKind::Scavenger));
    sim.enqueue(build(factory, UnitKind::Scavenger)); // same tick
    EXPECT_EQ(sim.command_log().size(), 1U);
    sim.step();
    sim.enqueue(build(factory, UnitKind::Scavenger)); // a later tick
    sim.enqueue(build(factory, UnitKind::Scavenger, 3));
    EXPECT_EQ(sim.command_log().size(), 1U);
    EXPECT_EQ(sim.find(factory)->queue.count, 1U);
}

TEST(BuildQueue, ARefusedBuildNeverReachesTheReplayAndTheReplayRebuildsTheSameQueue) {
    Sim live = Sim::create(queue_battle(0));
    const UnitId factory = factory_of(live);
    live.enqueue(build(factory, UnitKind::Scavenger, 7));
    live.enqueue(build(factory, UnitKind::Tank, 7));   // another kind
    live.enqueue(build(factory, UnitKind::Scavenger)); // a lone build
    live.step();
    live.enqueue(build(factory, UnitKind::Scavenger, 8)); // another token
    live.enqueue(build(factory, UnitKind::Scavenger, 7));
    live.step();

    sim::Replay replay;
    replay.seed = live.seed();
    replay.commands = live.command_log();
    const std::optional<sim::Replay> text = sim::parse(sim::to_text(replay), nullptr);
    ASSERT_TRUE(text.has_value());
    if (!text.has_value()) {
        return; // the explicit guard the tidy rule asks for, after the assert above
    }
    ASSERT_EQ(text->commands.size(), 2U) << "only the two accepted orders are in the replay";

    Sim again = Sim::create(queue_battle(0));
    std::size_t next = 0;
    for (int tick = 0; tick < 2; ++tick) {
        while (next < text->commands.size() && text->commands.at(next).tick == again.tick()) {
            again.enqueue(text->commands.at(next).order);
            ++next;
        }
        again.step();
    }
    EXPECT_EQ(again.state_hash(), live.state_hash());
    EXPECT_EQ(again.find(factory)->queue.count, 2U);
}

TEST(BuildQueue, TwoProducersEachRunTheirOwnBatchAndBothDrainInTheSameTicks) {
    // Harri: "If the recycler is doing a batch build, I can still get the factory to do its own
    // batch build, and vice versa." One producer's batch must not close another's queue, nor
    // pause it: each pays and counts down on its own.
    Scenario scenario = queue_battle(90);
    scenario.spawns.push_back(Spawn{UnitKind::DeployedRecycler, Side::Player, 60, 45});
    Sim sim = Sim::create(scenario);
    const UnitId factory = factory_of(sim);
    UnitId recycler{};
    for (const Unit& unit : sim.units()) {
        if (unit.kind == UnitKind::DeployedRecycler) {
            recycler = unit.id;
        }
    }
    ASSERT_TRUE(recycler.valid());
    // Let the haulers fill the bank first, so that scrap is not what paces the two queues and
    // their countdowns can overlap.
    const auto cost = sim::spec_of(UnitKind::Scavenger).cost();
    ASSERT_TRUE(step_until(sim, kQueueLimit, [](const Sim& s) {
        return s.ore(Side::Player) >= 4 * cost;
    })) << "the bank never held four haulers' price";
    const UnitId first = last_id(sim);
    sim.enqueue(build(factory, UnitKind::Scavenger, 3));
    sim.enqueue(build(recycler, UnitKind::Scavenger, 4)); // another token, with the factory busy
    sim.enqueue(build(factory, UnitKind::Scavenger, 3));
    sim.enqueue(build(recycler, UnitKind::Scavenger, 4));
    ASSERT_EQ(sim.command_log().size(), 4U) << "neither producer's batch may refuse the other's";

    bool both_counting = false;
    for (int tick = 0; tick < 3 * kQueueLimit && built_since(sim, first).size() < 4; ++tick) {
        sim.step();
        both_counting
            = both_counting
              || (sim.find(factory)->queue.left > 0 && sim.find(recycler)->queue.left > 0);
    }
    const auto made = built_since(sim, first);
    ASSERT_EQ(made.size(), 4U) << "both batches finish";
    EXPECT_TRUE(both_counting) << "the two queues counted down in the same ticks";
    EXPECT_EQ(std::count_if(made.begin(), made.end(), [](const Unit* u) { return u->batch == 3; }),
              2);
    EXPECT_EQ(std::count_if(made.begin(), made.end(), [](const Unit* u) { return u->batch == 4; }),
              2);
}

TEST(BuildQueue, AProducerTakesAnotherKindOnceItsBatchIsDone) {
    Sim sim = Sim::create(queue_battle(90));
    const UnitId factory = factory_of(sim);
    const UnitId first = last_id(sim);
    sim.enqueue(build(factory, UnitKind::Scavenger, 2));
    sim.enqueue(build(factory, UnitKind::Tank, 2));
    ASSERT_EQ(sim.command_log().size(), 1U);
    ASSERT_TRUE(step_until(sim, 3 * kQueueLimit, [first, factory](const Sim& s) {
        return built_since(s, first).size() == 1 && s.find(factory)->queue.count == 0;
    }));
    sim.enqueue(build(factory, UnitKind::Tank, 2));
    EXPECT_EQ(sim.command_log().size(), 2U) << "an empty queue is open again, to anything";
}

TEST(BuildQueue, AUnitIsBuiltOnGroundBesideADeployedRecyclerNeverInsideItsFootprint) {
    Scenario scenario = queue_battle(30);
    scenario.spawns.push_back(Spawn{UnitKind::DeployedRecycler, Side::Player, 60, 45});
    Sim sim = Sim::create(scenario);
    UnitId producer{};
    for (const Unit& unit : sim.units()) {
        if (unit.kind == UnitKind::DeployedRecycler) {
            producer = unit.id;
        }
    }
    ASSERT_TRUE(producer.valid());
    const UnitId first = last_id(sim);
    sim.enqueue(build(producer, UnitKind::Scavenger));
    ASSERT_TRUE(step_until(sim, 2 * kQueueLimit, [first](const Sim& s) {
        return !built_since(s, first).empty();
    })) << "a deployed recycler is a producer too";
    const Unit& made = *built_since(sim, first).front();
    EXPECT_FALSE(sim::building_blocks(sim.units(), made.x.floor_int(), made.y.floor_int()))
        << "a unit is never spawned inside a building's footprint";
    // Measured from the building's CENTRE (a building's spawn tile is its north-west corner, and it
    // is 8 x 8 since round 19, L2: the centre is four tiles in from (60, 45)).
    EXPECT_LE(std::abs(made.x.floor_int() - sim.find(producer)->x.floor_int()),
              sim::kBuildSpawnRadiusTiles);
    EXPECT_LE(std::abs(made.y.floor_int() - sim.find(producer)->y.floor_int()),
              sim::kBuildSpawnRadiusTiles);
}

TEST(BuildQueue, AQueueThatNeverStartsHashesAsAnEmptyOneAndAQueuedEntryMovesTheHash) {
    Sim idle = Sim::create(queue_battle(5));
    Sim queued = Sim::create(queue_battle(5));
    const std::uint64_t at_start = idle.state_hash();
    EXPECT_EQ(queued.state_hash(), at_start);
    queued.enqueue(build(factory_of(queued), UnitKind::Scavenger, 3));
    queued.step();
    idle.step();
    EXPECT_NE(queued.state_hash(), idle.state_hash())
        << "a queued entry changes what the next tick does, so it is state";
}

TEST(BuildQueue, AReplayThatQueuesBuildsReproducesTickForTick) {
    constexpr int kReplayTicks = 6000; // long enough for the batch to finish and a lone to follow
    Sim live = Sim::create(queue_battle(40));
    const UnitId factory = factory_of(live);
    live.enqueue(build(factory, UnitKind::Scavenger, 4));
    live.enqueue(build(factory, UnitKind::Scavenger, 4));
    std::vector<std::uint64_t> hashes;
    bool lone_sent = false;
    for (int tick = 0; tick < kReplayTicks; ++tick) {
        if (!lone_sent && tick > 0 && live.find(factory)->queue.count == 0) {
            live.enqueue(build(factory, UnitKind::Scavenger)); // only once the batch is done
            lone_sent = true;
        }
        live.step();
        hashes.push_back(live.state_hash());
    }
    ASSERT_TRUE(lone_sent) << "the batch never finished, so the lone build was never taken";
    ASSERT_GT(live.units().size(), 4U) << "the live battle must have BUILT something to reproduce";

    sim::Replay replay;
    replay.seed = live.seed();
    replay.commands = live.command_log();
    const std::optional<sim::Replay> text = sim::parse(sim::to_text(replay), nullptr);
    ASSERT_TRUE(text.has_value()) << "a queued build must survive the replay text";
    if (!text.has_value()) {
        return; // the explicit guard the tidy rule asks for, after the assert above
    }
    ASSERT_EQ(text->commands.size(), 3U);

    Sim again = Sim::create(queue_battle(40));
    std::size_t next = 0;
    for (int tick = 0; tick < kReplayTicks; ++tick) {
        while (next < text->commands.size() && text->commands.at(next).tick == again.tick()) {
            again.enqueue(text->commands.at(next).order);
            ++next;
        }
        again.step();
        ASSERT_EQ(again.state_hash(), hashes.at(static_cast<std::size_t>(tick)))
            << "diverged at tick " << tick;
    }
}

// ------------------------------------------------------------------ SCAVENGE (no haul)
//
// (AR: the scavenger now has to be AT a pile to take it -- the trip tests at the end of this file;
// these keep the rest of the C2 rule: no carrying, no factory, the radar's range, the beat,
// orders.)
//
// Harri: "Scavengers don't need to bring scrap anywhere ... they just collect, and scrap magically
// appears in your stores. It's immediately available!" A scavenger takes scrap from inside its
// radar, standing where it is, and the bank is credited on the tick the piece leaves the ground.

namespace {

Fixed centre_of(int tile) {
    return Fixed::from_raw((static_cast<std::int32_t>(tile) << Fixed::kShift) + (Fixed::kOne / 2));
}

/// The row the rig lies on. Chosen because every tile from x = 40 to 81 on it is passable ground
/// for this seed: the sim settles scrap off a crater, and a piece that moved would make a
/// distance test measure the settling and not the radar (`rig` asserts none moved).
constexpr int kRigRow = 70;

/// One scavenger of `side` at tile (40, 70), a recycler beside it (so the war is not decided), NO
/// factory anywhere, and one piece of scrap per entry of `east`: that many tiles due east.
Scenario scavenge_rig(const std::vector<int>& east, Side side = Side::Player,
                      std::size_t scavengers = 1) {
    Scenario s;
    s.seed = kSeed;
    s.objectives = {};
    s.spawns.push_back(Spawn{UnitKind::Recycler, side, 34, kRigRow});
    for (std::size_t i = 0; i < scavengers; ++i) {
        s.spawns.push_back(Spawn{UnitKind::Scavenger, side, 40, kRigRow + static_cast<int>(i)});
    }
    for (const int tiles : east) {
        s.scrap.push_back(Scrap{centre_of(40 + tiles), centre_of(kRigRow)});
    }
    return s;
}

const Unit& the_scavenger(const Sim& sim) { return sim.units().at(1); }

/// The rig's sim, with the pieces checked to be exactly where the scenario put them.
Sim rig(const Scenario& scenario) {
    Sim sim = Sim::create(scenario);
    EXPECT_EQ(sim.scraps().size(), scenario.scrap.size());
    for (std::size_t i = 0; i < sim.scraps().size() && i < scenario.scrap.size(); ++i) {
        EXPECT_EQ(sim.scraps().at(i).x.raw, scenario.scrap.at(i).x.raw)
            << "piece " << i << " moved";
        EXPECT_EQ(sim.scraps().at(i).y.raw, scenario.scrap.at(i).y.raw)
            << "piece " << i << " moved";
    }
    return sim;
}

} // namespace

TEST(ScavengeInPlace, ScrapIsCreditedOnTheTickItLeavesTheGround) {
    Sim sim = rig(scavenge_rig({0}));
    ASSERT_EQ(sim.scraps().size(), 1U);
    ASSERT_EQ(sim.ore(Side::Player), 0);
    bool taken = false;
    for (int i = 0; i < protekt::sim::kScavengeIntervalTicks && !taken; ++i) {
        sim.step();
        taken = sim.scraps().empty();
    }
    ASSERT_TRUE(taken) << "an idle scavenger at a pile never took it";
    EXPECT_EQ(sim.ore(Side::Player), 1) << "the bank rises in the very step the piece goes: there "
                                           "is no trip, no load, no unload";
}

TEST(ScavengeInPlace, NoFactoryIsNeededAndNothingIsEverCarried) {
    // The rig has no factory at all. Under the old haul the load stayed aboard for ever.
    Sim sim = rig(scavenge_rig({5, 6, 7}));
    for (int i = 0; i < 20 * protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 3);
    EXPECT_TRUE(sim.scraps().empty());
}

TEST(ScavengeInPlace, WithNothingInItsRadarItStops) {
    // A unit stands on a tile's corner and a piece on a tile's centre, so a piece `n` tiles east is
    // n + 0.5 tiles away: the 40th is just past the 40-tile radar. Many intervals later the piece
    // is still there, the bank is still empty, and the scavenger has neither moved nor started
    // any search.
    Sim sim = rig(scavenge_rig({protekt::sim::kRadarRadiusTiles}));
    const auto x0 = the_scavenger(sim).x.raw;
    const auto y0 = the_scavenger(sim).y.raw;
    for (int i = 0; i < 10 * protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 0);
    EXPECT_EQ(sim.scraps().size(), 1U);
    EXPECT_EQ(the_scavenger(sim).x.raw, x0);
    EXPECT_EQ(the_scavenger(sim).y.raw, y0);
    EXPECT_EQ(the_scavenger(sim).stance, Stance::Idle);
}

TEST(ScavengeInPlace, ThePieceJustInsideTheRadarSendsItAndTheRangeIsTheRadars) {
    Sim sim = rig(scavenge_rig({protekt::sim::kRadarRadiusTiles - 1}));
    for (int i = 0; i < protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    EXPECT_EQ(the_scavenger(sim).stance, Stance::Fetch) << "39.5 tiles away is on a 40-tile radar";
    EXPECT_EQ(sim.ore(Side::Player), 0) << "seen is not taken: it has a drive ahead of it";
    static_assert(protekt::sim::radar_radius_tiles(UnitKind::Scavenger)
                  == protekt::sim::kRadarRadiusTiles);
    static_assert(protekt::sim::radar_radius_tiles(UnitKind::Scout)
                  == protekt::sim::kScoutRadarRadiusTiles);
}

TEST(ScavengeInPlace, UnderAnOrderItDoesNotCollectAndStopStartsItAgain) {
    // Hold (GuardAt its own spot) is an order: the scrap is in range and is left alone. `3` is a
    // Stop, which returns it to scavenging (a trip to the pile).
    Sim sim = rig(scavenge_rig({5}));
    const UnitId id = the_scavenger(sim).id;
    sim.enqueue(
        Order{id, protekt::sim::orders::GuardAt{the_scavenger(sim).x, the_scavenger(sim).y}});
    for (int i = 0; i < 3 * protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 0) << "a held scavenger takes nothing";
    EXPECT_EQ(sim.scraps().size(), 1U);
    sim.enqueue(Order{id, protekt::sim::orders::Stop{}});
    for (int i = 0; i < 20 * protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    // The one piece it took, plus the passive trickle's one beat (G3: tick 600 of these 690).
    EXPECT_EQ(sim.scraps().size(), 0U) << "Stop sends it back to scavenging";
    EXPECT_EQ(sim.ore(Side::Player), 1 + 1);
}

TEST(ScavengeInPlace, EachScavengerTakesOneAnIntervalSoMoreScavengersAreFaster) {
    const std::vector<int> ample{3, 4, 5, 6, 7, 8, 9, 10};
    Sim one = rig(scavenge_rig(ample, Side::Player, 1));
    Sim three = rig(scavenge_rig(ample, Side::Player, 3));
    for (int i = 0; i < 12 * protekt::sim::kScavengeIntervalTicks; ++i) {
        one.step();
        three.step();
    }
    EXPECT_GE(one.ore(Side::Player), 1);
    EXPECT_GT(three.ore(Side::Player), one.ore(Side::Player));
}

TEST(ScavengeInPlace, ItTakesTheNearestPieceAndCreditsItsOwnSide) {
    Sim sim = rig(scavenge_rig({20, 5}, Side::Enemy));
    for (int i = 0; i < 60 * protekt::sim::kTicksPerSecond && sim.ore(Side::Enemy) < 1; ++i) {
        sim.step();
    }
    ASSERT_EQ(sim.scraps().size(), 1U);
    EXPECT_EQ(sim.scraps().front().x.raw, centre_of(60).raw) << "the nearer piece went first";
    EXPECT_EQ(sim.ore(Side::Enemy), 1);
    EXPECT_EQ(sim.ore(Side::Player), 0);
}

// ---- THE TRIP (AR) ----------------------------------------------------------------------------
// Litter is collected BY A TRIP: the scavenger drives to a pile and only the pile it is standing at
// is taken (Harri: "it has to actually go to the spot where the scraps are... They shouldn't just
// magically disappear"). The rig is `scavenge_rig`'s: scavenger at tile (40, 70), piles due east.

namespace {

constexpr std::int64_t kTripReach = protekt::sim::kScavengeCollectRadiusRaw;

std::int64_t gap_to(const Unit& unit, const Scrap& piece) {
    const std::int64_t dx = static_cast<std::int64_t>(unit.x.raw) - piece.x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(unit.y.raw) - piece.y.raw;
    return (dx * dx) + (dy * dy);
}

} // namespace

TEST(ScavengeTrip, APileItIsNotAtIsNotTakenWhereverItStandsInItsRadar) {
    Sim sim = rig(scavenge_rig({10}));
    const Scrap piece = sim.scraps().front();
    ASSERT_GT(gap_to(the_scavenger(sim), piece), kTripReach * kTripReach);
    // One full beat and a little more: long enough for the old rule to have taken it (the pile is
    // ten tiles off) and far too short to cross ten tiles at the scavenger's speed.
    for (int i = 0; i < protekt::sim::kScavengeIntervalTicks + 5; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 0) << "ten tiles off is not where the pile is";
    EXPECT_EQ(sim.scraps().size(), 1U) << "the pile is still on the ground";
}

TEST(ScavengeTrip, APileItIsStandingAtIsTakenWhereItStands) {
    Sim sim = rig(scavenge_rig({0}));
    const auto x0 = the_scavenger(sim).x.raw;
    const auto y0 = the_scavenger(sim).y.raw;
    for (int i = 0; i < protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 1) << "already there: nothing to travel";
    EXPECT_TRUE(sim.scraps().empty());
    EXPECT_EQ(the_scavenger(sim).x.raw, x0);
    EXPECT_EQ(the_scavenger(sim).y.raw, y0);
    EXPECT_EQ(the_scavenger(sim).stance, Stance::Idle);
}

TEST(ScavengeTrip, APileOutOfReachIsDrivenToAndOnlyThenTakenAndCounted) {
    Sim sim = rig(scavenge_rig({10}));
    const Scrap piece = sim.scraps().front();
    const auto x0 = the_scavenger(sim).x.raw;
    bool took = false;
    for (int i = 0; i < 60 * protekt::sim::kTicksPerSecond && !took; ++i) {
        sim.step();
        took = sim.ore(Side::Player) == 1;
        if (took) {
            EXPECT_LE(gap_to(the_scavenger(sim), piece), kTripReach * kTripReach)
                << "the pile went while the scavenger was not at it";
        }
    }
    ASSERT_TRUE(took) << "it never made the trip";
    EXPECT_GT(the_scavenger(sim).x.raw, x0) << "it drove east to the pile";
    EXPECT_TRUE(sim.scraps().empty());
    EXPECT_EQ(sim.collected(Side::Player), 1U);
    EXPECT_EQ(the_scavenger(sim).stance, Stance::Idle) << "the errand ends with the pickup";
}

TEST(ScavengeTrip, ItGoesToTheNearestPileFirstThenOnToTheNext) {
    // Two piles, the farther one listed first: the trip is to the NEAREST, and after it the next.
    Sim sim = rig(scavenge_rig({20, 6}));
    const Scrap far_pile = sim.scraps().at(0);
    const Scrap near_pile = sim.scraps().at(1);
    bool first = false;
    for (int i = 0; i < 60 * protekt::sim::kTicksPerSecond && !first; ++i) {
        sim.step();
        first = sim.ore(Side::Player) == 1;
    }
    ASSERT_TRUE(first);
    ASSERT_EQ(sim.scraps().size(), 1U);
    EXPECT_EQ(sim.scraps().front().x.raw, far_pile.x.raw) << "the near one went first";
    EXPECT_LE(gap_to(the_scavenger(sim), near_pile), kTripReach * kTripReach);
    bool second = false;
    for (int i = 0; i < 120 * protekt::sim::kTicksPerSecond && !second; ++i) {
        sim.step();
        second = sim.ore(Side::Player) == 2;
    }
    EXPECT_TRUE(second) << "then it went on to the far one";
    EXPECT_LE(gap_to(the_scavenger(sim), far_pile), kTripReach * kTripReach);
}

TEST(ScavengeTrip, ItIsOnTheRoadBetweenPilesAndCarriesOnFromOneToTheNext) {
    Sim sim = rig(scavenge_rig({12, 16}));
    for (int i = 0; i < 2 * protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    EXPECT_EQ(the_scavenger(sim).stance, Stance::Fetch) << "on its way to the nearer pile";
    EXPECT_EQ(sim.ore(Side::Player), 0);
    for (int i = 0; i < 120 * protekt::sim::kTicksPerSecond && sim.ore(Side::Player) < 2; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 2);
}

TEST(ScavengeTrip, ADeployedScavengerAtAPoolIsUntouchedAndLitterNearItIsNotFetchedByIt) {
    // A scavenger already deployed on a pool earns by the pool's own beat and goes nowhere: a pile
    // lying near it stays where it lies (a deployed scavenger is not a mobile scavenger).
    Scenario s = scavenge_rig({3});
    s.pools = {protekt::sim::Pool{40, kRigRow}};
    s.spawns.at(1).kind = UnitKind::DeployedScavenger;
    Sim sim = rig(s);
    for (int i = 0; i < 10 * protekt::sim::kTicksPerSecond; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.scraps().size(), 1U) << "a deployed scavenger does not collect litter";
    EXPECT_GE(sim.ore(Side::Player), 1) << "the pool still draws in";
    EXPECT_EQ(the_scavenger(sim).kind, UnitKind::DeployedScavenger);
}

TEST(ScavengeTrip, TheEnemyAiDoesNotStallItsScavengerOnTheTripAndStillBanksEveryPile) {
    // The real UtilityCommander thinks for the enemy every tick (as the game does) while its
    // scavenger drives to and takes four piles. The AI orders nothing that cancels the trip, and
    // the scavenger neither deadlocks at a pile nor leaves one behind.
    Sim sim = rig(scavenge_rig({6, 8, 10, 12}, Side::Enemy));
    protekt::ai::UtilityCommander ai;
    std::uint32_t last_change = 0;
    int last_ore = 0;
    for (std::uint32_t i = 0; i < 90 * protekt::sim::kTicksPerSecond && !sim.scraps().empty();
         ++i) {
        std::vector<Order> orders;
        ai.think(protekt::sim::observe(sim, Side::Enemy), orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
        if (sim.ore(Side::Enemy) != last_ore) {
            last_ore = sim.ore(Side::Enemy);
            last_change = i;
        }
        // Never idle for long with litter in sight: a stall would show as a long silence.
        ASSERT_LT(i - last_change, 20U * protekt::sim::kTicksPerSecond)
            << "the AI's scavenger stalled";
    }
    EXPECT_TRUE(sim.scraps().empty());
    EXPECT_EQ(sim.ore(Side::Enemy), 4);
}

// ---------------------------------------------------------------------------------------------
// THE SCAVENGERS SPREAD OUT (round 15, E): an idle scavenger takes the nearest pile that no peer of
// its side is already fetching; with every pile claimed it takes the nearest anyway.
// ---------------------------------------------------------------------------------------------
namespace {

/// `n` scavengers of `side` at (40, 70..), piles due east on row 70 at the given distances.
/// (Unit 0 is the recycler; the scavengers are units 1..n.)
Scenario spread_rig(const std::vector<int>& east, std::size_t n) {
    return scavenge_rig(east, Side::Player, n);
}

struct Pick {
    std::uint32_t unit;
    std::int32_t x;
    std::int32_t y;
    bool operator==(const Pick&) const = default;
};

/// What every Fetching scavenger of `side` is committed to, in unit order, after `ticks`.
std::vector<Pick> destinations(Sim& sim, int ticks, Side side = Side::Player) {
    for (int i = 0; i < ticks; ++i) {
        sim.step();
    }
    std::vector<Pick> out;
    for (const Unit& u : sim.units()) {
        if (u.kind == UnitKind::Scavenger && u.side == side && u.stance == Stance::Fetch) {
            out.push_back(Pick{u.id.value, u.guard_x.raw, u.guard_y.raw});
        }
    }
    return out;
}

} // namespace

TEST(ScavengerSpread, ThreeScavengersOnThreePilesCommitToThreeDifferentPiles) {
    Sim sim = rig(spread_rig({6, 9, 12}, 3));
    const std::vector<Pick> picks = destinations(sim, 2 * protekt::sim::kScavengeIntervalTicks);
    ASSERT_EQ(picks.size(), 3U) << "all three are on a trip";
    for (std::size_t a = 0; a < picks.size(); ++a) {
        for (std::size_t b = a + 1; b < picks.size(); ++b) {
            EXPECT_FALSE(picks.at(a).x == picks.at(b).x && picks.at(a).y == picks.at(b).y)
                << "scavengers " << picks.at(a).unit << " and " << picks.at(b).unit
                << " were sent to the same pile";
        }
    }
}

TEST(ScavengerSpread, TheFirstToCommitTakesTheNearestAndTheNextTheNextNearest) {
    Sim sim = rig(spread_rig({12, 6, 9}, 3));
    const std::vector<Pick> picks = destinations(sim, 2 * protekt::sim::kScavengeIntervalTicks);
    ASSERT_EQ(picks.size(), 3U);
    std::vector<std::int32_t> xs;
    xs.reserve(picks.size());
    for (const Pick& p : picks) {
        xs.push_back(p.x);
    }
    std::sort(xs.begin(), xs.end());
    EXPECT_EQ(xs.at(0), centre_of(46).raw);
    EXPECT_EQ(xs.at(1), centre_of(49).raw);
    EXPECT_EQ(xs.at(2), centre_of(52).raw);
}

TEST(ScavengerSpread, TheAssignmentIsBitForBitTheSameOnTwoRuns) {
    Sim a = rig(spread_rig({6, 9, 12}, 3));
    Sim b = rig(spread_rig({6, 9, 12}, 3));
    const std::vector<Pick> pa = destinations(a, 3 * protekt::sim::kScavengeIntervalTicks);
    const std::vector<Pick> pb = destinations(b, 3 * protekt::sim::kScavengeIntervalTicks);
    EXPECT_FALSE(pa.empty());
    EXPECT_EQ(pa, pb);
    EXPECT_EQ(a.state_hash(), b.state_hash());
}

TEST(ScavengerSpread, ALoneScavengerStillTakesTheNearestPile) {
    Sim sim = rig(spread_rig({12, 6, 9}, 1));
    const std::vector<Pick> picks = destinations(sim, 2 * protekt::sim::kScavengeIntervalTicks);
    ASSERT_EQ(picks.size(), 1U);
    EXPECT_EQ(picks.front().x, centre_of(46).raw);
}

TEST(ScavengerSpread, WithMoreScavengersThanPilesNobodyStandsIdle) {
    Sim sim = rig(spread_rig({6, 9}, 3));
    const std::vector<Pick> picks = destinations(sim, 2 * protekt::sim::kScavengeIntervalTicks);
    EXPECT_EQ(picks.size(), 3U) << "the third takes the nearest anyway";
    const auto on_nearest = std::count_if(picks.begin(), picks.end(),
                                          [](const Pick& p) { return p.x == centre_of(46).raw; });
    EXPECT_GE(on_nearest, 1);
}

TEST(ScavengerSpread, AnEnemyScavengersErrandDoesNotSteerThePlayersMachine) {
    // One piece, six tiles off. An enemy scavenger standing beside the player's commits to it
    // first or second; the player's must take it all the same, and two further piles must not
    // matter: with the enemy's claim ignored, the player's takes the NEAREST (46), not the next.
    Scenario s = scavenge_rig({6, 9}, Side::Player, 1);
    s.spawns.push_back(Spawn{UnitKind::Recycler, Side::Enemy, 34, kRigRow + 4});
    s.spawns.push_back(Spawn{UnitKind::Scavenger, Side::Enemy, 40, kRigRow + 1});
    Sim sim = rig(s);
    for (int i = 0; i < 2 * protekt::sim::kScavengeIntervalTicks; ++i) {
        sim.step();
    }
    const Unit* mine = nullptr;
    const Unit* theirs = nullptr;
    for (const Unit& u : sim.units()) {
        if (u.kind == UnitKind::Scavenger) {
            (u.side == Side::Player ? mine : theirs) = &u;
        }
    }
    ASSERT_NE(mine, nullptr);
    ASSERT_NE(theirs, nullptr);
    ASSERT_EQ(theirs->stance, Stance::Fetch);
    ASSERT_EQ(mine->stance, Stance::Fetch);
    EXPECT_EQ(mine->guard_x.raw, centre_of(46).raw) << "the enemy's claim steered the player";
    EXPECT_EQ(theirs->guard_x.raw, centre_of(46).raw) << "and each side takes its own nearest";
}

TEST(ScavengerSpread, APilesClaimDiesWithTheFetchThatHeldIt) {
    // Two scavengers, two piles. The first commits to the nearer (52), the second to 49. Order
    // the first away: its Fetch is gone, so 52 is free again, and the Stop that sets it
    // scavenging again takes 52 once more, not 56.
    Sim sim = rig(spread_rig({12, 16}, 2));
    const std::vector<Pick> before = destinations(sim, 2 * protekt::sim::kScavengeIntervalTicks);
    ASSERT_EQ(before.size(), 2U);
    const auto first_it = std::find_if(before.begin(), before.end(),
                                       [](const Pick& p) { return p.x == centre_of(52).raw; });
    ASSERT_NE(first_it, before.end());
    const UnitId holder{first_it->unit};
    sim.enqueue(Order{holder, protekt::sim::orders::MoveTo{centre_of(38), centre_of(kRigRow)}});
    sim.step();
    for (const Unit& u : sim.units()) {
        if (u.id == holder) {
            ASSERT_NE(u.stance, Stance::Fetch) << "the order replaced the Fetch";
        }
    }
    sim.enqueue(Order{holder, protekt::sim::orders::Stop{}});
    const std::vector<Pick> after = destinations(sim, 2 * protekt::sim::kScavengeIntervalTicks);
    const auto again = std::find_if(after.begin(), after.end(),
                                    [&](const Pick& p) { return p.unit == holder.value; });
    ASSERT_NE(again, after.end());
    EXPECT_EQ(again->x, centre_of(52).raw) << "the freed pile is the nearest and is free";
}

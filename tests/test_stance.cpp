// G124: THE STANCE TABLE -- what a unit does with what it KNOWS, as a row of three closed columns
// (protekt-plan/SCRIPT-LANGUAGE.md, ruled 2026-12-18). This slice builds the table and the rows
// that need no return leg:
//
//     stand = weapons_range / stay     / never        <- the game as it was, and the default
//     hunt  = always        / approach / never
//     seek  = radar         / approach / radar_clear
//
// HIS ACCEPTANCE: a group set to `seek` goes after a contact its own radar found and stops when the
// radar is clear; a group set to `hunt` marches at his base without being provoked; and with no
// stance in the file nothing has changed at all.
//
// The sim tests stand on LEVEL GROUND (no hill hides anything, nothing rolls), and the prey is a
// SCAVENGER (unarmed), so every shot is the posture unit's and no return fire muddies a count.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRow = 128; ///< every rig stands on this row of the level map

[[nodiscard]] Spawn at(UnitKind kind, Side side, int x, Posture posture = Posture::Stand) {
    Spawn spawn{kind, side, x, kRow};
    spawn.posture = posture;
    return spawn;
}

[[nodiscard]] Sim build(std::vector<Spawn> spawns, bool sight = false,
                        std::array<std::array<int, 2>, 2> bases = {}) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.sight = sight;
    scenario.bases = bases;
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

[[nodiscard]] bool fired(const Sim& sim, UnitId who) {
    return std::any_of(sim.shots().begin(), sim.shots().end(),
                       [who](const Sim::Shot& shot) { return shot.shooter == who; });
}

[[nodiscard]] bool alive(const Sim& sim, UnitId id) {
    const Unit* unit = sim.find(id);
    return unit != nullptr && unit->alive;
}

// --- THE TABLE ----------------------------------------------------------------------------------

TEST(Stance, TheTableHoldsTheThreeRowsOfThisSliceAsTheRulingWritesThem) {
    ASSERT_GE(kPostures.size(), 3U); // G125 adds four more after these (test_return_leg.cpp)
    const PostureRow& stand = posture_row(Posture::Stand);
    EXPECT_EQ(stand.name, "stand");
    EXPECT_EQ(stand.trigger, Trigger::WeaponsRange);
    EXPECT_EQ(stand.movement, Movement::Stay);
    EXPECT_EQ(stand.returns_on, ReturnsOn::Never);
    const PostureRow& hunt = posture_row(Posture::Hunt);
    EXPECT_EQ(hunt.name, "hunt");
    EXPECT_EQ(hunt.trigger, Trigger::Always);
    EXPECT_EQ(hunt.movement, Movement::Approach);
    EXPECT_EQ(hunt.returns_on, ReturnsOn::Never);
    const PostureRow& seek = posture_row(Posture::Seek);
    EXPECT_EQ(seek.name, "seek");
    EXPECT_EQ(seek.trigger, Trigger::Radar);
    EXPECT_EQ(seek.movement, Movement::Approach);
    EXPECT_EQ(seek.returns_on, ReturnsOn::RadarClear);
    EXPECT_EQ(posture_named("seek"), Posture::Seek);
    EXPECT_FALSE(posture_named("ambush").has_value()) << "not a row";
}

TEST(Stance, TheDefaultIsStandForAUnitASpawnAndAView) {
    EXPECT_EQ(Unit{}.posture, Posture::Stand);
    EXPECT_FALSE(Spawn{}.posture.has_value()) << "nobody wrote one: its kind's (G165)";
    EXPECT_EQ(default_posture(UnitKind::Tank), Posture::Stand);
    EXPECT_EQ(UnitView{}.posture, Posture::Stand);
    EXPECT_FALSE(posture_governs(UnitKind::Tank, Posture::Stand));
    EXPECT_TRUE(posture_governs(UnitKind::Tank, Posture::Seek));
    // A gun on wheels moves for a stance, and (G166) a worker that has work to go after, on the
    // rows that send it there. Nothing else does.
    EXPECT_TRUE(posture_governs(UnitKind::Scavenger, Posture::Hunt));
    EXPECT_TRUE(posture_governs(UnitKind::ServiceTruck, Posture::Seek));
    EXPECT_TRUE(posture_governs(UnitKind::Scavenger, Posture::Defend));    // G167
    EXPECT_TRUE(posture_governs(UnitKind::Scavenger, Posture::Retaliate)); // G168: it works on
    EXPECT_FALSE(posture_governs(UnitKind::DeployedScavenger, Posture::Hunt));
    EXPECT_FALSE(posture_governs(UnitKind::Tug, Posture::Hunt));
    EXPECT_FALSE(posture_governs(UnitKind::Recycler, Posture::Hunt));
    EXPECT_FALSE(posture_governs(UnitKind::Factory, Posture::Hunt));
}

// --- STAND --------------------------------------------------------------------------------------

TEST(Stance, StandFiresAtWhatItsWeaponReachesButNeverMoves) {
    world::ScopedGround level(testing::level_ground());
    // One scavenger in reach (6 tiles) and one on its radar but out of reach (30): a stand tank
    // shoots the first and goes after neither.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Stand),
                     at(UnitKind::Scavenger, Side::Enemy, 66),
                     at(UnitKind::Scavenger, Side::Enemy, 90)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const Fixed x0 = sim.find(tank)->x;
    const Fixed y0 = sim.find(tank)->y;
    bool shot = false;
    for (int t = 0; t < 600; ++t) {
        sim.step();
        shot = shot || fired(sim, tank);
        ASSERT_EQ(sim.find(tank)->x.raw, x0.raw) << "a stand tank moved, tick " << t;
        ASSERT_EQ(sim.find(tank)->y.raw, y0.raw) << "a stand tank moved, tick " << t;
    }
    EXPECT_TRUE(shot) << "a stand tank did not fire at what its weapon reached";
    EXPECT_EQ(sim.find(tank)->stance, Stance::Idle);
}

// --- SEEK ---------------------------------------------------------------------------------------

// G125: "stops when the radar is clear" became "walks back to its post": the walk home G124 left
// for the return leg (`posture.hpp`), and the ruling's "when nothing is left on the radar, it
// returns".
TEST(Stance, SeekClosesOnWhatItsOwnRadarSeesAndGoesBackWhenTheRadarIsClear) {
    world::ScopedGround level(testing::level_ground());
    // The scavenger is 30 tiles off: inside the tank's own radar (40), outside its gun (12).
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Scavenger, Side::Enemy, 90)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const Fixed x0 = sim.find(tank)->x;
    int moved_at = -1;
    int first_shot = -1;
    int killed_at = -1;
    for (int t = 0; t < 3000 && killed_at < 0; ++t) {
        sim.step();
        if (moved_at < 0 && sim.find(tank)->x.raw != x0.raw) {
            moved_at = t;
        }
        if (first_shot < 0 && fired(sim, tank)) {
            first_shot = t;
        }
        if (!alive(sim, prey)) {
            killed_at = t;
        }
    }
    // It moves within one beat of the start (the posture's beat is the gun's, 15 ticks).
    ASSERT_GE(moved_at, 0) << "a seek tank never moved toward a contact on its own radar";
    EXPECT_LE(moved_at, kThinkBeatTicks);
    // 30 tiles less a 12-tile reach is 18 tiles at 0.2 a tick: some 90 ticks of driving.
    ASSERT_GE(first_shot, 0) << "it closed but never fired";
    EXPECT_LE(first_shot, 200);
    ASSERT_GE(killed_at, 0) << "the scavenger outlived the rig";
    // THE RADAR IS CLEAR: within two beats of the kill it is on its way home (G125), and within
    // some 300 ticks it stands at its post holding no errand.
    for (int t = 0; t < 2 * kThinkBeatTicks; ++t) {
        sim.step();
    }
    EXPECT_EQ(sim.find(tank)->posture_leg, PostureLeg::Return);
    for (int t = 0; t < 300; ++t) {
        sim.step();
    }
    const Unit& after = *sim.find(tank);
    EXPECT_EQ(after.stance, Stance::Idle);
    EXPECT_EQ(after.posture_leg, PostureLeg::Free);
    EXPECT_LE(std::abs(after.x.raw - x0.raw), Fixed::kOne) << "it did not go back to its post";
    const Fixed stop_x = after.x;
    const Fixed stop_y = after.y;
    for (int t = 0; t < 600; ++t) {
        sim.step();
    }
    EXPECT_EQ(sim.find(tank)->x.raw, stop_x.raw) << "it went on after the radar was clear";
    EXPECT_EQ(sim.find(tank)->y.raw, stop_y.raw);
}

TEST(Stance, SeekFollowsTheLastSightingWhileTheTargetStaysSeen) {
    world::ScopedGround level(testing::level_ground());
    // The scavenger drives away east, slower than the tank: the sighting the tank walks to must
    // move with it, beyond where it first was.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Scavenger, Side::Enemy, 92)});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const std::int32_t first = sim.find(prey)->x.floor_int();
    sim.enqueue(Order{prey, orders::MoveTo{Fixed::from_int(200), Fixed::from_int(kRow)}});
    int furthest_goal = 0;
    for (int t = 0; t < 300; ++t) {
        sim.step();
        if (sim.find(tank)->stance == Stance::MoveTo) {
            furthest_goal = std::max(furthest_goal, sim.find(tank)->guard_x.floor_int());
        }
    }
    EXPECT_GT(furthest_goal, first + 4) << "the sighting was not updated as the target moved";
}

TEST(Stance, SeekDoesNotActOnAContactOnlyAFriendsRadarSees) {
    world::ScopedGround level(testing::level_ground());
    // The side KNOWS the scavenger (the friend's radar reaches it, fog on), but it is 80 tiles from
    // the seek tank, twice its own radar: one scout's contact must not wake every tank.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 40, Posture::Seek),
                     at(UnitKind::Tank, Side::Player, 100, Posture::Stand),
                     at(UnitKind::Scavenger, Side::Enemy, 120)},
                    true);
    const UnitId seeker = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const Fixed x0 = sim.find(seeker)->x;
    for (int t = 0; t < 300; ++t) {
        sim.step();
        ASSERT_EQ(sim.find(seeker)->x.raw, x0.raw)
            << "it acted on its side's knowledge, tick " << t;
    }
    EXPECT_EQ(sim.sighting(Side::Player, prey).sight, Sight::Seen)
        << "the rig is wrong: the side must know the contact for the refusal to mean anything";
    EXPECT_FALSE(on_own_radar(*sim.find(seeker), *sim.find(prey), kSeed));
}

TEST(Stance, AnOrderOutranksAStanceForGood) {
    world::ScopedGround level(testing::level_ground());
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Scavenger, Side::Enemy, 90)});
    const UnitId tank = nth(sim, Side::Player, 0);
    sim.enqueue(Order{tank, orders::Stop{}});
    const Fixed x0 = sim.find(tank)->x;
    for (int t = 0; t < 300; ++t) {
        sim.step();
        ASSERT_EQ(sim.find(tank)->x.raw, x0.raw) << "the stance overrode a Stop, tick " << t;
    }
    EXPECT_EQ(sim.find(tank)->posture_leg, PostureLeg::Ordered);
    // The trigger is not such an order: a FocusFire leaves the stance its unit's.
    Sim other = build({at(UnitKind::Tank, Side::Player, 60, Posture::Seek),
                       at(UnitKind::Scavenger, Side::Enemy, 90)});
    const UnitId gun = nth(other, Side::Player, 0);
    other.enqueue(Order{gun, orders::FocusFire{nth(other, Side::Enemy, 0)}});
    for (int t = 0; t < 60; ++t) {
        other.step();
    }
    EXPECT_NE(other.find(gun)->posture_leg, PostureLeg::Ordered);
    EXPECT_NE(other.find(gun)->x.raw, x0.raw);
}

// --- HUNT ---------------------------------------------------------------------------------------

TEST(Stance, HuntMarchesAtTheEnemyBaseWithNothingSightedAndEngagesOnTheWay) {
    world::ScopedGround level(testing::level_ground());
    // Nothing is on the tank's radar at the start (the scavenger is 110 tiles off), and nothing
    // has hurt it. The enemy base is at x 220.
    Sim sim = build({at(UnitKind::Tank, Side::Player, 40, Posture::Hunt),
                     at(UnitKind::Scavenger, Side::Enemy, 150)},
                    false, {{{40, kRow}, {220, kRow}}});
    const UnitId tank = nth(sim, Side::Player, 0);
    const UnitId prey = nth(sim, Side::Enemy, 0);
    const Fixed x0 = sim.find(tank)->x;
    int moved_at = -1;
    int first_shot = -1;
    int killed_at = -1;
    for (int t = 0; t < 4000; ++t) {
        sim.step();
        if (moved_at < 0 && sim.find(tank)->x.raw > x0.raw) {
            moved_at = t;
        }
        if (first_shot < 0 && fired(sim, tank)) {
            first_shot = t;
        }
        if (killed_at < 0 && !alive(sim, prey)) {
            killed_at = t;
        }
    }
    ASSERT_GE(moved_at, 0) << "a hunt tank waited";
    EXPECT_LE(moved_at, kThinkBeatTicks) << "it waited for something before it went";
    ASSERT_GE(first_shot, 0) << "it met the scavenger on the way and did not engage it";
    EXPECT_GE(killed_at, 0) << "it engaged and did not finish the scavenger";
    // It never returns: it is at the enemy base, not at home or where it fought.
    EXPECT_GE(sim.find(tank)->x.floor_int(), 220 - kPostureArriveTiles - 1);
}

// --- THE FILE -----------------------------------------------------------------------------------

using app::load_scenario_data;
using app::ScenarioParse;

constexpr const char* kSides = R"([[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[alien.group]]
kind = "tank"
count = 2
dx = 8
dy = 2
)";

TEST(StanceFile, NoStanceAnywhereIsStandForEveryUnit) {
    const ScenarioParse parse = load_scenario_data(kSides);
    ASSERT_TRUE(parse.ok) << parse.error;
    const Scenario scenario = skirmish(kSeed, parse.data);
    for (const Spawn& spawn : scenario.spawns) {
        EXPECT_EQ(spawn.posture, Posture::Stand);
    }
    EXPECT_FALSE(scenario.postures.at(0).has_value());
    EXPECT_FALSE(scenario.postures.at(1).has_value());
    const Sim sim = Sim::create(scenario);
    for (const Unit& unit : sim.units()) {
        EXPECT_EQ(unit.posture, Posture::Stand);
    }
}

TEST(StanceFile, AGroupsStanceOutranksItsSidesAndTheOtherSideIsUntouched) {
    const std::string text = std::string("[alien]\nstance = \"hunt\"\n\n") + R"([[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2
stance = "seek"

[[alien.group]]
kind = "rocket_tank"
count = 1
dx = 6
dy = 2
)";
    const ScenarioParse parse = load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    const Scenario scenario = skirmish(kSeed, parse.data);
    std::vector<Posture> alien;
    for (const Spawn& spawn : scenario.spawns) {
        if (spawn.side == Side::Player) {
            EXPECT_EQ(spawn.posture, Posture::Stand);
        } else {
            alien.push_back(spawn.posture.value_or(Posture::Stand));
        }
    }
    ASSERT_EQ(alien.size(), 2U);
    EXPECT_EQ(alien.at(0), Posture::Seek) << "the group's stance";
    EXPECT_EQ(alien.at(1), Posture::Hunt) << "the side's stance, for a group that names none";
    EXPECT_EQ(scenario.postures.at(1), Posture::Hunt) << "what the alien factory makes";
    // And the unit the sim makes from the spawn carries it.
    const Sim sim = Sim::create(scenario);
    EXPECT_EQ(sim.find(nth(sim, Side::Enemy, 0))->posture, Posture::Seek);
}

TEST(StanceFile, AValueThatIsNotARowIsRefusedNamingTheTable) {
    for (const std::string& table : {std::string("[alien]\nstance = \"charge\"\n\n"),
                                     std::string("[human]\nstance = \"ambush\"\n\n")}) {
        const ScenarioParse parse = load_scenario_data(table + kSides);
        ASSERT_FALSE(parse.ok) << table;
        EXPECT_NE(parse.error.find("line 2"), std::string::npos) << parse.error;
        for (const PostureRow& row : kPostures) {
            EXPECT_NE(parse.error.find(std::string(row.name)), std::string::npos)
                << "the refusal does not name '" << row.name << "': " << parse.error;
        }
    }
    // Bare, not quoted: refused the same way.
    const ScenarioParse bare = load_scenario_data(std::string(kSides) + "stance = seek\n");
    ASSERT_FALSE(bare.ok);
    EXPECT_NE(bare.error.find(app::stance_names()), std::string::npos) << bare.error;
}

TEST(StanceFile, TheTemplatePrintsTheKeyAndTheTableAndStillParses) {
    const std::string text = app::scenario_template();
    EXPECT_NE(text.find("\nstance = \"stand\"\n"), std::string::npos) << "[alien]/[human]";
    EXPECT_NE(text.find("# stance = \"seek\"\n"), std::string::npos) << "the side's own groups";
    // The template folds its comments: read past the fold, wherever a row's words put it.
    std::string flat;
    std::istringstream words(text);
    for (std::string word; words >> word;) {
        if (word != "#") {
            flat += word + " ";
        }
    }
    for (const PostureRow& row : kPostures) {
        EXPECT_NE(flat.find("\"" + std::string(row.name) + "\" ("), std::string::npos) << row.name;
    }
    EXPECT_NE(flat.find("radar / approach / radar_clear"), std::string::npos);
    const ScenarioParse parse = load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
}

TEST(StanceFile, TheHelpTableIsReadOffTheSameRows) {
    const std::string help = app::stance_help("  ");
    for (const PostureRow& row : kPostures) {
        EXPECT_NE(help.find("  " + std::string(row.name) + " "), std::string::npos) << row.name;
        EXPECT_NE(help.find(std::string(row.what)), std::string::npos) << row.name;
    }
    EXPECT_EQ(app::stance_names(),
              "stand, hunt, seek, leash, retaliate, defend, withdraw and bolt");
}

// --- HIS ACCEPTANCE, through the scripted commander --------------------------------------------

/// The alien side's tanks' mean tile distance (Manhattan) to the human base after `ticks`, the
/// alien commander scripted (one wave far in the future, so it is the SCRIPTED commander's rules
/// that run: unwaved combatants guard home).
[[nodiscard]] int alien_tanks_to_human_base(const std::string& alien_table, int ticks) {
    const std::string text = alien_table + kSides + R"(
[script]

[script.points]
far = [128, 128]

[[script.waves]]
name = "later"
at = 20000
to = "far"
units = ["tank"]
)";
    const ScenarioParse parse = load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    ScenarioData data = parse.data;
    EXPECT_TRUE(choose_script(data, false).empty());
    const Scenario scenario = skirmish(kSeed, data);
    Sim sim = Sim::create(scenario);
    ai::ScriptedCommander enemy;
    enemy.set_script(data.script, observe(sim, Side::Enemy));
    for (int t = 0; t < ticks; ++t) {
        std::vector<Order> orders;
        enemy.think(observe(sim, Side::Enemy), orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
    }
    const int hx = scenario.bases.at(0).at(0);
    const int hy = scenario.bases.at(0).at(1);
    int total = 0;
    int count = 0;
    for (const Unit& unit : sim.units()) {
        if (unit.side == Side::Enemy && unit.kind == UnitKind::Tank && unit.alive) {
            total += std::abs(unit.x.floor_int() - hx) + std::abs(unit.y.floor_int() - hy);
            ++count;
        }
    }
    return count == 0 ? -1 : total / count;
}

TEST(StanceAcceptance, AHuntSideMarchesAtHisBaseWithoutBeingProvoked) {
    const int at_start = alien_tanks_to_human_base("", 0);
    const int stand = alien_tanks_to_human_base("", 1500);
    const int hunt = alien_tanks_to_human_base("[alien]\nstance = \"hunt\"\n\n", 1500);
    ASSERT_GT(at_start, 100) << "the rig: the bases must be far apart";
    EXPECT_GT(stand, at_start - 15) << "with no stance the alien tanks guard home, as ever";
    // Three tanks, one of them the wave's (held: it is told to Stop and waits), two marching.
    EXPECT_LT(hunt, at_start - 60) << "hunt tanks did not march at the human base";
}

TEST(StanceAcceptance, NothingChangesWithNoStanceOrWithStandWrittenEverywhere) {
    // A whole scripted battle, both sides' commanders thinking: `stance = "stand"` in every table
    // is the file with no stance in it, tick for tick (the hash covers every unit, every route).
    const auto battle = [](const std::string& head, const std::string& group_line) {
        const std::string text = head + R"([[group]]
kind = "tank"
count = 3
dx = 8
dy = 2
)" + group_line + R"(
[[group]]
kind = "factory"
count = 1
dx = 0
dy = 0
)";
        const ScenarioParse parse = load_scenario_data(text);
        EXPECT_TRUE(parse.ok) << parse.error;
        Sim sim = Sim::create(skirmish(kSeed, parse.data));
        ai::ScriptedCommander player;
        ai::ScriptedCommander enemy;
        for (int t = 0; t < 2400; ++t) {
            std::vector<Order> orders;
            player.think(observe(sim, Side::Player), orders);
            enemy.think(observe(sim, Side::Enemy), orders);
            for (const Order& order : orders) {
                sim.enqueue(order);
            }
            sim.step();
        }
        return sim.state_hash();
    };
    const std::uint64_t none = battle("", "");
    const std::uint64_t stand = battle(
        "[human]\nstance = \"stand\"\n\n[alien]\nstance = \"stand\"\n\n", "stance = \"stand\"\n");
    EXPECT_EQ(stand, none);
}

} // namespace
} // namespace protekt::sim

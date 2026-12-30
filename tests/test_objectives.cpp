// G189: A MISSION SAYS WHAT WINNING MEANS -- `[objectives.SIDE]` in its `mission.toml`: hold a
// point, survive, or destroy a kind. The sim judges it once a tick; the HUD, the trace, a dump and
// `protekt-map check` (tests/test_map_cli.cpp) say how it stands.
#include <gtest/gtest.h>

#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/cli.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/objectives.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/watch.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using namespace protekt;
using sim::Objective;
using sim::ObjectiveRule;
using sim::Side;
using sim::Spawn;
using sim::UnitKind;
using sim::WarOutcome;

constexpr int kGapX = 60;
constexpr int kGapY = 60;

[[nodiscard]] Objective hold(Side side, sim::Tick ticks, int x = kGapX, int y = kGapY) {
    Objective made;
    made.verdict = side == Side::Player ? WarOutcome::PlayerWon : WarOutcome::PlayerLost;
    made.side = side;
    made.rule = ObjectiveRule::Hold;
    made.mission = true;
    made.point = "gap";
    made.x = x;
    made.y = y;
    made.ticks = ticks;
    return made;
}

[[nodiscard]] Objective survive(Side side, sim::Tick ticks) {
    Objective made = hold(side, ticks, 0, 0);
    made.rule = ObjectiveRule::Survive;
    made.point.clear();
    return made;
}

/// `winner` wins when the other side has lost every `kind`.
[[nodiscard]] Objective destroy(Side winner, UnitKind kind) {
    Objective made;
    made.verdict = winner == Side::Player ? WarOutcome::PlayerWon : WarOutcome::PlayerLost;
    made.side = winner == Side::Player ? Side::Enemy : Side::Player;
    made.kind = kind;
    made.mission = true;
    return made;
}

/// Both recyclers, out of the way of (60, 60), and `more`.
[[nodiscard]] sim::Sim battle(std::vector<Spawn> more, std::vector<Objective> objectives) {
    sim::Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Recycler, Side::Player, 20, 20},
                       Spawn{UnitKind::Recycler, Side::Enemy, 200, 200}};
    scenario.spawns.insert(scenario.spawns.end(), more.begin(), more.end());
    scenario.objectives = sim::with_built_in(std::move(objectives));
    return sim::Sim::create(scenario);
}

void send(sim::Sim& sim, std::size_t unit, int x, int y) {
    sim.enqueue(sim::Order{sim.units().at(unit).id,
                           sim::orders::MoveTo{sim::Fixed::from_int(x), sim::Fixed::from_int(y)}});
}

[[nodiscard]] int tiles_from_gap(const sim::Unit& unit) {
    const int dx = std::abs(static_cast<int>(unit.x.raw >> 16) - kGapX);
    const int dy = std::abs(static_cast<int>(unit.y.raw >> 16) - kGapY);
    return std::max(dx, dy);
}

class ObjectiveRig : public ::testing::Test {
    world::ScopedGround ground_{protekt::testing::level_ground()};
};
using ObjectiveHold = ObjectiveRig;
using ObjectiveSurvive = ObjectiveRig;
using ObjectiveDestroy = ObjectiveRig;
using MissionVerdict = ObjectiveRig;

// ------------------------------------------------------------------------------------ hold

TEST_F(ObjectiveHold, BanksTicksOnlyWhileHeldAndStartsAgainWhenBroken) {
    sim::Sim sim
        = battle({Spawn{UnitKind::Tank, Side::Player, kGapX, kGapY}}, {hold(Side::Player, 100000)});
    EXPECT_EQ(sim.objective_ticks(0), 0U);
    for (int i = 0; i < 50; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.objective_ticks(0), 50U) << "a tick held is a tick banked";

    send(sim, 2, kGapX + 30, kGapY);
    sim::Tick banked = 50;
    bool left = false;
    for (int i = 0; i < 900; ++i) {
        sim.step();
        banked = tiles_from_gap(sim.units().at(2)) <= sim::kObjectiveHoldTiles ? banked + 1 : 0;
        ASSERT_EQ(sim.objective_ticks(0), banked) << "tick " << sim.tick();
        left = left || banked == 0;
    }
    EXPECT_TRUE(left) << "it drove off, and nothing of it was kept";

    send(sim, 2, kGapX, kGapY);
    for (int i = 0; i < 1500 && sim.objective_ticks(0) == 0; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.objective_ticks(0), 1U) << "and it starts from nothing when he is back";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided);
}

TEST_F(ObjectiveHold, IsMetOnTheTickItsTimeIsBankedAndNotBefore) {
    for (const Side side : {Side::Player, Side::Enemy}) {
        sim::Sim sim = battle({Spawn{UnitKind::Tank, side, kGapX, kGapY}}, {hold(side, 90)});
        for (int i = 0; i < 89; ++i) {
            sim.step();
        }
        EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided);
        EXPECT_FALSE(sim.decided_by().has_value());
        sim.step();
        EXPECT_EQ(sim.war_outcome(),
                  side == Side::Player ? WarOutcome::PlayerWon : WarOutcome::PlayerLost);
        EXPECT_EQ(sim.decided_by(), std::optional<std::size_t>{0});
    }
}

TEST_F(ObjectiveHold, OnlyAnArmedUnitHoldsItAndOnlyAnArmedHostileStopsIt) {
    const auto standing = [](std::vector<Spawn> units) {
        sim::Sim sim = battle(std::move(units), {hold(Side::Player, 1000)});
        sim.step();
        const sim::GroundHeld who = sim.ground_held(sim.objectives().front());
        EXPECT_EQ(who.held(), sim.objective_ticks(0) == 1U) << "the clock runs by the same answer";
        return who;
    };
    const Spawn gun{UnitKind::Tank, Side::Player, kGapX, kGapY};
    EXPECT_EQ(standing({gun}), (sim::GroundHeld{true, false}));
    EXPECT_EQ(standing({Spawn{UnitKind::Scavenger, Side::Player, kGapX, kGapY}}),
              (sim::GroundHeld{false, false}))
        << "a scavenger holds nothing";
    EXPECT_EQ(standing({gun, Spawn{UnitKind::Tank, Side::Enemy, kGapX + 5, kGapY}}),
              (sim::GroundHeld{true, true}))
        << "contested";
    EXPECT_EQ(standing({gun, Spawn{UnitKind::Scavenger, Side::Enemy, kGapX + 5, kGapY}}),
              (sim::GroundHeld{true, false}))
        << "an unarmed hostile takes nothing from him";
    EXPECT_EQ(standing({Spawn{UnitKind::Tank, Side::Player, kGapX + 8, kGapY - 8}}),
              (sim::GroundHeld{true, false}))
        << "the corner of the square is in it";
    EXPECT_EQ(standing({Spawn{UnitKind::Tank, Side::Player, kGapX + 9, kGapY}}),
              (sim::GroundHeld{false, false}));
}

TEST_F(ObjectiveHold, TheHolderKilledMidClockLosesWhatItHadBanked) {
    sim::Sim sim = battle({Spawn{UnitKind::Tank, Side::Player, kGapX, kGapY, 20},
                           Spawn{UnitKind::Tank, Side::Enemy, kGapX + 12, kGapY},
                           Spawn{UnitKind::Tank, Side::Enemy, kGapX + 12, kGapY + 3}},
                          {hold(Side::Player, 100000)});
    const sim::UnitId holder = sim.units().at(2).id;
    sim::Tick most = 0;
    for (const std::size_t gun : {3U, 4U}) {
        sim.enqueue(sim::Order{sim.units().at(gun).id, sim::orders::Attack{holder}});
    }
    for (int i = 0; i < 3000 && sim.find(holder)->alive; ++i) {
        most = std::max(most, sim.objective_ticks(0));
        sim.step();
    }
    ASSERT_FALSE(sim.find(holder)->alive) << "the rig: it is meant to die";
    EXPECT_GT(most, 0U) << "its clock was running";
    EXPECT_EQ(sim.objective_ticks(0), 0U) << "a wreck holds nothing";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided);
}

// --------------------------------------------------------------------------------- survive

TEST_F(ObjectiveSurvive, FiresAtItsTickAndNotBefore) {
    sim::Sim sim = battle({}, {survive(Side::Enemy, 120)});
    for (int i = 0; i < 119; ++i) {
        sim.step();
        ASSERT_EQ(sim.war_outcome(), WarOutcome::Undecided) << "tick " << sim.tick();
    }
    EXPECT_EQ(sim.objective_ticks(0), 119U);
    sim.step();
    EXPECT_EQ(sim.tick(), 120U);
    EXPECT_EQ(sim.war_outcome(), WarOutcome::PlayerLost) << "the enemy lasted, and that is its win";
}

TEST_F(ObjectiveSurvive, ASideWithNoRecyclerNeverSurvives) {
    sim::Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Tank, Side::Player, 60, 60}};
    scenario.objectives = sim::with_built_in({survive(Side::Player, 30)});
    sim::Sim sim = sim::Sim::create(scenario);
    for (int i = 0; i < 60; ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided);
}

// --------------------------------------------------------------------------------- destroy

TEST_F(ObjectiveDestroy, FiresWhenTheKindIsGoneAndNotWhenItIsMerelyUnseen) {
    sim::Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Recycler, Side::Player, 20, 20},
                       Spawn{UnitKind::Recycler, Side::Enemy, 200, 200},
                       Spawn{UnitKind::Tank, Side::Player, 60, 60},
                       Spawn{UnitKind::Scavenger, Side::Enemy, 180, 60, 5},
                       Spawn{UnitKind::Tank, Side::Player, 170, 150}};
    scenario.sight = true;
    scenario.objectives = sim::with_built_in({destroy(Side::Player, UnitKind::Scavenger)});
    sim::Sim sim = sim::Sim::create(scenario);
    const sim::UnitId hauler = sim.units().at(3).id;
    sim.step();
    ASSERT_NE(sim.sighting(Side::Player, hauler).sight, sim::Sight::Seen)
        << "the rig: out of sight";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided) << "unseen is not gone";
    sim.enqueue(sim::Order{sim.units().at(4).id, sim::orders::Attack{hauler}});
    for (int i = 0; i < 6000 && sim.find(hauler)->alive; ++i) {
        ASSERT_EQ(sim.war_outcome(), WarOutcome::Undecided) << "tick " << sim.tick();
        sim.step();
    }
    ASSERT_FALSE(sim.find(hauler)->alive) << "the rig: it is meant to die";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::PlayerWon) << "and its recycler still stands";
}

TEST_F(ObjectiveDestroy, AKindIsTheSameUnitInEitherForm) {
    // One scavenger is dead and the other has DEPLOYED: the side still has a scavenger.
    sim::Sim sim = battle({Spawn{UnitKind::Scavenger, Side::Enemy, 62, 60, 5},
                           Spawn{UnitKind::DeployedScavenger, Side::Enemy, 120, 60},
                           Spawn{UnitKind::Tank, Side::Player, 56, 60}},
                          {destroy(Side::Player, UnitKind::Scavenger)});
    const sim::UnitId hauler = sim.units().at(2).id;
    sim.enqueue(sim::Order{sim.units().at(4).id, sim::orders::Attack{hauler}});
    for (int i = 0; i < 3000 && sim.find(hauler)->alive; ++i) {
        sim.step();
    }
    ASSERT_FALSE(sim.find(hauler)->alive);
    EXPECT_EQ(sim.war_outcome(), WarOutcome::Undecided);
}

// ------------------------------------------------------------------------------- the verdict

/// The enemy's recycler under a gun, and the tick it dies on.
[[nodiscard]] sim::Sim recycler_under_the_gun(std::vector<Objective> objectives) {
    sim::Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Recycler, Side::Player, 20, 20},
                       Spawn{UnitKind::Recycler, Side::Enemy, 66, 60, 60},
                       Spawn{UnitKind::Tank, Side::Player, 60, 60}};
    scenario.objectives = std::move(objectives);
    sim::Sim sim = sim::Sim::create(scenario);
    sim.enqueue(sim::Order{sim.units().at(2).id, sim::orders::Attack{sim.units().at(1).id}});
    return sim;
}

TEST_F(MissionVerdict, OutranksTheBuiltInPairOnTheSameTickAndStandsEverAfter) {
    sim::Sim plain = recycler_under_the_gun(sim::built_in_objectives());
    while (plain.war_outcome() == WarOutcome::Undecided && plain.tick() < 5000) {
        plain.step();
    }
    ASSERT_EQ(plain.war_outcome(), WarOutcome::PlayerWon);
    const sim::Tick killed = plain.tick();

    // The player's recycler outlasts the very tick the enemy's dies on. Both are a win for him; the
    // one that is asked first is the mission's.
    sim::Sim both = recycler_under_the_gun(sim::with_built_in({survive(Side::Player, killed)}));
    // And here the built-in one comes first by a tick.
    sim::Sim late = recycler_under_the_gun(sim::with_built_in({survive(Side::Player, killed + 1)}));
    for (sim::Tick t = 0; t < killed; ++t) {
        both.step();
        late.step();
    }
    EXPECT_EQ(both.decided_by(), std::optional<std::size_t>{0});
    EXPECT_EQ(late.decided_by(), std::optional<std::size_t>{2}) << "the enemy's recycler";

    // A verdict the other way round, on the same tick: the mission's wins over the built-in win.
    Objective theirs = survive(Side::Player, killed);
    theirs.verdict = WarOutcome::PlayerLost;
    sim::Sim against = recycler_under_the_gun(sim::with_built_in({theirs}));
    for (sim::Tick t = 0; t < killed + 60; ++t) {
        against.step();
    }
    EXPECT_FALSE(against.units().at(1).alive);
    EXPECT_EQ(against.war_outcome(), WarOutcome::PlayerLost);
    EXPECT_EQ(against.objective_ticks(0), killed) << "a decided war's clocks stand still";
}

TEST_F(MissionVerdict, ABuiltInLossIsNotTurnedIntoAWinByAClockThatRunsOutLater) {
    sim::Scenario scenario;
    scenario.seed = 20261023;
    scenario.spawns = {Spawn{UnitKind::Recycler, Side::Player, 66, 60, 60},
                       Spawn{UnitKind::Recycler, Side::Enemy, 200, 200},
                       Spawn{UnitKind::Tank, Side::Enemy, 60, 60},
                       Spawn{UnitKind::Tank, Side::Player, 150, 60}};
    scenario.objectives = sim::with_built_in({hold(Side::Player, 1500, 150, 60)});
    sim::Sim sim = sim::Sim::create(scenario);
    sim.enqueue(sim::Order{sim.units().at(2).id, sim::orders::Attack{sim.units().at(0).id}});
    for (int i = 0; i < 1600; ++i) {
        sim.step();
    }
    ASSERT_FALSE(sim.units().at(0).alive) << "the rig: his recycler is meant to die first";
    EXPECT_EQ(sim.war_outcome(), WarOutcome::PlayerLost);
}

TEST_F(MissionVerdict, ABattleWithNoneIsTheBattleItWasHashAndDump) {
    const std::vector<Spawn> units{Spawn{UnitKind::Tank, Side::Player, 60, 60},
                                   Spawn{UnitKind::Tank, Side::Enemy, 75, 60}};
    sim::Sim plain = battle(units, {});
    sim::Sim sandbox = battle(units, {});
    sim::Sim mission = battle(units, {hold(Side::Player, 100000)});
    std::size_t notes = 0;
    plain.objective_notes([&notes](const sim::ObjectiveNote&) { ++notes; });
    for (int i = 0; i < 300; ++i) {
        plain.step();
        sandbox.step();
        mission.step();
    }
    EXPECT_FALSE(plain.has_mission_objectives());
    EXPECT_EQ(notes, 0U);
    EXPECT_EQ(plain.state_hash(), sandbox.state_hash());
    const std::string dump = app::write_dump(plain, {});
    EXPECT_EQ(dump, app::write_dump(sandbox, {}));
    EXPECT_EQ(dump.find("objective"), std::string::npos) << "no block and no state line";
    // With one, the units do what they did and the CLOCK is what the hash has more of.
    EXPECT_TRUE(mission.has_mission_objectives());
    EXPECT_NE(mission.state_hash(), plain.state_hash());
    sim::Sim elsewhere = battle(units, {hold(Side::Player, 100000, 120, 120)});
    for (int i = 0; i < 300; ++i) {
        elsewhere.step();
    }
    ASSERT_NE(elsewhere.objective_ticks(0), mission.objective_ticks(0));
    EXPECT_NE(elsewhere.state_hash(), mission.state_hash())
        << "neither decided: only a clock differs";
    for (std::size_t i = 0; i < plain.units().size(); ++i) {
        EXPECT_EQ(mission.units().at(i).x, plain.units().at(i).x);
        EXPECT_EQ(mission.units().at(i).hp, plain.units().at(i).hp);
    }
}

TEST(MissionBattle, TwoThousandTicksWithAHoldAreTheSameBattleTwice) {
    const auto run = [] {
        sim::Scenario scenario = sim::skirmish(42);
        const Spawn& near = scenario.spawns.front();
        scenario.objectives = sim::with_built_in(
            {hold(Side::Player, 1500, near.tile_x, near.tile_y), survive(Side::Enemy, 1900)});
        sim::Sim sim = sim::Sim::create(scenario);
        std::vector<std::uint64_t> trail;
        for (int i = 0; i < 2000; ++i) {
            if (i == 700) {
                send(sim, 0, near.tile_x + 40, near.tile_y + 40);
            }
            sim.step();
            trail.push_back(sim.state_hash());
            trail.push_back(sim.objective_ticks(0));
        }
        trail.push_back(static_cast<std::uint64_t>(sim.war_outcome()));
        trail.push_back(sim.decided_by().value_or(99));
        return trail;
    };
    const std::vector<std::uint64_t> once = run();
    EXPECT_EQ(once, run());
    EXPECT_NE(once.back(), 99U) << "and it was decided";
}

// --------------------------------------------------------------------------- mission.toml

[[nodiscard]] std::string read_error(const std::string& text) {
    return app::read_mission_settings(text).error;
}

constexpr const char* kThree = R"([objectives.human]
hold = { at = "gap", for = 180 } # three minutes
destroy = { kind = "factory" }

[objectives.alien]
survive = { for = 600 }
)";

TEST(MissionObjectives, TheThreeKindsReadInTheOrderWritten) {
    const app::MissionSettings read = app::read_mission_settings(kThree);
    ASSERT_EQ(read.error, "");
    ASSERT_EQ(read.objectives.size(), 3U);
    app::MissionObjective wanted;
    wanted.rule = ObjectiveRule::Hold;
    wanted.point = "gap";
    wanted.ticks = 5400;
    wanted.line = 2;
    EXPECT_EQ(read.objectives.at(0), wanted) << "seconds, 30 ticks each";
    EXPECT_EQ(read.objectives.at(1).rule, ObjectiveRule::Destroy);
    EXPECT_EQ(read.objectives.at(1).kind, UnitKind::Factory);
    EXPECT_EQ(read.objectives.at(2).rule, ObjectiveRule::Survive);
    EXPECT_EQ(read.objectives.at(2).people, 1U);
    EXPECT_EQ(read.objectives.at(2).ticks, 18000U);
}

TEST(MissionObjectives, EachMistakeIsRefusedByNameAndLine) {
    struct Case {
        std::string line;
        std::vector<std::string> parts;
    };
    const std::vector<Case> cases{
        {"capture = { at = \"gap\" }", {"line 2", "'capture'", "hold, survive, destroy"}},
        {"hold = { for = 180 }", {"line 2", "'hold'", "no 'at'"}},
        {"hold = { at = \"\", for = 180 }", {"line 2", "'at'", "point"}},
        {"hold = { at = \"gap\" }", {"line 2", "'hold'", "no 'for'"}},
        {"hold = { at = \"gap\", for = 0 }", {"line 2", "'for'", "got '0'"}},
        {"survive = { for = 0 }", {"line 2", "'for'", "got '0'"}},
        {"survive = { for = -5 }", {"line 2", "'for'", "got '-5'"}},
        {"survive = { for = 7201 }", {"line 2", "'for'", "1..7200", "got '7201'"}},
        {"survive = { for = 60, at = \"gap\" }", {"line 2", "'at'", "'survive'"}},
        {"survive = { for = 60, for = 70 }", {"line 2", "'for'", "twice"}},
        {"destroy = { kind = \"castle\" }", {"line 2", "'castle'", "factory"}},
        {"destroy = { }", {"line 2", "'destroy'", "no 'kind'"}},
        {"hold = 180", {"line 2", "'hold'", "{ at = "}},
        {"hold = { at = \"gap\", for = 180", {"line 2", "'hold'", "}"}},
        {"hold = { at = \"gap\", for = 180 } 7", {"line 2", "after"}},
        {"hold = { at = \"gap\", for = 9 }\nhold = { at = \"b\", for = 9 }",
         {"line 3", "'hold'", "twice"}},
    };
    for (const Case& wrong : cases) {
        const std::string error = read_error("[objectives.human]\n" + wrong.line + "\n");
        for (const std::string& part : wrong.parts) {
            EXPECT_NE(error.find(part), std::string::npos)
                << wrong.line << ": wanted '" << part << "' in: " << error;
        }
    }
    const std::string whose = read_error("[objectives.martian]\nsurvive = { for = 9 }\n");
    EXPECT_NE(whose.find("line 1"), std::string::npos) << whose;
    EXPECT_NE(whose.find("[objectives.human]"), std::string::npos) << whose;
}

constexpr const char* kSidedPlan = R"([[group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[group]]
kind = "recycler"
count = 1
dx = 0
dy = 0

[script.human.points.of.human]
gap = [8, 2]

[script.alien.points.of.alien]
yard = [0, 0]
)";

[[nodiscard]] std::string plan_refusal(const std::string& settings, const std::string& plan) {
    const app::MissionSettings read = app::read_mission_settings(settings);
    EXPECT_EQ(read.error, "");
    const app::ScenarioParse parsed = app::load_scenario_data(plan);
    EXPECT_TRUE(parsed.ok) << parsed.error;
    return app::objectives_refusal(read.objectives, parsed.data, {});
}

TEST(MissionObjectives, ThePlanRefusesAPointItHasNotGotAndASideItDoesNotScript) {
    EXPECT_EQ(plan_refusal(kThree, kSidedPlan), "");
    const std::string point
        = plan_refusal("[objectives.human]\nhold = { at = \"yard\", for = 9 }\n", kSidedPlan);
    EXPECT_NE(point.find("line 2"), std::string::npos) << point;
    EXPECT_NE(point.find("'yard'"), std::string::npos) << "the alien's point is not his: " << point;
    EXPECT_NE(point.find("[script.human]"), std::string::npos) << point;

    const std::string one_side = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 8\ndy = 2\n"
                                 "[script.alien.points]\nyard = [100, 100]\n";
    const std::string side = plan_refusal("[objectives.human]\nsurvive = { for = 9 }\n", one_side);
    EXPECT_NE(side.find("[objectives.human]"), std::string::npos) << side;
    EXPECT_NE(side.find("does not script"), std::string::npos) << side;
    EXPECT_EQ(plan_refusal("[objectives.alien]\nsurvive = { for = 9 }\n", one_side), "");
}

TEST(MissionObjectives, APeoplesObjectiveFollowsItIntoWhicheverChair) {
    const world::ScopedGround ground(protekt::testing::level_ground());
    const app::MissionSettings read = app::read_mission_settings(kThree);
    for (const bool alien : {false, true}) {
        sim::ScenarioData data = app::load_scenario_data(kSidedPlan).data;
        ASSERT_EQ(sim::choose_script(data, alien), "");
        ASSERT_EQ(app::bind_objectives(read.objectives, data, 42, alien, 256, 256), "");
        ASSERT_EQ(data.objectives.size(), 5U) << "three of the mission's, then the built-in pair";
        const Side humans = alien ? Side::Enemy : Side::Player;
        const Side aliens = alien ? Side::Player : Side::Enemy;
        const sim::BaseTile base = sim::base_tiles(42, data).at(0);
        const Objective& ground_objective = data.objectives.at(0);
        EXPECT_EQ(ground_objective.side, humans);
        EXPECT_EQ(sim::winner_of(ground_objective), humans);
        EXPECT_EQ(ground_objective.x, base.x + 8) << "measured from the humans' base";
        EXPECT_EQ(ground_objective.y, base.y + 2);
        EXPECT_EQ(data.objectives.at(1).side, aliens) << "whose factories they are";
        EXPECT_EQ(sim::winner_of(data.objectives.at(1)), humans);
        EXPECT_EQ(sim::winner_of(data.objectives.at(2)), aliens);
        EXPECT_FALSE(data.objectives.at(3).mission);
    }
    sim::ScenarioData off = app::load_scenario_data(kSidedPlan).data;
    ASSERT_EQ(sim::choose_script(off, false), "");
    const std::string why = app::bind_objectives(read.objectives, off, 42, false, 20, 20);
    EXPECT_NE(why.find("line 2"), std::string::npos) << why;
    EXPECT_NE(why.find("off the 20x20 map"), std::string::npos) << why;
    sim::ScenarioData untouched = app::load_scenario_data(kSidedPlan).data;
    ASSERT_EQ(app::bind_objectives({}, untouched, 42, false, 256, 256), "");
    EXPECT_EQ(untouched.objectives, sim::built_in_objectives());
}

// ------------------------------------------------------------------------ what it says

TEST_F(MissionVerdict, TheHudAndTheTraceSayHowMuchIsBankedAndThatTheClockIsStopped) {
    sim::Sim sim = battle({Spawn{UnitKind::Tank, Side::Player, kGapX, kGapY}},
                          {hold(Side::Player, 1800), survive(Side::Enemy, 18000),
                           destroy(Side::Player, UnitKind::HoverTank)});
    for (int i = 0; i < 512; ++i) {
        sim.step();
    }
    EXPECT_EQ(app::objective_hud(sim, Side::Player),
              (std::vector<std::string>{"HOLD THE GAP  0:17 OF 1:00", "DESTROY EVERY HOVER TANK"}));
    EXPECT_EQ(app::objective_hud(sim, Side::Enemy),
              (std::vector<std::string>{"SURVIVE  0:17 OF 10:00"}));
    EXPECT_EQ(app::objective_line(sim, 0, false),
              "objective: human holds the gap, 512 of 1800 ticks");
    EXPECT_EQ(app::objective_line(sim, 0, true),
              "objective: alien holds the gap, 512 of 1800 ticks");
    EXPECT_EQ(app::objective_line(sim, 1, false), "objective: alien survives, 512 of 18000 ticks");

    send(sim, 2, kGapX + 30, kGapY);
    for (int i = 0; i < 600; ++i) {
        sim.step();
    }
    EXPECT_EQ(app::objective_hud(sim, Side::Player).front(),
              "HOLD THE GAP  0:00 OF 1:00  STOPPED - NOBODY THERE");
    EXPECT_EQ(app::objective_line(sim, 0, false),
              "objective: human does not hold the gap (none of its guns there), 0 of 1800 ticks");

    sim::Sim contested = battle({Spawn{UnitKind::Tank, Side::Player, kGapX, kGapY},
                                 Spawn{UnitKind::Tank, Side::Enemy, kGapX + 5, kGapY}},
                                {hold(Side::Player, 1800)});
    contested.step();
    EXPECT_EQ(app::objective_hud(contested, Side::Player).front(),
              "HOLD THE GAP  0:00 OF 1:00  STOPPED - HOSTILES THERE");
}

TEST_F(MissionVerdict, TheNotesAreTheClocksStartsStopsSecondsAndTheEnd) {
    sim::Sim sim
        = battle({Spawn{UnitKind::Tank, Side::Player, kGapX, kGapY}}, {hold(Side::Player, 75)});
    std::vector<sim::Tick> at;
    sim.objective_notes([&at](const sim::ObjectiveNote& note) { at.push_back(note.tick); });
    for (int i = 0; i < 200; ++i) {
        sim.step();
    }
    EXPECT_EQ(at, (std::vector<sim::Tick>{1, 30, 60, 75}));
}

TEST_F(MissionVerdict, TheHudLinesAreDrawnAndNoneIsTheFrameItWas) {
    const sim::Sim sim = battle({}, {});
    game::SceneOptions options;
    options.camera.y = 40.0F;
    const std::size_t before = game::build_scene(sim, options, {}).vertices.size();
    options.objectives = {"HOLD THE GAP  2:41 OF 3:00"};
    const std::size_t after = game::build_scene(sim, options, {}).vertices.size();
    EXPECT_GT(after, before + std::size_t{156}) << "a plate and its letters";
    options.objectives = {"HOLD THE GAP  2 41 OF 3 00"};
    EXPECT_LT(game::build_scene(sim, options, {}).vertices.size(), after) << "the font has a colon";
}

// ---------------------------------------------------------------------------------- the dump

TEST_F(MissionVerdict, ADumpCarriesTheObjectivesAndReplaysToTheSameClock) {
    // The built-in composition on seed 42: the dump needs no file but its own.
    sim::ScenarioData data = sim::default_data();
    data.sight = false;
    const Spawn first = sim::skirmish(42, data).spawns.front();
    data.objectives = sim::with_built_in({hold(Side::Player, 5000, first.tile_x, first.tile_y),
                                          survive(Side::Enemy, 9000),
                                          destroy(Side::Player, UnitKind::Factory)});
    world::clear_ground();
    sim::Sim sim = sim::Sim::create(sim::skirmish(42, data));
    for (int i = 0; i < 120; ++i) {
        sim.step();
    }
    ASSERT_EQ(sim.objective_ticks(0), 120U);
    const std::string text = app::write_dump(sim, {});
    std::string error;
    const std::optional<app::Dump> dump = app::parse_dump(text, &error);
    if (!dump.has_value()) {
        FAIL() << error;
    }
    EXPECT_EQ(sim::with_built_in(dump->objectives), data.objectives);
    const app::DumpReplay replay = app::replay_dump(*dump);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, sim.state_hash());
    EXPECT_EQ(app::first_difference(dump->state, replay.state), "");
}

TEST(MissionObjectives, ADumpsBlockThatIsNoneIsRefused) {
    for (const std::string_view body :
         {"player hold 1 2 30 gap\nnonsense\n", "nobody survive 30\n", "player survive 0\n",
          "player survive 99999999\n", "player hold 999 2 30 gap\n", "player hold 1 2 30\n",
          "player destroy castle\n", "player survive 30", ""}) {
        std::vector<Objective> objectives;
        EXPECT_NE(app::parse_objectives(body, objectives), "") << body;
    }
    std::vector<Objective> objectives;
    EXPECT_EQ(app::parse_objectives("player hold 60 60 30 gap\nenemy survive 40\n", objectives),
              "");
    EXPECT_EQ(objectives,
              (std::vector<Objective>{hold(Side::Player, 30), survive(Side::Enemy, 40)}));
}

// ---------------------------------------------------------------------------------- the game

/// `missions/easy` with a point `gap` under the tank he drives, and this `mission.toml`.
class ObjectiveMission : public ::testing::Test {
protected:
    struct Ran {
        int code{};
        std::string out;
        std::string err;
    };
    void SetUp() override {
        static int counter = 0;
        root_ = fs::temp_directory_path()
                / ("protekt-g189-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
        const fs::path easy = fs::path(PROTEKT_SOURCE_DIR) / "missions" / "easy";
        fs::create_directories(root_ / "m");
        fs::copy_file(easy / "map.map", root_ / "m" / "map.map");
        std::string plan;
        ASSERT_TRUE(app::read_file(easy / "scenarios" / "1_start.toml", plan));
        const std::string yard = "yard = [-3, -3]\n";
        const std::size_t at = plan.find(yard);
        ASSERT_NE(at, std::string::npos);
        plan.insert(at, "gap = [8, 2]\n");
        std::ofstream(root_ / "m" / "active.toml", std::ios::binary) << plan;
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }
    [[nodiscard]] Ran play(const std::string& settings, std::uint32_t frames,
                           const std::vector<std::string>& extra) const {
        std::ofstream(root_ / "m" / "mission.toml", std::ios::binary) << settings;
        std::vector<std::string> words{
            "--headless",        "--no-sound", "--width",    "32",
            "--height",          "24",         "--frames",   std::to_string(frames),
            "--ticks-per-frame", "30",         "--scenario", (root_ / "m").string()};
        words.insert(words.end(), extra.begin(), extra.end());
        const std::vector<std::string_view> args(words.begin(), words.end());
        std::ostringstream out;
        std::ostringstream err;
        const int code = app::run_game_cli(args, out, err);
        return {code, out.str(), err.str()};
    }
    static bool has(const std::string& text, const std::string& part) {
        return text.find(part) != std::string::npos;
    }
    fs::path root_;
};

TEST_F(ObjectiveMission, HisAcceptanceTheTraceSaysWhatIsBankedAndTheBattleIsWonWhenItIsMet) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran ran = play("[objectives.human]\nhold = { at = \"gap\", for = 8 }\n", 10,
                         {"--script-trace", (root_ / "trace").string(), "--key", "10", "p",
                          "--dump-dir", root_.string()});
    ASSERT_EQ(ran.code, 0) << ran.err;
    std::string trace;
    ASSERT_TRUE(app::read_file(root_ / "trace", trace));
    EXPECT_TRUE(has(trace, "[120] objective: human holds the gap, 120 of 240 ticks\n")) << trace;
    EXPECT_TRUE(has(trace, "[240] objective: human holds the gap, 240 of 240 ticks: met, "
                           "and the war is decided\n"));
    EXPECT_TRUE(has(ran.out, "objective: human holds the gap, 240 of 240 ticks: met")) << ran.out;

    // The dump of it, taken at tick 270, is the whole battle: objectives, clock and verdict.
    for (const fs::directory_entry& entry : fs::directory_iterator(root_)) {
        if (entry.path().extension() != ".txt") {
            continue;
        }
        const std::string path = entry.path().string();
        const std::vector<std::string_view> args{"--dump", path};
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(app::run_cli(args, out, err), 0) << out.str() << err.str();
        std::string text;
        ASSERT_TRUE(app::read_file(entry.path(), text));
        EXPECT_TRUE(has(text, "begin objectives ")) << "it says what was won";
        return;
    }
    ADD_FAILURE() << "no dump: " << ran.out;
}

TEST_F(ObjectiveMission, AWatchSaysBothSidesLinesAndStopsWhenOneIsMet) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran ran = play("[objectives.human]\nhold = { at = \"gap\", for = 60 }\n"
                         "[objectives.alien]\nsurvive = { for = 40 }\n",
                         100, {"--watch"});
    ASSERT_EQ(ran.code, 0) << ran.err;
    EXPECT_TRUE(has(ran.out, "objective: human holds the gap, 900 of 1800 ticks")) << ran.out;
    EXPECT_TRUE(has(ran.out, "objective: alien survives, 900 of 1200 ticks")) << ran.out;
    EXPECT_TRUE(has(ran.out, "the ALIEN side wins at tick 1200")) << ran.out;
}

TEST_F(ObjectiveMission, ABadOneIsRefusedNamingTheFileAndTheLineBeforeAnythingRuns) {
    const auto refused = [&](const std::string& settings, const std::vector<std::string>& parts) {
        const Ran ran = play(settings, 1, {});
        EXPECT_EQ(ran.code, 2) << ran.err;
        for (const std::string& part : parts) {
            EXPECT_TRUE(has(ran.err, part)) << "wanted '" << part << "' in: " << ran.err;
        }
    };
    refused("[objectives.human]\nhold = { at = \"nowhere\", for = 9 }\n",
            {"mission.toml: line 2", "'nowhere'"});
    refused("[objectives.human]\nhold = { at = \"gap\", for = 0 }\n",
            {"mission.toml: line 2", "'for'"});
}

TEST_F(MissionVerdict, AWatchersNoticeHasBothSidesObjectives) {
    app::WatchSetup setup;
    setup.seed = 20261023;
    app::Watcher watcher{battle({Spawn{UnitKind::DeployedTurret, Side::Player, kGapX, kGapY}},
                                {hold(Side::Player, 1800), survive(Side::Enemy, 18000)}),
                         sim::Script{}, sim::Script{}, setup};
    watcher.advance(300);
    const std::string notice = watcher.notice();
    EXPECT_NE(notice.find("\nHUMAN: HOLD THE GAP  0:10 OF 1:00"), std::string::npos) << notice;
    EXPECT_NE(notice.find("\nALIEN: SURVIVE  0:10 OF 10:00"), std::string::npos) << notice;
}

} // namespace

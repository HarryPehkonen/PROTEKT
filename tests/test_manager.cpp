// G175: THE MANAGER -- which state next. One test for each rule (a-g) on hand-built observations,
// with a real commander under them; the example's whole loop; and the doctrine as `mission.toml`
// says it, with every refusal. How it takes command is
// `test_managed_battle.cpp`'s.
#include <gtest/gtest.h>

#include <unistd.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protekt/ai/manager.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/alphabet.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"

namespace {

namespace fs = std::filesystem;
using namespace protekt::sim;
using Decision = protekt::ai::ManagerDecision;
using protekt::ai::Doctrine;
using protekt::ai::DoctrineRule;
using protekt::ai::Manager;
using protekt::ai::ScriptedCommander;
using protekt::app::find_mission;
using protekt::app::Mission;
using protekt::app::read_mission_settings;
using Changes = std::vector<std::string>;

constexpr Tick kThink = 30;

UnitView unit_at(std::uint32_t id, UnitKind kind, int x, int y, Side side) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = side;
    v.x = x;
    v.y = y;
    v.hp = 100;
    v.raw_x = x << 16;
    v.raw_y = y << 16;
    return v;
}

struct View : Observation {
    View() { fog = true; }
    std::uint32_t own_unit(UnitKind kind, int x, int y) {
        own.push_back(unit_at(++last, kind, x, y, Side::Enemy));
        return last;
    }
    void tanks(int count) {
        for (int i = 0; i < count; ++i) {
            own_unit(UnitKind::Tank, 100 + (4 * i), 90);
        }
    }
    void foe(Sight sight) {
        enemy.push_back(unit_at(++last, UnitKind::Tank, 10, 10, Side::Player));
        remembered.push_back(enemy.back());
        sightings.push_back(Sighting{sight, 0});
    }
    /// A scavenger dug in on a pool of its own.
    void digger() {
        const int x = 10 * static_cast<int>(pools.size() + 1);
        pools.push_back(Pool{x, 5});
        own_unit(UnitKind::DeployedScavenger, x, 5);
    }
    std::uint32_t last{0};
};

/// A plan that is never done and sends nothing.
constexpr std::string_view kWaits = R"([script.groups.never]
units = ["bomber"]
[[script.waves]]
name = "never"
delay = 200000
who = "never"
to = "human"
)";
/// A plan that sends `units` at once.
std::string strike(std::string_view units) {
    return "[script.groups.strike]\nunits = [" + std::string(units)
           + "]\n[[script.waves]]\nname = \"push\"\ndelay = 0\nwho = \"strike\"\nto = \"human\"\n";
}

/// The brief's doctrine, with a dwell of ten thinks.
Doctrine example() {
    return Doctrine{"10_open",
                    "20_fortify",
                    300,
                    {{Fact::BaseHit, "50_last_stand"},
                     {Fact::Attacked, "30_defend"},
                     {Fact::EconomyReady, "20_fortify"},
                     {Fact::ArmyReady, "40_assault"},
                     {Fact::PlanDone, "20_fortify"}}};
}

/// `event -> b` and nothing else: starts in `a`, whose situations are not re-armed.
Doctrine one_rule(Fact event) { return Doctrine{"a", "home", 60, {{event, "b"}}}; }

/// One side, thinking every 30 ticks from tick 0, the way the game will drive it: the manager is
/// asked, a state it names is swapped in, the commander thinks.
struct Rig {
    explicit Rig(Doctrine doctrine) : manager(std::move(doctrine), {}, std::nullopt) {
        commander.set_trace(&trace);
    }
    Decision think() {
        view.tick = next;
        next += kThink;
        const Decision decision = manager.decide(view, commander);
        if (decision.to == refuse && !decision.stay()) {
            manager.refused();
            changes.push_back(std::to_string(view.tick) + " " + decision.to + " refused");
        } else if (!decision.stay()) {
            const auto written = plans.find(decision.to);
            const auto plan = protekt::app::load_plan_data(
                written == plans.end() ? kWaits : std::string_view{written->second});
            EXPECT_TRUE(plan.ok) << plan.error;
            EXPECT_EQ(commander.reload(plan.data.script, view), "");
            const std::string why = decision.rule.has_value()
                                        ? std::string(name_of(decision.rule->event))
                                        : std::string("start");
            changes.push_back(std::to_string(view.tick) + " " + decision.to + " " + why);
        }
        std::vector<Order> orders;
        commander.think(view, orders);
        return decision;
    }
    /// Thinks up to and including the one at `tick`.
    void until(Tick tick) {
        while (next <= tick) {
            think();
        }
    }
    static std::string_view name_of(Fact event) {
        for (const FactRow& row : kFacts) {
            if (row.when == event) {
                return row.name;
            }
        }
        return "?";
    }
    [[nodiscard]] std::string last() const {
        return changes.empty() ? std::string{} : changes.back();
    }
    void kill(std::uint32_t id) {
        std::erase_if(view.own, [id](const UnitView& unit) { return unit.id.value == id; });
    }

    View view;
    ScriptedCommander commander;
    Manager manager;
    std::map<std::string, std::string> plans; ///< by state; `kWaits` for one not here
    std::string refuse{};                     ///< the state that cannot be applied
    std::ostringstream trace;
    Changes changes;
    Tick next{0};
};

} // namespace

// ---------------------------------------------------------------- the rules

TEST(Manager, A_AtItsFirstCallItGoesToStart) {
    Rig rig(example());
    rig.view.hits_taken = 5;
    rig.view.tally.base_hits = 5;
    EXPECT_EQ(rig.manager.state(), "");
    const Decision first = rig.think();
    EXPECT_EQ(first.to, "10_open");
    EXPECT_EQ(first.rule, std::nullopt) << "no rule chose it";
    EXPECT_EQ(rig.manager.state(), "10_open");
    rig.until(3000);
    EXPECT_EQ(rig.changes, (Changes{"0 10_open start"}))
        << "what happened before the battle was asked about is no event";
}

TEST(Manager, B_InsideTheDwellItStaysAndRemembersAndActsWhenItEnds) {
    Rig rig(example());
    rig.until(0);
    ++rig.view.hits_taken; // once, at the second think of eleven
    rig.until(270);
    EXPECT_EQ(rig.changes.size(), 1U) << "270 ticks of 300";
    rig.until(300);
    EXPECT_EQ(rig.changes, (Changes{"0 10_open start", "300 30_defend attacked"}));
    ++rig.view.hits_taken;
    ++rig.view.tally.base_hits;
    rig.until(570);
    EXPECT_EQ(rig.changes.size(), 2U) << "the dwell counts from the last change";
    rig.until(600);
    EXPECT_EQ(rig.last(), "600 50_last_stand base_hit");
}

TEST(Manager, C_TheFirstRuleInWrittenOrderWinsAndTheLiveStatesOwnIsPassedOver) {
    const auto hit_a_building = [](Rig& rig) {
        ++rig.view.hits_taken;
        ++rig.view.tally.base_hits;
    };
    Rig rig(example());
    rig.until(0);
    hit_a_building(rig);
    rig.until(300);
    EXPECT_EQ(rig.last(), "300 50_last_stand base_hit") << "it is written above `attacked`";
    hit_a_building(rig);
    rig.until(600);
    EXPECT_EQ(rig.last(), "600 30_defend attacked")
        << "`base_hit` leads to where it is, so the next rule is asked";

    Doctrine other_order = example();
    std::swap(other_order.rules.at(0), other_order.rules.at(1));
    Rig turned(other_order);
    turned.until(0);
    hit_a_building(turned);
    turned.until(300);
    EXPECT_EQ(turned.last(), "300 30_defend attacked");
}

TEST(Manager, D_AnEventHasHappenedIfItsCountGrewSinceTheStateWasEntered) {
    struct Counted {
        Fact event;
        std::function<void(View&)> happen;
    };
    const std::array<Counted, 5> counted{{
        {Fact::Attacked, [](View& view) { ++view.hits_taken; }},
        {Fact::UnitBuilt, [](View& view) { ++view.tally.built; }},
        {Fact::UnitDestroyed, [](View& view) { ++view.tally.destroyed; }},
        {Fact::BaseHit, [](View& view) { ++view.tally.base_hits; }},
        {Fact::AlienSeen, [](View& view) { view.foe(Sight::Seen); }},
    }};
    for (const Counted& cause : counted) {
        SCOPED_TRACE(Rig::name_of(cause.event));
        Rig rig(one_rule(cause.event));
        cause.happen(rig.view); // before the state was entered
        for (const Counted& other : counted) {
            if (other.event != cause.event) {
                other.happen(rig.view);
            }
        }
        rig.until(600);
        ASSERT_EQ(rig.changes, (Changes{"0 a start"}));
        for (const Counted& other : counted) {
            if (other.event != cause.event) {
                other.happen(rig.view); // now, and it is not the event of the rule
            }
        }
        rig.until(900);
        ASSERT_EQ(rig.changes, (Changes{"0 a start"}));
        cause.happen(rig.view);
        const Decision decision = rig.think();
        EXPECT_EQ(decision.to, "b");
        EXPECT_EQ(decision.rule, (DoctrineRule{cause.event, "b"}));
    }
}

TEST(Manager, D_AHostileThatIsOnlyRememberedIsNotSeenAndOneThatComesBackIs) {
    Rig rig(one_rule(Fact::AlienSeen));
    rig.view.foe(Sight::Stale);
    rig.until(600);
    EXPECT_EQ(rig.changes.size(), 1U);
    rig.view.sightings.at(0).sight = Sight::Seen;
    rig.until(630);
    EXPECT_EQ(rig.last(), "630 b alien_seen");
}

TEST(Manager, D_AWaveIsSentThenLost) {
    for (const Fact event : {Fact::WaveSent, Fact::WaveLost}) {
        SCOPED_TRACE(Rig::name_of(event));
        Rig rig(one_rule(event));
        rig.plans["a"] = strike(R"("tank", "tank")");
        rig.view.tanks(2);
        rig.think(); // the wave goes at this think
        ASSERT_EQ(rig.commander.sent_wave_names(), Changes{"push"});
        if (event == Fact::WaveLost) {
            rig.kill(1);
            rig.until(300);
            ASSERT_EQ(rig.changes.size(), 1U) << "one of its two lives";
            rig.kill(2);
        }
        rig.until(330);
        ASSERT_EQ(rig.changes.size(), 2U);
        EXPECT_EQ(rig.last(), event == Fact::WaveSent ? "60 b wave_sent" : "330 b wave_lost");
    }
}

TEST(Manager, D_ThePlanIsDoneWhenAllItSentStandsStill) {
    Rig rig(one_rule(Fact::PlanDone));
    rig.plans["a"] = strike(R"("tank")");
    rig.view.tanks(1);
    rig.view.own.at(0).raw_vx = 1000;
    rig.until(600);
    ASSERT_EQ(rig.changes.size(), 1U) << "its tank is still driving";
    rig.view.own.at(0).raw_vx = 0;
    rig.until(750);
    ASSERT_EQ(rig.changes.size(), 2U);
    EXPECT_EQ(rig.last(), "690 b plan_done") << "two thinks at rest, seen at the next";
}

TEST(Manager, D_WhatTheLastPlanSentIsNoEventOfThisOne) {
    for (const Fact event : {Fact::WaveSent, Fact::WaveLost, Fact::PlanDone}) {
        SCOPED_TRACE(Rig::name_of(event));
        Doctrine doctrine = one_rule(event);
        doctrine.rules = {{Fact::Attacked, "a2"}, {event, "b"}};
        Rig rig(doctrine);
        rig.plans["a"] = strike(R"("tank")");
        rig.view.tanks(1);
        rig.think();
        ASSERT_EQ(rig.commander.sent_wave_names(), Changes{"push"});
        ++rig.view.hits_taken;
        rig.until(60);
        ASSERT_EQ(rig.last(), "60 a2 attacked") << "whose plan sends nothing, ever";
        rig.kill(1); // the wave of `a` is lost, now
        rig.until(900);
        EXPECT_EQ(rig.changes.size(), 2U) << rig.last();
    }
}

TEST(Manager, G176_ARefusedStateWasNeverEnteredAndIsNotTriedUntilAnotherRuleWins) {
    Doctrine doctrine = example();
    doctrine.rules = {{Fact::BaseHit, "bad"}, {Fact::Attacked, "b"}, {Fact::UnitBuilt, "c"}};
    Rig rig(doctrine);
    rig.refuse = "bad";
    rig.until(0);
    ++rig.view.tally.base_hits;
    rig.until(900);
    EXPECT_EQ(rig.changes, (Changes{"0 10_open start", "300 bad refused"})) << "tried once";
    EXPECT_EQ(rig.manager.state(), "10_open");
    ++rig.view.hits_taken;
    rig.until(930);
    EXPECT_EQ(rig.last(), "930 b attacked") << "at once: the dwell is still the old state's";
    ++rig.view.tally.base_hits;
    rig.until(1230);
    EXPECT_EQ(rig.last(), "1230 bad refused") << "another rule has won, so it may be tried again";
    EXPECT_EQ(rig.manager.state(), "b");
    // Two refused at once are each passed over, and not tried in turn for ever.
    rig.refuse = "c";
    rig.plans.clear();
    ++rig.view.tally.built;
    rig.until(1800);
    EXPECT_EQ(rig.last(), "1260 c refused");
    EXPECT_EQ(rig.changes.size(), 5U);
}

TEST(Manager, G176_ARefusedStartLeavesItInNoStateWithItsRulesInForce) {
    Rig rig(one_rule(Fact::Attacked));
    rig.refuse = "a";
    rig.until(60);
    EXPECT_EQ(rig.changes, (Changes{"0 a refused"}));
    EXPECT_EQ(rig.manager.state(), "");
    ++rig.view.hits_taken;
    rig.until(120);
    EXPECT_EQ(rig.last(), "90 b attacked");
    EXPECT_NE(rig.trace.str().find("manager: no state -> b (attacked)"), std::string::npos)
        << rig.trace.str();
}

TEST(Manager, G176_PutInAStateItGoesOnFromThere) {
    Rig rig(example());
    rig.until(30);
    rig.manager.put_in("30_defend", rig.view, rig.commander);
    ++rig.view.hits_taken;
    rig.until(300);
    ASSERT_EQ(rig.changes.size(), 1U) << "its dwell began when it was put there, at 30";
    ++rig.view.tally.base_hits;
    rig.until(330);
    EXPECT_EQ(rig.last(), "330 50_last_stand base_hit");
}

TEST(Manager, E_ASituationHasHappenedIfItBecameTrueInThisStateAndStillIs) {
    Rig rig(one_rule(Fact::ArmyReady));
    rig.view.tanks(6);
    rig.until(600);
    ASSERT_EQ(rig.changes.size(), 1U) << "it was true when the state was entered";
    const UnitView sixth = rig.view.own.back();
    rig.view.own.pop_back();
    rig.until(660);
    ASSERT_EQ(rig.changes.size(), 1U);
    rig.view.own.push_back(sixth);
    rig.until(690);
    EXPECT_EQ(rig.last(), "690 b army_ready");
}

TEST(Manager, E_ASituationThatCameAndWentInTheDwellDoesNotAct) {
    Rig rig(example());
    rig.until(0);
    rig.view.tanks(6);
    rig.until(120);
    rig.view.own.clear();
    rig.until(1500);
    EXPECT_EQ(rig.changes, (Changes{"0 10_open start"}));

    Rig kept(example());
    kept.until(0);
    kept.view.tanks(6);
    kept.until(300);
    EXPECT_EQ(kept.last(), "300 40_assault army_ready") << "one that lasts it out does";
}

TEST(Manager, F_EnteringDefaultReArmsTheSituationsAndNoOtherStateDoes) {
    // The army is whole all along.  `attacked` takes it to `there`, which is `default` or is not.
    for (const bool is_default : {true, false}) {
        Rig rig(Doctrine{"a",
                         is_default ? "there" : "home",
                         60,
                         {{Fact::Attacked, "there"}, {Fact::ArmyReady, "b"}}});
        rig.view.tanks(6);
        rig.until(0);
        ++rig.view.hits_taken;
        rig.until(900);
        const Changes changes = is_default
                                    ? Changes{"0 a start", "60 there attacked", "120 b army_ready"}
                                    : Changes{"0 a start", "60 there attacked"};
        EXPECT_EQ(rig.changes, changes);
    }
    // It counts as true BECAUSE it still is: one that ends in the dwell is gone, as in rule e.
    Rig gone(Doctrine{"there", "there", 60, {{Fact::ArmyReady, "b"}}});
    gone.view.tanks(6);
    gone.until(0);
    gone.view.own.clear();
    gone.until(900);
    EXPECT_EQ(gone.changes, (Changes{"0 there start"}));
}

TEST(Manager, G_AChangeForgetsEverythingRemembered) {
    Rig rig(Doctrine{
        "a", "home", 60, {{Fact::Attacked, "b"}, {Fact::UnitBuilt, "c"}, {Fact::ArmyReady, "d"}}});
    rig.until(0);
    ++rig.view.hits_taken;
    ++rig.view.tally.built;
    rig.view.tanks(6);
    rig.until(1500);
    EXPECT_EQ(rig.changes, (Changes{"0 a start", "60 b attacked"}))
        << "the unit was built and the army whole in `a`: `b` has seen neither happen";
    ++rig.view.tally.built;
    rig.think();
    EXPECT_EQ(rig.last(), "1530 c unit_built");
}

// ---------------------------------------------------------------- the whole of it

namespace {
/// Open, fortify, assault, fortify, assault again: ten tanks of which the assault takes four, so
/// the reserve is six and `army_ready` never stops being true.
void play_the_loop(Rig& rig) {
    rig.plans["40_assault"] = strike(R"("tank", "tank", "tank", "tank")");
    rig.view.own_unit(UnitKind::DeployedRecycler, 100, 100);
    rig.view.tanks(10);
    rig.view.digger();
    rig.view.digger();
    rig.until(450);
    rig.view.digger();
    rig.until(1500);
}
} // namespace

TEST(Manager, TheExamplesLoopComesHomeAndAssaultsAgain) {
    Rig rig(example());
    play_the_loop(rig);
    EXPECT_EQ(rig.changes, (Changes{"0 10_open start", "480 20_fortify economy_ready",
                                    "780 40_assault army_ready", "1080 20_fortify plan_done",
                                    "1380 40_assault army_ready"}));
}

TEST(Manager, TheSameInputsTwiceGiveTheSameChanges) {
    Rig first(example());
    Rig second(example());
    play_the_loop(first);
    play_the_loop(second);
    ASSERT_GT(first.changes.size(), 2U);
    EXPECT_EQ(first.changes, second.changes);
    EXPECT_EQ(first.trace.str(), second.trace.str());
}

TEST(Manager, EveryChangeIsOneLineOfTheTrace) {
    Rig rig(example());
    play_the_loop(rig);
    Changes lines;
    std::istringstream in(rig.trace.str());
    for (std::string line; std::getline(in, line);) {
        if (line.find("manager: ") != std::string::npos) {
            lines.push_back(line);
        }
    }
    EXPECT_EQ(lines,
              (Changes{"[0] manager: 10_open (start)",
                       "[480] manager: 10_open -> 20_fortify (economy_ready), after 480 ticks",
                       "[780] manager: 20_fortify -> 40_assault (army_ready), after 300 ticks",
                       "[1080] manager: 40_assault -> 20_fortify (plan_done), after 300 ticks",
                       "[1380] manager: 20_fortify -> 40_assault (army_ready), after 300 ticks"}));
}

TEST(Manager, AskedWhenItsCommanderDoesNotThinkItStaysAndSeesNothing) {
    Rig rig(one_rule(Fact::ArmyReady));
    rig.view.tick = 7;
    EXPECT_TRUE(rig.manager.decide(rig.view, rig.commander).stay());
    EXPECT_EQ(rig.manager.state(), "") << "not even its start";
    rig.until(600);
    rig.view.tanks(6);
    rig.view.tick = 607;
    EXPECT_TRUE(rig.manager.decide(rig.view, rig.commander).stay());
    rig.view.own.clear();
    rig.until(900);
    EXPECT_EQ(rig.changes.size(), 1U);
}

// ---------------------------------------------------------------- the sim's counts

TEST(Manager, AHitOnABuildingIsBothBaseHitAndAttackedInTheSameStep) {
    // What `protekt-map check` warns by.
    Scenario scenario;
    scenario.seed = 7;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 108, 100});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 112, 101});
    Sim sim = Sim::create(scenario);
    const UnitId shooter = sim.units().at(0).id;
    const Unit* target = sim.find(sim.units().at(1).id);
    ASSERT_NE(target, nullptr);
    const auto x = target->x;
    const auto y = target->y;
    for (int i = 0; i < 900; ++i) {
        const Observation before = observe(sim, Side::Enemy);
        sim.enqueue(Order{shooter, orders::FireTowards{x, y}});
        sim.step();
        const Observation after = observe(sim, Side::Enemy);
        ASSERT_EQ(after.hits_taken - before.hits_taken,
                  after.tally.base_hits - before.tally.base_hits)
            << "tick " << after.tick << ": every hit here is on the factory";
    }
    EXPECT_GT(sim.tally(Side::Enemy).base_hits, 1U) << "nothing was hit: nothing is proved";
}

// ---------------------------------------------------------------- the doctrine, as it is written

namespace {
const std::string kExample = R"([doctrine.alien]
start   = "10_open"
default = "20_fortify"
dwell   = 300                  # ticks
when = [
  "base_hit -> 50_last_stand",  # above `attacked`

  "attacked -> 30_defend",
  "economy_ready -> 20_fortify", "army_ready -> 40_assault",
  "plan_done -> 20_fortify",
]
)";
const std::string kEnds = "start = \"a\"\ndefault = \"b\"\n";

std::string error_of(const std::string& rows) {
    return read_mission_settings("[doctrine.alien]\n" + rows).error;
}
void says(const std::string& error, const std::vector<std::string>& parts) {
    for (const std::string& part : parts) {
        EXPECT_NE(error.find(part), std::string::npos) << "wanted '" << part << "' in: " << error;
    }
}
} // namespace

TEST(MissionDoctrine, TheExampleReadsAsWrittenAndIsOneSides) {
    const auto read = read_mission_settings("[mission]\nabout = \"x\"\n" + kExample
                                            + "[thresholds.alien]\narmy = 8\n");
    ASSERT_EQ(read.error, "");
    EXPECT_EQ(read.doctrines.at(1), example());
    EXPECT_EQ(read.doctrines.at(0), std::nullopt);
    EXPECT_EQ(read.thresholds.at(1).army, 8) << "the tables after it are read as ever";

    const auto human
        = read_mission_settings("[doctrine.human]\n" + kEnds + "when = [\"scrap_short -> a\"]\n");
    ASSERT_EQ(human.error, "");
    EXPECT_EQ(human.doctrines.at(0), (Doctrine{"a", "b", 900, {{Fact::ScrapShort, "a"}}}))
        << "a dwell that is not said is 900";
    EXPECT_EQ(human.doctrines.at(1), std::nullopt);
}

TEST(MissionDoctrine, EveryFactMayHaveARule) {
    std::string rows = kEnds + "when = [";
    for (const FactRow& row : kFacts) {
        rows.append("\"").append(row.name).append(" -> a\",\n");
    }
    EXPECT_EQ(error_of(rows + "]\n"), "");
}

TEST(MissionDoctrine, AnUnknownEventIsRefusedWithTheList) {
    const std::string error = error_of(kEnds + "when = [\n\"attacked -> a\",\n\"atacked -> b\"]\n");
    says(error, {"line 6: ", "'atacked'"});
    for (const FactRow& row : kFacts) {
        says(error, {std::string(row.name)});
    }
    says(error_of(kEnds + "when = [\"attacked and scrap_short -> a\"]\n"),
         {"'attacked and scrap_short'"});
}

TEST(MissionDoctrine, ARuleThatIsNotEventToStateIsRefused) {
    for (const char* bad : {"attacked", "attacked ->", "-> a", "attacked > a", "attacked -> a -> b",
                            "attacked -> a b", "attacked -> ../a", ""}) {
        SCOPED_TRACE(bad);
        says(error_of(kEnds + "when = [\"" + bad + "\"]\n"), {"line 4: ", "event -> state"});
    }
}

TEST(MissionDoctrine, AMissingStartOrDefaultIsRefused) {
    says(error_of("default = \"b\"\n"), {"[doctrine.alien]", "'start'"});
    says(error_of("start = \"a\"\n"), {"[doctrine.alien]", "'default'"});
    says(error_of("start = \"a\"\n[look]\nx = 1\n"), {"[doctrine.alien]", "'default'"});
}

TEST(MissionDoctrine, TwoRulesForOneEventAreRefused) {
    says(error_of(kEnds + "when = [\"attacked -> a\",\n\"attacked -> b\"]\n"),
         {"line 5: ", "'attacked'", "two rules"});
}

TEST(MissionDoctrine, WhatElseIsNoDoctrineIsRefused) {
    says(error_of(kEnds + "armmy = 6\n"), {"line 4: ", "'armmy'", "start, default, dwell, when"});
    for (const char* bad : {"0", "-1", "216001", "\"900\"", "x", ""}) {
        SCOPED_TRACE(bad);
        says(error_of(kEnds + "dwell = " + bad + "\n"), {"line 4: ", "1..216000"});
    }
    for (const char* bad :
         {"\"attacked -> a\"", "[attacked]", "[\"attacked -> a\"",
          "[\"attacked -> a\" \"base_hit -> b\"]", "[\"attacked -> a\"] x", "[\"attacked -> a]"}) {
        SCOPED_TRACE(bad);
        says(error_of(kEnds + "when = " + bad + "\n"), {"line ", "'when'"});
    }
    says(error_of("start = a\n"), {"line 2: ", "'start'"});
    for (const char* bad : {"[doctrine]", "[doctrine.martian]"}) {
        says(read_mission_settings(std::string(bad) + "\n" + kEnds).error,
             {"line 1: ", bad, "[doctrine.human]", "[doctrine.alien]"});
    }
}

namespace {
/// A mission directory with an example doctrine and all of its states; the ground is looked for and
/// not read, so it may be empty.
class DoctrineDir : public ::testing::Test {
protected:
    void SetUp() override {
        static int counter = 0;
        dir_ = fs::path(::testing::TempDir())
               / ("protekt-g175-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
        write("map.map", "");
        write("active.toml", "");
        write("mission.toml", kExample);
        for (const char* state :
             {"10_open", "20_fortify", "30_defend", "40_assault", "50_last_stand"}) {
            write("states/" + std::string(state) + ".toml", strike("\"tank\""));
        }
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(dir_, ignored);
    }
    void write(const std::string& name, std::string_view text) const {
        const fs::path path = dir_ / name;
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }
    fs::path dir_;
};
} // namespace

TEST_F(DoctrineDir, IsReadWithEveryStateThereIs) {
    write("states/60_spare.toml", strike("\"tank\""));
    write("states/.60_spare.toml.swp", "x");
    write("states/notes.txt", "x");
    const Mission mission = find_mission(dir_);
    ASSERT_EQ(mission.error, "");
    EXPECT_EQ(mission.doctrines.at(1), example());
    EXPECT_EQ(mission.states, (Changes{"10_open", "20_fortify", "30_defend", "40_assault",
                                       "50_last_stand", "60_spare"}));
}

TEST_F(DoctrineDir, AStateWithNoFileIsRefusedByName) {
    fs::remove(dir_ / "states" / "30_defend.toml");
    says(find_mission(dir_).error, {"mission.toml", "[doctrine.alien]", "'30_defend'",
                                    (dir_ / "states" / "30_defend.toml").string()});
    fs::remove_all(dir_ / "states");
    says(find_mission(dir_).error, {"'10_open'"});
}

TEST_F(DoctrineDir, EveryStateIsReadAndABadOneIsRefusedByItsFile) {
    const auto refused = [this](const std::string& name, const std::string& text,
                                const std::vector<std::string>& parts) {
        write("states/" + name, text);
        const std::string error = find_mission(dir_).error;
        says(error, {(dir_ / "states" / name).string()});
        says(error, parts);
        fs::remove(dir_ / "states" / name);
    };
    refused("60_spare.toml", "[[script.waves]]\nnme = \"x\"\n", {"line 2"});
    refused("60_spare.toml", "", {});
    refused("60_spare.toml",
            "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 1\ndy = 1\n" + strike("\"tank\""),
            {"group"});
    refused("60_spare.toml",
            "[script.alien.economy]\nmine = true\n[script.human.economy]\nmine = true\n",
            {"[script]"});
}

TEST_F(DoctrineDir, AStateThatAttacksTheSideThatPlaysItIsRefused) {
    write("mission.toml", "[doctrine.human]\nstart = \"10_open\"\ndefault = \"10_open\"\n");
    says(find_mission(dir_).error,
         {(dir_ / "states" / "10_open.toml").string(), "a plan cannot attack itself"});
}

TEST_F(DoctrineDir, WithNoDoctrineTheStatesAreNobodys) {
    write("mission.toml", "[mission]\nabout = \"x\"\n");
    write("states/60_spare.toml", "nonsense");
    const Mission mission = find_mission(dir_);
    EXPECT_EQ(mission.error, "");
    EXPECT_TRUE(mission.states.empty());
}

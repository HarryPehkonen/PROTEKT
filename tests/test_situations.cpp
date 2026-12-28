// G172: THE SITUATIONS -- six named facts about one side, each true or false now, and the numbers a
// `mission.toml` tunes them with. Each is asked on both sides of its number. Nothing acts on one.
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/ai/situations.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/sim/alphabet.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::kThresholds;
using protekt::ai::ScriptedCommander;
using protekt::ai::Situations;
using protekt::ai::Thresholds;
using protekt::app::MissionSettings;
using protekt::app::read_mission_settings;

constexpr BaseTile kBase{100, 100};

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
    UnitView& own_unit(UnitKind kind, int x, int y) {
        own.push_back(unit_at(++last, kind, x, y, Side::Enemy));
        return own.back();
    }
    void foe(UnitKind kind, int x, int y, Sight sight = Sight::Seen) {
        enemy.push_back(unit_at(++last, kind, x, y, Side::Player));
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

bool holds(const Observation& view, Fact fact,
           const ScriptedCommander& commander = ScriptedCommander{},
           const Thresholds& thresholds = {}, std::optional<BaseTile> base = kBase) {
    return protekt::ai::situations(view, commander, thresholds, base).holds(fact);
}

Script plan_of(const std::string& text) {
    const auto plan = protekt::app::load_plan_data(text);
    EXPECT_TRUE(plan.ok) << plan.error;
    return plan.data.script;
}

} // namespace

TEST(Situations, EconomyReadyIsARecyclerDownAndThreeScavengersOnPools) {
    View view;
    view.own_unit(UnitKind::DeployedRecycler, 100, 100);
    view.digger();
    view.digger();
    EXPECT_FALSE(holds(view, Fact::EconomyReady)) << "two of three";
    view.own_unit(UnitKind::Scavenger, 50, 50);
    EXPECT_FALSE(holds(view, Fact::EconomyReady)) << "the third is still on its wheels";
    view.digger();
    EXPECT_TRUE(holds(view, Fact::EconomyReady));
    EXPECT_FALSE(holds(view, Fact::EconomyReady, ScriptedCommander{}, Thresholds{.scavengers = 4}));

    view.own.at(0).kind = UnitKind::Recycler;
    EXPECT_FALSE(holds(view, Fact::EconomyReady)) << "the recycler is on its wheels";
}

TEST(Situations, ArmyReadyIsSixArmedVehiclesFreeToBeSent) {
    View view;
    for (int i = 0; i < 5; ++i) {
        view.own_unit(UnitKind::Tank, 100 + i, 90);
    }
    view.own_unit(UnitKind::DeployedTurret, 90, 90);
    view.own_unit(UnitKind::GunTower, 80, 90);
    view.own_unit(UnitKind::Scavenger, 70, 90);
    view.own_unit(UnitKind::Tank, 60, 90).hp = 0;
    EXPECT_FALSE(holds(view, Fact::ArmyReady))
        << "a turret up, a gun tower, a scavenger and a wreck are no army";
    view.own_unit(UnitKind::RocketTank, 50, 90);
    EXPECT_TRUE(holds(view, Fact::ArmyReady));
    EXPECT_FALSE(holds(view, Fact::ArmyReady, ScriptedCommander{}, Thresholds{.army = 7}));
}

TEST(Situations, AGroupAtHomeIsArmyAndOneThatIsOutIsNot) {
    View view;
    for (int i = 0; i < 6; ++i) {
        view.own_unit(UnitKind::Tank, 100 + (4 * i), 90);
    }
    ScriptedCommander commander;
    commander.set_script(plan_of(R"([script.groups.strike]
units = ["tank", "tank", "tank", "tank"]
[[script.waves]]
name = "push"
delay = 60
who = "strike"
to = "human"
)"),
                         view);
    std::vector<Order> orders;
    commander.think(view, orders);
    ASSERT_EQ(commander.plan(view).groups.at(0).units.size(), 4U);
    EXPECT_TRUE(holds(view, Fact::ArmyReady, commander)) << "four at home and two in the reserve";
    view.tick = 60;
    commander.think(view, orders);
    ASSERT_TRUE(commander.plan(view).groups.at(0).out);
    EXPECT_FALSE(holds(view, Fact::ArmyReady, commander)) << "two are left";
    EXPECT_TRUE(holds(view, Fact::ArmyReady, commander, Thresholds{.army = 2}));
}

TEST(Situations, AUnitOfAHoldIsNotArmy) {
    View view;
    for (int i = 0; i < 6; ++i) {
        view.own_unit(UnitKind::Tank, 100 + (4 * i), 90);
    }
    ScriptedCommander commander;
    commander.set_script(plan_of(R"([script.points]
gate = [60, 60]
[[script.holds]]
at = "gate"
units = ["tank"]
)"),
                         view);
    std::vector<Order> orders;
    commander.think(view, orders);
    EXPECT_FALSE(holds(view, Fact::ArmyReady, commander));
    EXPECT_TRUE(holds(view, Fact::ArmyReady, commander, Thresholds{.army = 5}));
}

TEST(Situations, DefencesReadyIsEverySlotStandingAtItsSeat) {
    View view;
    view.own_unit(UnitKind::Tank, 100, 90);
    view.own_unit(UnitKind::Turret, 104, 90);
    EXPECT_FALSE(holds(view, Fact::DefencesReady)) << "no plan, so no holds";
    ScriptedCommander commander;
    commander.set_script(plan_of(R"([script.points]
gate = [60, 60]
wall = [80, 80]
[[script.holds]]
at = "gate"
units = ["tank"]
[[script.holds]]
at = "wall"
units = ["turret"]
)"),
                         view);
    std::vector<Order> orders;
    commander.think(view, orders);
    ASSERT_EQ(commander.plan(view).holds.at(0).filled, 1U);
    ASSERT_EQ(commander.plan(view).holds.at(1).filled, 1U);
    EXPECT_FALSE(holds(view, Fact::DefencesReady, commander)) << "both are on their way";
    const auto move = [&view](std::size_t at, int x, int y) {
        view.own.at(at)
            = unit_at(view.own.at(at).id.value, view.own.at(at).kind, x, y, Side::Enemy);
    };
    move(0, 61, 60);
    move(1, 80, 80);
    EXPECT_FALSE(holds(view, Fact::DefencesReady, commander)) << "the turret's gun is not up";
    view.own.at(1).kind = UnitKind::DeployedTurret;
    EXPECT_TRUE(holds(view, Fact::DefencesReady, commander));
    move(0, 65, 60);
    EXPECT_FALSE(holds(view, Fact::DefencesReady, commander)) << "the tank is off chasing";
    move(0, 60, 60);
    view.own.at(0).hp = 0;
    view.own.erase(view.own.begin());
    EXPECT_FALSE(holds(view, Fact::DefencesReady, commander)) << "the tank fell";
}

TEST(Situations, APlanWithNoHoldsHasNoDefences) {
    View view;
    view.own_unit(UnitKind::Tank, 100, 90);
    ScriptedCommander commander;
    commander.set_script(plan_of("[script.maintain]\ntank = 2\n"), view);
    std::vector<Order> orders;
    commander.think(view, orders);
    EXPECT_FALSE(holds(view, Fact::DefencesReady, commander));
}

TEST(Situations, ScrapShortIsUnderTheNumberAndNotAtIt) {
    View view;
    view.ore = 39;
    EXPECT_TRUE(holds(view, Fact::ScrapShort));
    view.ore = 40;
    EXPECT_FALSE(holds(view, Fact::ScrapShort));
    EXPECT_TRUE(holds(view, Fact::ScrapShort, ScriptedCommander{}, Thresholds{.keep_scrap = 41}));
    view.ore = 0;
    EXPECT_FALSE(holds(view, Fact::ScrapShort, ScriptedCommander{}, Thresholds{.keep_scrap = 0}))
        << "never short";
}

TEST(Situations, BaseThreatenedIsThreeArmedOnesSeenNearTheBase) {
    View view;
    view.own_unit(UnitKind::DeployedRecycler, 100, 100);
    view.foe(UnitKind::Tank, 130, 100); // on the rim: 30 tiles
    view.foe(UnitKind::Tank, 100, 80);
    EXPECT_FALSE(holds(view, Fact::BaseThreatened)) << "two of three";
    view.foe(UnitKind::Tank, 131, 100);
    EXPECT_FALSE(holds(view, Fact::BaseThreatened)) << "the third is a tile too far";
    EXPECT_TRUE(
        holds(view, Fact::BaseThreatened, ScriptedCommander{}, Thresholds{.base_radius = 31}));
    EXPECT_TRUE(
        holds(view, Fact::BaseThreatened, ScriptedCommander{}, Thresholds{.base_threatened = 2}));
    view.foe(UnitKind::Scavenger, 100, 101);
    EXPECT_FALSE(holds(view, Fact::BaseThreatened)) << "an unarmed one does not threaten";
    view.foe(UnitKind::Tank, 100, 102, Sight::Stale);
    EXPECT_FALSE(holds(view, Fact::BaseThreatened)) << "a stale one is where something was";
    view.foe(UnitKind::Tank, 100, 103, Sight::Unseen);
    EXPECT_FALSE(holds(view, Fact::BaseThreatened)) << "nobody has seen this one";
    view.foe(UnitKind::Tank, 100, 104);
    EXPECT_TRUE(holds(view, Fact::BaseThreatened));
}

TEST(Situations, TheBaseIsTheRecyclerThatIsDownElseTheSidesOwnTile) {
    View view;
    view.own_unit(UnitKind::Recycler, 200, 200);
    for (int i = 0; i < 3; ++i) {
        view.foe(UnitKind::Tank, 200 + i, 205);
    }
    EXPECT_FALSE(holds(view, Fact::BaseThreatened)) << "a recycler on its wheels is no base";
    EXPECT_TRUE(holds(view, Fact::BaseThreatened, ScriptedCommander{}, {}, BaseTile{190, 200}));
    EXPECT_FALSE(holds(view, Fact::BaseThreatened, ScriptedCommander{}, {}, std::nullopt))
        << "it has no base";
    view.own.at(0).kind = UnitKind::DeployedRecycler;
    EXPECT_TRUE(holds(view, Fact::BaseThreatened));
    view.own.at(0) = unit_at(1, UnitKind::DeployedRecycler, 20, 20, Side::Enemy);
    EXPECT_FALSE(holds(view, Fact::BaseThreatened, ScriptedCommander{}, {}, BaseTile{190, 200}))
        << "the tile is not the base while a recycler is down elsewhere";
}

TEST(Situations, AHarvesterIsSightedInEitherFormAndNotRemembered) {
    View view;
    view.foe(UnitKind::Tank, 10, 10);
    view.foe(UnitKind::Scavenger, 10, 12, Sight::Stale);
    EXPECT_FALSE(holds(view, Fact::HarvesterSighted));
    view.foe(UnitKind::DeployedScavenger, 10, 14);
    EXPECT_TRUE(holds(view, Fact::HarvesterSighted));
    EXPECT_FALSE(holds(view, Fact::HarvesterSighted, ScriptedCommander{},
                       Thresholds{.harvester_sighted = 2}));
    view.foe(UnitKind::Scavenger, 10, 16);
    EXPECT_TRUE(holds(view, Fact::HarvesterSighted, ScriptedCommander{},
                      Thresholds{.harvester_sighted = 2}));
}

TEST(Situations, WithTheKnowledgeModelOffEveryLivingEnemyIsSeen) {
    View view;
    view.foe(UnitKind::Scavenger, 10, 10, Sight::Unseen);
    EXPECT_FALSE(holds(view, Fact::HarvesterSighted));
    view.fog = false;
    view.sightings.clear();
    view.remembered.clear();
    EXPECT_TRUE(holds(view, Fact::HarvesterSighted));
}

TEST(SituationsReport, HasOneRowASituationInTheTablesOrder) {
    View view;
    view.ore = 40;
    view.own_unit(UnitKind::DeployedRecycler, 100, 100);
    view.digger();
    view.digger();
    const auto rows = [&view](const protekt::app::SituationRules& rules) {
        const std::string text = protekt::app::situation_report(view, ScriptedCommander{}, 256, 256,
                                                                Side::Enemy, rules);
        std::vector<std::string> found;
        for (std::size_t at = text.find("\nsituation "); at != std::string::npos;
             at = text.find("\nsituation ", at + 1)) {
            found.push_back(text.substr(at + 11, text.find('\n', at + 1) - at - 11));
        }
        return found;
    };
    EXPECT_EQ(rows({}), (std::vector<std::string>{"economy_ready 0", "army_ready 0",
                                                  "defences_ready 0", "scrap_short 0",
                                                  "base_threatened 0", "harvester_sighted 0"}));
    view.digger();
    EXPECT_EQ(rows({}).at(0), "economy_ready 1") << "the third has dug in";
    EXPECT_EQ(
        rows({Thresholds{.scavengers = 4, .keep_scrap = 50}, kBase}),
        (std::vector<std::string>{"economy_ready 0", "army_ready 0", "defences_ready 0",
                                  "scrap_short 1", "base_threatened 0", "harvester_sighted 0"}))
        << "the mission's numbers are the ones it is judged by";
}

// ---- the table in mission.toml

TEST(MissionThresholds, AreReadASideAndWhatIsNotSaidIsTheDefault) {
    const MissionSettings read = read_mission_settings(R"([mission]
about = "x"
[thresholds.alien]
scavengers = 5   # a comment
army = 12
keep_scrap = 0
base_threatened = 4
base_radius = 45
harvester_sighted = 2
[thresholds.human]
army = 1
)");
    ASSERT_EQ(read.error, "");
    EXPECT_EQ(read.thresholds.at(1), (Thresholds{5, 12, 0, 4, 45, 2}));
    EXPECT_EQ(read.thresholds.at(0), (Thresholds{.army = 1}));
    const Thresholds fresh;
    EXPECT_EQ(fresh, (Thresholds{3, 6, 40, 3, 30, 1})) << "the ruled defaults";
}

TEST(MissionThresholds, ABadNameIsRefusedWithTheListAndABadNumberWithItsRange) {
    const auto error = [](const std::string& row) {
        return read_mission_settings("[thresholds.alien]\n" + row + "\n").error;
    };
    const std::string name = error("armmy = 6");
    EXPECT_EQ(name.find("line 2: "), 0U) << name;
    EXPECT_NE(name.find("'armmy'"), std::string::npos) << name;
    for (const auto& row : kThresholds) {
        EXPECT_NE(name.find(row.name), std::string::npos) << row.name << " is not in: " << name;
    }
    EXPECT_NE(error("army_ready = 6"), "") << "the situation's name is not its number's";
    for (const char* bad : {"army = 0", "army = -1", "army = 101", "army = 6.5", "army = \"6\"",
                            "army = true", "army = six", "army =", "keep_scrap = -1",
                            "base_radius = 0", "army = 99999999999999999999"}) {
        const std::string why = error(bad);
        EXPECT_EQ(why.find("line 2: "), 0U) << bad << ": " << why;
        EXPECT_NE(why.find("whole number"), std::string::npos) << bad << ": " << why;
    }
    EXPECT_NE(error("army = 101").find("1..100"), std::string::npos) << error("army = 101");
    EXPECT_NE(error("army = 1\narmy = 2"), "") << "given twice";
}

TEST(MissionThresholds, EveryOtherTableStaysAcceptedAndUnread) {
    const MissionSettings read
        = read_mission_settings("[doctrine.alien]\narmmy = 6\n[look]\narmy = 0\n");
    EXPECT_EQ(read.error, "");
    EXPECT_EQ(read.thresholds.at(0), Thresholds{});
    EXPECT_EQ(read.thresholds.at(1), Thresholds{});
}

// ---- the one name table

TEST(Alphabet, IsEightEventsAndSixSituationsEachNamedOnce) {
    std::set<std::string_view> names;
    std::set<Fact> facts;
    std::size_t situations = 0;
    for (const FactRow& row : kFacts) {
        EXPECT_TRUE(names.insert(row.name).second) << row.name;
        EXPECT_TRUE(facts.insert(row.when).second) << row.name;
        EXPECT_NE(row.when, Fact::Tick) << "a clock is no fact";
        situations += row.sort == FactSort::Situation ? 1 : 0;
    }
    EXPECT_EQ(names.size(), 14U);
    EXPECT_EQ(situations, 6U);
    EXPECT_EQ(names.count("wave_sent"), 1U);
    EXPECT_FALSE(Situations{}.holds(Fact::Attacked));
}

TEST(Alphabet, AWavesWhenTakesNoSituationAndSaysSoByName) {
    const auto refusal = [](std::string_view word) {
        const auto parse
            = protekt::app::load_scenario_data("[[group]]\nkind = \"tank\"\ncount = 2\ndx = 8\ndy "
                                               "= 2\n[[script.waves]]\nname = \"w\"\n"
                                               "to = \"human\"\nunits = [\"tank\"]\nwhen = \""
                                               + std::string(word) + "\"\n");
        EXPECT_FALSE(parse.ok) << word;
        return parse.error;
    };
    for (const FactRow& row : kSituations) {
        const std::string error = refusal(row.name);
        EXPECT_NE(error.find("\"" + std::string(row.name) + "\" is a situation"), std::string::npos)
            << error;
        EXPECT_NE(error.find("\"attacked\" ("), std::string::npos) << "the list too: " << error;
    }
    const std::string sent = refusal("wave_sent");
    EXPECT_NE(sent.find("'after'"), std::string::npos) << sent;
}

TEST(Alphabet, TheCommandLineReferenceNamesEveryFactAndEveryThreshold) {
    std::string doc;
    ASSERT_TRUE(protekt::app::read_file(
        std::filesystem::path(PROTEKT_SOURCE_DIR) / "docs" / "CLI.md", doc));
    for (const FactRow& row : kFacts) {
        EXPECT_NE(doc.find("`" + std::string(row.name) + "`"), std::string::npos) << row.name;
    }
    for (const auto& row : kThresholds) {
        EXPECT_NE(doc.find("`" + std::string(row.name) + "`"), std::string::npos) << row.name;
    }
}

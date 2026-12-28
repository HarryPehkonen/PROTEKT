// G83: THE SITUATION REPORT. A strategist outside the simulation reads a FILE: what the enemy
// commander knows (its bank, its units, the player's units its radars have reached, the pools)
// and what it plans (phase, waves, named points). The tests read the file back and compare
// every number with the sim's own, so a report that drifts from the sim fails here.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;
using protekt::app::situation_report;
using protekt::app::write_situation_report;

constexpr std::uint64_t kSeed = 42;
constexpr int kW = 128;
constexpr int kH = 128;

const std::string kScenario = R"([[group]]
kind = "tank"
count = 2
dx = 8
dy = 2

[[group]]
kind = "factory"
count = 1
dx = 0
dy = 0

[[group]]
kind = "scavenger"
count = 1
dx = 1
dy = -3

[[group]]
kind = "recycler"
count = 1
dx = -3
dy = -3

[human]
litter = 7

[alien]
litter = 30

[script]

[script.points]
east_gate = [60, 20]

[[script.waves]]
name  = "first probe"
at    = 300
to    = "east_gate"
units = ["tank"]

[[script.waves]]
name  = "the big one"
after = "first probe"
delay = 900
to    = "human"
units = ["tank"]
)";

/// What a strategist's parser would read back out of the text.
struct Parsed {
    std::map<std::string, std::string> single; ///< tick, side, map, scrap, phase, pools, litter
    std::vector<std::string> own;
    std::vector<std::string> counts; ///< G136: `own-count NAME N deployed M`
    std::vector<std::string> contacts;
    std::vector<std::string> events;
    std::vector<std::string> maintain;
    std::vector<std::string> groups;
    std::vector<std::string> pools;
    std::vector<std::string> waves;
    std::vector<std::string> points;
    std::vector<std::string> comments;
    bool ends{false};
};

Parsed parse(const std::string& text) {
    Parsed parsed;
    std::istringstream in(text);
    std::string row;
    while (std::getline(in, row)) {
        if (row.empty()) {
            continue;
        }
        if (row[0] == '#') {
            parsed.comments.push_back(row);
            continue;
        }
        const std::size_t space = row.find(' ');
        const std::string key = row.substr(0, space);
        const std::string rest = space == std::string::npos ? "" : row.substr(space + 1);
        if (key == "own-count") {
            parsed.counts.push_back(rest);
        } else if (key == "own") {
            parsed.own.push_back(rest);
        } else if (key == "contact") {
            parsed.contacts.push_back(rest);
        } else if (key == "event") {
            parsed.events.push_back(rest);
        } else if (key == "maintain") {
            parsed.maintain.push_back(rest);
        } else if (key == "group") {
            parsed.groups.push_back(rest);
        } else if (key == "pool") {
            parsed.pools.push_back(rest);
        } else if (key == "wave") {
            parsed.waves.push_back(rest);
        } else if (key == "point") {
            parsed.points.push_back(rest);
        } else if (key == "end") {
            parsed.ends = true;
        } else {
            parsed.single[key] = rest;
        }
    }
    return parsed;
}

struct Rig {
    Sim sim;
    ScriptedCommander enemy;
    ScenarioData data;
    explicit Rig(bool fog = false) : sim(Sim::create(skirmish(kSeed, make(fog)))) {
        data = make(fog);
        enemy.set_script(data.script, observe(sim, Side::Enemy));
    }
    static ScenarioData make(bool fog) {
        auto parse_result = protekt::app::load_scenario_data(kScenario);
        EXPECT_TRUE(parse_result.ok) << parse_result.error;
        parse_result.data.sight = fog;
        return parse_result.data;
    }
    void run(Tick ticks) {
        for (Tick t = 0; t < ticks; ++t) {
            std::vector<Order> orders;
            enemy.think(observe(sim, Side::Enemy), orders);
            for (const Order& order : orders) {
                sim.enqueue(order);
            }
            sim.step();
        }
    }
    [[nodiscard]] std::size_t living(Side side) const {
        return static_cast<std::size_t>(
            std::count_if(sim.units().begin(), sim.units().end(), [&](const Unit& unit) {
                return unit.alive && unit.side == side && unit.kind != UnitKind::PowerLung;
            }));
    }
};

TEST(SituationReport, ScrapAndUnitCountsEqualTheSims) {
    Rig rig;
    rig.run(400);
    const Observation view = observe(rig.sim, Side::Enemy);
    const Parsed parsed = parse(situation_report(view, rig.enemy, kW, kH));

    EXPECT_TRUE(parsed.ends);
    EXPECT_EQ(parsed.single.at("tick"), std::to_string(rig.sim.tick()));
    EXPECT_EQ(parsed.single.at("scrap"), std::to_string(rig.sim.ore(Side::Enemy)) + " capacity "
                                             + std::to_string(rig.sim.capacity(Side::Enemy)));
    EXPECT_EQ(parsed.own.size(), rig.living(Side::Enemy));
    EXPECT_EQ(parsed.contacts.size(), rig.living(Side::Player));
    EXPECT_EQ(parsed.pools.size(), rig.sim.pools().size());
    EXPECT_EQ(parsed.single.at("map"), "128 128");
    EXPECT_GT(rig.sim.ore(Side::Enemy), 0U); // a report of zero would pass for any bug
}

TEST(SituationReport, EachUnitLineIsTheSimsOwn) {
    Rig rig;
    rig.run(400);
    const Parsed parsed = parse(situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH));
    std::size_t at = 0;
    for (const Unit& unit : rig.sim.units()) {
        if (!unit.alive || unit.side != Side::Enemy || unit.kind == UnitKind::PowerLung) {
            continue;
        }
        ASSERT_LT(at, parsed.own.size());
        std::istringstream row(parsed.own[at++]);
        std::string id;
        std::string kind;
        int x = 0;
        int y = 0;
        std::string hp_word;
        unsigned hp = 0;
        row >> id >> kind >> x >> y >> hp_word >> hp;
        EXPECT_EQ(id, std::to_string(unit.id.value));
        EXPECT_EQ(kind, to_string(unit.kind));
        EXPECT_EQ(x, unit.x.floor_int());
        EXPECT_EQ(y, unit.y.floor_int());
        EXPECT_EQ(hp, unit.hp);
    }
    EXPECT_EQ(at, parsed.own.size());
}

TEST(SituationReport, SaysWhatTheCommanderPlans) {
    Rig rig;
    const Parsed before = parse(situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH));
    EXPECT_EQ(before.single.at("phase"), "holding");
    ASSERT_EQ(before.points.size(), 1U);
    EXPECT_EQ(before.points[0], "east_gate 60 20");
    ASSERT_EQ(before.waves.size(), 2U);
    EXPECT_NE(before.waves[0].find("due 300 sent 0"), std::string::npos) << before.waves[0];
    EXPECT_NE(before.waves[1].find("due unknown sent 0"), std::string::npos) << before.waves[1];
    EXPECT_NE(before.waves[1].find("name the big one"), std::string::npos);

    rig.run(305); // "first probe" goes at its first think at or after tick 300
    const Parsed after = parse(situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH));
    EXPECT_EQ(after.single.at("phase"), "attacking");
    EXPECT_NE(after.waves[0].find("sent 1"), std::string::npos) << after.waves[0];
    EXPECT_EQ(rig.enemy.sent_wave_names(), std::vector<std::string>{"first probe"});
    EXPECT_NE(after.waves[1].find("due 1200"), std::string::npos) << after.waves[1];
}

TEST(SituationReport, SaysWhatItLeavesOutAndHasNoFloatingPoint) {
    Rig rig;
    rig.run(50);
    const std::string text = situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH);
    const Parsed parsed = parse(text);
    ASSERT_FALSE(parsed.comments.empty());
    EXPECT_NE(text.find("# left out:"), std::string::npos);
    // The player's bank is the other side's ledger: it appears nowhere. Its 7 scrap would show as
    // a "scrap 7" line; the only scrap line is the enemy's own.
    for (std::size_t i = 1; i + 1 < text.size(); ++i) {
        const bool decimal = text[i] == '.'
                             && std::isdigit(static_cast<unsigned char>(text[i - 1])) != 0
                             && std::isdigit(static_cast<unsigned char>(text[i + 1])) != 0;
        EXPECT_FALSE(decimal) << "a decimal point at " << i;
    }
    EXPECT_EQ(text.find("scrap 7 "), std::string::npos);
    EXPECT_EQ(parsed.single.at("pools"), "infinite");
}

TEST(SituationReport, WritesTheFileWhole_AndTwiceReplacesIt) {
    Rig rig;
    const auto path = std::filesystem::temp_directory_path() / "protekt_g83_report.txt";
    std::filesystem::remove(path);
    const std::string first = situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH);
    ASSERT_TRUE(write_situation_report(path, first));
    rig.run(10);
    const std::string second = situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH);
    ASSERT_TRUE(write_situation_report(path, second));
    std::ifstream in(path, std::ios::binary);
    const std::string read((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(read, second);
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(path.string() + ".part")));
    std::filesystem::remove(path);
}

TEST(SituationReport, WritingOneChangesNothingInTheBattle) {
    Rig with;
    Rig without;
    for (int i = 0; i < 6; ++i) {
        (void)situation_report(observe(with.sim, Side::Enemy), with.enemy, kW, kH);
        with.run(100);
        without.run(100);
    }
    EXPECT_EQ(with.sim.state_hash(), without.sim.state_hash());
}

} // namespace

namespace {

/// A hand-built own list: `deployed` is how many of the `count` stand in their deployed form.
void add_units(Observation& view, UnitKind plain, int count, int deployed) {
    for (int i = 0; i < count; ++i) {
        UnitView unit;
        unit.id = UnitId{static_cast<std::uint32_t>(view.own.size() + 1)};
        unit.kind = i < deployed ? deployed_form(plain) : plain;
        unit.side = Side::Enemy;
        unit.hp = 10;
        view.own.push_back(unit);
    }
}

} // namespace

// G136: a deployed turret is a turret. His dump: three turrets, two of them deployed.
TEST(SituationReport, ADeployedTurretCountsAsATurret) {
    Observation view;
    add_units(view, UnitKind::Tank, 3, 0);
    add_units(view, UnitKind::Turret, 3, 2);
    add_units(view, UnitKind::Scavenger, 4, 3);
    add_units(view, UnitKind::Recycler, 2, 2);
    ScriptedCommander commander;
    const Parsed parsed = parse(situation_report(view, commander, kW, kH));
    ASSERT_EQ(parsed.counts.size(), 4U);
    EXPECT_EQ(parsed.counts.at(0), "tank 3 deployed 0");
    EXPECT_EQ(parsed.counts.at(1), "turret 3 deployed 2");
    EXPECT_EQ(parsed.counts.at(2), "scavenger 4 deployed 3");
    EXPECT_EQ(parsed.counts.at(3), "recycler 2 deployed 2");
    // the detail is still there, and still names the kind as the sim does
    ASSERT_EQ(parsed.own.size(), 12U);
    int deployed_rows = 0;
    for (const std::string& row : parsed.own) {
        deployed_rows += row.find(" deployedturret ") != std::string::npos ? 1 : 0;
    }
    EXPECT_EQ(deployed_rows, 2);
}

TEST(SituationReport, NoUnitsNoCountLines) {
    Observation view;
    ScriptedCommander commander;
    EXPECT_TRUE(parse(situation_report(view, commander, kW, kH)).counts.empty());
}

// G171: ONLY WHAT THE SIDE KNOWS. An enemy its radars reach is `seen`; one they have lost is
// `stale`, where and as it was last seen, until its `stale` tick; one never reached has no row.
namespace {

Sim two_tanks(int players_x, bool fog) {
    Scenario scenario{
        kSeed,
        {{UnitKind::Tank, Side::Player, players_x, 50}, {UnitKind::Tank, Side::Enemy, 50, 50}}};
    scenario.sight = fog;
    return Sim::create(scenario);
}

Parsed enemy_report(const Sim& sim) {
    const ScriptedCommander commander;
    return parse(situation_report(observe(sim, Side::Enemy), commander, kW, kH));
}

/// The one row a contact of `unit` makes, spelled out.
std::string contact_row(const Unit& unit, Tick seen, const std::string& state) {
    return std::to_string(unit.id.value) + " tank " + std::to_string(unit.x.floor_int()) + ' '
           + std::to_string(unit.y.floor_int()) + " hp " + std::to_string(unit.hp) + " seen "
           + std::to_string(seen) + " stale " + std::to_string(seen + 900) + " state " + state;
}

} // namespace

TEST(SituationContacts, AnEnemyNoRadarHasReachedIsNotInTheFile) {
    const protekt::world::ScopedGround ground{protekt::testing::level_ground()};
    Sim sim = two_tanks(140, true);
    sim.step();
    ASSERT_EQ(observe(sim, Side::Enemy).enemy.size(), 1U) << "the truth is there to be leaked";
    const ScriptedCommander commander;
    const std::string text = situation_report(observe(sim, Side::Enemy), commander, kW, kH);
    EXPECT_TRUE(text.starts_with("protekt-situation 2\n")) << text;
    EXPECT_TRUE(parse(text).contacts.empty()) << text;
    EXPECT_EQ(text.find("\nenemy "), std::string::npos) << text;
    EXPECT_EQ(text.find("140 50"), std::string::npos) << text;
}

TEST(SituationContacts, OneSeenAndLostStandsWhereItWasLastSeenUntilItsStaleTick) {
    const protekt::world::ScopedGround ground{protekt::testing::level_ground()};
    Sim sim = two_tanks(80, true);
    sim.step();
    const UnitId tank = sim.units()[0].id;
    EXPECT_EQ(enemy_report(sim).contacts,
              std::vector<std::string>{contact_row(sim.units()[0], sim.tick(), "seen")});

    sim.enqueue(Order{tank, orders::MoveTo{Fixed::from_int(140), Fixed::from_int(50)}});
    Unit last = sim.units()[0]; // as the last tick that reached it had it
    while (sim.sighting(Side::Enemy, tank).sight == Sight::Seen) {
        last = sim.units()[0];
        ASSERT_LT(sim.tick(), 1000U) << "it never drove out of reach";
        sim.step();
    }
    const Tick seen = sim.tick() - 1;
    const std::vector<std::string> stale{contact_row(last, seen, "stale")};
    for (int i = 0; i < 200; ++i) {
        sim.step();
    }
    ASSERT_GT(sim.units()[0].x.floor_int(), last.x.floor_int() + 10) << "it is not there any more";
    EXPECT_EQ(enemy_report(sim).contacts, stale);
    while (sim.tick() < seen + kSightMemoryTicks) {
        sim.step();
    }
    EXPECT_EQ(enemy_report(sim).contacts, stale) << "its `stale` tick is the last it is known";
    sim.step();
    EXPECT_TRUE(enemy_report(sim).contacts.empty());
}

TEST(SituationContacts, AStaleOneKeepsTheHitPointsItWasSeenWith) {
    Observation view;
    view.tick = 500;
    view.fog = true;
    UnitView now;
    now.id = UnitId{7};
    now.kind = UnitKind::Scout;
    now.x = 90;
    now.y = 91;
    now.hp = 12;
    UnitView then = now;
    then.x = 30;
    then.y = 31;
    then.hp = 40;
    view.enemy = {now};
    view.remembered = {then};
    view.sightings = {Sighting{Sight::Stale, 200}};
    const ScriptedCommander commander;
    EXPECT_EQ(parse(situation_report(view, commander, kW, kH)).contacts,
              std::vector<std::string>{"7 scout 30 31 hp 40 seen 200 stale 1100 state stale"});
}

TEST(SituationContacts, WithFogOffEveryLivingEnemyIsSeenNow) {
    Rig rig;
    rig.run(400);
    const Parsed parsed = parse(situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH));
    std::vector<std::string> expected;
    for (const Unit& unit : rig.sim.units()) {
        if (unit.alive && unit.side == Side::Player && unit.kind != UnitKind::PowerLung) {
            expected.push_back(std::to_string(unit.id.value) + ' ' + to_string(unit.kind) + ' '
                               + std::to_string(unit.x.floor_int()) + ' '
                               + std::to_string(unit.y.floor_int()) + " hp "
                               + std::to_string(unit.hp) + " seen 400 stale 1300 state seen");
        }
    }
    ASSERT_FALSE(expected.empty());
    EXPECT_EQ(parsed.contacts, expected);
}

TEST(SituationContacts, TwoRunsGiveTheSameBytesAndTheReportMovesNoBattle) {
    Rig one(true);
    Rig two(true);
    Rig silent(true);
    std::size_t rows = 0;
    for (int i = 0; i < 6; ++i) {
        one.run(300);
        two.run(300);
        silent.run(300);
        const std::string text = situation_report(observe(one.sim, Side::Enemy), one.enemy, kW, kH);
        EXPECT_EQ(text, situation_report(observe(two.sim, Side::Enemy), two.enemy, kW, kH));
        rows += parse(text).contacts.size();
    }
    EXPECT_GT(rows, 0U) << "nobody met anybody, so the rows compared nothing";
    EXPECT_EQ(one.sim.state_hash(), silent.sim.state_hash());
}

TEST(SituationRows, TheSidesOwnCountsAreOneEventRowEach) {
    Observation view;
    view.hits_taken = 11;
    view.tally = SideTally{5, 3, 2};
    const ScriptedCommander commander;
    EXPECT_EQ(parse(situation_report(view, commander, kW, kH)).events,
              (std::vector<std::string>{"hits_taken 11", "built 5", "destroyed 3", "base_hits 2"}));
}

TEST(SituationRows, MinimumsTaskGroupsAndTheReserve) {
    const auto plan = protekt::app::load_plan_data(R"([script.maintain]
turret = 4
tank = 6
scout = 1

[script.groups.strike]
units = ["tank", "tank", "tank"]

[script.groups.eyes]
units = ["scout"]

[[script.waves]]
name = "push"
delay = 60
who = "strike"
to = "human"
)");
    ASSERT_TRUE(plan.ok) << plan.error;
    Observation view;
    add_units(view, UnitKind::Tank, 2, 0);      // 1 2
    add_units(view, UnitKind::Turret, 3, 2);    // 3 4 5
    add_units(view, UnitKind::Factory, 1, 0);   // 6: a building is in nobody's reserve
    add_units(view, UnitKind::Scavenger, 2, 1); // 7, deployed and so a building; 8
    ScriptedCommander commander;
    commander.set_script(plan.data.script, view);
    std::vector<Order> orders;
    commander.think(view, orders);
    Parsed parsed = parse(situation_report(view, commander, kW, kH));
    EXPECT_EQ(parsed.maintain,
              (std::vector<std::string>{"turret have 3 want 4", "tank have 2 want 6",
                                        "scout have 0 want 1"}));
    EXPECT_EQ(parsed.groups,
              (std::vector<std::string>{"slots 3 filled 2 state home units 1 2 name strike",
                                        "slots 1 filled 0 state home units none name eyes"}));
    ASSERT_EQ(parsed.single.count("reserve"), 1U);
    EXPECT_EQ(parsed.single.at("reserve"), "4") << "three turrets and a scavenger";
    EXPECT_EQ(parsed.single.at("units"), "6 / 100") << "the reserve is counted as the cap counts";

    view.tick = 60;
    commander.think(view, orders);
    parsed = parse(situation_report(view, commander, kW, kH));
    ASSERT_EQ(parsed.groups.size(), 2U);
    EXPECT_EQ(parsed.groups[0], "slots 3 filled 2 state out units 1 2 name strike");
    EXPECT_EQ(parsed.single.at("reserve"), "4") << "a group that is out still owns its units";
}

TEST(SituationRows, APlanWithoutMinimumsOrGroupsHasNoSuchRows) {
    Rig rig;
    const Parsed parsed = parse(situation_report(observe(rig.sim, Side::Enemy), rig.enemy, kW, kH));
    EXPECT_TRUE(parsed.maintain.empty());
    EXPECT_TRUE(parsed.groups.empty());
}

#if !defined(__SANITIZE_THREAD__) // the Vulkan driver races inside itself under ThreadSanitizer
namespace {

class SituationWatch : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = std::filesystem::path(::testing::TempDir())
               / (std::string("protekt_g171_")
                  + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(dir_);
        std::filesystem::create_directories(dir_);
        std::ofstream(dir_ / "both.toml") << R"([[group]]
kind = "tank"
count = 2
dx = 6
dy = 0

[[group]]
kind = "recycler"
count = 1
dx = 0
dy = 0

[script.human.points.of.human]
out = [12, 0]
[[script.human.holds]]
at = "out"
units = ["tank"]

[script.alien.points.of.alien]
out = [-12, 0]
[[script.alien.holds]]
at = "out"
units = ["tank"]
)";
    }
    void TearDown() override { std::filesystem::remove_all(dir_); }

    /// Watches 330 ticks; the battle's last tick and hash as the capture line gives them.
    std::string watch(const std::vector<std::string>& extra) {
        std::vector<std::string> words{"--headless",
                                       "--no-sound",
                                       "--seed",
                                       "42",
                                       "--frames",
                                       "11",
                                       "--ticks-per-frame",
                                       "30",
                                       "--width",
                                       "32",
                                       "--height",
                                       "24",
                                       "--watch",
                                       "--scenario",
                                       (dir_ / "both.toml").string(),
                                       "--capture",
                                       (dir_ / "w.ppm").string()};
        words.insert(words.end(), extra.begin(), extra.end());
        const std::vector<std::string_view> args(words.begin(), words.end());
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(protekt::app::run_game_cli(args, out, err), 0) << err.str();
        err_ = err.str();
        const std::size_t at = out.str().find(", tick ");
        return at == std::string::npos ? "" : out.str().substr(at);
    }

    std::filesystem::path dir_;
    std::string err_;
};

} // namespace

TEST_F(SituationWatch, WritesOneFileASideAndTheBattleIsTheSame) {
    const std::string path = (dir_ / "report").string();
    const std::string with = watch({"--situation-report", path});
    EXPECT_NE(with.find("tick 330, hash "), std::string::npos) << with;
    EXPECT_EQ(with, watch({})) << "a report moved the battle";

    EXPECT_FALSE(std::filesystem::exists(path)) << "one file a side, and no third";
    std::array<std::string, 2> texts;
    ASSERT_TRUE(protekt::app::read_file(path + ".human", texts[0]));
    ASSERT_TRUE(protekt::app::read_file(path + ".alien", texts[1]));
    EXPECT_NE(texts[0], texts[1]);
    const std::array<Parsed, 2> sides{parse(texts[0]), parse(texts[1])};
    EXPECT_EQ(sides[0].single.at("side"), "player");
    EXPECT_EQ(sides[1].single.at("side"), "enemy");
    for (const Parsed& side : sides) {
        EXPECT_EQ(side.single.at("tick"), "300");
        EXPECT_TRUE(side.contacts.empty()) << "the bases are out of each other's reach";
        EXPECT_EQ(side.own.size(), 3U);
    }
    for (const std::string& row : sides[0].own) {
        EXPECT_EQ(std::count(sides[1].own.begin(), sides[1].own.end(), row), 0) << row;
    }
}

TEST_F(SituationWatch, WithFogOffEachFileHasTheOthersUnits) {
    const std::string path = (dir_ / "report").string();
    (void)watch({"--situation-report", path, "--no-fog"});
    for (const std::string side : {".human", ".alien"}) {
        std::string text;
        ASSERT_TRUE(protekt::app::read_file(path + side, text));
        EXPECT_EQ(parse(text).contacts.size(), 3U) << text;
    }
}

TEST_F(SituationWatch, AFileThatCannotBeWrittenIsSaidOnceASide) {
    const std::string path = (dir_ / "no_such_directory" / "report").string();
    (void)watch({"--situation-report", path});
    for (const std::string side : {".human", ".alien"}) {
        std::string said = "cannot write situation report '" + path;
        said += side + "'";
        const std::size_t at = err_.find(said);
        ASSERT_NE(at, std::string::npos) << err_;
        EXPECT_EQ(err_.find(said, at + 1), std::string::npos) << err_;
    }
}
#endif

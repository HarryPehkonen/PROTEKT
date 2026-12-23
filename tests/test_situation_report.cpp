// G83: THE SITUATION REPORT. A strategist outside the simulation reads a FILE: what the enemy
// commander knows (its bank, its units, the player's units as the Observation lists them, the
// pools) and what it plans (phase, waves, named points). The tests read the file back and compare
// every number with the sim's own, so a report that drifts from the sim fails here.
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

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
    std::vector<std::string> enemy;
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
        } else if (key == "enemy") {
            parsed.enemy.push_back(rest);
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
    Rig() : sim(Sim::create(skirmish(kSeed, make()))) {
        data = make();
        enemy.set_script(data.script, observe(sim, Side::Enemy));
    }
    static ScenarioData make() {
        const auto parse_result = protekt::app::load_scenario_data(kScenario);
        EXPECT_TRUE(parse_result.ok) << parse_result.error;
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
    EXPECT_EQ(parsed.enemy.size(), rig.living(Side::Player));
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

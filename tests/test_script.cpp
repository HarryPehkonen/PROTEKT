// G80: THE SCRIPT SAYS WHEN. A scenario file may carry `[script.points]` (named tiles) and
// `[[script.waves]]` (units held at the enemy base until their tick, then sent to a named point or
// at the player). With no script the enemy commander is exactly what it was.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::app::load_scenario_data;

constexpr const char* kBase = R"([[group]]
kind = "tank"
count = 2
dx = 8
dy = 2

[[group]]
kind = "factory"
count = 1
dx = 0
dy = 0
)";

const std::string kScript = std::string(kBase) + R"(
[script]

[script.points]
choke = [100, 90]
north = [60, 20]

[[script.waves]]
name  = "first probe"
at    = 900
to    = "north"
units = ["tank", "tank", "scout"]

[[script.waves]]
name  = "second push"
after = "first probe"
delay = 600
to    = "human"
units = ["tank"]
)";

constexpr std::uint64_t kSeed = 42;

ScenarioData parsed(const std::string& text) {
    const auto parse = load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    ScenarioData data = parse.data;
    data.sight = false; // G116: these tests time the script's own orders, not what a side knows
    return data;
}

TEST(Script, ParsesPointsAndWaves) {
    const ScenarioData data = parsed(kScript);
    ASSERT_EQ(data.script.points.size(), 2U);
    EXPECT_EQ(data.script.points[0].name, "choke");
    EXPECT_EQ(data.script.points[0].x, 100);
    EXPECT_EQ(data.script.points[0].y, 90);
    ASSERT_EQ(data.script.waves.size(), 2U);
    EXPECT_EQ(data.script.waves[0].name, "first probe");
    EXPECT_EQ(data.script.waves[0].units.size(), 3U);
    EXPECT_EQ(data.script.waves[0].units[2], UnitKind::Scout);
    EXPECT_EQ(wave_ticks(data.script), (std::vector<Tick>{900, 1500}));
}

TEST(Script, NoScriptIsAnEmptyScript) { EXPECT_TRUE(parsed(kBase).script.empty()); }

TEST(Script, ErrorsNameTheThingTheyAreAbout) {
    const auto fails = [](const std::string& tail, const std::string& needle) {
        const auto parse = load_scenario_data(std::string(kBase) + tail);
        EXPECT_FALSE(parse.ok) << tail;
        EXPECT_NE(parse.error.find(needle), std::string::npos) << parse.error;
    };
    fails("[script.points]\nfar = [300, 5]\n", "far");
    fails("[script.points]\na = [1, 2]\na = [3, 4]\n", "a");
    fails("[script.points]\na = [1, 2]\n[[script.waves]]\nname = \"w\"\nat = 1\nto = \"nowhere\"\n"
          "units = [\"tank\"]\n",
          "nowhere");
    fails("[script.points]\na = [1, 2]\n[[script.waves]]\nname = \"w\"\nat = 1\nto = \"a\"\n"
          "units = [\"tonk\"]\n",
          "tonk");
    fails("[[script.waves]]\nname = \"w\"\nafter = \"ghost\"\nto = \"human\"\nunits = [\"tank\"]\n",
          "ghost");
    fails("[[script.waves]]\nname = \"w\"\nat = 1\nafter = \"w\"\nto = \"human\"\n"
          "units = [\"tank\"]\n",
          "at");
}

TEST(Script, APointOnImpassableGroundIsRefusedByName) {
    int bad_x = -1;
    int bad_y = -1;
    for (int y = 0; y < kMapTiles && bad_x < 0; ++y) {
        for (int x = 0; x < kMapTiles; ++x) {
            if (!tile_passable(kSeed, x, y)) {
                bad_x = x;
                bad_y = y;
                break;
            }
        }
    }
    ASSERT_GE(bad_x, 0) << "this seed has no impassable tile to test with";
    Script script;
    script.points = {ScriptPoint{"swamp", bad_x, bad_y}};
    const std::string error = check_script(script, kSeed, kMapTiles, kMapTiles);
    EXPECT_NE(error.find("swamp"), std::string::npos) << error;
    Script off;
    off.points = {ScriptPoint{"edge", 5, kMapTiles + 3}};
    EXPECT_NE(check_script(off, kSeed, kMapTiles, kMapTiles).find("edge"), std::string::npos);
}

/// Drives the ENEMY commander the way the game does and returns every order with its tick.
struct Issued {
    Tick tick;
    Order order;
};
std::vector<Issued> run(const ScenarioData& data, Tick ticks) {
    Sim sim = Sim::create(skirmish(kSeed, data));
    protekt::ai::ScriptedCommander enemy;
    if (!data.script.empty()) {
        enemy.set_script(data.script, observe(sim, Side::Enemy));
    }
    std::vector<Issued> issued;
    for (Tick t = 0; t < ticks; ++t) {
        std::vector<Order> orders;
        enemy.think(observe(sim, Side::Enemy), orders);
        for (const Order& order : orders) {
            issued.push_back({sim.tick(), order});
        }
        sim.step();
    }
    return issued;
}

TEST(Script, WaveUnitsAreEnemyOnlyAndSpawnLast) {
    const ScenarioData with = parsed(kScript);
    const Scenario a = skirmish(kSeed, with);
    const Scenario b = skirmish(kSeed, parsed(kBase));
    const auto enemies = [](const Scenario& s) {
        return std::count_if(s.spawns.begin(), s.spawns.end(),
                             [](const Spawn& p) { return p.side == Side::Enemy; });
    };
    const auto players = [](const Scenario& s) {
        return std::count_if(s.spawns.begin(), s.spawns.end(),
                             [](const Spawn& p) { return p.side == Side::Player; });
    };
    EXPECT_EQ(players(a), players(b));
    EXPECT_EQ(enemies(a), enemies(b) + 4);
    ASSERT_EQ(a.spawns.size(), b.spawns.size() + 4);
    for (std::size_t i = 0; i < b.spawns.size(); ++i) { // nothing before the wave units moved
        EXPECT_EQ(a.spawns[i].tile_x, b.spawns[i].tile_x);
        EXPECT_EQ(a.spawns[i].tile_y, b.spawns[i].tile_y);
    }
}

TEST(Script, AWaveIsOrderedAtItsTickAndNotBefore) {
    const ScenarioData data = parsed(kScript);
    const std::vector<Issued> issued = run(data, 2700);
    const Sim sim = Sim::create(skirmish(kSeed, data));
    const std::vector<UnitView> enemy = observe(sim, Side::Enemy).own;
    ASSERT_GE(enemy.size(), 5U);
    // The last four enemy ids are the waves': three for the first, one for the second.
    const std::uint32_t first_wave_from = enemy[enemy.size() - 4].id.value;
    const std::uint32_t second_wave = enemy.back().id.value;
    const auto first_order = [&](std::uint32_t lo, std::uint32_t hi) {
        Tick earliest = ~Tick{0};
        for (const Issued& i : issued) {
            if (i.order.unit.value >= lo && i.order.unit.value <= hi) {
                earliest = std::min(earliest, i.tick);
            }
        }
        return earliest;
    };
    EXPECT_EQ(first_order(first_wave_from, first_wave_from + 2), 900U);
    EXPECT_EQ(first_order(second_wave, second_wave), 1500U);
    // Before 900 the enemy base units hold: no Attack from the ordinary combatants at all.
    for (const Issued& i : issued) {
        if (i.tick < 900) {
            EXPECT_NE(i.order.kind(), OrderKind::Attack) << "at tick " << i.tick;
        }
    }
    // The first wave goes to the named point `north` (60, 20): a GuardAt there.
    bool saw_point = false;
    for (const Issued& i : issued) {
        if (const auto* g = std::get_if<orders::GuardAt>(&i.order.payload);
            g != nullptr && i.tick == 900) {
            saw_point = saw_point || (g->x == Fixed::from_int(60) && g->y == Fixed::from_int(20));
        }
    }
    EXPECT_TRUE(saw_point);
}

TEST(Script, NoScriptOrdersExactlyAsBefore) {
    // The commander with an empty script handed to it IS the commander without one.
    const ScenarioData data = parsed(kBase);
    Sim sim = Sim::create(skirmish(kSeed, data));
    protekt::ai::ScriptedCommander plain;
    protekt::ai::ScriptedCommander empty;
    empty.set_script(Script{}, observe(sim, Side::Enemy));
    std::vector<Order> a;
    std::vector<Order> b;
    plain.think(observe(sim, Side::Enemy), a);
    empty.think(observe(sim, Side::Enemy), b);
    ASSERT_FALSE(a.empty());
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        EXPECT_EQ(a[i].unit.value, b[i].unit.value);
        EXPECT_EQ(a[i].kind(), b[i].kind());
    }
    EXPECT_TRUE(std::any_of(a.begin(), a.end(),
                            [](const Order& o) { return o.kind() == OrderKind::Attack; }));
}

} // namespace

// G84: HOLD THAT POINT. A `[[script.holds]]` table names a point and the kinds that go there and
// STAY: a turret is ordered `Deploy` on the point's tile (it crawls, puts its gun up, is rooted),
// any other kind `GuardAt` it -- while a wave of the same kind that passes through still moves on.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

constexpr const char* kComposition = R"([[group]]
kind = "tank"
count = 2
dx = 8
dy = 2

[[group]]
kind = "turret"
count = 1
dx = 5
dy = -3

[[group]]
kind = "factory"
count = 1
dx = 0
dy = 0

[human]
litter = 0

[alien]
litter = 0
)";

// A choke 8 tiles from the enemy's yard, and a gate a long way off. Two tanks open; the wave takes
// the LAST one spawned, so the hold's tank is the other.
const std::string kHeld = std::string(kComposition) + R"(
[script]

[script.points]
choke = [48, 40]
gate  = [9, 22]

[[script.waves]]
name  = "passing"
at    = 300
to    = "gate"
units = ["tank"]

[[script.holds]]
at    = "choke"
units = ["turret", "tank"]
)";

struct Battle {
    protekt::world::MapGround ground;
    std::optional<protekt::world::ScopedGround> guard;
    ScenarioData data;
    std::uint64_t seed{};
    std::unique_ptr<Sim> sim;
    ScriptedCommander enemy;

    explicit Battle(const std::string& text) {
        const std::string root = PROTEKT_SOURCE_DIR;
        const auto map = protekt::app::load_map_file(root + "/assets/maps/proving_ground.map");
        EXPECT_TRUE(map.ok) << map.error;
        ground = protekt::app::map_ground(map.map);
        guard.emplace(ground);
        const auto parse = protekt::app::load_scenario_data(text);
        EXPECT_TRUE(parse.ok) << parse.error;
        data = protekt::app::map_scenario_data(map.map, parse.data);
        seed = map.map.seed;
        sim = std::make_unique<Sim>(Sim::create(skirmish(seed, data)));
        if (!data.script.empty()) {
            enemy.set_script(data.script, observe(*sim, Side::Enemy));
        }
    }
    void run(Tick ticks) {
        for (Tick t = 0; t < ticks; ++t) {
            std::vector<Order> orders;
            enemy.think(observe(*sim, Side::Enemy), orders);
            for (const Order& order : orders) {
                sim->enqueue(order);
            }
            sim->step();
        }
    }
    [[nodiscard]] std::vector<const Unit*> enemy_of(bool turret) const {
        std::vector<const Unit*> found;
        for (const Unit& u : sim->units()) {
            if (u.alive && u.side == Side::Enemy && (is_turret(u.kind) == turret)
                && !has_footprint(u.kind)) {
                found.push_back(&u);
            }
        }
        return found;
    }
};

std::int64_t tiles_from(const Unit& u, int x, int y) {
    const std::int64_t dx = u.x.floor_int() - x;
    const std::int64_t dy = u.y.floor_int() - y;
    return dx * dx + dy * dy;
}

TEST(ScriptHolds, ParsesAHoldAndNamesWhatIsWrong) {
    const auto ok = protekt::app::load_scenario_data(kHeld);
    ASSERT_TRUE(ok.ok) << ok.error;
    ASSERT_EQ(ok.data.script.holds.size(), 1U);
    EXPECT_EQ(ok.data.script.holds[0].at, "choke");
    EXPECT_EQ(ok.data.script.holds[0].units,
              (std::vector<UnitKind>{UnitKind::Turret, UnitKind::Tank}));
    const auto bad = [&](const std::string& hold) {
        return protekt::app::load_scenario_data(
            std::string(kComposition) + "\n[script]\n[script.points]\nchoke = [48, 40]\n" + hold);
    };
    const auto typo = bad("[[script.holds]]\nat = \"chocke\"\nunits = [\"turret\"]\n");
    EXPECT_FALSE(typo.ok);
    EXPECT_NE(typo.error.find("chocke"), std::string::npos) << typo.error;
    const auto from
        = bad("[[script.holds]]\nat = \"choke\"\nunits = [\"tank\"]\nfrom = \"nope\"\n");
    EXPECT_FALSE(from.ok);
    EXPECT_NE(from.error.find("nope"), std::string::npos) << from.error;
    EXPECT_FALSE(bad("[[script.holds]]\nunits = [\"tank\"]\n").ok);
    EXPECT_FALSE(bad("[[script.holds]]\nat = \"choke\"\n").ok);
    EXPECT_FALSE(bad("[[script.holds]]\nat = \"choke\"\nunits = [\"factory\"]\n").ok);
    EXPECT_TRUE(bad("[[script.holds]]\nat = \"choke\"\nkinds = [\"tank\"]\n").ok);
}

TEST(ScriptHolds, AHoldOrdersItsUnitsOnceAndAWaveOfTheSameKindStillMoves) {
    Battle battle(kHeld);
    battle.run(3600); // two minutes
    const auto turrets = battle.enemy_of(true);
    ASSERT_EQ(turrets.size(), 1U);
    // The turret crawled to the choke and put its gun up there: rooted.
    EXPECT_EQ(turrets[0]->kind, UnitKind::DeployedTurret);
    EXPECT_LE(tiles_from(*turrets[0], 48, 40), 2);
    // Three tanks: two opened with the side (the lowest id is the hold's) and one is the wave's,
    // spawned last. The hold's stands at the choke; the wave's is at the gate, far from it.
    std::vector<const Unit*> tanks;
    for (const Unit* u : battle.enemy_of(false)) {
        if (u->kind == UnitKind::Tank) {
            tanks.push_back(u);
        }
    }
    ASSERT_EQ(tanks.size(), 3U);
    const Unit* held = tanks.front();
    const Unit* wave = tanks.back();
    EXPECT_LE(tiles_from(*held, 48, 40), 9);
    EXPECT_GT(tiles_from(*wave, 48, 40), 100);
    EXPECT_LE(tiles_from(*wave, 9, 22), 36);
    const std::uint32_t held_id = held->id.value;
    // And it STAYS: a minute later the held tank and the turret have not moved off the point.
    battle.run(1800);
    const Unit* later = battle.sim->find(UnitId{held_id});
    ASSERT_NE(later, nullptr);
    EXPECT_LE(tiles_from(*later, 48, 40), 9);
    EXPECT_EQ(battle.sim->find(turrets[0]->id)->kind, UnitKind::DeployedTurret);
}

TEST(ScriptHolds, APointNoUnitCanHoldIsRefusedByName) {
    Battle battle(kHeld);
    // Healthy: the shipped point passes.
    EXPECT_TRUE(check_script_holds(battle.data.script, battle.seed, battle.sim->units(),
                                   battle.sim->volumes())
                    .empty());
    // Under the enemy's own factory: the ground is open, a building stands there.
    const auto factory
        = std::find_if(battle.sim->units().begin(), battle.sim->units().end(), [](const Unit& u) {
              return u.side == Side::Enemy && u.kind == UnitKind::Factory;
          });
    ASSERT_NE(factory, battle.sim->units().end());
    Script script = battle.data.script;
    script.points.push_back(
        ScriptPoint{"under_the_factory", factory->x.floor_int(), factory->y.floor_int()});
    script.holds = {ScriptHold{"under_the_factory", {UnitKind::Turret}, ""}};
    const std::string refused
        = check_script_holds(script, battle.seed, battle.sim->units(), battle.sim->volumes());
    EXPECT_NE(refused.find("under_the_factory"), std::string::npos) << refused;
    // Inside the footprint the economy's recycler will stand on: open at tick 0, a wall later.
    Script yard = battle.data.script;
    yard.economy.deploy = "choke";
    const std::string in_yard
        = check_script_holds(yard, battle.seed, battle.sim->units(), battle.sim->volumes());
    EXPECT_NE(in_yard.find("choke"), std::string::npos) << in_yard;
    EXPECT_NE(in_yard.find("footprint"), std::string::npos) << in_yard;
    // NOT TESTED: a point the planner finds no route to (`HoldGround::NoRoute`). Neither the
    // proving ground nor the seed's own world has a cut-off pocket to aim at (scanned, stride 3).
}

TEST(ScriptHolds, AScriptWithoutHoldsIssuesNoHoldOrders) {
    // The same script minus its hold: no turret is ever sent a Deploy.
    std::string text = kHeld;
    text.erase(text.find("[[script.holds]]"));
    Battle battle(text);
    battle.run(3600);
    for (const Command& command : battle.sim->command_log()) {
        EXPECT_NE(command.order.kind(), OrderKind::Deploy);
    }
    EXPECT_EQ(battle.enemy_of(true).front()->kind, UnitKind::Turret);
}

/// The shipped demonstration, on the proving ground, as he will play it.
std::string shipped_choke() {
    std::ifstream in(std::string(PROTEKT_SOURCE_DIR) + "/assets/scenarios/alien_choke.toml");
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

TEST(ScriptHolds, TheShippedScenarioHoldsItsChokeWhileItBuilds) {
    Battle battle(shipped_choke());
    ASSERT_TRUE(check_script(battle.data.script, battle.seed, 256, 256).empty());
    ASSERT_TRUE(check_script_holds(battle.data.script, battle.seed, battle.sim->units(),
                                   battle.sim->volumes())
                    .empty());
    const auto of_kind = [&](UnitKind kind) {
        std::vector<const Unit*> found;
        for (const Unit& u : battle.sim->units()) {
            if (u.alive && u.side == Side::Enemy && u.kind == kind) {
                found.push_back(&u);
            }
        }
        return found;
    };
    battle.run(60 * 30); // one minute: the tanks are long there, the turret has deployed
    const auto up = of_kind(UnitKind::DeployedTurret);
    ASSERT_EQ(up.size(), 1U);
    EXPECT_LE(tiles_from(*up[0], 36, 36), 2);
    const auto tanks_at_one_minute = of_kind(UnitKind::Tank);
    ASSERT_GE(tanks_at_one_minute.size(), 2U);
    const std::uint32_t first = tanks_at_one_minute[0]->id.value;
    const std::uint32_t second = tanks_at_one_minute[1]->id.value;
    EXPECT_LE(tiles_from(*battle.sim->find(UnitId{first}), 36, 36), 16);
    EXPECT_LE(tiles_from(*battle.sim->find(UnitId{second}), 36, 36), 16);
    // Six minutes in: the waves have gone, built tanks have left for the gate and for your base,
    // and the hold has not moved an inch.
    battle.run(5 * 60 * 30);
    EXPECT_EQ(battle.sim->find(up[0]->id)->kind, UnitKind::DeployedTurret);
    EXPECT_LE(tiles_from(*battle.sim->find(UnitId{first}), 36, 36), 16);
    EXPECT_LE(tiles_from(*battle.sim->find(UnitId{second}), 36, 36), 16);
}

} // namespace

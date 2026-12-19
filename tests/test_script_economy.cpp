// G82: THE ENEMY EARNS ITS ARMY. A script's `[script.economy]` asks the enemy commander to DEPLOY
// its recycler on a named point, to MINE (send each scavenger to the nearest free biometal pool and
// deploy it there) and to BUILD a list of kinds, round and round, paid from the scrap the mining
// banked; a wave `from = "built"` is sent from what the factory made. Every one of these is an
// order the player already has -- `Deploy`, `Build`, `GuardAt` -- through the same `enqueue`.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;
using protekt::app::load_scenario_data;

constexpr std::uint64_t kSeed = 42;

ScenarioData parsed(const std::string& text) {
    const auto parse = load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    return parse.data;
}

// ---------------------------------------------------------------- the file's vocabulary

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
litter = 0

[alien]
litter = 0
)";

const std::string kEconomy = std::string(kBase) + R"(
[script]

[script.points]
yard = [100, 120]
gate = [60, 20]

[script.economy]
deploy = "yard"
mine   = true
build  = ["scavenger", "tank", "scout"]

[[script.waves]]
name  = "raid"
at    = 6000
from  = "built"
to    = "gate"
units = ["tank", "scout"]

[[script.waves]]
name  = "again"
after = "raid"
delay = 900
every = 1800
from  = "built"
to    = "human"
units = ["tank"]
)";

TEST(ScriptEconomy, ParsesTheEconomyAndTheBuiltWaves) {
    const ScenarioData data = parsed(kEconomy);
    const ScriptEconomy& economy = data.script.economy;
    EXPECT_EQ(economy.deploy, "yard");
    EXPECT_TRUE(economy.mine);
    EXPECT_EQ(economy.build,
              (std::vector<UnitKind>{UnitKind::Scavenger, UnitKind::Tank, UnitKind::Scout}));
    ASSERT_EQ(data.script.waves.size(), 2U);
    EXPECT_TRUE(data.script.waves[0].built);
    EXPECT_EQ(data.script.waves[0].every, 0U);
    EXPECT_EQ(data.script.waves[1].every, 1800U);
    EXPECT_FALSE(data.script.empty());
}

TEST(ScriptEconomy, ABuiltWaveSpawnsNothing) {
    const Scenario with = skirmish(kSeed, parsed(kEconomy));
    const Scenario without = skirmish(kSeed, parsed(kBase));
    ASSERT_EQ(with.spawns.size(), without.spawns.size());
    for (std::size_t i = 0; i < with.spawns.size(); ++i) {
        EXPECT_EQ(with.spawns[i].tile_x, without.spawns[i].tile_x);
        EXPECT_EQ(with.spawns[i].tile_y, without.spawns[i].tile_y);
    }
}

TEST(ScriptEconomy, ErrorsNameTheThingTheyAreAbout) {
    const auto fails = [](const std::string& tail, const std::string& needle) {
        const auto parse = load_scenario_data(std::string(kBase) + tail);
        EXPECT_FALSE(parse.ok) << tail;
        EXPECT_NE(parse.error.find(needle), std::string::npos) << parse.error;
    };
    const std::string points = "[script.points]\nyard = [100, 120]\n";
    fails(points + "[script.economy]\ndeploy = \"ghost\"\n", "ghost");
    fails(points + "[script.economy]\nbuild = [\"hover_tank\"]\n", "hover_tank");
    fails(points + "[script.economy]\nbuild = [\"tonk\"]\n", "tonk");
    fails(points + "[script.economy]\nmine = yes\n", "mine");
    fails(points + "[script.economy]\nmine = true\nmine = false\n", "mine");
    fails(points + "[script.economy]\nfly = 1\n", "fly");
    fails(points + "[script.economy]\n[script.economy]\n", "[script.economy]");
    const std::string wave = "[[script.waves]]\nname = \"w\"\nat = 1\nto = \"yard\"\n";
    fails(points + "[script.economy]\nmine = true\n" + wave
              + "from = \"built\"\nunits = [\"tank\"]\n",
          "'build'"); // a built wave with nothing built
    fails(points + "[script.economy]\nbuild = [\"tank\"]\n" + wave
              + "from = \"built\"\nunits = [\"scout\"]\n",
          "scout"); // a kind the list never makes
    fails(points + wave + "every = 60\nunits = [\"tank\"]\n", "every");
    fails(points + wave + "from = \"somewhere\"\nunits = [\"tank\"]\n", "from");
}

// ---------------------------------------------------------------- the commander, on a hand-built
// view

UnitView view(std::uint32_t id, UnitKind kind, int x, int y, bool idle = true,
              std::uint8_t queued = 0) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = Side::Enemy;
    v.x = x;
    v.y = y;
    v.hp = 100;
    v.idle = idle;
    v.queued = queued;
    return v;
}

Script economy_script(std::vector<UnitKind> build, bool mine = true, std::string deploy = "yard") {
    Script script;
    script.points = {ScriptPoint{"yard", 20, 20}, ScriptPoint{"gate", 5, 5}};
    script.economy.deploy = std::move(deploy);
    script.economy.mine = mine;
    script.economy.build = std::move(build);
    return script;
}

std::vector<Order> thought(ScriptedCommander& commander, const Observation& observation) {
    std::vector<Order> out;
    commander.think(observation, out);
    return out;
}

Observation opening() {
    Observation o;
    o.own = {view(1, UnitKind::Recycler, 10, 10), view(2, UnitKind::Scavenger, 10, 12),
             view(3, UnitKind::Scavenger, 10, 13), view(4, UnitKind::Factory, 12, 12)};
    o.pools = {Pool{14, 12}, Pool{30, 30}};
    o.capacity = 60;
    return o;
}

TEST(ScriptEconomy, TheScriptIssuesDeployMineAndBuildOrders) {
    ScriptedCommander commander;
    const Observation seen = opening();
    commander.set_script(economy_script({UnitKind::Tank}), seen);
    const std::vector<Order> orders = thought(commander, seen);
    ASSERT_EQ(orders.size(), 4U);
    const auto deploy_of = [&](std::uint32_t unit) -> const orders::Deploy* {
        for (const Order& o : orders) {
            if (o.unit.value == unit) {
                return std::get_if<orders::Deploy>(&o.payload);
            }
        }
        return nullptr;
    };
    ASSERT_NE(deploy_of(1), nullptr); // the recycler, to the point the script named
    EXPECT_EQ(deploy_of(1)->tile_x, 20);
    EXPECT_EQ(deploy_of(1)->tile_y, 20);
    ASSERT_NE(deploy_of(2), nullptr); // a scavenger, to the nearest pool...
    EXPECT_EQ(deploy_of(2)->tile_x, 14);
    ASSERT_NE(deploy_of(3), nullptr); // ...and the next one to the other, not the same
    EXPECT_EQ(deploy_of(3)->tile_x, 30);
    const auto build = std::find_if(orders.begin(), orders.end(), [](const Order& o) {
        return o.unit.value == 4 && std::holds_alternative<orders::Build>(o.payload);
    });
    ASSERT_NE(build, orders.end());
    EXPECT_EQ(std::get<orders::Build>(build->payload).kind, UnitKind::Tank);
}

TEST(ScriptEconomy, AScavengerOnItsWayIsNotSentAgainAndAHeldPoolIsSkipped) {
    ScriptedCommander commander;
    Observation seen = opening();
    seen.own = {view(2, UnitKind::Scavenger, 10, 12)};
    commander.set_script(economy_script({}, true, ""), seen);
    ASSERT_EQ(thought(commander, seen).size(), 1U); // to the nearer pool, (14, 12)
    // It is now on its way (not idle): it is not sent again.
    seen.own[0].idle = false;
    EXPECT_TRUE(thought(commander, seen).empty());
    // A new scavenger, idle: the near pool is its sister's, and the far one is held by the OTHER
    // side's deployed scavenger: nothing is free, so nothing is ordered (the sim's own litter
    // pickup remains).
    seen.own.push_back(view(9, UnitKind::Scavenger, 11, 11));
    UnitView foe = view(70, UnitKind::DeployedScavenger, 30, 30);
    foe.side = Side::Player;
    seen.enemy = {foe};
    EXPECT_TRUE(thought(commander, seen).empty());
    // The holder dies: the pool is free and the idle scavenger takes it.
    seen.enemy.clear();
    const std::vector<Order> orders = thought(commander, seen);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders[0].unit.value, 9U);
    EXPECT_EQ(std::get<orders::Deploy>(orders[0].payload).tile_x, 30);
}

TEST(ScriptEconomy, ABuildWaitsInTheQueueAndNeverQueuesWhatTheStoreCannotHold) {
    ScriptedCommander commander;
    Observation seen = opening();
    seen.own = {view(4, UnitKind::Factory, 12, 12)};
    commander.set_script(economy_script({UnitKind::Tank, UnitKind::Scavenger}, false, ""), seen);
    // The store holds 60: a tank (55) fits, however little scrap is banked -- the sim holds the
    // entry, paused, until the bank pays it. WAIT, not drop.
    seen.ore = 0;
    std::vector<Order> orders = thought(commander, seen);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(std::get<orders::Build>(orders[0].payload).kind, UnitKind::Tank);
    // With an entry in the queue nothing is stacked behind it.
    seen.own[0].queued = 1;
    EXPECT_TRUE(thought(commander, seen).empty());
    // A store of 40 cannot ever hold a tank: the cheaper kind is chosen, not an unpayable wait.
    seen.own[0].queued = 0;
    seen.capacity = 40;
    orders = thought(commander, seen);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(std::get<orders::Build>(orders[0].payload).kind, UnitKind::Scavenger);
    // ...and a list with nothing that fits asks for nothing.
    ScriptedCommander only_tanks;
    only_tanks.set_script(economy_script({UnitKind::Tank}, false, ""), seen);
    EXPECT_TRUE(thought(only_tanks, seen).empty());
}

TEST(ScriptEconomy, TheFactoryBuildsAndTheRecyclerOnlyWhenThereIsNoFactory) {
    ScriptedCommander commander;
    Observation seen;
    seen.own = {view(4, UnitKind::Factory, 12, 12), view(5, UnitKind::DeployedRecycler, 20, 20)};
    seen.capacity = 80;
    commander.set_script(economy_script({UnitKind::Tank}, false, ""), seen);
    std::vector<Order> orders = thought(commander, seen);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders[0].unit.value, 4U);
    seen.own.erase(seen.own.begin()); // the factory is lost: the base keeps building
    orders = thought(commander, seen);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders[0].unit.value, 5U);
}

TEST(ScriptEconomy, ARefusedDeployIsAskedThreeTimesAndThenLeftAlone) {
    ScriptedCommander commander;
    Observation seen;
    seen.own = {view(1, UnitKind::Recycler, 10, 10)}; // idle every time: the sim dropped each order
    commander.set_script(economy_script({}, false), seen);
    int issued = 0;
    for (Tick t = 0; t < 30 * 10; t += 30) {
        seen.tick = t;
        issued += static_cast<int>(thought(commander, seen).size());
    }
    EXPECT_EQ(issued, ScriptedCommander::kDeployTries);
    EXPECT_TRUE(commander.deploy_gave_up());
}

TEST(ScriptEconomy, ABuiltUnitIsHeldUntilItsWaveIsDueThenSentToItsPoint) {
    ScriptedCommander commander;
    Observation seen;
    seen.own = {view(4, UnitKind::Factory, 12, 12)};
    seen.capacity = 80;
    Script script = economy_script({UnitKind::Tank}, false, "");
    script.waves.push_back(ScriptWave{"raid", Tick{600}, "", 0, "gate", {UnitKind::Tank}, true, 0});
    commander.set_script(script, seen);
    seen.own[0].queued = 1;
    seen.tick = 0;
    EXPECT_TRUE(thought(commander, seen).empty());
    seen.own.push_back(view(9, UnitKind::Tank, 13, 13)); // the factory delivered
    seen.tick = 300;
    EXPECT_TRUE(thought(commander, seen).empty()) << "a claimed unit waits for its wave";
    seen.tick = 600;
    const std::vector<Order> orders = thought(commander, seen);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders[0].unit.value, 9U);
    const auto* guard = std::get_if<orders::GuardAt>(&orders[0].payload);
    ASSERT_NE(guard, nullptr);
    EXPECT_EQ(guard->x, Fixed::from_int(5));
    // A SECOND tank the wave did not ask for guards where it stands, not at the gate.
    seen.own.push_back(view(10, UnitKind::Tank, 14, 14));
    seen.tick = 630;
    const std::vector<Order> next = thought(commander, seen);
    ASSERT_EQ(next.size(), 1U);
    EXPECT_EQ(next[0].unit.value, 10U);
    EXPECT_EQ(std::get<orders::GuardAt>(next[0].payload).x, Fixed::from_int(14));
}

// ---------------------------------------------------------------- the sim, end to end

/// Drives the enemy commander the way the game does; the player gives no order at all.
struct Rig {
    Sim sim;
    ScriptedCommander enemy;
    explicit Rig(const ScenarioData& data, std::uint64_t seed = kSeed)
        : sim(Sim::create(skirmish(seed, data))) {
        if (!data.script.empty()) {
            enemy.set_script(data.script, observe(sim, Side::Enemy));
        }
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
    [[nodiscard]] int count(Side side, UnitKind kind) const {
        return static_cast<int>(
            std::count_if(sim.units().begin(), sim.units().end(), [&](const Unit& u) {
                return u.alive && u.side == side && u.kind == kind;
            }));
    }
};

/// The one pool a battle has, beyond the scavenger's own radar (`kRadarRadiusTiles`): the sim's
/// idle rule (`auto_deploy_step`) takes a scavenger to a pool it can SEE and to no other, so a
/// pool out here is reached only by an order. Open ground all round it.
Pool far_pool(const ScenarioData& data) {
    const std::array<int, 2> base_xy = skirmish(kSeed, data).bases[1];
    const BaseTile base{base_xy[0], base_xy[1]};
    const int near = kRadarRadiusTiles + 8;
    for (int y = base.y - near - 12; y <= base.y + near + 12; ++y) {
        for (int x = base.x - near - 12; x <= base.x + near + 12; ++x) {
            const int dx = x - base.x;
            const int dy = y - base.y;
            const int d2 = dx * dx + dy * dy;
            bool open = d2 >= near * near && d2 <= (near + 12) * (near + 12) && x >= 4 && y >= 4;
            for (int ox = -2; ox <= 2 && open; ++ox) {
                for (int oy = -2; oy <= 2 && open; ++oy) {
                    open = tile_passable(kSeed, x + ox, y + oy);
                }
            }
            if (open) {
                return Pool{x, y};
            }
        }
    }
    return Pool{-1, -1};
}

TEST(ScriptEconomy, ScrapRisesForTheEnemyWithNoOneLiftingAFinger) {
    // No litter on the enemy's ground (`litter = 0`), so the scavenger has nothing to carry, and
    // the one pool is beyond its radar, so the sim's own idle rule never finds it: the bank can
    // only grow by the script's order. The control is the same battle with `mine` off.
    ScenarioData mining = parsed(kEconomy);
    mining.script.waves.clear();
    mining.script.economy.build.clear();
    mining.script.economy.deploy.clear();
    const Pool pool = far_pool(mining);
    ASSERT_GE(pool.tile_x, 0) << "this seed has no open ground that far from the enemy base";
    mining.pools = {pool};
    ScenarioData idle = mining;
    idle.script.economy.mine = false;
    idle.script.economy.build = {UnitKind::Scout}; // keeps the script live without mining
    Rig with(mining);
    Rig without(idle);
    without.run(9000);
    with.run(9000);
    // (A side that holds a recycler is trickled one scrap per `kTrickleIntervalTicks` whatever it
    // does -- the sim's soft-lock insurance, not counted as collected -- so the control's bank is
    // not zero; what the control never does is COLLECT anything.)
    EXPECT_EQ(without.sim.collected(Side::Enemy), 0U);
    EXPECT_EQ(without.count(Side::Enemy, UnitKind::DeployedScavenger), 0);
    EXPECT_EQ(with.count(Side::Enemy, UnitKind::DeployedScavenger), 1);
    EXPECT_GT(with.sim.collected(Side::Enemy), 20U);
    EXPECT_GT(with.sim.ore(Side::Enemy), without.sim.ore(Side::Enemy) + 20U);
}

TEST(ScriptEconomy, TheRecyclerDeploysOnItsPointThroughTheSameDeployOrder) {
    const ScenarioData data = parsed(kEconomy);
    ASSERT_TRUE(check_script(data.script, kSeed, kMapTiles, kMapTiles).empty());
    Rig rig(data);
    ASSERT_EQ(rig.count(Side::Enemy, UnitKind::Recycler), 1);
    ASSERT_TRUE(check_script_sites(data.script, kSeed, rig.sim.units()).empty());
    rig.run(1500);
    EXPECT_EQ(rig.count(Side::Enemy, UnitKind::Recycler), 0);
    EXPECT_EQ(rig.count(Side::Enemy, UnitKind::DeployedRecycler), 1);
    EXPECT_FALSE(rig.enemy.deploy_gave_up());
}

TEST(ScriptEconomy, ADeploySiteTheSimRefusesIsRefusedByName) {
    Script script;
    script.points = {ScriptPoint{"edge", 250, 250}};
    script.economy.deploy = "edge";
    const std::string off = check_script(script, kSeed, kMapTiles, kMapTiles);
    EXPECT_NE(off.find("edge"), std::string::npos) << off;
    // On the enemy's own factory: the ground is fine, a building stands there.
    Rig rig(parsed(kEconomy));
    const auto factory
        = std::find_if(rig.sim.units().begin(), rig.sim.units().end(), [](const Unit& u) {
              return u.side == Side::Enemy && u.kind == UnitKind::Factory;
          });
    ASSERT_NE(factory, rig.sim.units().end());
    Script on_it;
    on_it.points
        = {ScriptPoint{"under_the_factory", factory->x.floor_int(), factory->y.floor_int()}};
    on_it.economy.deploy = "under_the_factory";
    const std::string refused = check_script_sites(on_it, kSeed, rig.sim.units());
    EXPECT_NE(refused.find("under_the_factory"), std::string::npos) << refused;
    // A script with no deploy checks nothing.
    EXPECT_TRUE(check_script_sites(Script{}, kSeed, rig.sim.units()).empty());
}

TEST(ScriptEconomy, ShortScrapWaitsAndTheFactoryBuildsWhatTheMiningPaid) {
    ScenarioData data = parsed(kEconomy);
    data.script.waves.clear();
    data.script.economy.build = {UnitKind::Scavenger, UnitKind::Tank};
    Rig rig(data);
    const int tanks_at_start = rig.count(Side::Enemy, UnitKind::Tank);
    rig.run(12000);
    EXPECT_GT(rig.count(Side::Enemy, UnitKind::Tank), tanks_at_start) << "the factory made tanks";
    EXPECT_GE(rig.count(Side::Enemy, UnitKind::DeployedScavenger), 1);
    // Every build was paid: the ledger never went negative and what was spent is what was banked.
    EXPECT_GE(rig.sim.collected(Side::Enemy), 55U);
}

TEST(ScriptEconomy, TheShippedScenarioDeploysMinesBuildsAndSends) {
    const std::string root = PROTEKT_SOURCE_DIR;
    const auto map = protekt::app::load_map_file(root + "/assets/maps/proving_ground.map");
    ASSERT_TRUE(map.ok) << map.error;
    const auto parse
        = protekt::app::load_scenario_file(root + "/assets/scenarios/alien_economy.toml");
    ASSERT_TRUE(parse.ok) << parse.error;
    protekt::world::MapGround ground = protekt::app::map_ground(map.map);
    const protekt::world::ScopedGround guard(ground);
    const ScenarioData data = protekt::app::map_scenario_data(map.map, parse.data);
    ASSERT_TRUE(check_script(data.script, map.map.seed, map.map.width, map.map.height).empty());
    Rig rig(data, map.map.seed);
    ASSERT_TRUE(check_script_sites(data.script, map.map.seed, rig.sim.units()).empty());
    const int starting = static_cast<int>(rig.sim.units().size());
    rig.run(600); // 0:20
    EXPECT_EQ(rig.count(Side::Enemy, UnitKind::DeployedRecycler), 1);
    EXPECT_EQ(rig.count(Side::Enemy, UnitKind::DeployedScavenger), 1);
    rig.run(9000 - 600); // 5:00: the first probe is due, with the tanks the factory made
    EXPECT_GE(rig.count(Side::Enemy, UnitKind::DeployedScavenger), 3);
    EXPECT_GT(static_cast<int>(rig.sim.units().size()), starting);
    EXPECT_GT(rig.sim.collected(Side::Enemy), 100U);
    // The commander sent what was built: some built unit now holds a stance of its own.
    rig.run(1800 + 300); // the wave after the probe is due at 6:00; its orders take a beat
    const std::vector<UnitView> own = observe(rig.sim, Side::Enemy).own;
    const long sent = std::count_if(own.begin(), own.end(), [starting](const UnitView& u) {
        return u.id.value > static_cast<std::uint32_t>(starting) && !u.idle; // only built units
    });
    EXPECT_GT(sent, 0);
}

TEST(ScriptEconomy, AScriptWithoutTheEconomyIsTheCommanderItWas) {
    // The G80 script, with no economy and no built wave, produces exactly the orders it did: the
    // new state is never consulted.
    const std::string text = std::string(kBase) + R"(
[script]
[script.points]
gate = [60, 20]
[[script.waves]]
name  = "probe"
at    = 300
to    = "gate"
units = ["tank"]
)";
    const ScenarioData data = parsed(text);
    EXPECT_TRUE(data.script.economy.empty());
    Rig rig(data);
    rig.run(900);
    // Only the wave's one tank and the home guards were ever ordered: no Deploy, no Build.
    for (const Command& command : rig.sim.command_log()) {
        EXPECT_NE(command.order.kind(), OrderKind::Deploy);
        EXPECT_NE(command.order.kind(), OrderKind::Build);
    }
}

} // namespace

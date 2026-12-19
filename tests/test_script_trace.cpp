// G90: WHY NOTHING HAPPENED. `ScriptedCommander::set_trace` makes every think write one plain line
// per script thing saying what it waits for. These tests pin that a wave held back by its condition
// names that condition, that a wave which fired says something else (and says it once), that a
// hold refused for a bad point names the point, that a reload is in the trace, and that a battle
// with the trace on gives the commander's orders exactly as one without.
#include <gtest/gtest.h>

#include <cstdint>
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
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

const std::string kScript = R"([[group]]
kind = "tank"
count = 3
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

[script]

[script.points]
choke = [48, 40]
gate  = [9, 22]

[[script.waves]]
name  = "first probe"
at    = 300
to    = "gate"
units = ["tank"]

[[script.waves]]
name  = "the flank"
after = "first probe"
delay = 150
to    = "gate"
units = ["tank"]

[[script.holds]]
at    = "choke"
from  = "the flank"
units = ["turret"]
)";

struct Battle {
    protekt::world::MapGround ground;
    std::optional<protekt::world::ScopedGround> guard;
    ScenarioData data;
    std::unique_ptr<Sim> sim;
    ScriptedCommander enemy;
    std::ostringstream trace;

    explicit Battle(bool traced) {
        const std::string root = PROTEKT_SOURCE_DIR;
        const auto map = protekt::app::load_map_file(root + "/assets/maps/proving_ground.map");
        EXPECT_TRUE(map.ok) << map.error;
        ground = protekt::app::map_ground(map.map);
        guard.emplace(ground);
        const auto parse = protekt::app::load_scenario_data(kScript);
        EXPECT_TRUE(parse.ok) << parse.error;
        data = protekt::app::map_scenario_data(map.map, parse.data);
        sim = std::make_unique<Sim>(Sim::create(skirmish(map.map.seed, data)));
        if (traced) {
            enemy.set_trace(&trace);
        }
        enemy.set_script(data.script, observe(*sim, Side::Enemy));
    }
    /// The orders the commander gave over `ticks`, as text, so two battles can be compared.
    std::string run(Tick ticks) {
        std::ostringstream given;
        for (Tick t = 0; t < ticks; ++t) {
            std::vector<Order> orders;
            enemy.think(observe(*sim, Side::Enemy), orders);
            given << t << ':' << orders.size() << ' ';
            for (const Order& order : orders) {
                sim->enqueue(order);
            }
            sim->step();
        }
        return given.str();
    }
};

std::size_t count_of(const std::string& text, const std::string& needle) {
    std::size_t n = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + needle.size())) {
        ++n;
    }
    return n;
}

} // namespace

TEST(ScriptTrace, AWaveHeldBackNamesItsConditionAndAWaveThatFiredSaysSomethingElse) {
    Battle battle(true);
    battle.run(31); // thinks at 0 and 30
    const std::string early = battle.trace.str();
    // Held by its `at`: the line says which tick it waits for and how far off that is.
    EXPECT_NE(early.find("[30] wave \"first probe\" at 300  waiting (tick 30, 270 to go)"),
              std::string::npos)
        << early;
    // Held by its predecessor: the line names the predecessor and what is wrong with it.
    EXPECT_NE(early.find("wave \"the flank\" after \"first probe\"  blocked: that wave has not "
                         "started"),
              std::string::npos)
        << early;
    EXPECT_NE(early.find("hold \"choke\"  blocked: waits for wave \"the flank\""),
              std::string::npos)
        << early;
    EXPECT_EQ(early.find("sent at tick"), std::string::npos) << early;

    battle.run(1000);
    const std::string later = battle.trace.str();
    // The first wave fired, at the think at or after its tick, and says so exactly once.
    EXPECT_EQ(count_of(later, "wave \"first probe\"  sent at tick 300 to \"gate\" with 1 unit(s)"),
              1U)
        << later;
    EXPECT_EQ(count_of(later, "wave \"first probe\" at 300  waiting"), 10U) << later; // 0..270
    // The second one is no longer blocked: it waits out its delay, then is sent.
    EXPECT_NE(later.find("wave \"the flank\" after \"first probe\"  waiting: that wave was sent, "
                         "delay 150 ends at tick 450"),
              std::string::npos)
        << later;
    EXPECT_EQ(count_of(later, "wave \"the flank\" after \"first probe\"  sent at tick 450"), 1U)
        << later;
    // And the hold that waited for it is given its unit.
    EXPECT_NE(later.find("hold \"choke\"  sent (turret "), std::string::npos) << later;
}

TEST(ScriptTrace, TheTraceIsOnlyAReaderTheOrdersAreTheSameWithItOnOrOff) {
    Battle off(false);
    Battle on(true);
    const std::string orders_off = off.run(1500);
    const std::string orders_on = on.run(1500);
    EXPECT_EQ(orders_off, orders_on);
    EXPECT_EQ(off.sim->state_hash(), on.sim->state_hash());
    EXPECT_TRUE(off.trace.str().empty()); // no stream was given: nothing was written
    EXPECT_FALSE(on.trace.str().empty());
}

TEST(ScriptTrace, AHoldForABadPointNamesThePoint) {
    Battle battle(false);
    Script script = battle.data.script;
    script.holds.at(0).at = "chocke"; // the parser refuses this; a script built in code may not
    ScriptedCommander commander;
    std::ostringstream trace;
    commander.set_trace(&trace);
    commander.set_script(script, observe(*battle.sim, Side::Enemy));
    std::vector<Order> orders;
    commander.think(observe(*battle.sim, Side::Enemy), orders);
    EXPECT_NE(trace.str().find("hold \"chocke\"  refused: no point of that name"),
              std::string::npos)
        << trace.str();
}

TEST(ScriptTrace, AReloadAndARefusedReloadAreInTheTrace) {
    Battle battle(true);
    battle.run(61);
    Script again = battle.data.script;
    again.waves.at(0).at = 6100;
    const std::string refusal = battle.enemy.reload(again, observe(*battle.sim, Side::Enemy));
    EXPECT_TRUE(refusal.empty()) << refusal;
    battle.enemy.trace_note(battle.sim->tick(),
                            "script refused at tick 60, version 3 stays live: x");
    std::vector<Order> orders;
    battle.enemy.think(observe(*battle.sim, Side::Enemy), orders);
    const std::string text = battle.trace.str();
    EXPECT_NE(text.find("script reloaded at tick 61 (version 2)"), std::string::npos) << text;
    EXPECT_NE(text.find("script refused at tick 60, version 3 stays live: x"), std::string::npos)
        << text;
    // The reloaded wave now waits for its new tick.
    EXPECT_NE(text.find("wave \"first probe\" at 300  waiting"), std::string::npos) << text;
}

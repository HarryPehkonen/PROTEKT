// G128: AN EMPTY `build` MEANS STOP, AND A TABLE THAT IS ABSENT MEANS KEEP. At a reload the
// plan's `[script.economy]` has three spellings: no table (the live economy carries on exactly),
// `build = []` (the producer queue stops; `mine` and `deploy` are the table's own), a list (that
// list). The parser records that the table was WRITTEN, so "absent" and "empty" are never the
// same value again -- the trap is a later reader who tests `economy.empty()` to mean "keep".
#include <gtest/gtest.h>

#include <cstdint>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;
using protekt::app::load_scenario_data;

constexpr const char* kBase = R"([[group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[human]
litter = 0

[alien]
litter = 0
)";

Script parsed_script(const std::string& tail) {
    const auto parse = load_scenario_data(std::string(kBase) + tail);
    EXPECT_TRUE(parse.ok) << parse.error;
    return parse.data.script;
}

const std::string kPoints = "[script]\n[script.points]\nyard = [100, 120]\nalt = [60, 20]\n";

UnitView view(std::uint32_t id, UnitKind kind, int x, int y) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = Side::Enemy;
    v.x = x;
    v.y = y;
    v.hp = 100;
    v.idle = true;
    return v;
}

Observation opening() {
    Observation o;
    o.own = {view(1, UnitKind::Recycler, 10, 10), view(2, UnitKind::Scavenger, 10, 12),
             view(4, UnitKind::Factory, 12, 12)};
    o.pools = {Pool{14, 12}};
    o.capacity = 60;
    return o;
}

std::size_t count_kind(const std::vector<Order>& orders, bool build) {
    std::size_t n = 0;
    for (const Order& o : orders) {
        n += build ? std::holds_alternative<orders::Build>(o.payload) ? 1 : 0
             : std::holds_alternative<orders::Deploy>(o.payload) ? 1
                                                                 : 0;
    }
    return n;
}

/// A commander running the full economy (deploy + mine + build), then handed `next` at a reload.
struct Rig {
    ScriptedCommander commander;
    std::ostringstream trace;
    Observation seen = opening();
    explicit Rig(const std::string& first_tail) {
        commander.set_trace(&trace);
        commander.set_script(parsed_script(first_tail), seen);
    }
    std::string reload(const std::string& tail) {
        return commander.reload(parsed_script(tail), seen);
    }
    ScriptEconomy economy() const { return commander.plan(seen).economy; }
};

const std::string kFull = kPoints
                          + "[script.economy]\ndeploy = \"yard\"\nmine = true\n"
                            "build = [\"scavenger\", \"tank\"]\n";

TEST(ScriptEconomyKeep, TheParserRecordsThatTheTableWasWritten) {
    EXPECT_FALSE(parsed_script(kPoints).economy_written);
    EXPECT_TRUE(parsed_script(kPoints + "[script.economy]\n").economy_written);
    const Script stop = parsed_script(kPoints + "[script.economy]\nbuild = []\n");
    EXPECT_TRUE(stop.economy_written);
    EXPECT_TRUE(stop.economy.build.empty());
    // ... and empty() asks the same question it always did: a written-but-empty table is empty.
    EXPECT_TRUE(stop.economy.empty());
}

TEST(ScriptEconomyKeep, EmptinessIsUnchangedForItsCallers) {
    Script script;
    EXPECT_TRUE(script.empty());
    script.economy_written = true; // writing a table says nothing about what the plan does
    EXPECT_TRUE(script.empty());
    script.economy.mine = true;
    EXPECT_FALSE(script.empty());
}

TEST(ScriptEconomyKeep, ABuiltWaveStillNeedsAListToTakeFrom) {
    const auto parse = load_scenario_data(
        std::string(kBase) + kPoints
        + "[script.economy]\nbuild = []\n[[script.waves]]\nname = \"w\"\nat = 1\nto = \"yard\"\n"
          "from = \"built\"\nunits = [\"tank\"]\n");
    EXPECT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("'build'"), std::string::npos) << parse.error;
}

TEST(ScriptEconomyKeep, AReloadWithNoTableKeepsTheLiveEconomy) {
    Rig rig(kFull);
    const std::string error = rig.reload("[script]\n[script.points]\nyard = [100, 120]\n");
    EXPECT_EQ(error, "");
    const ScriptEconomy kept = rig.economy();
    EXPECT_EQ(kept.deploy, "yard");
    EXPECT_TRUE(kept.mine);
    EXPECT_EQ(kept.build, (std::vector<UnitKind>{UnitKind::Scavenger, UnitKind::Tank}));
    EXPECT_NE(rig.trace.str().find("economy: kept (no table)"), std::string::npos)
        << rig.trace.str();
    // and it still builds
    std::vector<Order> orders;
    rig.commander.think(rig.seen, orders);
    EXPECT_GE(count_kind(orders, true), 1U);
}

TEST(ScriptEconomyKeep, EmptyBuildStopsTheQueueAndLeavesMineAndDeployAsWritten) {
    Rig rig(kFull);
    const std::string error = rig.reload(kPoints + "[script.economy]\nmine = true\nbuild = []\n");
    EXPECT_EQ(error, "");
    const ScriptEconomy now = rig.economy();
    EXPECT_TRUE(now.build.empty());
    EXPECT_TRUE(now.mine);           // as the new table wrote it
    EXPECT_TRUE(now.deploy.empty()); // the new table did not say deploy: its own choice
    EXPECT_NE(rig.trace.str().find("economy: build stopped (empty list)"), std::string::npos)
        << rig.trace.str();
    std::vector<Order> orders;
    rig.commander.think(rig.seen, orders);
    EXPECT_EQ(count_kind(orders, true), 0U);
}

TEST(ScriptEconomyKeep, EmptyBuildKeepsADeployTheTableStillWrites) {
    Rig rig(kFull);
    EXPECT_EQ(rig.reload(kPoints + "[script.economy]\ndeploy = \"alt\"\nbuild = []\n"), "");
    EXPECT_EQ(rig.economy().deploy, "alt");
    EXPECT_TRUE(rig.economy().build.empty());
}

TEST(ScriptEconomyKeep, AListReplacesTheList) {
    Rig rig(kFull);
    EXPECT_EQ(rig.reload(kPoints + "[script.economy]\nbuild = [\"scout\"]\n"), "");
    EXPECT_EQ(rig.economy().build, (std::vector<UnitKind>{UnitKind::Scout}));
    EXPECT_NE(rig.trace.str().find("economy: build [scout]"), std::string::npos) << rig.trace.str();
}

TEST(ScriptEconomyKeep, TheListIsNamedInOrderInTheTrace) {
    Rig rig("[script]\n");
    EXPECT_EQ(rig.reload(kPoints + "[script.economy]\nbuild = [\"scavenger\", \"tank\"]\n"), "");
    EXPECT_NE(rig.trace.str().find("economy: build [scavenger, tank]"), std::string::npos)
        << rig.trace.str();
}

} // namespace

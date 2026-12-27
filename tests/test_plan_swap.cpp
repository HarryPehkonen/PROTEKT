// G174: A PLAN CAN BE SWAPPED IN AT ANY MOMENT, AND THE OLD ONE STOPS. Three things: a wave the old
// plan sent is a RECORD once a new plan is live (its name, its units, its tick) and sends nobody
// more; `delay` with nothing before it counts from the tick its plan went live; and a file with the
// script tables and nothing else -- a PLAN -- can be swapped in, and can never open a battle.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using namespace protekt::app;
using protekt::ai::ScriptedCommander;
using Names = std::vector<std::string>;
using Ids = std::vector<std::uint32_t>;

constexpr std::uint64_t kSeed = 42;

// ---------------------------------------------------------------- the commander, on a hand view

UnitView own_unit(std::uint32_t id, UnitKind kind) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = Side::Enemy;
    v.x = 180 + static_cast<int>(id % 50);
    v.y = 190;
    v.hp = 100;
    v.raw_x = v.x << 16;
    v.raw_y = v.y << 16;
    return v;
}

/// The alien side at the opening: a factory (1) and `tanks` tanks, ids 2 and up. Fog off.
Observation view_of(std::uint32_t tanks) {
    Observation o;
    o.own.push_back(own_unit(1, UnitKind::Factory));
    for (std::uint32_t i = 0; i < tanks; ++i) {
        o.own.push_back(own_unit(2 + i, UnitKind::Tank));
    }
    return o;
}

ScriptWave wave_of(std::string name, std::string to = "gate") {
    ScriptWave wave;
    wave.name = std::move(name);
    wave.to = std::move(to);
    wave.units = {UnitKind::Tank};
    return wave;
}

/// A built wave of tanks, first sent at `at` and then every `every` ticks.
ScriptWave raid(Tick at, Tick every, std::string to = "gate") {
    ScriptWave wave = wave_of("raid", std::move(to));
    wave.at = at;
    wave.built = true;
    wave.every = every;
    return wave;
}

Script script_of(std::vector<ScriptWave> waves) {
    Script script;
    script.points = {ScriptPoint{"gate", 150, 150}, ScriptPoint{"ridge", 170, 170}};
    script.waves = std::move(waves);
    return script;
}

std::vector<Order> think(ScriptedCommander& commander, Observation& seen, Tick tick) {
    seen.tick = tick;
    std::vector<Order> out;
    commander.think(seen, out);
    return out;
}

/// Who, among `orders`, was sent to guard the point at (`x`, `y`).
Ids sent_to(const std::vector<Order>& orders, int x, int y) {
    Ids ids;
    for (const Order& order : orders) {
        const auto* guard = std::get_if<orders::GuardAt>(&order.payload);
        if (guard != nullptr && guard->x == Fixed::from_int(x) && guard->y == Fixed::from_int(y)) {
            ids.push_back(order.unit.value);
        }
    }
    return ids;
}
Ids to_gate(const std::vector<Order>& orders) { return sent_to(orders, 150, 150); }
Ids to_ridge(const std::vector<Order>& orders) { return sent_to(orders, 170, 170); }

/// A battle under a raid every 300 ticks from tick 60: tank 50 went with it at 60; tanks 51, 52 and
/// 53 were built since and it holds them for its next beat, at 360.
struct Raiding {
    Observation seen = view_of(0);
    ScriptedCommander commander;
    Raiding() {
        commander.set_script(script_of({raid(60, 300)}), seen);
        (void)think(commander, seen, 0);
        seen.own.push_back(own_unit(50, UnitKind::Tank));
        EXPECT_EQ(to_gate(think(commander, seen, 60)), Ids{50});
        for (std::uint32_t id = 51; id < 54; ++id) {
            seen.own.push_back(own_unit(id, UnitKind::Tank));
        }
        EXPECT_TRUE(think(commander, seen, 90).empty()) << "held, all three, for the next beat";
        seen.tick = 120;
    }
};

TEST(PlanSwap, ARepeatingWaveTheNewPlanDropsSendsNobodyAgain) {
    Raiding battle;
    ASSERT_EQ(battle.commander.reload(script_of({}), battle.seen), "");
    for (Tick tick = 120; tick < 2000; tick += 30) {
        if (tick == 600) { // and what is built from now on is not its either
            battle.seen.own.push_back(own_unit(60, UnitKind::Tank));
        }
        const std::vector<Order> orders = think(battle.commander, battle.seen, tick);
        EXPECT_EQ(to_gate(orders), Ids{}) << "sent at tick " << tick;
        // Tank 50 was sent: it keeps the order it has, so it is given no other.
        EXPECT_TRUE(std::none_of(orders.begin(), orders.end(),
                                 [](const Order& o) { return o.unit.value == 50; }))
            << "tick " << tick;
    }
    // It is a record: its name is there to come `after`, with the tick it was really sent.
    EXPECT_EQ(battle.commander.sent_wave_names(), Names{"raid"});
    const auto plan = battle.commander.plan(battle.seen);
    ASSERT_EQ(plan.waves.size(), 1U);
    EXPECT_EQ(plan.waves.at(0).due, std::optional<Tick>{60});
    EXPECT_EQ(plan.waves.at(0).units, 0U) << "it holds nobody";
}

TEST(PlanSwap, WhatTheDroppedWaveHeldIsTheNewPlansToUse) {
    { // a wave that goes once takes what it asks for
        Raiding battle;
        ScriptWave fresh = wave_of("fresh", "ridge");
        fresh.at = 240;
        fresh.built = true;
        ASSERT_EQ(battle.commander.reload(script_of({fresh}), battle.seen), "");
        for (Tick tick = 120; tick < 240; tick += 30) {
            EXPECT_EQ(to_ridge(think(battle.commander, battle.seen, tick)), Ids{});
        }
        EXPECT_EQ(to_ridge(think(battle.commander, battle.seen, 240)), Ids{51});
    }
    { // a repeating one takes every unit of its kinds, as it would have had they been built now
        Raiding battle;
        ScriptWave fresh = raid(240, 300, "ridge");
        fresh.name = "fresh";
        ASSERT_EQ(battle.commander.reload(script_of({fresh}), battle.seen), "");
        for (Tick tick = 120; tick < 240; tick += 30) {
            EXPECT_EQ(to_ridge(think(battle.commander, battle.seen, tick)), Ids{});
        }
        EXPECT_EQ(to_ridge(think(battle.commander, battle.seen, 240)), (Ids{51, 52, 53}));
    }
    { // and so does a hold
        Raiding battle;
        Script script = script_of({});
        script.holds.push_back(ScriptHold{"ridge", {UnitKind::Tank, UnitKind::Tank}, {}});
        ASSERT_EQ(battle.commander.reload(script, battle.seen), "");
        (void)think(battle.commander, battle.seen, 120);
        ASSERT_EQ(battle.commander.plan(battle.seen).holds.size(), 1U);
        EXPECT_EQ(battle.commander.plan(battle.seen).holds.at(0).filled, 2U);
    }
}

TEST(PlanSwap, AWaveOfTheSameNameIsANewWaveWithItsOwnClock) {
    Raiding battle;
    ASSERT_EQ(battle.commander.reload(script_of({raid(480, 600, "ridge")}), battle.seen), "");
    std::vector<std::pair<Tick, Ids>> sent;
    for (Tick tick = 120; tick < 1800; tick += 30) {
        if (tick == 600) {
            battle.seen.own.push_back(own_unit(60, UnitKind::Tank));
        }
        const std::vector<Order> orders = think(battle.commander, battle.seen, tick);
        EXPECT_EQ(to_gate(orders), Ids{}) << "the old raid, at tick " << tick;
        if (const Ids ids = to_ridge(orders); !ids.empty()) {
            sent.emplace_back(tick, ids);
        }
    }
    // Not at 360, the old one's beat: at 480, with all that was held, and 600 ticks after that.
    EXPECT_EQ(sent, (std::vector<std::pair<Tick, Ids>>{{480, {51, 52, 53}}, {1080, {60}}}));
}

TEST(PlanSwap, ARetiredNameCanStillBeComeAfterTwoPlansLater) {
    Observation seen = view_of(2);
    ScriptedCommander commander;
    ScriptWave spare = wave_of("spare");
    spare.at = 9000; // never sent: tank 3 is held for whoever comes next
    commander.set_script(script_of({raid(60, 300), spare}), seen);
    seen.own.push_back(own_unit(50, UnitKind::Tank));
    (void)think(commander, seen, 60);
    seen.tick = 120;
    ASSERT_EQ(commander.reload(script_of({spare}), seen), "");
    (void)think(commander, seen, 120);
    seen.tick = 150;
    ScriptWave echo = wave_of("echo", "ridge");
    echo.after = "raid";
    echo.delay = 240; // 60 + 240
    ASSERT_EQ(commander.reload(script_of({echo}), seen), "");
    for (Tick tick = 150; tick < 300; tick += 30) {
        EXPECT_EQ(to_ridge(think(commander, seen, tick)), Ids{}) << tick;
    }
    EXPECT_EQ(to_ridge(think(commander, seen, 300)), Ids{3});
}

TEST(PlanSwap, ARetiredWaveIsLostWhenWhatItSentIsDeadWhateverItStillHeld) {
    Raiding battle;
    ScriptWave counter = wave_of("counter", "ridge");
    counter.when = WaveWhen::WaveLost;
    counter.after = "raid";
    counter.built = true;
    ASSERT_EQ(battle.commander.reload(script_of({counter}), battle.seen), "");
    EXPECT_EQ(to_ridge(think(battle.commander, battle.seen, 120)), Ids{});
    std::erase_if(battle.seen.own, [](const UnitView& u) { return u.id.value == 50; });
    EXPECT_EQ(to_ridge(think(battle.commander, battle.seen, 150)), Ids{51});
}

TEST(PlanSwap, ARetiredWaveThatCameAfterAnotherIsStillReportedAtTheTickItWent) {
    // `first` and `second` stand behind two waves that never go, so a reload moves them up the
    // list.
    Observation seen = view_of(4);
    ScriptWave never = wave_of("never");
    never.at = 9000;
    ScriptWave neither = wave_of("neither");
    neither.at = 9000;
    ScriptWave first = wave_of("first");
    first.at = 60;
    ScriptWave second = wave_of("second");
    second.after = "first";
    second.delay = 60;
    ScriptedCommander commander;
    commander.set_script(script_of({never, neither, first, second}), seen);
    for (Tick tick = 0; tick <= 120; tick += 30) {
        (void)think(commander, seen, tick);
    }
    ASSERT_EQ(commander.reload(script_of({}), seen), "");
    const auto plan = commander.plan(seen); // the situation report reads this
    ASSERT_EQ(plan.waves.size(), 2U);
    EXPECT_EQ(plan.waves.at(0).due, std::optional<Tick>{60});
    EXPECT_EQ(plan.waves.at(1).due, std::optional<Tick>{120});
    EXPECT_EQ(plan.waves.at(1).after, "first");
}

TEST(PlanSwap, DelayAloneCountsFromTheTickItsPlanWentLive) {
    ScriptWave opener = wave_of("opener");
    opener.delay = 900;
    Observation seen = view_of(2);
    ScriptWave spare = wave_of("spare");
    spare.at = 90000;
    ScriptedCommander commander;
    commander.set_script(script_of({opener, spare}), seen);
    EXPECT_EQ(commander.plan(seen).waves.at(0).due, std::optional<Tick>{900});
    for (Tick tick = 0; tick < 900; tick += 30) {
        EXPECT_EQ(to_gate(think(commander, seen, tick)), Ids{}) << tick;
    }
    EXPECT_EQ(to_gate(think(commander, seen, 900)), Ids{2});

    seen.tick = 5000; // between two thinks: 4980 and 5010
    ScriptWave later = wave_of("later", "ridge");
    later.delay = 900;
    ASSERT_EQ(commander.reload(script_of({later}), seen), "");
    EXPECT_EQ(commander.plan(seen).waves.at(1).due, std::optional<Tick>{5900});
    for (Tick tick = 5010; tick < 5900; tick += 30) {
        EXPECT_EQ(to_ridge(think(commander, seen, tick)), Ids{}) << tick;
    }
    EXPECT_EQ(to_ridge(think(commander, seen, 5910)), Ids{3}); // the first think at or after 5900
}

TEST(PlanSwap, DelayAloneWithEveryIsTheFirstSending) {
    Raiding battle;
    battle.seen.tick = 5010;
    ScriptWave fresh = raid(0, 300, "ridge");
    fresh.at.reset();
    fresh.delay = 900;
    ASSERT_EQ(battle.commander.reload(script_of({fresh}), battle.seen), "");
    std::vector<Tick> beats;
    for (Tick tick = 5010; tick < 6600; tick += 30) {
        battle.seen.own.push_back(own_unit(1000 + tick, UnitKind::Tank)); // always one to send
        if (!to_ridge(think(battle.commander, battle.seen, tick)).empty()) {
            beats.push_back(tick);
        }
    }
    EXPECT_EQ(beats, (std::vector<Tick>{5910, 6210, 6510}));
}

// ---------------------------------------------------------------- the file

const std::string kGroups = R"([[group]]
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

const std::string kPoints = R"(
[script.points]
north = [60, 20]
ridge = [70, 30]
)";

/// The states' own shape: no group, no `at`.
const std::string kPlan = kPoints + R"(
[[script.waves]]
name  = "probe"
delay = 900
to    = "ridge"
units = ["tank"]
)";

const std::string kSetsUp = "a plan is swapped into a battle already being fought";

void refused(const ScenarioParse& parse, const std::vector<std::string>& needles) {
    EXPECT_FALSE(parse.ok);
    for (const std::string& needle : needles) {
        EXPECT_NE(parse.error.find(needle), std::string::npos)
            << "wanted '" << needle << "' in: " << parse.error;
    }
}

std::string wave_with(const std::string& keys) {
    return "[[script.waves]]\nname = \"w\"\nto = \"north\"\nunits = [\"tank\"]\n" + keys;
}

TEST(PlanFile, DelayMayStandAloneAndIsStillRefusedBesideAClockOrACause) {
    const ScenarioParse alone = load_scenario_data(kGroups + kPlan);
    ASSERT_TRUE(alone.ok) << alone.error;
    ASSERT_EQ(alone.data.script.waves.size(), 1U);
    EXPECT_FALSE(alone.data.script.waves.at(0).at.has_value());
    EXPECT_EQ(alone.data.script.waves.at(0).delay, 900U);
    EXPECT_EQ(wave_ticks(alone.data.script), std::vector<Tick>{900});
    const std::string file = kGroups + kPoints;
    refused(load_scenario_data(file + wave_with("at = 60\ndelay = 30\n")), {"'delay'", "'at'"});
    refused(load_scenario_data(file + wave_with("when = \"attacked\"\ndelay = 30\n")),
            {"'delay'", "'when'"});
    refused(load_scenario_data(file + wave_with("")), {"exactly one says when", "'delay'"});
    refused(load_scenario_data(file + wave_with("after = \"\"\n")), {"'after'"});
}

TEST(PlanFile, APlanIsReadAsAPlanAndCannotOpenABattle) {
    const ScenarioParse plan = load_plan_data(kPlan);
    ASSERT_TRUE(plan.ok) << plan.error;
    EXPECT_EQ(plan.data.script.waves.size(), 1U);
    EXPECT_FALSE(plan.data.script.economy_written);
    refused(load_scenario_data(kPlan), {"no [[group]]"});
    // `after` a wave an earlier version sent, as for any reloaded script.
    const std::string after = kPoints + wave_with("after = \"probe\"\n");
    refused(load_plan_data(after), {"\"probe\""});
    EXPECT_TRUE(load_plan_data(after, {"probe"}).ok);
}

/// The good plan with `line` written above it.
std::string first_line(std::string line) {
    line += '\n';
    line += kPlan;
    return line;
}

TEST(PlanFile, WhatSetsUpABattleIsRefusedByNameAndLine) {
    for (const std::string table : {"[[group]]", "[[human.group]]", "[[alien.group]]", "[human]",
                                    "[alien]", "[fog]", "[[scrap]]", "[light]", "[seed]"}) {
        SCOPED_TRACE(table);
        refused(load_plan_data(first_line(table)), {"line 1: ", "'" + table + "'", kSetsUp});
    }
    for (const std::string key : {"seed", "light"}) {
        SCOPED_TRACE(key);
        refused(load_plan_data(first_line(key + " = 7")), {"line 1: ", "'" + key + "'", kSetsUp});
    }
    refused(load_plan_data(kPoints + wave_with("at = 60\n")), {"line 9: ", "'at'", "'delay'"});
    // A hold's `at` is a place, not a clock.
    const ScenarioParse hold
        = load_plan_data(kPoints + "[[script.holds]]\nat = \"north\"\nunits = [\"tank\"]\n");
    EXPECT_TRUE(hold.ok) << hold.error;
    refused(load_plan_data(kPlan + "[script.nonsense]\n"), {"unknown table"});
}

TEST(PlanFile, AFileWithNothingToDoIsNotAPlan) {
    // An empty or half-written file must never read as "no opponent".
    for (const std::string& text :
         {std::string(), std::string("# nothing\n"), std::string("[script]\n"), kPoints}) {
        SCOPED_TRACE(text);
        refused(load_plan_data(text), {"no wave, no hold"});
    }
    EXPECT_TRUE(load_plan_data("[script.economy]\nbuild = []\n").ok) << "that says: stop building";
}

// ---------------------------------------------------------------- a real battle

/// His file: a scout raid that keeps coming, paid from a full pocket and what four scavengers mine.
const std::string kOpening = kGroups + R"(
[[group]]
kind = "scavenger"
count = 4
dx = 1
dy = -3

[alien]
bank = 40
)" + kPoints + R"(
[script.economy]
mine  = true
build = ["scout"]

[[script.waves]]
name  = "held"
at    = 80000
to    = "north"
units = ["tank"]

[[script.waves]]
name  = "raid"
at    = 300
every = 300
from  = "built"
to    = "north"
units = ["scout"]
)";

struct Battle {
    std::vector<std::pair<Tick, Order>> issued;
    std::vector<ScriptVersion> versions;
    std::string error;
    Sim sim;
};

/// The enemy commander driven as the game drives it, `reloads` offered at their ticks.
Battle live(const std::vector<ScriptVersion>& reloads, Tick ticks) {
    const ScenarioParse opening = load_scenario_data(kOpening);
    EXPECT_TRUE(opening.ok) << opening.error;
    Battle run{{}, {}, {}, Sim::create(skirmish(kSeed, opening.data))};
    ScriptedCommander enemy;
    enemy.set_script(opening.data.script, observe(run.sim, Side::Enemy));
    for (Tick t = 0; t < ticks; ++t) {
        const Observation seen = observe(run.sim, Side::Enemy);
        for (const ScriptVersion& reload : reloads) {
            if (reload.tick == t) {
                const ScriptApply applied
                    = apply_script_version(reload.text, enemy, seen, kSeed, kMapTiles, kMapTiles);
                run.error += applied.error;
                if (applied.ok) {
                    run.versions.push_back(reload);
                }
            }
        }
        std::vector<Order> orders;
        enemy.think(seen, orders);
        for (const Order& order : orders) {
            run.issued.emplace_back(t, order);
            run.sim.enqueue(order);
        }
        run.sim.step();
    }
    return run;
}

std::vector<Tick> ticks_to(const Battle& run, int x, int y) {
    std::vector<Tick> ticks;
    for (const auto& [tick, order] : run.issued) {
        if (!sent_to({order}, x, y).empty()) {
            ticks.push_back(tick);
        }
    }
    return ticks;
}

TEST(PlanSwap, HisAcceptanceTheRaidStopsAndTheDelayRunsFromTheSwap) {
    const Battle plain = live({}, 6000);
    const std::vector<Tick> raids = ticks_to(plain, 60, 20);
    ASSERT_GE(raids.size(), 2U) << "the raid must be one that keeps coming, or this shows nothing";
    const Tick swap = (raids.front() / 30 + 1) * 30;
    ASSERT_GT(raids.back(), swap);
    const Battle run = live({{swap, kPlan}}, 6000);
    ASSERT_EQ(run.error, "");
    EXPECT_EQ(ticks_to(run, 60, 20), std::vector<Tick>{raids.front()});
    EXPECT_EQ(ticks_to(run, 70, 30), std::vector<Tick>{swap + 900});
}

TEST(PlanSwap, ADumpWithASwapInItRederivesToItsHash) {
    const Battle run = live({{2490, kPlan}, {4200, kOpening}}, 5600);
    ASSERT_EQ(run.error, "");
    ASSERT_EQ(run.versions.size(), 2U);
    DumpContext context;
    context.scenario = DumpSource{"/x/raid.toml", kOpening};
    context.script_versions = &run.versions;
    std::string error;
    const std::optional<Dump> dump = parse_dump(write_dump(run.sim, context), &error);
    if (!dump.has_value()) {
        FAIL() << error;
    }
    const DumpReplay logged = replay_dump(*dump);
    ASSERT_TRUE(logged.ok) << logged.error;
    EXPECT_EQ(logged.hash, dump->hash);
    const DumpReplay rederived = rederive_dump(*dump);
    ASSERT_TRUE(rederived.ok) << rederived.error;
    EXPECT_EQ(rederived.hash, dump->hash);
    Dump without = *dump;
    without.script_versions.clear();
    EXPECT_NE(rederive_dump(without).hash, dump->hash) << "the swap must matter to the battle";
}

TEST(PlanSwap, APlanThatIsNoPlanLeavesTheLiveOneAlone) {
    const Battle plain = live({}, 900);
    const std::vector<std::pair<std::string, std::string>> bad{
        {"", "no wave, no hold"},
        {kPoints + wave_with("at = 60\n"), "'at'"},
        {"[alien]\nbank = 40\n" + kPlan, "'[alien]'"},
        // It is written for the side that is driven: the other would be left with no plan at all.
        {"[script.human.economy]\nmine = true\n", "[script.alien]"},
    };
    for (const auto& [text, needle] : bad) {
        SCOPED_TRACE(needle);
        const Battle run = live({{690, text}}, 900);
        EXPECT_TRUE(run.versions.empty());
        EXPECT_NE(run.error.find(needle), std::string::npos) << run.error;
        EXPECT_EQ(run.sim.state_hash(), plain.sim.state_hash());
    }
}

TEST(PlanSwap, APlanWithNoLayoutsGoesIntoABattleOpenedOnAForcedOne) {
    ScriptedCommander enemy;
    Observation seen = view_of(1);
    enemy.set_script(script_of({}), seen);
    const ScriptApply applied
        = apply_script_version(kPlan, enemy, seen, kSeed, kMapTiles, kMapTiles, "keep");
    EXPECT_TRUE(applied.ok) << applied.error;
}

TEST(PlanSwap, BothSidesOfAWatchTakeAPlanFromOneFile) {
    const auto side = [](const std::string& name) {
        return "[script." + name + ".points]\nnorth = [60, 20]\n[[script." + name
               + ".waves]]\nname = \"w\"\ndelay = 900\nto = \"north\"\nunits = [\"tank\"]\n";
    };
    Observation seen = view_of(1);
    seen.tick = 3000;
    ScriptedCommander player;
    ScriptedCommander enemy;
    const Bases bases{};
    const auto offer = [&](const std::string& text) {
        return apply_watched_scripts(text, player, seen, enemy, seen, kSeed, kMapTiles, kMapTiles,
                                     {}, bases);
    };
    const ScriptApply applied = offer(side("alien") + side("human"));
    ASSERT_TRUE(applied.ok) << applied.error;
    EXPECT_EQ(player.plan(seen).waves.at(0).due, std::optional<Tick>{3900});
    EXPECT_EQ(enemy.plan(seen).waves.at(0).due, std::optional<Tick>{3900});
    EXPECT_FALSE(offer(side("alien")).ok) << "a watch needs both halves, a plan too";
}

TEST(PlanSwap, TheWatchedFileMayBecomeAPlan) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "protekt-g174-swap";
    fs::create_directories(dir);
    const fs::path file = dir / "raid.toml";
    std::ofstream(file, std::ios::binary) << kOpening;
    ScriptWatch watch(file.string(), kOpening);
    std::ofstream(file, std::ios::binary | std::ios::trunc) << kPlan;
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(5));
    const ScenarioParse opening = load_scenario_data(kOpening);
    ASSERT_TRUE(opening.ok) << opening.error;
    const Sim sim = Sim::create(skirmish(kSeed, opening.data));
    Observation seen = observe(sim, Side::Enemy);
    ScriptedCommander enemy;
    enemy.set_script(opening.data.script, seen);
    seen.tick = 5010;
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_TRUE(watch.poll(seen, enemy, kSeed, kMapTiles, kMapTiles, out, err)) << err.str();
    ASSERT_EQ(enemy.plan(seen).waves.size(), 1U);
    EXPECT_EQ(enemy.plan(seen).waves.at(0).due, std::optional<Tick>{5910});
    fs::remove_all(dir);
}

} // namespace

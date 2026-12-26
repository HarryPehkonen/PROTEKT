// G162: THE REST OF THE ALPHABET. A wave's `when` may name five more things that happen:
// `unit_built`, `unit_destroyed`, `wave_lost`, `base_hit` and `plan_done`. Pinned here, for each:
// it waits while the thing has not happened, goes on the first think after it, and never again;
// what is near the thing and is not it does not send it. Then the file's side (the list, the
// refusals), the sim's tallies, his acceptance in a real battle, and a dump that replays to the
// same hash.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;
using protekt::app::load_scenario_data;
using Names = std::vector<std::string>;

UnitView own_unit(std::uint32_t id, UnitKind kind, int x, int y) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = Side::Enemy;
    v.x = x;
    v.y = y;
    v.hp = 100;
    v.raw_x = x << 16;
    v.raw_y = y << 16;
    return v;
}

/// The alien side's view: a factory (1) and `tanks` tanks, ids 2 and up, one human tank far off.
Observation view_of(std::uint32_t tanks) {
    Observation o;
    o.own.push_back(own_unit(1, UnitKind::Factory, 200, 200));
    for (std::uint32_t i = 0; i < tanks; ++i) {
        o.own.push_back(own_unit(2 + i, UnitKind::Tank, 180 + static_cast<int>(3 * i), 190));
    }
    UnitView human = own_unit(100, UnitKind::Tank, 30, 30);
    human.side = Side::Player;
    o.enemy.push_back(human);
    return o;
}

ScriptWave wave_of(std::string name, WaveWhen when, std::string after = {}) {
    ScriptWave wave;
    wave.name = std::move(name);
    wave.when = when;
    wave.after = std::move(after);
    wave.to = "gate";
    wave.units = {UnitKind::Tank};
    return wave;
}

ScriptWave wave_at(std::string name, Tick at) {
    ScriptWave wave = wave_of(std::move(name), WaveWhen::Tick);
    wave.at = at;
    return wave;
}

Script script_of(std::vector<ScriptWave> waves) {
    Script script;
    script.points = {ScriptPoint{"gate", 150, 150}, ScriptPoint{"ridge", 170, 170}};
    script.waves = std::move(waves);
    return script;
}

void think(ScriptedCommander& commander, Observation& seen, Tick tick) {
    seen.tick = tick;
    std::vector<Order> out;
    commander.think(seen, out);
}

void kill(Observation& seen, std::uint32_t id) {
    std::erase_if(seen.own, [id](const UnitView& u) { return u.id.value == id; });
}

UnitView& unit(Observation& seen, std::uint32_t id) {
    return *std::find_if(seen.own.begin(), seen.own.end(),
                         [id](const UnitView& u) { return u.id.value == id; });
}

/// One of the three causes the sim counts: which count sends it, and which do not.
struct Counted {
    WaveWhen when;
    std::uint32_t SideTally::* count;
};
constexpr std::array<Counted, 3> kCounted{{
    {WaveWhen::UnitBuilt, &SideTally::built},
    {WaveWhen::UnitDestroyed, &SideTally::destroyed},
    {WaveWhen::BaseHit, &SideTally::base_hits},
}};

} // namespace

// ---------------------------------------------------------------- the three the sim counts

TEST(ScriptAlphabet, ACountedCauseWaitsThenGoesOnItsOwnCrossingAndOnlyOnce) {
    for (const Counted& cause : kCounted) {
        SCOPED_TRACE(static_cast<int>(cause.when));
        Observation seen = view_of(1);
        ScriptedCommander commander;
        commander.set_script(script_of({wave_of("answer", cause.when)}), seen);
        // Everything else that is counted happens, over and over: none of it is this cause.
        for (Tick tick = 0; tick < 3000; tick += 30) {
            ++seen.hits_taken;
            for (const Counted& other : kCounted) {
                seen.tally.*other.count += other.when == cause.when ? 0U : 1U;
            }
            think(commander, seen, tick);
            ASSERT_TRUE(commander.sent_wave_names().empty()) << "sent at tick " << tick;
        }
        seen.tally.*cause.count += 1;
        think(commander, seen, 3000);
        EXPECT_EQ(commander.sent_wave_names(), Names{"answer"});
        const auto plan = commander.plan(seen);
        ASSERT_EQ(plan.waves.size(), 1U);
        EXPECT_EQ(plan.waves.at(0).due, std::optional<Tick>{3000});
        // It goes on happening: the wave does not go again.
        for (Tick tick = 3030; tick < 6000; tick += 30) {
            seen.tally.*cause.count += 1;
            think(commander, seen, tick);
        }
        EXPECT_EQ(commander.sent_wave_names(), Names{"answer"});
        EXPECT_EQ(commander.plan(seen).waves.at(0).due, std::optional<Tick>{3000}) << "sent twice";
    }
}

TEST(ScriptAlphabet, WhatWasCountedBeforeTheWaveWasLoadedIsNotItsCause) {
    for (const Counted& cause : kCounted) {
        SCOPED_TRACE(static_cast<int>(cause.when));
        Observation seen = view_of(1);
        seen.tally.*cause.count = 5;
        ScriptedCommander commander;
        commander.set_script(script_of({wave_of("answer", cause.when)}), seen);
        think(commander, seen, 30);
        EXPECT_TRUE(commander.sent_wave_names().empty());
        // A reload in the same battle starts from the count it finds, too.
        seen.tally.*cause.count = 6;
        ASSERT_EQ(commander.reload(script_of({wave_of("answer", cause.when)}), seen), "");
        think(commander, seen, 60);
        EXPECT_TRUE(commander.sent_wave_names().empty());
        seen.tally.*cause.count = 7;
        think(commander, seen, 90);
        EXPECT_EQ(commander.sent_wave_names(), Names{"answer"});
    }
}

// ---------------------------------------------------------------- wave_lost

TEST(ScriptAlphabet, AWaveIsLostWhenTheLastUnitItSentIsDeadAndTheCounterWaveGoesOnce) {
    ScriptWave first = wave_at("first", 60);
    first.units = {UnitKind::Tank, UnitKind::Tank}; // ids 2 and 3
    Observation seen = view_of(5);
    ScriptedCommander commander;
    commander.set_script(script_of({first, wave_at("other", 60), // id 4
                                    wave_of("counter", WaveWhen::WaveLost, "first")}),
                         seen);
    think(commander, seen, 30);
    EXPECT_TRUE(commander.sent_wave_names().empty());
    for (Tick tick = 60; tick < 600; tick += 30) {
        think(commander, seen, tick);
    }
    kill(seen, 4); // the OTHER wave is lost: not the one it names
    think(commander, seen, 600);
    kill(seen, 2); // half of it
    think(commander, seen, 630);
    EXPECT_EQ(commander.sent_wave_names(), (Names{"first", "other"}));
    kill(seen, 3); // the last of it
    think(commander, seen, 660);
    EXPECT_EQ(commander.sent_wave_names(), (Names{"first", "other", "counter"}));
    think(commander, seen, 690);
    EXPECT_EQ(commander.plan(seen).waves.at(2).due, std::optional<Tick>{660}) << "sent twice";
}

TEST(ScriptAlphabet, AWaveThatHasNotGoneIsNotLostHoweverManyOfItsUnitsAreDead) {
    Observation seen = view_of(2);
    ScriptedCommander commander;
    commander.set_script(script_of({wave_of("first", WaveWhen::Attacked), // never comes
                                    wave_of("counter", WaveWhen::WaveLost, "first")}),
                         seen);
    kill(seen, 2);
    for (Tick tick = 0; tick < 3000; tick += 30) {
        think(commander, seen, tick);
    }
    EXPECT_TRUE(commander.sent_wave_names().empty());
}

TEST(ScriptAlphabet, ABuiltWaveIsLostWithTheUnitsItSentNotWithTheOnesItHolds) {
    ScriptWave first = wave_at("first", 60);
    first.built = true;
    first.every = 900;
    Script script = script_of({first, wave_of("counter", WaveWhen::WaveLost, "first")});
    script.economy.build = {UnitKind::Tank};
    Observation seen = view_of(1); // id 2: the counter-wave's
    ScriptedCommander commander;
    commander.set_script(script, seen);
    seen.own.push_back(own_unit(50, UnitKind::Tank, 195, 195)); // the factory's first
    think(commander, seen, 30);
    think(commander, seen, 60);
    ASSERT_EQ(commander.sent_wave_names(), Names{"first"});
    seen.own.push_back(own_unit(51, UnitKind::Tank, 195, 195)); // held for the next beat
    think(commander, seen, 90);
    EXPECT_EQ(commander.sent_wave_names(), Names{"first"});
    kill(seen, 50);
    think(commander, seen, 120);
    EXPECT_EQ(commander.sent_wave_names(), (Names{"first", "counter"}));
}

TEST(ScriptAlphabet, ALossIsRememberedUntilABuiltCounterWaveHasAUnitToGoWith) {
    ScriptWave first = wave_at("first", 30);
    first.built = true;
    first.every = 90;
    ScriptWave counter = wave_of("counter", WaveWhen::WaveLost, "first");
    counter.built = true;
    counter.units = {UnitKind::Scout};
    Script script = script_of({first, counter});
    script.economy.build = {UnitKind::Tank, UnitKind::Scout};
    Observation seen = view_of(0);
    ScriptedCommander commander;
    commander.set_script(script, seen);
    seen.own.push_back(own_unit(50, UnitKind::Tank, 195, 195));
    think(commander, seen, 30);
    kill(seen, 50);
    think(commander, seen, 60); // lost, and no scout is built yet
    seen.own.push_back(own_unit(51, UnitKind::Tank, 195, 195));
    think(commander, seen, 120); // "first" is out again
    ASSERT_EQ(commander.sent_wave_names(), Names{"first"});
    seen.own.push_back(own_unit(52, UnitKind::Scout, 195, 195));
    think(commander, seen, 150);
    EXPECT_EQ(commander.sent_wave_names(), (Names{"first", "counter"}));
}

TEST(ScriptAlphabet, AReloadHearsTheLossOfAWaveAlreadySentButNotOneThatCameBeforeIt) {
    const Script script
        = script_of({wave_at("first", 0), wave_of("counter", WaveWhen::WaveLost, "first")});
    const Script counter_only = script_of({wave_of("counter", WaveWhen::WaveLost, "first")});
    for (const bool rewritten : {false, true}) { // reloaded while the first wave is out
        SCOPED_TRACE(rewritten);
        Observation seen = view_of(2); // 2: first; 3: the counter-wave's
        ScriptedCommander commander;
        commander.set_script(script, seen);
        think(commander, seen, 0);
        const auto countered = [&](Tick tick) {
            think(commander, seen, tick);
            const Names names = commander.sent_wave_names();
            return std::count(names.begin(), names.end(), "counter") == 1;
        };
        ASSERT_EQ(commander.reload(rewritten ? script : counter_only, seen), "");
        EXPECT_FALSE(countered(30));
        EXPECT_FALSE(countered(60));
        kill(seen, 2);
        if (rewritten) {
            // The file still writes "first" at a tick now past, so the reload sent it AGAIN (G81),
            // with the one tank held: "first" is lost when all it sent, both times, are dead.
            EXPECT_FALSE(countered(90));
            kill(seen, 3);
        }
        EXPECT_TRUE(countered(120));
    }
    { // reloaded after it was lost and answered: the answer is not given a second time
        Observation seen = view_of(2);
        ScriptedCommander commander;
        commander.set_script(script, seen);
        think(commander, seen, 0);
        kill(seen, 2);
        think(commander, seen, 30);
        ASSERT_EQ(commander.sent_wave_names(), (Names{"first", "counter"}));
        ASSERT_EQ(commander.reload(counter_only, seen), "");
        think(commander, seen, 60);
        EXPECT_EQ(commander.sent_wave_names(), (Names{"first", "counter"}));
    }
}

// ---------------------------------------------------------------- plan_done

TEST(ScriptAlphabet, ThePlanIsDoneWhenEveryWaveWentEveryHoldStandsAndNothingMoves) {
    Script script = script_of({wave_at("first", 60), wave_of("finale", WaveWhen::PlanDone),
                               // Neither of these can be over before the plan is: not waited for.
                               wave_of("encore", WaveWhen::PlanDone)});
    ScriptWave tail = wave_of("tail", WaveWhen::Tick, "finale");
    tail.delay = 300;
    script.waves.push_back(tail);
    script.holds.push_back(ScriptHold{"ridge", {UnitKind::Turret}, {}});
    script.holds.push_back(ScriptHold{"gate", {UnitKind::Tank}, "finale"}); // nor this one
    Observation seen = view_of(0);
    seen.own.push_back(own_unit(10, UnitKind::Turret, 170, 175)); // the hold's
    for (std::uint32_t id = 11; id < 15; ++id) {                  // first, finale, encore, tail
        seen.own.push_back(own_unit(id, UnitKind::Tank, 180 + static_cast<int>(id), 190));
    }
    ScriptedCommander commander;
    commander.set_script(script, seen);
    Tick tick = 0;
    const auto thinks = [&](int count) {
        for (int i = 0; i < count; ++i, tick += 30) {
            think(commander, seen, tick);
        }
        return commander.sent_wave_names();
    };
    EXPECT_TRUE(thinks(2).empty()) << "a wave had not gone";
    unit(seen, 11).raw_vx = 9000;
    unit(seen, 10).raw_vx = 3000;
    EXPECT_EQ(thinks(5), Names{"first"}) << "both were on their way";
    unit(seen, 11).raw_vx = 0;
    EXPECT_EQ(thinks(5), Names{"first"}) << "the turret was still crawling to its hold";
    unit(seen, 10).raw_vx = 0;
    EXPECT_EQ(thinks(5), Names{"first"}) << "the turret had stopped and was not up";
    unit(seen, 10).kind = UnitKind::DeployedTurret;
    unit(seen, 11).raw_vy = -1;
    EXPECT_EQ(thinks(5), Names{"first"}) << "the wave was moving again";
    unit(seen, 11).raw_vy = 0;
    const Tick settled = tick;
    EXPECT_EQ(thinks(2), (Names{"first", "finale", "encore"}));
    EXPECT_EQ(commander.plan(seen).waves.at(1).due, std::optional<Tick>{settled + 30});
    unit(seen, 11).raw_vx = 9000; // undone and done again: they do not go again
    thinks(3);
    unit(seen, 11).raw_vx = 0;
    thinks(3);
    EXPECT_EQ(commander.plan(seen).waves.at(1).due, std::optional<Tick>{settled + 30});
}

TEST(ScriptAlphabet, APlanWithAWaveThatNeverGoesOrAHoldThatIsNeverFilledIsNeverDone) {
    for (const bool hold : {false, true}) {
        Script script = script_of({wave_of("finale", WaveWhen::PlanDone)});
        if (hold) {
            script.holds.push_back(ScriptHold{"ridge", {UnitKind::Turret}, {}}); // there is none
        } else {
            script.waves.push_back(wave_of("never", WaveWhen::Attacked));
        }
        Observation seen = view_of(2);
        ScriptedCommander commander;
        commander.set_script(script, seen);
        for (Tick tick = 0; tick < 6000; tick += 30) {
            think(commander, seen, tick);
        }
        EXPECT_TRUE(commander.sent_wave_names().empty()) << (hold ? "hold" : "wave");
    }
}

TEST(ScriptAlphabet, WorkThatNeverEndsIsNotThePlanMoving) {
    // A scavenger out for litter and a spare tank driving about were sent nowhere by the plan.
    Observation seen = view_of(3); // tanks 3 and 4 are the waves', being the last
    seen.own.insert(seen.own.begin(), own_unit(60, UnitKind::Scavenger, 190, 200));
    ScriptedCommander commander;
    commander.set_script(script_of({wave_at("first", 0), wave_of("finale", WaveWhen::PlanDone)}),
                         seen);
    unit(seen, 2).raw_vx = 9000;
    unit(seen, 60).raw_vx = 9000;
    for (Tick tick = 0; tick < 150; tick += 30) {
        think(commander, seen, tick);
    }
    EXPECT_EQ(commander.sent_wave_names(), (Names{"first", "finale"}));
    // Tick 30 finds it at rest, tick 60 finds it so still.
    EXPECT_EQ(commander.plan(seen).waves.at(1).due, std::optional<Tick>{60});
}

// ---------------------------------------------------------------- order and trace

TEST(ScriptAlphabet, TheOrderTheUnitsAreListedInDecidesNothing) {
    const auto run = [](bool reversed) {
        Observation seen = view_of(5);
        ScriptedCommander commander;
        commander.set_script(script_of({wave_at("first", 0), wave_at("second", 0),
                                        wave_of("counter", WaveWhen::WaveLost, "second"),
                                        wave_of("built", WaveWhen::UnitBuilt),
                                        wave_of("finale", WaveWhen::PlanDone)}),
                             seen);
        std::vector<std::optional<Tick>> due;
        for (Tick tick = 0; tick < 900; tick += 30) {
            if (tick == 300) {
                kill(seen, 3);
            }
            seen.tally.built = tick >= 450 ? 2 : 0;
            unit(seen, 2).raw_vx = tick < 600 ? 500 : 0;
            Observation shown = seen;
            if (reversed) {
                std::reverse(shown.own.begin(), shown.own.end());
            }
            think(commander, shown, tick);
        }
        for (const auto& wave : commander.plan(seen).waves) {
            due.push_back(wave.sent ? wave.due : std::nullopt);
        }
        return due;
    };
    const std::vector<std::optional<Tick>> forward = run(false);
    EXPECT_EQ(forward, (std::vector<std::optional<Tick>>{0, 0, 300, 450, 630}));
    EXPECT_EQ(run(true), forward);
}

TEST(ScriptAlphabet, TheTraceSaysWhatEachWaitsForAndThatItWent) {
    std::ostringstream trace;
    ScriptedCommander commander;
    commander.set_trace(&trace);
    Observation seen = view_of(6);
    commander.set_script(
        script_of({wave_at("first", 60), wave_of("b", WaveWhen::UnitBuilt),
                   wave_of("d", WaveWhen::UnitDestroyed), wave_of("h", WaveWhen::BaseHit),
                   wave_of("l", WaveWhen::WaveLost, "first"), wave_of("p", WaveWhen::PlanDone)}),
        seen);
    think(commander, seen, 30);
    think(commander, seen, 60);
    think(commander, seen, 90);
    seen.tally = SideTally{1, 1, 1};
    kill(seen, 2);
    think(commander, seen, 120);
    think(commander, seen, 150);
    think(commander, seen, 180);
    const std::string text = trace.str();
    for (const char* line : {
             "[30] wave \"b\"  when unit_built  waiting: no producer has finished a unit (tick 30)",
             "[30] wave \"d\"  when unit_destroyed  waiting: no unit has been lost (tick 30)",
             "[30] wave \"h\"  when base_hit  waiting: no building has been hit (tick 30)",
             "[30] wave \"l\" after \"first\"  when wave_lost  blocked: that wave has not started",
             "[90] wave \"l\" after \"first\"  when wave_lost  waiting: 1 of its unit(s) live",
             "[30] wave \"p\"  when plan_done  waiting: a wave has not been sent (tick 30)",
             "[120] wave \"b\"  when unit_built  sent at tick 120 to \"gate\" with 1 unit(s), once",
             "[120] wave \"l\" after \"first\"  when wave_lost  sent at tick 120",
             "when plan_done  sent at tick",
         }) {
        EXPECT_NE(text.find(line), std::string::npos) << line << "\n--- in ---\n" << text;
    }
}

// ---------------------------------------------------------------- the file

namespace {
const std::string kGroup = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 2\ndy = 2\n";
const std::string kPoints = "\n[script]\n[script.points]\ngate = [9, 22]\n";

std::string wave_text(const std::string& name, const std::string& when) {
    std::string text = "[[script.waves]]\nto = \"gate\"\nunits = [\"tank\"]\nname = \"";
    text.append(name).append("\"\n").append(when);
    return text;
}

/// `when = "WORD"`, and `after = "NAME"` when one is given.
std::string sent_on(std::string_view word, std::string_view after = {}) {
    std::string text = "when = \"";
    text.append(word).append("\"\n");
    if (!after.empty()) {
        text.append("after = \"").append(after).append("\"\n");
    }
    return text;
}

/// A wave "first" by the clock, then a wave `name` that says `when`.
std::string after_first(const std::string& name, const std::string& when) {
    return wave_text("first", "at = 5\n").append(wave_text(name, when));
}

constexpr std::array<std::pair<std::string_view, WaveWhen>, 7> kWords{{
    {"alien_seen", WaveWhen::AlienSeen},
    {"attacked", WaveWhen::Attacked},
    {"unit_built", WaveWhen::UnitBuilt},
    {"unit_destroyed", WaveWhen::UnitDestroyed},
    {"wave_lost", WaveWhen::WaveLost},
    {"base_hit", WaveWhen::BaseHit},
    {"plan_done", WaveWhen::PlanDone},
}};
} // namespace

TEST(ScriptAlphabet, TheFileSaysAllSevenAndTheRefusalAndTheTemplateListThem) {
    const std::string help = protekt::app::scenario_template();
    const auto unknown
        = load_scenario_data(kGroup + kPoints + wave_text("w", "when = \"wave_sent\"\n"));
    ASSERT_FALSE(unknown.ok);
    EXPECT_EQ(kWhenCauses.size(), kWords.size());
    for (const auto& [word, when] : kWords) {
        const std::string quoted = "\"" + std::string(word) + "\"";
        const std::string_view lost = when == WaveWhen::WaveLost ? "first" : "";
        const auto parse
            = load_scenario_data(kGroup + kPoints + after_first("w", sent_on(word, lost)));
        ASSERT_TRUE(parse.ok) << word << ": " << parse.error;
        EXPECT_EQ(parse.data.script.waves.at(1).when, when) << word;
        EXPECT_NE(unknown.error.find(quoted + " ("), std::string::npos) << unknown.error;
        EXPECT_NE(help.find(quoted + " ("), std::string::npos) << word;
    }
}

TEST(ScriptAlphabet, AWaveLostThatNamesNoEarlierWaveIsRefusedByName) {
    const auto refusal = [](const std::string& waves) {
        const auto parse = load_scenario_data(kGroup + kPoints + waves);
        EXPECT_FALSE(parse.ok) << waves;
        return parse.error;
    };
    const auto says = [](const std::string& error, std::string_view needle) {
        EXPECT_NE(error.find(needle), std::string::npos) << error;
    };
    const std::string none = refusal(after_first("counter", sent_on("wave_lost")));
    says(none, "wave \"counter\"");
    says(none, "wave_lost");
    says(none, "'after'");
    // No such wave; and itself.
    says(refusal(after_first("counter", sent_on("wave_lost", "ghost"))),
         "wave \"counter\" comes 'after' \"ghost\", which is no wave written before it");
    says(refusal(after_first("counter", sent_on("wave_lost", "counter"))),
         "wave \"counter\" comes 'after' \"counter\", which is no wave written before it");
    // A wave written later is no earlier wave.
    says(refusal(wave_text("counter", sent_on("wave_lost", "first"))
                 + wave_text("first", "at = 5\n")),
         "comes 'after' \"first\", which is no wave written before it");
    // It goes the moment the wave is lost: no clock beside it.
    const std::string lost = sent_on("wave_lost", "first");
    says(refusal(after_first("counter", lost + "delay = 30\n")), "it takes no 'delay'");
    says(refusal(after_first("counter", lost + "at = 30\n")), "exactly one says when");
    // No other cause takes an `after`.
    for (const auto& [word, when] : kWords) {
        if (when != WaveWhen::WaveLost) {
            says(refusal(after_first("w", sent_on(word, "first"))), "exactly one says when");
        }
    }
}

// ---------------------------------------------------------------- the sim, end to end

namespace {

/// Both sides alike: three tanks (they shoot what comes near) and a factory, scrap enough
/// for a scavenger or two. The alien's plan names every cause.
const std::string kBattle = R"(
[[group]]
kind = "tank"
count = 3
dx = 6
dy = 2

[[group]]
kind = "factory"
count = 1
dx = 0
dy = 0

[alien]
litter = 0
bank = 40

[human]
litter = 0

[script]
[script.points]
yard = [150, 150]

[script.economy]
build = ["scavenger"]

[[script.waves]]
name  = "first"
at    = 60
to    = "human"
units = ["scout"]

[[script.waves]]
name  = "counter"
when  = "wave_lost"
after = "first"
to    = "human"
units = ["tank"]

[[script.waves]]
name  = "fresh"
when  = "unit_built"
from  = "built"
to    = "yard"
units = ["scavenger"]

[[script.waves]]
name  = "revenge"
when  = "unit_destroyed"
to    = "yard"
units = ["tank"]

[[script.waves]]
name  = "guard"
when  = "base_hit"
to    = "yard"
units = ["tank"]
)";

struct Played {
    std::vector<std::pair<std::string, Tick>> sent; ///< each wave, the tick it went on
    std::optional<Tick> first_dead;                 ///< the first wave's one scout
    std::optional<Tick> first_built;                ///< `Sim::tally` first says so
    std::uint64_t hash{};
    Tick tick{};
    std::string dump;

    [[nodiscard]] std::optional<Tick> went(std::string_view name) const {
        for (const auto& [wave, tick_sent] : sent) {
            if (wave == name) {
                return tick_sent;
            }
        }
        return std::nullopt;
    }
};

/// The first think at or after the end of the step that made it so.
Tick think_after(std::optional<Tick> tick) { return (tick.value_or(1'000'000) + 29) / 30 * 30; }

Played play() {
    constexpr Tick kTicks = 1500;
    constexpr std::uint64_t kSeed = 42;
    auto parse = load_scenario_data(kBattle);
    EXPECT_TRUE(parse.ok) << parse.error;
    if (!parse.ok) {
        return {};
    }
    EXPECT_EQ(choose_script(parse.data, false), "");
    parse.data.sight = false;
    Sim sim = Sim::create(skirmish(kSeed, parse.data));
    ScriptedCommander alien;
    const Observation opening = observe(sim, Side::Enemy);
    alien.set_script(parse.data.script, opening);
    const auto scout = std::find_if(opening.own.begin(), opening.own.end(),
                                    [](const UnitView& u) { return u.kind == UnitKind::Scout; });
    if (scout == opening.own.end()) {
        ADD_FAILURE() << "the rig is wrong: the first wave has no scout";
        return {};
    }
    const UnitId first = scout->id;
    Played played;
    for (Tick t = 0; t < kTicks; ++t) {
        std::vector<Order> orders;
        alien.think(observe(sim, Side::Enemy), orders);
        for (const std::string& name : alien.sent_wave_names()) {
            if (!played.went(name)) {
                played.sent.emplace_back(name, sim.tick());
            }
        }
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
        if (!played.first_built && sim.tally(Side::Enemy).built > 0) {
            played.first_built = sim.tick();
        }
        const Unit* unit = sim.find(first);
        if (!played.first_dead && (unit == nullptr || !unit->alive)) {
            played.first_dead = sim.tick();
        }
    }
    played.hash = sim.state_hash();
    played.tick = sim.tick();
    protekt::app::DumpContext context;
    context.scenario = protekt::app::DumpSource{"alphabet.toml", kBattle};
    played.dump = protekt::app::write_dump(sim, context);
    return played;
}

/// The one battle, played once.
const Played& battle() {
    static const Played played = play();
    return played;
}

} // namespace

TEST(ScriptAlphabet, HisAcceptanceTheCounterWaveGoesTheMomentTheFirstIsWiped) {
    const Played& played = battle();
    ASSERT_TRUE(played.first_dead.has_value()) << "the rig is wrong: the scout was never killed";
    EXPECT_EQ(played.went("first"), std::optional<Tick>{60});
    EXPECT_EQ(played.went("counter"), std::optional<Tick>{think_after(played.first_dead)});
    EXPECT_EQ(played.went("revenge"), std::optional<Tick>{think_after(played.first_dead)})
        << "a unit of the side had died";
}

TEST(ScriptAlphabet, HisAcceptanceAUnitBuiltWaveWaitsForItsOwnProducer) {
    const Played& played = battle();
    ASSERT_TRUE(played.first_built.has_value()) << "the rig is wrong: nothing was built";
    EXPECT_GT(played.first_built.value_or(0), 0U);
    EXPECT_EQ(played.went("fresh"), std::optional<Tick>{think_after(played.first_built)});
}

TEST(ScriptAlphabet, ADumpOfABattleSentByTheseCausesReplaysToTheSameHash) {
    const Played& played = battle();
    for (const char* name : {"counter", "fresh", "revenge"}) {
        ASSERT_TRUE(played.went(name).has_value()) << name << " never went: nothing is proved";
    }
    std::string error;
    const std::optional<protekt::app::Dump> dump = protekt::app::parse_dump(played.dump, &error);
    ASSERT_TRUE(dump.has_value()) << error;
    const protekt::app::Dump read = dump.value_or(protekt::app::Dump{});
    const protekt::app::DumpReplay replay = protekt::app::replay_dump(read);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.tick, played.tick);
    EXPECT_EQ(replay.hash, played.hash) << protekt::app::first_difference(read.state, replay.state);
}

namespace {
/// A human tank beside `kind`, an unarmed alien one or a building, firing at it until it is dead.
SideTally shot_dead(UnitKind kind, Side victim, bool* died) {
    Scenario scenario;
    scenario.seed = 7;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 108, 100});
    scenario.spawns.push_back(Spawn{kind, victim, 112, 101});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Enemy, 200, 200});
    Sim sim = Sim::create(scenario);
    const UnitId shooter = sim.units().at(0).id;
    const UnitId mark = sim.units().at(1).id;
    for (int i = 0; i < 6000; ++i) {
        const Unit* target = sim.find(mark);
        if (target == nullptr || !target->alive) {
            break;
        }
        sim.enqueue(Order{shooter, orders::FireTowards{target->x, target->y}});
        sim.step();
    }
    const Unit* target = sim.find(mark);
    *died = target == nullptr || !target->alive;
    const SideTally tally = sim.tally(victim);
    const SideTally shown = observe(sim, victim).tally;
    EXPECT_EQ(shown.built, tally.built);
    EXPECT_EQ(shown.destroyed, tally.destroyed);
    EXPECT_EQ(shown.base_hits, tally.base_hits);
    EXPECT_EQ(tally.built, 0U) << "nothing was built";
    const SideTally other = sim.tally(victim == Side::Enemy ? Side::Player : Side::Enemy);
    EXPECT_EQ(other.destroyed + other.base_hits, 0U) << "one side's loss is not the other's";
    return tally;
}
} // namespace

TEST(ScriptAlphabet, TheSimCountsADeathOnceAndABaseHitOnlyOnABuilding) {
    bool died = false;
    SideTally tally = shot_dead(UnitKind::Scavenger, Side::Enemy, &died);
    ASSERT_TRUE(died);
    EXPECT_EQ(tally.destroyed, 1U);
    EXPECT_EQ(tally.base_hits, 0U) << "a scavenger is no building";

    tally = shot_dead(UnitKind::Factory, Side::Enemy, &died);
    ASSERT_TRUE(died);
    EXPECT_EQ(tally.destroyed, 1U) << "a building is a unit";
    EXPECT_GT(tally.base_hits, 1U);

    // A friend's bolt is no attack on the base -- and the dead are dead whoever shot them.
    tally = shot_dead(UnitKind::Factory, Side::Player, &died);
    EXPECT_EQ(tally.base_hits, 0U);
    EXPECT_EQ(tally.destroyed, died ? 1U : 0U);
}

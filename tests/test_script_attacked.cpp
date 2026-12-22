// G127: THE PLAN KNOWS WHEN IT IS HIT. `when = "attacked"` sends a wave the first think after one
// of THIS SIDE's units was damaged by the other side -- the sim's own record of every hit
// (`impacts`, the event the `damaged` stance trigger reads), kept as a per-side tally
// (`Sim::hits_taken`) and shown to the side's commander in its `Observation`. These tests pin: it
// waits while nothing is hit and goes once after; another side's damage is not this side's; the
// trace names the cause; the file accepts the word and refuses an unknown one with the list; and a
// plan with no `when` is the battle it was (its hash).
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

constexpr std::uint32_t kFactoryId = 1;
constexpr std::uint32_t kWaveTank = 2;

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

/// The alien side's observation: its factory and the wave's tank, one human tank far off; the side
/// has taken `hits` hostile hits so far in the battle.
Observation observation(Tick tick, std::uint32_t hits) {
    Observation o;
    o.tick = tick;
    o.own.push_back(own_unit(kFactoryId, UnitKind::Factory, 200, 200));
    o.own.push_back(own_unit(kWaveTank, UnitKind::Tank, 190, 190));
    UnitView human = own_unit(100, UnitKind::Tank, 30, 30);
    human.side = Side::Player;
    o.enemy.push_back(human);
    o.hits_taken = hits;
    return o;
}

Script hit_script() {
    ScriptWave wave;
    wave.name = "answer";
    wave.when = WaveWhen::Attacked;
    wave.to = std::string(kScriptEnemy);
    wave.units = {UnitKind::Tank};
    Script script;
    script.waves.push_back(wave);
    return script;
}

bool orders_unit(const std::vector<Order>& out, std::uint32_t id) {
    for (const Order& order : out) {
        if (order.unit.value == id) {
            return true;
        }
    }
    return false;
}

std::vector<Order> think_at(ScriptedCommander& commander, Tick tick, std::uint32_t hits) {
    std::vector<Order> out;
    commander.think(observation(tick, hits), out);
    return out;
}

} // namespace

TEST(ScriptAttacked, AWaveWaitsWhileNothingIsHitAndGoesOnceAfter) {
    ScriptedCommander commander;
    commander.set_script(hit_script(), observation(0, 0));
    for (Tick tick = 0; tick < 3000; tick += 30) {
        EXPECT_FALSE(orders_unit(think_at(commander, tick, 0), kWaveTank))
            << "sent with nothing hit, tick " << tick;
    }
    EXPECT_TRUE(commander.sent_wave_names().empty());
    EXPECT_TRUE(orders_unit(think_at(commander, 3000, 1), kWaveTank)) << "the hit did not send it";
    EXPECT_EQ(commander.sent_wave_names(), std::vector<std::string>{"answer"});
    for (Tick tick = 3030; tick < 6000; tick += 30) {
        think_at(commander, tick, static_cast<std::uint32_t>(tick)); // hit on and on
    }
    EXPECT_EQ(commander.sent_wave_names(), std::vector<std::string>{"answer"}) << "sent twice";
}

TEST(ScriptAttacked, AHitBeforeTheWaveWasLoadedIsNotItsCause) {
    // A wave hears the hits that come after it is loaded: one reloaded in a battle already under
    // fire waits for the NEXT hit, not for a count it was never there to see.
    ScriptedCommander commander;
    commander.set_script(hit_script(), observation(0, 5));
    EXPECT_FALSE(orders_unit(think_at(commander, 30, 5), kWaveTank));
    EXPECT_TRUE(orders_unit(think_at(commander, 60, 6), kWaveTank));
}

TEST(ScriptAttacked, TheTraceSaysWhatItWaitsForAndThatItWent) {
    std::ostringstream trace;
    ScriptedCommander commander;
    commander.set_trace(&trace);
    commander.set_script(hit_script(), observation(0, 0));
    think_at(commander, 30, 0);
    think_at(commander, 60, 3);
    const std::string text = trace.str();
    EXPECT_NE(text.find("[30] wave \"answer\"  when attacked  waiting: nothing has been hit (tick "
                        "30)"),
              std::string::npos)
        << text;
    EXPECT_NE(text.find("[60] wave \"answer\"  when attacked  sent at tick 60 to \"human\" with 1 "
                        "unit(s), once"),
              std::string::npos)
        << text;
}

namespace {

/// A hand-built battle: a human tank next to an alien factory (unarmed: nothing shoots back), the
/// alien's wave tank parked far off, the human's spare tank far off the other way.
Scenario rig() {
    Scenario scenario;
    scenario.seed = 7;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 108, 100});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 112, 101});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Enemy, 200, 200});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 20, 20});
    return scenario;
}

} // namespace

TEST(ScriptAttacked, TheSimCountsOnlyTheOtherSidesHitsOnASide) {
    Sim sim = Sim::create(rig());
    const UnitId shooter = sim.units().at(0).id;
    const UnitId mark = sim.units().at(1).id;
    for (int i = 0; i < 600; ++i) {
        const Unit* target = sim.find(mark);
        ASSERT_NE(target, nullptr);
        sim.enqueue(Order{shooter, orders::FireTowards{target->x, target->y}});
        sim.step();
    }
    EXPECT_GT(sim.hits_taken(Side::Enemy), 0U) << "the factory was never hit: the rig is wrong";
    EXPECT_EQ(sim.hits_taken(Side::Player), 0U) << "the alien's damage counted for the human";
    EXPECT_EQ(observe(sim, Side::Enemy).hits_taken, sim.hits_taken(Side::Enemy));
    EXPECT_EQ(observe(sim, Side::Player).hits_taken, 0U);
}

TEST(ScriptAttacked, HisAcceptanceTheFirstHitSendsTheWaveAndAnEnemysHitDoesNot) {
    Sim sim = Sim::create(rig());
    const UnitId shooter = sim.units().at(0).id;
    const UnitId mark = sim.units().at(1).id;
    ScriptedCommander alien;
    ScriptedCommander human; // the human side's plan: its units are never hit in this rig
    std::ostringstream trace;
    alien.set_trace(&trace);
    alien.set_script(hit_script(), observe(sim, Side::Enemy));
    human.set_script(hit_script(), observe(sim, Side::Player));
    std::optional<Tick> first_hit;
    std::optional<Tick> sent;
    std::optional<Tick> human_sent;
    std::optional<Tick> human_hit;
    for (int i = 0; i < 900; ++i) {
        std::vector<Order> orders;
        alien.think(observe(sim, Side::Enemy), orders);
        if (!sent && !alien.sent_wave_names().empty()) {
            sent = sim.tick();
        }
        std::vector<Order> ignored;
        human.think(observe(sim, Side::Player), ignored);
        if (!human_sent && !human.sent_wave_names().empty()) {
            human_sent = sim.tick();
        }
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        const Unit* target = sim.find(mark);
        ASSERT_NE(target, nullptr);
        sim.enqueue(Order{shooter, orders::FireTowards{target->x, target->y}});
        sim.step();
        if (!first_hit && sim.hits_taken(Side::Enemy) > 0) {
            first_hit = sim.tick();
        }
        if (!human_hit && sim.hits_taken(Side::Player) > 0) {
            human_hit = sim.tick(); // the alien wave got there and shot back
        }
    }
    ASSERT_TRUE(first_hit.has_value()) << "the factory was never hit: the rig is wrong";
    ASSERT_TRUE(sent.has_value()) << "the hit never sent the wave\n" << trace.str();
    constexpr Tick kNever = 1'000'000;
    const Tick alien_sent = sent.value_or(kNever);
    // The first think at or after the hit: commanders think on multiples of 30.
    EXPECT_EQ(alien_sent, (first_hit.value_or(kNever) + 29) / 30 * 30) << trace.str();
    // The alien's damage is not the human's: the human's wave waits for a hit of its own.
    ASSERT_GT(human_hit.value_or(kNever), alien_sent)
        << "the rig is wrong: the human was hit first";
    EXPECT_GE(human_sent.value_or(kNever), human_hit.value_or(kNever))
        << "the alien's damage sent the human's wave";
    EXPECT_NE(trace.str().find("when attacked  waiting: nothing has been hit"), std::string::npos)
        << trace.str();
}

namespace {
const std::string kBase = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 2\ndy = 2\n";
const std::string kWave = "\n[script]\n[script.points]\ngate = [9, 22]\n[[script.waves]]\n"
                          "name = \"w\"\nto = \"gate\"\nunits = [\"tank\"]\n";
} // namespace

TEST(ScriptAttacked, TheFileSaysItAndRefusesAnUnknownCauseWithTheList) {
    const auto ok = protekt::app::load_scenario_data(kBase + kWave + "when = \"attacked\"\n");
    ASSERT_TRUE(ok.ok) << ok.error;
    ASSERT_EQ(ok.data.script.waves.size(), 1U);
    EXPECT_EQ(ok.data.script.waves.at(0).when, WaveWhen::Attacked);
    // `ally_attacked` is the same thing for a side's plan as `attacked`: one word, not two.
    for (const char* word : {"ally_attacked", "repeat", "damaged"}) {
        const auto bad
            = protekt::app::load_scenario_data(kBase + kWave + "when = \"" + word + "\"\n");
        EXPECT_FALSE(bad.ok) << word;
        EXPECT_NE(bad.error.find("\"alien_seen\""), std::string::npos) << bad.error;
        EXPECT_NE(bad.error.find("\"attacked\""), std::string::npos) << bad.error;
        EXPECT_NE(bad.error.find(word), std::string::npos) << bad.error;
    }
    const auto two
        = protekt::app::load_scenario_data(kBase + kWave + "when = \"attacked\"\nat = 5\n");
    EXPECT_FALSE(two.ok);
    EXPECT_NE(two.error.find("exactly one says when"), std::string::npos) << two.error;
}

TEST(ScriptAttacked, TheTemplatePrintsEveryCauseFromTheParsersTable) {
    const std::string text = protekt::app::scenario_template();
    for (const WhenCause& cause : kWhenCauses) {
        EXPECT_NE(text.find("\"" + std::string(cause.name) + "\""), std::string::npos)
            << cause.name;
    }
    EXPECT_NE(text.find("\"attacked\""), std::string::npos);
}

TEST(ScriptAttacked, APlanWithNoWhenIsTheBattleItWas) {
    // Two tanks in a fight, an alien factory, and a clock-only alien script (a wave at 300 to the
    // human side), 1500 ticks: the hash pinned on the tree before G127. The hit tally is derived
    // from the impacts, so it is not in the hash, and a plan that names no `when` decides the same.
    Scenario scenario;
    scenario.seed = 7;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 108, 100});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Enemy, 112, 101});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 130, 120});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Enemy, 132, 124});
    Sim sim = Sim::create(scenario);
    Script script = hit_script();
    script.waves.at(0).when = WaveWhen::Tick;
    script.waves.at(0).at = Tick{300};
    ScriptedCommander alien;
    alien.set_script(script, observe(sim, Side::Enemy));
    for (Tick t = 0; t < 1500; ++t) {
        std::vector<Order> orders;
        alien.think(observe(sim, Side::Enemy), orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
    }
    EXPECT_GT(sim.hits_taken(Side::Enemy) + sim.hits_taken(Side::Player), 0U)
        << "nobody was hit: the battle does not exercise the tally";
    EXPECT_EQ(alien.sent_wave_names(), std::vector<std::string>{"answer"});
    EXPECT_EQ(sim.state_hash(), 1951217853697365826ULL); // HEAD 18c5317 printed it
}

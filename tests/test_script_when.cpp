// G95: WHEN THE ALIEN IS SEEN -- the first cause a wave can wait for besides a clock. These tests
// pin the four decisions: a sighting fires a wave ONCE (not on every think while it lasts); two
// such waves are `kSeenCooldownTicks` apart; the wave is per wave (no table of its own); and ONLY a
// sighted human unit counts -- a remembered one, and one the model does not know, do not -- and
// that the trace says why a wave has not fired. The observations are built by hand, so the
// commander is given exactly what `Observation` gives it and nothing else.
#include <gtest/gtest.h>

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

constexpr std::uint32_t kFactoryId = 1;
constexpr std::uint32_t kFirstTank = 2;
constexpr std::uint32_t kSecondTank = 3;
constexpr std::uint32_t kHumanTank = 100;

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

/// The alien side's observation: its factory and two tanks (the waves' units), one human tank
/// far off, known as `sight` says. `fog` off leaves the sighting vectors empty, as the sim does.
Observation observation(Tick tick, bool fog, Sight sight) {
    Observation o;
    o.tick = tick;
    o.own.push_back(own_unit(kFactoryId, UnitKind::Factory, 200, 200));
    o.own.push_back(own_unit(kFirstTank, UnitKind::Tank, 190, 190));
    o.own.push_back(own_unit(kSecondTank, UnitKind::Tank, 192, 190));
    UnitView human = own_unit(kHumanTank, UnitKind::Tank, 30, 30);
    human.side = Side::Player;
    o.enemy.push_back(human);
    o.fog = fog;
    if (fog) {
        o.sightings.push_back(Sighting{sight, sight == Sight::Unseen ? Tick{0} : tick});
        o.remembered.push_back(human);
    }
    return o;
}

ScriptWave seen_wave(const std::string& name) {
    ScriptWave wave;
    wave.name = name;
    wave.when = WaveWhen::AlienSeen;
    wave.to = std::string(kScriptEnemy);
    wave.units = {UnitKind::Tank};
    return wave;
}

Script two_seen_waves() {
    Script script;
    script.waves.push_back(seen_wave("first"));
    script.waves.push_back(seen_wave("second"));
    return script;
}

/// Whether `out` orders `id` to do anything at all.
bool orders_unit(const std::vector<Order>& out, std::uint32_t id) {
    for (const Order& order : out) {
        if (order.unit.value == id) {
            return true;
        }
    }
    return false;
}

/// Think at tick, with the sighting as given; the orders it gave.
std::vector<Order> think_at(ScriptedCommander& commander, Tick tick, bool fog, Sight sight) {
    std::vector<Order> out;
    commander.think(observation(tick, fog, sight), out);
    return out;
}

ScriptedCommander bound(const Script& script) {
    ScriptedCommander commander;
    commander.set_script(script, observation(0, true, Sight::Unseen));
    return commander;
}

} // namespace

TEST(ScriptWhen, AWaveWaitsWhileNothingIsSightedAndGoesOnTheTickSomethingIs) {
    ScriptedCommander commander = bound(two_seen_waves());
    for (Tick tick = 0; tick < 3000; tick += 30) {
        const std::vector<Order> out = think_at(commander, tick, true, Sight::Unseen);
        EXPECT_FALSE(orders_unit(out, kFirstTank)) << "sent with nothing sighted, tick " << tick;
    }
    EXPECT_TRUE(commander.sent_wave_names().empty());
    const std::vector<Order> out = think_at(commander, 3000, true, Sight::Seen);
    EXPECT_TRUE(orders_unit(out, kFirstTank)) << "the sighting did not send the wave";
    EXPECT_EQ(commander.sent_wave_names(), std::vector<std::string>{"first"});
}

TEST(ScriptWhen, ARememberedUnitIsNotASighting) {
    // DECISION 4: Stale is where a unit WAS. A trigger fired on it would send a wave at a ghost.
    ScriptedCommander commander = bound(two_seen_waves());
    for (Tick tick = 0; tick < 3000; tick += 30) {
        think_at(commander, tick, true, Sight::Stale);
    }
    EXPECT_TRUE(commander.sent_wave_names().empty());
}

TEST(ScriptWhen, ItFiresOncePerWaveAndTheNextWaitsOutTheCooldown) {
    // DECISIONS 1 and 2. The sighting never stops; the first wave goes at once, the second not
    // before `kSeenCooldownTicks` later, and nothing goes a third time.
    ScriptedCommander commander = bound(two_seen_waves());
    std::vector<Tick> sent_at(2, Tick{0});
    int sent = 0;
    for (Tick tick = 600; tick < 600 + 3000; tick += 30) {
        const std::vector<Order> out = think_at(commander, tick, true, Sight::Seen);
        for (std::uint32_t id : {kFirstTank, kSecondTank}) {
            if (orders_unit(out, id) && sent < 2 && sent_at.at(id - kFirstTank) == 0) {
                sent_at.at(id - kFirstTank) = tick;
                ++sent;
            }
        }
    }
    EXPECT_EQ(sent_at.at(0), Tick{600});
    EXPECT_EQ(sent_at.at(1), Tick{600} + kSeenCooldownTicks);
    EXPECT_EQ(commander.sent_wave_names().size(), 2U);
}

TEST(ScriptWhen, WithTheKnowledgeModelOffEveryHumanUnitIsKnownSoItGoesAtOnce) {
    ScriptedCommander commander = bound(two_seen_waves());
    const std::vector<Order> out = think_at(commander, 0, false, Sight::Unseen);
    EXPECT_TRUE(orders_unit(out, kFirstTank));
}

TEST(ScriptWhen, TheTraceSaysWhyItHasNotFiredAndWhatSentIt) {
    std::ostringstream trace;
    ScriptedCommander commander = bound(two_seen_waves());
    commander.set_trace(&trace);
    think_at(commander, 4110, true, Sight::Unseen);
    think_at(commander, 4140, true, Sight::Stale);
    think_at(commander, 4170, true, Sight::Seen);
    think_at(commander, 4200, true, Sight::Seen);
    const std::string text = trace.str();
    EXPECT_NE(
        text.find("[4110] wave \"first\"  when alien_seen  waiting (nothing sighted, tick 4110)"),
        std::string::npos)
        << text;
    EXPECT_NE(text.find("[4140] wave \"first\"  when alien_seen  waiting (nothing sighted, only "
                        "remembered, tick 4140)"),
              std::string::npos)
        << text;
    EXPECT_NE(
        text.find("[4170] wave \"first\"  when alien_seen  sent at tick 4170 to \"human\" with "
                  "1 unit(s), once"),
        std::string::npos)
        << text;
    EXPECT_NE(text.find("[4200] wave \"second\"  when alien_seen  waiting (sighted, cooldown ends "
                        "at tick 5070, tick 4200)"),
              std::string::npos)
        << text;
}

TEST(ScriptWhen, AWaveWithoutWhenIsSentOnItsClockWhateverIsSeen) {
    Script script;
    ScriptWave clock = seen_wave("clock");
    clock.when = WaveWhen::Tick;
    clock.at = Tick{300};
    script.waves.push_back(clock);
    ScriptedCommander commander = bound(script);
    // One wave: its unit is the LAST own unit the side opened with.
    EXPECT_FALSE(orders_unit(think_at(commander, 270, true, Sight::Seen), kSecondTank));
    EXPECT_TRUE(orders_unit(think_at(commander, 300, true, Sight::Unseen), kSecondTank));
}

namespace {
const std::string kBase = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 2\ndy = 2\n";
const std::string kWave = "\n[script]\n[script.points]\ngate = [9, 22]\n[[script.waves]]\n"
                          "name = \"w\"\nto = \"gate\"\nunits = [\"tank\"]\n";
} // namespace

TEST(ScriptWhen, TheFileSaysItAndRefusesAWaveThatSaysTwoCauses) {
    const auto ok = protekt::app::load_scenario_data(kBase + kWave + "when = \"alien_seen\"\n");
    ASSERT_TRUE(ok.ok) << ok.error;
    ASSERT_EQ(ok.data.script.waves.size(), 1U);
    EXPECT_EQ(ok.data.script.waves.at(0).when, WaveWhen::AlienSeen);
    for (const char* extra : {"at = 5\n", "after = \"w\"\n"}) {
        const auto bad
            = protekt::app::load_scenario_data(kBase + kWave + "when = \"alien_seen\"\n" + extra);
        EXPECT_FALSE(bad.ok) << extra;
        EXPECT_NE(bad.error.find("exactly one says when"), std::string::npos) << bad.error;
    }
    const auto word = protekt::app::load_scenario_data(kBase + kWave + "when = \"enemy_seen\"\n");
    EXPECT_FALSE(word.ok);
    EXPECT_NE(word.error.find("alien_seen"), std::string::npos) << word.error;
    const auto none = protekt::app::load_scenario_data(kBase + kWave);
    EXPECT_FALSE(none.ok);
}

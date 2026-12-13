// G81: THE SCRIPT CAN CHANGE MID-BATTLE. A reload applies between two ticks, a bad file is
// refused and the battle goes on, `after` resolves across versions, and the dump records which
// version was live at which tick -- so a replay of a battle whose plan changed is the same battle.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
namespace ai = protekt::ai;
using namespace protekt::app;

constexpr std::uint64_t kSeed = 42;

const std::string kBase = R"([[group]]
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

// Version 1: "early" goes at 300, "late" at 900 -- both to `north`.
const std::string kV1 = kBase + R"(
[script]

[script.points]
north = [60, 20]

[[script.waves]]
name  = "early"
at    = 300
to    = "north"
units = ["tank"]

[[script.waves]]
name  = "late"
at    = 900
to    = "north"
units = ["tank", "tank"]
)";

// Version 2, loaded at tick 720: `late` moves to 750 and to a point invented just now; a new wave
// comes `after` "early", which version 1 already sent.
const std::string kV2 = kBase + R"(
[script]

[script.points]
north = [60, 20]
ridge = [70, 30]

[[script.waves]]
name  = "late"
at    = 750
to    = "ridge"
units = ["tank"]

[[script.waves]]
name  = "echo"
after = "early"
delay = 400
to    = "ridge"
units = ["tank"]
)";

struct Battle {
    std::vector<std::pair<Tick, Order>> issued;
    std::uint64_t hash{};
    std::vector<ScriptVersion> versions;
    Sim sim;
};

ScenarioData parsed(const std::string& text) {
    const auto parse = load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    return parse.data;
}

/// The enemy commander driven as the game drives it (think at the top of every tick, orders
/// enqueued), with `reloads` offered at their ticks. A refused text is recorded as nothing.
Battle live(const std::vector<ScriptVersion>& reloads, Tick ticks) {
    const ScenarioData data = parsed(kV1);
    Battle run{{}, 0, {}, Sim::create(skirmish(kSeed, data))};
    ai::ScriptedCommander enemy;
    enemy.set_script(data.script, observe(run.sim, Side::Enemy));
    for (Tick t = 0; t < ticks; ++t) {
        const Observation view = observe(run.sim, Side::Enemy);
        for (const ScriptVersion& r : reloads) {
            if (r.tick == t
                && apply_script_version(r.text, enemy, view, kSeed, kMapTiles, kMapTiles).ok) {
                run.versions.push_back(r);
            }
        }
        std::vector<Order> orders;
        enemy.think(view, orders);
        for (const Order& order : orders) {
            run.issued.emplace_back(run.sim.tick(), order);
            run.sim.enqueue(order);
        }
        run.sim.step();
    }
    run.hash = run.sim.state_hash();
    return run;
}

std::vector<UnitId> wave_units(const Sim& sim, std::size_t from_end) {
    const std::vector<UnitView> own = observe(sim, Side::Enemy).own;
    std::vector<UnitId> ids;
    for (std::size_t i = own.size() - from_end; i < own.size(); ++i) {
        ids.push_back(own[i].id);
    }
    return ids;
}

Tick first_order_for(const Battle& run, const std::vector<UnitId>& ids) {
    Tick earliest = ~Tick{0};
    for (const auto& [tick, order] : run.issued) {
        if (std::find(ids.begin(), ids.end(), order.unit) != ids.end()) {
            earliest = std::min(earliest, tick);
        }
    }
    return earliest;
}

TEST(ScriptReload, AppliesAtTheNextTickBoundaryAndNotBefore) {
    const Battle reloaded = live({{720, kV2}}, 1500);
    const Battle plain = live({}, 1500);
    // wave units: early (1 tank), late (2 tanks) -- the last three enemy ids.
    const std::vector<UnitId> late = wave_units(reloaded.sim, 2);
    // Under version 1 both `late` tanks would go at 900. Reloaded at 720: the first goes at 750
    // (`late`, at = 750) and the second is the NEW wave `echo`, 400 after `early` (sent at 300):
    // 700 -- already due when the reload lands, so it goes at the reload's OWN think, 720: the
    // new script governs the think of the tick it is applied before, not the next.
    EXPECT_EQ(first_order_for(plain, {late[0]}), 900U);
    EXPECT_EQ(first_order_for(plain, {late[1]}), 900U);
    EXPECT_EQ(first_order_for(reloaded, {late[0]}), 750U);
    EXPECT_EQ(first_order_for(reloaded, {late[1]}), 720U);
    // NOT BEFORE the reload: every order of ticks 0..719 is the order the plain run gave.
    std::vector<std::pair<Tick, Order>> a;
    std::vector<std::pair<Tick, Order>> b;
    for (const auto& i : reloaded.issued) {
        if (i.first < 720) {
            a.push_back(i);
        }
    }
    for (const auto& i : plain.issued) {
        if (i.first < 720) {
            b.push_back(i);
        }
    }
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        EXPECT_EQ(a[i].first, b[i].first);
        EXPECT_EQ(a[i].second.unit.value, b[i].second.unit.value);
        EXPECT_EQ(a[i].second.kind(), b[i].second.kind());
    }
    // And the new point is where they go.
    bool to_ridge = false;
    for (const auto& [tick, order] : reloaded.issued) {
        if (const auto* g = std::get_if<orders::GuardAt>(&order.payload);
            g != nullptr && (tick == 750 || tick == 720)) {
            to_ridge = to_ridge || (g->x == Fixed::from_int(70) && g->y == Fixed::from_int(30));
        }
    }
    EXPECT_TRUE(to_ridge);
}

TEST(ScriptReload, ARefusedFileLeavesTheBattleExactlyAsItWas) {
    const std::string typo = kV1 + "\n[script.nonsense]\n";
    const Battle refused = live({{720, typo}}, 1200);
    const Battle plain = live({}, 1200);
    EXPECT_TRUE(refused.versions.empty());
    EXPECT_EQ(refused.hash, plain.hash);
    EXPECT_EQ(refused.issued.size(), plain.issued.size());
}

TEST(ScriptReload, AfterNamesAWaveAnEarlierVersionSentOrFailsLoudly) {
    // `echo` comes after "early", sent at 300 under version 1: 300 + 400 = 700. (No units, so the
    // proof is in the commander's own refusal/acceptance and not in an order.)
    const ScenarioData data = parsed(kV1);
    Sim sim = Sim::create(skirmish(kSeed, data));
    ai::ScriptedCommander enemy;
    enemy.set_script(data.script, observe(sim, Side::Enemy));
    for (Tick t = 0; t < 600; ++t) {
        std::vector<Order> orders;
        enemy.think(observe(sim, Side::Enemy), orders);
        for (const Order& o : orders) {
            sim.enqueue(o);
        }
        sim.step();
    }
    ASSERT_EQ(enemy.sent_wave_names(), (std::vector<std::string>{"early"}));
    const ScriptApply ok
        = apply_script_version(kV2, enemy, observe(sim, Side::Enemy), kSeed, kMapTiles, kMapTiles);
    EXPECT_TRUE(ok.ok) << ok.error;
    // "late" was NOT sent: a script that comes after it, and does not carry it, is refused, and
    // the parser says so in its own words.
    const std::string bad = kBase + R"(
[script]

[script.points]
north = [60, 20]

[[script.waves]]
name  = "after the unsent"
after = "late"
delay = 10
to    = "north"
units = ["tank"]
)";
    ai::ScriptedCommander fresh;
    fresh.set_script(data.script, observe(sim, Side::Enemy));
    const ScriptApply refused
        = apply_script_version(bad, fresh, observe(sim, Side::Enemy), kSeed, kMapTiles, kMapTiles);
    EXPECT_FALSE(refused.ok);
    EXPECT_NE(refused.error.find("\"late\""), std::string::npos) << refused.error;
}

TEST(ScriptReload, ASentWaveKeepsItsOrdersAcrossAReload) {
    const Battle reloaded = live({{720, kV2}}, 1200);
    const Battle plain = live({}, 1200);
    const std::vector<UnitId> early = wave_units(reloaded.sim, 3);
    EXPECT_EQ(first_order_for(reloaded, {early.front()}), first_order_for(plain, {early.front()}));
}

TEST(ScriptReload, TheDumpRecordsTheVersionAndAReplayIsTheSameBattle) {
    const Battle run = live({{720, kV2}}, 1200);
    ASSERT_EQ(run.versions.size(), 1U);
    DumpContext context;
    context.scenario = DumpSource{"/x/waves.toml", kV1};
    context.script_versions = &run.versions;
    const std::string text = write_dump(run.sim, context);
    std::string error;
    const std::optional<Dump> maybe = parse_dump(text, &error);
    if (!maybe.has_value()) {
        FAIL() << error;
    }
    const Dump& dump = maybe.value();
    ASSERT_EQ(dump.script_versions.size(), 1U);
    EXPECT_EQ(dump.script_versions[0].tick, 720U);
    EXPECT_EQ(dump.script_versions[0].text, kV2);
    // The command log alone replays the battle...
    const DumpReplay logged = replay_dump(dump);
    ASSERT_TRUE(logged.ok) << logged.error;
    EXPECT_EQ(logged.hash, dump.hash);
    // ...and so does a commander re-run from the recorded versions, asked no model, reading no
    // file, with none of the enemy's orders from the log.
    const DumpReplay rederived = rederive_dump(dump);
    ASSERT_TRUE(rederived.ok) << rederived.error;
    EXPECT_EQ(rederived.hash, dump.hash);
    // Drop the version record and the same re-run is a DIFFERENT battle: the record is the input.
    Dump without = dump;
    without.script_versions.clear();
    const DumpReplay drifted = rederive_dump(without);
    ASSERT_TRUE(drifted.ok) << drifted.error;
    EXPECT_NE(drifted.hash, dump.hash);
}

TEST(ScriptReload, ADumpOfABattleThatNeverReloadedIsTheDumpItAlwaysWas) {
    const Battle run = live({}, 100);
    DumpContext context;
    const std::string text = write_dump(run.sim, context);
    EXPECT_EQ(text.find("script-versions"), std::string::npos);
    const std::optional<Dump> maybe = parse_dump(text);
    if (!maybe.has_value()) {
        FAIL() << "the dump did not parse";
    }
    const Dump& dump = maybe.value();
    EXPECT_TRUE(dump.script_versions.empty());
}

TEST(ScriptReload, AHostileVersionsBlockIsRefusedNotRead) {
    const Battle run = live({{720, kV2}}, 800);
    DumpContext context;
    context.scenario = DumpSource{"/x/waves.toml", kV1};
    context.script_versions = &run.versions;
    std::string text = write_dump(run.sim, context);
    const std::size_t at = text.find("version 720 ");
    ASSERT_NE(at, std::string::npos);
    text.replace(at, std::string("version 720 ").size(), "version 720 99999999");
    std::string error;
    EXPECT_FALSE(parse_dump(text, &error).has_value());
    EXPECT_NE(error.find("script-versions"), std::string::npos) << error;
}

TEST(ScriptWatchTest, PollsOnItsPeriodAppliesOnceAndRefusesOnceByName) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "protekt-g81-watch";
    fs::create_directories(dir);
    const fs::path file = dir / "waves.toml";
    const auto write = [&](const std::string& text, int bump) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(bump));
    };
    write(kV1, 0);
    const ScenarioData data = parsed(kV1);
    Sim sim = Sim::create(skirmish(kSeed, data));
    ai::ScriptedCommander enemy;
    enemy.set_script(data.script, observe(sim, Side::Enemy));
    for (Tick t = 0; t < 330; ++t) { // `early` is sent at 300: V2 may come after it
        std::vector<Order> orders;
        enemy.think(observe(sim, Side::Enemy), orders);
        for (const Order& o : orders) {
            sim.enqueue(o);
        }
        sim.step();
    }
    ScriptWatch watch(file.string(), kV1);
    std::ostringstream out;
    std::ostringstream err;
    const auto poll_at = [&](Tick tick) {
        Observation view = observe(sim, Side::Enemy);
        view.tick = tick;
        return watch.poll(view, enemy, kSeed, kMapTiles, kMapTiles, out, err);
    };
    EXPECT_FALSE(poll_at(330)); // nothing changed
    write(kV2, 5);
    EXPECT_FALSE(poll_at(340));             // not due: the next look is at tick 360
    EXPECT_TRUE(poll_at(360)) << err.str(); // due: live from tick 360, not 340
    ASSERT_EQ(watch.versions().size(), 1U);
    EXPECT_EQ(watch.versions()[0].tick, 360U);
    write(kV1 + "\n[script.nonsense]\n", 10);
    EXPECT_FALSE(poll_at(390));
    EXPECT_FALSE(poll_at(420)); // the same refused file is not said twice
    const std::string said = err.str();
    EXPECT_NE(said.find("waves.toml"), std::string::npos) << said;
    EXPECT_NE(said.find("stays live"), std::string::npos) << said;
    EXPECT_EQ(said.find("refused"), said.rfind("refused")) << said;
    EXPECT_EQ(watch.versions().size(), 1U);
    fs::remove_all(dir);
}

} // namespace

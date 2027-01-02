// G169: `[script.maintain]` -- THE BASE KEEPS ITS MINIMUMS AND STOPS. The economy's `build` list
// loops for ever; a minimum is a count. An idle producer is given the first line that is short,
// what stands (in whichever form) and what is already queued both counted; a line that waits for
// scrap is waited for; and the `build` list, when there is one, runs only while nothing is short.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;
using protekt::app::load_plan_data;
using protekt::app::load_scenario_data;
using protekt::app::scenario_template;
using Kinds = std::vector<UnitKind>;

// ---------------------------------------------------------------- the commander, on a hand view

/// A side's base as the commander sees it, with producers that do as the sim's do: an order goes
/// into the queue, and starts if the bank holds its price.
struct Base {
    ScriptedCommander commander{};
    std::ostringstream trace{};
    Observation seen{};
    std::uint32_t next_id{100};

    explicit Base(int factories = 1) {
        for (int i = 0; i < factories; ++i) {
            (void)add(UnitKind::Factory);
        }
        seen.ore = 200;
        seen.capacity = 200;
        commander.set_trace(&trace);
    }
    std::uint32_t add(UnitKind kind) {
        UnitView v;
        v.id = UnitId{next_id};
        v.kind = kind;
        v.side = Side::Enemy;
        v.x = 100 + static_cast<int>(next_id % 50);
        v.y = 100;
        v.hp = 100;
        seen.own.push_back(v);
        return next_id++;
    }
    void lose(UnitKind kind) {
        const auto it = std::find_if(seen.own.begin(), seen.own.end(),
                                     [&](const UnitView& u) { return u.kind == kind; });
        ASSERT_NE(it, seen.own.end());
        seen.own.erase(it);
    }
    /// One think; the kinds it ordered, in order. Each order goes into its producer's queue.
    Kinds think() {
        seen.tick += 30;
        std::vector<Order> out;
        commander.think(seen, out);
        Kinds kinds;
        for (const Order& order : out) {
            const auto* build = std::get_if<orders::Build>(&order.payload);
            if (build == nullptr) {
                continue;
            }
            kinds.push_back(build->kind);
            for (UnitView& u : seen.own) {
                if (u.id == order.unit) {
                    u.queue.at(u.queued) = build->kind;
                    ++u.queued;
                }
            }
        }
        pay();
        return kinds;
    }
    /// The sim's own rule: one bank, producers in id order, the front entry pays when it starts.
    void pay() {
        for (UnitView& u : seen.own) {
            const auto cost = spec_of(u.queue.at(0)).cost();
            if (u.queued != 0 && !u.queue_started && seen.ore >= cost) {
                seen.ore = static_cast<std::uint16_t>(seen.ore - cost);
                u.queue_started = true;
            }
        }
    }
    /// Every entry under way is finished: its unit stands beside its producer.
    void deliver() {
        Kinds made;
        for (UnitView& u : seen.own) {
            if (u.queued != 0 && u.queue_started) {
                made.push_back(u.queue.at(0));
                u.queued = 0;
                u.queue_started = false;
            }
        }
        for (const UnitKind kind : made) {
            (void)add(kind);
        }
    }
    /// `thinks` thinks, everything delivered between them, the bank kept full: all it ordered.
    Kinds run(int thinks) {
        Kinds all;
        for (int i = 0; i < thinks; ++i) {
            seen.ore = seen.capacity;
            const Kinds now = think();
            all.insert(all.end(), now.begin(), now.end());
            deliver();
        }
        return all;
    }
    [[nodiscard]] int said(const std::string& what) const {
        const std::string text = trace.str();
        int n = 0;
        for (std::size_t at = text.find(what); at != std::string::npos;
             at = text.find(what, at + 1)) {
            ++n;
        }
        return n;
    }
};

Script plan_of(std::vector<ScriptMinimum> maintain, Kinds build = {}) {
    Script script;
    script.maintain = std::move(maintain);
    script.maintain_written = true;
    script.economy_written = !build.empty();
    script.economy.build = std::move(build);
    return script;
}

TEST(Maintain, BuildsInTheOrderOfTheLinesAndStops) {
    Base base;
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 2}, {UnitKind::Tank, 1}}), base.seen);
    EXPECT_EQ(base.run(20), (Kinds{UnitKind::Scavenger, UnitKind::Scavenger, UnitKind::Tank}));
    // The other way round, the other way round: the order is the priority, not the price.
    Base other;
    other.commander.set_script(plan_of({{UnitKind::Tank, 1}, {UnitKind::Scavenger, 2}}),
                               other.seen);
    EXPECT_EQ(other.run(20), (Kinds{UnitKind::Tank, UnitKind::Scavenger, UnitKind::Scavenger}));
}

TEST(Maintain, ALossIsReplacedOnceAndTheFirstLineShortComesFirst) {
    Base base;
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 2}, {UnitKind::Tank, 2}}), base.seen);
    (void)base.run(20);
    base.lose(UnitKind::Scavenger);
    EXPECT_EQ(base.run(20), Kinds{UnitKind::Scavenger});
    base.lose(UnitKind::Tank);
    base.lose(UnitKind::Scavenger);
    EXPECT_EQ(base.run(20), (Kinds{UnitKind::Scavenger, UnitKind::Tank}));
}

TEST(Maintain, ADeployedScavengerAndAMountedTurretCount) {
    Base base;
    (void)base.add(UnitKind::DeployedScavenger);
    (void)base.add(UnitKind::Scavenger);
    (void)base.add(UnitKind::DeployedTurret);
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 2}, {UnitKind::Turret, 2}}),
                              base.seen);
    EXPECT_EQ(base.run(10), Kinds{UnitKind::Turret});
}

TEST(Maintain, AQueuedOneCounts) {
    // The first factory already has a scavenger in its queue: the second has none to make.
    Base base(2);
    base.seen.own.at(0).queued = 1;
    base.seen.own.at(0).queue.at(0) = UnitKind::Scavenger;
    base.seen.own.at(0).queue_started = true;
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}}), base.seen);
    EXPECT_EQ(base.think(), Kinds{});
    // And the KIND is what counts: a tank in that queue is no scavenger.
    Base tank(2);
    tank.seen.own.at(0).queued = 1;
    tank.seen.own.at(0).queue.at(0) = UnitKind::Tank;
    tank.seen.own.at(0).queue_started = true;
    tank.commander.set_script(plan_of({{UnitKind::Scavenger, 1}}), tank.seen);
    EXPECT_EQ(tank.think(), Kinds{UnitKind::Scavenger});
}

TEST(Maintain, TwoIdleProducersAndOneGapMakeOne) {
    Base base(2);
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}}), base.seen);
    EXPECT_EQ(base.think(), Kinds{UnitKind::Scavenger});
    // Two gaps are filled by the two of them, in one think.
    Base wide(2);
    wide.commander.set_script(plan_of({{UnitKind::Scavenger, 1}, {UnitKind::Tank, 1}}), wide.seen);
    EXPECT_EQ(wide.think(), (Kinds{UnitKind::Scavenger, UnitKind::Tank}));
}

TEST(Maintain, ALineThatWaitsForScrapIsWaitedFor) {
    // A tank is 55 and the bank holds 30: a scavenger (20) could be had now, and is not.
    Base base(2);
    base.commander.set_script(plan_of({{UnitKind::Tank, 1}, {UnitKind::Scavenger, 1}}), base.seen);
    base.seen.ore = 30;
    EXPECT_EQ(base.think(), Kinds{UnitKind::Tank});
    EXPECT_EQ(base.think(), Kinds{}) << "the second factory would have spent the tank's scrap";
    EXPECT_EQ(base.seen.ore, 30);
    EXPECT_EQ(base.said("maintain: tank 0 of 1, waiting for scrap (55)"), 1) << base.trace.str();
    base.seen.ore = 60;
    base.pay();
    EXPECT_EQ(base.think(), Kinds{UnitKind::Scavenger}) << "the tank is paid for";
}

TEST(Maintain, AWaitingLineHoldsTheBuildListToo) {
    // The tank is queued, so no line is short by the count; the list must not spend its scrap.
    Base base(2);
    base.commander.set_script(plan_of({{UnitKind::Tank, 1}}, {UnitKind::Scout}), base.seen);
    base.seen.ore = 45;
    EXPECT_EQ(base.think(), Kinds{UnitKind::Tank});
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(base.think(), Kinds{});
    }
}

TEST(Maintain, ADearerLineBelowDoesNotHoldUpAnUrgentOne) {
    Base base(2);
    (void)base.add(UnitKind::Scavenger);
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}, {UnitKind::Tank, 1}}), base.seen);
    base.seen.ore = 30;
    EXPECT_EQ(base.think(), Kinds{UnitKind::Tank});
    base.lose(UnitKind::Scavenger);
    EXPECT_EQ(base.think(), Kinds{UnitKind::Scavenger});
}

TEST(Maintain, AKindTheStoreCanNeverHoldIsPassedOverAndSaidOnce) {
    Base base;
    base.seen.capacity = 40;
    base.commander.set_script(plan_of({{UnitKind::Tank, 1}, {UnitKind::Scavenger, 1}}), base.seen);
    EXPECT_EQ(base.run(10), Kinds{UnitKind::Scavenger});
    EXPECT_EQ(base.said("maintain: tank passed over: it costs 55 and the store holds 40"), 1)
        << base.trace.str();
    EXPECT_EQ(base.said("maintain: all kept but what the store cannot hold"), 1);
    // The store grows: the line is short like any other.
    base.seen.capacity = 60;
    EXPECT_EQ(base.run(10), Kinds{UnitKind::Tank});
    EXPECT_EQ(base.said("passed over"), 1);
}

TEST(Maintain, TheBuildListRunsOnlyWhenAllIsKept) {
    Base base;
    base.commander.set_script(
        plan_of({{UnitKind::Scavenger, 2}}, {UnitKind::Tank, UnitKind::Scout}), base.seen);
    EXPECT_EQ(base.run(5), (Kinds{UnitKind::Scavenger, UnitKind::Scavenger, UnitKind::Tank,
                                  UnitKind::Scout, UnitKind::Tank}));
    base.lose(UnitKind::Scavenger); // the minimum first, then the list from where it had got to
    EXPECT_EQ(base.run(3), (Kinds{UnitKind::Scavenger, UnitKind::Scout, UnitKind::Tank}));
}

TEST(Maintain, ASiteIsNoProducerAndTheRecyclerBuildsMeanwhile) {
    Base base;
    base.seen.own.at(0).building = true; // the sim refuses it a queue
    const std::uint32_t recycler = base.add(UnitKind::DeployedRecycler);
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}}), base.seen);
    base.seen.tick += 30;
    std::vector<Order> out;
    base.commander.think(base.seen, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out.front().unit.value, recycler);
}

TEST(Maintain, NothingIsOrderedAtTheUnitCap) {
    Base base;
    for (int i = 0; i < kMaxSideUnits; ++i) {
        (void)base.add(UnitKind::Tank);
    }
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}}), base.seen);
    EXPECT_EQ(base.think(), Kinds{});
    EXPECT_EQ(base.think(), Kinds{});
    EXPECT_EQ(base.said("maintain: scavenger 0 of 1, side at its unit cap (100)"), 1)
        << base.trace.str();
}

TEST(Maintain, TheTraceSpeaksOnChangeOnly) {
    Base base;
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 2}}), base.seen);
    for (int i = 0; i < 4; ++i) {
        (void)base.think();
    }
    EXPECT_EQ(base.said("maintain: scavenger 0 of 2, building"), 1) << base.trace.str();
    base.deliver();
    (void)base.think();
    EXPECT_EQ(base.said("maintain: scavenger 1 of 2, building"), 1) << base.trace.str();
    EXPECT_EQ(base.said("all kept"), 0) << "one is queued, not kept";
    base.deliver();
    (void)base.run(5);
    EXPECT_EQ(base.said("maintain: all kept\n"), 1) << base.trace.str();
    EXPECT_EQ(base.said("maintain:"), 3) << base.trace.str();
}

TEST(Maintain, ASideWithNoProducerOrdersNothingAndSaysSo) {
    Base base(0);
    (void)base.add(UnitKind::Recycler); // on wheels: it builds nothing
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}}), base.seen);
    EXPECT_EQ(base.run(5), Kinds{});
    EXPECT_EQ(base.said("maintain: scavenger 0 of 1, waiting: no producer stands"), 1)
        << base.trace.str();
}

// ---------------------------------------------------------------- reload

TEST(MaintainReload, NoTableKeepsTheLiveOneATableReplacesItWholeAnEmptyOneStopsIt) {
    const auto running = [] {
        Base base;
        base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}, {UnitKind::Tank, 1}}),
                                  base.seen);
        (void)base.run(5);
        base.lose(UnitKind::Scavenger);
        base.lose(UnitKind::Tank);
        return base.seen;
    };
    const auto reloaded = [&](const Script& next, const std::string& says) {
        Base base;
        base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}, {UnitKind::Tank, 1}}),
                                  base.seen);
        base.seen = running();
        EXPECT_EQ(base.commander.reload(next, base.seen), "");
        EXPECT_EQ(base.said(says), 1) << base.trace.str();
        return base.run(8);
    };
    EXPECT_EQ(reloaded(Script{}, "maintain: kept (no table)"),
              (Kinds{UnitKind::Scavenger, UnitKind::Tank}));
    EXPECT_EQ(reloaded(plan_of({{UnitKind::Scout, 2}}), "maintain: scout 2\n"),
              (Kinds{UnitKind::Scout, UnitKind::Scout}));
    EXPECT_EQ(reloaded(plan_of({}), "maintain: stopped (empty table)"), Kinds{});
}

TEST(MaintainReload, TheTwoTablesAreKeptAndReplacedApart) {
    Base base;
    base.commander.set_script(plan_of({{UnitKind::Scavenger, 1}}, {UnitKind::Tank}), base.seen);
    Script stop_building; // an economy table and no maintain table
    stop_building.economy_written = true;
    ASSERT_EQ(base.commander.reload(stop_building, base.seen), "");
    EXPECT_EQ(base.run(5), Kinds{UnitKind::Scavenger});
}

// ---------------------------------------------------------------- no table, no change

TEST(Maintain, WithoutTheTableNothingIsSaidAndTheListRunsAsItDid) {
    Base base(2);
    Script script;
    script.economy.build = {UnitKind::Tank, UnitKind::Scavenger};
    script.economy_written = true;
    base.commander.set_script(script, base.seen);
    base.seen.ore = 0; // the list never waited for the first factory's scrap, and still does not
    EXPECT_EQ(base.think(), (Kinds{UnitKind::Tank, UnitKind::Scavenger}));
    ASSERT_EQ(base.commander.reload(Script{}, base.seen), "");
    (void)base.think();
    EXPECT_EQ(base.said("maintain"), 0) << base.trace.str();
}

// ---------------------------------------------------------------- the file

constexpr const char* kBase = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 8\ndy = 2\n";

std::string refusal(const std::string& tail) {
    const auto parse = load_scenario_data(std::string(kBase) + "[script]\n" + tail);
    EXPECT_FALSE(parse.ok) << tail;
    return parse.error;
}

bool holds(const std::string& text, const std::string& what) {
    return text.find(what) != std::string::npos;
}

TEST(MaintainFile, TheTableIsReadInOrderForEachSectionTheEconomyIsAllowedIn) {
    const auto lines_of = [](const std::string& text, auto script) {
        const auto parse = load_scenario_data(std::string(kBase) + text);
        EXPECT_TRUE(parse.ok) << parse.error;
        const Script& read = script(parse.data);
        EXPECT_TRUE(read.maintain_written);
        std::vector<std::pair<UnitKind, int>> lines;
        lines.reserve(read.maintain.size());
        for (const ScriptMinimum& line : read.maintain) {
            lines.emplace_back(line.kind, line.count);
        }
        return lines;
    };
    const std::string lines = "scavenger = 3 # first\nturret    = 4\ntank = 6\n";
    const std::vector<std::pair<UnitKind, int>> want{
        {UnitKind::Scavenger, 3}, {UnitKind::Turret, 4}, {UnitKind::Tank, 6}};
    EXPECT_EQ(
        lines_of("[script.maintain]\n" + lines, [](const ScenarioData& d) { return d.script; }),
        want);
    EXPECT_EQ(lines_of("[script.alien.maintain]\n" + lines,
                       [](const ScenarioData& d) { return d.script_alien; }),
              want);
    EXPECT_EQ(lines_of("[script.human.maintain]\n" + lines,
                       [](const ScenarioData& d) { return d.script_human; }),
              want);
}

TEST(MaintainFile, RefusedByName) {
    const std::string table = "[script.maintain]\n";
    const std::string building = refusal(table + "factory = 1\n");
    EXPECT_TRUE(holds(building, "'factory' cannot be built")) << building;
    EXPECT_TRUE(holds(building, "line 8")) << building;
    const std::string unknown = refusal(table + "priority = 1\n");
    EXPECT_TRUE(holds(unknown, "unknown kind 'priority' in [script.maintain]")) << unknown;
    const std::string twice = refusal(table + "tank = 1\ntank = 2\n");
    EXPECT_TRUE(holds(twice, "'tank' is given twice in [script.maintain]")) << twice;
    for (const char* bad : {"0", "-1", "\"2\"", "two", "1.5", ""}) {
        const std::string count = refusal(table + "tank = " + bad + "\n");
        EXPECT_TRUE(holds(count, "'tank' wants a whole number, 1 or more")) << count;
    }
    const std::string many = refusal(table + "tank = 60\nscavenger = 41\n");
    EXPECT_TRUE(holds(many, "'scavenger' brings the minimums to 101 units")) << many;
    EXPECT_TRUE(holds(many, "100")) << many;
    const std::string again = refusal(table + table);
    EXPECT_TRUE(holds(again, "'[script.maintain]' is given twice")) << again;
    EXPECT_TRUE(load_scenario_data(std::string(kBase) + "[script]\n" + table
                                   + "tank = 60\nscavenger = 40\n")
                    .ok)
        << "a hundred is the most, and allowed";
}

TEST(MaintainFile, ABuiltWaveMayTakeWhatAMinimumMakes) {
    const std::string wave = "[[script.waves]]\nname = \"raid\"\nat = 60\nto = \"human\"\n"
                             "from = \"built\"\nunits = [\"tank\"]\n";
    const auto parse = load_scenario_data(std::string(kBase) + "[script]\n[script.maintain]\n"
                                          + "tank = 2\n" + wave);
    EXPECT_TRUE(parse.ok) << parse.error;
    const std::string never = refusal("[script.maintain]\nscout = 2\n" + wave);
    EXPECT_TRUE(holds(never, "raid")) << never;
}

TEST(MaintainFile, APlanMayBeNothingButATable) {
    const auto plan = load_plan_data("[script.maintain]\nscavenger = 2\n");
    EXPECT_TRUE(plan.ok) << plan.error;
    Base base;
    base.commander.set_script(plan_of({{UnitKind::Tank, 1}}), base.seen);
    const auto applied = protekt::app::apply_script_version(
        "[script.alien.maintain]\nscavenger = 1\n", base.commander, base.seen, 42, kMapTiles,
        kMapTiles, "");
    EXPECT_TRUE(applied.ok) << applied.error;
    EXPECT_EQ(base.run(5), Kinds{UnitKind::Scavenger});
}

TEST(MaintainFile, TheTemplateTeachesIt) {
    const std::string text = scenario_template();
    EXPECT_TRUE(holds(text, "\n[script.alien.maintain]\n"));
    const auto parse = load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_FALSE(parse.data.script_alien.maintain.empty());
}

// ---------------------------------------------------------------- HIS ACCEPTANCE, in the sim

int scavengers(const Sim& sim) {
    return static_cast<int>(
        std::count_if(sim.units().begin(), sim.units().end(), [](const Unit& u) {
            return u.alive && u.side == Side::Enemy && asset_kind(u.kind) == UnitKind::Scavenger;
        }));
}

TEST(Maintain, ASideSeesTheKindsInItsOwnQueuesAndNobodyElses) {
    Scenario scenario{42, {}};
    scenario.spawns.push_back({UnitKind::Factory, Side::Enemy, 150, 150});
    scenario.store_capacity = 400;
    scenario.start_ore_enemy = 60;
    Sim sim = Sim::create(scenario);
    const UnitId factory = sim.units().front().id;
    sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 7}});
    sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 7}});
    sim.step();
    sim.step();
    const UnitView own = observe(sim, Side::Enemy).own.front();
    ASSERT_EQ(own.queued, 2);
    EXPECT_EQ(own.queue.at(0), UnitKind::Scavenger);
    EXPECT_EQ(own.queue.at(1), UnitKind::Scavenger);
    EXPECT_TRUE(own.queue_started);
    const UnitView his = observe(sim, Side::Player).enemy.front();
    EXPECT_EQ(his.queue, UnitView{}.queue);
    EXPECT_FALSE(his.queue_started);
}

TEST(Maintain, TheEnemyStopsAtTwoAndBuildsOneMoreWhenOneIsShot) {
    protekt::world::MapGround ground = protekt::testing::level_ground();
    const protekt::world::ScopedGround guard(ground);
    Scenario scenario{42, {}};
    scenario.spawns.push_back({UnitKind::Factory, Side::Enemy, 150, 150});
    scenario.spawns.push_back({UnitKind::Tank, Side::Player, 60, 60});
    scenario.store_capacity = 400;
    scenario.start_ore_enemy = 400;
    Sim sim = Sim::create(scenario);
    const auto parse
        = load_scenario_data(std::string(kBase) + "[script]\n[script.maintain]\nscavenger = 2\n");
    ASSERT_TRUE(parse.ok) << parse.error;
    ScriptedCommander enemy;
    enemy.set_script(parse.data.script, observe(sim, Side::Enemy));
    int most = 0;
    int made = 0;
    const auto step = [&](std::optional<Order> his) {
        std::vector<Order> out;
        enemy.think(observe(sim, Side::Enemy), out);
        for (const Order& order : out) {
            made += std::holds_alternative<orders::Build>(order.payload) ? 1 : 0;
            sim.enqueue(order);
        }
        if (his.has_value()) {
            sim.enqueue(*his);
        }
        sim.step();
        most = std::max(most, scavengers(sim));
    };
    for (int t = 0; t < 3000; ++t) {
        step(std::nullopt);
    }
    EXPECT_EQ(scavengers(sim), 2);
    EXPECT_EQ(made, 2) << "it stopped";
    // His tank drives over, shoots one of them, and goes home.
    const UnitId tank = sim.units().at(1).id;
    for (int t = 0; t < 6000 && scavengers(sim) == 2; ++t) {
        std::optional<Order> order;
        if (t % 30 == 0) {
            const auto prey
                = std::find_if(sim.units().begin(), sim.units().end(), [](const Unit& u) {
                      return u.alive && asset_kind(u.kind) == UnitKind::Scavenger;
                  });
            ASSERT_NE(prey, sim.units().end());
            order = Order{tank, orders::Attack{prey->id}};
        }
        step(order);
    }
    ASSERT_EQ(scavengers(sim), 1) << "one was shot";
    step(Order{tank, orders::MoveTo{Fixed::from_int(60), Fixed::from_int(60)}});
    for (int t = 0; t < 3000; ++t) {
        step(std::nullopt);
    }
    EXPECT_EQ(scavengers(sim), 2);
    EXPECT_EQ(made, 3) << "one more, and it stopped again";
    EXPECT_EQ(most, 2) << "never a third";
}

} // namespace

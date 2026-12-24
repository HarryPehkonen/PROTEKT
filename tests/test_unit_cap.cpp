// G132: ONE UNIT CAP, BOTH SIDES. A side may HAVE `kMaxSideUnits` (100) units -- what it opens with
// (the scenario parser refuses more) and what it makes (a producer at the cap idles, says so once,
// and a placement is refused). G147: the count is of what he can COMMAND (`is_commandable`): a
// deployed turret is one, a deployed scavenger and every structure are not. A wreck or a pile of
// litter is no unit at all, and a unit in the middle of deploying is still the kind it was.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

constexpr std::uint64_t kSeed = 42;
constexpr int kBlockW = 40;
constexpr int kBlockH = 24;
constexpr const char* kSaid = "side at its unit cap (100); not building";

struct Block {
    int x{};
    int y{};
};

Block open_block() {
    for (int by = 20; by < 200; by += 2) {
        for (int bx = 20; bx < 200; bx += 2) {
            bool clear = true;
            for (int dy = 0; dy < kBlockH && clear; ++dy) {
                for (int dx = 0; dx < kBlockW && clear; ++dx) {
                    clear = tile_passable(kSeed, bx + dx, by + dy);
                }
            }
            if (clear) {
                return Block{bx, by};
            }
        }
    }
    return Block{-1, -1};
}

/// A side with a Factory, a Recycler, a Scavenger beside the Recycler and `others` more
/// Scavengers on a grid: `2 + others` units that count (the Factory does not), a bank of 400 and
/// room to build.
Sim yard(Side side, int others, std::vector<Scrap> litter = {}) {
    const Block block = open_block();
    EXPECT_GE(block.x, 0);
    Scenario scenario{kSeed, {}};
    scenario.spawns.push_back({UnitKind::Factory, side, block.x + 4, block.y + 4});
    scenario.spawns.push_back({UnitKind::Recycler, side, block.x + 4, block.y + 16});
    scenario.spawns.push_back({UnitKind::Scavenger, side, block.x + 4, block.y + 19});
    for (int i = 0; i < others; ++i) {
        scenario.spawns.push_back({UnitKind::Scavenger, side, block.x + 14 + ((i % 12) * 2),
                                   block.y + 1 + ((i / 12) * 2)});
    }
    scenario.scrap = std::move(litter);
    scenario.store_capacity = 400;
    scenario.start_ore = 400;
    scenario.start_ore_enemy = 400;
    return Sim::create(scenario);
}

UnitId first_of(const Sim& sim, Side side, UnitKind kind) {
    for (const Unit& unit : sim.units()) {
        if (unit.alive && unit.side == side && unit.kind == kind) {
            return unit.id;
        }
    }
    return UnitId{};
}

int count(const Sim& sim, Side side) { return side_unit_count(sim.units(), side); }

void run(Sim& sim, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        sim.step();
    }
}

// ---------------------------------------------------------------- the one number and its predicate

TEST(UnitCap, TheCapIsOneHundredAndItIsOnePredicate) {
    EXPECT_EQ(kMaxSideUnits, 100);
    EXPECT_FALSE(at_unit_cap(99));
    EXPECT_TRUE(at_unit_cap(100));
    EXPECT_TRUE(at_unit_cap(101));
}

TEST(UnitCap, APowerLungAndTheDeadAreNotUnits) {
    Unit lung;
    lung.kind = UnitKind::PowerLung;
    lung.alive = true;
    EXPECT_FALSE(counts_toward_cap(lung));
    Unit dead;
    dead.kind = UnitKind::Tank;
    dead.alive = false;
    EXPECT_FALSE(counts_toward_cap(dead));
    Unit tank;
    tank.kind = UnitKind::Tank;
    tank.alive = true;
    EXPECT_TRUE(counts_toward_cap(tank));
}

// ---------------------------------------------------------------- G147: what counts

bool counts(UnitKind kind) {
    Unit unit;
    unit.kind = kind;
    unit.alive = true;
    return counts_toward_cap(unit);
}

TEST(UnitCapCount, ADeployedTurretCounts) { EXPECT_TRUE(counts(UnitKind::DeployedTurret)); }
TEST(UnitCapCount, ATurretOnWheelsCounts) { EXPECT_TRUE(counts(UnitKind::Turret)); }
TEST(UnitCapCount, AScavengerOnWheelsCounts) { EXPECT_TRUE(counts(UnitKind::Scavenger)); }
TEST(UnitCapCount, ADeployedScavengerDoesNot) { EXPECT_FALSE(counts(UnitKind::DeployedScavenger)); }
TEST(UnitCapCount, AGunTowerDoesNot) { EXPECT_FALSE(counts(UnitKind::GunTower)); }
TEST(UnitCapCount, AGunSpireDoesNot) { EXPECT_FALSE(counts(UnitKind::GunSpire)); }
TEST(UnitCapCount, APowerPlantDoesNot) { EXPECT_FALSE(counts(UnitKind::Power)); }
TEST(UnitCapCount, AFactoryDoesNot) { EXPECT_FALSE(counts(UnitKind::Factory)); }
TEST(UnitCapCount, ADeployedRecyclerDoesNot) { EXPECT_FALSE(counts(UnitKind::DeployedRecycler)); }
/// Until it deploys it is a vehicle on a function key that takes a move order.
TEST(UnitCapCount, ARecyclerOnWheelsCounts) { EXPECT_TRUE(counts(UnitKind::Recycler)); }

TEST(UnitCapCount, EveryKindFallsOnTheSideItsOwnCommandMenuPutsIt) {
    // The menus are a second, independent account of what he can command: a kind with no menu, or
    // one that is only a building's, is not his to send anywhere. A new kind is asked here too.
    using protekt::game::MenuSubject;
    for (int k = 0; k < kUnitKindCount; ++k) {
        const auto kind = static_cast<UnitKind>(k);
        const MenuSubject menu = protekt::game::menu_subject_of_kind(kind);
        const bool commanded = menu != MenuSubject::None && menu != MenuSubject::Factory
                               && menu != MenuSubject::Deployment;
        EXPECT_EQ(counts(kind), commanded) << spec_of(kind).name;
        EXPECT_TRUE(!is_queueable(kind) || counts(kind))
            << spec_of(kind).name << ": what a producer makes must count, or nothing stops it";
    }
}

/// `scavengers` on wheels, and beside them a factory and every borderline structure -- a power
/// plant, a gun tower, a deployed scavenger -- and, if asked, a deployed turret.
Sim base(Side side, int scavengers, bool turret) {
    const Block block = open_block();
    Scenario scenario{kSeed, {}};
    scenario.spawns.push_back({UnitKind::Factory, side, block.x + 4, block.y + 4});
    scenario.spawns.push_back({UnitKind::Power, side, block.x + 4, block.y + 14});
    scenario.spawns.push_back({UnitKind::GunTower, side, block.x + 4, block.y + 20});
    scenario.spawns.push_back({UnitKind::DeployedScavenger, side, block.x + 11, block.y + 21});
    if (turret) {
        scenario.spawns.push_back({UnitKind::DeployedTurret, side, block.x + 11, block.y + 18});
    }
    for (int i = 0; i < scavengers; ++i) {
        scenario.spawns.push_back({UnitKind::Scavenger, side, block.x + 14 + ((i % 12) * 2),
                                   block.y + 1 + ((i / 12) * 2)});
    }
    scenario.store_capacity = 400;
    scenario.start_ore = 400;
    scenario.start_ore_enemy = 400;
    return Sim::create(scenario);
}

TEST(UnitCapCount, AtNinetyNineCommandableOneMoreIsBuiltWhateverStandsBesideThem) {
    for (const Side side : {Side::Player, Side::Enemy}) {
        SCOPED_TRACE(side == Side::Player ? "player" : "enemy");
        Sim sim = base(side, 99, false);
        ASSERT_EQ(sim.units().size(), 103U);
        EXPECT_EQ(count(sim, side), 99);
        const UnitId factory = first_of(sim, side, UnitKind::Factory);
        sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 1}});
        run(sim, 400);
        EXPECT_EQ(count(sim, side), 100) << "the hundredth was built";
        const std::size_t log = sim.command_log().size();
        sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 1}});
        EXPECT_EQ(sim.command_log().size(), log) << "and the next is refused";
    }
}

TEST(UnitCapCount, ADeployedTurretIsTheHundredth) {
    for (const Side side : {Side::Player, Side::Enemy}) {
        Sim sim = base(side, 99, true);
        EXPECT_EQ(count(sim, side), 100);
        sim.enqueue(
            Order{first_of(sim, side, UnitKind::Factory), orders::Build{UnitKind::Scavenger, 1}});
        EXPECT_TRUE(sim.command_log().empty());
    }
}

TEST(UnitCapCount, AScavengerThatDeploysGivesItsPlaceBack) {
    const Block block = open_block();
    Scenario scenario{kSeed, {}};
    for (int i = 0; i < 100; ++i) {
        scenario.spawns.push_back({UnitKind::Scavenger, Side::Player, block.x + 14 + ((i % 12) * 2),
                                   block.y + 1 + ((i / 12) * 2)});
    }
    scenario.pools.push_back(Pool{block.x + 10, block.y + 1});
    Sim sim = Sim::create(scenario);
    ASSERT_EQ(count(sim, Side::Player), 100);
    sim.enqueue(Order{sim.units().front().id, orders::Deploy{block.x + 10, block.y + 1}});
    for (int i = 0; i < 2000 && sim.units().front().kind == UnitKind::Scavenger; ++i) {
        ASSERT_EQ(count(sim, Side::Player), 100)
            << "on its way, and counting down, it still counts";
        sim.step();
    }
    ASSERT_EQ(sim.units().front().kind, UnitKind::DeployedScavenger);
    EXPECT_EQ(count(sim, Side::Player), 99);
}

TEST(UnitCapCount, TheSituationReportAndTheCommanderCountAsTheCapDoes) {
    Script script;
    script.points = {ScriptPoint{"yard", 20, 20}};
    script.economy.build = {UnitKind::Scavenger};
    for (const bool turret : {false, true}) {
        SCOPED_TRACE(turret ? "100" : "99");
        const Sim sim = base(Side::Enemy, 99, turret);
        const Observation seen = observe(sim, Side::Enemy);
        ScriptedCommander commander;
        commander.set_script(script, seen);
        const std::string text = protekt::app::situation_report(seen, commander, 128, 128);
        EXPECT_NE(text.find("\nunits " + std::to_string(count(sim, Side::Enemy)) + " / 100\n"),
                  std::string::npos)
            << text;
        EXPECT_EQ(text.find("side at its unit cap (100)") != std::string::npos, turret) << text;
        std::vector<Order> orders;
        commander.think(seen, orders);
        const auto builds = std::count_if(orders.begin(), orders.end(), [](const Order& order) {
            return order.kind() == OrderKind::Build;
        });
        EXPECT_EQ(builds, turret ? 0 : 1);
    }
}

// ---------------------------------------------------------------- production, BOTH sides

TEST(UnitCap, AProducerStopsAtOneHundredAndResumesAfterALoss) {
    for (const Side side : {Side::Player, Side::Enemy}) {
        SCOPED_TRACE(side == Side::Player ? "player" : "enemy");
        Sim sim = yard(side, 97); // recycler + 1 + 97 = 99, and a factory
        ASSERT_EQ(count(sim, side), 99);
        const UnitId factory = first_of(sim, side, UnitKind::Factory);
        // Two scavengers asked for in ONE batch: the first makes the hundredth, the second waits.
        sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 1}});
        sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 1}});
        run(sim, 400);
        EXPECT_EQ(count(sim, side), 100);
        const std::uint16_t banked = sim.ore(side);
        EXPECT_EQ(banked, 380) << "one scavenger paid for (20), the second not";
        const Unit* maker = sim.find(factory);
        ASSERT_NE(maker, nullptr);
        EXPECT_EQ(maker->queue.count, 1U) << "the second entry is still waiting";
        EXPECT_EQ(maker->queue.left, 0U) << "...and has not started: nothing counted down";
        // A long idle: no unit made, nothing paid, nothing counted.
        run(sim, 1000);
        EXPECT_EQ(count(sim, side), 100);
        EXPECT_GE(sim.ore(side), banked) << "nothing was paid (the bank only rose, by income)";
        EXPECT_EQ(sim.find(factory)->queue.left, 0U);
        // A loss: a scavenger is recycled; the waiting entry starts, pays, and is built.
        const UnitId scav = first_of(sim, side, UnitKind::Scavenger);
        sim.enqueue(Order{scav, orders::Recycle{first_of(sim, side, UnitKind::Recycler)}});
        run(sim, 1500);
        EXPECT_EQ(count(sim, side), 100) << "99 after the loss, 100 again once it is rebuilt";
        EXPECT_EQ(sim.find(factory)->queue.count, 0U);
        EXPECT_LT(sim.ore(side), banked + 1) << "the second entry paid its 20 (less the refund)";
    }
}

TEST(UnitCap, ABuildOrderAtTheCapIsNotQueued) {
    for (const Side side : {Side::Player, Side::Enemy}) {
        Sim sim = yard(side, 98); // exactly 100
        ASSERT_EQ(count(sim, side), 100);
        const UnitId factory = first_of(sim, side, UnitKind::Factory);
        sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 0}});
        EXPECT_TRUE(sim.command_log().empty()) << "refused where an order is judged";
        run(sim, 5);
        EXPECT_EQ(sim.find(factory)->queue.count, 0U);
        EXPECT_EQ(sim.ore(side), 400);
    }
}

TEST(UnitCap, AWreckAndAPieceOfLitterAreNotUnits) {
    std::vector<Scrap> litter;
    litter.reserve(6);
    for (int i = 0; i < 6; ++i) { // six piles on the ground by the factory
        litter.push_back(
            Scrap{Fixed::from_int(open_block().x + 12 + i), Fixed::from_int(open_block().y + 12)});
    }
    Sim sim = yard(Side::Enemy, 96, litter); // 98 units
    ASSERT_EQ(count(sim, Side::Enemy), 98);
    ASSERT_GE(sim.scraps().size(), 6U) << "the litter is on the ground";
    // The recycler ate a scavenger: its wreck-or-refund is not a unit, and a dead one is not one.
    sim.enqueue(Order{first_of(sim, Side::Enemy, UnitKind::Scavenger),
                      orders::Recycle{first_of(sim, Side::Enemy, UnitKind::Recycler)}});
    run(sim, 1500);
    EXPECT_EQ(count(sim, Side::Enemy), 97) << "the recycled unit is gone, whatever it left behind";
    int dead = 0;
    for (const Unit& unit : sim.units()) {
        dead += unit.alive ? 0 : 1;
    }
    EXPECT_GE(dead, 1) << "the table still holds the dead one";
    const UnitId factory = first_of(sim, Side::Enemy, UnitKind::Factory);
    for (int i = 0; i < 3; ++i) { // three builds fit under the cap: 97 + 3
        sim.enqueue(Order{factory, orders::Build{UnitKind::Scavenger, 1}});
    }
    run(sim, 2000);
    EXPECT_EQ(count(sim, Side::Enemy), 100) << "wrecks and litter did not take a place";
}

TEST(UnitCap, ADeployInProgressIsTheOneUnitItWillBecome) {
    const Block block = open_block();
    Scenario scenario{kSeed, {}};
    scenario.spawns.push_back({UnitKind::Turret, Side::Player, block.x + 4, block.y + 4});
    for (int i = 0; i < 98; ++i) {
        scenario.spawns.push_back({UnitKind::Scavenger, Side::Player, block.x + 14 + ((i % 12) * 2),
                                   block.y + 1 + ((i / 12) * 2)});
    }
    Sim sim = Sim::create(scenario);
    ASSERT_EQ(count(sim, Side::Player), 99);
    const UnitId turret = first_of(sim, Side::Player, UnitKind::Turret);
    sim.enqueue(Order{turret, orders::Deploy{block.x + 6, block.y + 6}});
    for (int i = 0; i < 400; ++i) {
        sim.step();
        ASSERT_EQ(count(sim, Side::Player), 99) << "tick " << i << ": a deploy never adds a unit";
    }
    EXPECT_FALSE(at_unit_cap(count(sim, Side::Player)));
}

TEST(UnitCap, APlacementAtTheCapIsRefusedAndChargesNothing) {
    const Block block = open_block();
    Scenario scenario{kSeed, {}};
    scenario.spawns.push_back({UnitKind::Constructor, Side::Player, block.x + 4, block.y + 4});
    for (int i = 0; i < 99; ++i) {
        scenario.spawns.push_back({UnitKind::Scavenger, Side::Player, block.x + 14 + ((i % 12) * 2),
                                   block.y + 1 + ((i / 12) * 2)});
    }
    scenario.store_capacity = 400;
    scenario.start_ore = 400;
    Sim sim = Sim::create(scenario);
    ASSERT_EQ(count(sim, Side::Player), 100);
    const UnitId builder = first_of(sim, Side::Player, UnitKind::Constructor);
    sim.enqueue(Order{builder, orders::Place{UnitKind::GunTower, block.x + 8, block.y + 8, false}});
    EXPECT_TRUE(sim.command_log().empty());
    run(sim, 5);
    EXPECT_EQ(sim.ore(Side::Player), 400);
    EXPECT_EQ(count(sim, Side::Player), 100);
}

// ---------------------------------------------------------------- what a side opens with

std::string group(const std::string& header, const std::string& kind, int n, int dx) {
    return "[[" + header + "]]\nkind = \"" + kind + "\"\ncount = " + std::to_string(n)
           + "\ndx = " + std::to_string(dx) + "\ndy = 0\n\n";
}

TEST(UnitCap, AScenarioStartingAHundredAndOneIsRefusedNamingOneHundred) {
    using protekt::app::load_scenario_data;
    const std::string base_100 = group("group", "tank", 64, 8) + group("group", "scavenger", 36, 2);
    const auto fits = load_scenario_data(base_100);
    EXPECT_TRUE(fits.ok) << fits.error;
    const auto over = load_scenario_data(base_100 + group("group", "scout", 1, 4));
    ASSERT_FALSE(over.ok);
    EXPECT_NE(over.error.find("101"), std::string::npos) << over.error;
    EXPECT_NE(over.error.find("100"), std::string::npos) << over.error;
    // Each side's OWN groups, both sides under the same number.
    const std::string side_100
        = group("human.group", "tank", 64, 8) + group("human.group", "scavenger", 36, 2)
          + group("alien.group", "tank", 64, 8) + group("alien.group", "scavenger", 36, 2);
    EXPECT_TRUE(load_scenario_data(side_100).ok);
    for (const char* which : {"human.group", "alien.group"}) {
        const auto refused = load_scenario_data(side_100 + group(which, "scout", 1, 4));
        ASSERT_FALSE(refused.ok) << which;
        EXPECT_NE(refused.error.find("100"), std::string::npos) << refused.error;
    }
}

TEST(UnitCap, TheGroupsAndTheWavesTogetherAreCappedToo) {
    using protekt::app::load_scenario_data;
    const std::string groups = group("group", "tank", 64, 8) + group("group", "scavenger", 35, 2);
    const std::string script = "[script]\n\n[script.points]\ngate = [60, 20]\n\n"
                               "[[script.waves]]\nname = \"w\"\nat = 100\nto = \"gate\"\n";
    EXPECT_TRUE(load_scenario_data(groups + script + "units = [\"tank\"]\n").ok);
    const auto over = load_scenario_data(groups + script + "units = [\"tank\", \"tank\"]\n");
    ASSERT_FALSE(over.ok);
    EXPECT_NE(over.error.find("100"), std::string::npos) << over.error;
}

TEST(UnitCapCount, AScenarioFileCountsAsTheCapDoes) {
    using protekt::app::load_scenario_data;
    const std::string hundred = group("group", "tank", 64, 8) + group("group", "turret", 36, 2);
    const auto fits = load_scenario_data(hundred + group("group", "factory", 1, 0)
                                         + group("group", "deployed_recycler", 1, -8));
    EXPECT_TRUE(fits.ok) << fits.error;
    const std::string script = "[script]\n\n[script.points]\ngate = [60, 20]\n\n"
                               "[[script.waves]]\nname = \"w\"\nat = 100\nto = \"gate\"\n";
    const std::string factory = group("group", "factory", 1, 0);
    const std::string side = group("group", "tank", 64, 8) + group("group", "turret", 35, 2);
    const auto wave = load_scenario_data(side + factory + script + "units = [\"tank\"]\n");
    EXPECT_TRUE(wave.ok) << wave.error;
    EXPECT_FALSE(load_scenario_data(hundred + factory + script + "units = [\"tank\"]\n").ok);
}

// ---------------------------------------------------------------- the commander and its report

/// A Factory (which does not count) and `units` scavengers (which do).
Observation seen_with(int units) {
    Observation seen;
    for (int i = 0; i <= units; ++i) {
        UnitView v;
        v.id = UnitId{static_cast<std::uint32_t>(i + 1)};
        v.kind = i == 0 ? UnitKind::Factory : UnitKind::Scavenger;
        v.side = Side::Enemy;
        v.x = 10 + (i % 20);
        v.y = 10 + (i / 20);
        v.hp = 100;
        seen.own.push_back(v);
    }
    seen.capacity = 80;
    return seen;
}

Script building(std::vector<UnitKind> list) {
    Script script;
    script.points = {ScriptPoint{"yard", 20, 20}};
    script.economy.build = std::move(list);
    return script;
}

std::vector<Order> think(ScriptedCommander& commander, const Observation& seen) {
    std::vector<Order> out;
    commander.think(seen, out);
    return out;
}

std::size_t times(const std::string& text, const std::string& needle) {
    std::size_t n = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + 1)) {
        ++n;
    }
    return n;
}

TEST(UnitCap, TheCommanderIdlesAtTheCapAndDoesNotSpendTheListsNextEntry) {
    ScriptedCommander commander;
    Observation seen = seen_with(99);
    commander.set_script(building({UnitKind::Tank, UnitKind::Scavenger}), seen);
    seen = seen_with(100);
    for (int i = 0; i < 5; ++i) {
        EXPECT_TRUE(think(commander, seen).empty());
    }
    seen = seen_with(99); // one lost
    const std::vector<Order> orders = think(commander, seen);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(std::get<orders::Build>(orders[0].payload).kind, UnitKind::Tank)
        << "the list's first entry was not consumed while the side sat at the cap";
}

TEST(UnitCap, ItIsSaidOncePerCrossingAndNotOncePerTick) {
    std::ostringstream trace;
    ScriptedCommander commander;
    commander.set_trace(&trace);
    commander.set_script(building({UnitKind::Tank}), seen_with(99));
    for (int i = 0; i < 6; ++i) {
        Observation seen = seen_with(100);
        seen.tick = static_cast<Tick>(30 * (i + 1)); // the commander thinks on its period
        think(commander, seen);
    }
    EXPECT_EQ(times(trace.str(), kSaid), 1U) << trace.str();
    Observation under = seen_with(99);
    under.tick = 150;
    think(commander, under);
    for (int i = 0; i < 3; ++i) {
        Observation seen = seen_with(100);
        seen.tick = static_cast<Tick>(180 + (30 * i));
        think(commander, seen);
    }
    EXPECT_EQ(times(trace.str(), kSaid), 2U) << "a second crossing is a second line\n"
                                             << trace.str();
}

TEST(UnitCap, TheSituationReportShowsTheCountAndTheCap) {
    ScriptedCommander commander;
    const std::string text = protekt::app::situation_report(seen_with(37), commander, 128, 128);
    EXPECT_NE(text.find("\nunits 37 / 100\n"), std::string::npos) << text;
    const std::string full = protekt::app::situation_report(seen_with(100), commander, 128, 128);
    EXPECT_NE(full.find("\nunits 100 / 100\n"), std::string::npos) << full;
}

} // namespace

// G165: THE STANCE TABLE FOR THE UNARMED KINDS (protekt-plan/DOCTRINE-TARGET.md, section 9; ruled
// 2026-12-26: "I like BOLT. Yes to all").
//
// His acceptance: he selects his service pod and is offered `bolt`; he selects a constructor and is
// offered only stand and withdraw; a worker flees at its first scratch while a tank still fights to
// a quarter hull. One test per rule:
//
//  * `bolt` is the eighth row (radar / flee / radar_clear), and runs at the SIGHT of a hostile,
//    where `withdraw` waits for a hit;
//  * a unit nobody gave a stance takes its KIND's: the pod bolts, the other five workers withdraw,
//    everything else stands -- laid by a file, stood by hand, or made by a producer alike;
//  * `flee_on` left out is 100 for a worker and 25 for the rest;
//  * a default outlives an order (a worker once driven somewhere still flees from there), and an
//    order is obeyed while it lasts;
//  * each kind's STANCE panel offers exactly its rows, and a key keeps its meaning on every unit;
//  * a word that is no row is refused, naming all eight.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRow = 128;

constexpr std::array<UnitKind, 6> kWorkers{UnitKind::Scavenger,   UnitKind::ServiceTruck,
                                           UnitKind::ServicePod,  UnitKind::Recycler,
                                           UnitKind::Constructor, UnitKind::Tug};
constexpr std::array<UnitKind, 11> kFighters{
    UnitKind::Tank,       UnitKind::Turret, UnitKind::HoverTank,   UnitKind::MortarBike,
    UnitKind::RocketTank, UnitKind::Scout,  UnitKind::AssaultTank, UnitKind::Walker,
    UnitKind::Apc,        UnitKind::Bomber, UnitKind::MslScout};

/// The row the file's word names; `stand` (and a failure) when the table has no such row.
[[nodiscard]] Posture named(std::string_view word) {
    const std::optional<Posture> row = posture_named(word);
    EXPECT_TRUE(row.has_value()) << "the table has no row '" << word << "'";
    return row.value_or(Posture::Stand);
}

[[nodiscard]] std::string word_of(const Unit& unit) {
    return std::string{posture_row(unit.posture).name};
}

[[nodiscard]] std::string word_for(UnitKind kind) {
    if (std::find(kWorkers.begin(), kWorkers.end(), kind) == kWorkers.end()) {
        return "stand";
    }
    return kind == UnitKind::ServicePod ? "bolt" : "withdraw";
}

[[nodiscard]] int flee_for(UnitKind kind) {
    return std::find(kWorkers.begin(), kWorkers.end(), kind) == kWorkers.end() ? 25 : 100;
}

[[nodiscard]] Sim build(std::vector<Spawn> spawns, std::uint16_t ore = 0) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.start_ore = ore;
    scenario.spawns = std::move(spawns);
    return Sim::create(scenario);
}

[[nodiscard]] Spawn on(UnitKind kind, int x, std::string_view word) {
    Spawn spawn{kind, Side::Player, x, kRow};
    spawn.posture = named(word);
    return spawn;
}

[[nodiscard]] bool hit_now(const Sim& sim, UnitId victim) {
    return std::any_of(sim.impacts().begin(), sim.impacts().end(),
                       [victim](const Impact& hit) { return hit.victim == victim; });
}

/// The player's first unit at x 60, his service bay 40 tiles west of it, and an enemy tank `gap`
/// tiles east. A tank's gun reaches 12 and a radar 40, so a gap of 25 is seen and never shot at.
struct Meeting {
    bool fled{false};
    bool hit_first{false}; ///< it had been hit when it began to run (or when the run ended)
    int hp{};              ///< its hit points when it began to run (or when the run ended)
};

[[nodiscard]] Meeting meet(const Spawn& mine, int gap, int ticks = 600) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({mine, Spawn{UnitKind::ServiceBay, Side::Player, 16, kRow - 4},
                     Spawn{UnitKind::Tank, Side::Enemy, 60 + gap, kRow}});
    const UnitId id = sim.units().at(0).id;
    Meeting out;
    for (int t = 0; t < ticks && !out.fled; ++t) {
        sim.step();
        const Unit* unit = sim.find(id);
        if (unit == nullptr || !unit->alive) {
            break;
        }
        out.hit_first = out.hit_first || hit_now(sim, id);
        out.hp = unit->hp;
        out.fled = unit->posture_leg == PostureLeg::Flee;
    }
    return out;
}

// --- THE ROW ------------------------------------------------------------------------------------

TEST(Bolt, IsTheEighthRowWithdrawsShapeWokenByTheRadar) {
    ASSERT_EQ(kPostures.size(), 8U);
    const PostureRow& bolt = kPostures.back();
    EXPECT_EQ(bolt.name, "bolt");
    EXPECT_EQ(bolt.trigger, Trigger::Radar);
    EXPECT_EQ(bolt.movement, Movement::Flee);
    EXPECT_EQ(bolt.returns_on, ReturnsOn::RadarClear);
    EXPECT_EQ(kPostures.front().posture, Posture::Stand) << "a default-made unit stands";
    EXPECT_EQ(posture_row(Posture::Withdraw).trigger, Trigger::Damaged) << "as it was";
}

TEST(Bolt, RunsAtTheSightOfAHostileWhereWithdrawWaitsToBeHit) {
    const Meeting bolt = meet(on(UnitKind::ServicePod, 60, "bolt"), 25);
    EXPECT_TRUE(bolt.fled) << "a hostile stood on its radar and it did not run";
    EXPECT_FALSE(bolt.hit_first);
    const Meeting patient = meet(on(UnitKind::ServicePod, 60, "withdraw"), 25);
    EXPECT_FALSE(patient.fled) << "withdraw ran from a hostile that never touched it";
    const Meeting shot = meet(on(UnitKind::ServicePod, 60, "withdraw"), 10);
    EXPECT_TRUE(shot.fled) << "withdraw was hit and did not run";
    EXPECT_TRUE(shot.hit_first);
}

TEST(Bolt, DoesNotRunFromWhatItsRadarDoesNotReach) {
    EXPECT_FALSE(meet(on(UnitKind::ServicePod, 60, "bolt"), 60).fled);
}

TEST(Bolt, FleeOnNeverIsAboutDamageAndDoesNotKeepItFromRunningAtSight) {
    Spawn pod = on(UnitKind::ServicePod, 60, "bolt");
    pod.flee_on = 0;
    EXPECT_TRUE(meet(pod, 25).fled);
}

TEST(Bolt, ComesBackToItsPostWhenItsRadarIsClear) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({on(UnitKind::ServicePod, 60, "bolt"),
                     Spawn{UnitKind::ServiceBay, Side::Player, 16, kRow - 4},
                     Spawn{UnitKind::Tank, Side::Enemy, 85, kRow}});
    const UnitId pod = sim.units().at(0).id;
    const UnitId foe = sim.units().at(2).id;
    bool fled = false;
    for (int t = 0; t < 300; ++t) {
        sim.step();
        fled = fled || sim.find(pod)->posture_leg == PostureLeg::Flee;
    }
    ASSERT_TRUE(fled);
    sim.enqueue(Order{foe, orders::MoveTo{Fixed::from_int(220), Fixed::from_int(kRow)}});
    for (int t = 0; t < 4000; ++t) {
        sim.step();
    }
    EXPECT_EQ(sim.find(pod)->posture_leg, PostureLeg::Free);
    EXPECT_NEAR(sim.find(pod)->x.floor_int(), 60, 2) << "it did not come home";
}

TEST(Bolt, WithNowhereToRunItIsCorneredOnceAndStays) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build(
        {on(UnitKind::ServicePod, 60, "bolt"), Spawn{UnitKind::Tank, Side::Enemy, 85, kRow}});
    const UnitId pod = sim.units().at(0).id;
    int cornered = 0;
    PostureLeg before = PostureLeg::Free;
    for (int t = 0; t < 300; ++t) {
        sim.step();
        const PostureLeg now = sim.find(pod)->posture_leg;
        cornered += now == PostureLeg::Cornered && before != now ? 1 : 0;
        before = now;
    }
    EXPECT_EQ(cornered, 1) << "it must say so once, not once a beat";
    EXPECT_EQ(sim.find(pod)->x.floor_int(), 60);
}

// --- THE DEFAULTS, BY KIND ----------------------------------------------------------------------

TEST(UnarmedDefaults, AUnitGivenNoStanceTakesItsKinds) {
    const world::ScopedGround level(testing::level_ground());
    std::vector<Spawn> spawns;
    spawns.reserve(kWorkers.size() + kFighters.size());
    int x = 20;
    for (const UnitKind kind : kWorkers) {
        spawns.push_back(Spawn{kind, Side::Player, x += 8, kRow});
    }
    for (const UnitKind kind : kFighters) {
        spawns.push_back(Spawn{kind, Side::Player, x += 8, kRow});
    }
    const Sim sim = build(spawns);
    for (std::size_t i = 0; i < spawns.size(); ++i) {
        const Unit& unit = sim.units().at(i);
        EXPECT_EQ(word_of(unit), word_for(unit.kind)) << spec_of(unit.kind).name;
        EXPECT_EQ(unit.flee_on, flee_for(unit.kind)) << spec_of(unit.kind).name;
        EXPECT_FALSE(unit.posture_written) << "nobody wrote it";
    }
}

TEST(UnarmedDefaults, EveryKindThatDrivesWithoutAWeaponIsAWorkerAndNothingElseIs) {
    // The list above is the six the ruling names: held to the sheet, so a seventh is noticed.
    for (int i = 0; i < kUnitKindCount; ++i) {
        const auto kind = static_cast<UnitKind>(i);
        const bool drives = profile(kind).mobile && spec_of(kind).max_speed.raw > 0;
        const bool listed = std::find(kWorkers.begin(), kWorkers.end(), kind) != kWorkers.end();
        EXPECT_EQ(drives && !is_armed(kind), listed) << spec_of(kind).name;
    }
}

[[nodiscard]] std::string file(const std::string& side, const std::string& group) {
    return side + R"(
[[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[human.group]]
kind = "service_truck"
count = 1
dx = 4
dy = 2
)" + group + R"(
[[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2
)";
}

/// The human tank and truck of `text`, as the sim holds them.
[[nodiscard]] std::pair<Unit, Unit> tank_and_truck(const std::string& text) {
    const app::ScenarioParse parse = app::load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    std::pair<Unit, Unit> out;
    if (!parse.ok) {
        return out;
    }
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    for (const Unit& unit : sim.units()) {
        if (unit.side == Side::Player && unit.kind == UnitKind::Tank) {
            out.first = unit;
        } else if (unit.side == Side::Player && unit.kind == UnitKind::ServiceTruck) {
            out.second = unit;
        }
    }
    return out;
}

TEST(UnarmedDefaults, AFileThatSaysNothingGetsThemAndAFileThatSaysSomethingIsObeyed) {
    const auto plain = tank_and_truck(file("", ""));
    EXPECT_EQ(word_of(plain.first), "stand");
    EXPECT_EQ(plain.first.flee_on, 25);
    EXPECT_EQ(word_of(plain.second), "withdraw");
    EXPECT_EQ(plain.second.flee_on, 100);
    const auto group = tank_and_truck(file("", "stance = \"bolt\"\nflee_on = 50\n"));
    EXPECT_EQ(word_of(group.second), "bolt");
    EXPECT_EQ(group.second.flee_on, 50);
    EXPECT_TRUE(group.second.posture_written);
    // G166: a side's stance is for its guns, whatever it says: `stand` would idle its economy.
    const auto side = tank_and_truck(file("[human]\nstance = \"stand\"\n", ""));
    EXPECT_EQ(word_of(side.first), "stand");
    EXPECT_EQ(word_of(side.second), "withdraw");
    const auto seek = tank_and_truck(file("[human]\nstance = \"seek\"\n", ""));
    EXPECT_EQ(word_of(seek.first), "seek");
    EXPECT_EQ(word_of(seek.second), "withdraw");
}

TEST(UnarmedDefaults, WhatAProducerMakesTakesThemToo) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({Spawn{UnitKind::DeployedRecycler, Side::Player, 60, kRow}}, 40);
    const UnitId maker = sim.units().at(0).id;
    const std::size_t before = sim.units().size();
    sim.enqueue(Order{maker, orders::Build{UnitKind::ServicePod, 0}});
    for (int t = 0; t < 12000 && sim.units().size() == before; ++t) {
        sim.step();
    }
    ASSERT_GT(sim.units().size(), before) << "the pod was never built";
    EXPECT_EQ(sim.units().back().kind, UnitKind::ServicePod);
    EXPECT_EQ(word_of(sim.units().back()), "bolt");
    EXPECT_EQ(sim.units().back().flee_on, 100);
}

// --- THE THRESHOLD ------------------------------------------------------------------------------

TEST(UnarmedFlee, AWorkerRunsAtItsFirstScratchAndATankAtAQuarterHull) {
    for (const UnitKind kind : {UnitKind::Scavenger, UnitKind::ServiceTruck, UnitKind::Recycler,
                                UnitKind::Constructor, UnitKind::Tug}) {
        const Meeting worker = meet(Spawn{kind, Side::Player, 60, kRow}, 10);
        EXPECT_TRUE(worker.fled) << spec_of(kind).name << " was shot at and stayed";
        EXPECT_TRUE(worker.hit_first) << spec_of(kind).name << " ran before it was touched";
        EXPECT_GT(worker.hp * 2, static_cast<int>(profile(kind).hp))
            << spec_of(kind).name << " waited to be badly hurt";
    }
    const Meeting tank = meet(on(UnitKind::Tank, 60, "withdraw"), 10, 3000);
    EXPECT_TRUE(tank.hit_first);
    if (tank.fled) { // it may win the fight instead
        EXPECT_LE(tank.hp * 100, static_cast<int>(profile(UnitKind::Tank).hp) * 25);
    }
}

TEST(UnarmedFlee, AHurtTankWithNothingWrittenButItsStanceStillWaitsForAQuarter) {
    Spawn tank = on(UnitKind::Tank, 60, "withdraw");
    tank.hp = 60;
    const Meeting run = meet(tank, 10, 3000);
    ASSERT_TRUE(run.fled) << "from 60 of 100 it loses the duel, so it must have run";
    EXPECT_LE(run.hp, 25) << "it ran before a quarter hull";
}

// --- A DEFAULT AND AN ORDER ---------------------------------------------------------------------

TEST(UnarmedOrders, AWorkerHePutSomewhereStillFleesFromThereAndComesBackToThatSpot) {
    // A stance somebody WROTE is ended for good by an order (G124). A default is not: it is what
    // the worker does when nobody has said otherwise, as the posted scavenger's always was (G125).
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({Spawn{UnitKind::ServiceTruck, Side::Player, 40, kRow},
                     Spawn{UnitKind::ServiceBay, Side::Player, 16, kRow - 4},
                     Spawn{UnitKind::Tank, Side::Enemy, 200, kRow}});
    const UnitId truck = sim.units().at(0).id;
    const UnitId foe = sim.units().at(2).id;
    sim.enqueue(Order{truck, orders::MoveTo{Fixed::from_int(60), Fixed::from_int(kRow)}});
    for (int t = 0; t < 900; ++t) {
        sim.step();
    }
    const int spot = sim.find(truck)->x.floor_int();
    ASSERT_NEAR(spot, 60, 2);
    ASSERT_EQ(sim.find(truck)->stance, Stance::Idle);
    sim.enqueue(Order{foe, orders::Attack{truck}});
    bool fled = false;
    for (int t = 0; t < 6000 && !fled; ++t) {
        sim.step();
        fled = sim.find(truck)->posture_leg == PostureLeg::Flee;
    }
    ASSERT_TRUE(fled) << "one order, and the worker never flees again";
    sim.enqueue(Order{foe, orders::MoveTo{Fixed::from_int(230), Fixed::from_int(kRow)}});
    for (int t = 0; t < 6000; ++t) {
        sim.step();
    }
    EXPECT_NEAR(sim.find(truck)->x.floor_int(), spot, 2) << "back to where HE put it";
}

TEST(UnarmedOrders, WhileAnOrderLastsTheWorkerObeysIt) {
    // Driven past a gun, it is hit on the way and keeps going -- and a hit taken under the order is
    // not saved up to be run from once it has arrived.
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({Spawn{UnitKind::ServiceTruck, Side::Player, 60, kRow},
                     Spawn{UnitKind::ServiceBay, Side::Player, 16, kRow - 4},
                     Spawn{UnitKind::Tank, Side::Enemy, 64, kRow + 5},
                     Spawn{UnitKind::Tank, Side::Enemy, 62, kRow + 7}});
    const UnitId truck = sim.units().at(0).id;
    sim.enqueue(Order{truck, orders::MoveTo{Fixed::from_int(100), Fixed::from_int(kRow)}});
    bool hit = false;
    for (int t = 0; t < 1500; ++t) {
        sim.step();
        ASSERT_TRUE(sim.find(truck)->alive);
        hit = hit || hit_now(sim, truck);
        ASSERT_NE(sim.find(truck)->posture_leg, PostureLeg::Flee) << "tick " << t;
    }
    EXPECT_TRUE(hit) << "the rig never shot at it";
    EXPECT_NEAR(sim.find(truck)->x.floor_int(), 100, 2);
}

TEST(UnarmedOrders, StandWrittenForAWorkerKeepsItOnItsSpotUnderFire) {
    // His "something should make it refrain, to stay in the spot I put it".
    const Meeting stayed = meet(on(UnitKind::ServiceTruck, 60, "stand"), 10);
    EXPECT_TRUE(stayed.hit_first);
    EXPECT_FALSE(stayed.fled);
}

// --- THE FILE -----------------------------------------------------------------------------------

TEST(UnarmedFile, AWordThatIsNoRowIsRefusedNamingAllEight) {
    const app::ScenarioParse parse = app::load_scenario_data(file("", "stance = \"scarper\"\n"));
    ASSERT_FALSE(parse.ok);
    for (const std::string_view word :
         {"stand", "hunt", "seek", "leash", "retaliate", "defend", "withdraw", "bolt"}) {
        EXPECT_NE(parse.error.find(word), std::string::npos) << word << ": " << parse.error;
    }
    EXPECT_NE(app::stance_help("").find("bolt"), std::string::npos) << "`--help` reads the table";
    EXPECT_NE(app::scenario_template().find("\"bolt\""), std::string::npos)
        << "the template reads the table";
}

} // namespace
} // namespace protekt::sim

// ------------------------------------------------------------------------------------- THE MENU --

namespace protekt::game {
namespace {

using sim::Side;
using sim::Spawn;
using sim::UnitId;
using sim::UnitKind;

/// The tank he drives, then one unit of each of `kinds`, on level ground.
struct Rig {
    sim::Sim sim;
    SceneOptions options;
    RowState row;
    UnitId driven;
    std::vector<UnitId> held;
};

[[nodiscard]] Rig rig_of(const std::vector<UnitKind>& kinds) {
    Rig r{};
    sim::Scenario scenario;
    scenario.seed = 42;
    scenario.spawns = {Spawn{UnitKind::Tank, Side::Player, 30, 40}};
    int x = 34;
    for (const UnitKind kind : kinds) {
        scenario.spawns.push_back(Spawn{kind, Side::Player, x, 40});
        x += 4;
    }
    r.sim = sim::Sim::create(scenario);
    r.driven = r.sim.units().at(0).id;
    for (std::size_t i = 1; i <= kinds.size(); ++i) {
        r.held.push_back(r.sim.units().at(i).id);
    }
    r.sim.enqueue(sim::Order{r.driven, sim::orders::TakeControl{}});
    r.sim.step();
    r.options.seed = 42;
    r.options.driven_unit = r.driven;
    r.options.viewer_unit = r.driven;
    r.options.row = &r.row;
    return r;
}

/// The STANCE panel over the rig's units, as "1 STAND, 7 WITHDRAW, 8 Flee On": what he reads.
[[nodiscard]] std::string panel_of(const Rig& r) {
    MenuInput in;
    in.subject = menu_subject_of(r.sim, r.held);
    in.group = r.held.size() > 1;
    in.stance = stance_summary(r.sim, r.held, r.driven);
    in.stance_panel = true;
    std::string out;
    for (const MenuRow& row : menu_rows(in)) {
        if (row.heading || row.key == kRowKeyTab) {
            continue;
        }
        out += (out.empty() ? "" : ", ") + std::string{row.key} + " " + std::string{row.verb};
    }
    return out;
}

constexpr std::string_view kSeven{
    "1 STAND, 2 SEEK, 3 HUNT, 4 LEASH, 5 RETALIATE, 6 DEFEND, 7 WITHDRAW, 8 Flee On"};

constexpr std::string_view kIdlers{"1 STAND, 7 WITHDRAW, 8 Flee On, 9 BOLT"};

[[nodiscard]] std::string eight() { return std::string{kSeven} + ", 9 BOLT"; }

TEST(UnarmedMenu, EachKindIsOfferedExactlyItsRows) {
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::Turret, UnitKind::Scout,
                                UnitKind::MortarBike, UnitKind::Bomber}) {
        EXPECT_EQ(panel_of(rig_of({kind})), kSeven) << sim::spec_of(kind).name;
    }
    for (const UnitKind kind : {UnitKind::Scavenger, UnitKind::ServiceTruck}) {
        EXPECT_EQ(panel_of(rig_of({kind})), eight()) << sim::spec_of(kind).name;
    }
    for (const UnitKind kind : {UnitKind::ServicePod, UnitKind::Tug}) { // G166: they have no work
        EXPECT_EQ(panel_of(rig_of({kind})), kIdlers) << sim::spec_of(kind).name;
    }
    for (const UnitKind kind : {UnitKind::Constructor, UnitKind::Recycler}) {
        EXPECT_EQ(panel_of(rig_of({kind})), "1 STAND, 7 WITHDRAW, 8 Flee On")
            << sim::spec_of(kind).name;
    }
}

TEST(UnarmedMenu, ASelectionIsOfferedWhatEveryUnitInItMayTake) {
    EXPECT_EQ(panel_of(rig_of({UnitKind::Scavenger, UnitKind::Scavenger})), eight());
    EXPECT_EQ(panel_of(rig_of({UnitKind::Scout, UnitKind::Tank})), kSeven);
    EXPECT_EQ(panel_of(rig_of({UnitKind::ServicePod, UnitKind::Tug})), kIdlers);
    EXPECT_EQ(panel_of(rig_of({UnitKind::ServicePod, UnitKind::Tank})),
              "1 STAND, 7 WITHDRAW, 8 Flee On");
}

[[nodiscard]] input::InputFrame key_frame(std::int32_t scancode) {
    input::InputFrame frame{};
    frame.keys.push_back(input::KeyEvent{scancode, true, false});
    return frame;
}

/// Select the rig's units, press `8` and then `digit`; the sim takes what that ordered.
[[nodiscard]] bool pressed(Rig& r, int digit) {
    r.row.slots.at(kRowFirstGroup).units = r.held;
    Interaction player{r.driven};
    player.handle(key_frame(input::kKeyF1), r.sim, r.options);
    player.handle(key_frame(input::kKey1 + 7), r.sim, r.options);
    player.handle(key_frame(input::kKey1 + digit - 1), r.sim, r.options);
    const std::vector<sim::Order> orders = player.take_orders();
    for (const sim::Order& order : orders) {
        r.sim.enqueue(order);
    }
    r.sim.step();
    return !orders.empty();
}

[[nodiscard]] std::string stance_after(const Rig& r) {
    return std::string{sim::posture_row(r.sim.find(r.held.front())->posture).name};
}

TEST(UnarmedMenu, TheKeySetsTheRowItIsDrawnBesideAndAHiddenRowsKeyDoesNothing) {
    Rig tug = rig_of({UnitKind::Tug});
    EXPECT_TRUE(pressed(tug, 9));
    EXPECT_EQ(stance_after(tug), "bolt");
    Rig tank = rig_of({UnitKind::Tank});
    EXPECT_FALSE(pressed(tank, 9)) << "a tank was put on a row it is not offered";
    EXPECT_EQ(stance_after(tank), "stand");
    Rig builder = rig_of({UnitKind::Constructor});
    EXPECT_FALSE(pressed(builder, 3)) << "a constructor was put on HUNT";
    EXPECT_EQ(stance_after(builder), "withdraw");
    EXPECT_TRUE(pressed(builder, 1));
    EXPECT_EQ(stance_after(builder), "stand");
}

TEST(UnarmedMenu, ABuildingWearsNoStanceOverItsHead) {
    // A side's stance (or a recycler's default) is held by its buildings too, and moves none.
    sim::Unit base{};
    base.kind = UnitKind::DeployedRecycler;
    base.alive = true;
    base.posture = sim::Posture::Withdraw;
    EXPECT_TRUE(posture_readout(base, Side::Player).empty());
    base.kind = UnitKind::Recycler;
    EXPECT_EQ(posture_readout(base, Side::Player), "WITHDRAW");
}

} // namespace
} // namespace protekt::game

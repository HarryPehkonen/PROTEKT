// G195: A TRUCK THAT MINDS A PATIENT FACES IT.
//
// Harri, playing: "It's taking forever for one of two service trucks to get repaired. I think it's
// at a 90 degree angle. That should get detected and remedied. The alternative is that I get the
// healthy service truck to go somewhere else, and then return to repair the unhealthy service
// truck." His acceptance: two trucks parked side by side mend each other, and a truck told to
// repair another turns to it and mends it.
//
// The cone is not touched (`RepairCone.*`): what is abeam or behind still gets nothing. What is new
// is that a standing truck AIMS it. One test per rule, on level ground.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/player.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kX = 100;
constexpr int kY = 128;
constexpr int kQuarterTurn = 900 / kServiceTurnDecidegrees; ///< ticks

[[nodiscard]] Spawn at(UnitKind kind, int x, int y, std::uint16_t hp = 0) {
    Spawn spawn{kind, Side::Player, x, y};
    spawn.posture = Posture::Stand;
    spawn.posture_written = true;
    spawn.hp = hp;
    return spawn;
}

[[nodiscard]] Spawn facing(Spawn spawn, int face_x, int face_y) {
    spawn.face_x = face_x;
    spawn.face_y = face_y;
    return spawn;
}

[[nodiscard]] Sim battle(std::vector<Spawn> spawns) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = std::move(spawns);
    return Sim::create(scenario);
}

[[nodiscard]] const Unit& nth(const Sim& sim, std::size_t index) { return sim.units().at(index); }

void run(Sim& sim, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
    }
}

/// Degrees between the way `truck` points and the line to `other`.
[[nodiscard]] double off_the_nose(const Unit& truck, const Unit& other) {
    const bool set = truck.face_x != 0 || truck.face_y != 0;
    const double fx = set ? truck.face_x : 0;
    const double fy = set ? truck.face_y : 1;
    const double tx = other.x.raw - truck.x.raw;
    const double ty = other.y.raw - truck.y.raw;
    return std::abs(std::atan2((fx * ty) - (fy * tx), (fx * tx) + (fy * ty))) * 180.0
           / std::numbers::pi;
}

/// Degrees from `truck`'s facing at one moment to its facing at another.
[[nodiscard]] double turned(const Unit& was, const Unit& is) {
    const double ax = was.face_x;
    const double ay = was.face_x == 0 && was.face_y == 0 ? 1 : was.face_y;
    const double bx = is.face_x;
    const double by = is.face_x == 0 && is.face_y == 0 ? 1 : is.face_y;
    return std::abs(std::atan2((ax * by) - (ay * bx), (ax * bx) + (ay * by))) * 180.0
           / std::numbers::pi;
}

[[nodiscard]] bool standing(const Unit& unit) { return unit.vx.raw == 0 && unit.vy.raw == 0; }

// --- HIS ACCEPTANCE -----------------------------------------------------------------------------

TEST(RepairAim, TwoHurtTrucksSideBySideMendEachOther) {
    const world::ScopedGround level(testing::level_ground());
    // As he parked them: both point up the map, each abeam of the other.
    Sim sim = battle(
        {at(UnitKind::ServiceTruck, kX, kY, 10), at(UnitKind::ServiceTruck, kX + 2, kY, 10)});
    ASSERT_EQ(service_repair_weight(nth(sim, 0), nth(sim, 1)), 0) << "the rig: abeam";
    ASSERT_EQ(service_repair_weight(nth(sim, 1), nth(sim, 0)), 0) << "the rig: abeam";
    run(sim, 300);
    EXPECT_GT(nth(sim, 0).hp, 30);
    EXPECT_GT(nth(sim, 1).hp, 30);
    run(sim, 600);
    EXPECT_EQ(nth(sim, 0).hp, profile(UnitKind::ServiceTruck).hp);
    EXPECT_EQ(nth(sim, 1).hp, profile(UnitKind::ServiceTruck).hp);
}

TEST(RepairAim, ATruckToldToRepairAnotherBehindItTurnsToItAndMendsIt) {
    const world::ScopedGround level(testing::level_ground());
    // Two tiles off is inside the approach distance: the order needs no driving at all.
    Sim sim
        = battle({at(UnitKind::ServiceTruck, kX, kY), at(UnitKind::ServiceTruck, kX, kY - 2, 10)});
    const Unit start = nth(sim, 0);
    sim.enqueue(Order{start.id, orders::Repair{nth(sim, 1).id}});
    run(sim, 2 * kQuarterTurn + 1);
    EXPECT_LT(off_the_nose(nth(sim, 0), nth(sim, 1)), 0.5) << "about-turned in two seconds";
    EXPECT_EQ(nth(sim, 0).x.raw, start.x.raw) << "on the spot: nobody drove it round";
    EXPECT_EQ(nth(sim, 0).y.raw, start.y.raw);
    run(sim, 600);
    EXPECT_EQ(nth(sim, 1).hp, profile(UnitKind::ServiceTruck).hp);
}

TEST(RepairAim, SoDoTwoOnTheStanceTheGameGivesThemAndOneThatHeDrives) {
    const world::ScopedGround level(testing::level_ground());
    // `withdraw` is a truck's own stance in play; and he sits in one of them, hands off the keys.
    for (const bool driven : {false, true}) {
        std::vector<Spawn> spawns{at(UnitKind::ServiceTruck, kX, kY, 60),
                                  at(UnitKind::ServiceTruck, kX + 2, kY, 60)};
        for (Spawn& spawn : spawns) {
            spawn.posture = Posture::Withdraw;
        }
        Sim sim = battle(std::move(spawns));
        const UnitId first = nth(sim, 0).id;
        game::PlayerCommander hands;
        hands.set_input(game::InputState{});
        if (driven) {
            sim.enqueue(Order{first, orders::TakeControl{}});
        }
        for (int t = 0; t < 600; ++t) {
            std::vector<Order> orders;
            if (driven) {
                hands.think(first, observe(sim, Side::Player), orders);
            }
            for (const Order& order : orders) {
                sim.enqueue(order);
            }
            sim.step();
        }
        EXPECT_EQ(nth(sim, 0).hp, profile(UnitKind::ServiceTruck).hp) << "driven " << driven;
        EXPECT_EQ(nth(sim, 1).hp, profile(UnitKind::ServiceTruck).hp) << "driven " << driven;
    }
}

// --- WHOM IT FACES ------------------------------------------------------------------------------

TEST(RepairAim, TheOrderedPatientIsFacedBeforeANearerOne) {
    const world::ScopedGround level(testing::level_ground());
    // Ordered to the one due east; another, nearer, lies due west.
    Sim sim = battle({at(UnitKind::ServiceTruck, kX, kY), at(UnitKind::Tank, kX + 3, kY, 1),
                      at(UnitKind::Tank, kX - 2, kY, 1)});
    // (Three tiles is the very edge of the approach: it rolls up a step, then stands.)
    sim.enqueue(Order{nth(sim, 0).id, orders::Repair{nth(sim, 1).id}});
    run(sim, kQuarterTurn + 30);
    ASSERT_TRUE(standing(nth(sim, 0)));
    EXPECT_LT(off_the_nose(nth(sim, 0), nth(sim, 1)), 0.5);
    run(sim, 200);
    EXPECT_LT(off_the_nose(nth(sim, 0), nth(sim, 1)), 0.5) << "and it keeps facing it";
}

TEST(RepairAim, AStandingTruckWithNoOrderTurnsToTheNearestHurtFriend) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = battle({at(UnitKind::ServiceTruck, kX, kY), at(UnitKind::Tank, kX + 5, kY, 1),
                      at(UnitKind::Tank, kX - 3, kY, 1)});
    EXPECT_NEAR(off_the_nose(nth(sim, 0), nth(sim, 2)), 90.0, 0.1) << "the rig: abeam";
    run(sim, kQuarterTurn + 1);
    EXPECT_LT(off_the_nose(nth(sim, 0), nth(sim, 2)), 0.5);
    run(sim, 200);
    EXPECT_GT(nth(sim, 2).hp, 25);
    EXPECT_EQ(nth(sim, 1).hp, 1) << "the cone is as it was: nothing behind the truck";
}

TEST(RepairAim, TheNextPatientIsTurnedToWhenTheFirstIsWhole) {
    const world::ScopedGround level(testing::level_ground());
    const std::uint16_t whole = profile(UnitKind::Tank).hp;
    Sim sim = battle({at(UnitKind::ServiceTruck, kX, kY),
                      at(UnitKind::Tank, kX - 3, kY, static_cast<std::uint16_t>(whole - 5)),
                      at(UnitKind::Tank, kX + 5, kY, 50)});
    run(sim, 200);
    EXPECT_EQ(nth(sim, 1).hp, whole);
    EXPECT_LT(off_the_nose(nth(sim, 0), nth(sim, 2)), 0.5);
}

TEST(RepairAim, ATruckWithNobodyToMendDoesNotTwitch) {
    const world::ScopedGround level(testing::level_ground());
    // A whole friend beside it, a hurt ENEMY beside it, a hurt friend a tile out of its reach, and
    // its own wound: none is a patient.
    std::vector<Spawn> spawns{facing(at(UnitKind::ServiceTruck, kX, kY, 10), 3, 1),
                              at(UnitKind::Tank, kX, kY - 3),
                              at(UnitKind::ServicePod, kX - 3, kY, 1),
                              at(UnitKind::Tank, kX + kServiceRepairRadiusTiles + 1, kY - 1, 1)};
    spawns.at(2).side = Side::Enemy;
    Sim sim = battle(std::move(spawns));
    const Unit start = nth(sim, 0);
    for (int t = 0; t < 300; ++t) {
        sim.step();
        ASSERT_EQ(nth(sim, 0).face_x, start.face_x) << "at " << t;
        ASSERT_EQ(nth(sim, 0).face_y, start.face_y) << "at " << t;
    }
}

TEST(RepairAim, AMovingTruckKeepsItsTravelFacing) {
    const world::ScopedGround level(testing::level_ground());
    // It drives due east past hurt tanks on both sides of its road.
    Sim sim = battle({at(UnitKind::ServiceTruck, kX, kY), at(UnitKind::Tank, kX + 6, kY + 3, 1),
                      at(UnitKind::Tank, kX + 12, kY - 3, 1)});
    sim.enqueue(Order{nth(sim, 0).id, orders::MoveTo{Fixed::from_int(kX + 30), nth(sim, 0).y}});
    int moving = 0;
    for (int t = 0; t < 2000 && nth(sim, 0).x < Fixed::from_int(kX + 20); ++t) {
        sim.step();
        const Unit& truck = nth(sim, 0);
        if (standing(truck)) {
            continue;
        }
        ++moving;
        const double along = std::atan2(truck.vy.raw, truck.vx.raw);
        const double points = std::atan2(truck.face_y, truck.face_x);
        ASSERT_NEAR(points, along, 0.002) << "at " << t;
    }
    EXPECT_GT(moving, 50) << "the rig: it must drive";
}

// --- THE TURN -----------------------------------------------------------------------------------

TEST(RepairAim, TheTurnIsBoundedAndAQuarterTakesASecond) {
    const world::ScopedGround level(testing::level_ground());
    EXPECT_EQ(kQuarterTurn, kTicksPerSecond);
    Sim sim = battle({at(UnitKind::ServiceTruck, kX, kY), at(UnitKind::Tank, kX + 2, kY, 1)});
    const double most = kServiceTurnDecidegrees / 10.0;
    int ticks = 0;
    for (; ticks < 200 && off_the_nose(nth(sim, 0), nth(sim, 1)) > 0.05; ++ticks) {
        const Unit was = nth(sim, 0);
        sim.step();
        const double step = turned(was, nth(sim, 0));
        ASSERT_LE(step, most + 0.1) << "a snap, at " << ticks;
        ASSERT_GT(step, 0.0) << "it stopped short, at " << ticks;
    }
    EXPECT_NEAR(ticks, kQuarterTurn, 1);
    const Unit there = nth(sim, 0);
    run(sim, 100);
    EXPECT_EQ(nth(sim, 0).face_x, there.face_x) << "once there it holds still";
    EXPECT_EQ(nth(sim, 0).face_y, there.face_y);
}

TEST(RepairAim, TheConeIsAsItWas) {
    const world::ScopedGround level(testing::level_ground());
    // Abeam and behind, on the first tick, before the truck has turned: nothing, as ever.
    for (const int dy : {0, -2}) {
        Sim sim = battle({at(UnitKind::ServiceTruck, kX, kY),
                          at(UnitKind::Tank, dy == 0 ? kX + 2 : kX, kY + dy, 1)});
        sim.step();
        EXPECT_EQ(nth(sim, 1).repair_frac, 0U);
        EXPECT_EQ(nth(sim, 1).hp, 1);
    }
}

TEST(RepairAim, ATruckIsDrawnAsItPoints) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = battle({at(UnitKind::ServiceTruck, kX, kY), at(UnitKind::Tank, kX + 2, kY, 1)});
    game::Headings headings;
    headings.observe(sim);
    EXPECT_FLOAT_EQ(headings.of(nth(sim, 0)), 0.0F);
    float last = 0.0F;
    for (int t = 0; t < kQuarterTurn - 1; ++t) {
        sim.step();
        headings.observe(sim);
        ASSERT_GT(headings.of(nth(sim, 0)), last) << "the hull comes round, at " << t;
        last = headings.of(nth(sim, 0));
    }
    run(sim, 2);
    headings.observe(sim);
    EXPECT_NEAR(headings.of(nth(sim, 0)), std::numbers::pi_v<float> / 2.0F, 0.01F);
}

// --- THE TRACE, AND THE DUMP --------------------------------------------------------------------

TEST(RepairAim, TheTraceSaysItOncePerChangeOfPatient) {
    const world::ScopedGround level(testing::level_ground());
    const std::uint16_t whole = profile(UnitKind::Tank).hp;
    const auto rig = [whole] {
        return battle({at(UnitKind::ServiceTruck, kX, kY),
                       at(UnitKind::Tank, kX - 3, kY, static_cast<std::uint16_t>(whole - 5)),
                       at(UnitKind::Scavenger, kX + 5, kY, 1)});
    };
    Sim sim = rig();
    Sim unheard = rig();
    std::vector<std::string> lines;
    sim.repair_notes([&lines](const RepairNote& note) { lines.push_back(repair_note_line(note)); });
    run(sim, 300);
    run(unheard, 300);
    const auto id = [&sim](std::size_t i) { return std::to_string(nth(sim, i).id.value); };
    EXPECT_EQ(lines, (std::vector<std::string>{
                         "repair: truck " + id(0) + " turns to face tank " + id(1),
                         "repair: truck " + id(0) + " turns to face scavenger " + id(2)}));
    EXPECT_EQ(sim.state_hash(), unheard.state_hash()) << "an observer's";
}

/// Two trucks that stand, among tanks that are shot at.
[[nodiscard]] std::string shot_at() {
    std::string text;
    for (const char* group :
         {"[[human.group]]\nkind = \"tank\"\ncount = 2\ndx = 30\ndy = 2\n",
          "[[human.group]]\nkind = \"service_truck\"\ncount = 2\ndx = 28\ndy = 4\n"
          "stance = \"stand\"\n",
          "[[alien.group]]\nkind = \"tank\"\ncount = 4\ndx = -30\ndy = 2\nstance = \"hunt\"\n"}) {
        text += group;
    }
    return text;
}

TEST(RepairAim, ABattleDumpedInTheMiddleOfATurnIsTheSameBattleReplayed) {
    const std::string text = shot_at();
    const app::ScenarioParse parse = app::load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    Sim sim = Sim::create(skirmish(kSeed, parse.data));
    Sim twin = Sim::create(skirmish(kSeed, parse.data));
    app::DumpContext context;
    context.scenario = app::DumpSource{"aim.toml", text};
    bool turning = false;
    for (int t = 0; t < 6000 && !turning; ++t) {
        const std::vector<Unit> before = sim.units();
        sim.step();
        twin.step();
        ASSERT_EQ(sim.state_hash(), twin.state_hash()) << "at " << t;
        for (std::size_t i = 0; i < before.size(); ++i) {
            const Unit& is = nth(sim, i);
            turning = turning
                      || (is.kind == UnitKind::ServiceTruck && is.alive && standing(is)
                          && standing(before.at(i)) && turned(before.at(i), is) > 2.5);
        }
    }
    ASSERT_TRUE(turning) << "the rig: no truck was ever in the middle of a turn";
    std::string error;
    const std::optional<app::Dump> dump = app::parse_dump(app::write_dump(sim, context), &error);
    ASSERT_TRUE(dump.has_value()) << error;
    const app::Dump read = dump.value_or(app::Dump{});
    const app::DumpReplay replay = app::replay_dump(read);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, sim.state_hash());
    EXPECT_EQ(replay.state, read.state) << app::first_difference(read.state, replay.state);
}

} // namespace
} // namespace protekt::sim

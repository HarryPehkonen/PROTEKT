// G155: THE FACTORY STOPS MENDING -- THE SERVICE BAY AND THE SERVICE TRUCKS DO IT.
//
// Harri: "The factory no longer repairs. Only the Service Bay building and Service Trucks. When
// fleeing, a vehicle seeks out the nearest service truck or service bay. Going near a factory does
// not repair." The repair beat (1 hit point every `kRepairTickInterval` ticks within
// `kRepairRadiusTiles` of the building's centre) is the bay's now, and `withdraw` runs to the
// nearest bay or truck, never to a factory. Level ground, so nothing here is about a hill.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <variant>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/utility.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr int kRow = 128;
constexpr std::uint16_t kHurt = 40;
constexpr int kBeats = 20;

/// `x`, `y` is the tile the unit's CENTRE stands on: an 8 x 8 building is spawned by its corner.
[[nodiscard]] Spawn put(UnitKind kind, Side side, int x, int y = kRow, std::uint16_t hp = 0) {
    const int half = has_footprint(kind) ? 4 : 0;
    Spawn spawn{kind, side, x - half, y - half};
    spawn.hp = hp;
    return spawn;
}

[[nodiscard]] Spawn withdrawing(int x) {
    Spawn spawn = put(UnitKind::Tank, Side::Player, x, kRow, 33); // a bolt takes 8: 25 is a quarter
    spawn.posture = Posture::Withdraw;
    return spawn;
}

[[nodiscard]] Sim build(std::vector<Spawn> spawns) {
    Scenario scenario{};
    scenario.seed = 42;
    scenario.spawns = std::move(spawns);
    return Sim::create(scenario);
}

/// The first unit's hit points after `kBeats` repair beats beside `building`, `tiles` from its
/// centre.
[[nodiscard]] int hp_beside(UnitKind building, Side side, int tiles) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build(
        {put(UnitKind::Tank, Side::Player, 60, kRow, kHurt), put(building, side, 60 - tiles)});
    for (int t = 0; t < kBeats * kRepairTickInterval; ++t) {
        sim.step();
    }
    return sim.units().at(0).hp;
}

// --- WHO MENDS ----------------------------------------------------------------------------------

TEST(ServiceBayMends, AHurtTankBesideItsOwnFactoryIsNotMended) {
    EXPECT_EQ(hp_beside(UnitKind::Factory, Side::Player, 5), kHurt);
}

TEST(ServiceBayMends, AHurtTankBesideItsOwnServiceBayGainsOneHitPointABeat) {
    EXPECT_EQ(hp_beside(UnitKind::ServiceBay, Side::Player, 5), kHurt + kBeats);
}

TEST(ServiceBayMends, TheReachIsTheBaysRadiusAndNotATileMore) {
    EXPECT_EQ(hp_beside(UnitKind::ServiceBay, Side::Player, kRepairRadiusTiles - 1),
              kHurt + kBeats);
    EXPECT_EQ(hp_beside(UnitKind::ServiceBay, Side::Player, kRepairRadiusTiles + 1), kHurt);
}

TEST(ServiceBayMends, AnEnemysServiceBayMendsNothing) {
    EXPECT_EQ(hp_beside(UnitKind::ServiceBay, Side::Enemy, 5), kHurt);
}

TEST(ServiceBayMends, ATruckMendsAsItDidAtItsOwnRateAndAFactoryAddsNothing) {
    const world::ScopedGround level(testing::level_ground());
    for (const bool factory : {false, true}) {
        std::vector<Spawn> spawns{put(UnitKind::Tank, Side::Player, 60, kRow, kHurt),
                                  put(UnitKind::ServiceTruck, Side::Player, 60)};
        if (factory) {
            spawns.push_back(put(UnitKind::Factory, Side::Player, 55));
        }
        Sim sim = build(std::move(spawns));
        for (int t = 0; t < kServiceRepairTicks / 2; ++t) {
            sim.step();
        }
        EXPECT_EQ(sim.units().at(0).hp, kHurt + kTankHp / 2) << "factory " << factory;
    }
}

// --- WHERE A HURT UNIT RUNS ---------------------------------------------------------------------

/// Steps until the first unit runs (`PostureLeg::Flee`), or gives up.
[[nodiscard]] bool runs(Sim& sim, int ticks = 300) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
        if (sim.units().at(0).posture_leg == PostureLeg::Flee) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] int goal_x(const Sim& sim) { return sim.units().at(0).guard_x.floor_int(); }

TEST(ServiceBayFlee, ItRunsToTheBayPastANearerFactory) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({withdrawing(60), put(UnitKind::Tank, Side::Enemy, 70),
                     put(UnitKind::Factory, Side::Player, 45, kRow + 12),
                     put(UnitKind::ServiceBay, Side::Player, 24)});
    ASSERT_TRUE(runs(sim)) << "hurt to a quarter with a bay to run to, it did not run";
    EXPECT_EQ(goal_x(sim), 24);
}

TEST(ServiceBayFlee, OfABayAndATruckItRunsToTheNearer) {
    const world::ScopedGround level(testing::level_ground());
    for (const auto& [bay, truck, want] : {std::array{24, 40, 40}, std::array{40, 24, 40}}) {
        Sim sim = build({withdrawing(60), put(UnitKind::Tank, Side::Enemy, 70),
                         put(UnitKind::ServiceBay, Side::Player, bay),
                         put(UnitKind::ServiceTruck, Side::Player, truck)});
        ASSERT_TRUE(runs(sim));
        EXPECT_EQ(goal_x(sim), want) << "bay " << bay << ", truck " << truck;
    }
}

TEST(ServiceBayFlee, OfTwoAsNearItRunsToTheLowerId) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({withdrawing(60), put(UnitKind::Tank, Side::Enemy, 60, kRow - 10),
                     put(UnitKind::ServiceBay, Side::Player, 84),
                     put(UnitKind::ServiceTruck, Side::Player, 36)});
    const Unit& tank = sim.units().at(0);
    const std::int64_t east = std::int64_t{sim.units().at(2).x.raw} - tank.x.raw;
    const std::int64_t west = std::int64_t{tank.x.raw} - sim.units().at(3).x.raw;
    ASSERT_LE(std::abs(east - west), Fixed::kOne) << "the rig: about as near";
    const int want = east <= west ? 84 : 36;
    ASSERT_TRUE(runs(sim));
    EXPECT_EQ(goal_x(sim), want);
}

TEST(ServiceBayFlee, WithOnlyAFactoryItStandsAtItsPost) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({withdrawing(60), put(UnitKind::Tank, Side::Enemy, 70),
                     put(UnitKind::Factory, Side::Player, 45, kRow + 12)});
    const Fixed x0 = sim.units().at(0).x;
    for (int t = 0; t < 120; ++t) {
        sim.step();
        ASSERT_EQ(sim.units().at(0).x.raw, x0.raw) << "it ran, tick " << t;
    }
    EXPECT_EQ(sim.units().at(0).posture_leg, PostureLeg::Cornered);
}

TEST(ServiceBayFlee, ItFollowsATruckThatDrivesOff) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({withdrawing(60), put(UnitKind::Tank, Side::Enemy, 70),
                     put(UnitKind::ServiceTruck, Side::Player, 30)});
    ASSERT_TRUE(runs(sim));
    ASSERT_EQ(goal_x(sim), 30);
    const UnitId truck = sim.units().at(2).id;
    sim.enqueue(
        Order{sim.units().at(1).id, orders::MoveTo{Fixed::from_int(200), Fixed::from_int(kRow)}});
    sim.enqueue(Order{truck, orders::MoveTo{Fixed::from_int(30), Fixed::from_int(kRow + 40)}});
    bool beside = false;
    for (int t = 0; t < 1500 && !beside; ++t) {
        sim.step();
        const Unit& tank = sim.units().at(0);
        const Unit& to = *sim.find(truck);
        ASSERT_TRUE(tank.alive);
        ASSERT_TRUE(to.alive);
        ASSERT_TRUE(tank.posture_leg == PostureLeg::Flee || beside)
            << "it gave the run up before it was with the truck, tick " << t;
        const std::int64_t dx = std::int64_t{tank.x.raw} - to.x.raw;
        const std::int64_t dy = std::int64_t{tank.y.raw} - to.y.raw;
        const std::int64_t reach = std::int64_t{kServiceRepairRadiusTiles} * Fixed::kOne;
        beside = dx * dx + dy * dy <= reach * reach;
    }
    EXPECT_TRUE(beside) << "it went to where the truck had been";
    EXPECT_GT(sim.find(truck)->y.floor_int(), kRow + 10) << "the rig: the truck never left";
}

TEST(ServiceBayFlee, ABayIsPlannedToOnce) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({withdrawing(60), put(UnitKind::Tank, Side::Enemy, 70),
                     put(UnitKind::ServiceBay, Side::Player, 24)});
    ASSERT_TRUE(runs(sim));
    sim.enqueue(
        Order{sim.units().at(1).id, orders::MoveTo{Fixed::from_int(200), Fixed::from_int(kRow)}});
    const Unit started = sim.units().at(0);
    const std::uint32_t plans = sim.route_plans();
    int ticks = 0;
    for (; ticks < 2000 && sim.units().at(0).posture_leg == PostureLeg::Flee; ++ticks) {
        ASSERT_EQ(sim.units().at(0).guard_x.raw, started.guard_x.raw);
        ASSERT_EQ(sim.units().at(0).guard_y.raw, started.guard_y.raw);
        sim.step();
    }
    ASSERT_GT(ticks, 10 * kThinkBeatTicks) << "the rig: too short a run to say";
    // The tank's one plan and the shooter's own, on open level ground: not one a beat.
    EXPECT_LE(sim.route_plans() - plans, 2U) << "over " << ticks << " ticks";
}

TEST(ServiceBayFlee, WhenTheOnlyTruckIsKilledOnTheWayItGoesBackToItsPost) {
    const world::ScopedGround level(testing::level_ground());
    std::vector<Spawn> spawns{withdrawing(60), put(UnitKind::Tank, Side::Enemy, 70),
                              put(UnitKind::ServiceTruck, Side::Player, 20, kRow, 60),
                              put(UnitKind::Factory, Side::Player, 40, kRow + 20),
                              put(UnitKind::Tank, Side::Enemy, 10)};
    Sim sim = build(std::move(spawns));
    const UnitId truck = sim.units().at(2).id;
    ASSERT_TRUE(runs(sim)) << "the rig: the truck must outlive the first hit";
    for (int t = 0; t < 600 && sim.find(truck)->alive; ++t) {
        sim.step();
    }
    ASSERT_FALSE(sim.find(truck)->alive) << "the rig: the truck was to be killed";
    for (int t = 0; t < 2 * kThinkBeatTicks; ++t) {
        sim.step();
    }
    const Unit& tank = sim.units().at(0);
    ASSERT_TRUE(tank.alive);
    EXPECT_EQ(tank.posture_leg, PostureLeg::Return);
    EXPECT_EQ(tank.guard_x.raw, tank.post_x.raw);
    EXPECT_EQ(tank.guard_y.raw, tank.post_y.raw);
}

} // namespace
} // namespace protekt::sim

// --- THE COMMANDERS -----------------------------------------------------------------------------

namespace protekt {
namespace {

[[nodiscard]] sim::UnitView view(std::uint32_t id, sim::UnitKind kind, int x,
                                 std::uint16_t hp = 100) {
    sim::UnitView out{};
    out.id = sim::UnitId{id};
    out.kind = kind;
    out.side = sim::Side::Player;
    out.x = x;
    out.y = 50;
    out.hp = hp;
    return out;
}

} // namespace
} // namespace protekt

namespace protekt::ai {
namespace {

using sim::UnitKind;

[[nodiscard]] Decision decide_among(const std::vector<sim::UnitView>& own) {
    sim::Observation observation{};
    observation.own = own;
    return decide(own.front(), observation, UtilityTuning{});
}

TEST(ServiceBayCommander, AWoundedTankWithdrawsToTheNearestBayOrTruckNeverTheFactory) {
    const sim::UnitView tank = view(1, UnitKind::Tank, 100, 15);
    const sim::UnitView factory = view(2, UnitKind::Factory, 95, 400);
    const Decision bay = decide_among(
        {tank, factory, view(3, UnitKind::ServiceBay, 60), view(4, UnitKind::ServiceTruck, 50)});
    EXPECT_EQ(bay.intent, Intent::Retreat);
    EXPECT_EQ(bay.x, 60);
    const Decision truck = decide_among(
        {tank, factory, view(3, UnitKind::ServiceBay, 50), view(4, UnitKind::ServiceTruck, 60)});
    EXPECT_EQ(truck.intent, Intent::Retreat);
    EXPECT_EQ(truck.x, 60);
    const Decision neither = decide_among({tank, factory});
    EXPECT_EQ(neither.intent, Intent::Retreat);
    EXPECT_EQ(neither.x, 100) << "with nothing that mends it stands: a factory is no destination";
}

TEST(ServiceBayCommander, AHalfMendedTankStaysAtABayOrATruckAndNotAtAFactory) {
    for (const UnitKind kind : {UnitKind::ServiceBay, UnitKind::ServiceTruck}) {
        EXPECT_EQ(decide_among({view(1, UnitKind::Tank, 100, 50), view(2, kind, 95)}).intent,
                  Intent::Retreat)
            << static_cast<int>(kind);
    }
    EXPECT_EQ(
        decide_among({view(1, UnitKind::Tank, 100, 50), view(2, UnitKind::Factory, 95)}).intent,
        Intent::Hold);
}

TEST(ServiceBayCommander, ATruckIsSentToAWoundedTankBesideAFactoryAndNotToOneBesideABay) {
    const auto sent = [](UnitKind building) {
        return decide_among({view(1, UnitKind::ServiceTruck, 90), view(2, building, 70),
                             view(3, UnitKind::Tank, 75, 50)})
            .intent;
    };
    EXPECT_EQ(sent(UnitKind::Factory), Intent::Mend) << "nothing else will mend it there";
    EXPECT_EQ(sent(UnitKind::ServiceBay), Intent::Hold) << "the bay is mending it already";
}

} // namespace
} // namespace protekt::ai

namespace protekt::game {
namespace {

using sim::UnitKind;

/// Where the player's own hands-off care (`Interaction::tend`) sends unit 1, or -1 for nowhere.
[[nodiscard]] int tended_to(Interaction& player, const std::vector<sim::UnitView>& own) {
    sim::Observation observation{};
    observation.own = own;
    player.tend(observation);
    int x = -1;
    for (const sim::Order& order : player.take_orders()) {
        if (const auto* go = std::get_if<sim::orders::MoveTo>(&order.payload)) {
            x = go->x.floor_int();
        }
    }
    return x;
}

TEST(ServiceBayTend, HisWoundedTankGoesToTheNearestBayOrTruckAndNotToTheFactory) {
    const sim::UnitView tank = view(1, UnitKind::Tank, 100, 15);
    const sim::UnitView factory = view(2, UnitKind::Factory, 95, 400);
    Interaction player(sim::UnitId{99});
    EXPECT_EQ(tended_to(player, {tank, factory, view(3, UnitKind::ServiceBay, 60)}), 60);
    EXPECT_EQ(tended_to(player, {tank, factory, view(3, UnitKind::ServiceBay, 60),
                                 view(4, UnitKind::ServiceTruck, 80)}),
              80);
    EXPECT_EQ(tended_to(player, {tank, factory}), -1) << "nothing mends: it keeps fighting";
}

TEST(ServiceBayTend, HalfMendedAndLeftBehindByTheTruckItGoesAfterIt) {
    Interaction player(sim::UnitId{99});
    ASSERT_EQ(
        tended_to(player, {view(1, UnitKind::Tank, 100, 15), view(2, UnitKind::ServiceTruck, 97)}),
        97);
    // In reach, half mended: left alone. Out of reach and holding no order: sent after it. Out of
    // reach and working an order (his, or its own drive): not touched.
    sim::UnitView tank = view(1, UnitKind::Tank, 97, 50);
    EXPECT_EQ(tended_to(player, {tank, view(2, UnitKind::ServiceTruck, 95)}), -1);
    EXPECT_EQ(tended_to(player, {tank, view(2, UnitKind::ServiceTruck, 70)}), 70);
    tank.idle = false;
    EXPECT_EQ(tended_to(player, {tank, view(2, UnitKind::ServiceTruck, 70)}), -1);
}

} // namespace
} // namespace protekt::game

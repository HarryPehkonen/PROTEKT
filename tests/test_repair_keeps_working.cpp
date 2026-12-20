// THE TRUCK KEEPS WORKING (G112). Harri: "If I get one or several to repair a specific asset, once
// it has been repaired, or completely destroyed, the service trucks will go to another asset nearby
// and fix it automatically without being told. That's similar to how scavengers work."
//
// A truck holding a Repair order, its patient whole or gone, picks the NEAREST OTHER hurt friend
// within `kServiceRepairSearchTiles` of itself (squared distance, ties to the lower id) and goes to
// that, and so on until nothing near is hurt, when it idles. A truck with no Repair order does
// nothing of the kind.
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/world.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRowY = 22;
constexpr std::uint16_t kWounded = 1;
constexpr int kCap = 6000; ///< ticks: a full mend is 600, plus the drives

[[nodiscard]] Spawn spawn(UnitKind kind, Side side, int x, std::uint16_t hp = 0, int y = kRowY) {
    Spawn s{};
    s.kind = kind;
    s.side = side;
    s.tile_x = x;
    s.tile_y = y;
    s.hp = hp;
    return s;
}

[[nodiscard]] Sim make(std::vector<Spawn> spawns) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = std::move(spawns);
    scenario.spawns.push_back(spawn(UnitKind::Factory, Side::Enemy, 200, 0, 200)); // far away
    return Sim::create(scenario);
}

[[nodiscard]] bool whole(const Sim& sim, std::size_t i) {
    const Unit& u = sim.units().at(i);
    return u.alive && u.hp >= spec_of(u.kind).hp;
}

[[nodiscard]] Order repair(const Sim& sim, std::size_t truck, std::size_t patient) {
    return Order{sim.units().at(truck).id, orders::Repair{sim.units().at(patient).id}};
}

/// Steps until `done` or the cap; returns whether `done` came true.
template <typename Done> bool run_until(Sim& sim, Done done) {
    for (int t = 0; t < kCap; ++t) {
        if (done()) {
            return true;
        }
        sim.step();
    }
    return done();
}

void run(Sim& sim, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        sim.step();
    }
}

// 0 truck, 1 first patient (3 tiles from it), 2 second patient (8 tiles from the truck: out of its
// 6-tile mending reach, so only a drive can mend it).
[[nodiscard]] Sim two_patients() {
    return make({spawn(UnitKind::ServiceTruck, Side::Player, 106),
                 spawn(UnitKind::Tank, Side::Player, 103, kWounded),
                 spawn(UnitKind::Tank, Side::Player, 114, kWounded)});
}

TEST(RepairKeepsWorking, TheGroundIsOpen) {
    for (int y = kRowY - 3; y <= kRowY + 3; ++y) {
        for (int x = 102; x <= 124; ++x) {
            ASSERT_EQ(world::sample(kSeed, x, y).terrain, world::Terrain::Flat);
        }
    }
}

TEST(RepairKeepsWorking, AHealedPatientIsFollowedByTheNextHurtUnit) {
    Sim sim = two_patients();
    sim.enqueue(repair(sim, 0, 1));
    run(sim, 1);
    EXPECT_EQ(sim.units().at(0).target, sim.units().at(1).id) << "the first patient is his order";
    ASSERT_TRUE(run_until(sim, [&] { return whole(sim, 1); }));
    ASSERT_FALSE(whole(sim, 2)) << "the control: the second is still hurt when the first is done";
    EXPECT_TRUE(run_until(sim, [&] { return whole(sim, 2); })) << "mended with no further order";
}

TEST(RepairKeepsWorking, ADestroyedPatientIsFollowedByTheNextHurtUnit) {
    // A friendly tank is ordered to shoot the first patient (a player may shoot his own).
    Sim sim = make({spawn(UnitKind::ServiceTruck, Side::Player, 106),
                    spawn(UnitKind::Tank, Side::Player, 103, kWounded),
                    spawn(UnitKind::Tank, Side::Player, 114, kWounded),
                    spawn(UnitKind::Tank, Side::Player, 100)});
    sim.enqueue(repair(sim, 0, 1));
    sim.enqueue(Order{sim.units().at(3).id, orders::Attack{sim.units().at(1).id}});
    ASSERT_TRUE(run_until(sim, [&] { return !sim.units().at(1).alive; })) << "the patient is shot";
    ASSERT_TRUE(sim.units().at(2).alive);
    ASSERT_FALSE(whole(sim, 2));
    EXPECT_TRUE(run_until(sim, [&] { return whole(sim, 2); }))
        << "and the truck goes on to the next";
}

TEST(RepairKeepsWorking, ATruckWithNoRepairOrderStaysWhereItIs) {
    Sim sim = two_patients();
    const Fixed x = sim.units().at(0).x;
    const Fixed y = sim.units().at(0).y;
    run(sim, 1500);
    EXPECT_EQ(sim.units().at(0).x, x);
    EXPECT_EQ(sim.units().at(0).y, y);
    EXPECT_EQ(sim.units().at(0).stance, Stance::Idle);
    EXPECT_FALSE(whole(sim, 2)) << "the second patient, out of reach, was left alone";
}

TEST(RepairKeepsWorking, WhenNothingNearIsHurtTheTruckStopsAndIdles) {
    // The second patient is whole, by never having been hurt.
    Sim lone = make({spawn(UnitKind::ServiceTruck, Side::Player, 106),
                     spawn(UnitKind::Tank, Side::Player, 103, kWounded),
                     spawn(UnitKind::Tank, Side::Player, 114)});
    lone.enqueue(repair(lone, 0, 1));
    ASSERT_TRUE(run_until(lone, [&] { return whole(lone, 1); }));
    run(lone, 5);
    const Fixed x = lone.units().at(0).x;
    const Fixed y = lone.units().at(0).y;
    run(lone, 600);
    EXPECT_EQ(lone.units().at(0).stance, Stance::Idle);
    EXPECT_FALSE(lone.units().at(0).target.valid());
    EXPECT_EQ(lone.units().at(0).x, x) << "it does not wander";
    EXPECT_EQ(lone.units().at(0).y, y);
}

TEST(RepairKeepsWorking, TheSearchIsBoundedAndAHurtUnitBeyondItIsLeftAlone) {
    static_assert(kServiceRepairSearchTiles > kServiceRepairRadiusTiles);
    // The second patient is 18 tiles from the truck: past the search, so the truck stays.
    Sim sim = make({spawn(UnitKind::ServiceTruck, Side::Player, 106),
                    spawn(UnitKind::Tank, Side::Player, 103, kWounded),
                    spawn(UnitKind::Tank, Side::Player, 124, kWounded)});
    ASSERT_GT(18, kServiceRepairSearchTiles);
    sim.enqueue(repair(sim, 0, 1));
    ASSERT_TRUE(run_until(sim, [&] { return whole(sim, 1); }));
    run(sim, 900);
    EXPECT_EQ(sim.units().at(0).stance, Stance::Idle);
    EXPECT_EQ(sim.units().at(2).hp, kWounded);
}

TEST(RepairKeepsWorking, TheNearerHurtUnitComesFirstAndATieGoesToTheLowerId) {
    // Truck at 112; the first patient two tiles south of it, in the cone it faces at rest, so the
    // truck need not move. Lower id 2 is the EAST one (120), id 3 the west (104), both 8 tiles
    // off: the tie is the id's, not the geometry's.
    Sim sim = make({spawn(UnitKind::ServiceTruck, Side::Player, 112),
                    spawn(UnitKind::Tank, Side::Player, 112, kWounded, kRowY + 2),
                    spawn(UnitKind::Tank, Side::Player, 120, kWounded),
                    spawn(UnitKind::Tank, Side::Player, 104, kWounded)});
    sim.enqueue(repair(sim, 0, 1));
    ASSERT_TRUE(run_until(sim, [&] { return whole(sim, 1); }));
    const UnitId first = sim.units().at(1).id;
    ASSERT_TRUE(run_until(sim, [&] {
        return sim.units().at(0).target.valid() && sim.units().at(0).target != first;
    }));
    EXPECT_EQ(sim.units().at(0).target, sim.units().at(2).id) << "equal distance: the lower id";

    Sim near = make({spawn(UnitKind::ServiceTruck, Side::Player, 112),
                     spawn(UnitKind::Tank, Side::Player, 112, kWounded, kRowY + 2),
                     spawn(UnitKind::Tank, Side::Player, 102, kWounded),   // 10 away
                     spawn(UnitKind::Tank, Side::Player, 120, kWounded)}); // 8 away
    near.enqueue(repair(near, 0, 1));
    ASSERT_TRUE(run_until(near, [&] { return whole(near, 1); }));
    const UnitId first_near = near.units().at(1).id;
    ASSERT_TRUE(run_until(near, [&] {
        return near.units().at(0).target.valid() && near.units().at(0).target != first_near;
    }));
    EXPECT_EQ(near.units().at(0).target, near.units().at(3).id) << "the nearer, not the lower id";
}

// A factory's spawn tile is its corner: its centre is four tiles east, so 112 is 10 tiles off.
TEST(RepairKeepsWorking, ABuildingIsAPatientToo) {
    Sim sim = make({spawn(UnitKind::ServiceTruck, Side::Player, 106),
                    spawn(UnitKind::Tank, Side::Player, 103, kWounded),
                    spawn(UnitKind::Factory, Side::Player, 112, kWounded)});
    sim.enqueue(repair(sim, 0, 1));
    ASSERT_TRUE(run_until(sim, [&] { return whole(sim, 1); }));
    ASSERT_FALSE(whole(sim, 2));
    EXPECT_TRUE(run_until(sim, [&] { return whole(sim, 2); }));
}

TEST(RepairKeepsWorking, TwoTrucksSentTogetherGoOnTogetherToTheSamePatient) {
    Sim sim = make({spawn(UnitKind::ServiceTruck, Side::Player, 106),
                    spawn(UnitKind::ServiceTruck, Side::Player, 107),
                    spawn(UnitKind::Tank, Side::Player, 103, kWounded),
                    spawn(UnitKind::Tank, Side::Player, 114, kWounded)});
    sim.enqueue(repair(sim, 0, 2));
    sim.enqueue(repair(sim, 1, 2));
    ASSERT_TRUE(run_until(sim, [&] { return whole(sim, 2); }));
    ASSERT_TRUE(run_until(sim, [&] { return sim.units().at(0).target == sim.units().at(3).id; }));
    EXPECT_EQ(sim.units().at(1).target, sim.units().at(3).id) << "both on the one: mending adds";
    EXPECT_TRUE(run_until(sim, [&] { return whole(sim, 3); }));
}

} // namespace
} // namespace protekt::sim

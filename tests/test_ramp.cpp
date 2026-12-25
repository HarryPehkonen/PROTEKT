#include "level_ground.hpp"
#include "protekt/game/player.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/world/ground.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

/// A DRIVEN VEHICLE ACCELERATES (G154). His words: "It's only when driving a vehicle. All vehicles!
/// I suppose the heavier, the slower the acceleration ... Mortar bikes should accelerate quickly!"
///
/// Until G154 a helm step was at the kind's whole `max_speed` from the first tick to the last.
/// Every case here drives through the real helm (`game::PlayerCommander`), on level open ground,
/// and measures what the hull DID: its displacement, tick by tick.
namespace protekt {
namespace {

using sim::Order;
using sim::Side;
using sim::Sim;
using sim::UnitId;
using sim::UnitKind;

[[nodiscard]] Sim alone(UnitKind kind) {
    sim::Scenario scenario;
    scenario.seed = 42;
    sim::Spawn spawn;
    spawn.kind = kind;
    spawn.side = Side::Player;
    spawn.tile_x = 120;
    spawn.tile_y = 120;
    scenario.spawns.push_back(spawn);
    return Sim::create(scenario);
}

/// One vehicle of `kind`, the player at its helm, pointing along +y.
struct Drive {
    Sim sim;
    UnitId id;
    game::PlayerCommander player;
    game::InputState input{};

    explicit Drive(UnitKind kind) : sim(alone(kind)), id(sim.units().front().id) {
        sim.enqueue(Order{id, sim::orders::TakeControl{}});
    }
    struct Moved {
        std::int64_t dx{};
        std::int64_t dy{};
        [[nodiscard]] double length() const {
            return std::hypot(static_cast<double>(dx), static_cast<double>(dy));
        }
    };
    /// One tick of the helm; how far the hull went, raw.
    Moved tick(float throttle, float turn = 0.0F) {
        input.throttle = throttle;
        input.turn = turn;
        player.set_input(input);
        std::vector<Order> orders;
        player.think(id, sim::observe(sim, Side::Player), orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        const sim::Unit before = *sim.find(id);
        sim.step();
        const sim::Unit& after = *sim.find(id);
        return Moved{static_cast<std::int64_t>(after.x.raw) - before.x.raw,
                     static_cast<std::int64_t>(after.y.raw) - before.y.raw};
    }
    void hold(float throttle, int ticks) {
        for (int t = 0; t < ticks; ++t) {
            (void)tick(throttle);
        }
    }
    /// Ticks of W until the hull covers its whole `max_speed` in one; 0 when it never does.
    [[nodiscard]] int ticks_to_top() {
        const std::int64_t top = sim::spec_of(sim.find(id)->kind).max_speed.raw;
        for (int t = 1; t <= 200; ++t) {
            if (tick(1.0F).dy >= top) {
                return t;
            }
        }
        return 0;
    }
};

[[nodiscard]] std::vector<UnitKind> drivable_kinds() {
    std::vector<UnitKind> kinds;
    for (int k = 0; k < sim::kUnitKindCount; ++k) {
        const auto kind = static_cast<UnitKind>(k);
        if (sim::spec_of(kind).max_speed.raw > 0) {
            kinds.push_back(kind);
        }
    }
    return kinds;
}

constexpr std::int64_t kTankTop = sim::kTankSpeedRaw;

TEST(Ramp, ADrivenTankTakesMoreThanOneTickToReachItsTopSpeed) {
    const world::ScopedGround level(testing::level_ground());
    Drive tank(UnitKind::Tank);
    const std::int64_t first = tank.tick(1.0F).dy;
    EXPECT_GT(first, 0) << "the key was held and the tank did not stir";
    EXPECT_LT(first, kTankTop / 10) << "the first tick was already near full speed: a snap";
    std::int64_t last = first;
    for (int t = 2; t <= 30; ++t) {
        const std::int64_t now = tank.tick(1.0F).dy;
        EXPECT_GT(now, last) << "tick " << t << ": it stopped gathering speed";
        EXPECT_LE(now, kTankTop) << "tick " << t << ": past its top speed";
        last = now;
    }
    EXPECT_EQ(last, kTankTop) << "a second of W is the tank's top speed, and that has not changed";
    EXPECT_EQ(tank.tick(1.0F).dy, kTankTop) << "and held there";
}

/// EVERY kind that drives reaches ITS OWN `max_speed`, on the tick the table names.
TEST(Ramp, EveryVehicleReachesItsTopSpeedOnTheTickItsRowNames) {
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : drivable_kinds()) {
        Drive drive(kind);
        EXPECT_GT(sim::ticks_to_top_speed(kind), 1) << sim::spec_of(kind).name;
        if (sim::is_turret(kind)) {
            drive.hold(1.0F, sim::kUnmountTicks); // it is spawned mounted: the gun comes down first
        }
        EXPECT_EQ(drive.ticks_to_top(), sim::ticks_to_top_speed(kind)) << sim::spec_of(kind).name;
    }
}

/// His two named kinds and the reference between them, in ticks he can count: a bike in about a
/// quarter of a second, a tank in one, a walker in two.
TEST(Ramp, TheMortarBikeIsQuickAndTheWalkerIsNot) {
    const world::ScopedGround level(testing::level_ground());
    const int bike = Drive(UnitKind::MortarBike).ticks_to_top();
    const int tank = Drive(UnitKind::Tank).ticks_to_top();
    const int walker = Drive(UnitKind::Walker).ticks_to_top();
    EXPECT_EQ(bike, 8);
    EXPECT_EQ(tank, 30);
    EXPECT_EQ(walker, 60);
    for (const UnitKind kind : drivable_kinds()) {
        if (kind != UnitKind::MortarBike) {
            EXPECT_GT(Drive(kind).ticks_to_top(), bike) << sim::spec_of(kind).name;
        }
    }
}

TEST(Ramp, LettingGoCoastsDownAndThenStands) {
    const world::ScopedGround level(testing::level_ground());
    Drive tank(UnitKind::Tank);
    tank.hold(1.0F, 40);
    std::int64_t last = kTankTop;
    int coasted = 0;
    while (coasted < 100) {
        const std::int64_t now = tank.tick(0.0F).dy;
        if (now == 0) {
            break;
        }
        ++coasted;
        EXPECT_LT(now, last) << "tick " << coasted << " after letting go: it did not slow";
        last = now;
    }
    EXPECT_EQ(coasted, 29) << "a second to come to rest: neither a dead stop nor a runaway";
    for (int t = 0; t < 30; ++t) {
        EXPECT_EQ(tank.tick(0.0F).length(), 0.0) << "at rest it stays at rest";
    }
}

/// THE CREEP: a tap is a sliver of a step, not a step at top speed for every press.
TEST(Ramp, AOneTickTapMovesLessThanOneTickAtTopSpeed) {
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : drivable_kinds()) {
        if (sim::is_turret(kind)) {
            continue; // mounted: a tap is not long enough to bring its gun down
        }
        Drive drive(kind);
        std::int64_t crept = drive.tick(1.0F).dy;
        for (int t = 0; t < 60; ++t) {
            crept += drive.tick(0.0F).dy;
        }
        EXPECT_GT(crept, 0) << sim::spec_of(kind).name << ": the tap did nothing";
        EXPECT_LT(crept, sim::spec_of(kind).max_speed.raw / 2) << sim::spec_of(kind).name;
    }
}

TEST(Ramp, ReverseRampsTheSameWay) {
    const world::ScopedGround level(testing::level_ground());
    Drive ahead(UnitKind::Tank);
    Drive back(UnitKind::Tank);
    for (int t = 0; t < 40; ++t) {
        EXPECT_NEAR(static_cast<double>(ahead.tick(1.0F).dy),
                    static_cast<double>(-back.tick(-1.0F).dy), 1.0)
            << "tick " << t;
    }
}

/// S at full speed ahead slows the tank through rest and only then backs it up.
TEST(Ramp, SAtSpeedBrakesThroughRestAndNeverFlipsTheHullsWay) {
    const world::ScopedGround level(testing::level_ground());
    Drive tank(UnitKind::Tank);
    tank.hold(1.0F, 40);
    std::int64_t last = kTankTop;
    int braking = 0;
    for (int t = 0; t < 60; ++t) {
        const std::int64_t now = tank.tick(-1.0F).dy;
        EXPECT_LT(std::abs(now - last), kTankTop / 10) << "tick " << t << ": a jump in speed";
        braking += now > 0 ? 1 : 0;
        last = now;
    }
    EXPECT_GT(braking, 5) << "it stopped dead";
    EXPECT_LT(braking, 20) << "S is no quicker than letting go";
    EXPECT_EQ(last, -kTankTop) << "and it backs up at the top speed it always had";
}

/// Turning does not cost a tank its speed, or change which way "ahead" is: it goes where the hull
/// points, driving and coasting alike.
TEST(Ramp, ATurnKeepsTheSpeedAndTheHullGoesWhereItPoints) {
    const world::ScopedGround level(testing::level_ground());
    Drive tank(UnitKind::Tank);
    tank.hold(1.0F, 40);
    for (int t = 0; t < 60; ++t) {
        EXPECT_NEAR(tank.tick(1.0F, 1.0F).length(), static_cast<double>(kTankTop), 4.0)
            << "turning tick " << t;
    }
    for (int t = 0; t < 20; ++t) {
        const Drive::Moved moved = tank.tick(0.0F, 1.0F);
        const double way = std::atan2(static_cast<double>(moved.dx), static_cast<double>(moved.dy));
        EXPECT_NEAR(std::remainder(way - tank.player.heading(), 2.0 * 3.14159265358979), 0.0, 0.01)
            << "coasting tick " << t << ": it slid off its own heading";
    }
}

/// A wall takes the speed: a tank held against one has no way on, so S backs it off at once and
/// from rest, with no stored W to brake away first. (Hemmed in on one tile, so the mover has no way
/// round the wall to take instead.)
TEST(Ramp, AWallTakesTheSpeed) {
    world::MapGround walled = testing::level_ground();
    for (int y = 119; y <= 121; ++y) {
        for (int x = 119; x <= 121; ++x) {
            if (x != 120 || y != 120) {
                walled.tiles.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    .terrain
                    = world::Terrain::Crater;
            }
        }
    }
    const world::ScopedGround guard(std::move(walled));
    Drive tank(UnitKind::Tank);
    tank.hold(1.0F, 120);
    ASSERT_EQ(tank.tick(1.0F).length(), 0.0) << "it is not against the wall";
    const std::int64_t off = tank.tick(-1.0F).dy;
    EXPECT_LT(off, 0) << "it was still working off speed it did not have";
    EXPECT_GT(off, -kTankTop / 10) << "it left the wall at speed";
}

/// A climb takes the speed too: up a face of 32 a tile the slope leaves a tank an eighth of its top
/// speed, and that is all it has when the key is let go -- it does not climb on for a second on a
/// speed it never made. (Then the slope has it, and it rolls back: test_gravity.cpp.)
TEST(Ramp, AClimbLeavesOnlyTheSpeedTheTankIsMaking) {
    world::MapGround hill = testing::level_ground();
    for (int y = 0; y < 256; ++y) {
        for (int x = 0; x < 256; ++x) {
            hill.tiles.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x)).height
                = static_cast<std::int16_t>(32 * (y - 100));
        }
    }
    const world::ScopedGround guard(std::move(hill));
    Drive tank(UnitKind::Tank);
    tank.hold(1.0F, 40);
    const std::int64_t climbing = tank.tick(1.0F).dy;
    ASSERT_GT(climbing, 0);
    ASSERT_LT(climbing, kTankTop / 5) << "the fixture is no climb";
    int on = 0;
    while (on < 60 && tank.tick(0.0F).dy > 0) {
        ++on;
    }
    EXPECT_LE(on, 4) << "it climbed on, on speed it never had";
}

/// Taking the helm of a hull already under way keeps its way on: it is not stopped dead.
TEST(Ramp, TakingTheHelmOfAMovingTankKeepsItsWayOn) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = alone(UnitKind::Tank);
    const UnitId id = sim.units().front().id;
    sim.enqueue(
        Order{id, sim::orders::MoveTo{sim::Fixed::from_int(120), sim::Fixed::from_int(180)}});
    for (int t = 0; t < 10; ++t) {
        sim.step();
    }
    const std::int32_t before = sim.find(id)->y.raw;
    sim.enqueue(Order{id, sim::orders::TakeControl{}});
    sim.enqueue(Order{id, sim::orders::Stop{}});
    sim.step();
    const std::int64_t moved = static_cast<std::int64_t>(sim.find(id)->y.raw) - before;
    EXPECT_GT(moved, kTankTop * 9 / 10);
    EXPECT_LT(moved, kTankTop);
}

/// ONLY THE HELM. The same tank, the same order, nobody at the wheel: full speed on its first tick
/// and on every one after, and a dead stop when told to, exactly as before.
TEST(Ramp, AUnitNobodyDrivesMovesAsItDid) {
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::MortarBike, UnitKind::Recycler}) {
        Sim sim = alone(kind);
        const UnitId id = sim.units().front().id;
        const std::int64_t top = sim::spec_of(kind).max_speed.raw;
        sim.enqueue(
            Order{id, sim::orders::MoveTo{sim::Fixed::from_int(120), sim::Fixed::from_int(160)}});
        for (int t = 0; t < 30; ++t) {
            const sim::Unit was = *sim.find(id);
            sim.step();
            const sim::Unit& is = *sim.find(id);
            EXPECT_NEAR(std::hypot(static_cast<double>(is.x.raw - was.x.raw),
                                   static_cast<double>(is.y.raw - was.y.raw)),
                        static_cast<double>(top), 2.0)
                << sim::spec_of(kind).name << " tick " << t;
        }
        sim.enqueue(Order{id, sim::orders::Stop{}});
        const std::int32_t stopped = sim.find(id)->y.raw;
        sim.step();
        EXPECT_EQ(sim.find(id)->y.raw, stopped) << sim::spec_of(kind).name;
    }
}

} // namespace
} // namespace protekt

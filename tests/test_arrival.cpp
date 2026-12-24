#include "level_ground.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <iostream>
#include <utility>
#include <vector>

/// SLICE G145: ARRIVAL IS FINAL. Harri: "I directed several assets to a nav point.  Most of them
/// are there now, but many of them are very restless, assumedly because they can't quite reach the
/// exact location of the nav point.  I think they should be happy."
///
/// A MoveTo ends when the unit is inside the arrival radius, or as near as the crowd already
/// settled there lets it come: Idle, no route, no goal, nothing planned again. The orders that need
/// an exact spot (Fetch, Deploy, Recycle, Repair) keep their own endings, asserted here one by one.
/// All of it on level ground: the subject is the order, not the slope.
namespace protekt::sim {
namespace {

constexpr int kGoalX = 77; // his nav point: tile (77, 223)
constexpr int kGoalY = 223;
/// Twenty units starting 14 tiles out are all settled by then (his turrets crawl a tile in twenty
/// ticks: 280 ticks of driving, and the way round the ones already there).
constexpr int kCrowdBound = 900;

[[nodiscard]] Spawn spawn(UnitKind kind, int x, int y, Side side = Side::Player) {
    Spawn s{};
    s.kind = kind;
    s.side = side;
    s.tile_x = x;
    s.tile_y = y;
    return s;
}

/// `mine`, and an enemy factory (unarmed) far away so that the battle has two sides.
[[nodiscard]] Scenario battle_of(std::vector<Spawn> mine) {
    Scenario scenario{};
    scenario.seed = 0;
    scenario.spawns = std::move(mine);
    scenario.spawns.push_back(spawn(UnitKind::Factory, 200, 60, Side::Enemy));
    return scenario;
}

[[nodiscard]] Order move_to(UnitId id, int x, int y) {
    return Order{id, orders::MoveTo{Fixed::from_int(x), Fixed::from_int(y)}};
}

[[nodiscard]] std::int64_t gap2(const Unit& u, Fixed x, Fixed y) {
    const std::int64_t dx = std::int64_t{u.x.raw} - x.raw;
    const std::int64_t dy = std::int64_t{u.y.raw} - y.raw;
    return (dx * dx) + (dy * dy);
}

[[nodiscard]] bool inside(const Unit& u, int x, int y) {
    return gap2(u, Fixed::from_int(x), Fixed::from_int(y))
           < std::int64_t{kArriveRadiusRaw} * kArriveRadiusRaw;
}

/// Done: no order, no route, no goal, no velocity.
[[nodiscard]] bool at_rest(const Unit& u) {
    return u.stance == Stance::Idle && !u.route.has_goal && u.route.count == 0 && u.vx.raw == 0
           && u.vy.raw == 0;
}

void run(Sim& sim, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        sim.step();
    }
}

constexpr std::uint32_t kCrowd = 20;

/// The dump's shape: twenty turrets and scavengers (the two kinds whose speeds he recorded, 0.05
/// and 0.15), coming in from four sides, all sent to the one tile.
[[nodiscard]] Sim crowd() {
    std::vector<Spawn> mine;
    for (int i = 0; i < static_cast<int>(kCrowd); ++i) {
        const int across = ((i / 4) * 2) - 4;
        const UnitKind kind = (i / 2) % 2 == 0 ? UnitKind::Turret : UnitKind::Scavenger;
        switch (i % 4) {
        case 0:
            mine.push_back(spawn(kind, kGoalX - 14, kGoalY + across));
            break;
        case 1:
            mine.push_back(spawn(kind, kGoalX + 14, kGoalY + across));
            break;
        case 2:
            mine.push_back(spawn(kind, kGoalX + across, kGoalY - 14));
            break;
        default:
            mine.push_back(spawn(kind, kGoalX + across, kGoalY + 14));
            break;
        }
    }
    return Sim::create(battle_of(std::move(mine)));
}

void send_crowd(Sim& sim) {
    for (std::uint32_t id = 1; id <= kCrowd; ++id) {
        sim.enqueue(move_to(UnitId{id}, kGoalX, kGoalY));
    }
}

[[nodiscard]] int crowd_at_rest(const Sim& sim) {
    int settled = 0;
    for (std::uint32_t id = 1; id <= kCrowd; ++id) {
        settled += at_rest(*sim.find(UnitId{id})) ? 1 : 0;
    }
    return settled;
}

} // namespace

// ------------------------------------------------------------------------------- the move's end

TEST(Arrival, AUnitInsideTheRadiusIsIdleWithNoRouteAndStaysThere) {
    const world::ScopedGround guard(testing::level_ground());
    Sim sim = Sim::create(battle_of({spawn(UnitKind::Tank, 60, 223)}));
    sim.enqueue(move_to(UnitId{1}, kGoalX, kGoalY));
    int ticks = 0;
    while (!inside(*sim.find(UnitId{1}), kGoalX, kGoalY) && ticks < 400) {
        sim.step();
        ++ticks;
    }
    ASSERT_LT(ticks, 400) << "it never got there: the setup is wrong";
    sim.step(); // the tick that finds it inside
    const Unit there = *sim.find(UnitId{1});
    EXPECT_TRUE(at_rest(there)) << "stance " << static_cast<int>(there.stance);
    const std::uint32_t plans = sim.route_plans();
    for (int tick = 0; tick < 1000; ++tick) {
        sim.step();
        const Unit& now = *sim.find(UnitId{1});
        ASSERT_TRUE(at_rest(now)) << "tick " << tick;
        ASSERT_EQ(now.x.raw, there.x.raw) << "tick " << tick;
        ASSERT_EQ(now.y.raw, there.y.raw) << "tick " << tick;
    }
    EXPECT_EQ(sim.route_plans(), plans) << "it planned again after it had arrived";
}

TEST(Arrival, AUnitStillOutsideTheRadiusIsStillOnItsWay) {
    const world::ScopedGround guard(testing::level_ground());
    Sim sim = Sim::create(battle_of({spawn(UnitKind::Tank, 60, 223)}));
    sim.enqueue(move_to(UnitId{1}, kGoalX, kGoalY));
    int outside = 0;
    for (; outside < 400; ++outside) {
        const std::int64_t before
            = gap2(*sim.find(UnitId{1}), Fixed::from_int(kGoalX), Fixed::from_int(kGoalY));
        sim.step();
        const Unit& u = *sim.find(UnitId{1});
        if (inside(u, kGoalX, kGoalY)) {
            break;
        }
        ASSERT_EQ(u.stance, Stance::MoveTo) << "tick " << outside << ": stopped short";
        ASSERT_TRUE(u.route.has_goal) << "tick " << outside;
        ASSERT_LT(gap2(u, Fixed::from_int(kGoalX), Fixed::from_int(kGoalY)), before)
            << "tick " << outside << ": it did not come nearer";
    }
    EXPECT_GT(outside, 60) << "sixteen tiles at a fifth of a tile a tick";
    EXPECT_LT(outside, 400);
}

TEST(Arrival, TwentyUnitsSentToOneTileAllEndIdleAndNoneOfThemMovesAgain) {
    const world::ScopedGround guard(testing::level_ground());
    Sim sim = crowd();
    send_crowd(sim);
    sim.step(); // the orders are taken: nobody is at rest from here until it is done
    int ticks = 1;
    while (crowd_at_rest(sim) < static_cast<int>(kCrowd) && ticks < kCrowdBound) {
        sim.step();
        ++ticks;
    }
    EXPECT_EQ(crowd_at_rest(sim), static_cast<int>(kCrowd)) << "after " << ticks << " ticks";

    std::vector<std::pair<std::int32_t, std::int32_t>> stood;
    for (std::uint32_t id = 1; id <= kCrowd; ++id) {
        const Unit& u = *sim.find(UnitId{id});
        stood.emplace_back(u.x.raw, u.y.raw);
        const std::int64_t near = std::int64_t{5} * Fixed::kOne;
        EXPECT_LT(gap2(u, Fixed::from_int(kGoalX), Fixed::from_int(kGoalY)), near * near)
            << "unit " << id << " stopped nowhere near the spot";
        EXPECT_EQ(u.route.failure, RouteFailure::None) << "unit " << id << " was refused, not done";
    }
    const std::uint32_t plans = sim.route_plans();
    int moved = 0;
    const auto from = std::chrono::steady_clock::now();
    for (int tick = 0; tick < 1000; ++tick) {
        sim.step();
        for (std::uint32_t id = 1; id <= kCrowd; ++id) {
            const Unit& u = *sim.find(UnitId{id});
            const std::pair<std::int32_t, std::int32_t> now{u.x.raw, u.y.raw};
            moved += now == stood.at(id - 1) ? 0 : 1;
            stood.at(id - 1) = now;
        }
    }
    const std::chrono::duration<double, std::micro> spent = std::chrono::steady_clock::now() - from;
    std::cout << "[ INFO ] twenty to one tile: all done after " << ticks << " ticks; then "
              << moved / 1000.0 << " units moving a tick, " << sim.route_plans() - plans
              << " plans in 1000 ticks, " << spent.count() / 1000.0 << " us a tick\n";
    EXPECT_EQ(moved, 0) << "unit-ticks of milling after the crowd had settled";
    EXPECT_EQ(sim.route_plans(), plans) << "somebody is still planning";
}

TEST(Arrival, TheSameOrderGivenAgainToASettledCrowdMovesNobodyAndPlansNothing) {
    // A commander that repeats itself (a tank sent home is told so every frame) must not buy a plan
    // with every repeat, nor set the settled crowd going again.
    const world::ScopedGround guard(testing::level_ground());
    Sim sim = crowd();
    send_crowd(sim);
    run(sim, kCrowdBound);
    ASSERT_EQ(crowd_at_rest(sim), static_cast<int>(kCrowd));
    std::vector<std::pair<std::int32_t, std::int32_t>> stood;
    for (std::uint32_t id = 1; id <= kCrowd; ++id) {
        stood.emplace_back(sim.find(UnitId{id})->x.raw, sim.find(UnitId{id})->y.raw);
    }
    const std::uint32_t plans = sim.route_plans();
    for (int tick = 0; tick < 100; ++tick) {
        send_crowd(sim);
        sim.step();
        ASSERT_EQ(crowd_at_rest(sim), static_cast<int>(kCrowd)) << "tick " << tick;
    }
    EXPECT_EQ(sim.route_plans(), plans);
    for (std::uint32_t id = 1; id <= kCrowd; ++id) {
        EXPECT_EQ(sim.find(UnitId{id})->x.raw, stood.at(id - 1).first) << "unit " << id;
        EXPECT_EQ(sim.find(UnitId{id})->y.raw, stood.at(id - 1).second) << "unit " << id;
    }
    // ... and an order to go somewhere ELSE is obeyed as ever.
    sim.enqueue(move_to(UnitId{3}, kGoalX + 20, kGoalY));
    sim.step();
    EXPECT_EQ(sim.find(UnitId{3})->stance, Stance::MoveTo);
}

TEST(Arrival, AFriendParkedOnTheWayIsNotTheCrowdAtTheEndOfIt) {
    // The crowd's edge is the edge of units settled on the SAME tile. A parked friend half way is
    // gone round, as ever.
    const world::ScopedGround guard(testing::level_ground());
    Sim sim
        = Sim::create(battle_of({spawn(UnitKind::Tank, 60, 223), spawn(UnitKind::Tank, 68, 223)}));
    sim.enqueue(move_to(UnitId{1}, kGoalX, kGoalY));
    run(sim, 300);
    EXPECT_TRUE(inside(*sim.find(UnitId{1}), kGoalX, kGoalY));
    EXPECT_TRUE(at_rest(*sim.find(UnitId{1})));
}

TEST(Arrival, TheHelmIsNotAnOrderThatEnds) {
    // The driven unit's MoveTo is the player's heading, re-stated every frame.
    const world::ScopedGround guard(testing::level_ground());
    Sim sim = Sim::create(battle_of({spawn(UnitKind::Tank, kGoalX, kGoalY)}));
    sim.enqueue(Order{UnitId{1}, orders::TakeControl{}});
    sim.enqueue(move_to(UnitId{1}, kGoalX, kGoalY));
    run(sim, 10);
    EXPECT_EQ(sim.find(UnitId{1})->stance, Stance::MoveTo);
}

// ------------------------------------------------- the orders that need an exact spot: unchanged

TEST(Arrival, ADeployStillEndsDeployed) {
    const world::ScopedGround guard(testing::level_ground());
    Sim sim = Sim::create(battle_of({spawn(UnitKind::Turret, 70, 223)}));
    sim.enqueue(Order{UnitId{1}, orders::Deploy{kGoalX, kGoalY}});
    int ticks = 0;
    while (sim.find(UnitId{1})->kind == UnitKind::Turret && ticks < 1000) {
        ASSERT_TRUE(ticks == 0 || sim.find(UnitId{1})->stance == Stance::Deploy)
            << "tick " << ticks << ": the order ended before the gun was up";
        sim.step();
        ++ticks;
    }
    const Unit& gun = *sim.find(UnitId{1});
    EXPECT_EQ(gun.kind, UnitKind::DeployedTurret);
    EXPECT_LT(gap2(gun, gun.guard_x, gun.guard_y),
              std::int64_t{kArriveRadiusRaw} * kArriveRadiusRaw);
}

TEST(Arrival, AFetchStillGoesAllTheWayToItsPileAndTakesIt) {
    const world::ScopedGround guard(testing::level_ground());
    Scenario scenario = battle_of({spawn(UnitKind::Scavenger, 60, 223)});
    ScrapPile pile{};
    pile.x = 70;
    pile.y = 223;
    pile.count = 1;
    scenario.piles = {pile};
    Sim sim = Sim::create(scenario);
    ASSERT_EQ(sim.scraps().size(), 1U);
    const Scrap piece = sim.scraps().front();
    const int banked = sim.ore(Side::Player);
    bool fetched = false;
    int ticks = 0;
    for (; ticks < 1000 && !sim.scraps().empty(); ++ticks) {
        const bool fetching = sim.find(UnitId{1})->stance == Stance::Fetch;
        ASSERT_TRUE(fetching || !fetched) << "tick " << ticks << ": it gave the pile up";
        fetched = fetching;
        sim.step();
    }
    ASSERT_TRUE(fetched);
    const Unit& scavenger = *sim.find(UnitId{1});
    EXPECT_TRUE(sim.scraps().empty()) << "the piece is still lying there";
    EXPECT_EQ(sim.ore(Side::Player), banked + 1);
    EXPECT_EQ(scavenger.stance, Stance::Idle);
    EXPECT_LE(gap2(scavenger, piece.x, piece.y),
              std::int64_t{kScavengeCollectRadiusRaw} * kScavengeCollectRadiusRaw);
}

TEST(Arrival, ARecycleStillEndsConsumedAtTheRecycler) {
    const world::ScopedGround guard(testing::level_ground());
    Sim sim = Sim::create(
        battle_of({spawn(UnitKind::Tank, 60, 223), spawn(UnitKind::Recycler, 74, 223)}));
    sim.enqueue(Order{UnitId{1}, orders::Recycle{UnitId{2}}});
    int ticks = 0;
    while (sim.find(UnitId{1})->alive && ticks < 1000) {
        ASSERT_TRUE(ticks == 0 || sim.find(UnitId{1})->stance == Stance::Recycle)
            << "tick " << ticks << ": it stood down short of the recycler";
        sim.step();
        ++ticks;
    }
    EXPECT_FALSE(sim.find(UnitId{1})->alive);
    EXPECT_GT(sim.ore(Side::Player), 0);
}

TEST(Arrival, ARepairStillHoldsAtItsPatientUntilThePatientIsWhole) {
    const world::ScopedGround guard(testing::level_ground());
    Spawn patient = spawn(UnitKind::Tank, 74, 223);
    patient.hp = 60;
    Sim sim = Sim::create(battle_of({patient, spawn(UnitKind::ServiceTruck, 60, 223)}));
    sim.enqueue(Order{UnitId{2}, orders::Repair{UnitId{1}}});
    const std::uint16_t whole = profile(UnitKind::Tank).hp;
    ASSERT_LT(sim.find(UnitId{1})->hp, whole);
    int ticks = 0;
    while (sim.find(UnitId{1})->hp < whole && ticks < 5000) {
        ASSERT_TRUE(ticks == 0 || sim.find(UnitId{2})->stance == Stance::Repair)
            << "tick " << ticks << ": the truck stood down with the patient still hurt";
        sim.step();
        ++ticks;
    }
    EXPECT_EQ(sim.find(UnitId{1})->hp, whole);
    run(sim, 2);
    EXPECT_EQ(sim.find(UnitId{2})->stance, Stance::Idle);
    const std::int64_t hold = std::int64_t{kServiceRepairApproachTiles} * Fixed::kOne;
    EXPECT_LE(gap2(*sim.find(UnitId{2}), sim.find(UnitId{1})->x, sim.find(UnitId{1})->y),
              hold * hold);
}

} // namespace protekt::sim

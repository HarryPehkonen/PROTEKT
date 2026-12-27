// G173: A CONSTRUCTOR OR A RECYCLER RUNS AWAY FROM THE ENEMY, NOT TOWARDS A BUILDING.
//
// Harri: "The constructor and recycler can either flee or withdraw, or stand. They may either need
// to stay where I told them to go, or run away to "safety", meaning away from the enemy or
// whatever." Away from the nearest hostile on its own radar, at most `kSafetyTiles`; the base may
// be where the danger came from. His acceptance: he shoots at an idle enemy constructor from
// between it and its base, and it runs the other way, then comes back to its spot. One test per
// rule, on level ground.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr int kSpot = 60; ///< where the unit under fire stands
constexpr int kRow = 128;
constexpr int kGun = 52;    ///< the hostile, eight tiles west of it, inside a tank's reach of 12
constexpr int kSafety = 20; ///< how far it runs, at most: the brief's own number
constexpr std::array<UnitKind, 2> kRunners{UnitKind::Constructor, UnitKind::Recycler};

[[nodiscard]] world::MapGround walled(const std::vector<std::pair<int, int>>& solid) {
    world::MapGround ground = testing::level_ground();
    for (const auto& [x, y] : solid) {
        ground.solid.at((static_cast<std::size_t>(y) * 256U) + static_cast<std::size_t>(x)) = 1;
    }
    return ground;
}

/// Three tiles of wall across the way east, three tiles behind the unit.
[[nodiscard]] std::vector<std::pair<int, int>> wall_behind() {
    return {{kSpot + 3, kRow - 1}, {kSpot + 3, kRow}, {kSpot + 3, kRow + 1}};
}

/// Unit 0 at `kSpot`, unit 1 its side's service bay to the west, unit 2 a hostile tank between the
/// two of them; then whatever a test adds.
struct Rig {
    Sim sim;

    explicit Rig(UnitKind kind, int gun = kGun, const std::vector<Spawn>& more = {}) {
        Scenario scenario{};
        scenario.seed = 42;
        scenario.store_capacity = 1000;
        scenario.start_ore = 1000;
        scenario.spawns = {Spawn{kind, Side::Player, kSpot, kRow},
                           Spawn{UnitKind::ServiceBay, Side::Player, 16, kRow - 4},
                           Spawn{UnitKind::Tank, Side::Enemy, gun, kRow}};
        scenario.spawns.insert(scenario.spawns.end(), more.begin(), more.end());
        sim = Sim::create(scenario);
    }

    [[nodiscard]] const Unit& unit(std::size_t index = 0) const { return sim.units().at(index); }

    void order(std::size_t index, const OrderPayload& payload) {
        sim.enqueue(Order{unit(index).id, payload});
    }
    void send(std::size_t index, int x, int y = kRow) {
        order(index, orders::MoveTo{Fixed::from_int(x), Fixed::from_int(y)});
    }
    void run(int ticks) {
        for (int t = 0; t < ticks; ++t) {
            sim.step();
        }
    }
    [[nodiscard]] bool step_and_see_hit() {
        sim.step();
        return std::any_of(sim.impacts().begin(), sim.impacts().end(),
                           [this](const Impact& hit) { return hit.victim == unit().id; });
    }
    /// Steps until unit 0 is on the run; false when it never is.
    [[nodiscard]] bool until_it_runs(int ticks = 900) {
        for (int t = 0; t < ticks && unit().posture_leg != PostureLeg::Flee; ++t) {
            sim.step();
        }
        return unit().posture_leg == PostureLeg::Flee;
    }
};

[[nodiscard]] double tiles(Fixed at) { return static_cast<double>(at.raw) / Fixed::kOne; }

[[nodiscard]] double apart(const Unit& a, const Unit& b) {
    return std::hypot(tiles(a.x) - tiles(b.x), tiles(a.y) - tiles(b.y));
}

/// The way unit 0 is running, from `kSpot`, in degrees: 0 is east (straight away from the gun), and
/// left of that way is positive.
[[nodiscard]] double bearing(const Unit& unit) {
    constexpr double kDegrees = 57.29577951308232;
    return std::atan2(tiles(unit.guard_y) - kRow, tiles(unit.guard_x) - kSpot) * kDegrees;
}

TEST(RunToSafety, AwayFromTheGunThatStandsBetweenItAndItsBay) {
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : kRunners) {
        SCOPED_TRACE(std::string{spec_of(kind).name});
        Rig rig(kind);
        const double before = apart(rig.unit(), rig.unit(2));
        ASSERT_TRUE(rig.until_it_runs()) << "the rig: it was never hit";
        double nearest = apart(rig.unit(), rig.unit(2));
        for (int t = 0; t < 1500; ++t) {
            rig.sim.step();
            nearest = std::min(nearest, apart(rig.unit(), rig.unit(2)));
        }
        ASSERT_TRUE(rig.unit().alive);
        EXPECT_GT(nearest, before - 0.5) << "it ran at the enemy";
        EXPECT_GT(apart(rig.unit(), rig.unit(2)), before + kSafety - 3) << "it did not get away";
        EXPECT_LT(tiles(rig.unit().x), kSpot + kSafety + 1) << "bounded";
        EXPECT_NEAR(tiles(rig.unit().y), kRow, 2) << "straight away from it";
    }
}

TEST(RunToSafety, ComesBackToItsPostWhenItsRadarIsClear) {
    const world::ScopedGround level(testing::level_ground());
    for (const UnitKind kind : kRunners) {
        SCOPED_TRACE(std::string{spec_of(kind).name});
        Rig rig(kind);
        ASSERT_TRUE(rig.until_it_runs());
        rig.run(1000);
        ASSERT_GT(tiles(rig.unit().x), kSpot + 10) << "it ran the wrong way";
        EXPECT_EQ(rig.unit().posture_leg, PostureLeg::Flee) << "the gun is on its radar yet";
        rig.send(2, 8, 40); // off the radar of anything here
        rig.run(4000);
        EXPECT_EQ(rig.unit().posture_leg, PostureLeg::Free);
        EXPECT_NEAR(tiles(rig.unit().x), kSpot, 2);
        EXPECT_NEAR(tiles(rig.unit().y), kRow, 2);
    }
}

TEST(RunToSafety, AWallBehindItAndItTakesTheFortyFiveToTheLeft) {
    const world::ScopedGround ground(walled(wall_behind()));
    Rig rig(UnitKind::Constructor);
    ASSERT_TRUE(rig.until_it_runs());
    EXPECT_NEAR(bearing(rig.unit()), 45, 5);
    const double before = apart(rig.unit(), rig.unit(2));
    rig.run(1000);
    EXPECT_GT(apart(rig.unit(), rig.unit(2)), before + 8);
}

TEST(RunToSafety, ThenTheFortyFiveToTheRightThenTheNineties) {
    std::vector<std::pair<int, int>> solid = wall_behind();
    const auto bearing_behind = [&solid] {
        const world::ScopedGround ground(walled(solid));
        Rig rig(UnitKind::Constructor);
        EXPECT_TRUE(rig.until_it_runs());
        return bearing(rig.unit());
    };
    solid.insert(solid.end(), {{62, 130}, {62, 131}, {61, 130}});
    EXPECT_NEAR(bearing_behind(), -45, 5);
    solid.insert(solid.end(), {{62, 126}, {62, 125}, {63, 126}});
    // The left ninety is shut by {61, 130}'s neighbour once that is there too.
    EXPECT_NEAR(bearing_behind(), 90, 5);
    solid.insert(solid.end(), {{60, 130}, {59, 130}});
    EXPECT_NEAR(bearing_behind(), -90, 5);
}

TEST(RunToSafety, BoxedInItStays) {
    std::vector<std::pair<int, int>> box;
    for (int d = -2; d <= 2; ++d) {
        box.insert(box.end(), {{kSpot + d, kRow - 2},
                               {kSpot + d, kRow + 2},
                               {kSpot - 2, kRow + d},
                               {kSpot + 2, kRow + d}});
    }
    const world::ScopedGround ground(walled(box));
    Rig rig(UnitKind::Constructor);
    int hits = 0;
    for (int t = 0; t < 400 && rig.unit().alive; ++t) {
        hits += rig.step_and_see_hit() ? 1 : 0;
        ASSERT_NE(rig.unit().posture_leg, PostureLeg::Flee) << "tick " << t;
        ASSERT_LT(std::abs(tiles(rig.unit().x) - kSpot), 1.0) << "tick " << t;
    }
    EXPECT_GT(hits, 0) << "the rig never shot at it";
}

TEST(RunToSafety, WithNoBayAndNoTruckItRunsToo) {
    const world::ScopedGround level(testing::level_ground());
    Scenario scenario{};
    scenario.seed = 42;
    scenario.spawns = {Spawn{UnitKind::Constructor, Side::Player, kSpot, kRow},
                       Spawn{UnitKind::Tank, Side::Enemy, kGun, kRow}};
    Sim sim = Sim::create(scenario);
    for (int t = 0; t < 1500; ++t) {
        sim.step();
    }
    ASSERT_TRUE(sim.units().at(0).alive);
    EXPECT_GT(tiles(sim.units().at(0).x), kSpot + 10) << "nothing mends it, so it was cornered";
}

TEST(RunToSafety, AimedAgainOnlyWhenTheHostileIsNearerTheGoalThanTheUnit) {
    const world::ScopedGround level(testing::level_ground());
    Rig rig(UnitKind::Constructor, kGun, {Spawn{UnitKind::Tank, Side::Enemy, 125, kRow}});
    ASSERT_TRUE(rig.until_it_runs());
    const Fixed goal = rig.unit().guard_x;
    rig.send(2, 57, kRow - 6); // closer behind it: no reason to turn
    rig.run(60);
    EXPECT_EQ(rig.unit().guard_x, goal) << "aimed again for a hostile still behind it";
    rig.send(2, 8, 40);
    rig.send(3, 82); // and one comes at it from ahead: now the goal is on top of a gun
    bool turned = false;
    for (int t = 0; t < 900 && !turned; ++t) {
        rig.sim.step();
        turned = rig.unit().posture_leg == PostureLeg::Flee && rig.unit().guard_x != goal;
    }
    ASSERT_TRUE(turned) << "it ran on into the arms of the second";
    EXPECT_LT(rig.unit().guard_x.raw, rig.unit().x.raw) << "away from the one ahead";
}

TEST(RunToSafety, HitAgainWhereItRanToItRunsOn) {
    // A flight is over when it has got there: a gun that came after it begins another.
    const world::ScopedGround level(testing::level_ground());
    Rig rig(UnitKind::Constructor);
    ASSERT_TRUE(rig.until_it_runs());
    rig.run(1000);
    const double stopped = tiles(rig.unit().x);
    rig.order(2, orders::Attack{rig.unit().id});
    // The gun is as fast as it is and does not let go, so how far it gets is the question, not
    // whether it lives.
    double farthest = stopped;
    for (int t = 0; t < 1500 && rig.unit().alive; ++t) {
        rig.sim.step();
        farthest = std::max(farthest, tiles(rig.unit().x));
    }
    EXPECT_GT(farthest, stopped + 5) << "it stood there and was shot";
}

TEST(RunToSafety, AnOrderOutranksItOneThatIsBuildingStaysAndBuilds) {
    const world::ScopedGround level(testing::level_ground());
    Rig rig(UnitKind::Constructor, 100);
    rig.order(0, orders::Place{UnitKind::Power, kSpot + 1, kRow, false});
    rig.run(30);
    const std::size_t site = rig.sim.units().size() - 1;
    ASSERT_EQ(rig.unit(site).kind, UnitKind::Power);
    ASSERT_EQ(rig.unit().stance, Stance::Build);
    rig.order(2, orders::Attack{rig.unit().id});
    bool hit = false;
    for (int t = 0; t < 3000 && !hit; ++t) {
        hit = rig.step_and_see_hit();
    }
    ASSERT_TRUE(hit);
    ASSERT_NE(rig.unit(site).build_left, 0) << "the rig: it was finished before the shot";
    rig.send(2, 200);
    for (int t = 0; t < 6000 && rig.unit(site).build_left != 0; ++t) {
        rig.sim.step();
        ASSERT_NE(rig.unit().posture_leg, PostureLeg::Flee) << "tick " << t;
    }
    EXPECT_EQ(rig.unit(site).build_left, 0) << "the building was never finished";
}

TEST(RunToSafety, ABuildOrderGivenOnTheRunEndsTheRunAndIsBuilt) {
    const world::ScopedGround level(testing::level_ground());
    Rig rig(UnitKind::Constructor);
    ASSERT_TRUE(rig.until_it_runs());
    rig.run(100);
    rig.order(0, orders::Place{UnitKind::Power, kSpot + 26, kRow, false});
    rig.send(2, 8, 40); // its radar clears while it builds: no reason to walk off the site
    rig.run(30);
    const std::size_t site = rig.sim.units().size() - 1;
    ASSERT_EQ(rig.unit(site).kind, UnitKind::Power);
    for (int t = 0; t < 6000 && rig.unit(site).build_left != 0; ++t) {
        rig.sim.step();
    }
    EXPECT_EQ(rig.unit(site).build_left, 0) << "the run took it off the site";
    EXPECT_NEAR(tiles(rig.unit().x), kSpot + 26, 4);
}

TEST(RunToSafety, WhereItLastBuiltIsTheSpotItComesBackTo) {
    const world::ScopedGround level(testing::level_ground());
    Rig rig(UnitKind::Constructor, 200);
    rig.order(0, orders::Place{UnitKind::Power, kSpot + 40, kRow, false});
    rig.run(30);
    const std::size_t site = rig.sim.units().size() - 1;
    for (int t = 0; t < 9000 && rig.unit(site).build_left != 0; ++t) {
        rig.sim.step();
    }
    ASSERT_EQ(rig.unit(site).build_left, 0);
    rig.run(60);
    const double spot = tiles(rig.unit().x);
    ASSERT_NEAR(spot, kSpot + 40, 4);
    rig.order(2, orders::Attack{rig.unit().id});
    ASSERT_TRUE(rig.until_it_runs(6000));
    rig.send(2, 240, 240);
    rig.run(6000);
    EXPECT_EQ(rig.unit().posture_leg, PostureLeg::Free);
    EXPECT_NEAR(tiles(rig.unit().x), spot, 2) << "it went back to where the battle began";
}

TEST(RunToSafety, ATankOnWithdrawStillRunsToTheBay) {
    const world::ScopedGround level(testing::level_ground());
    Scenario scenario{};
    scenario.seed = 42;
    Spawn tank{UnitKind::Tank, Side::Player, kSpot, kRow};
    tank.posture = Posture::Withdraw;
    tank.hp = 40;
    scenario.spawns = {tank, Spawn{UnitKind::ServiceBay, Side::Player, 16, kRow - 4},
                       Spawn{UnitKind::Tank, Side::Enemy, kGun, kRow}};
    Sim sim = Sim::create(scenario);
    for (int t = 0; t < 900 && sim.units().at(0).posture_leg != PostureLeg::Flee; ++t) {
        sim.step();
    }
    ASSERT_EQ(sim.units().at(0).posture_leg, PostureLeg::Flee);
    EXPECT_EQ(sim.units().at(0).refuge, sim.units().at(1).id);
    EXPECT_LT(tiles(sim.units().at(0).guard_x), 24);
}

TEST(RunToSafety, WithNothingOnItsRadarItRunsFromWhereTheHitCameFrom) {
    // No gun outranges a radar, so the shooter here is one that DIES of a friend's bolt between its
    // own hit and the beat that answers it. The friend's distance sets how long that is, so a few
    // are tried, and at least one must have left the radar empty when the unit began to run.
    const world::ScopedGround level(testing::level_ground());
    int empty = 0;
    for (int south = 6; south <= 11; ++south) {
        Spawn gun{UnitKind::Tank, Side::Enemy, kGun, kRow};
        gun.hp = 1;
        Scenario scenario{};
        scenario.seed = 42;
        scenario.spawns = {Spawn{UnitKind::Constructor, Side::Player, kSpot, kRow},
                           Spawn{UnitKind::ServiceBay, Side::Player, 16, kRow - 4}, gun,
                           Spawn{UnitKind::Tank, Side::Player, kGun, kRow + south}};
        Sim sim = Sim::create(scenario);
        for (int t = 0; t < 300 && sim.units().at(0).posture_leg != PostureLeg::Flee; ++t) {
            sim.step();
        }
        if (sim.units().at(0).posture_leg != PostureLeg::Flee || sim.units().at(2).alive) {
            continue;
        }
        ++empty;
        EXPECT_NEAR(tiles(sim.units().at(0).guard_x), kSpot + kSafety, 1.5) << south;
        EXPECT_NEAR(tiles(sim.units().at(0).guard_y), kRow, 1.5) << south;
    }
    EXPECT_GT(empty, 0) << "the rig: the shooter was always there to be seen";
}

TEST(RunToSafety, TheSameRunTwiceIsTheSame) {
    const auto play = [] {
        const world::ScopedGround ground(walled(wall_behind()));
        Rig rig(UnitKind::Constructor);
        std::vector<std::uint64_t> hashes;
        for (int t = 0; t < 1500; ++t) {
            if (t == 900) {
                rig.send(2, 8, 40);
            }
            rig.sim.step();
            hashes.push_back(rig.sim.state_hash());
        }
        return hashes;
    };
    EXPECT_EQ(play(), play());
}

} // namespace
} // namespace protekt::sim

// SLICE G164: A DEPLOY LANDED ON TOP OF A VEHICLE AND TRAPPED IT. Harri, 2026-12-26: "There is a
// scavenger stuck inside a deployed scavenger". A scavenger counting at its pool settles on the
// pool's MIDDLE when the count is done, up to a tile from where it counted, and it asked only
// whether another deployed scavenger held the pool. Whatever stood there was inside a solid body,
// and every step it took landed on its own tile, which that body refused.
//
// THE RULES. (1) A deploy waits, its count done, while another unit's body holds the ground it is
// about to take (the pool; a recycler's site), and says who. (2) A unit whose centre is inside
// another unit's solid body walks out by itself, to the nearest open tile.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "level_ground.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::sim {
namespace {

constexpr int kX = 100;
constexpr int kY = 100;
constexpr int kOne = Fixed::kOne;
/// The drive of a few tiles and the whole count, with room to spare.
constexpr int kDone = 500;

struct Rig {
    world::MapGround ground{testing::level_ground()};
    world::ScopedGround scope{ground};
    Sim sim;
    std::vector<DeployNote> notes;

    explicit Rig(const std::vector<Spawn>& spawns, bool pool = true)
        : sim(Sim::create(scenario_of(spawns, pool))) {
        sim.deploy_notes([this](const DeployNote& note) { notes.push_back(note); });
    }
    [[nodiscard]] static Scenario scenario_of(const std::vector<Spawn>& spawns, bool pool) {
        Scenario scenario{};
        scenario.seed = 42;
        scenario.spawns = spawns;
        if (pool) {
            scenario.pools = {Pool{kX, kY}};
        }
        return scenario;
    }
    void run(int ticks) {
        for (int t = 0; t < ticks; ++t) {
            sim.step();
        }
    }
    [[nodiscard]] const Unit& unit(std::size_t index) const { return sim.units().at(index); }
    void deploy(std::size_t index, int x = kX, int y = kY) {
        sim.enqueue(Order{unit(index).id, orders::Deploy{x, y}});
    }
    void move(std::size_t index, int x, int y) {
        sim.enqueue(Order{unit(index).id, orders::MoveTo{Fixed::from_int(x), Fixed::from_int(y)}});
    }
    /// The id of the first living unit whose solid body has unit `index`'s centre in it, or 0.
    [[nodiscard]] std::uint32_t buried_in(std::size_t index) const {
        const Unit& u = unit(index);
        for (const Unit& other : sim.units()) {
            if (other.alive && other.id != u.id && has_solid_body(other)
                && building_solid_at(other, u.x.floor_int(), u.y.floor_int())) {
                return other.id.value;
            }
        }
        return 0;
    }
    [[nodiscard]] std::size_t deployed() const {
        return static_cast<std::size_t>(
            std::count_if(sim.units().begin(), sim.units().end(), [](const Unit& u) {
                return u.alive && u.kind == UnitKind::DeployedScavenger;
            }));
    }
};

[[nodiscard]] Spawn mine(UnitKind kind, int x, int y) { return Spawn{kind, Side::Player, x, y}; }

} // namespace

// --- 1. THE POOL: A DEPLOY WAITS FOR THE GROUND
// ---------------------------------------------------

TEST(DeployOnVehicle, AScavengerWaitsWhileATankStandsOnItsPool) {
    Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.deploy(1);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(1).kind, UnitKind::Scavenger) << "it buried itself in the tank";
    EXPECT_EQ(rig.unit(1).stance, Stance::Deploy) << "the order stands: it waits";
    EXPECT_EQ(rig.buried_in(0), 0U) << "the tank is inside a deployed scavenger";
}

TEST(DeployOnVehicle, AScavengerWaitsForAScavengerFollowingItsLeaderThere) {
    // His own pair: #11 stood on the pool under a Follow, and #14 deployed on it.
    Rig rig({mine(UnitKind::Scavenger, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY),
             mine(UnitKind::Tank, kX + 2, kY + 1)});
    rig.sim.enqueue(Order{rig.unit(0).id, orders::Follow{rig.unit(2).id}});
    rig.deploy(1);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(1).kind, UnitKind::Scavenger);
    EXPECT_EQ(rig.buried_in(0), 0U) << "a scavenger is stuck inside a deployed scavenger";
}

TEST(DeployOnVehicle, ItDeploysTheTickTheSpotClears) {
    Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.deploy(1);
    rig.run(kDone);
    ASSERT_EQ(rig.unit(1).kind, UnitKind::Scavenger);
    rig.move(0, kX + 12, kY);
    const std::int64_t keep = clearance(UnitKind::DeployedScavenger, UnitKind::Tank);
    const auto tank_clear = [&rig] {
        const std::int64_t dx = rig.unit(0).x.raw - ((kX * kOne) + (kOne / 2));
        const std::int64_t dy = rig.unit(0).y.raw - ((kY * kOne) + (kOne / 2));
        return (dx * dx) + (dy * dy) >= keep * keep;
    };
    int waited = 0;
    while (!tank_clear() && waited < 100) {
        ASSERT_EQ(rig.unit(1).kind, UnitKind::Scavenger) << "deployed with the tank still on it";
        rig.run(1);
        ++waited;
    }
    ASSERT_TRUE(tank_clear());
    rig.run(1); // the tank moves first (its id is the lower): one tick at the most
    EXPECT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger) << "its count was already done";
}

TEST(DeployOnVehicle, AClearPoolTakesTheCountAndNotATickMore) {
    Rig rig({mine(UnitKind::Scavenger, kX, kY)});
    rig.deploy(0);
    rig.run(deploy_count_ticks(rig.unit(0)) - 1);
    EXPECT_EQ(rig.unit(0).kind, UnitKind::Scavenger);
    rig.run(1);
    EXPECT_EQ(rig.unit(0).kind, UnitKind::DeployedScavenger);
}

TEST(DeployOnVehicle, TheTraceNamesTheUnitThatHoldsTheSpotEveryBeat) {
    Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.deploy(1);
    rig.run(kDone);
    rig.notes.clear();
    rig.run(3 * kScavengeIntervalTicks);
    ASSERT_EQ(rig.notes.size(), 3U) << "once a beat";
    for (const DeployNote& note : rig.notes) {
        EXPECT_EQ(note.blocker, rig.unit(0).id);
        const std::string line = deploy_note_line(note);
        EXPECT_NE(line.find("deploy waits"), std::string::npos) << line;
        EXPECT_NE(line.find("(100,100)"), std::string::npos) << line;
        EXPECT_NE(line.find("held by unit 1"), std::string::npos) << line;
    }
}

TEST(DeployOnVehicle, TwoScavengersOnOnePoolAreStillOneDeployedAndNeitherIsBuried) {
    // Both are sent, from every side: the pool goes to one, the other is no deployed scavenger, is
    // not under it, and does not hold it up for ever.
    for (const int from : {-6, -3, 0, 1, 4}) {
        Rig rig(
            {mine(UnitKind::Scavenger, kX - 5, kY), mine(UnitKind::Scavenger, kX + from, kY + 1)});
        rig.deploy(0);
        rig.deploy(1);
        rig.run(2 * kDone);
        EXPECT_EQ(rig.deployed(), 1U) << "from " << from;
        const std::size_t loser = rig.unit(0).kind == UnitKind::Scavenger ? 0 : 1;
        EXPECT_EQ(rig.buried_in(loser), 0U) << "from " << from;
        rig.deploy(loser);
        rig.run(2);
        EXPECT_NE(rig.unit(loser).stance, Stance::Deploy) << "a taken pool refuses the order";
    }
}

TEST(DeployOnVehicle, AnIdleScavengerOnThePoolTakesItRatherThanHoldUpTheOneSentThere) {
    // Neither has an order, and both see the pool: whichever claims it, one of them deploys.
    Rig rig({mine(UnitKind::Scavenger, kX - 7, kY), mine(UnitKind::Scavenger, kX, kY)});
    rig.deploy(0);
    rig.run(2 * kDone);
    EXPECT_EQ(rig.deployed(), 1U) << "the one waits for the other for ever";
}

// --- 2. A UNIT INSIDE A SOLID BODY WALKS OUT
// ------------------------------------------------------

class InsideABody : public ::testing::TestWithParam<UnitKind> {};

TEST_P(InsideABody, AnIdleUnitWalksOutByItself) {
    // The scenario stands both on one spot, as a dump of an old battle may.
    Rig rig({mine(UnitKind::DeployedScavenger, kX, kY), mine(GetParam(), kX, kY)}, false);
    ASSERT_EQ(rig.buried_in(1), 1U) << "the rig buries it";
    rig.run(240);
    EXPECT_EQ(rig.buried_in(1), 0U);
    const Fixed x = rig.unit(1).x;
    rig.run(60);
    EXPECT_EQ(rig.unit(1).x, x) << "out, it stands: it does not walk on";
    EXPECT_EQ(rig.unit(0).x, Fixed::from_int(kX)) << "the deployed scavenger is not moved";
}

TEST(DeployOnVehicle, HisPairAtTheDistanceHeFoundItIsSeparated) {
    // protekt-dump-seed42-tick136543: #11 at (17.305, 150.514) in #14's pool tile (17, 150), 0.195
    // tiles from its middle. Two rivals for one pool make the pair: the nearer deploys, and the
    // other is under it. Each is put to its raw spot by the helm's strafe, which asks no vehicle.
    Rig rig({mine(UnitKind::Scavenger, kX, kY), mine(UnitKind::Scavenger, kX, kY)});
    const auto strafe_to = [&rig](std::size_t index, double x, double y) {
        const double step = 0.75 * kScavengerSpeedRaw / kOne;
        rig.sim.enqueue(Order{rig.unit(index).id, orders::TakeControl{}});
        for (int t = 0; t < 8; ++t) {
            const auto part = [step](double way) {
                return Fixed::from_raw(static_cast<std::int32_t>(way / 8 / step * kOne));
            };
            rig.sim.enqueue(Order{rig.unit(index).id, orders::Strafe{part(x), part(y)}});
            rig.run(1);
        }
    };
    strafe_to(0, 0.5, 0.5);
    strafe_to(1, 0.305, 0.514);
    rig.deploy(0);
    rig.deploy(1);
    for (int t = 0; t < kDone && rig.unit(0).kind == UnitKind::Scavenger; ++t) {
        rig.run(1);
    }
    ASSERT_EQ(rig.unit(0).kind, UnitKind::DeployedScavenger);
    const auto apart = [&rig] {
        return std::hypot(static_cast<double>(rig.unit(1).x.raw - rig.unit(0).x.raw),
                          static_cast<double>(rig.unit(1).y.raw - rig.unit(0).y.raw))
               / kOne;
    };
    ASSERT_NEAR(apart(), 0.195, 0.005) << "the rig is his pair";
    ASSERT_EQ(rig.buried_in(1), 1U);
    rig.run(30);
    EXPECT_EQ(rig.buried_in(1), 0U);
    EXPECT_GT(apart(), 0.5) << "still inside its neighbour";
}

INSTANTIATE_TEST_SUITE_P(Kinds, InsideABody,
                         ::testing::Values(UnitKind::Scavenger, UnitKind::Tank, UnitKind::Turret,
                                           UnitKind::Walker));

TEST(DeployOnVehicle, ATrappedUnitTakesItsOrderOnceItIsOut) {
    Rig rig({mine(UnitKind::DeployedScavenger, kX, kY), mine(UnitKind::Scavenger, kX, kY)}, false);
    rig.move(1, kX + 10, kY);
    rig.run(300);
    EXPECT_EQ(rig.buried_in(1), 0U);
    EXPECT_GT(rig.unit(1).x.raw, (kX + 8) * kOne) << "it never got where it was sent";
}

TEST(DeployOnVehicle, AWheeledRecyclerHoldsNobodySoWhatIsParkedByItStays) {
    // Its body is a disc round a long, narrow hull: a turret posted in it (an idle recycler
    // rolls down a hill on to one, seed 20261023) keeps its post and its mount, and an order drives
    // out of it (G26).
    Rig rig({mine(UnitKind::Recycler, kX, kY), mine(UnitKind::Turret, kX + 3, kY),
             mine(UnitKind::Tank, kX - 2, kY)},
            false);
    rig.sim.enqueue(Order{rig.unit(1).id, orders::GuardAt{rig.unit(1).x, rig.unit(1).y}});
    rig.move(2, kX - 12, kY);
    rig.run(300);
    EXPECT_EQ(rig.unit(1).x, Fixed::from_int(kX + 3));
    EXPECT_GE(rig.unit(1).still_ticks, kMountTicks) << "its gun is up";
    EXPECT_LT(rig.unit(2).x.raw, (kX - 10) * kOne);
}

TEST(DeployOnVehicle, AWayOutPastACliffGoesRoundIt) {
    // The body covers four tiles in a pit no unit climbs out of, with one lane from its north-west
    // tile. The unit stands on the south-east one, where the wall is nearer than the lane.
    world::MapGround ground = testing::level_ground();
    for (int y = kY - 12; y <= kY + 12; ++y) {
        for (int x = kX - 12; x <= kX + 12; ++x) {
            const bool pit = x >= kX - 1 && x <= kX + 1 && y >= kY - 1 && y <= kY + 1;
            const bool lane = x >= kX - 1 && x <= kX && y < kY - 1;
            if (!pit && !lane) { // a tile's height is its north-west corner's
                ground.tiles.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    .height
                    = 400;
            }
        }
    }
    const world::ScopedGround scope{ground};
    Sim sim = Sim::create(Rig::scenario_of(
        {mine(UnitKind::DeployedScavenger, kX, kY), mine(UnitKind::Tank, kX, kY)}, false));
    for (int t = 0; t < 120; ++t) {
        sim.step();
    }
    const Unit& tank = sim.units().at(1);
    EXPECT_FALSE(building_solid_at(sim.units().at(0), tank.x.floor_int(), tank.y.floor_int()));
    EXPECT_LT(tank.y.raw, (kY - 1) * kOne) << "north, up the lane";
}

TEST(DeployOnVehicle, WalkingOutIsTheSameEveryTime) {
    const std::vector<Spawn> spawns{mine(UnitKind::DeployedScavenger, kX, kY),
                                    mine(UnitKind::Scavenger, kX, kY),
                                    mine(UnitKind::Tank, kX, kY)};
    Rig a(spawns, false);
    a.run(200);
    const std::uint64_t first = a.sim.state_hash();
    Rig b(spawns, false);
    b.run(200);
    EXPECT_EQ(first, b.sim.state_hash());
    EXPECT_EQ(b.buried_in(1), 0U);
    EXPECT_EQ(b.buried_in(2), 0U) << "two of them, and neither blocks the other's way";
}

// --- 3. THE SAME HOLE: A RECYCLER'S SITE
// -----------------------------------------------------------

/// Whether unit `index` stands inside the building unit 0 became.
[[nodiscard]] bool under_unit_0(const Rig& rig, std::size_t index) {
    const Unit& u = rig.unit(index);
    return footprint_around(rig.unit(0)).covers(u.x.floor_int(), u.y.floor_int());
}

TEST(DeployOnVehicle, ARecyclerDoesNotDeployOnAVehicleStandingOnItsSite) {
    // The site is 8 x 8 and the wheeled body a disc, so a corner of the site is open ground; and a
    // vehicle may stand in the disc too.
    for (const Side side : {Side::Player, Side::Enemy}) {
        for (const int off : {3, 2}) {
            Rig rig({mine(UnitKind::Recycler, kX, kY),
                     Spawn{UnitKind::Scavenger, side, kX + off, kY + off}},
                    false);
            rig.deploy(0, kX - 4, kY - 4);
            rig.run(deploy_count_ticks(rig.unit(0)));
            ASSERT_EQ(rig.unit(0).kind, UnitKind::DeployedRecycler) << "and not a tick late";
            EXPECT_FALSE(under_unit_0(rig, 1)) << "it came down on the vehicle, " << off;
        }
    }
}

TEST(DeployOnVehicle, UnitsPostedOnARecyclersSiteDoNotHoldItUpForEver) {
    // Each would step off and drive back to its post, in turn: the site is closed to them.
    Rig rig({mine(UnitKind::Recycler, kX, kY), mine(UnitKind::Tank, kX + 3, kY + 3),
             mine(UnitKind::Scavenger, kX - 4, kY - 4), mine(UnitKind::Tank, kX + 3, kY - 4)},
            false);
    for (const std::size_t posted : {1U, 2U, 3U}) {
        const Unit& u = rig.unit(posted);
        rig.sim.enqueue(Order{u.id, orders::GuardAt{u.x, u.y}});
    }
    rig.deploy(0, kX - 4, kY - 4);
    const int most = deploy_count_ticks(rig.unit(0)) + 120;
    for (int t = 0; t < most && rig.unit(0).kind == UnitKind::Recycler; ++t) {
        rig.run(1);
    }
    ASSERT_EQ(rig.unit(0).kind, UnitKind::DeployedRecycler);
    for (const std::size_t posted : {1U, 2U, 3U}) {
        EXPECT_EQ(rig.buried_in(posted), 0U) << posted;
    }
    rig.run(200); // back to their posts, as near as its open edge tiles let them
    for (const std::size_t posted : {1U, 2U, 3U}) {
        EXPECT_EQ(rig.buried_in(posted), 0U) << posted;
    }
}

TEST(DeployOnVehicle, ARecyclerWaitsForTheVehicleThePlayerDrives) {
    Rig rig({mine(UnitKind::Recycler, kX, kY), mine(UnitKind::Tank, kX + 3, kY + 3)}, false);
    rig.sim.enqueue(Order{rig.unit(1).id, orders::TakeControl{}});
    rig.deploy(0, kX - 4, kY - 4);
    rig.run(deploy_count_ticks(rig.unit(0)) + 120);
    EXPECT_EQ(rig.unit(0).kind, UnitKind::Recycler) << "his hands are on it: it is not moved";
    EXPECT_EQ(rig.unit(1).x, Fixed::from_int(kX + 3));
    ASSERT_FALSE(rig.notes.empty());
    EXPECT_EQ(rig.notes.back().blocker, rig.unit(1).id);
    rig.move(1, kX + 14, kY + 3);
    rig.run(60);
    EXPECT_EQ(rig.unit(0).kind, UnitKind::DeployedRecycler);
    EXPECT_FALSE(under_unit_0(rig, 1));
}

} // namespace protekt::sim

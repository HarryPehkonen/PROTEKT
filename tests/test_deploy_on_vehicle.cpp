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
#include <utility>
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
    /// Whether unit `index` holds the pool: its centre nearer the pool's middle than an extractor's
    /// body and its own leave room for.
    [[nodiscard]] bool on_pool(std::size_t index) const {
        const Unit& u = unit(index);
        const std::int64_t dx = u.x.raw - ((kX * kOne) + (kOne / 2));
        const std::int64_t dy = u.y.raw - ((kY * kOne) + (kOne / 2));
        const std::int64_t keep = clearance(UnitKind::DeployedScavenger, u.kind);
        return (dx * dx) + (dy * dy) < keep * keep;
    }
    /// How far unit `index` stands from (`x`, `y`), tiles.
    [[nodiscard]] double from(std::size_t index, double x, double y) const {
        const Unit& u = unit(index);
        return std::hypot((static_cast<double>(u.x.raw) / kOne) - x,
                          (static_cast<double>(u.y.raw) / kOne) - y);
    }
    [[nodiscard]] std::size_t deployed() const {
        return static_cast<std::size_t>(
            std::count_if(sim.units().begin(), sim.units().end(), [](const Unit& u) {
                return u.alive && u.kind == UnitKind::DeployedScavenger;
            }));
    }
};

[[nodiscard]] Spawn mine(UnitKind kind, int x, int y) { return Spawn{kind, Side::Player, x, y}; }
/// An enemy that stands where it is put and has no gun: it holds a pool and starts no fight.
[[nodiscard]] Spawn hostile(int x, int y) {
    return Spawn{UnitKind::Constructor, Side::Enemy, x, y};
}

} // namespace

// --- 1. THE POOL: A DEPLOY WAITS FOR THE GROUND
// ---------------------------------------------------

TEST(DeployOnVehicle, AScavengerWaitsWhileAnEnemyStandsOnItsPool) {
    // G178: this was `AScavengerWaitsWhileATankStandsOnItsPool`, a tank of its own side. A friend
    // is nudged off now (section 4); an enemy is waited for, as every vehicle was.
    Rig rig({hostile(kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.deploy(1);
    while (rig.unit(1).deploy_ticks == 0 && rig.sim.tick() < 200) {
        rig.run(1); // (it shoves the enemy a little as it drives up: a foe always was)
    }
    ASSERT_NE(rig.unit(1).deploy_ticks, 0);
    const Fixed x = rig.unit(0).x;
    const Fixed y = rig.unit(0).y;
    ASSERT_TRUE(rig.on_pool(0));
    rig.run(kDone);
    EXPECT_EQ(rig.unit(1).kind, UnitKind::Scavenger) << "it buried itself in the enemy";
    EXPECT_EQ(rig.unit(1).stance, Stance::Deploy) << "the order stands: it waits";
    EXPECT_EQ(rig.unit(0).x, x) << "an enemy is not told to move";
    EXPECT_EQ(rig.unit(0).y, y);
    EXPECT_EQ(rig.buried_in(0), 0U) << "the enemy is inside a deployed scavenger";
}

TEST(DeployOnVehicle, AScavengerFollowingItsLeaderOnToThePoolIsNotBuried) {
    // His own pair: #11 stood on the pool under a Follow, and #14 deployed on it. G178: #14 waited
    // for ever; now #11 steps off, still following.
    Rig rig({mine(UnitKind::Scavenger, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY),
             mine(UnitKind::Tank, kX + 2, kY + 1)});
    rig.sim.enqueue(Order{rig.unit(0).id, orders::Follow{rig.unit(2).id}});
    rig.deploy(1);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger);
    EXPECT_EQ(rig.unit(0).stance, Stance::Follow) << "it keeps its order";
    EXPECT_EQ(rig.buried_in(0), 0U) << "a scavenger is stuck inside a deployed scavenger";
}

TEST(DeployOnVehicle, ItDeploysTheTickTheSpotClears) {
    // (An enemy since G178: a friend does not stay to be waited for.)
    Rig rig({hostile(kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.deploy(1);
    rig.run(kDone);
    ASSERT_EQ(rig.unit(1).kind, UnitKind::Scavenger);
    rig.move(0, kX + 12, kY);
    int waited = 0;
    while (rig.on_pool(0) && waited < 100) {
        ASSERT_EQ(rig.unit(1).kind, UnitKind::Scavenger) << "deployed with the enemy still on it";
        rig.run(1);
        ++waited;
    }
    ASSERT_FALSE(rig.on_pool(0));
    rig.run(1); // the enemy moves first (its id is the lower): one tick at the most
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
    Rig rig({hostile(kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)}); // (an enemy since G178)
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

// --- 4. A FRIEND PARKED ON THE POOL IS NUDGED OFF IT (G178)
// ---------------------------------------
//
// Harri: "A friend parked on a scrap pool should get nudged off, just like scrap from a footprint
// when deploying anything."

TEST(NudgedOffThePool, AParkedTankStepsOffAndTheScavengerDigsIn) {
    // HIS ACCEPTANCE, from every side, with the tank at every corner and side of the pool.
    for (const int from : {-6, 6}) {
        for (const auto& [x, y] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 1}}) {
            Rig rig(
                {mine(UnitKind::Tank, kX + x, kY + y), mine(UnitKind::Scavenger, kX + from, kY)});
            ASSERT_TRUE(rig.on_pool(0));
            rig.deploy(1);
            rig.run(kDone);
            EXPECT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger)
                << from << " " << x << " " << y;
            EXPECT_EQ(rig.buried_in(0), 0U);
            EXPECT_FALSE(rig.on_pool(0));
            EXPECT_LT(rig.from(0, kX + 0.5, kY + 0.5), 1.1) << "just far enough, and no farther";
            EXPECT_EQ(rig.unit(0).stance, Stance::Idle);
            const Fixed at_x = rig.unit(0).x;
            const Fixed at_y = rig.unit(0).y;
            rig.run(200);
            EXPECT_EQ(rig.unit(0).x, at_x) << "off, it stands";
            EXPECT_EQ(rig.unit(0).y, at_y);
        }
    }
}

TEST(NudgedOffThePool, TheDeployIsNoTickLaterForIt) {
    // It steps off during the count, so the count is the whole of the wait.
    const auto ticks_to_deploy = [](const std::vector<Spawn>& spawns) {
        Rig rig(spawns);
        rig.deploy(0);
        int t = 0;
        while (rig.unit(0).kind == UnitKind::Scavenger && t < 2 * kDone) {
            rig.run(1);
            ++t;
        }
        return t;
    };
    const int clear = ticks_to_deploy({mine(UnitKind::Scavenger, kX, kY)});
    EXPECT_EQ(
        ticks_to_deploy({mine(UnitKind::Scavenger, kX, kY), mine(UnitKind::Tank, kX + 1, kY)}),
        clear);
}

TEST(NudgedOffThePool, EveryKindOfFriendThatDrivesStepsOff) {
    for (const UnitKind kind : {UnitKind::Turret, UnitKind::ServiceTruck, UnitKind::Constructor,
                                UnitKind::Walker, UnitKind::MortarBike, UnitKind::AssaultTank}) {
        Rig rig({mine(kind, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
        rig.deploy(1);
        rig.run(kDone);
        EXPECT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger) << static_cast<int>(kind);
        EXPECT_FALSE(rig.on_pool(0)) << static_cast<int>(kind);
    }
}

TEST(NudgedOffThePool, ATankOnGuardThereGuardsWhereItWasPutAndDoesNotComeBack) {
    for (const Posture posture : {Posture::Stand, Posture::Leash, Posture::Seek}) {
        Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
        const UnitId tank = rig.unit(0).id;
        rig.sim.enqueue(Order{tank, orders::SetPosture{posture}});
        rig.sim.enqueue(Order{tank, orders::GuardAt{Fixed::from_int(kX), Fixed::from_int(kY)}});
        rig.deploy(1);
        rig.run(kDone);
        ASSERT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger) << static_cast<int>(posture);
        const Unit& after = rig.unit(0);
        EXPECT_EQ(after.stance, Stance::GuardAt) << "it keeps its order";
        EXPECT_EQ(after.guard_x, after.x) << "the guarded spot is where it now stands";
        EXPECT_EQ(after.guard_y, after.y);
        if (posture != Posture::Stand) {
            EXPECT_EQ(after.post, PostKind::Guard);
            EXPECT_EQ(after.post_x, after.guard_x);
            EXPECT_EQ(after.post_y, after.guard_y);
        }
        const Fixed x = after.x;
        const Fixed y = after.y;
        rig.run(300);
        EXPECT_EQ(rig.unit(0).x, x) << "it drove back";
        EXPECT_EQ(rig.unit(0).y, y);
    }
}

TEST(NudgedOffThePool, AnIdleTankPostedThereHasItsPostMoved) {
    // `leash`: posted where it was given the stance. Its return leg would drive it on to the pool.
    Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.sim.enqueue(Order{rig.unit(0).id, orders::SetPosture{Posture::Leash}});
    rig.run(1);
    ASSERT_EQ(rig.unit(0).post, PostKind::Place);
    rig.deploy(1);
    rig.run(kDone);
    ASSERT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger);
    EXPECT_EQ(rig.unit(0).post, PostKind::Place);
    EXPECT_EQ(rig.unit(0).post_x, rig.unit(0).x);
    EXPECT_EQ(rig.unit(0).post_y, rig.unit(0).y);
}

TEST(NudgedOffThePool, AGuardedSpotThatIsNotOnThePoolStaysWhereItIs) {
    // It stops on the pool, a tile short of the place it guards beside it: the place is not moved.
    Rig rig({mine(UnitKind::Tank, kX - 4, kY), mine(UnitKind::Scavenger, kX - 6, kY + 3)});
    const Fixed guard_x = Fixed::from_raw((kX * kOne) + (3 * kOne / 2)); // 1.5 east: a tile clear
    const Fixed guard_y = Fixed::from_raw((kY * kOne) + (kOne / 2));
    rig.sim.enqueue(Order{rig.unit(1).id, orders::KeepWheels{}}); // or it takes the pool unasked
    rig.sim.enqueue(Order{rig.unit(0).id, orders::SetPosture{Posture::Leash}});
    rig.sim.enqueue(Order{rig.unit(0).id, orders::GuardAt{guard_x, guard_y}});
    rig.run(120);
    ASSERT_TRUE(rig.on_pool(0));
    rig.deploy(1);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger);
    EXPECT_EQ(rig.unit(0).stance, Stance::GuardAt);
    EXPECT_EQ(rig.unit(0).guard_x, guard_x);
    EXPECT_EQ(rig.unit(0).guard_y, guard_y);
    EXPECT_EQ(rig.unit(0).post_x, guard_x);
    EXPECT_EQ(rig.unit(0).post_y, guard_y);
}

TEST(NudgedOffThePool, TheNudgeNeitherSetsNorClearsThePlacedBit) {
    for (const bool placed : {false, true}) {
        Rig rig({mine(UnitKind::ServiceTruck, placed ? kX - 3 : kX, kY),
                 mine(UnitKind::Scavenger, kX - 6, kY + 3)});
        rig.sim.enqueue(Order{rig.unit(1).id, orders::KeepWheels{}});
        if (placed) {
            rig.move(0, kX + 1, kY); // it stops a tile short of that: on the pool
        }
        rig.run(200);
        ASSERT_EQ(rig.unit(0).placed, placed);
        ASSERT_TRUE(rig.on_pool(0));
        rig.deploy(1);
        rig.run(kDone);
        EXPECT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger);
        EXPECT_FALSE(rig.on_pool(0));
        EXPECT_EQ(rig.unit(0).placed, placed);
    }
}

TEST(NudgedOffThePool, TheUnitThePlayerDrivesIsWaitedFor) {
    Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.sim.enqueue(Order{rig.unit(0).id, orders::TakeControl{}});
    rig.deploy(1);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(1).kind, UnitKind::Scavenger) << "his hands are on it";
    EXPECT_EQ(rig.unit(0).x, Fixed::from_int(kX));
    EXPECT_EQ(rig.unit(0).y, Fixed::from_int(kY));
    ASSERT_FALSE(rig.notes.empty());
    EXPECT_EQ(rig.notes.back().blocker, rig.unit(0).id) << "and the trace says who";
}

TEST(NudgedOffThePool, ATurretDeployingThereIsWaitedFor) {
    // In the middle of its own deploy, and then the deployed form: neither is moved.
    Rig rig({mine(UnitKind::Turret, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    rig.deploy(0);
    rig.deploy(1);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(0).kind, UnitKind::DeployedTurret);
    EXPECT_TRUE(rig.on_pool(0));
    EXPECT_EQ(rig.unit(1).kind, UnitKind::Scavenger);
    ASSERT_FALSE(rig.notes.empty());
    EXPECT_EQ(rig.notes.back().blocker, rig.unit(0).id);
}

TEST(NudgedOffThePool, AFriendWithNowhereToGoIsWaitedFor) {
    // A pit of two tiles that no vehicle climbs out of: the pool and the tank in the east one, the
    // scavenger in the west one, counting, a solid body (G36).
    world::MapGround ground = testing::level_ground();
    for (int y = kY - 12; y <= kY + 12; ++y) {
        for (int x = kX - 12; x <= kX + 12; ++x) {
            const bool pit = x >= kX - 1 && x <= kX + 1 && y >= kY && y <= kY + 1;
            if (!pit) { // a tile's height is its north-west corner's
                ground.tiles.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    .height
                    = 400;
            }
        }
    }
    const world::ScopedGround scope{ground};
    Sim sim = Sim::create(Rig::scenario_of(
        {mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 1, kY)}, true));
    std::vector<DeployNote> notes;
    sim.deploy_notes([&notes](const DeployNote& note) { notes.push_back(note); });
    sim.enqueue(Order{sim.units().at(1).id, orders::Deploy{kX, kY}});
    while (sim.units().at(1).deploy_ticks == 0 && sim.tick() < 200) {
        sim.step();
    }
    ASSERT_NE(sim.units().at(1).deploy_ticks, 0);
    const Fixed x = sim.units().at(0).x;
    const Fixed y = sim.units().at(0).y;
    for (int t = 0; t < kDone; ++t) {
        sim.step();
    }
    EXPECT_EQ(sim.units().at(0).x, x) << "it has no way out";
    EXPECT_EQ(sim.units().at(0).y, y);
    EXPECT_EQ(sim.units().at(1).kind, UnitKind::Scavenger);
    EXPECT_EQ(sim.units().at(1).stance, Stance::Deploy) << "it waits";
    ASSERT_FALSE(notes.empty());
    EXPECT_EQ(notes.back().blocker, sim.units().at(0).id);
}

TEST(NudgedOffThePool, TwoParkedFriendsBothLeave) {
    Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Tank, kX + 1, kY + 1),
             mine(UnitKind::Scavenger, kX - 6, kY)});
    ASSERT_TRUE(rig.on_pool(0));
    ASSERT_TRUE(rig.on_pool(1));
    rig.deploy(2);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(2).kind, UnitKind::DeployedScavenger);
    EXPECT_FALSE(rig.on_pool(0));
    EXPECT_FALSE(rig.on_pool(1));
}

TEST(NudgedOffThePool, ACrowdSentToGuardThePoolLeavesItToo) {
    // Each would drive back to the place it guards: that place goes with it.
    for (int crowd = 3; crowd <= 9; ++crowd) {
        std::vector<Spawn> spawns{mine(UnitKind::Scavenger, kX - 8, kY)};
        for (int i = 0; i < crowd; ++i) {
            spawns.push_back(mine(UnitKind::Tank, kX - 1 + (i % 4), kY - 1 + (i / 4)));
        }
        Rig rig(spawns);
        for (std::size_t i = 1; i < spawns.size(); ++i) {
            rig.sim.enqueue(
                Order{rig.unit(i).id, orders::GuardAt{Fixed::from_int(kX), Fixed::from_int(kY)}});
        }
        rig.deploy(0);
        rig.run(kDone);
        EXPECT_EQ(rig.unit(0).kind, UnitKind::DeployedScavenger) << crowd;
        for (std::size_t i = 1; i < spawns.size(); ++i) {
            EXPECT_EQ(rig.buried_in(i), 0U) << crowd << " " << i;
        }
    }
}

TEST(NudgedOffThePool, ItIsEitherSidesRule) {
    Rig rig({Spawn{UnitKind::Tank, Side::Enemy, kX, kY},
             Spawn{UnitKind::Scavenger, Side::Enemy, kX - 6, kY}});
    rig.deploy(1);
    rig.run(kDone);
    EXPECT_EQ(rig.unit(1).kind, UnitKind::DeployedScavenger);
}

TEST(NudgedOffThePool, TheSameInBothUnitOrders) {
    // The tank listed before the scavenger, and after it: the same end, on the same spot.
    Rig first({mine(UnitKind::Tank, kX, kY), mine(UnitKind::Scavenger, kX - 6, kY)});
    Rig last({mine(UnitKind::Scavenger, kX - 6, kY), mine(UnitKind::Tank, kX, kY)});
    first.deploy(1);
    last.deploy(0);
    first.run(kDone);
    last.run(kDone);
    EXPECT_EQ(first.unit(1).kind, UnitKind::DeployedScavenger);
    EXPECT_EQ(last.unit(0).kind, UnitKind::DeployedScavenger);
    EXPECT_EQ(first.unit(0).x, last.unit(1).x);
    EXPECT_EQ(first.unit(0).y, last.unit(1).y);
}

TEST(NudgedOffThePool, AUnitDrivingAcrossThePoolIsLeftToItsDrive) {
    // Only a PARKED friend is nudged: one on its way over it is off by itself, and its journey is
    // tick for tick the one it makes when nobody is there to nudge it for (the enemy's scavenger
    // counts there: the same body in the way).
    const auto drive = [](Side side) {
        Rig rig({Spawn{UnitKind::Scavenger, side, kX, kY}, mine(UnitKind::Tank, kX + 1, kY - 6)});
        rig.deploy(0);
        rig.move(1, kX + 1, kY + 8);
        std::vector<std::pair<std::int32_t, std::int32_t>> at;
        bool over = false;
        for (int t = 0; t < 120; ++t) {
            rig.run(1);
            over = over || rig.on_pool(1);
            at.emplace_back(rig.unit(1).x.raw, rig.unit(1).y.raw);
        }
        EXPECT_TRUE(over) << "the rig drives it over the spot";
        return at;
    };
    EXPECT_EQ(drive(Side::Player), drive(Side::Enemy));
}

// --- 5. "WHEN DEPLOYING ANYTHING": A TURRET'S SPOT, A CONSTRUCTOR'S SITE (G178)
// ---------------------

TEST(ParkedFriend, DoesNotHoldUpATurretsDeployAndIsNotBuriedByIt) {
    // NO NUDGE HERE, and none needed: a turret deploys where it STANDS, within a tile of its spot,
    // so it deploys beside the friend; and it is no solid, so nobody is held in it.
    for (const auto& [x, y] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 1}}) {
        Rig rig({mine(UnitKind::Tank, kX + x, kY + y), mine(UnitKind::Turret, kX - 6, kY)}, false);
        rig.deploy(1);
        rig.run(kDone);
        ASSERT_EQ(rig.unit(1).kind, UnitKind::DeployedTurret) << x << " " << y;
        EXPECT_EQ(rig.unit(0).x, Fixed::from_int(kX + x)) << "the friend is not moved";
        rig.move(0, kX, kY + 10);
        rig.run(200);
        EXPECT_LT(rig.from(0, kX, kY + 10), 1.1) << x << " " << y << ": held";
    }
}

TEST(ParkedFriend, IsNeverUnderAConstructorsSite) {
    // The site is refused at the press while anybody stands on it (`place_ok`), and nothing waits.
    Rig rig({mine(UnitKind::Constructor, kX - 3, kY), mine(UnitKind::Tank, kX + 1, kY + 1)}, false);
    EXPECT_FALSE(place_ok(42, rig.sim.units(), UnitKind::Power, false, kX, kY));
    rig.move(1, kX + 12, kY);
    rig.run(120);
    EXPECT_TRUE(place_ok(42, rig.sim.units(), UnitKind::Power, false, kX, kY));
}

} // namespace protekt::sim

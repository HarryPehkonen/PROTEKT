#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "level_ground.hpp"
#include "protekt/game/info_panel.hpp"
#include "protekt/game/site_sweep.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

/// G190: A BUILT UNIT STEPS OFF THE DOOR. A producer that has nowhere to put what it finished has
/// whoever can move step aside (G180's rule); with nobody to move it says why once, and waits.
namespace protekt {
namespace {

using sim::Order;
using sim::Side;
using sim::Sim;
using sim::Spawn;
using sim::Unit;
using sim::UnitId;
using sim::UnitKind;

constexpr int kHome = 104; ///< the factory's centre tile, both ways: it is spawned at (100,100)
constexpr int kDoorX = kHome + sim::kBuildSpawnRadiusTiles; ///< the one door of `Yard::OneDoor`
constexpr int kDoorY = kHome;
constexpr int kBank = 200;
constexpr std::uint32_t kFactory = 1;
constexpr std::uint32_t kParked = 2;

enum class Yard : std::uint8_t {
    Open,    ///< level ground all round
    OneDoor, ///< solid all round, but for a lane one tile wide whose first tile is the last of the
             ///< yard
    Closed,  ///< the same, and the lane is that one tile
    Plot,    ///< the same, and all there is of it is the ground a power plant takes
    Solid,   ///< no ground at all
};

[[nodiscard]] world::MapGround ground_of(Yard yard) {
    world::MapGround ground = testing::level_ground();
    constexpr int kWall = 10;
    for (int y = kHome - kWall; yard != Yard::Open && y <= kHome + kWall; ++y) {
        for (int x = kHome - kWall; x <= kHome + kWall; ++x) {
            const bool factory = x >= 100 && x < 108 && y >= 100 && y < 108;
            const bool lane = y == kDoorY && x >= kDoorX
                              && (yard == Yard::OneDoor || (yard == Yard::Closed && x == kDoorX));
            const bool plot
                = yard == Yard::Plot
                  && sim::footprint_at(sim::footprint_of(UnitKind::Power), kDoorX, kDoorY)
                         .covers(x, y);
            if (!factory && !lane && !plot) {
                ground.solid.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    = 1;
            }
        }
    }
    return ground;
}

[[nodiscard]] Sim battle_of(const std::vector<Spawn>& parked, Side side) {
    std::vector<Spawn> units{{UnitKind::Factory, side, 100, 100}};
    units.insert(units.end(), parked.begin(), parked.end());
    sim::Scenario scenario{42, units};
    scenario.store_capacity = 1000;
    scenario.start_ore = kBank;
    scenario.start_ore_enemy = kBank;
    return Sim::create(scenario);
}

struct Rig {
    world::ScopedGround scope;
    Sim sim;
    std::size_t spawned;
    std::vector<std::string> lines;

    Rig(Yard yard, const std::vector<Spawn>& parked, Side side = Side::Player)
        : scope(ground_of(yard)), sim(battle_of(parked, side)), spawned(sim.units().size()) {
        sim.door_notes([this](const sim::DoorNote& note) {
            lines.push_back(game::door_note_line(sim, note));
        });
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;
    Rig(Rig&&) = delete;
    Rig& operator=(Rig&&) = delete;
    ~Rig() = default;

    [[nodiscard]] const Unit& unit(std::uint32_t id) const { return *sim.find(UnitId{id}); }
    [[nodiscard]] std::size_t made() const { return sim.units().size() - spawned; }
    void build(UnitKind kind, std::uint32_t batch = 0) {
        sim.enqueue(Order{UnitId{kFactory}, sim::orders::Build{kind, batch}});
    }
    void run(int ticks) {
        for (int t = 0; t < ticks; ++t) {
            sim.step();
        }
    }
};

const int kTankTicks = int{sim::spec_of(UnitKind::Tank).build_ticks};
const int kTankCost = int{sim::spec_of(UnitKind::Tank).cost()};

[[nodiscard]] Spawn at_door(UnitKind kind, Side side = Side::Player) {
    return Spawn{kind, side, kDoorX, kDoorY};
}

} // namespace

// ------------------------------------------------------------------------------------ it is moved

TEST(DoorSweep, AScavengerParkedOnTheDoorDoesNotStopATank) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::Scavenger)});
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 90);
    ASSERT_EQ(rig.made(), 1U) << "the tank is built, three seconds late at most";
    EXPECT_EQ(rig.sim.units().back().kind, UnitKind::Tank);
    EXPECT_TRUE(rig.unit(kParked).alive) << "moved, not lost";
    EXPECT_GT(rig.unit(kParked).x.floor_int(), kDoorX);
    EXPECT_EQ(rig.unit(kFactory).queue.count, 0);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_EQ(rig.lines.front(), "sweep: scavenger 2 (111,104) -> (112,104) for tank at (111,104)");
}

TEST(DoorSweep, TheAliensFactoryDoesTheSame) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::Scavenger, Side::Enemy)}, Side::Enemy);
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 90);
    EXPECT_EQ(rig.made(), 1U);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_EQ(rig.lines.front(), "sweep: scavenger 2 (111,104) -> (112,104) for tank at (111,104)")
        << "of the factory's own side, so not \"enemy\"";
}

TEST(DoorSweep, ABatchComesOutOneAfterAnotherEachMovedForTheNext) {
    Rig rig(Yard::OneDoor, {});
    for (int n = 0; n < 3; ++n) {
        rig.build(UnitKind::Tank, 7);
    }
    rig.run((3 * kTankTicks) + 300);
    EXPECT_EQ(rig.made(), 3U) << "each stands on the only door until the next is finished";
    EXPECT_EQ(int{rig.sim.ore(Side::Player)}, kBank - (3 * kTankCost));
}

TEST(DoorSweep, ADeployedTurretComesDownStepsOffAndDeploysAgain) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::DeployedTurret)});
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 600);
    EXPECT_EQ(rig.made(), 1U);
    EXPECT_EQ(rig.unit(kParked).kind, UnitKind::DeployedTurret);
    EXPECT_GT(rig.unit(kParked).x.floor_int(), kDoorX);
}

// --------------------------------------------------------------------------- it refuses, and waits

TEST(DoorSweep, ADeployedScavengerRefusesByNameOnceAndTheQueueWaits) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::DeployedScavenger)});
    rig.build(UnitKind::Tank, 7);
    rig.build(UnitKind::Tank, 7);
    int payments = 0;
    int bank = kBank;
    for (int t = 0; t < 5 * kTankTicks; ++t) {
        rig.sim.step();
        const int now = rig.sim.ore(Side::Player); // the deployed scavenger only ever adds to it
        payments += now < bank ? 1 : 0;
        bank = now;
        if (t > kTankTicks) {
            ASSERT_EQ(int{rig.unit(kFactory).queue.left}, 1) << "never counted again, tick " << t;
            ASSERT_EQ(int{rig.unit(kFactory).queue.count}, 2);
        }
    }
    EXPECT_EQ(payments, 1) << "the finished tank is paid for once, the second not yet";
    EXPECT_TRUE(rig.unit(kFactory).queue.waits);
    EXPECT_EQ(rig.made(), 0U);
    ASSERT_EQ(rig.lines.size(), 1U) << "once, not every cycle";
    EXPECT_EQ(rig.lines.front(), "sweep: refused, deployed scavenger 2 holds (111,104): tank waits "
                                 "for room at factory 1");
}

TEST(DoorSweep, ABuildingOnTheDoorRefusesByName) {
    Rig rig(Yard::Plot, {at_door(UnitKind::Power)});
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 300);
    EXPECT_EQ(rig.made(), 0U);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_EQ(rig.lines.front(),
              "sweep: refused, power 2 holds (111,104): tank waits for room at factory 1");
}

TEST(DoorSweep, AnEnemyOnTheDoorIsNotMovedAndIsNamed) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::Constructor, Side::Enemy)});
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 300);
    EXPECT_EQ(rig.made(), 0U);
    EXPECT_FALSE(rig.unit(kParked).aside.walking);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_NE(rig.lines.front().find("refused, enemy constructor 2 holds (111,104)"),
              std::string::npos)
        << rig.lines.front();
}

TEST(DoorSweep, TheUnitHeDrivesIsHisToMoveAndTheTankArrivesWhenHeLetsGo) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::Tank), {UnitKind::Tank, Side::Player, 140, 140}});
    rig.sim.enqueue(Order{UnitId{kParked}, sim::orders::TakeControl{}});
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 200);
    EXPECT_EQ(rig.made(), 0U);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_NE(rig.lines.front().find("refused, the driven tank 2 holds (111,104)"),
              std::string::npos)
        << rig.lines.front();
    rig.sim.enqueue(Order{UnitId{3}, sim::orders::TakeControl{}});
    rig.run(200);
    EXPECT_EQ(rig.made(), 1U) << "a refusal is not the end: nobody drives it now, so it is moved";
}

TEST(DoorSweep, AVehicleWithNowhereToGoIsNamed) {
    Rig rig(Yard::Closed, {at_door(UnitKind::Scavenger)});
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 300);
    EXPECT_EQ(rig.made(), 0U);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_EQ(
        rig.lines.front(),
        "sweep: refused, scavenger 2 cannot leave (111,104): tank waits for room at factory 1");
}

TEST(DoorSweep, AYardWithNoGroundSaysSo) {
    Rig rig(Yard::Solid, {});
    rig.build(UnitKind::Tank);
    rig.run(kTankTicks + 300);
    EXPECT_EQ(rig.made(), 0U);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_EQ(rig.lines.front(), "sweep: refused, no ground in the yard holds a unit: tank waits "
                                 "for room at factory 1");
}

TEST(DoorSweep, OneThatWillNotGoIsToldAFewTimesAndNoMore) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::Scavenger)});
    rig.build(UnitKind::Tank);
    for (int t = 0; t < kTankTicks + 3000; ++t) {
        rig.sim.step();
        if (rig.unit(kParked).aside.walking) { // somebody keeps telling it to stand there
            rig.sim.enqueue(Order{UnitId{kParked}, sim::orders::Stop{}});
        }
    }
    EXPECT_LE(rig.lines.size(), static_cast<std::size_t>(sim::kSweepTries) + 1U);
}

// ------------------------------------------------------------------------------- nothing to change

TEST(DoorSweep, WithRoomBesideTheDoorNobodyIsMovedAndNothingIsSaid) {
    Rig rig(Yard::Open, {{UnitKind::Scavenger, Side::Player, 97, 97}});
    rig.build(UnitKind::Tank);
    const sim::Fixed x = rig.unit(kParked).x;
    rig.run(kTankTicks + 1);
    EXPECT_EQ(rig.made(), 1U) << "the next free tile, on the tick it is finished, as ever";
    EXPECT_EQ(rig.unit(kParked).x, x);
    EXPECT_TRUE(rig.lines.empty());
}

TEST(DoorSweep, ABattleWithNothingOnTheDoorHashesAsBeforeG190) {
    Rig rig(Yard::Open, {{UnitKind::Tank, Side::Player, 120, 120}});
    rig.build(UnitKind::Scavenger, 7);
    rig.build(UnitKind::Scavenger, 7);
    rig.run(1500);
    EXPECT_EQ(rig.made(), 2U);
    EXPECT_EQ(rig.sim.state_hash(), 1929963267461943365ULL) << "the library of 2fabc3a says so";
}

TEST(DoorSweep, ASweepReplaysToTheSameHashWithNobodyListening) {
    std::uint64_t hash = 0;
    for (const bool listening : {true, false}) {
        Rig rig(Yard::OneDoor, {at_door(UnitKind::Scavenger)});
        if (!listening) {
            rig.sim.door_notes({});
        }
        rig.build(UnitKind::Tank);
        rig.run(kTankTicks + 20);
        EXPECT_TRUE(listening || rig.sim.state_hash() == hash);
        hash = rig.sim.state_hash();
    }
}

// ---------------------------------------------------------------------------------- what he is
// told

TEST(DoorSweep, TheNoticeLineAndTheInfoPanelSayItWaitsForRoom) {
    Rig rig(Yard::OneDoor, {at_door(UnitKind::DeployedScavenger)});
    game::RoomNotice notice;
    const game::Factions factions = game::factions_for(false);
    const auto panel = [&rig](bool own) {
        const std::vector<std::string> lines
            = game::unit_facts(rig.unit(kFactory), game::Faction::Human, own);
        return std::count(lines.begin(), lines.end(), "WAITING FOR ROOM");
    };
    rig.build(UnitKind::Tank);
    std::vector<std::string> said;
    for (int t = 0; t < kTankTicks + 600; ++t) {
        if (t == kTankTicks - 5) {
            EXPECT_EQ(panel(true), 0) << "not while it is building";
        }
        rig.sim.step();
        if (const std::optional<std::string> line = notice.update(rig.sim, factions)) {
            said.push_back(*line);
        }
    }
    ASSERT_EQ(said.size(), 1U);
    EXPECT_EQ(said.front(), "Waiting for room. The factory has no place to put a tank.");
    EXPECT_EQ(panel(true), 1);
    EXPECT_EQ(panel(false), 0) << "the enemy's is not told of";
}

} // namespace protekt

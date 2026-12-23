// G119: NOTHING BLOCKS A VEHICLE -- a friend on the goal gets shoved, and a follower keeps off it.
//
// Harri, watched live: "There is a service truck following a scavenger. The scavenger is
// scavenging. The service truck is standing over the last piece of scrap. The scavenger is waiting
// for the service truck to move. Nothing is happening."
//
// The cause: a standing friend is planned AROUND (G13), and a friend whose body covers the goal's
// tile closes that tile to the planner, so the route ends BESIDE the pile (`Route::ring_goal`) --
// one body-gap short of the one tile collection needs -- and the drive ends there for good. The
// fix is two halves: the unit parked at a ring goal shoves the friend off it
// (`clear_goal_of_friends`), and a follower keeps off its leader's goal (`keep_off_goal`).
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../tests/level_ground.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr int kPileX = 60;
constexpr int kPileY = 60;
constexpr int kBound = 900; ///< ticks: 30 s, a trip of ten tiles and a shove with a wide margin

Fixed corner(int tile) { return Fixed::from_raw(tile * Fixed::kOne); }

struct Scene {
    Sim sim;
    UnitId scavenger{};
    UnitId other{};
    std::vector<std::string> lines; ///< the scavenger's trace, one line a tick
};

/// A scavenger `gap` tiles west of a pile, and a unit of `kind` and `side` standing exactly on it.
[[nodiscard]] Scene scene(UnitKind kind, Side side = Side::Player, int gap = 10) {
    Scenario scenario{};
    scenario.seed = 42;
    scenario.objectives = {};
    scenario.spawns.push_back(Spawn{UnitKind::Recycler, Side::Player, kPileX - 10, kPileY - 8});
    scenario.spawns.push_back(Spawn{UnitKind::Scavenger, Side::Player, kPileX - gap, kPileY});
    scenario.spawns.push_back(Spawn{kind, side, kPileX, kPileY});
    scenario.scrap.push_back(Scrap{corner(kPileX), corner(kPileY)});
    Scene out{};
    out.sim = Sim::create(scenario);
    out.scavenger = out.sim.units().at(1).id;
    out.other = out.sim.units().at(2).id;
    return out;
}

void watch(Scene& s) {
    constexpr std::uint64_t seed = 42;
    s.sim.trace([&s](const UnitTick& tick) { s.lines.push_back(trace_line(tick, seed)); },
                s.scavenger);
}

[[nodiscard]] int count(const Scene& s, const std::string& needle) {
    int n = 0;
    for (const std::string& line : s.lines) {
        n += line.find(needle) != std::string::npos ? 1 : 0;
    }
    return n;
}

/// Ticks until the pile is gone, or -1 inside `kBound`.
[[nodiscard]] int ticks_to_collect(Sim& sim) {
    for (int tick = 0; tick < kBound; ++tick) {
        if (sim.scraps().empty()) {
            return tick;
        }
        sim.step();
    }
    return -1;
}

[[nodiscard]] bool moved(const Unit& a, const Unit& b) {
    return a.x.raw != b.x.raw || a.y.raw != b.y.raw;
}

// ---- 1. HIS SCENE: a friendly vehicle parked on the pile ----

TEST(ShoveGoal, ATruckParkedOnThePileIsShovedOffAndTheScrapIsCollected) {
    const world::ScopedGround guard(testing::level_ground());
    Scene s = scene(UnitKind::ServiceTruck);
    watch(s);
    const Unit before = *s.sim.find(s.other);
    EXPECT_GE(ticks_to_collect(s.sim), 0) << "the scavenger waited on the truck for ever";
    const Unit& truck = *s.sim.find(s.other);
    EXPECT_TRUE(truck.alive);
    EXPECT_TRUE(moved(truck, before)) << "the truck is still where it was";
    EXPECT_EQ(count(s, "shove refused"), 0);
    EXPECT_GE(count(s, "goal:" + std::to_string(s.other.value) + ":shoved"), 1)
        << "the shove is said by name";
    EXPECT_EQ(s.sim.collected(Side::Player), 1U);
}

TEST(ShoveGoal, AnyFriendlyVehicleOnThePileIsShoved) {
    const world::ScopedGround guard(testing::level_ground());
    for (UnitKind kind : {UnitKind::Tank, UnitKind::Constructor, UnitKind::Scavenger}) {
        Scene s = scene(kind);
        EXPECT_GE(ticks_to_collect(s.sim), 0) << "kind " << static_cast<int>(kind);
    }
}

TEST(ShoveGoal, TheShoveIsTheSameEveryTime) {
    const world::ScopedGround guard(testing::level_ground());
    Scene a = scene(UnitKind::ServiceTruck);
    Scene b = scene(UnitKind::ServiceTruck);
    EXPECT_EQ(ticks_to_collect(a.sim), ticks_to_collect(b.sim));
    EXPECT_EQ(a.sim.find(a.other)->x.raw, b.sim.find(b.other)->x.raw);
    EXPECT_EQ(a.sim.find(a.other)->y.raw, b.sim.find(b.other)->y.raw);
    EXPECT_EQ(a.sim.state_hash(), b.sim.state_hash());
}

// ---- 2. NEVER A BUILDING, NEVER A HOSTILE ----

TEST(ShoveGoal, AnEnemyOnThePileIsNeverShovedByTheGoalShove) {
    const world::ScopedGround guard(testing::level_ground());
    // The foe (the LOWER id) and a friend both stand on the pile: the friend is what the goal
    // shove moves, the foe is attacked by nobody here and is not named.
    Scenario scenario{};
    scenario.seed = 42;
    scenario.objectives = {};
    scenario.spawns.push_back(Spawn{UnitKind::Recycler, Side::Player, kPileX - 10, kPileY - 8});
    scenario.spawns.push_back(Spawn{UnitKind::Scavenger, Side::Player, kPileX - 10, kPileY});
    scenario.spawns.push_back(Spawn{UnitKind::ServiceTruck, Side::Enemy, kPileX, kPileY});
    scenario.spawns.push_back(Spawn{UnitKind::ServiceTruck, Side::Player, kPileX, kPileY});
    scenario.scrap.push_back(Scrap{corner(kPileX), corner(kPileY)});
    Scene s{};
    s.sim = Sim::create(scenario);
    s.scavenger = s.sim.units().at(1).id;
    const UnitId foe = s.sim.units().at(2).id;
    const UnitId mate = s.sim.units().at(3).id;
    watch(s);
    for (int tick = 0; tick < 600; ++tick) {
        s.sim.step();
    }
    EXPECT_EQ(count(s, "goal:" + std::to_string(foe.value) + ':'), 0)
        << "a foe is not a friend: the goal shove never names it";
    EXPECT_GE(count(s, "goal:" + std::to_string(mate.value) + ":shoved"), 1)
        << "the friend beside it is shoved as ever";
}

TEST(ShoveGoal, ABuildingOnThePileIsNeverShoved) {
    const world::ScopedGround guard(testing::level_ground());
    Scene s = scene(UnitKind::Factory);
    watch(s);
    const Unit before = *s.sim.find(s.other);
    for (int tick = 0; tick < 600; ++tick) {
        s.sim.step();
    }
    EXPECT_FALSE(moved(*s.sim.find(s.other), before));
    EXPECT_TRUE(s.sim.find(s.other)->alive);
    EXPECT_EQ(count(s, "goal:"), 0);
}

// ---- 3. NO SHOVE INTO A WALL: refused, and SAID ----

/// A corridor one tile wide, y = kPileY, x = kPileX-5 .. kPileX, in a field of craters: the pile
/// is at its dead end, the truck on it, the scavenger beside it and a constructor behind that --
/// so every tile the truck could be shoved to (the rings round the pile, to four tiles) is a
/// crater or a body.
[[nodiscard]] world::MapGround corridor() {
    world::MapGround ground = testing::level_ground();
    for (int y = 0; y < ground.height; ++y) {
        for (int x = 0; x < ground.width; ++x) {
            const bool lane = y == kPileY && x >= kPileX - 5 && x <= kPileX;
            if (!lane) {
                ground.tiles.at((static_cast<std::size_t>(y) * ground.width) + x).terrain
                    = world::Terrain::Crater;
            }
        }
    }
    return ground;
}

TEST(ShoveGoal, AShoveWithNowhereToGoIsRefusedAndSaidNotSilent) {
    const world::ScopedGround guard(corridor());
    Scenario scenario{};
    scenario.seed = 42;
    scenario.objectives = {};
    scenario.spawns.push_back(Spawn{UnitKind::Scavenger, Side::Player, kPileX - 1, kPileY});
    scenario.spawns.push_back(Spawn{UnitKind::ServiceTruck, Side::Player, kPileX, kPileY});
    scenario.spawns.push_back(Spawn{UnitKind::Constructor, Side::Player, kPileX - 3, kPileY});
    scenario.scrap.push_back(Scrap{corner(kPileX), corner(kPileY)});
    Scene s{};
    s.sim = Sim::create(scenario);
    s.scavenger = s.sim.units().at(0).id;
    s.other = s.sim.units().at(1).id;
    watch(s);
    const Unit before = *s.sim.find(s.other);
    for (int tick = 0; tick < 200; ++tick) {
        s.sim.step();
        if (tick == protekt::sim::kScavengeTryTicks - 10) {
            // G133: before the try period the pile stays where it lies, under the truck.
            EXPECT_FALSE(s.sim.scraps().empty());
        }
    }
    EXPECT_FALSE(moved(*s.sim.find(s.other), before)) << "it was shoved into a wall or a body";
    // G133 MOVED THIS: the truck holds the pile's tile and the scavenger waits a tile and a half
    // off, which is the very case emergency reach is for -- after the try period it takes the
    // piece without shoving anyone. Until then (the check above) it waited for ever.
    EXPECT_TRUE(s.sim.scraps().empty()) << "emergency reach should have taken it";
    EXPECT_GE(count(s, "shove refused"), 2) << "the mover keeps trying, and says so each time";
    EXPECT_EQ(count(s, ":shoved"), 0);
}

// ---- 4. THE CAUSE: a follower keeps off its leader's goal ----

TEST(ShoveGoal, AFollowerNeverParksOnItsLeadersPile) {
    const world::ScopedGround guard(testing::level_ground());
    // The leader three tiles short of the pile, the truck on it and told to follow: the truck is
    // inside the follow radius, so before G119 it held right there -- on the pile.
    Scene s = scene(UnitKind::ServiceTruck, Side::Player, 3);
    watch(s);
    s.sim.enqueue(Order{s.other, orders::Follow{s.scavenger}});
    EXPECT_GE(ticks_to_collect(s.sim), 0);
    EXPECT_EQ(count(s, "goal:"), 0) << "the follower got out of the way on its own: no shove";
    const Unit& truck = *s.sim.find(s.other);
    const double dx = static_cast<double>(truck.x.raw) / Fixed::kOne - (kPileX + 0.5);
    const double dy = static_cast<double>(truck.y.raw) / Fixed::kOne - (kPileY + 0.5);
    EXPECT_GE(dx * dx + dy * dy, 4.0 - 1e-9) << "the truck stands within two tiles of the pile";
    EXPECT_EQ(truck.stance, Stance::Follow) << "and it is still following";
}

} // namespace
} // namespace protekt::sim

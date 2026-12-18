#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

/// Turrets are deployable: unmounted they crawl but cannot fire; after kMountTicks of unbroken
/// stillness they are mounted and fire; a move order on a mounted turret first spends
/// kUnmountTicks unmounting (no movement). Tanks are unaffected.
namespace protekt::sim {
namespace {

struct Spot {
    Side side;
    UnitKind kind;
    int x;
    int y;
};

[[nodiscard]] Sim field(const std::vector<Spot>& spots) {
    Scenario scenario{};
    scenario.seed = 42;
    for (const Spot& s : spots) {
        Spawn spawn{};
        spawn.side = s.side;
        spawn.kind = s.kind;
        spawn.tile_x = s.x;
        spawn.tile_y = s.y;
        scenario.spawns.push_back(spawn);
    }
    return Sim::create(scenario);
}

Fixed tile(int v) { return Fixed::from_int(v); }

/// Steps one tick; reports whether `shooter` fired and whether it changed position.
struct Tick1 {
    bool fired;
    bool moved;
};
Tick1 step_watch(Sim& sim, UnitId shooter) {
    const Fixed x = sim.find(shooter)->x;
    const Fixed y = sim.find(shooter)->y;
    sim.step();
    Tick1 out{false, sim.find(shooter)->x != x || sim.find(shooter)->y != y};
    for (const Sim::Shot& shot : sim.shots()) {
        out.fired = out.fired || shot.shooter == shooter;
    }
    return out;
}

// Turret at (100,100), a harmless enemy recycler (once a factory: 8 x 8 since round 19, L2) 8 tiles
// off: in the turret's range for the whole of every test, and unarmed, so nothing shoots back.
const std::vector<Spot> kTurretField
    = {{Side::Player, UnitKind::Turret, 100, 100}, {Side::Enemy, UnitKind::Recycler, 100, 108}};

TEST(Mount, ASpawnedTurretIsMountedAndFires) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    EXPECT_TRUE(is_mounted(*sim.find(turret)));
    EXPECT_TRUE(observe(sim, Side::Player).own[0].mounted);
    bool fired = false;
    // N9: a gun finds its target on a beat (`kThinkBeatTicks`), so the first bolt can leave up to a
    // beat after the tick the unit is ready, and then has to arrive: 60 ticks (it was 40).
    for (int t = 0; t < 60; ++t) {
        fired = step_watch(sim, turret).fired || fired;
    }
    EXPECT_TRUE(fired);
    EXPECT_LT(sim.units()[1].hp, kRecyclerHp);
}

TEST(Mount, AMovingTurretFiresNothing) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < kUnmountTicks; ++t) {
        EXPECT_FALSE(step_watch(sim, turret).fired) << "unmounting, tick " << t;
    }
    for (int t = 0; t < 120; ++t) {
        const Tick1 r = step_watch(sim, turret);
        EXPECT_TRUE(r.moved) << "tick " << t;
        EXPECT_FALSE(r.fired) << "tick " << t;
    }
    EXPECT_EQ(sim.units()[1].hp, kRecyclerHp);
    EXPECT_FALSE(observe(sim, Side::Player).own[0].mounted);
}

TEST(Mount, AStoppedTurretFiresExactlyAtMountTicks) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < 20; ++t) {
        sim.step();
    }
    sim.enqueue(Order{turret, orders::Stop{}});
    int since_move = 0; // ticks since the last tick on which it moved
    int first_shot = -1;
    for (int t = 0; t < 200 && first_shot < 0; ++t) {
        const Tick1 r = step_watch(sim, turret);
        since_move = r.moved ? 0 : since_move + 1;
        if (r.fired) {
            first_shot = since_move;
        }
    }
    // N9: NEVER BEFORE `kMountTicks` (the half that matters) and now within one beat after it: the
    // turret finds its target on its beat (`kThinkBeatTicks`) rather than the tick it is mounted.
    // It was `EXPECT_EQ(first_shot, kMountTicks)`: 90 exactly; this run's is 100.
    EXPECT_GE(first_shot, static_cast<int>(kMountTicks));
    EXPECT_LE(first_shot, static_cast<int>(kMountTicks) + kThinkBeatTicks);
}

TEST(Mount, MovingResetsTheClock) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < 10; ++t) {
        sim.step();
    }
    sim.enqueue(Order{turret, orders::Stop{}});
    for (int t = 0; t < 60; ++t) { // 60 still ticks: not yet mounted
        EXPECT_FALSE(step_watch(sim, turret).fired);
    }
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < 3; ++t) {
        sim.step();
    }
    sim.enqueue(Order{turret, orders::Stop{}});
    int since_move = 0;
    int first_shot = -1;
    for (int t = 0; t < 200 && first_shot < 0; ++t) {
        const Tick1 r = step_watch(sim, turret);
        since_move = r.moved ? 0 : since_move + 1;
        if (r.fired) {
            first_shot = since_move;
        }
    }
    // N9: not before `kMountTicks`, and within a beat of it (it was exactly `kMountTicks`; 92 now).
    EXPECT_GE(first_shot, static_cast<int>(kMountTicks))
        << "the 60 earlier still ticks do not count";
    EXPECT_LE(first_shot, static_cast<int>(kMountTicks) + kThinkBeatTicks);
}

TEST(Mount, TanksStillFireOnTheMove) {
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::HoverTank}) {
        // Round 19, L2: a FACTORY centred (100, 108) as it always was (8 x 8, so its corner is
        // (96, 104)): a bolt aimed at it is flat and only a factory's tall body is struck on this
        // slope, and the shots below are counted off the sim's own reports.
        Sim sim
            = field({{Side::Player, kind, 100, 100}, {Side::Enemy, UnitKind::Factory, 96, 104}});
        const UnitId tank = sim.units()[0].id;
        const UnitId target = sim.units()[1].id;
        sim.enqueue(Order{tank, orders::MoveTo{tile(130), tile(100)}});
        int shots = 0;
        for (int t = 0; t < 60; ++t) {
            // G100: a unit driving to a point does not pick targets on its own (attack-move is a
            // separate primitive); the TRIGGER is what fires on the move, and a tank, unlike a
            // turret, is never unmounted so it always may.
            sim.enqueue(Order{tank, orders::FocusFire{target}});
            const Tick1 r = step_watch(sim, tank);
            shots += r.fired && r.moved ? 1 : 0;
        }
        EXPECT_GE(shots, 2);
        EXPECT_TRUE(observe(sim, Side::Player).own[0].mounted) << "a tank is never unmounted";
    }
}

TEST(Mount, ATurretManualShotNeedsMountingToo) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < 30; ++t) {
        sim.step(); // the opening reload is long over
    }
    sim.enqueue(Order{turret, orders::FireTowards{Fixed{}, Fixed::from_int(1), UnitId{}, Fixed{}}});
    sim.step();
    EXPECT_TRUE(sim.projectiles().empty());
}

/// Moves the (mounted) turret off with a MoveTo and steps until it has gone `moved_ticks` ticks
/// past the unmount; returns nothing, the turret is then crawling.
void unmount_and_crawl(Sim& sim, UnitId turret) {
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < kUnmountTicks + 5; ++t) {
        sim.step();
    }
}

TEST(Unmount, AMoveOrderOnAMountedTurretUnmountsForExactlyKUnmountTicksWithoutMoving) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    const Fixed x0 = sim.find(turret)->x;
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < kUnmountTicks; ++t) {
        const Tick1 r = step_watch(sim, turret);
        EXPECT_FALSE(r.moved) << "tick " << t;
        EXPECT_FALSE(r.fired) << "tick " << t;
        EXPECT_EQ(sim.find(turret)->x, x0);
    }
    EXPECT_FALSE(is_mounted(*sim.find(turret)));
    EXPECT_TRUE(step_watch(sim, turret).moved) << "the tick after the unmount it crawls";
}

TEST(Unmount, StopDuringTheUnmountMountsAgainAfterAFullStillnessNotBefore) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    for (int t = 0; t < 40; ++t) {
        sim.step();
    }
    sim.enqueue(Order{turret, orders::Stop{}});
    int first_shot = -1;
    for (int t = 1; t <= 200 && first_shot < 0; ++t) {
        const Tick1 r = step_watch(sim, turret);
        EXPECT_FALSE(r.moved);
        if (r.fired) {
            first_shot = t;
        }
    }
    // N9: not before `kMountTicks`, and within a beat of it (it was exactly `kMountTicks`; 95 now).
    EXPECT_GE(first_shot, static_cast<int>(kMountTicks))
        << "the unmount progress is discarded: a full still period, counted from the Stop";
    EXPECT_LE(first_shot, static_cast<int>(kMountTicks) + kThinkBeatTicks);
}

TEST(Unmount, AnUnmountedTurretThatIsStoppedAndMovedAgainMovesAtOnce) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    unmount_and_crawl(sim, turret);
    sim.enqueue(Order{turret, orders::Stop{}});
    for (int t = 0; t < 30; ++t) {
        sim.step(); // 30 still ticks: not mounted yet
    }
    sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}});
    EXPECT_TRUE(step_watch(sim, turret).moved);
}

TEST(Unmount, ADrivenTurretStandingStillStaysMountedAndFires) {
    // The driver sends a MoveTo to its own tile every tick at zero throttle: not a move.
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    bool fired = false;
    for (int t = 0; t < 120; ++t) {
        sim.enqueue(Order{turret, orders::MoveTo{tile(100), tile(100)}});
        fired = step_watch(sim, turret).fired || fired;
    }
    EXPECT_TRUE(is_mounted(*sim.find(turret)));
    EXPECT_TRUE(fired);
}

TEST(Unmount, ADrivenTurretThrottledFromStandstillMountsAgainAfterKMountTicksStill) {
    Sim sim = field(kTurretField);
    const UnitId turret = sim.units()[0].id;
    for (int t = 0; t < kUnmountTicks + 10; ++t) {
        sim.enqueue(Order{turret, orders::MoveTo{tile(130), tile(100)}}); // throttle held
        sim.step();
    }
    EXPECT_FALSE(is_mounted(*sim.find(turret)));
    EXPECT_GT(sim.find(turret)->x.raw, tile(100).raw) << "it has started to crawl";
    sim.enqueue(Order{turret, orders::MoveTo{sim.find(turret)->x, tile(100)}}); // throttle released
    for (int t = 0; t < kMountTicks + 2; ++t) {
        sim.enqueue(Order{turret, orders::Stop{}});
        sim.step();
    }
    EXPECT_TRUE(is_mounted(*sim.find(turret)));
}

// ---------------------------------------------------------------- escort: a turret follows

TEST(Unmount, ATurretGivenFollowUnmountsCrawlsAfterAMovingTankAndRemountsWhenItHolds) {
    Sim sim = field({{Side::Player, UnitKind::Turret, 100, 100},
                     {Side::Player, UnitKind::Tank, 102, 100},
                     {Side::Enemy, UnitKind::Recycler, 100, 108}});
    const UnitId turret = sim.units()[0].id;
    const UnitId tank = sim.units()[1].id;
    sim.enqueue(Order{turret, orders::Follow{tank}});
    sim.enqueue(Order{tank, orders::MoveTo{tile(140), tile(100)}});
    const Fixed x0 = sim.find(turret)->x;
    for (int t = 0; t < kUnmountTicks; ++t) {
        sim.step();
        EXPECT_EQ(sim.find(turret)->x, x0) << "unmounting, tick " << t;
    }
    auto gap2 = [&sim, turret, tank] {
        const std::int64_t dx = sim.find(turret)->x.raw - sim.find(tank)->x.raw;
        const std::int64_t dy = sim.find(turret)->y.raw - sim.find(tank)->y.raw;
        return dx * dx + dy * dy;
    };
    for (int t = 0; t < 2400; ++t) {
        sim.step();
    }
    EXPECT_GT(sim.find(turret)->x.raw, x0.raw) << "the turret crawled after the tank";
    const std::int64_t radius = static_cast<std::int64_t>(kFollowRadiusTiles) << Fixed::kShift;
    EXPECT_LE(gap2(), (radius + Fixed::kOne) * (radius + Fixed::kOne))
        << "and holds within the follow radius";
    EXPECT_TRUE(is_mounted(*sim.find(turret))) << "it remounted once the tank stopped";
}

TEST(Mount, TwoSameSeedRunsAgree) {
    auto run = [] {
        Sim sim = field(kTurretField);
        const UnitId turret = sim.units()[0].id;
        sim.enqueue(Order{turret, orders::MoveTo{tile(120), tile(100)}});
        for (int t = 0; t < 400; ++t) {
            if (t == 100) {
                sim.enqueue(Order{turret, orders::Stop{}});
            }
            sim.step();
        }
        return sim.state_hash();
    };
    EXPECT_EQ(run(), run());
}

} // namespace
} // namespace protekt::sim

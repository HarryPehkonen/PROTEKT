// G39: THE HELD MOVE. His tick-30796 dump: u2, a tank at hp 20, read `stance=move` from tick 829 to
// the end and stood on one spot for ~12 000 ticks until a service truck healed it. Not a stall and
// not an unroutable order: `Interaction::tend` sends a wounded tank (hp <= retreat_hp) to its
// factory with a `MoveTo` every frame (`move 2 983040 589824`, tile 15,9), over any `follow` he
// gave it. The factory's tile is a building -- a RING goal -- and the plan ended the drive on the
// FAR edge of the goal set (`nearest + 1` rings), where `steer` calls a spent route "arrived"
// (`stall_ticks = 0; return;`, sim.cpp): 6.0035 tiles from the factory's centre, 0.0035 outside
// `kRepairRadiusTiles`. Nobody mends it, `return_hp` is never reached, and the standing follow is
// never restored.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "protekt/app/dump.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/sim/route.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"
#include "slow_tests.hpp"

namespace protekt::sim {
namespace {

namespace fs = std::filesystem;

struct Retreat {
    int hp_at_end{};
    int ticks_standing{};    ///< ticks it stood on a `MoveTo` without moving
    double metres_off{};     ///< tiles from the factory's centre at the end
    bool order_held{};       ///< `stance == MoveTo` at the end
    int ticks_to_mended{-1}; ///< tick it reached `kMendedHp`, -1 if it never did
};

inline constexpr int kMendedHp = 80; // `UtilityTuning::return_hp`

/// His wounded tank (hp 20) from (`from_x`, `from_y`) with a SERVICE BAY where his factory was,
/// (15,9) (G155: the factory no longer mends), ordered to its centre EVERY TICK as
/// `Interaction::tend` does for a tank at or under `retreat_hp`.
[[nodiscard]] Retreat his_retreat(int from_x, int from_y, int ticks) {
    std::string text;
    const fs::path path = fs::path(PROTEKT_SOURCE_DIR) / "tests" / "data" / "g30"
                          / "protekt-dump-seed42-tick30796.txt";
    Retreat out;
    if (!app::read_file(path, text)) {
        ADD_FAILURE() << "the dump is not readable";
        return out;
    }
    const auto dump = app::parse_dump(text);
    if (!dump) {
        ADD_FAILURE() << "the dump does not parse";
        return out;
    }
    const app::MapParse map = app::parse_map(dump->map.text);
    if (!map.ok) {
        ADD_FAILURE() << map.error;
        return out;
    }
    const world::ScopedGround ground(app::map_ground(map.map));
    Scenario scenario{};
    scenario.seed = dump->seed;
    scenario.spawns.push_back(Spawn{UnitKind::ServiceBay, Side::Player, 15, 9});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, from_x, from_y, 20});
    Sim sim = Sim::create(scenario);
    UnitId tank{};
    Fixed fx{};
    Fixed fy{};
    for (const Unit& u : sim.units()) {
        if (u.kind == UnitKind::Tank) {
            tank = u.id;
        } else if (u.kind == UnitKind::ServiceBay) {
            fx = u.x;
            fy = u.y;
        }
    }
    for (int i = 0; i < ticks; ++i) {
        const Unit* u = sim.find(tank);
        if (u->hp <= 20) { // tend(): at or under retreat_hp, every frame
            sim.enqueue(Order{tank, orders::MoveTo{fx, fy}});
        }
        const bool was_moving = u->vx.raw != 0 || u->vy.raw != 0;
        sim.step();
        u = sim.find(tank);
        if (!was_moving && u->vx.raw == 0 && u->vy.raw == 0 && u->stance == Stance::MoveTo) {
            ++out.ticks_standing;
        }
        if (u->hp >= kMendedHp && out.ticks_to_mended < 0) {
            out.ticks_to_mended = i;
            break;
        }
    }
    const Unit* u = sim.find(tank);
    out.hp_at_end = u->hp;
    out.order_held = u->stance == Stance::MoveTo;
    const double gx = static_cast<double>(u->x.raw - fx.raw) / Fixed::kOne;
    const double gy = static_cast<double>(u->y.raw - fy.raw) / Fixed::kOne;
    out.metres_off = std::sqrt(gx * gx + gy * gy);
    return out;
}

/// A drawn map: '#' cannot be entered, anything else can. Off the drawing is open.
struct Drawn {
    std::vector<std::string> rows;
    [[nodiscard]] std::int64_t factor(int x, int y) const noexcept {
        if (y < 0 || y >= static_cast<int>(rows.size()) || x < 0
            || x >= static_cast<int>(rows[static_cast<std::size_t>(y)].size())) {
            return Fixed::kOne;
        }
        return rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] == '#' ? 0
                                                                                     : Fixed::kOne;
    }
};

[[nodiscard]] int chebyshev(TileXY a, TileXY b) {
    return std::max(std::abs(static_cast<int>(a.x) - b.x), std::abs(static_cast<int>(a.y) - b.y));
}

TEST(HeldMove, ADriveToABuildingEndsOnTheNearestGroundNotOneRingFurtherOut) {
    // RED before G39: the goal set was `nearest + 1` rings and the search stopped at the first tile
    // of it, the near edge: this drive ended at ring 2 (measured, (22,20)).
    Drawn ground;
    ground.rows.assign(40, std::string(40, '.'));
    ground.rows[20][20] = '#'; // the goal: a tile no unit can enter
    Route route{};
    ASSERT_TRUE(plan_route(ground, TileXY{35, 20}, TileXY{20, 20}, route));
    ASSERT_GT(route.count, 0);
    EXPECT_TRUE(route.ring_goal);
    EXPECT_EQ(chebyshev(route.points.at(route.count - 1U), TileXY{20, 20}), 1);
}

TEST(HeldMove, WhenTheNearestGroundIsWalledInTheWiderRingIsStillReached) {
    // The fallback is a fallback: the one open ring-1 tile (21,20) is sealed in, so the tight set
    // has no way, and the plan ends on ring 2 as it always did. (NOT red: this passes before.)
    Drawn ground;
    ground.rows.assign(40, std::string(40, '.'));
    for (int y = 19; y <= 21; ++y) {
        for (int x = 19; x <= 21; ++x) {
            ground.rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = '#';
        }
    }
    ground.rows[20][21] = '.'; // ring 1, open, and sealed in by...
    for (int y = 19; y <= 21; ++y) {
        ground.rows[static_cast<std::size_t>(y)][22] = '#'; // ...a wall at ring 2
    }
    Route route{};
    ASSERT_TRUE(plan_route(ground, TileXY{35, 20}, TileXY{20, 20}, route));
    ASSERT_GT(route.count, 0);
    EXPECT_EQ(chebyshev(route.points.at(route.count - 1U), TileXY{20, 20}), 2);
}

TEST(HeldMove, HisWoundedTankComesInsideHisFactorysReachAndIsNotMendedThere) {
    PROTEKT_SLOW_TEST();
    // His dump replayed to tick 6000 (the whole 30 796 are run; 9 s). RED before G39: u2 stood at
    // (19.8956, 5.5251) from tick 829 -- 6.0035 tiles from unit 5, the factory -- at hp 20.
    // MOVED, G155 (THE FACTORY STOPS MENDING): it was mended there, and now is not. Its hull is
    // what the fight left it (28) a thousand ticks running; the drive's end, G39's matter, is as it
    // was.
    std::string text;
    const fs::path path = fs::path(PROTEKT_SOURCE_DIR) / "tests" / "data" / "g30"
                          / "protekt-dump-seed42-tick30796.txt";
    ASSERT_TRUE(app::read_file(path, text));
    const auto dump = app::parse_dump(text);
    if (!dump) {
        FAIL() << "the dump does not parse";
    }
    int hp_at_5000 = 0;
    int hp_at_6000 = 0;
    double dist_at_6000 = 99;
    const app::DumpReplay replay = app::replay_dump(
        *dump,
        [&](const UnitTick& at) {
            if (at.tick == 5000) {
                hp_at_5000 = at.unit.hp;
            }
            if (at.tick == 6000) {
                hp_at_6000 = at.unit.hp;
                const double dx = static_cast<double>(at.unit.x.raw - 983040) / Fixed::kOne;
                const double dy = static_cast<double>(at.unit.y.raw - 589824) / Fixed::kOne;
                dist_at_6000 = std::sqrt(dx * dx + dy * dy);
            }
        },
        UnitId{2}, 5000);
    ASSERT_TRUE(replay.ok);
    EXPECT_LE(dist_at_6000, static_cast<double>(kRepairRadiusTiles))
        << "inside the factory's reach";
    ASSERT_GT(hp_at_5000, 0) << "the rig: it is alive";
    ASSERT_LT(hp_at_5000, kMendedHp) << "the rig: it is hurt";
    EXPECT_EQ(hp_at_6000, hp_at_5000) << "a factory mends nothing";
}

TEST(HeldMove, ARetreatingTankReachesTheServiceBaysReachAndIsMendedOnHisGround) {
    // NOT a red test: from these starts the old planner also ended inside the reach (5.97, 3.85,
    // 4.78 tiles); his dump's arrival point, 6.0035, is a knife edge a whole-tile start does not
    // find. Kept as the loop the fix must not break: ordered to the bay every tick as `tend`
    // does, a wounded tank is mended within a few hundred ticks.
    for (const auto& from : {std::pair{48, 3}, std::pair{19, 5}, std::pair{40, 20}}) {
        const Retreat r = his_retreat(from.first, from.second, 12000);
        EXPECT_GE(r.ticks_to_mended, 0) << "from " << from.first << "," << from.second;
        EXPECT_LE(r.ticks_to_mended, 1000) << "from " << from.first << "," << from.second;
    }
}

} // namespace
} // namespace protekt::sim

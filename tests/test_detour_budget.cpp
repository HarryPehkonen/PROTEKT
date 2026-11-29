// THE DETOUR BUDGET (G24). His words: "I made a fun map with mountains between the bases. You have
// to go around them to reach the enemy base. Looks like we now need logic to go around mountains --
// a lot of vehicles get stuck." And: "Can we detect, without actually executing the game, if a
// route is successful?"
//
// The evidence is his: the map (tests/data/g24/his-map.map) and a dump the game wrote while the
// enemy was stuck (tests/data/g24/seed42-tick543.dump). The dump's command log is replayed here
// from tick zero, under THIS build, and run on past the dumped tick, and the planner is measured.
//
// WHAT IT WAS -- measured, not assumed. The brief's suspect was the go-around search's budget
// (2048 tiles, sized for a building). It does run out on his map: every cross-map plan the enemy
// made round its own crowd at its base ran out at 2048 on a way that existed (needing 2111 to
// 2235). But that was not what stranded anyone: with the budget raised to 65536 the replay
// reaches tick 543 with the dump's own hash and every enemy ends the same way. What stranded them
// was a route over a KNIFE EDGE: a face the planner judged drivable along the grid (due north,
// due north-east) and the mover refused at the heading the unit really had, a few degrees off it.
// Thrown off its leg, the unit planned again, and again, until `kReplanBudget` ended its order
// (`NoProgress`). Both are fixed: the planner judges an edge over the cone of headings a unit
// following it really drives (`route_detail::drivable_cone`), and a bounded plan that runs out of
// budget says so (`RouteFailure::Budget`) and is tried again bigger (`climb_detour_tiers`).
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "protekt/app/dump.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/sim/route.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

[[nodiscard]] std::string data_path(const char* name) {
    return std::string{PROTEKT_SOURCE_DIR} + "/tests/data/g24/" + name;
}

[[nodiscard]] const char* failure_name(RouteFailure failure) {
    switch (failure) {
    case RouteFailure::None:
        return "None";
    case RouteFailure::NoRoute:
        return "NoRoute";
    case RouteFailure::NoProgress:
        return "NoProgress";
    case RouteFailure::Budget:
        return "Budget";
    }
    return "?";
}

[[nodiscard]] double tiles(Fixed v) { return static_cast<double>(v.raw) / Fixed::kOne; }

/// What a run of his battle came to.
struct Measured {
    std::uint64_t hash_at_dump_tick{};
    /// Every order a route failure ended, per unit: (unit id, the failure), in the order they came.
    std::vector<std::pair<std::uint32_t, RouteFailure>> endings;
    /// The enemy units that were ever sent to attack, and the furthest north each came (tiles): the
    /// enemy's base is in the south-east corner, the player's in the north-west, the range between.
    std::map<std::uint32_t, double> attacker_northmost;
    DetourTally detours{};
    std::uint32_t plans{};
};

/// HIS BATTLE: the dump's map installed, its composition built as the game builds it, its command
/// log fed in on the ticks it was taken (as `app::replay_dump` does), and then `beyond` more ticks
/// with no new orders -- the enemy left to carry out the attack it was given.
[[nodiscard]] Measured replay_his_battle(int beyond) {
    Measured measured{};
    std::string text;
    EXPECT_TRUE(app::read_file(data_path("seed42-tick543.dump"), text));
    std::string why;
    const std::optional<app::Dump> dump = app::parse_dump(text, &why);
    EXPECT_TRUE(dump.has_value()) << why;
    if (!dump.has_value()) {
        return measured;
    }
    const app::MapParse map = app::parse_map(dump->map.text);
    EXPECT_TRUE(map.ok) << map.error;
    const world::ScopedGround ground(app::map_ground(map.map));
    Sim battle = Sim::create(skirmish(dump->seed, app::map_scenario_data(map.map, default_data())));
    const std::vector<Command>& commands = dump->commands.commands;
    std::size_t next = 0;
    std::map<std::uint32_t, RouteFailure> last;
    const Tick end = dump->tick + static_cast<Tick>(beyond);
    for (Tick t = 0; t <= end; ++t) {
        while (next < commands.size() && commands[next].tick <= t) {
            battle.enqueue(commands[next].order);
            ++next;
        }
        if (t == dump->tick) {
            measured.hash_at_dump_tick = battle.state_hash();
        }
        for (const Unit& unit : battle.units()) {
            if (!unit.alive || !profile(unit.kind).mobile) {
                continue;
            }
            RouteFailure& was = last[unit.id.value];
            if (unit.route.failure != RouteFailure::None && was == RouteFailure::None) {
                measured.endings.emplace_back(unit.id.value, unit.route.failure);
            }
            was = unit.route.failure;
            if (unit.side == Side::Enemy && unit.stance == Stance::Attack) {
                measured.attacker_northmost.try_emplace(unit.id.value, 1e9);
            }
            const auto northmost = measured.attacker_northmost.find(unit.id.value);
            if (northmost != measured.attacker_northmost.end()) {
                northmost->second = std::min(northmost->second, tiles(unit.y));
            }
        }
        if (t < end) {
            battle.step();
        }
    }
    measured.detours = battle.detour_tally();
    measured.plans = battle.route_plans();
    return measured;
}

/// The row an attacker must come north of to have got round the mountains: the range's north
/// face is row 22 (his map, x 28..52), and the player's forward tanks -- the attack's targets --
/// stand on row 16. Every attacker starts south of row 50. Before the fix the furthest north the
/// stranded ones came was row 33 (on the west hill's flank) and row 36 (at its east end).
constexpr double kArrivedRow = 17.0;

/// A level, open 256-tile ground with a wall down x = 128 from the north edge to `wall_end`.
struct LongWall {
    int wall_end{};
    [[nodiscard]] std::int64_t factor(int x, int y) const noexcept {
        return x == 128 && y < wall_end ? 0 : Fixed::kOne;
    }
};

/// A level, open 256-tile ground with a closed square ring of wall `radius` tiles round (cx, cy).
struct Ring {
    int cx{};
    int cy{};
    int radius{};
    [[nodiscard]] std::int64_t factor(int x, int y) const noexcept {
        const int d = std::max(std::abs(x - cx), std::abs(y - cy));
        return d == radius ? 0 : Fixed::kOne;
    }
};

/// The fewest tiles a bounded search of `ground` needs to find its way (a bisection on
/// `max_expanded`); -1 when even the whole grid does not.
template <class Ground> [[nodiscard]] int budget_needed(const Ground& ground, TileXY a, TileXY b) {
    Route route{};
    if (!plan_route(ground, a, b, route)) {
        return -1;
    }
    int lo = 1;
    int hi = kRouteTiles * kRouteTiles;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        Route probe{};
        if (plan_route(ground, a, b, probe, mid)) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return lo;
}

} // namespace

// ---------------------------------------------------------------------------- his battle, measured

TEST(DetourBudget, HisRecordingReplayedTheEnemyGetsRoundTheMountains) {
    const Measured m = replay_his_battle(3000);
    std::cout << "[ his battle ] hash at tick 543: " << m.hash_at_dump_tick
              << " (the dump's, recorded on the old build: 10408791295697276027)\n";
    std::cout << "[ his battle ] plans " << m.plans << "; round-friend climbs: found at 2048 "
              << m.detours.found_at[0] << ", found at 16384 " << m.detours.found_at[1]
              << ", no way at all " << m.detours.no_way << ", still out of budget at the top "
              << m.detours.over_budget << '\n';
    int no_progress = 0;
    for (const auto& [id, failure] : m.endings) {
        std::cout << "[ his battle ] unit " << id << " order ended: " << failure_name(failure)
                  << '\n';
        no_progress += failure == RouteFailure::NoProgress ? 1 : 0;
    }
    for (const auto& [id, northmost] : m.attacker_northmost) {
        std::cout << "[ his battle ] attacker " << id << " came as far north as row " << northmost
                  << '\n';
    }
    EXPECT_EQ(no_progress, 0) << "an order ended going round and round: the knife edge";
    ASSERT_FALSE(m.attacker_northmost.empty());
    for (const auto& [id, northmost] : m.attacker_northmost) {
        EXPECT_LE(northmost, kArrivedRow) << "attacker " << id << " never got round the mountains";
    }
    EXPECT_EQ(m.detours.over_budget, 0U) << "his map is 64 tiles: no way round needs more";
}

// ---------------------------------------------------------------------------- the tier ladder

TEST(DetourBudget, TheTierLadderInNumbers) {
    // A wall 100 tiles long between a start and a goal 16 tiles apart: the way round it is a
    // detour the building's budget does not cover and the mountain range's does.
    const LongWall wall{100};
    const TileXY start{120, 20};
    const TileXY goal{136, 20};
    const int needed = budget_needed(wall, start, goal);
    std::cout << "[ ladder ] the way round a 100-tile wall needs " << needed << " closed tiles\n";
    for (const int budget : kDetourTiers) {
        Route route{};
        const bool found = plan_route(wall, start, goal, route, budget);
        std::cout << "[ ladder ] budget " << budget << ": " << (found ? "found" : "not found")
                  << ", verdict " << failure_name(route.failure) << '\n';
    }
    Route first{};
    EXPECT_FALSE(plan_route(wall, start, goal, first, kDetourBudgetBuilding));
    EXPECT_EQ(first.failure, RouteFailure::Budget) << "out of budget, not out of ground";

    Route route{};
    const DetourClimb climb = climb_detour_tiers([&](int budget) {
        (void)plan_route(wall, start, goal, route, budget);
        return route.failure;
    });
    std::cout << "[ ladder ] the climb: " << failure_name(climb.verdict) << " after " << climb.tiers
              << " tier(s)\n";
    EXPECT_TRUE(climb.found());
    EXPECT_EQ(climb.tiers, 2) << "found at the mountain range's budget, the second tier";
    EXPECT_GT(route.count, 0);

    // WHAT EACH TIER COSTS: a search that spends its whole budget (a goal walled off, the start
    // in the open), timed. Printed, not pinned: a time is the machine's.
    const Ring walled_goal{200, 200, 3};
    for (const int budget : kDetourTiers) {
        Route spend{};
        const auto t0 = std::chrono::steady_clock::now();
        (void)plan_route(walled_goal, TileXY{20, 20}, TileXY{200, 200}, spend, budget);
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
        std::cout << "[ ladder ] a whole " << budget << "-tile search costs " << us << " us\n";
    }
}

// ---------------------------------------------------------------- unreachable stays unreachable

TEST(DetourBudget, AWalledInStartStopsAtTheFirstTierAndSaysNoRoute) {
    // The start inside a closed ring: the search runs out of GROUND long before any budget. No
    // bigger budget can help, so none is tried.
    const Ring room{40, 40, 4};
    int tried_budgets = 0;
    Route route{};
    const DetourClimb climb = climb_detour_tiers([&](int budget) {
        ++tried_budgets;
        (void)plan_route(room, TileXY{40, 40}, TileXY{100, 100}, route, budget);
        return route.failure;
    });
    std::cout << "[ unreachable ] walled-in start: " << failure_name(climb.verdict) << " after "
              << climb.tiers << " tier(s)\n";
    EXPECT_EQ(climb.verdict, RouteFailure::NoRoute);
    EXPECT_EQ(climb.tiers, 1);
    EXPECT_EQ(tried_budgets, 1);
}

TEST(DetourBudget, AWalledInGoalStopsAtTheTopTierAndSaysBudget) {
    // The GOAL inside a closed ring and the start in the open: a search floods the whole open map
    // before it can know. The ladder climbs -- each tier ran out of budget, not of ground -- and
    // STOPS at the top, bounded, saying so; the unbounded plan a unit's order makes says the truth.
    const Ring room{200, 200, 3};
    const TileXY start{20, 20};
    const TileXY goal{200, 200};
    Route route{};
    const DetourClimb climb = climb_detour_tiers([&](int budget) {
        (void)plan_route(room, start, goal, route, budget);
        return route.failure;
    });
    std::cout << "[ unreachable ] walled-in goal: " << failure_name(climb.verdict) << " after "
              << climb.tiers << " tier(s), of " << kDetourTiers.size() << '\n';
    EXPECT_EQ(climb.verdict, RouteFailure::Budget) << "bounded: it did not search for ever";
    EXPECT_EQ(climb.tiers, static_cast<int>(kDetourTiers.size()));
    Route whole{};
    EXPECT_FALSE(plan_route(room, start, goal, whole));
    EXPECT_EQ(whole.failure, RouteFailure::NoRoute) << "unbounded, the truth: no way at all";
}

// ------------------------------------------------------------------------ a scavenger gets round

TEST(DetourBudget, AScavengerSentAcrossHisMapArrives) {
    // His question: does it apply to his vehicles like scavengers? The planner is the ground's,
    // not a kind's, so it should. From his base's side of the range to five spots on the enemy's.
    const app::MapParse map = app::load_map_file(data_path("his-map.map"));
    ASSERT_TRUE(map.ok) << map.error;
    const world::ScopedGround ground(app::map_ground(map.map));
    struct Trip {
        int sx, sy, gx, gy;
    };
    constexpr std::array<Trip, 5> kTrips{{
        {14, 4, 58, 50},
        {14, 4, 50, 58},
        {18, 10, 56, 44},
        {12, 12, 60, 40},
        {20, 6, 44, 60},
    }};
    for (const Trip& trip : kTrips) {
        Scenario scenario{};
        scenario.seed = map.map.seed;
        Spawn scavenger{};
        scavenger.side = Side::Player;
        scavenger.kind = UnitKind::Scavenger;
        scavenger.tile_x = trip.sx;
        scavenger.tile_y = trip.sy;
        scenario.spawns.push_back(scavenger);
        Spawn base{};
        base.side = Side::Enemy;
        base.kind = UnitKind::Factory;
        base.tile_x = 2;
        base.tile_y = 60;
        scenario.spawns.push_back(base);
        Sim sim = Sim::create(scenario);
        const UnitId id = sim.units().front().id;
        const double gx = trip.gx + 0.5;
        const double gy = trip.gy + 0.5;
        sim.enqueue(Order{
            id, orders::MoveTo{Fixed::from_raw((trip.gx * Fixed::kOne) + (Fixed::kOne / 2)),
                               Fixed::from_raw((trip.gy * Fixed::kOne) + (Fixed::kOne / 2))}});
        int arrived = -1;
        for (int tick = 1; tick <= 4000; ++tick) {
            sim.step();
            const Unit* unit = sim.find(id);
            if (std::hypot(tiles(unit->x) - gx, tiles(unit->y) - gy) <= 1.0) {
                arrived = tick;
                break;
            }
            if (unit->route.failure != RouteFailure::None) {
                break;
            }
        }
        const Unit* unit = sim.find(id);
        std::cout << "[ scavenger ] (" << trip.sx << ", " << trip.sy << ") -> (" << trip.gx << ", "
                  << trip.gy << "): " << (arrived > 0 ? "arrived on tick " : "did NOT arrive")
                  << (arrived > 0 ? std::to_string(arrived) : std::string{}) << ", at ("
                  << tiles(unit->x) << ", " << tiles(unit->y) << "), "
                  << failure_name(unit->route.failure) << '\n';
        EXPECT_GT(arrived, 0) << "from (" << trip.sx << ", " << trip.sy << ") to (" << trip.gx
                              << ", " << trip.gy << ")";
    }
}

} // namespace protekt::sim

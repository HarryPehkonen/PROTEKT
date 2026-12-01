// THE TRACE (G30): one line a tick for a unit -- where it was, what its route said, and every step
// the mover refused with the tile and the reason. An instrument: with it on or off the battle, and
// every hash, is the same.
//
// The rigs are on LEVEL ground (`level_ground`) so the only walls are the ones a case draws: a
// solid column, or a cliff of its own height. The last cases replay HIS dumps of the stuck
// scavenger
// (`tests/data/g30`), which is what the trace is for.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kSeed = 42;

[[nodiscard]] Fixed centre(int tile) {
    return Fixed::from_raw((tile * Fixed::kOne) + (Fixed::kOne / 2));
}

[[nodiscard]] std::size_t tile_index(const world::MapGround& ground, int x, int y) {
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(ground.width))
           + static_cast<std::size_t>(x);
}

[[nodiscard]] world::MapGround level_with(int solid_x, int solid_from_y, int solid_to_y,
                                          int cliff_x = -1) {
    world::MapGround ground = protekt::testing::level_ground();
    for (int y = solid_from_y; y <= solid_to_y; ++y) {
        ground.solid.at(tile_index(ground, solid_x, y)) = 1;
    }
    if (cliff_x >= 0) { // everything east of the column of tiles is 400 high: a wall at the edge
        for (int y = 0; y < ground.height; ++y) {
            for (int x = cliff_x + 1; x < ground.width; ++x) {
                ground.tiles.at(tile_index(ground, x, y)).height = 400;
            }
        }
    }
    return ground;
}

/// One tank, driven (the helm steers straight, no route), told to go east along row 30.
[[nodiscard]] Sim driven_tank_going_east() {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 20, 30});
    Sim sim = Sim::create(scenario);
    const UnitId tank = sim.units().front().id;
    sim.enqueue(Order{tank, orders::TakeControl{}});
    sim.enqueue(Order{tank, orders::MoveTo{centre(60), centre(30)}});
    return sim;
}

struct Collected {
    std::vector<UnitTick> ticks;
    std::vector<std::string> lines;
};

[[nodiscard]] Collected run_traced(Sim& sim, int ticks, UnitId only = UnitId{}) {
    Collected got;
    const std::uint64_t seed = sim.seed();
    sim.trace(
        [&got, seed](const UnitTick& tick) {
            got.ticks.push_back(tick);
            got.lines.push_back(trace_line(tick, seed));
        },
        only);
    for (int i = 0; i < ticks; ++i) {
        sim.step();
    }
    return got;
}

[[nodiscard]] const UnitTick* first_refusal(const Collected& got, Refusal why) {
    for (const UnitTick& tick : got.ticks) {
        for (std::size_t i = 0; i < tick.refusals.count; ++i) {
            if (tick.refusals.list.at(i).why == why) {
                return &tick;
            }
        }
    }
    return nullptr;
}

[[nodiscard]] fs::path dump_path(const std::string& name) {
    return fs::path(PROTEKT_SOURCE_DIR) / "tests" / "data" / "g30" / name;
}

[[nodiscard]] std::optional<app::Dump> load_dump(const std::string& name) {
    std::string text;
    if (!app::read_file(dump_path(name), text)) {
        return std::nullopt;
    }
    return app::parse_dump(text);
}

// 1. THE TRACE NAMES THE REFUSALS ----------------------------------------------------------------

TEST(Trace, ARefusedStepIsNamedWithItsTileAndItsReasonImpassable) {
    const world::ScopedGround ground(level_with(30, 20, 40));
    Sim sim = driven_tank_going_east();
    const Collected got = run_traced(sim, 400);
    ASSERT_FALSE(got.ticks.empty());
    const UnitTick* hit = first_refusal(got, Refusal::Impassable);
    ASSERT_NE(hit, nullptr) << "the tank was driven into a solid column and nothing was refused";
    const StepRefusal& first = hit->refusals.list.at(0);
    EXPECT_EQ(first.why, Refusal::Impassable);
    EXPECT_EQ(first.stage, StepStage::Wanted);
    EXPECT_EQ(first.tile_x, 30) << "the tile the mover would not enter";
    EXPECT_GE(first.tile_y, 29);
    EXPECT_LE(first.tile_y, 31);
    EXPECT_GT(first.dx, 0) << "the heading it was at: east";
    // And in the line a person reads.
    const std::size_t at = static_cast<std::size_t>(hit - got.ticks.data());
    EXPECT_NE(got.lines.at(at).find("want:impassable@30,"), std::string::npos) << got.lines.at(at);
}

TEST(Trace, ARefusedStepIsNamedWithItsReasonDrivableWhenTheFaceIsAWall) {
    const world::ScopedGround ground(level_with(0, 0, -1, 30));
    Sim sim = driven_tank_going_east();
    const Collected got = run_traced(sim, 400);
    const UnitTick* hit = first_refusal(got, Refusal::Drivable);
    ASSERT_NE(hit, nullptr) << "the tank was driven at a cliff and the mover refused nothing";
    EXPECT_EQ(hit->refusals.list.at(0).tile_x, 30) << "the tile whose far corners are the cliff";
    const std::size_t at = static_cast<std::size_t>(hit - got.ticks.data());
    EXPECT_NE(got.lines.at(at).find("want:drivable@30,"), std::string::npos) << got.lines.at(at);
    EXPECT_NE(got.lines.at(at).find(" h=0,400/0,400"), std::string::npos)
        << "the corner heights say why: " << got.lines.at(at);
}

TEST(Trace, ATickWithNothingRefusedSaysSo) {
    const world::ScopedGround ground(protekt::testing::level_ground());
    Sim sim = driven_tank_going_east();
    const Collected got = run_traced(sim, 30);
    ASSERT_FALSE(got.lines.empty());
    EXPECT_NE(got.lines.back().find("step=want refused=[]"), std::string::npos) << got.lines.back();
}

// 2. THE TRACE FOLLOWS THE UNIT ------------------------------------------------------------------

TEST(Trace, NextAndTheNamedWaypointChangeAsTheRouteAdvances) {
    // A wall the tank must go round: its route has corners, and it follows them in turn.
    const world::ScopedGround ground(level_with(40, 10, 50));
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 30, 30});
    Sim sim = Sim::create(scenario);
    const UnitId tank = sim.units().front().id;
    sim.enqueue(Order{tank, orders::MoveTo{centre(50), centre(30)}});
    const Collected got = run_traced(sim, 900);
    ASSERT_FALSE(got.ticks.empty());
    std::vector<std::pair<int, TileXY>> seen; // (next, the waypoint it names), in order, distinct
    for (std::size_t i = 0; i < got.ticks.size(); ++i) {
        const Route& route = got.ticks.at(i).unit.route;
        if (!route.following()) {
            continue;
        }
        const TileXY wp = route.points.at(route.next);
        // The line names the same waypoint the route's `next` indexes.
        const std::string named = "route=" + std::to_string(route.next) + '/'
                                  + std::to_string(route.count) + " wp=" + std::to_string(wp.x)
                                  + ',' + std::to_string(wp.y);
        EXPECT_NE(got.lines.at(i).find(named), std::string::npos)
            << named << " not in " << got.lines.at(i);
        if (seen.empty() || seen.back().first != route.next || !(seen.back().second == wp)) {
            seen.emplace_back(route.next, wp);
        }
    }
    EXPECT_GE(seen.size(), 2U) << "the route advanced past its first corner, and the trace saw it";
    EXPECT_TRUE(std::is_sorted(seen.begin(), seen.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    })) << "next only ever advances while one plan stands";
}

TEST(Trace, ATraceOfOneUnitIsOnlyThatUnit) {
    const world::ScopedGround ground(protekt::testing::level_ground());
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 20, 30});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 20, 34});
    Sim sim = Sim::create(scenario);
    const UnitId second = sim.units().at(1).id;
    const Collected got = run_traced(sim, 20, second);
    ASSERT_EQ(got.ticks.size(), 20U);
    for (const UnitTick& tick : got.ticks) {
        EXPECT_EQ(tick.unit.id, second);
    }
    Sim all = Sim::create(scenario);
    EXPECT_EQ(run_traced(all, 20).ticks.size(), 40U) << "no id traces every unit";
}

// 3. OFF MEANS FREE ------------------------------------------------------------------------------

TEST(Trace, WithNoTraceAskedForNothingIsCalledAndTheHashIsTheOneItWas) {
    const world::ScopedGround ground(level_with(30, 20, 40));
    Sim plain = driven_tank_going_east();
    Sim watched = driven_tank_going_east();
    int calls = 0;
    watched.trace([&calls](const UnitTick&) { ++calls; });
    for (int i = 0; i < 300; ++i) {
        plain.step();
        watched.step();
        ASSERT_EQ(plain.state_hash(), watched.state_hash()) << "tick " << i;
    }
    EXPECT_GT(calls, 0);
    watched.trace({});
    const int before = calls;
    plain.step();
    watched.step();
    EXPECT_EQ(calls, before) << "an empty sink turns it off";
    EXPECT_EQ(plain.state_hash(), watched.state_hash());
}

TEST(Trace, AReplayOfHisDumpHashesTheSameWatchedAsUnwatched) {
    const std::optional<app::Dump> dump = load_dump("protekt-dump-seed42-tick543.txt");
    if (!dump.has_value()) {
        FAIL() << "tests/data/g30 has no tick-543 dump";
    }
    const app::DumpReplay plain = app::replay_dump(*dump);
    std::size_t lines = 0;
    const app::DumpReplay watched
        = app::replay_dump(*dump, [&lines](const UnitTick&) { ++lines; }, UnitId{}, 0);
    ASSERT_TRUE(plain.ok) << plain.error;
    ASSERT_TRUE(watched.ok) << watched.error;
    EXPECT_GT(lines, 0U);
    EXPECT_EQ(plain.hash, watched.hash);
    // (This one does not match the dump's own hash, with or without the trace: it was taken on a
    // build older than this tree. The two dumps below, taken on the same battle, do.)
}

// 4. HIS DUMPS -----------------------------------------------------------------------------------

/// The scavenger of the dump, the trace of it, and the ticks the trace says a failure ended an
/// order -- the instrument read on his capture.
struct Stuck {
    bool ok{false};
    std::vector<UnitTick> ticks;
    std::vector<std::string> lines;
    std::uint64_t hash{};
    std::uint64_t dump_hash{};
};

[[nodiscard]] Stuck trace_his_dump(const std::string& name, std::uint32_t unit) {
    Stuck stuck;
    const std::optional<app::Dump> dump = load_dump(name);
    if (!dump) {
        return stuck;
    }
    const std::uint64_t seed = dump->seed;
    const app::DumpReplay replay = app::replay_dump(
        *dump,
        [&](const UnitTick& tick) {
            stuck.ticks.push_back(tick);
            stuck.lines.push_back(trace_line(tick, seed));
        },
        UnitId{unit}, 0);
    stuck.ok = replay.ok;
    stuck.hash = replay.hash;
    stuck.dump_hash = dump->hash;
    return stuck;
}

/// Tiles between two raw positions.
[[nodiscard]] double tiles_apart(const Unit& a, const Unit& b) {
    const double dx = (static_cast<double>(a.x.raw) - b.x.raw) / Fixed::kOne;
    const double dy = (static_cast<double>(a.y.raw) - b.y.raw) / Fixed::kOne;
    return std::sqrt((dx * dx) + (dy * dy));
}

void expect_trace_shows_the_scavenger_going_nowhere(const Stuck& stuck) {
    ASSERT_TRUE(stuck.ok);
    ASSERT_GT(stuck.ticks.size(), 3000U);
    const std::size_t end = stuck.ticks.size();
    // The last 3000 ticks he captured: a Deploy order, ended `NoProgress` again and again, the unit
    // never further than a few tiles from where the window began.
    const std::size_t from = end - 3000;
    std::size_t endings = 0;
    double furthest = 0.0;
    for (std::size_t i = from; i < end; ++i) {
        const Unit& unit = stuck.ticks.at(i).unit;
        if (unit.route.failure == RouteFailure::NoProgress
            && (i == from
                || stuck.ticks.at(i - 1).unit.route.failure != RouteFailure::NoProgress)) {
            ++endings;
        }
        furthest = std::max(furthest, tiles_apart(unit, stuck.ticks.at(from).unit));
    }
    EXPECT_GE(endings, 3U) << "the order ended NoProgress and was given again, over and over";
    EXPECT_LT(furthest, 4.0) << "3000 ticks, and the unit stayed within 4 tiles of where it began";
    EXPECT_NE(stuck.lines.back().find("stance="), std::string::npos);
}

TEST(Trace, HisSecondCaptureOfTheStuckScavengerReadsAsGoingRoundInACircle) {
    const Stuck stuck = trace_his_dump("protekt-dump-seed42-tick16066.txt", 25);
    ASSERT_TRUE(stuck.ok);
    EXPECT_EQ(stuck.hash, stuck.dump_hash) << "the replay IS his battle: the trace is of it";
    expect_trace_shows_the_scavenger_going_nowhere(stuck);
}

TEST(Trace, HisThirdCaptureOfTheStuckScavengerReadsAsGoingRoundInACircle) {
    const Stuck stuck = trace_his_dump("protekt-dump-seed42-tick19023.txt", 25);
    ASSERT_TRUE(stuck.ok);
    EXPECT_EQ(stuck.hash, stuck.dump_hash) << "the replay IS his battle: the trace is of it";
    expect_trace_shows_the_scavenger_going_nowhere(stuck);
}

} // namespace
} // namespace protekt::sim

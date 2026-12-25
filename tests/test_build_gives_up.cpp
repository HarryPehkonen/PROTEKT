// G142: A BUILDER THAT CANNOT REACH ITS SITE GIVES UP AND SAYS SO. His constructor, replayed with
// `--trace-unit`: 1,590 ticks in `stance=build`, 385 of them carrying
// `[want:impassable@26,43(-0.0858,-0.1230); slide_x:impassable@26,43(-0.0858,0.0000)]`, `stall`
// climbing to 10 and resetting, `replan` never past 1, `fail=none` throughout. The order never
// ended and nothing was written.
//
// His dump is not in the tree, so the rules are tested two ways: as the counters, driven by the
// calls `steer` and `move` make with the trace's own numbers (refusals every few ticks, the
// distance flat, the stall count re-anchored every ten), and as RIGS -- a builder on open ground,
// a wall of sites that goes up in its way after its route is laid.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "protekt/sim/orders.hpp"
#include "protekt/sim/route.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kBlockW = 40;
constexpr int kBlockH = 20;

struct Block {
    int x{};
    int y{};
};

[[nodiscard]] Block open_block() {
    for (int by = 20; by < 200; by += 2) {
        for (int bx = 20; bx < 200; bx += 2) {
            bool clear = true;
            for (int dy = 0; dy < kBlockH && clear; ++dy) {
                for (int dx = 0; dx < kBlockW && clear; ++dx) {
                    clear = tile_passable(kSeed, bx + dx, by + dy);
                }
            }
            if (clear) {
                return Block{bx, by};
            }
        }
    }
    return Block{-1, -1};
}

// ---------------------------------------------------------------- the counters, in the trace's
// shape

/// What `steer` and `move` do each tick of a builder that is pushed at a wall: the mover refuses
/// the wanted step every `refuse_every` ticks, the unit lurches out of its stall circle every ten
/// (the counter that was supposed to catch it is re-anchored), and the distance never improves.
struct Grind {
    int ticks{};
    int replans{};
    bool gave_up{false};
};

[[nodiscard]] Grind grind(int refuse_every, int max_ticks) {
    Route route{};
    route.has_goal = true;
    Grind out;
    while (!out.gave_up && out.ticks < max_ticks) {
        ++out.ticks;
        route.stall_ticks = static_cast<std::uint16_t>(1 + (out.ticks % 10)); // 1..10, then 1: his
        if (out.ticks % refuse_every == 0 && build_push_wants_replan(route, TileXY{26, 43})) {
            ++out.replans;
        }
        build_tick(route, false, false);
        out.gave_up = build_gives_up(route);
    }
    EXPECT_EQ(route.failure, out.gave_up ? RouteFailure::NoRoute : RouteFailure::None);
    return out;
}

TEST(BuildGivesUp, HisGrindEndsTheOrderWithNoRouteAfterTheBoundedReplans) {
    // Refusals one tick in four, as the trace has them, distance flat, stall reset every ten.
    const Grind g = grind(4, 5000);
    EXPECT_TRUE(g.gave_up) << "1,590 ticks and nothing: it must end";
    EXPECT_EQ(g.replans, kBuildReplans);
    EXPECT_EQ(g.ticks, kBuildStallTicks)
        << "the count is its own: the stall's resets do not touch it";
}

TEST(BuildGivesUp, TheReplansComeAfterSixRefusalsAndThereAreThree) {
    Route route{};
    int plans = 0;
    for (int i = 1; i <= 6 * 5; ++i) {
        if (build_push_wants_replan(route, TileXY{26, 43})) {
            ++plans;
            EXPECT_EQ(i % kBuildPushTicks, 0) << "a plan on the sixth refusal since the last";
        }
    }
    EXPECT_EQ(plans, kBuildReplans) << "bounded: the fourth wall asks for nothing";
    EXPECT_TRUE(route.blocked_known);
    EXPECT_EQ(route.blocked_x, 26);
    EXPECT_EQ(route.blocked_y, 43);
}

TEST(BuildGivesUp, TheOrderDoesNotEndWhileAReplanIsLeftOrWhileItGainsGround) {
    Route route{};
    route.no_progress_ticks = kBuildStallTicks;
    route.build_replans = kBuildReplans - 1;
    EXPECT_FALSE(build_gives_up(route)) << "a replan is left: try the other route first";
    route.build_replans = kBuildReplans;
    route.no_progress_ticks = kBuildStallTicks - 1;
    EXPECT_FALSE(build_gives_up(route)) << "one tick short";
    route.no_progress_ticks = kBuildStallTicks;
    EXPECT_TRUE(build_gives_up(route));
    EXPECT_EQ(route.failure, RouteFailure::NoRoute);
}

TEST(BuildGivesUp, ProgressRestartsTheCountAndAWholeTileNearerGivesTheReplansBack) {
    Route route{};
    route.build_replans = kBuildReplans;
    route.no_progress_ticks = kBuildStallTicks - 1;
    build_tick(route, false, true); // a waypoint reached: ground gained along a real route
    EXPECT_EQ(route.no_progress_ticks, 0);
    EXPECT_EQ(route.build_replans, kBuildReplans) << "a waypoint alone does not refill the replans";
    route.no_progress_ticks = kBuildStallTicks - 1;
    build_tick(route, true, false); // a tile nearer than ever
    EXPECT_EQ(route.no_progress_ticks, 0);
    EXPECT_EQ(route.build_replans, 0);
}

TEST(BuildGivesUp, TheStallCountAsItStandsIsNotWhatTheBuilderIsJudgedBy) {
    // The trace's shape: `stall` 6,7,8,9,10 then 1. The old rule (`stall_gives_up`) needs it at
    // `kStallReplanTicks`; it never gets there, which is the defect.
    Route route{};
    route.stall_replans = kStallReplanBudget;
    for (int t = 0; t < 2000; ++t) {
        route.stall_ticks = static_cast<std::uint16_t>(1 + (t % 10));
        ASSERT_FALSE(stall_gives_up(route));
    }
}

// ---------------------------------------------------------------------------------------- rigs

struct Rig {
    Sim sim;
    Block block{};
    UnitId builder{};
    std::vector<UnitId> masons; ///< G156: one site a builder, so one mason a plant
    std::size_t raised{};
    std::vector<BuildNote> notes;
    std::int64_t first_push{-1}; ///< the tick of the first such refusal
    int pushed_ticks{}; ///< ticks the builder's WANTED step was refused onto impassable ground
};

constexpr int kMasons = 8; ///< the ring's eight plants, the most any rig raises

[[nodiscard]] Rig make_rig(int builder_dx = 36, int builder_dy = 8) {
    Rig rig;
    rig.block = open_block();
    const Block b = rig.block;
    std::vector<Spawn> spawns{
        {UnitKind::Constructor, Side::Player, b.x + builder_dx, b.y + builder_dy}};
    for (int i = 0; i < kMasons; ++i) {
        spawns.push_back({UnitKind::Constructor, Side::Player, b.x + i, b.y + 19});
    }
    Scenario scenario{kSeed, spawns};
    scenario.start_ore = 1000;
    scenario.store_capacity = 1000;
    rig.sim = Sim::create(scenario);
    rig.builder = rig.sim.units().at(0).id;
    for (std::size_t i = 1; i <= std::size_t{kMasons}; ++i) {
        rig.masons.push_back(rig.sim.units().at(i).id);
    }
    return rig;
}

void watch(Rig& rig) {
    Rig* r = &rig;
    r->sim.build_notes([r](const BuildNote& n) { r->notes.push_back(n); });
    r->sim.trace(
        [r](const UnitTick& t) {
            if (t.unit.stance == Stance::Build && t.refusals.count != 0
                && t.refusals.list.at(0).why == Refusal::Impassable
                && t.refusals.list.at(0).stage == StepStage::Wanted) {
                ++r->pushed_ticks;
                if (r->first_push < 0) {
                    r->first_push = t.tick;
                }
            }
        },
        rig.builder);
}

/// `orders::Place` names a site by the tile its footprint's corner is asked at; the site's centre
/// stands `kPlaceShift` tiles on (measured: Place 26,28 raises a plant centred on 28,30).
constexpr int kPlaceShift = 2;
constexpr int kPlantSide = 4; ///< a plant's footprint: `scaled_footprint(1, 1)`, four tiles square

[[nodiscard]] const Unit* site_at(const Sim& sim, int tx, int ty) {
    for (const Unit& u : sim.units()) {
        if (u.alive && u.kind == UnitKind::Power && u.x.floor_int() == tx + kPlaceShift
            && u.y.floor_int() == ty + kPlaceShift) {
            return &u;
        }
    }
    return nullptr;
}

/// Whether the builder's tile touches `site`'s footprint (a gap of a tile counts: its reach).
[[nodiscard]] bool near_site(const Unit& builder, int tx, int ty) {
    return std::abs(builder.x.floor_int() - (tx + kPlaceShift)) <= 2
           && std::abs(builder.y.floor_int() - (ty + kPlaceShift)) <= 2;
}

TEST(BuildGivesUp, ABuilderOnALongClearRouteStillArrivesAndCompletesTheSite) {
    // 30 tiles of open ground: the longest honest drive in this block. Never refused, never cut.
    Rig rig = make_rig(36, 8);
    watch(rig);
    const Block b = rig.block;
    rig.sim.enqueue(Order{rig.builder, orders::Place{UnitKind::Power, b.x + 6, b.y + 8, false}});
    bool stood = false;
    for (int t = 0; t < 6000 && !stood; ++t) {
        rig.sim.step();
        const Unit* site = site_at(rig.sim, b.x + 6, b.y + 8);
        stood = site != nullptr && !under_construction(*site);
    }
    EXPECT_TRUE(stood) << "a long clear route was cut short";
    EXPECT_TRUE(rig.notes.empty()) << "no builder that is getting there gives up";
    EXPECT_EQ(rig.sim.find(rig.builder)->route.failure, RouteFailure::None);
}

/// One plant asked at (`tx`, `ty`) by the next mason, which then stays where it is: the site is a
/// wall, and nobody comes to build it.
void raise_plant(Rig& rig, int tx, int ty) {
    const UnitId mason = rig.masons.at(rig.raised++);
    rig.sim.enqueue(Order{mason, orders::Place{UnitKind::Power, tx, ty, false}});
    rig.sim.enqueue(Order{mason, orders::Stop{}});
    rig.sim.step();
    ASSERT_NE(site_at(rig.sim, tx, ty), nullptr) << "the rig: a plant of the wall is missing";
}

/// A wall of plants down column `b.x + column`, rows `first_row`..`last_row`, raised by the
/// masons, one a tick. The builder is already driving at its own site by then.
void raise_wall(Rig& rig, int column, int first_row, int last_row) {
    const Block b = rig.block;
    for (int row = first_row; row <= last_row; row += kPlantSide) {
        raise_plant(rig, b.x + column, b.y + row);
    }
}

TEST(BuildGivesUp, AWallThatGoesUpInTheWayIsGoneRoundByTheOtherWayAndTheSiteStands) {
    Rig rig = make_rig(36, 8);
    watch(rig);
    const Block b = rig.block;
    rig.sim.enqueue(Order{rig.builder, orders::Place{UnitKind::Power, b.x + 6, b.y + 8, false}});
    rig.sim.step();             // the route is laid across open ground
    raise_wall(rig, 30, 0, 12); // three tiles in front of it; the way round is its southern end
    bool stood = false;
    for (int t = 0; t < 12000 && !stood; ++t) {
        rig.sim.step();
        const Unit* site = site_at(rig.sim, b.x + 6, b.y + 8);
        stood = site != nullptr && !under_construction(*site);
    }
    EXPECT_TRUE(stood) << "the builder never found the way round";
    EXPECT_TRUE(rig.notes.empty()) << "a way round existed: it must not give up";
    EXPECT_LE(rig.pushed_ticks, 24) << "the refused step must not repeat for hundreds of ticks";
}

TEST(BuildGivesUp, ASiteWalledInByItsNeighboursEndsTheOrderNamedAndTheSiteStays) {
    // His base: a power site with plants standing round it. The planner's route ends on the nearest
    // tile it can find BESIDE the goal, which here is outside the ring and out of the builder's
    // reach; the builder steers at the site from there and presses on the plant between.
    Rig rig = make_rig(30, 8);
    watch(rig);
    const Block b = rig.block;
    const int sx = b.x + 12;
    const int sy = b.y + 8;
    // Eight plants (a plant is four tiles square) round the site-to-be, raised by the masons,
    // one a tick: nothing can come within reach.
    for (int dy = -kPlantSide; dy <= kPlantSide; dy += kPlantSide) {
        for (int dx = -kPlantSide; dx <= kPlantSide; dx += kPlantSide) {
            if (dx != 0 || dy != 0) {
                raise_plant(rig, sx + dx, sy + dy);
            }
        }
    }
    rig.sim.enqueue(Order{rig.builder, orders::Place{UnitKind::Power, sx, sy, false}});
    int ended_at = -1;
    std::int64_t ended_tick = -1;
    for (int t = 0; t < 4000 && ended_at < 0; ++t) {
        rig.sim.step();
        if (rig.sim.find(rig.builder)->route.failure == RouteFailure::NoRoute
            && rig.sim.find(rig.builder)->stance == Stance::Idle) {
            ended_at = t;
            ended_tick = rig.sim.tick();
        }
    }
    const Unit* builder = rig.sim.find(rig.builder);
    ASSERT_NE(builder, nullptr);
    ASSERT_FALSE(near_site(*builder, sx, sy)) << "the rig lets the builder reach its site";
    EXPECT_GE(ended_at, 0) << "the order never ended: the silent wait";
    EXPECT_EQ(builder->stance, Stance::Idle);
    // Bounded from the first refusal: the replans, then `kBuildStallTicks` of no progress. The
    // stall rule alone (a builder sitting still) needed 660 and a builder that lurches never.
    ASSERT_GE(rig.first_push, 0);
    EXPECT_LE(ended_tick - rig.first_push, kBuildStallTicks + 100);
    ASSERT_EQ(rig.notes.size(), 1U) << "one line, once";
    const BuildNote& note = rig.notes.front();
    EXPECT_EQ(note.unit, rig.builder);
    EXPECT_EQ(note.site_x, sx + kPlaceShift);
    EXPECT_EQ(note.site_y, sy + kPlaceShift);
    EXPECT_EQ(note.replans, kBuildReplans);
    EXPECT_GE(note.no_progress, kBuildStallTicks);
    ASSERT_TRUE(note.blocked_known);
    EXPECT_TRUE(building_blocks(rig.sim.units(), note.blocked_x, note.blocked_y))
        << "the tile named is a tile of the ring: the one it could not enter";
    const std::string line = build_note_line(note);
    EXPECT_NE(line.find("cannot reach site"), std::string::npos) << line;
    EXPECT_NE(line.find("(" + std::to_string(sx + kPlaceShift) + ","
                        + std::to_string(sy + kPlaceShift) + ")"),
              std::string::npos)
        << line;
    EXPECT_NE(line.find("could not enter tile (" + std::to_string(note.blocked_x) + ","
                        + std::to_string(note.blocked_y) + ")"),
              std::string::npos)
        << line;
    EXPECT_NE(line.find("the order ends"), std::string::npos) << line;
    // THE SITE IS NOT AUTO-DELETED: it is his to cancel.
    const Unit* site = site_at(rig.sim, sx, sy);
    ASSERT_NE(site, nullptr);
    EXPECT_TRUE(under_construction(*site));
    for (int t = 0; t < 600; ++t) {
        rig.sim.step();
    }
    EXPECT_NE(site_at(rig.sim, sx, sy), nullptr) << "the ended order left the site standing";
    EXPECT_EQ(rig.notes.size(), 1U) << "told once, not every tick";
}

} // namespace
} // namespace protekt::sim

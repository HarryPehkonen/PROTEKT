#include "level_ground.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

/// SLICE G185. Harri: "I built ten [walkers], but when I looked at them lined up in the "yard", I
/// only saw two. I think they were overlapping. Then, when I moved them to a spot, two didn't know
/// how to get there. Currently walker #1 is stuck! There should be an easy way around."
///
/// HIS DUMP (tick 505000), replayed: nine of the ten walkers stood on the SAME POINT, (69.8478,
/// 240.9999), until he moved them, and sixteen tanks still do. His factory builds on tile (68,232),
/// a steep hillside; each unit rolls nine tiles round the factory into the one hollow by the power
/// plant, the tile is empty again, and the next is built on it. A ROLL asked about no other
/// vehicle. And walker 165 went to and fro in a pocket between his own turrets and trucks: at each
/// end the planner saw only the friends within three tiles and sent it back to the other.
namespace protekt::sim {
namespace {

constexpr int kFactoryX = 100;
constexpr int kFactoryY = 100;

[[nodiscard]] double gap(const Unit& a, const Unit& b) {
    return std::hypot(static_cast<double>(a.x.raw - b.x.raw),
                      static_cast<double>(a.y.raw - b.y.raw))
           / Fixed::kOne;
}

/// The closest pair of the units with `first` < id, as a multiple of the clearance it owes, and
/// the same in tiles.
struct Closest {
    double ratio{1e9};
    double tiles{1e9};
    int units{};
};
[[nodiscard]] Closest closest_of(const Sim& sim, UnitId first) {
    Closest out;
    const auto& units = sim.units();
    for (std::size_t i = 0; i < units.size(); ++i) {
        if (units.at(i).id.value <= first.value) {
            continue;
        }
        ++out.units;
        for (std::size_t j = i + 1; j < units.size(); ++j) {
            const double d = gap(units.at(i), units.at(j));
            out.tiles = std::min(out.tiles, d);
            out.ratio = std::min(out.ratio,
                                 d * Fixed::kOne / clearance(units.at(i).kind, units.at(j).kind));
        }
    }
    return out;
}

struct Yard {
    Sim sim;
    UnitId factory{};
    UnitId last{}; ///< the last unit that was there before anything was built
};

/// A player factory with a full store, and an enemy base far off.
[[nodiscard]] Yard yard(int x = kFactoryX, int y = kFactoryY) {
    Scenario scenario{};
    scenario.seed = 42;
    scenario.objectives = {};
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Player, x, y});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 200, 200});
    scenario.store_capacity = 2000;
    scenario.start_ore = 2000;
    Yard made{Sim::create(scenario), {}, {}};
    made.factory = made.sim.units().at(0).id;
    made.last = made.sim.units().back().id;
    return made;
}

/// Builds `kinds`, one after another, each left to settle before the next is paid for.
void build_all(Yard& y, const std::vector<UnitKind>& kinds) {
    for (const UnitKind kind : kinds) {
        const std::size_t before = y.sim.units().size();
        y.sim.enqueue(Order{y.factory, orders::Build{kind, 0}});
        for (int tick = 0; tick < 3 * spec_of(kind).build_ticks; ++tick) {
            y.sim.step();
            if (y.sim.units().size() > before) {
                break;
            }
        }
        for (int tick = 0; tick < 60; ++tick) {
            y.sim.step();
        }
    }
    for (int tick = 0; tick < 300; ++tick) {
        y.sim.step(); // whatever rolls has come to rest
    }
}

/// His pocket, in his tiles: the units of his dump standing round walker 165 (71, 254), over flat
/// ground with the recycler's and the power plants' ground cut out, the south edge of the map
/// behind it. Ids: the pocketed unit is 1.
struct At {
    UnitKind kind{};
    int x{};
    int y{};
};
constexpr int kGoalX = 47; ///< where he sent them
constexpr int kGoalY = 249;

[[nodiscard]] std::vector<At> his_parked_units() {
    std::vector<At> at;
    for (int x = 61; x <= 71; ++x) { // the row the pocket lies south of
        at.push_back({x == 62 || x == 63 ? UnitKind::ServiceTruck : UnitKind::Turret, x, 253});
    }
    for (int x = 61; x <= 66; ++x) { // the turrets that shut its west end
        at.push_back({UnitKind::Turret, x, 254});
    }
    for (int y = 245; y <= 252; ++y) { // the two columns north of its east end
        at.push_back({UnitKind::ServiceTruck, 70, y});
        at.push_back({y == 252 || y < 247 ? UnitKind::Turret : UnitKind::ServiceTruck, 71, y});
    }
    return at;
}

/// `east_shut` closes the way round the east of the lattice with turrets, down to the map's edge:
/// then every way out is through a parked friend.
[[nodiscard]] Sim pocket(UnitKind kind, bool east_shut, TileXY from = {69, 254}) {
    Scenario scenario{};
    scenario.seed = 42;
    scenario.objectives = {};
    scenario.spawns.push_back(Spawn{kind, Side::Player, from.x, from.y});
    for (const At& at : his_parked_units()) {
        scenario.spawns.push_back(Spawn{at.kind, Side::Player, at.x, at.y});
    }
    if (east_shut) {
        for (int y = 253; y <= 255; ++y) {
            scenario.spawns.push_back(Spawn{UnitKind::Turret, Side::Player, 73, y});
        }
        scenario.spawns.push_back(Spawn{UnitKind::Turret, Side::Player, 72, 253});
    }
    // The west end is shut to the map's edge too, as his was by the slope.
    scenario.spawns.push_back(Spawn{UnitKind::Turret, Side::Player, 65, 255});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 200, 30});
    return Sim::create(scenario);
}

struct Walk {
    int arrived{-1}; ///< the tick it came to rest near the goal, or -1
    int worst_still{};
    std::vector<std::string> lines;
};

/// The pocketed unit is sent to his goal and watched for `ticks`: when it got there, and the
/// longest it stood on one spot with an order it was not carrying out.
[[nodiscard]] Walk send_out(Sim& sim, int ticks) {
    Walk walk;
    const UnitId id{1};
    sim.trace([&walk](const UnitTick& tick) { walk.lines.push_back(trace_line(tick, 42)); }, id);
    sim.enqueue(Order{id, orders::MoveTo{Fixed::from_int(kGoalX), Fixed::from_int(kGoalY)}});
    int still = 0;
    for (int tick = 0; tick < ticks; ++tick) {
        const Unit before = *sim.find(id);
        sim.step();
        const Unit& now = *sim.find(id);
        const bool there = std::hypot(static_cast<double>(now.x.raw - (kGoalX * Fixed::kOne)),
                                      static_cast<double>(now.y.raw - (kGoalY * Fixed::kOne)))
                           < 2.0 * Fixed::kOne;
        if (there && now.stance == Stance::Idle) {
            walk.arrived = tick;
            break;
        }
        still = now.x.raw == before.x.raw && now.y.raw == before.y.raw ? still + 1 : 0;
        walk.worst_still = std::max(walk.worst_still, still);
    }
    const Unit& end = *sim.find(id);
    std::cout << "  " << spec_of(end.kind).name << ": arrived " << walk.arrived << ", ended ("
              << static_cast<double>(end.x.raw) / Fixed::kOne << ", "
              << static_cast<double>(end.y.raw) / Fixed::kOne << "), stood at most "
              << walk.worst_still << " ticks, failure " << to_string(end.route.failure) << "\n";
    return walk;
}

[[nodiscard]] int count(const std::vector<std::string>& lines, const std::string& needle) {
    return static_cast<int>(std::count_if(lines.begin(), lines.end(), [&](const std::string& l) {
        return l.find(needle) != std::string::npos;
    }));
}

} // namespace

// ---- 1. THE YARD ----

TEST(WalledIn, TenWalkersBuiltInARowStandClearOfEachOther) {
    const world::ScopedGround guard(testing::level_ground());
    Yard y = yard();
    build_all(y, std::vector<UnitKind>(10, UnitKind::Walker));
    const Closest c = closest_of(y.sim, y.last);
    std::cout << "  ten walkers: closest pair " << c.tiles << " tiles\n";
    ASSERT_EQ(c.units, 10);
    EXPECT_GE(c.ratio, 1.0);
    EXPECT_GE(c.tiles * kTileMetres, 2.18) << "two drawn walkers (1.09 m each way) touch";
}

TEST(WalledIn, AMixedLineStandsClearInEitherOrder) {
    const world::ScopedGround guard(testing::level_ground());
    std::vector<UnitKind> line{UnitKind::Walker, UnitKind::Walker, UnitKind::Walker,
                               UnitKind::Turret, UnitKind::Tank,   UnitKind::ServiceTruck,
                               UnitKind::Walker, UnitKind::Tank};
    for (int order = 0; order < 2; ++order) {
        Yard y = yard();
        build_all(y, line);
        const Closest c = closest_of(y.sim, y.last);
        std::cout << "  order " << order << ": closest pair " << c.ratio << " x its clearance\n";
        ASSERT_EQ(c.units, static_cast<int>(line.size()));
        EXPECT_GE(c.ratio, 1.0) << "order " << order;
        std::reverse(line.begin(), line.end());
    }
}

/// HIS YARD: the ground round his factory (73,237), cut out of the map in his dump: tiles x 62..84,
/// y 226..248, heights as the map file has them, laid with its north-west corner at the same tile.
constexpr int kPatchX = 62;
constexpr int kPatchY = 226;
constexpr int kPatchWide = 23;
constexpr std::array<std::int16_t, 529> kHisYard{
    // clang-format off
    300, 302, 303, 298, 287, 269, 247, 220, 191, 161, 131, 105, 87, 75, 66, 60, 52, 41, 25, 5, -11, -28, -42,
    297, 300, 301, 297, 284, 266, 242, 214, 184, 154, 124, 99, 80, 66, 55, 46, 36, 23, 6, -11, -27, -42, -54,
    290, 295, 297, 292, 278, 259, 233, 204, 174, 144, 115, 90, 71, 55, 41, 29, 16, 2, -14, -32, -46, -58, -66,
    280, 285, 288, 283, 268, 247, 221, 191, 160, 130, 103, 80, 59, 42, 25, 11, -3, -20, -36, -53, -65, -74, -80,
    263, 269, 272, 267, 251, 230, 203, 173, 142, 113, 87, 66, 46, 27, 9, -7, -23, -40, -57, -72, -82, -89, -94,
    239, 245, 249, 243, 227, 206, 179, 149, 119, 92, 68, 49, 29, 11, -6, -24, -40, -57, -74, -88, -97, -102, -104,
    205, 212, 215, 210, 195, 174, 148, 120, 91, 66, 45, 29, 11, -5, -21, -37, -53, -69, -85, -97, -105, -110, -111,
    164, 171, 173, 169, 155, 136, 112, 87, 63, 40, 22, 8, -5, -19, -33, -47, -61, -75, -89, -101, -109, -113, -115,
    119, 125, 127, 124, 112, 96, 77, 56, 36, 17, 3, -8, -20, -31, -43, -54, -65, -78, -91, -102, -109, -115, -118,
    72, 77, 79, 76, 67, 56, 41, 26, 10, -4, -14, -24, -32, -41, -50, -59, -69, -79, -91, -101, -109, -115, -120,
    25, 28, 30, 27, 22, 14, 5, -4, -14, -24, -32, -38, -44, -51, -57, -64, -71, -80, -90, -100, -108, -115, -122,
    -21, -18, -16, -18, -20, -24, -27, -32, -38, -43, -48, -52, -56, -60, -64, -69, -74, -82, -90, -99, -108, -115, -123,
    -63, -62, -60, -61, -61, -60, -60, -61, -61, -63, -65, -67, -69, -71, -73, -76, -80, -85, -92, -100, -109, -117, -126,
    -101, -100, -99, -99, -97, -94, -91, -88, -85, -84, -84, -84, -84, -84, -85, -86, -88, -92, -98, -105, -113, -121, -130,
    -131, -131, -130, -130, -127, -123, -118, -113, -109, -106, -104, -103, -102, -101, -99, -99, -100, -103, -107, -113, -119, -127, -135,
    -156, -156, -156, -155, -153, -148, -143, -138, -133, -129, -127, -125, -123, -121, -119, -118, -117, -119, -121, -126, -132, -138, -145,
    -179, -180, -180, -180, -177, -173, -168, -163, -158, -154, -152, -150, -147, -144, -142, -139, -138, -138, -140, -143, -148, -154, -160,
    -198, -202, -202, -202, -200, -195, -191, -187, -182, -179, -177, -175, -172, -169, -166, -163, -161, -161, -161, -163, -168, -173, -178,
    -214, -220, -222, -221, -220, -216, -212, -209, -205, -202, -201, -199, -197, -194, -191, -188, -186, -184, -183, -185, -188, -193, -198,
    -228, -235, -237, -238, -236, -233, -231, -228, -226, -224, -223, -223, -221, -219, -216, -213, -210, -208, -206, -207, -209, -213, -218,
    -237, -247, -249, -250, -249, -247, -246, -244, -243, -243, -243, -243, -243, -241, -240, -237, -234, -231, -228, -228, -229, -233, -237,
    -244, -255, -258, -259, -259, -258, -257, -257, -257, -258, -260, -262, -262, -261, -260, -258, -254, -251, -248, -246, -247, -250, -253,
    -249, -259, -263, -263, -263, -264, -264, -265, -267, -270, -273, -276, -278, -278, -277, -275, -273, -269, -265, -262, -262, -263, -265,
    // clang-format on
};

TEST(WalledIn, WalkersBuiltInHisYardDoNotRollOntoOnePoint) {
    world::MapGround ground = testing::level_ground();
    for (int gy = 0; gy < ground.height; ++gy) {
        for (int gx = 0; gx < ground.width; ++gx) {
            const int px = std::clamp(gx - kPatchX, 0, kPatchWide - 1);
            const int py = std::clamp(gy - kPatchY, 0, kPatchWide - 1);
            ground.tiles.at((static_cast<std::size_t>(gy) * ground.width) + gx).height
                = kHisYard.at((static_cast<std::size_t>(py) * kPatchWide) + px);
        }
    }
    // The ring of tiles nearest his factory was full of parked tanks; here it is no ground at all.
    const auto shut = [&ground](int gx, int gy) {
        ground.tiles.at((static_cast<std::size_t>(gy) * ground.width) + gx).terrain
            = world::Terrain::Crater;
    };
    for (int i = 0; i <= 8; ++i) {
        shut(77, 233 + i);
        shut(69 + i, 241);
    }
    const world::ScopedGround guard(ground);
    Yard y = yard(69, 233); // its north-west tile: the centre is his (73,237)
    build_all(y, std::vector<UnitKind>(10, UnitKind::Walker));
    for (const Unit& unit : y.sim.units()) {
        if (unit.id.value > y.last.value) {
            std::cout << "  (" << static_cast<double>(unit.x.raw) / Fixed::kOne << ", "
                      << static_cast<double>(unit.y.raw) / Fixed::kOne << ")";
        }
    }
    const Closest c = closest_of(y.sim, y.last);
    std::cout << "\n  ten walkers in his yard: closest pair " << c.tiles << " tiles\n";
    ASSERT_EQ(c.units, 10);
    EXPECT_GE(c.ratio, 1.0);
}

TEST(WalledIn, AYardWithRoomForThreeWalkersHoldsTheFourth) {
    // Craters all round the factory but for three tiles in a row: a walker on each end keeps its
    // clearance (1.125 tiles) from the other, and one between them would keep it from neither.
    // G190: so the first steps aside for the third, all three clear of each other, and it is the
    // fourth that no stepping aside makes room for.
    world::MapGround ground = testing::level_ground();
    constexpr int cx = kFactoryX + 4; // the middle of its 8 x 8
    constexpr int cy = kFactoryY + 4;
    for (int gy = cy - 9; gy <= cy + 9; ++gy) {
        for (int gx = cx - 9; gx <= cx + 9; ++gx) {
            const bool row = gy == cy - 6 && gx >= cx && gx <= cx + 2;
            const bool under = gy >= cy - 4 && gy < cy + 4 && gx >= cx - 4 && gx < cx + 4;
            if (!row && !under) { // but for the ground the factory itself stands on
                ground.tiles.at((static_cast<std::size_t>(gy) * ground.width) + gx).terrain
                    = world::Terrain::Crater;
            }
        }
    }
    const world::ScopedGround guard(ground);
    Yard y = yard();
    build_all(y, std::vector<UnitKind>(4, UnitKind::Walker));
    EXPECT_EQ(closest_of(y.sim, y.last).units, 3) << "the fourth was put on top of the others";
    EXPECT_GE(closest_of(y.sim, y.last).ratio, 1.0);
    EXPECT_EQ(y.sim.find(y.factory)->queue.count, 1) << "it is held, finished, and not lost";
}

// ---- 2. THE POCKET ----

TEST(WalledIn, AWalkerInHisPocketGetsOut) {
    const world::ScopedGround guard(testing::level_ground());
    // From (69,254) it goes to and fro (`kTurnedBackLimit`); from (67,255) it stalls against a
    // turret (`kStallReplanTicks`). Each is what gets it out of its own.
    for (const TileXY from : {TileXY{69, 254}, TileXY{67, 255}}) {
        for (const bool east_shut : {false, true}) {
            Sim sim = pocket(UnitKind::Walker, east_shut, from);
            const Walk walk = send_out(sim, 6000);
            EXPECT_GE(walk.arrived, 0) << "from x " << int{from.x} << ", east shut: " << east_shut;
            EXPECT_LT(walk.worst_still, 2 * kStallReplanTicks);
            EXPECT_EQ(count(walk.lines, "gave_up"), 0);
        }
    }
}

TEST(WalledIn, EveryVehicleInHisPocketGetsOut) {
    const world::ScopedGround guard(testing::level_ground());
    for (const UnitKind kind : {UnitKind::Tank, UnitKind::Turret, UnitKind::Scavenger}) {
        Sim sim = pocket(kind, true);
        const Walk walk = send_out(sim, 9000);
        EXPECT_GE(walk.arrived, 0) << spec_of(kind).name;
    }
}

TEST(WalledIn, TheWalkOutIsTheSameEveryTime) {
    const world::ScopedGround guard(testing::level_ground());
    Sim a = pocket(UnitKind::Walker, true);
    Sim b = pocket(UnitKind::Walker, true);
    EXPECT_EQ(send_out(a, 6000).arrived, send_out(b, 6000).arrived);
    EXPECT_EQ(a.state_hash(), b.state_hash());
    EXPECT_EQ(app::describe_state(a), app::describe_state(b));
}

/// A crowd at its destination is not a pocket: nobody pushes his way into it, and it comes to rest.
TEST(WalledIn, ACrowdOfWalkersSentToOneTileStandsClear) {
    const world::ScopedGround guard(testing::level_ground());
    for (const bool post : {false, true}) {
        Scenario scenario{};
        scenario.seed = 42;
        scenario.objectives = {};
        for (int i = 0; i < 10; ++i) {
            scenario.spawns.push_back(
                Spawn{UnitKind::Walker, Side::Player, 40 + (2 * (i % 5)), 40 + (2 * (i / 5))});
        }
        scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 200, 200});
        Sim sim = Sim::create(scenario);
        for (std::uint32_t id = 1; id <= 10; ++id) {
            const Fixed x = Fixed::from_int(80);
            const Fixed y = Fixed::from_int(60);
            if (post) {
                sim.enqueue(Order{UnitId{id}, orders::GuardAt{x, y}});
            } else {
                sim.enqueue(Order{UnitId{id}, orders::MoveTo{x, y}});
            }
        }
        for (int tick = 0; tick < 4000; ++tick) {
            sim.step();
        }
        for (std::size_t i = 0; i < 10; ++i) {
            const Unit& a = sim.units().at(i);
            EXPECT_EQ(a.vx.raw, 0) << "unit " << a.id.value << ", posted: " << post;
            // One posted walker may end its order at the crowd's edge, no nearer, and say so.
            EXPECT_LT(std::hypot(static_cast<double>(a.x.raw - (80 * Fixed::kOne)),
                                 static_cast<double>(a.y.raw - (60 * Fixed::kOne))),
                      4.0 * Fixed::kOne)
                << "unit " << a.id.value << ", posted: " << post;
            for (std::size_t j = i + 1; j < 10; ++j) {
                EXPECT_GE(gap(a, sim.units().at(j)) * Fixed::kOne,
                          clearance(UnitKind::Walker, UnitKind::Walker))
                    << a.id.value << " and " << j + 1 << ", posted: " << post;
            }
        }
    }
}

/// A blocker nothing can shove: the wheeled recycler, a solid in the ground, across the mouth of a
/// dead end. The order ends, says who it was, once, and leaves no route behind it.
TEST(WalledIn, AnOrderThatCannotBeCarriedOutNamesWhoIsInTheWayOnce) {
    world::MapGround ground = testing::level_ground();
    for (int gy = 90; gy <= 110; ++gy) {
        for (int gx = 90; gx <= 110; ++gx) {
            const bool cell = gy >= 99 && gy <= 101 && gx >= 99;
            if (!cell) {
                ground.tiles.at((static_cast<std::size_t>(gy) * ground.width) + gx).terrain
                    = world::Terrain::Crater;
            }
        }
    }
    const world::ScopedGround guard(ground);
    Scenario scenario{};
    scenario.seed = 42;
    scenario.objectives = {};
    scenario.spawns.push_back(Spawn{UnitKind::Walker, Side::Player, 100, 100});
    scenario.spawns.push_back(Spawn{UnitKind::Recycler, Side::Player, 107, 100});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 200, 30});
    Sim sim = Sim::create(scenario);
    const Walk walk = send_out(sim, 1500);
    EXPECT_EQ(walk.arrived, -1);
    EXPECT_EQ(count(walk.lines, "gave_up:blocked_by:2"), 1);
    EXPECT_EQ(count(walk.lines, "gave_up"), 1);
    const Unit& unit = *sim.find(UnitId{1});
    EXPECT_EQ(unit.stance, Stance::Idle);
    EXPECT_NE(unit.route.failure, RouteFailure::None);
    EXPECT_FALSE(unit.route.following()) << "a stale route is left on a unit that is going nowhere";
}

// ---- 3. NOBODY BLOCKED, NOTHING CHANGED ----

TEST(WalledIn, ABattleWithNobodyBlockedCarriesNothingNew) {
    const world::ScopedGround guard(testing::level_ground());
    Scenario scenario{};
    scenario.seed = 42;
    scenario.objectives = {};
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 60, 60});
    scenario.spawns.push_back(Spawn{UnitKind::Walker, Side::Player, 60, 70});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 200, 200});
    Sim sim = Sim::create(scenario);
    sim.enqueue(Order{UnitId{1}, orders::MoveTo{Fixed::from_int(90), Fixed::from_int(75)}});
    sim.enqueue(Order{UnitId{2}, orders::MoveTo{Fixed::from_int(90), Fixed::from_int(95)}});
    for (int tick = 0; tick < 200; ++tick) {
        sim.step();
    }
    // The hash of the same battle on the build before G185 (e128eda).
    EXPECT_EQ(sim.state_hash(), 8166159035736085403ULL);
    EXPECT_EQ(app::describe_state(sim).find("hemmed"), std::string::npos);
}

} // namespace protekt::sim

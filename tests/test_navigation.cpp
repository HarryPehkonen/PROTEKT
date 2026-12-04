#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/world.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

/// Movement over terrain that is in the way.
///
/// The simulation steers in a STRAIGHT LINE at the current goal and, when a step is refused,
/// retries along each axis separately so a unit slides along a crater rim. It does not plan a
/// route; what it does about a CONCAVE corner -- where the goal direction and both axis components
/// are blocked at once -- is a short remembered detour, chosen in sim/steering.hpp.
///
/// The failure mode is silent: a unit that cannot get through keeps its order, keeps its stance and
/// does nothing, which from outside looks exactly like a unit nobody has ordered yet. That is why
/// the terrain in the corner case is ASSERTED here rather than described -- if the world changes,
/// this file stops testing what it names.
namespace protekt::sim {
namespace {

/// A base far to the south-east of a chosen trap tile, and one tank. The base is unarmed, so
/// nothing can kill the tank: whatever it does, it does on its own.
[[nodiscard]] Scenario one_tank_at(int tile_x, int tile_y) {
    Scenario scenario{};
    scenario.seed = 42;
    Spawn tank{};
    tank.side = Side::Player;
    tank.kind = UnitKind::Tank;
    tank.tile_x = tile_x;
    tank.tile_y = tile_y;
    scenario.spawns.push_back(tank);
    Spawn base{};
    base.side = Side::Enemy;
    base.kind = UnitKind::Factory;
    base.tile_x = 147;
    base.tile_y = 166;
    scenario.spawns.push_back(base);
    return scenario;
}

struct Advance {
    int start_x{};
    int start_y{};
    int end_x{};
    int end_y{};
    Stance stance{};
    bool alive{};
};

/// Orders the tank onto the enemy base and reports where it got to.
[[nodiscard]] Advance drive(int tile_x, int tile_y, int ticks) {
    Sim sim = Sim::create(one_tank_at(tile_x, tile_y));
    UnitId tank{};
    UnitId base{};
    for (const Unit& unit : sim.units()) {
        if (unit.side == Side::Player) {
            tank = unit.id;
        } else {
            base = unit.id;
        }
    }
    sim.enqueue(Order{tank, orders::Attack{base}});

    Advance result{};
    result.start_x = sim.find(tank)->x.floor_int();
    result.start_y = sim.find(tank)->y.floor_int();
    for (int tick = 0; tick < ticks; ++tick) {
        sim.step();
    }
    const Unit* self = sim.find(tank);
    result.end_x = self->x.floor_int();
    result.end_y = self->y.floor_int();
    result.stance = self->stance;
    result.alive = self->alive;
    return result;
}

constexpr int kTrapX = 43;
constexpr int kTrapY = 68;

} // namespace

TEST(Navigation, AUnitOnOpenGroundClosesOnItsTarget) {
    // The control. Without it, the stuck test below could pass for the wrong reason -- an order
    // that was never accepted looks identical to a unit that cannot move. Here it is accepted and
    // works.
    const Advance advance = drive(kTrapX, kTrapY - 4, 600);
    EXPECT_TRUE(advance.alive);
    EXPECT_EQ(advance.stance, Stance::Attack) << "the order was accepted";
    const int moved = (advance.end_x - advance.start_x) + (advance.end_y - advance.start_y);
    EXPECT_GT(moved, 30) << "600 ticks at 6 tiles/s is 120 tiles of travel available; it made "
                         << moved << " tiles of net progress";
}

TEST(Navigation, AUnitInAConcaveCraterCornerFindsItsWayOut) {
    // The corner that held a tank for 3000 ticks: at (43,68) the tiles east, south and the diagonal
    // are all crater, with open ground to the north and west. The terrain is asserted rather than
    // described, so this cannot quietly become a record of different ground after a world change.
    EXPECT_EQ(world::sample(42, kTrapX + 1, kTrapY).terrain, world::Terrain::Crater) << "east";
    EXPECT_EQ(world::sample(42, kTrapX, kTrapY + 1).terrain, world::Terrain::Crater) << "south";
    EXPECT_EQ(world::sample(42, kTrapX + 1, kTrapY + 1).terrain, world::Terrain::Crater)
        << "the diagonal";
    EXPECT_NE(world::sample(42, kTrapX - 1, kTrapY).terrain, world::Terrain::Crater)
        << "there is a way out to the west";

    const Advance advance = drive(kTrapX, kTrapY, 1200);
    EXPECT_TRUE(advance.alive)
        << "nothing here can kill it; if it died, this measures something else";
    EXPECT_EQ(advance.stance, Stance::Attack) << "the order WAS accepted";
    const int moved = (advance.end_x - advance.start_x) + (advance.end_y - advance.start_y);
    EXPECT_GT(moved, 30) << "it must leave the pocket: it made " << moved
                         << " tiles of net progress";
}

TEST(Navigation, ATankOrderedOntoAFactoryReachesItAndDamagesIt) {
    // The measurement that started this: in fifty battles no unit ever damaged a base, because no
    // unit could get there. This is the end-to-end statement of the fix.
    Sim sim = Sim::create(one_tank_at(kTrapX, kTrapY));
    UnitId tank{};
    UnitId base{};
    for (const Unit& unit : sim.units()) {
        if (unit.side == Side::Player) {
            tank = unit.id;
        } else {
            base = unit.id;
        }
    }
    sim.enqueue(Order{tank, orders::Attack{base}});

    std::uint16_t lowest = sim.find(base)->hp;
    int first_damage = 0;
    for (int tick = 1; tick <= 2400; ++tick) {
        sim.step();
        const std::uint16_t hp = sim.find(base)->hp;
        if (hp < lowest) {
            lowest = hp;
            if (first_damage == 0) {
                first_damage = tick;
            }
        }
    }
    EXPECT_TRUE(sim.find(tank)->alive) << "it died on the way, so this measures something else";
    EXPECT_LT(lowest, 400) << "the base took no damage at all";
    // RE-RECORDED, round 19, L2: 914 -> 1009. The enemy "base" this tank is ordered onto is a
    // scenario factory, 8 x 8 now (it was a point): the tank has to reach the edge of a larger
    // body, along a different route round it. (981 before NAV1's route.)
    // RE-RECORDED, round 19, L4: 1009 -> 1002. A building's footprint is its hit shape now, so the
    // tank's first bolt strikes the factory's EDGE (seven ticks earlier) rather than the point at
    // its centre.
    // RE-RECORDED, N5: 1002 -> 1004. What stops a unit is the building's DRAWN box now (6 x 6 of
    // the 8 x 8 factory), and the same box is what the bolt strikes, so the tank's route round it
    // and the edge its first bolt meets both move: two ticks later.
    // RE-RECORDED, N9 (a gun chooses its target on a 15-tick beat): 1004 -> 1020. The route is the
    // same; the tank's gun finds the base on its next beat rather than the tick it comes in range,
    // and the bolt lands that much later. Restored exactly by `kThinkBeatTicks` = 1.
    // RE-RECORDED, M1 (the slope): 1020 -> 1110. A thousand-tick drive across hill country is no
    // longer at one speed: uphill is slower and downhill faster (`grade_factor`), and on this trip
    // the climbing costs more than the descending gives back, 90 ticks in all. The route (A*, which
    // reads passability and not height) is the same tiles.
    // RE-RECORDED, G1 (go around): 1110 -> 1082. The route now keeps clear of the ground the slide
    // throws a unit off, which on this trip is a shorter way round: 28 ticks sooner. Old value 1110
    // is the code at 20ec749; restored exactly by reverting the planner to that commit.
    // RE-MEASURED, G6 (the press): 1082 -> 1185. A HILL-TRAVEL scenario: the 140-tile drive climbs
    // about 1300 height units on the way (1239 on the old route, 1292 on the new), and uphill the
    // press slows a tank more than the old grade did. The tank's average speed falls from 0.134 to
    // 0.119 tiles a tick, although the route the press-derived wall allows is shorter (141.0 tiles
    // driven, was 145.1). Old value 1082 is the code at 896f2e5, measured again on that tree. Two
    // runs of the new value agree. Sabotage proof: making downhill SLOWER (`c - a` for `c + a` in
    // `driven_press`) and the tank never reaches the base (0).
    // RE-RECORDED, G31 (THE PRESS PRICES THE PLAN, `route_detail::press_cost_of`): 1185 -> 1215.
    // Old value 1185 is the code at 0051631, restored exactly with the cost compiled out (a
    // temporary toggle, removed). The 140-tile drive over hill country now takes the gentler
    // ground where there is any: a longer way, 30 ticks of it, that the press does not take back.
    // RE-RECORDED, G39 (A RING GOAL ENDS AS NEAR AS THE GROUND ALLOWS, `plan_route`): 1215 -> 1212.
    // Old value 1215 is the code at 5176e12, restored exactly by putting the planner's goal set
    // back to `nearest + 1` rings (the patch reversed, measured). The factory is a building -- a
    // ring goal -- and the drive used to end on the far edge of the wider set; it ends one ring
    // nearer, so the tank is in its gun's range three ticks sooner.
    EXPECT_EQ(first_damage, 1212)
        << "and it takes about a thousand ticks to get there and open fire";
}

} // namespace protekt::sim

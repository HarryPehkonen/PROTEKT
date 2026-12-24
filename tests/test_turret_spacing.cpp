// G151: THE TURRETS STILL STAND ON EACH OTHER'S LAP. Harri, 2026-12-24: "The turrets are still
// pretty close to each other". In his dump two pairs of a hold's three stood 0.52 of a tile apart,
// centre to centre, where two turrets owe each other `clearance`: one whole tile.
//
// Two causes, two rules. A HOLD sent every one of its units to the one point; now each has its own
// seat (`seat_holds`). A DEPLOY asked whether its TILE was free; two turrets on neighbouring tiles
// can stand half a tile apart, so now it asks whether the ground is CLEAR (`deploy_blocker`).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kX = 100;
constexpr int kY = 100;

/// Where a unit is to stand, raw.
struct Place {
    UnitKind kind{};
    std::int64_t x{};
    std::int64_t y{};
};

[[nodiscard]] Place place_of(const Unit& unit) { return {unit.kind, unit.x.raw, unit.y.raw}; }

[[nodiscard]] double tiles_apart(const Place& a, const Place& b) {
    return std::hypot(static_cast<double>(a.x - b.x), static_cast<double>(a.y - b.y)) / Fixed::kOne;
}

void expect_all_clear(const std::vector<Place>& places) {
    for (std::size_t i = 0; i < places.size(); ++i) {
        for (std::size_t j = i + 1; j < places.size(); ++j) {
            const double owed
                = static_cast<double>(clearance(places[i].kind, places[j].kind)) / Fixed::kOne;
            EXPECT_GE(tiles_apart(places[i], places[j]), owed) << "units " << i << " and " << j;
        }
    }
}

/// Where the hold's orders send its units: a Deploy to its tile's middle, a GuardAt to its point.
[[nodiscard]] std::vector<Place> sent_to(const std::vector<Order>& orders, const Sim& sim) {
    std::vector<Place> places;
    for (const Order& order : orders) {
        const UnitKind kind = sim.find(order.unit)->kind;
        if (const auto* deploy = std::get_if<orders::Deploy>(&order.payload)) {
            places.push_back({kind, Fixed::from_int(deploy->tile_x).raw + (Fixed::kOne / 2),
                              Fixed::from_int(deploy->tile_y).raw + (Fixed::kOne / 2)});
        } else if (const auto* guard = std::get_if<orders::GuardAt>(&order.payload)) {
            places.push_back({kind, guard->x.raw, guard->y.raw});
        }
    }
    return places;
}

[[nodiscard]] Script hold_script(std::vector<UnitKind> kinds, int x = kX, int y = kY) {
    Script script;
    script.points = {ScriptPoint{"mouth", x, y}};
    script.holds = {ScriptHold{"mouth", std::move(kinds), {}}};
    return script;
}

struct Rig {
    world::MapGround ground;
    world::ScopedGround guard;
    Sim sim;
    std::vector<DeployNote> notes;

    Rig(world::MapGround drawn, const std::vector<Spawn>& spawns)
        : ground(std::move(drawn)), guard(ground), sim(Sim::create(scenario_of(spawns))) {
        sim.deploy_notes([this](const DeployNote& note) { notes.push_back(note); });
    }
    [[nodiscard]] static Scenario scenario_of(const std::vector<Spawn>& spawns) {
        Scenario scenario{};
        scenario.seed = kSeed;
        scenario.spawns = spawns;
        return scenario;
    }
    void run(int ticks) {
        for (int t = 0; t < ticks; ++t) {
            sim.step();
        }
    }
    [[nodiscard]] const Unit& unit(std::size_t index) const { return sim.units().at(index); }
    void deploy(std::size_t index, int x, int y) {
        sim.enqueue(Order{unit(index).id, orders::Deploy{x, y}});
    }
};

[[nodiscard]] std::unique_ptr<Rig> level(const std::vector<Spawn>& spawns) {
    return std::make_unique<Rig>(testing::level_ground(), spawns);
}

[[nodiscard]] Spawn alien(UnitKind kind, int x, int y) { return Spawn{kind, Side::Enemy, x, y}; }

[[nodiscard]] std::vector<Order> first_orders(const Script& script, const Sim& sim) {
    ai::ScriptedCommander commander;
    commander.set_script(script, observe(sim, Side::Enemy));
    std::vector<Order> orders;
    commander.think(observe(sim, Side::Enemy), orders);
    return orders;
}

} // namespace

TEST(TurretSpacing, AHoldOfThreeTurretsGivesEachItsOwnSlot) {
    auto rig = level({alien(UnitKind::Turret, kX + 8, kY), alien(UnitKind::Turret, kX + 8, kY + 2),
                      alien(UnitKind::Turret, kX + 8, kY + 4)});
    const Script script = hold_script({UnitKind::Turret, UnitKind::Turret, UnitKind::Turret});
    const std::vector<Order> orders = first_orders(script, rig->sim);
    const std::vector<Place> slots = sent_to(orders, rig->sim);
    ASSERT_EQ(slots.size(), 3U);
    expect_all_clear(slots);
    const Place point{UnitKind::Turret, Fixed::from_int(kX).raw + (Fixed::kOne / 2),
                      Fixed::from_int(kY).raw + (Fixed::kOne / 2)};
    EXPECT_EQ(tiles_apart(slots[0], point), 0.0) << "the point itself is the first slot";
    EXPECT_LE(tiles_apart(slots[1], point), 1.0) << "and the others are the nearest";
    EXPECT_LE(tiles_apart(slots[2], point), 1.0);
    // HIS ACCEPTANCE: and once they are up they stand clear of one another.
    for (const Order& order : orders) {
        rig->sim.enqueue(order);
    }
    rig->run(1500);
    std::vector<Place> up;
    for (const Unit& unit : rig->sim.units()) {
        EXPECT_EQ(unit.kind, UnitKind::DeployedTurret) << "unit " << unit.id.value;
        up.push_back(place_of(unit));
    }
    expect_all_clear(up);
}

TEST(TurretSpacing, AMixedHoldKeepsTheTanksOffTheTurretsGun) {
    auto rig = level({alien(UnitKind::Turret, kX + 8, kY), alien(UnitKind::Tank, kX + 8, kY + 2),
                      alien(UnitKind::Tank, kX + 8, kY + 4)});
    const auto slots = sent_to(
        first_orders(hold_script({UnitKind::Turret, UnitKind::Tank, UnitKind::Tank}), rig->sim),
        rig->sim);
    ASSERT_EQ(slots.size(), 3U);
    expect_all_clear(slots);
}

TEST(TurretSpacing, TwoHoldsAtOnePointShareTheirSlotsOut) {
    auto rig
        = level({alien(UnitKind::Turret, kX + 8, kY), alien(UnitKind::Turret, kX + 8, kY + 2)});
    Script script = hold_script({UnitKind::Turret});
    script.holds.push_back(script.holds.front()); // as a layout that names a point twice does
    const auto slots = sent_to(first_orders(script, rig->sim), rig->sim);
    ASSERT_EQ(slots.size(), 2U);
    expect_all_clear(slots);
}

// Craters on every side but the south, and one cut-off tile in them: the slots go where a turret
// can stand AND get to.
TEST(TurretSpacing, SlotsAreOnGroundTheUnitsCanReach) {
    world::MapGround ground = testing::level_ground();
    for (int y = kY - 12; y <= kY + 12; ++y) {
        for (int x = kX - 12; x <= kX + 12; ++x) {
            const bool corridor = x == kX && y >= kY;
            const bool pocket = x == kX && y == kY - 2;
            if (!corridor && !pocket) {
                ground.tiles.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    .terrain
                    = world::Terrain::Crater;
            }
        }
    }
    Rig rig(ground, {alien(UnitKind::Turret, kX, kY + 9), alien(UnitKind::Turret, kX, kY + 7),
                     alien(UnitKind::Turret, kX, kY + 5)});
    const auto slots = sent_to(
        first_orders(hold_script({UnitKind::Turret, UnitKind::Turret, UnitKind::Turret}), rig.sim),
        rig.sim);
    ASSERT_EQ(slots.size(), 3U);
    expect_all_clear(slots);
    for (const Place& slot : slots) {
        EXPECT_EQ(slot.x >> Fixed::kShift, kX) << "down the corridor, not in the pocket";
        EXPECT_GE(slot.y >> Fixed::kShift, kY);
    }
}

TEST(TurretSpacing, AHoldWithoutRoomForItsUnitsIsRefusedByName) {
    world::MapGround ground = testing::level_ground();
    for (int y = kY - 12; y <= kY + 12; ++y) {
        for (int x = kX - 12; x <= kX + 12; ++x) {
            if (y != kY || (x != kX && x != kX + 1)) { // two tiles open, craters all round
                ground.tiles.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    .terrain
                    = world::Terrain::Crater;
            }
        }
    }
    const Rig rig(ground, {});
    const auto check = [&rig](std::vector<UnitKind> kinds) {
        return check_script_holds(hold_script(std::move(kinds)), kSeed, rig.sim.units(),
                                  rig.sim.volumes());
    };
    EXPECT_EQ(check({UnitKind::Turret, UnitKind::Turret}), "");
    const std::string refused = check({UnitKind::Turret, UnitKind::Turret, UnitKind::Turret});
    EXPECT_NE(refused.find("'mouth' has room for 2 of its 3 units"), std::string::npos) << refused;
}

// The tile it is sent to is free; the ground is not CLEAR: 0.71 of a tile from a deployed turret.
TEST(TurretSpacing, ADeployInsideAnothersClearanceIsMovedOn) {
    auto rig
        = level({alien(UnitKind::DeployedTurret, kX, kY), alien(UnitKind::Turret, kX, kY + 6)});
    rig->deploy(1, kX - 1, kY - 1);
    rig->run(1500);
    EXPECT_EQ(rig->unit(1).kind, UnitKind::DeployedTurret) << "it still deploys, on clear ground";
    expect_all_clear({place_of(rig->unit(0)), place_of(rig->unit(1))});
    ASSERT_FALSE(rig->notes.empty()) << "a refusal is never silent";
    EXPECT_EQ(rig->notes.front().kind, DeployNote::Kind::Moved);
    EXPECT_EQ(rig->notes.front().blocker, rig->unit(0).id);
}

// Turrets on every second corner: three tiles in four are EMPTY, and none is clear.
TEST(TurretSpacing, ADeployWithNoClearGroundInReachSaysSoByName) {
    std::vector<Spawn> spawns;
    for (int dy = -4; dy <= 4; dy += 2) {
        for (int dx = -4; dx <= 4; dx += 2) {
            spawns.push_back(alien(UnitKind::DeployedTurret, kX + dx, kY + dy));
        }
    }
    const std::size_t last = spawns.size();
    spawns.push_back(alien(UnitKind::Turret, kX + 1, kY + 1));
    auto rig = level(spawns);
    rig->deploy(last, kX + 1, kY + 1);
    rig->run(400);
    EXPECT_EQ(rig->unit(last).kind, UnitKind::Turret);
    EXPECT_EQ(rig->unit(last).stance, Stance::Idle) << "the order ends, whole";
    ASSERT_EQ(rig->notes.size(), 1U) << "said once";
    EXPECT_EQ(rig->notes.front().kind, DeployNote::Kind::NoRoom);
    const std::string line = deploy_note_line(rig->notes.front());
    EXPECT_NE(line.find("deploy refused: footprint blocked by unit "), std::string::npos) << line;
    EXPECT_NE(line.find("no free footprint"), std::string::npos) << line;
}

// Harri's own way: several turrets selected, one point. From every side, on the real ground too.
TEST(TurretSpacing, TurretsSentToOnePointStandClearFromWhereverTheyCome) {
    const std::vector<std::vector<Spawn>> groups{
        {alien(UnitKind::Turret, 116, 225), alien(UnitKind::Turret, 118, 221),
         alien(UnitKind::Turret, 115, 223)},
        {alien(UnitKind::Turret, 142, 242), alien(UnitKind::Turret, 140, 240),
         alien(UnitKind::Turret, 146, 240)},
        {alien(UnitKind::Turret, 129, 230), alien(UnitKind::Turret, 134, 235),
         alien(UnitKind::Turret, 129, 241), alien(UnitKind::Turret, 123, 235)},
    };
    for (std::size_t g = 0; g < groups.size(); ++g) {
        SCOPED_TRACE("group " + std::to_string(g));
        Sim sim = Sim::create(Rig::scenario_of(groups[g]));
        for (const Unit& unit : sim.units()) {
            sim.enqueue(Order{unit.id, orders::Deploy{129, 235}}); // his mouth_north
        }
        for (int t = 0; t < 6000; ++t) {
            sim.step();
        }
        std::vector<Place> up;
        for (const Unit& unit : sim.units()) {
            EXPECT_EQ(unit.kind, UnitKind::DeployedTurret) << "unit " << unit.id.value;
            up.push_back(place_of(unit));
        }
        expect_all_clear(up);
    }
}

// A `Defend` deploys where it stands once its enemy is in range: not on a friend's lap either.
TEST(TurretSpacing, ADefendDrivesOnPastADeployedFriend) {
    auto rig = level({alien(UnitKind::DeployedTurret, kX, kY), alien(UnitKind::Turret, kX - 5, kY),
                      Spawn{UnitKind::Factory, Side::Player, kX + 12, kY - 4}});
    // The factory's centre is 16 tiles from the friend: the range is crossed on its very lap.
    rig->sim.enqueue(Order{rig->unit(1).id, orders::Defend{rig->unit(2).id}});
    rig->run(400);
    ASSERT_EQ(rig->unit(1).kind, UnitKind::DeployedTurret);
    expect_all_clear({place_of(rig->unit(0)), place_of(rig->unit(1))});
}

TEST(TurretSpacing, ADeployedTurretIsNeverMovedByAnArrivingUnit) {
    auto rig = level({alien(UnitKind::DeployedTurret, kX, kY), alien(UnitKind::Turret, kX + 6, kY),
                      alien(UnitKind::Tank, kX - 6, kY)});
    const Place before = place_of(rig->unit(0));
    rig->deploy(1, kX, kY);
    rig->sim.enqueue(
        Order{rig->unit(2).id, orders::GuardAt{Fixed::from_int(kX), Fixed::from_int(kY)}});
    for (int t = 0; t < 1200; ++t) {
        rig->sim.step();
        ASSERT_EQ(rig->unit(0).x.raw, before.x) << "tick " << t;
        ASSERT_EQ(rig->unit(0).y.raw, before.y) << "tick " << t;
    }
    EXPECT_EQ(rig->unit(1).kind, UnitKind::DeployedTurret);
}

// THE RULING THAT MUST NOT MOVE: tanks stand three quarters of a tile apart, and may.
TEST(TurretSpacing, TanksMayStillStandThreeQuartersOfATileApart) {
    EXPECT_EQ(clearance(UnitKind::Tank, UnitKind::Tank), (3 << 16) / 4);
    std::vector<Spawn> spawns;
    spawns.reserve(6);
    for (int i = 0; i < 6; ++i) {
        spawns.push_back(alien(UnitKind::Tank, kX - 8 + (i % 3), kY + (i / 3)));
    }
    auto rig = level(spawns);
    for (const Unit& unit : rig->sim.units()) {
        rig->sim.enqueue(Order{unit.id, orders::MoveTo{Fixed::from_int(kX), Fixed::from_int(kY)}});
    }
    rig->run(900);
    double closest = 1e9;
    for (std::size_t i = 0; i < 6; ++i) {
        for (std::size_t j = i + 1; j < 6; ++j) {
            closest
                = std::min(closest, tiles_apart(place_of(rig->unit(i)), place_of(rig->unit(j))));
        }
    }
    EXPECT_GE(closest, 0.75);
    EXPECT_LT(closest, 0.95) << "tanks were pushed out to a turret's clearance";
}

} // namespace protekt::sim

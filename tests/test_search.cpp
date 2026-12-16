// G94: WHERE IS THAT COMING FROM. With the knowledge model on, a combatant that took damage, has no
// enemy Seen and whose attacker still lives goes to the place it was hurt from and sweeps out from
// there in square rings -- visibly, a leg at a time -- until it sees something, finishes, runs out
// of time, or is hurt somewhere else. With the model off none of it exists.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

constexpr std::uint32_t kMe = 7;
constexpr std::uint32_t kFoe = 9;

UnitView view(std::uint32_t id, UnitKind kind, Side side, int x, int y, std::uint16_t hp = 100) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = side;
    v.x = x;
    v.y = y;
    v.raw_x = x << 16;
    v.raw_y = y << 16;
    v.hp = hp;
    v.idle = true;
    return v;
}

/// One tank of ours at (100,100); one enemy tank (kFoe), as known: `sight` and, when not Seen,
/// where it is remembered (`fx`, `fy`) having been reached at `last`.
Observation fogged(Tick tick, std::uint16_t hp, std::optional<Sight> sight = std::nullopt,
                   int fx = 160, int fy = 100, Tick last = 0, bool idle = true) {
    Observation o;
    o.tick = tick;
    o.fog = true;
    o.own.push_back(view(kMe, UnitKind::Tank, Side::Player, 100, 100, hp));
    o.own.back().idle = idle;
    if (!idle) {
        o.own.back().raw_vx = 1 << 12; // driving: it is not stood still
    }
    if (sight.has_value()) {
        o.enemy.push_back(view(kFoe, UnitKind::Tank, Side::Enemy, fx, fy));
        o.sightings.push_back(Sighting{*sight, last});
        o.remembered.push_back(o.enemy.back());
    }
    return o;
}

std::vector<Order> thought(ScriptedCommander& commander, const Observation& observation) {
    std::vector<Order> out;
    commander.think(observation, out);
    return out;
}

const Order* order_of(const std::vector<Order>& orders, std::uint32_t unit) {
    for (const Order& order : orders) {
        if (order.unit.value == unit) {
            return &order;
        }
    }
    return nullptr;
}

std::optional<std::pair<int, int>> move_of(const std::vector<Order>& orders) {
    if (const Order* order = order_of(orders, kMe)) {
        if (const auto* move = std::get_if<orders::MoveTo>(&order->payload)) {
            return std::pair{move->x.floor_int(), move->y.floor_int()};
        }
    }
    return std::nullopt;
}

bool has(const std::ostringstream& trace, const std::string& text) {
    return trace.str().find(text) != std::string::npos;
}

// A commander that has seen the tank healthy at tick 0 and is hurt at tick 30.
struct Hurt {
    ScriptedCommander commander{30};
    std::ostringstream trace;
    Hurt() {
        commander.set_trace(&trace);
        thought(commander, fogged(0, 100));
    }
};

TEST(Search, AHurtUnitWithNothingSightedMovesAwayFromWhereItStands) {
    Hurt h;
    // Hurt; the one who did it is out of radar and has left no memory of where it stood.
    const std::vector<Order> orders = thought(h.commander, fogged(30, 70, Sight::Unseen));
    const auto move = move_of(orders);
    EXPECT_EQ(move, (std::optional<std::pair<int, int>>{
                        {100 + ScriptedCommander::kSearchRingTiles, 100}}))
        << "a hurt unit with nothing in sight just stands there; or no place to go to: it starts "
           "its first ring where it stands";
}

TEST(Search, ItGoesFirstToTheRememberedPlaceItWasHurtFromAndSaysSo) {
    Hurt h;
    const std::vector<Order> orders
        = thought(h.commander, fogged(30, 70, Sight::Stale, 130, 100, 20));
    ASSERT_EQ(move_of(orders), (std::optional<std::pair<int, int>>{{130, 100}}));
    EXPECT_TRUE(has(h.trace, "[30] unit 7 search_nearby: nothing sighted, sweeping from (130,100)"))
        << h.trace.str();
}

TEST(Search, ItSweepsSquareRingsCounterClockwiseOneLegPerArrival) {
    Hurt h;
    std::vector<std::pair<int, int>> legs;
    for (Tick t = 30; t < 30 + 30 * 40; t += 30) {
        const auto move = move_of(thought(
            h.commander, fogged(t, 70, t == 30 ? std::optional{Sight::Unseen} : std::nullopt)));
        if (move) {
            legs.push_back(*move);
        }
    }
    ASSERT_EQ(legs.size(), static_cast<std::size_t>(ScriptedCommander::kSearchLegs - 1));
    const int r = ScriptedCommander::kSearchRingTiles;
    const std::vector<std::pair<int, int>> ring1
        = {{100 + r, 100}, {100 + r, 100 + r}, {100, 100 + r}, {100 - r, 100 + r},
           {100 - r, 100}, {100 - r, 100 - r}, {100, 100 - r}, {100 + r, 100 - r}};
    EXPECT_TRUE(std::equal(ring1.begin(), ring1.end(), legs.begin()));
    EXPECT_EQ(legs.at(8), (std::pair{100 + 2 * r, 100})) << "the second ring is twice as far out";
    EXPECT_EQ(legs.at(16), (std::pair{100 + 3 * r, 100}));
    EXPECT_TRUE(has(h.trace, "search_nearby: swept every ring, nothing found")) << h.trace.str();
}

TEST(Search, ItEndsTheMomentSomethingIsSighted) {
    Hurt h;
    thought(h.commander, fogged(30, 70, Sight::Unseen));
    const std::vector<Order> orders
        = thought(h.commander, fogged(60, 70, Sight::Seen, 140, 100, 60));
    const Order* order = order_of(orders, kMe);
    ASSERT_NE(order, nullptr);
    EXPECT_TRUE(std::holds_alternative<orders::Attack>(order->payload));
    EXPECT_TRUE(has(h.trace, "search_nearby: ended, an enemy is sighted")) << h.trace.str();
}

TEST(Search, ItGivesUpAfterTheSearchTicks) {
    Hurt h;
    thought(h.commander, fogged(30, 70, Sight::Unseen));
    // Driving the whole time (not idle): no leg is asked for until the leg's own timer runs out.
    const Tick end = 30 + ScriptedCommander::kSearchTicks;
    for (Tick t = 60; t < end; t += 30) {
        thought(h.commander, fogged(t, 70, std::nullopt, 0, 0, 0, false));
    }
    EXPECT_FALSE(has(h.trace, "ended, out of time"));
    const std::vector<Order> orders
        = thought(h.commander, fogged(end, 70, std::nullopt, 0, 0, 0, false));
    EXPECT_EQ(order_of(orders, kMe), nullptr) << "out of time: it goes back to what it was doing";
    EXPECT_TRUE(
        has(h.trace, "[" + std::to_string(end) + "] unit 7 search_nearby: ended, out of time"))
        << h.trace.str();
}

TEST(Search, HurtSomewhereNewStartsTheSearchOverFromThere) {
    Hurt h;
    thought(h.commander, fogged(30, 70, Sight::Stale, 130, 100, 20));
    const std::vector<Order> orders
        = thought(h.commander, fogged(60, 50, Sight::Stale, 100, 180, 50));
    EXPECT_EQ(move_of(orders), (std::optional<std::pair<int, int>>{{100, 180}}));
    EXPECT_TRUE(has(h.trace, "search_nearby: ended, hurt somewhere new")) << h.trace.str();
    EXPECT_TRUE(
        has(h.trace, "[60] unit 7 search_nearby: nothing sighted, sweeping from (100,180)"));
}

TEST(Search, HurtAgainFromTheSamePlaceDoesNotStartItOver) {
    Hurt h;
    thought(h.commander, fogged(30, 70, Sight::Stale, 130, 100, 20));
    thought(h.commander, fogged(60, 50, Sight::Stale, 133, 100, 50));
    EXPECT_FALSE(has(h.trace, "hurt somewhere new")) << h.trace.str();
    EXPECT_FALSE(has(h.trace, "sweeping from (133,100)"));
}

TEST(Search, ItDoesNotLookForAnAttackerThatIsDead) {
    Hurt h;
    // Hurt with the shooter Seen: it attacks, as ever.
    const std::vector<Order> hit = thought(h.commander, fogged(30, 70, Sight::Seen, 130, 100, 30));
    ASSERT_NE(order_of(hit, kMe), nullptr);
    // Next think the shooter is gone from the living: nothing to find.
    const std::vector<Order> later = thought(h.commander, fogged(60, 70));
    EXPECT_EQ(order_of(later, kMe), nullptr);
    EXPECT_FALSE(has(h.trace, "search_nearby")) << h.trace.str();
}

TEST(Search, ItLooksWhenTheAttackerIsAliveButNoLongerSighted) {
    Hurt h;
    thought(h.commander, fogged(30, 70, Sight::Seen, 130, 100, 30)); // it attacks
    const std::vector<Order> later
        = thought(h.commander, fogged(60, 70, Sight::Unseen, 130, 100, 30));
    EXPECT_EQ(move_of(later), (std::optional<std::pair<int, int>>{{130, 100}}))
        << "it moves to where the shooter was when it hurt it";
    EXPECT_TRUE(
        has(h.trace, "[60] unit 7 search_nearby: nothing sighted, sweeping from (130,100)"));
}

TEST(Search, AWoundOlderThanTheWindowStartsNothing) {
    Hurt h;
    thought(h.commander, fogged(30, 70, Sight::Seen, 130, 100, 30));
    const Tick late = 30 + ScriptedCommander::kSearchWoundTicks + 30;
    const std::vector<Order> later
        = thought(h.commander, fogged(late - late % 30, 70, Sight::Unseen, 130, 100, 30));
    EXPECT_EQ(order_of(later, kMe), nullptr);
}

TEST(Search, WithTheModelOffTheOrdersAreExactlyWhatTheyWere) {
    const auto run = [](bool hurt) {
        ScriptedCommander commander{30};
        std::ostringstream trace;
        commander.set_trace(&trace);
        std::vector<std::vector<Order>> all;
        for (Tick t = 0; t <= 300; t += 30) {
            Observation o = fogged(t, hurt && t >= 30 ? 70 : 100, Sight::Unseen);
            o.fog = false; // the model off: no sightings at all
            o.sightings.clear();
            o.remembered.clear();
            all.push_back(thought(commander, o));
        }
        EXPECT_EQ(trace.str().find("search_nearby"), std::string::npos);
        return all;
    };
    const auto healthy = run(false);
    const auto wounded = run(true);
    ASSERT_EQ(healthy.size(), wounded.size());
    for (std::size_t i = 0; i < healthy.size(); ++i) {
        ASSERT_EQ(healthy.at(i).size(), wounded.at(i).size()) << "think " << i;
        for (std::size_t j = 0; j < healthy.at(i).size(); ++j) {
            EXPECT_EQ(healthy.at(i).at(j).payload.index(), wounded.at(i).at(j).payload.index());
            EXPECT_EQ(healthy.at(i).at(j).unit.value, wounded.at(i).at(j).unit.value);
        }
    }
}

// ------------------------------------------------------------------------ the real sim: motion

TEST(Search, ARealTankCirclesInTheSimAndTheSweepHasAMeasuredLength) {
    Scenario scenario;
    scenario.seed = 42;
    scenario.sight = true;
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Player, 200, 200});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Enemy, 100, 100});
    Sim sim = Sim::create(scenario);
    ScriptedCommander commander{30};
    std::ostringstream trace;
    commander.set_trace(&trace);
    int farthest = 0;
    int moved_ticks = 0;
    std::optional<Tick> ended;
    for (Tick t = 0; t < 8000; ++t) {
        Observation o = observe(sim, Side::Enemy);
        if (t >= 30) {
            for (UnitView& u : o.own) {
                if (u.kind == UnitKind::Tank && t == 30) {
                    u.hp = static_cast<std::uint16_t>(u.hp - 10); // hurt, by nothing it can see
                }
            }
        }
        std::vector<Order> orders;
        commander.think(o, orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
        for (const Unit& u : sim.units()) {
            if (u.kind == UnitKind::Tank && u.side == Side::Enemy) {
                farthest = std::max(
                    {farthest, std::abs(u.x.floor_int() - 100), std::abs(u.y.floor_int() - 100)});
                moved_ticks += (u.vx.raw != 0 || u.vy.raw != 0) ? 1 : 0;
            }
        }
        if (!ended && trace.str().find("swept every ring") != std::string::npos) {
            ended = t;
        }
    }
    EXPECT_GE(farthest, ScriptedCommander::kSearchRingTiles * 3 - 4)
        << "it drove out to the third ring, not just a step";
    EXPECT_GT(moved_ticks, 2000) << "it is driving for most of the sweep: no teleport, no standing";
    const Tick sweep_end = ended.value_or(0);
    ASSERT_NE(sweep_end, 0U) << trace.str();
    // Measured: a tank finishes all three rings in about 3150 ticks (105 s) on this seed; the
    // search's own limit leaves it room.
    EXPECT_GT(sweep_end, 2500U);
    EXPECT_LT(sweep_end, ScriptedCommander::kSearchTicks);
}

} // namespace

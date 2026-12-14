// G87: GO AND LOOK. With the knowledge model on (G86) a side knows only what its radars reach, so a
// commander that reads `Observation::enemy` as the whole truth is cheating. These tests pin the
// behaviour a blind commander needs: with nothing SIGHTED it sends its cheapest fast unit to the
// nearest unscouted ground; a SIGHTED enemy is attacked as ever; a STALE one is moved toward and
// never fired on. Fog off, none of it runs and the orders are what they were.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

UnitView view(std::uint32_t id, UnitKind kind, Side side, int x, int y, bool idle = true) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = side;
    v.x = x;
    v.y = y;
    v.raw_x = x << 16;
    v.raw_y = y << 16;
    v.hp = 100;
    v.idle = idle;
    return v;
}

/// A fog observation at `tick` whose enemies are all of one sight, as hand-built flags.
Observation fogged(Tick tick, std::vector<UnitView> own, std::vector<UnitView> enemy,
                   std::vector<Sighting> sightings, std::vector<UnitView> remembered = {}) {
    Observation o;
    o.tick = tick;
    o.own = std::move(own);
    o.enemy = std::move(enemy);
    o.fog = true;
    o.sightings = std::move(sightings);
    o.remembered = remembered.empty() ? o.enemy : std::move(remembered);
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

bool any_attack(const std::vector<Order>& orders) {
    return std::any_of(orders.begin(), orders.end(), [](const Order& o) {
        return std::holds_alternative<orders::Attack>(o.payload);
    });
}

/// Our base in the south-east corner: a tank, a scout (50 scrap), a mortar bike (45: the cheapest
/// fast one), and the factory that sees nothing.
std::vector<UnitView> our_side() {
    return {view(1, UnitKind::Tank, Side::Enemy, 200, 200),
            view(2, UnitKind::MortarBike, Side::Enemy, 210, 200),
            view(3, UnitKind::Scout, Side::Enemy, 205, 205),
            view(4, UnitKind::Factory, Side::Enemy, 205, 195)};
}

constexpr Sighting kUnseen{Sight::Unseen, 0};
constexpr Sighting kSeen{Sight::Seen, 60};

// -------------------------------------------------------------------- nothing sighted: go and look

TEST(Scout, WithNothingSightedTheCheapestFastUnitIsSentToUnscoutedGround) {
    ScriptedCommander commander;
    // The player's tank is on the map, true to the tick, and not known: Unseen.
    const Observation o
        = fogged(60, our_side(), {view(9, UnitKind::Tank, Side::Player, 40, 40)}, {kUnseen});
    const std::vector<Order> orders = thought(commander, o);

    EXPECT_FALSE(any_attack(orders)) << "nothing is known, so nothing is fired on";
    const Order* sent = order_of(orders, 2); // the mortar bike: fast, and 45 < the scout's 50
    ASSERT_NE(sent, nullptr);
    const auto* go = std::get_if<orders::MoveTo>(&sent->payload);
    ASSERT_NE(go, nullptr) << "a scout drives; it does not guard or attack";
    // Ground nobody's radar reaches now: not within the radar of any unit we own.
    const int gx = go->x.floor_int();
    const int gy = go->y.floor_int();
    for (const UnitView& own : our_side()) {
        const int r = sight_radius_tiles(own.kind);
        const int dx = own.x - gx;
        const int dy = own.y - gy;
        EXPECT_GT(dx * dx + dy * dy, r * r)
            << "the goal is already in sight of unit " << own.id.value;
    }
    EXPECT_EQ(order_of(orders, 1), nullptr) << "the tank has no target and no errand";
    EXPECT_EQ(order_of(orders, 3), nullptr) << "only ONE unit scouts: the cheapest";
}

TEST(Scout, TheCheapestFastUnitIsPickedByPriceNotByLuck) {
    // Without the bike, the scout (50) beats the apc (50) by the lower id; both are fast, the tank
    // and the recycler are not.
    ScriptedCommander commander;
    std::vector<UnitView> own = {view(1, UnitKind::Tank, Side::Enemy, 200, 200),
                                 view(7, UnitKind::Apc, Side::Enemy, 205, 205),
                                 view(5, UnitKind::Scout, Side::Enemy, 206, 205)};
    std::sort(own.begin(), own.end(),
              [](const UnitView& a, const UnitView& b) { return a.id.value < b.id.value; });
    const Observation o
        = fogged(60, own, {view(9, UnitKind::Tank, Side::Player, 40, 40)}, {kUnseen});
    const std::vector<Order> orders = thought(commander, o);
    EXPECT_NE(order_of(orders, 5), nullptr);
    EXPECT_EQ(order_of(orders, 7), nullptr);
}

TEST(Scout, AScriptedCommanderScoutsToo) {
    // A script whose one wave goes to "enemy": with nothing known the wave's tank waits, and the
    // bike that is in no wave and no hold is the one that goes.
    Script script;
    script.points = {ScriptPoint{"gate", 190, 190}};
    ScriptWave wave;
    wave.name = "w";
    wave.at = 0;
    wave.to = std::string(kScriptEnemy);
    wave.units = {UnitKind::Tank};
    script.waves = {wave};
    ScriptedCommander commander;
    const Observation opening = fogged(0,
                                       {view(1, UnitKind::MortarBike, Side::Enemy, 210, 200),
                                        view(2, UnitKind::Tank, Side::Enemy, 200, 200)},
                                       {view(9, UnitKind::Tank, Side::Player, 40, 40)}, {kUnseen});
    commander.set_script(script, opening);
    const std::vector<Order> orders = thought(commander, opening);
    EXPECT_FALSE(any_attack(orders));
    const Order* sent = order_of(orders, 1);
    ASSERT_NE(sent, nullptr);
    EXPECT_TRUE(std::holds_alternative<orders::MoveTo>(sent->payload));
    // G88 CHANGED THIS: the wave's tank used to stand where it was until something was sighted.
    // Sent to "enemy" and knowing nothing, it now goes and looks (the map's centre, no base known).
    const Order* tank = order_of(orders, 2);
    ASSERT_NE(tank, nullptr);
    const auto* look = std::get_if<orders::MoveTo>(&tank->payload);
    ASSERT_NE(look, nullptr) << "the wave's tank searches; it does not attack what it cannot see";
    EXPECT_EQ(look->x.floor_int(), 128);
    EXPECT_EQ(look->y.floor_int(), 128);
}

// -------------------------------------------------------------------- stale: toward, never fired
// on

TEST(Scout, AStaleSightingIsMovedTowardAndNeverFiredOn) {
    ScriptedCommander commander;
    // Where the player's tank IS (40,40) is not what we know: we remember it at (120,60).
    const std::vector<UnitView> truth = {view(9, UnitKind::Tank, Side::Player, 40, 40)};
    const std::vector<UnitView> memory = {view(9, UnitKind::Tank, Side::Player, 120, 60)};
    const Observation o = fogged(90, our_side(), truth, {Sighting{Sight::Stale, 70}}, memory);
    const std::vector<Order> orders = thought(commander, o);

    EXPECT_FALSE(any_attack(orders)) << "a memory is not a target";
    const Order* tank = order_of(orders, 1);
    ASSERT_NE(tank, nullptr);
    const auto* go = std::get_if<orders::MoveTo>(&tank->payload);
    ASSERT_NE(go, nullptr);
    EXPECT_EQ(go->x.floor_int(), 120) << "toward where it WAS, never where it is";
    EXPECT_EQ(go->y.floor_int(), 60);
}

TEST(Scout, AStaleSightingIsNotFiredOnByAWaveToTheEnemyEither) {
    Script script;
    script.points = {ScriptPoint{"gate", 190, 190}};
    ScriptWave wave;
    wave.name = "w";
    wave.at = 0;
    wave.to = std::string(kScriptEnemy);
    wave.units = {UnitKind::Tank};
    script.waves = {wave};
    ScriptedCommander commander;
    const std::vector<UnitView> truth = {view(9, UnitKind::Tank, Side::Player, 40, 40)};
    const std::vector<UnitView> memory = {view(9, UnitKind::Tank, Side::Player, 120, 60)};
    const Observation o = fogged(90, {view(2, UnitKind::Tank, Side::Enemy, 200, 200)}, truth,
                                 {Sighting{Sight::Stale, 70}}, memory);
    commander.set_script(script, o);
    const std::vector<Order> orders = thought(commander, o);
    EXPECT_FALSE(any_attack(orders));
    const Order* tank = order_of(orders, 2);
    ASSERT_NE(tank, nullptr);
    const auto* go = std::get_if<orders::MoveTo>(&tank->payload);
    ASSERT_NE(go, nullptr);
    EXPECT_EQ(go->x.floor_int(), 120);
    EXPECT_EQ(go->y.floor_int(), 60);
}

// -------------------------------------------------------------------- sighted: attacked as today

TEST(Scout, ASightedEnemyIsAttackedAndNobodyScouts) {
    ScriptedCommander commander;
    const Observation o = fogged(90, our_side(),
                                 {view(9, UnitKind::Tank, Side::Player, 150, 200),
                                  view(8, UnitKind::Tank, Side::Player, 20, 20)},
                                 {kSeen, kUnseen});
    const std::vector<Order> orders = thought(commander, o);
    for (const std::uint32_t id : {1U, 2U, 3U}) { // the combatants, the bike and scout included
        const Order* order = order_of(orders, id);
        ASSERT_NE(order, nullptr) << id;
        const auto* attack = std::get_if<orders::Attack>(&order->payload);
        ASSERT_NE(attack, nullptr) << id;
        EXPECT_EQ(attack->target.value, 9U) << "the one that is SEEN, not the unseen one";
    }
}

TEST(Scout, ASightedEnemyBeatsANearerMemory) {
    ScriptedCommander commander;
    const std::vector<UnitView> truth = {view(8, UnitKind::Tank, Side::Player, 20, 20),
                                         view(9, UnitKind::Tank, Side::Player, 150, 200)};
    const std::vector<UnitView> memory = {view(8, UnitKind::Tank, Side::Player, 199, 200),
                                          view(9, UnitKind::Tank, Side::Player, 150, 200)};
    const Observation o = fogged(90, {view(1, UnitKind::Tank, Side::Enemy, 200, 200)}, truth,
                                 {Sighting{Sight::Stale, 90}, kSeen}, memory);
    const std::vector<Order> orders = thought(commander, o);
    ASSERT_EQ(orders.size(), 1U);
    const auto* attack = std::get_if<orders::Attack>(&orders[0].payload);
    ASSERT_NE(attack, nullptr);
    EXPECT_EQ(attack->target.value, 9U);
}

// -------------------------------------------------------------------- fog off: what it was

TEST(Scout, WithFogOffTheOrdersAreExactlyToday) {
    // (A test that passes on the tree before the change: it pins what must NOT move.)
    ScriptedCommander commander;
    Observation o;
    o.tick = 60;
    o.own = our_side();
    o.enemy = {view(9, UnitKind::Tank, Side::Player, 40, 40),
               view(8, UnitKind::Tank, Side::Player, 150, 150)};
    const std::vector<Order> orders = thought(commander, o);
    // Every combatant (tank, bike, scout) attacks the nearest, true, enemy: 8; the factory is no
    // combatant and gets nothing. No MoveTo, no scouting.
    ASSERT_EQ(orders.size(), 3U);
    for (const Order& order : orders) {
        const auto* attack = std::get_if<orders::Attack>(&order.payload);
        ASSERT_NE(attack, nullptr);
        EXPECT_EQ(attack->target.value, 8U);
    }
}

// -------------------------------------------------------------------- the scout's walk

TEST(Scout, AnArrivedScoutMovesOnToAnotherAreaAndNeverRepeats) {
    ScriptedCommander commander;
    std::vector<UnitView> own = {view(2, UnitKind::MortarBike, Side::Enemy, 210, 200)};
    const std::vector<UnitView> player = {view(9, UnitKind::Tank, Side::Player, 40, 40)};
    std::vector<std::pair<int, int>> goals;
    Tick tick = 30;
    for (int hop = 0; hop < 12; ++hop, tick += 30) {
        const Observation o = fogged(tick, own, player, {kUnseen});
        const std::vector<Order> orders = thought(commander, o);
        if (orders.empty()) {
            // Order standing, unit moving. Arrive it: the bike stands on its goal, idle.
            ASSERT_FALSE(goals.empty());
            own[0].x = goals.back().first;
            own[0].y = goals.back().second;
            own[0].idle = true;
            tick += 30; // (the next think is a fresh one)
            continue;
        }
        const auto* go = std::get_if<orders::MoveTo>(&orders[0].payload);
        ASSERT_NE(go, nullptr);
        const std::pair<int, int> goal{go->x.floor_int(), go->y.floor_int()};
        EXPECT_EQ(std::count(goals.begin(), goals.end(), goal), 0) << "a goal was sent twice";
        goals.push_back(goal);
        own[0].idle = false; // under way
    }
    EXPECT_GE(goals.size(), 4U);
}

TEST(Scout, AStaleSightingNobodyHasLookedAtPullsTheScoutTowardIt) {
    // Two uncovered areas about equally far; the one with a memory in it wins.
    ScriptedCommander plain;
    ScriptedCommander pulled;
    const std::vector<UnitView> own = {view(2, UnitKind::MortarBike, Side::Enemy, 128, 128)};
    const std::vector<UnitView> truth = {view(9, UnitKind::Tank, Side::Player, 30, 30)};
    const Observation none = fogged(60, own, truth, {kUnseen});
    const auto* base_goal = std::get_if<orders::MoveTo>(&thought(plain, none).at(0).payload);
    ASSERT_NE(base_goal, nullptr);
    // Put a memory in an area that is NOT the plain goal's, a little farther than it.
    // Interior area (208,144) is 96 tiles off by Manhattan: farther than any plain area beside the
    // scout (<= 64), but the stale bonus (96) takes it to 0.
    const int far_x = 208;
    const std::vector<UnitView> memory = {view(9, UnitKind::Tank, Side::Player, far_x, 140)};
    const Observation memo = fogged(60, own, truth, {Sighting{Sight::Stale, 30}}, memory);
    const std::vector<Order> orders = thought(pulled, memo);
    // The memory is a stale one: the commander has no Seen target and no wave, so the bike scouts.
    ASSERT_FALSE(orders.empty());
    const auto* goal = std::get_if<orders::MoveTo>(&orders[0].payload);
    ASSERT_NE(goal, nullptr);
    EXPECT_EQ(goal->x.floor_int(), 208) << "went to the memory's area, not the nearer plain one";
    EXPECT_EQ(goal->y.floor_int(), 144);
}

TEST(Scout, TheScoutIsReleasedTheMomentSomethingIsSighted) {
    ScriptedCommander commander;
    const std::vector<UnitView> own = {view(1, UnitKind::Tank, Side::Enemy, 200, 200),
                                       view(2, UnitKind::MortarBike, Side::Enemy, 210, 200)};
    const std::vector<UnitView> player = {view(9, UnitKind::Tank, Side::Player, 40, 40)};
    (void)thought(commander, fogged(60, own, player, {kUnseen})); // the bike sets out
    const std::vector<Order> after = thought(commander, fogged(90, own, player, {kSeen}));
    const Order* bike = order_of(after, 2);
    ASSERT_NE(bike, nullptr);
    EXPECT_TRUE(std::holds_alternative<orders::Attack>(bike->payload))
        << "found it: the scout fights with the rest";
}

// -------------------------------------------------------------------- the whole loop, in a sim

TEST(Scout, TheAttackArrivesBecauseAScoutSawSomething) {
    // The enemy's tank and bike in the south-east; the player's one tank stands, unordered, a long
    // way off. With the knowledge model on, the enemy must go and look: no Attack before contact
    // (the model's own flags say when), then the army reacts.
    Scenario scenario{42,
                      {{UnitKind::Tank, Side::Player, 120, 190},
                       {UnitKind::Tank, Side::Enemy, 200, 200},
                       {UnitKind::MortarBike, Side::Enemy, 205, 200}}};
    scenario.sight = true;
    Sim sim = Sim::create(scenario);
    ScriptedCommander enemy;
    std::optional<Tick> contact;
    std::optional<Tick> first_attack;
    for (Tick t = 0; t < 6000; ++t) {
        const Observation o = observe(sim, Side::Enemy);
        if (!contact && o.sightings.at(0).sight == Sight::Seen) {
            contact = t;
        }
        std::vector<Order> orders;
        enemy.think(o, orders);
        for (const Order& order : orders) {
            if (!first_attack && std::holds_alternative<orders::Attack>(order.payload)) {
                first_attack = t;
            }
            sim.enqueue(order);
        }
        sim.step();
    }
    ASSERT_TRUE(contact.has_value()) << "the scout never found the player's tank";
    ASSERT_TRUE(first_attack.has_value()) << "the army never reacted to what was found";
    EXPECT_GE(*first_attack, *contact) << "an attack was ordered before anything was sighted";
}

} // namespace

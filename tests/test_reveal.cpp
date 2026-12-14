// G88: BEING SHOT AT IS SEEING. With the knowledge model on, a unit that hurts a unit of the other
// side is, for that tick, known to that side -- through the SAME memory a radar sighting uses --
// so a victim shot from beyond its own radar is told where the shot came from. And a wave sent to
// "enemy" that knows nothing goes and looks instead of standing still.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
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

/// A player tank 10 tiles from an enemy FACTORY. A factory is blind (radius 0), so the enemy side
/// has no radar on the tank at all: whatever it learns, it learns by being hit.
Sim blind_victim(bool sight) {
    Scenario scenario;
    scenario.seed = 42;
    scenario.sight = sight;
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 100, 100});
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 110, 100});
    return Sim::create(scenario);
}

UnitId id_of(const Sim& sim, UnitKind kind, Side side) {
    for (const Unit& u : sim.units()) {
        if (u.kind == kind && u.side == side) {
            return u.id;
        }
    }
    return UnitId{};
}

TEST(Reveal, AUnitThatIsHurtLearnsWhereTheShotCameFrom) {
    Sim sim = blind_victim(true);
    const UnitId tank = id_of(sim, UnitKind::Tank, Side::Player);
    EXPECT_EQ(sim.sighting(Side::Enemy, tank).sight, Sight::Unseen) << "blind at the start";
    bool hit = false;
    for (int i = 0; i < 600 && !hit; ++i) {
        sim.step();
        hit = !sim.impacts().empty();
    }
    ASSERT_TRUE(hit) << "the tank never hit the factory";
    EXPECT_EQ(sim.sighting(Side::Enemy, tank).sight, Sight::Seen)
        << "the factory has no radar: only the hit can tell the enemy side who fired";
    const Memory* memory = sim.knowledge(Side::Enemy).find(tank);
    ASSERT_NE(memory, nullptr);
    EXPECT_EQ(memory->then.x.floor_int(), 110) << "where the shooter stood";
}

TEST(Reveal, TheRevealIsKeptInTheSameMemoryARadarSightingUses) {
    Sim sim = blind_victim(true);
    const UnitId tank = id_of(sim, UnitKind::Tank, Side::Player);
    for (int i = 0; i < 600 && sim.impacts().empty(); ++i) {
        sim.step();
    }
    ASSERT_FALSE(sim.impacts().empty());
    // Kill the factory's gun-fire out of the picture: the victim keeps the memory, it is merely
    // not refreshed. Nothing hits it again once it is dead, so run until it is.
    for (int i = 0; i < 3000 && sim.knowledge(Side::Enemy).known().size() == 1
                    && sim.sighting(Side::Enemy, tank).sight == Sight::Seen;
         ++i) {
        sim.step();
    }
    EXPECT_NE(sim.sighting(Side::Enemy, tank).sight, Sight::Unseen) << "kept: it is remembered";
}

TEST(Reveal, WithTheModelOffNothingIsKept) {
    Sim sim = blind_victim(false);
    for (int i = 0; i < 300; ++i) {
        sim.step();
    }
    EXPECT_TRUE(sim.knowledge(Side::Enemy).known().empty());
    EXPECT_TRUE(sim.knowledge(Side::Player).known().empty());
}

// ---------------------------------------------------------------- "enemy" searches when it knows

UnitView view(std::uint32_t id, UnitKind kind, Side side, int x, int y) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = side;
    v.x = x;
    v.y = y;
    v.raw_x = x << 16;
    v.raw_y = y << 16;
    v.hp = 100;
    v.idle = true;
    return v;
}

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

Script one_wave_to_enemy() {
    Script script;
    script.points = {ScriptPoint{"gate", 190, 190}};
    ScriptWave wave;
    wave.name = "w";
    wave.at = 0;
    wave.to = std::string(kScriptEnemy);
    wave.units = {UnitKind::Tank};
    script.waves = {wave};
    return script;
}

const orders::MoveTo* move_of(const std::vector<Order>& orders, std::uint32_t unit) {
    for (const Order& order : orders) {
        if (order.unit.value == unit) {
            return std::get_if<orders::MoveTo>(&order.payload);
        }
    }
    return nullptr;
}

constexpr Sighting kUnseen{Sight::Unseen, 0};

TEST(Reveal, AWaveToEnemyThatKnowsNothingSearchesTheMapCentreNotTheTrueBase) {
    ScriptedCommander commander;
    // The true enemy base is at (20, 20); nothing of it is known.
    const Observation o = fogged(0, {view(2, UnitKind::Tank, Side::Enemy, 200, 200)},
                                 {view(9, UnitKind::Factory, Side::Player, 20, 20)}, {kUnseen});
    commander.set_script(one_wave_to_enemy(), o);
    std::vector<Order> orders;
    commander.think(o, orders);
    const orders::MoveTo* go = move_of(orders, 2);
    ASSERT_NE(go, nullptr) << "it must go and look, not stand";
    EXPECT_EQ(go->x.floor_int(), 128);
    EXPECT_EQ(go->y.floor_int(), 128);
}

TEST(Reveal, AWaveToEnemyHeadsForTheLastKnownBaseOnceItHasSeenOne) {
    ScriptedCommander commander;
    const Observation first
        = fogged(0, {view(2, UnitKind::Tank, Side::Enemy, 200, 200)},
                 {view(9, UnitKind::Factory, Side::Player, 20, 30)}, {Sighting{Sight::Seen, 0}});
    commander.set_script(one_wave_to_enemy(), first);
    std::vector<Order> orders;
    commander.think(first, orders);
    // The memory has since been forgotten by the sim; the commander has not forgotten the base.
    const Observation later = fogged(3000, {view(2, UnitKind::Tank, Side::Enemy, 200, 200)},
                                     {view(9, UnitKind::Factory, Side::Player, 20, 30)}, {kUnseen});
    orders.clear();
    commander.think(later, orders);
    const orders::MoveTo* go = move_of(orders, 2);
    ASSERT_NE(go, nullptr);
    EXPECT_EQ(go->x.floor_int(), 20);
    EXPECT_EQ(go->y.floor_int(), 30);
}

TEST(Reveal, AWaveToEnemyThatKnowsMarchesAsToday) {
    ScriptedCommander commander;
    const Observation o
        = fogged(0, {view(2, UnitKind::Tank, Side::Enemy, 200, 200)},
                 {view(9, UnitKind::Tank, Side::Player, 150, 200)}, {Sighting{Sight::Seen, 0}});
    commander.set_script(one_wave_to_enemy(), o);
    std::vector<Order> orders;
    commander.think(o, orders);
    ASSERT_EQ(orders.size(), 1U);
    const auto* attack = std::get_if<orders::Attack>(&orders.front().payload);
    ASSERT_NE(attack, nullptr);
    EXPECT_EQ(attack->target.value, 9U);
}

TEST(Reveal, AGuardAnswersAnEnemyThatIsKnownAtItsPostAndGoesHomeAfter) {
    ScriptedCommander commander;
    Script script;
    script.points = {ScriptPoint{"gate", 190, 190}};
    ScriptWave wave; // a script with a wave, so the commander is scripted; the guard is in none
    wave.name = "w";
    wave.at = 100000;
    wave.to = "gate";
    wave.units = {UnitKind::Tank}; // the LAST unit listed (3) is the wave's; 1 and 2 are guards
    script.waves = {wave};
    const std::vector<UnitView> mine = {view(1, UnitKind::MortarBike, Side::Enemy, 200, 200),
                                        view(2, UnitKind::Tank, Side::Enemy, 205, 200),
                                        view(3, UnitKind::Tank, Side::Enemy, 230, 230)};
    const Observation quiet
        = fogged(0, mine, {view(9, UnitKind::Tank, Side::Player, 20, 20)}, {kUnseen});
    commander.set_script(script, quiet);
    std::vector<Order> orders;
    commander.think(quiet, orders);
    // The player's tank shoots from 20 tiles out and is revealed: Seen at the post.
    const Observation shot = fogged(30, mine, {view(9, UnitKind::Tank, Side::Player, 180, 200)},
                                    {Sighting{Sight::Seen, 30}});
    orders.clear();
    commander.think(shot, orders);
    bool attacks = false;
    for (const Order& order : orders) {
        if (const auto* a = std::get_if<orders::Attack>(&order.payload)) {
            attacks = attacks || a->target.value == 9U;
        }
    }
    EXPECT_TRUE(attacks) << "a guard shot at from 20 tiles comes at the shooter";
    const Observation gone
        = fogged(60, mine, {view(9, UnitKind::Tank, Side::Player, 20, 20)}, {kUnseen});
    orders.clear();
    commander.think(gone, orders);
    bool home = false;
    for (const Order& order : orders) {
        home
            = home
              || (order.unit.value == 2U && std::holds_alternative<orders::GuardAt>(order.payload));
    }
    EXPECT_TRUE(home) << "nothing known any more: back to the post";
}

TEST(Reveal, FogOffAGuardIsNotAskedToAnswerAnything) {
    ScriptedCommander commander;
    Script script;
    script.points = {ScriptPoint{"gate", 190, 190}};
    ScriptWave wave;
    wave.name = "w";
    wave.at = 100000;
    wave.to = "gate";
    wave.units = {UnitKind::Tank}; // the LAST unit listed (3) is the wave's; 1 and 2 are guards
    script.waves = {wave};
    Observation o;
    o.own = {view(1, UnitKind::MortarBike, Side::Enemy, 200, 200),
             view(2, UnitKind::Tank, Side::Enemy, 205, 200)};
    o.enemy = {view(9, UnitKind::Tank, Side::Player, 180, 200)};
    commander.set_script(script, o);
    std::vector<Order> orders;
    commander.think(o, orders);
    for (const Order& order : orders) {
        EXPECT_FALSE(std::holds_alternative<orders::Attack>(order.payload));
    }
}

// ---------------------------------------------------------------- the whole loop, in a sim

TEST(Reveal, AGuardShotAtUnderFogComesAtTheShooterInsteadOfDyingWhereItStands) {
    // The enemy's tank guards (200,200); the player's mortar bike stands off at 13 tiles (the
    // tank's gun reaches 12) and shoots. The enemy script's one wave is a far-off tank (3) that is
    // not the guard. Before G88 the guard held its post for ever; now it is told who is hitting it.
    Scenario scenario{42,
                      {{UnitKind::MortarBike, Side::Player, 213, 200},
                       {UnitKind::Tank, Side::Enemy, 200, 200},
                       {UnitKind::Tank, Side::Enemy, 240, 240}}};
    scenario.sight = true;
    Sim sim = Sim::create(scenario);
    Script script;
    script.points = {ScriptPoint{"gate", 190, 190}};
    ScriptWave wave;
    wave.name = "w";
    wave.at = 100000;
    wave.to = "gate";
    wave.units = {UnitKind::Tank};
    script.waves = {wave};
    ScriptedCommander enemy;
    enemy.set_script(script, observe(sim, Side::Enemy));
    const UnitId guard = id_of(sim, UnitKind::Tank, Side::Enemy);
    int closest = 1000;
    for (Tick t = 0; t < 1500; ++t) {
        std::vector<Order> orders;
        enemy.think(observe(sim, Side::Enemy), orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
        for (const Unit& u : sim.units()) {
            if (u.id == guard && u.alive) {
                closest = std::min(closest, 213 - u.x.floor_int());
            }
        }
    }
    // An attack closes only until the gun reaches (12 tiles), so "comes at him" is: it left its
    // post (13 off) and shot back, where before it stood and never fired at all.
    EXPECT_LT(closest, 13) << "the guard stayed at its post and never answered";
    const UnitId bike = id_of(sim, UnitKind::MortarBike, Side::Player);
    const Unit* shooter = nullptr;
    for (const Unit& u : sim.units()) {
        if (u.id == bike) {
            shooter = &u;
        }
    }
    ASSERT_NE(shooter, nullptr);
    EXPECT_TRUE(!shooter->alive || shooter->hp < profile(UnitKind::MortarBike).hp)
        << "the guard never hit back";
}

} // namespace

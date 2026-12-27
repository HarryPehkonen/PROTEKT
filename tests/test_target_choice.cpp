// G163: WHO A UNIT SHOOTS FIRST -- `target = "nearest" | "armed first" | "unarmed first"`.
//
// The choice ORDERS the enemies a gun can see and reach; it never changes which those are. The rig
// is level ground with one shooter and enemies at known distances. "Armed" is the enemy's KIND (it
// carries a weapon), so every assertion is on whom the step's shot record says was shot at.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/target_choice.hpp"

namespace protekt::sim {
namespace {

using app::load_scenario_data;
using app::ScenarioParse;

constexpr std::uint64_t kSeed = 42;
constexpr int kX = 100;
constexpr int kY = 100;

[[nodiscard]] Spawn shooter(TargetChoice choice, int x = kX, int y = kY) {
    Spawn spawn{UnitKind::Tank, Side::Player, x, y};
    spawn.target_choice = choice;
    return spawn;
}

[[nodiscard]] Sim build(std::vector<Spawn> spawns, bool sight = false) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.sight = sight;
    scenario.spawns = std::move(spawns);
    return Sim::create(scenario);
}

/// Whom `who` shoots at first (none within two seconds: an invalid id).
[[nodiscard]] UnitId first_shot(Sim& sim, UnitId who) {
    for (int tick = 0; tick < 60; ++tick) {
        sim.step();
        for (const Sim::Shot& shot : sim.shots()) {
            if (shot.shooter == who) {
                return shot.target;
            }
        }
    }
    return UnitId{};
}

/// The first shot of a tank of `choice` (unit 1) with `enemies` (units 2, 3, ...) round it.
[[nodiscard]] UnitId first_shot_at(TargetChoice choice, const std::vector<Spawn>& enemies) {
    std::vector<Spawn> spawns{shooter(choice)};
    spawns.insert(spawns.end(), enemies.begin(), enemies.end());
    Sim sim = build(std::move(spawns));
    return first_shot(sim, UnitId{1});
}

class TargetChoiceRule : public ::testing::Test {
protected:
    void SetUp() override { ground_.emplace(ground_data_); }
    world::MapGround ground_data_ = testing::level_ground();
    std::optional<world::ScopedGround> ground_{};
};

const Spawn kNearScavenger{UnitKind::Scavenger, Side::Enemy, kX + 4, kY};
const Spawn kFarTank{UnitKind::Tank, Side::Enemy, kX, kY + 9};
const Spawn kNearTank{UnitKind::Tank, Side::Enemy, kX + 4, kY};
const Spawn kFarScavenger{UnitKind::Scavenger, Side::Enemy, kX, kY + 9};

TEST_F(TargetChoiceRule, ArmedFirstShootsTheFurtherTankBeforeTheNearerScavenger) {
    EXPECT_EQ(first_shot_at(TargetChoice::ArmedFirst, {kNearScavenger, kFarTank}), UnitId{3});
    EXPECT_EQ(first_shot_at(TargetChoice::ArmedFirst, {kFarTank, kNearScavenger}), UnitId{2})
        << "the order of the table decided it";
}

TEST_F(TargetChoiceRule, UnarmedFirstShootsTheScavengerNearerOrNot) {
    EXPECT_EQ(first_shot_at(TargetChoice::UnarmedFirst, {kNearScavenger, kFarTank}), UnitId{2});
    EXPECT_EQ(first_shot_at(TargetChoice::UnarmedFirst, {kNearTank, kFarScavenger}), UnitId{3});
    // Of two unarmed ones, the nearer.
    EXPECT_EQ(first_shot_at(
                  TargetChoice::UnarmedFirst,
                  {kFarScavenger, kNearTank, Spawn{UnitKind::Scavenger, Side::Enemy, kX - 6, kY}}),
              UnitId{4});
}

TEST_F(TargetChoiceRule, NearestShootsTheNearestWhateverItIs) {
    EXPECT_EQ(first_shot_at(TargetChoice::Nearest, {kNearScavenger, kFarTank}), UnitId{2});
    EXPECT_EQ(first_shot_at(TargetChoice::Nearest, {kNearTank, kFarScavenger}), UnitId{2});
}

TEST_F(TargetChoiceRule, WithNoneOfItsFirstRankInReachItShootsTheNearest) {
    // The tank is 20 tiles away, past the gun's 12: a choice is not a reach.
    const Spawn out_of_reach{UnitKind::Tank, Side::Enemy, kX, kY + 20};
    std::vector<Spawn> spawns{shooter(TargetChoice::ArmedFirst), out_of_reach, kNearScavenger};
    Sim sim = build(std::move(spawns));
    const Fixed x = sim.find(UnitId{1})->x;
    const Fixed y = sim.find(UnitId{1})->y;
    EXPECT_EQ(first_shot(sim, UnitId{1}), UnitId{3});
    EXPECT_EQ(sim.find(UnitId{1})->x, x) << "it moved for a choice";
    EXPECT_EQ(sim.find(UnitId{1})->y, y);
    EXPECT_EQ(first_shot_at(TargetChoice::UnarmedFirst, {kNearTank}), UnitId{2});
}

TEST_F(TargetChoiceRule, ANamedTargetOutranksTheChoice) {
    Sim sim = build({shooter(TargetChoice::ArmedFirst), kNearScavenger, kFarTank});
    sim.enqueue(Order{UnitId{1}, orders::Attack{UnitId{2}}});
    EXPECT_EQ(first_shot(sim, UnitId{1}), UnitId{2});
}

TEST_F(TargetChoiceRule, ATieIsTheLowestIdInsideTheRankAndTheSameInBothUnitOrders) {
    // Two scavengers and two tanks, each pair at one distance. Whatever the choice, the tie goes
    // to the lowest id of its rank; and swapping the table round swaps ids, not the rule.
    const Spawn west{UnitKind::Tank, Side::Enemy, kX - 6, kY};
    const Spawn east{UnitKind::Tank, Side::Enemy, kX + 6, kY};
    const Spawn north{UnitKind::Scavenger, Side::Enemy, kX, kY - 6};
    const Spawn south{UnitKind::Scavenger, Side::Enemy, kX, kY + 6};
    EXPECT_EQ(first_shot_at(TargetChoice::ArmedFirst, {north, south, west, east}), UnitId{4});
    EXPECT_EQ(first_shot_at(TargetChoice::ArmedFirst, {east, south, north, west}), UnitId{2});
    EXPECT_EQ(first_shot_at(TargetChoice::UnarmedFirst, {west, east, south, north}), UnitId{4});
    EXPECT_EQ(first_shot_at(TargetChoice::Nearest, {north, south, west, east}), UnitId{2});
    // Two units choosing among the same enemies, in either order of the table: each answers the
    // same place on the map.
    const Spawn a = shooter(TargetChoice::ArmedFirst, kX, kY);
    const Spawn b = shooter(TargetChoice::UnarmedFirst, kX, kY - 3);
    const auto place = [](Sim& sim, UnitId who) {
        const Unit* at = sim.find(first_shot(sim, who));
        return at == nullptr ? std::pair{-1, -1} : std::pair{at->x.floor_int(), at->y.floor_int()};
    };
    for (const bool swapped : {false, true}) {
        const std::vector<Spawn> spawns = swapped
                                              ? std::vector<Spawn>{b, a, kNearScavenger, kFarTank}
                                              : std::vector<Spawn>{a, b, kNearScavenger, kFarTank};
        Sim for_a = build(spawns);
        Sim for_b = build(spawns);
        EXPECT_EQ(place(for_a, UnitId{swapped ? 2U : 1U}), (std::pair{kX, kY + 9})) << swapped;
        EXPECT_EQ(place(for_b, UnitId{swapped ? 1U : 2U}), (std::pair{kX + 4, kY})) << swapped;
    }
}

TEST_F(TargetChoiceRule, ArmedIsTheKindsWeapon) {
    EXPECT_TRUE(is_armed(UnitKind::Turret)) << "on wheels it still carries its gun";
    EXPECT_TRUE(is_armed(UnitKind::GunTower));
    EXPECT_FALSE(is_armed(UnitKind::Scavenger));
    EXPECT_FALSE(is_armed(UnitKind::Factory));
    for (int i = 0; i < kUnitKindCount; ++i) {
        const auto kind = static_cast<UnitKind>(i);
        EXPECT_EQ(is_armed(kind), spec_of(kind).weapon != WeaponId::None) << spec_of(kind).name;
    }
}

TEST_F(TargetChoiceRule, NearestHashesAsItDidBeforeThereWasAChoice) {
    // Recorded on e23edc8, the commit before G163: this battle, 600 ticks. Its scavenger
    // never flees, as none did then (G165). G168: it was told to `stand` for that, but `stand` now
    // means no work, and a scavenger did collect then. The hash is the one recorded.
    Spawn scavenger = kNearScavenger;
    scavenger.flee_on = 0;
    Sim sim = build({shooter(TargetChoice::Nearest), Spawn{UnitKind::Turret, Side::Player, 96, 103},
                     scavenger, kFarTank, Spawn{UnitKind::MortarBike, Side::Enemy, 108, 104}});
    for (int tick = 0; tick < 600; ++tick) {
        sim.step();
    }
    EXPECT_EQ(sim.state_hash(), 0x93E751C4E192BDBAULL);
}

// --- THE FILE -----------------------------------------------------------------------------------

[[nodiscard]] std::string file(const std::string& human, const std::string& alien,
                               const std::string& sides = "") {
    return sides + "[[human.group]]\nkind = \"tank\"\ncount = 1\ndx = 8\ndy = 2\n" + human
           + "[[alien.group]]\nkind = \"tank\"\ncount = 1\ndx = 8\ndy = 2\n" + alien;
}

[[nodiscard]] TargetChoice first_of(const ScenarioParse& parse, Side side) {
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    const std::vector<Unit>& units = sim.units();
    const auto at = std::find_if(units.begin(), units.end(),
                                 [side](const Unit& unit) { return unit.side == side; });
    return at->target_choice;
}

TEST(TargetChoiceFile, AGroupsTargetOutranksItsSidesAndNoneIsNearest) {
    const ScenarioParse none = load_scenario_data(file("", ""));
    ASSERT_TRUE(none.ok) << none.error;
    EXPECT_EQ(first_of(none, Side::Player), TargetChoice::Nearest);
    EXPECT_EQ(first_of(none, Side::Enemy), TargetChoice::Nearest);
    const ScenarioParse set = load_scenario_data(file("target = \"armed first\"\n", "",
                                                      "[human]\ntarget = \"unarmed first\"\n"
                                                      "[alien]\ntarget = \"unarmed first\"\n"));
    ASSERT_TRUE(set.ok) << set.error;
    EXPECT_EQ(first_of(set, Side::Player), TargetChoice::ArmedFirst) << "the group's own";
    EXPECT_EQ(first_of(set, Side::Enemy), TargetChoice::UnarmedFirst) << "its side's";
    const Scenario scenario = skirmish(kSeed, set.data);
    EXPECT_EQ(scenario.target_choices.at(0), TargetChoice::UnarmedFirst) << "what it makes later";
    EXPECT_EQ(scenario.target_choices.at(1), TargetChoice::UnarmedFirst);
}

TEST(TargetChoiceFile, AWaveUnitTakesItsSides) {
    const ScenarioParse parse = load_scenario_data(
        file("", "", "[alien]\ntarget = \"armed first\"\n")
        + "[script]\n[[script.waves]]\nname = \"one\"\nto = \"human\"\nunits = [\"scout\"]\n"
          "at = 600\n");
    ASSERT_TRUE(parse.ok) << parse.error;
    ScenarioData data = parse.data;
    ASSERT_TRUE(choose_script(data, false).empty());
    const Scenario scenario = skirmish(kSeed, data);
    ASSERT_EQ(scenario.spawns.back().kind, UnitKind::Scout);
    EXPECT_EQ(scenario.spawns.back().target_choice, TargetChoice::ArmedFirst);
}

TEST(TargetChoiceFile, ABadValueIsRefusedNamingTheThree) {
    for (const std::string bad :
         {"\"armed\"", "\"armed_first\"", "\"Nearest\"", "\"\"", "nearest", "1"}) {
        for (const std::string& text : {file("", "target = " + bad + "\n"),
                                        file("", "", "[alien]\ntarget = " + bad + "\n")}) {
            const ScenarioParse parse = load_scenario_data(text);
            EXPECT_FALSE(parse.ok) << bad;
            for (const char* name : {"\"nearest\"", "\"armed first\"", "\"unarmed first\""}) {
                EXPECT_NE(parse.error.find(name), std::string::npos) << bad << ": " << parse.error;
            }
        }
    }
    EXPECT_FALSE(load_scenario_data(file("", "target = \"nearest\"\ntarget = \"nearest\"\n")).ok);
}

TEST(TargetChoiceFile, TheTemplateTeachesTheKeyAndStillParses) {
    const std::string text = app::scenario_template();
    // The template wraps its comments: read as one line, a name with a space in it is whole.
    std::string flat;
    std::istringstream words(text);
    for (std::string word; words >> word;) {
        flat += word == "#" ? "" : word + " ";
    }
    for (const TargetChoiceRow& row : kTargetChoices) {
        EXPECT_NE(flat.find("\"" + std::string(row.name) + "\" ("), std::string::npos) << row.name;
    }
    EXPECT_NE(text.find("\ntarget = \"nearest\"\n"), std::string::npos);
    EXPECT_TRUE(load_scenario_data(text).ok) << load_scenario_data(text).error;
}

// --- HIS ACCEPTANCE, on each side ---------------------------------------------------------------

TEST_F(TargetChoiceRule, HisAcceptanceAGroupOfHisOwnShootsTheTankBeforeTheNearerScavenger) {
    // His tank, read from the file, stood in the middle of the rig; the enemies hold no order.
    for (const auto& [word, prey] :
         {std::pair{"armed first", UnitId{3}}, std::pair{"nearest", UnitId{2}}}) {
        const ScenarioParse parse
            = load_scenario_data(file("target = \"" + std::string(word) + "\"\n", ""));
        ASSERT_TRUE(parse.ok) << parse.error;
        Spawn mine = skirmish(kSeed, parse.data).spawns.front();
        ASSERT_EQ(mine.side, Side::Player);
        mine.tile_x = kX;
        mine.tile_y = kY;
        Sim sim = build({mine, kNearScavenger, kFarTank}, true);
        EXPECT_EQ(first_shot(sim, UnitId{1}), prey) << word;
    }
}

TEST_F(TargetChoiceRule, HisAcceptanceInTheRealGameWhereTheInputLayerTellsHisIdleTanksWhomToShoot) {
    // `Interaction::tend` tells each idle tank of his to FocusFire, by name, on every beat -- and a
    // named target outranks the gun's own pick. Unit 1 is the tank he drives, far away.
    for (const auto& [choice, prey] : {std::pair{TargetChoice::ArmedFirst, UnitId{4}},
                                       std::pair{TargetChoice::Nearest, UnitId{3}}}) {
        Sim sim = build({shooter(TargetChoice::Nearest, kX - 60, kY), shooter(choice),
                         kNearScavenger, kFarTank});
        game::Interaction player(UnitId{1});
        UnitId shot_at{};
        for (int tick = 0; tick < 60 && !shot_at.valid(); ++tick) {
            player.tend(observe(sim, Side::Player));
            for (const Order& order : player.take_orders()) {
                sim.enqueue(order);
            }
            sim.step();
            for (const Sim::Shot& shot : sim.shots()) {
                shot_at = shot.shooter == UnitId{2} ? shot.target : shot_at;
            }
        }
        EXPECT_EQ(shot_at, prey) << static_cast<int>(choice);
    }
}

/// The first shot of the enemy tank (unit 1) when the scripted commander gives it its orders, as
/// it does every alien unit with no stance. `scavenger` and `tank` are units 2 and 3, his.
[[nodiscard]] UnitId commanded_shot(TargetChoice choice, Spawn scavenger, Spawn tank, bool fog) {
    Spawn alien = shooter(choice);
    alien.side = Side::Enemy;
    scavenger.side = Side::Player;
    tank.side = Side::Player;
    Sim sim = build({alien, scavenger, tank}, fog);
    ai::ScriptedCommander commander;
    for (int tick = 0; tick < 120; ++tick) {
        std::vector<Order> orders;
        commander.think(observe(sim, Side::Enemy), orders);
        for (const Order& order : orders) {
            sim.enqueue(order);
        }
        sim.step();
        for (const Sim::Shot& shot : sim.shots()) {
            if (shot.shooter == UnitId{1}) {
                return shot.target;
            }
        }
    }
    return UnitId{};
}

TEST_F(TargetChoiceRule, AnAlienGroupUnderTheCommanderShootsByItsChoiceToo) {
    // The commander NAMES a target for every such unit, and a named target outranks the gun's own
    // pick: were it always the nearest, `target` on an alien group would do nothing at all.
    for (const bool fog : {false, true}) {
        EXPECT_EQ(commanded_shot(TargetChoice::ArmedFirst, kNearScavenger, kFarTank, fog),
                  UnitId{3})
            << fog;
        EXPECT_EQ(commanded_shot(TargetChoice::Nearest, kNearScavenger, kFarTank, fog), UnitId{2})
            << fog;
    }
}

TEST_F(TargetChoiceRule, TheCommanderNeverSendsAUnitPastTheNearestForItsChoice) {
    // The tank is out of the gun's reach: the order still names the nearest, so nobody drives off.
    const Spawn far_tank{UnitKind::Tank, Side::Enemy, kX, kY + 20};
    EXPECT_EQ(commanded_shot(TargetChoice::ArmedFirst, kNearScavenger, far_tank, false), UnitId{2});
}

} // namespace
} // namespace protekt::sim

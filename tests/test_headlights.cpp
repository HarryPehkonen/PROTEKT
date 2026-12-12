// G52a: THE LIGHT LIST AND ITS FIRST CALLER, HEADLIGHTS. A look and only a look: the sim never sees
// a lamp, and a night hides nothing from anybody. These tests are the pure half (the pick, and
// what the scene lists); the shader's half is drawn in test_render.cpp.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

#include "protekt/game/lamps.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/game/time_of_day.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

namespace game = protekt::game;
namespace input = protekt::input;
namespace sim = protekt::sim;

game::SceneLamp lamp_at(float x, float z, std::uint32_t id) {
    game::SceneLamp lamp;
    lamp.position = {x, 0.0F, z};
    lamp.id = id;
    return lamp;
}

std::set<std::uint32_t> ids_of(const std::vector<game::SceneLamp>& lamps) {
    std::set<std::uint32_t> ids;
    for (const game::SceneLamp& lamp : lamps) {
        ids.insert(lamp.id);
    }
    return ids;
}

// The pick ---------------------------------------------------------------------------------------

TEST(LampPick, FewerThanTheCapacityAreAllKeptInIdOrder) {
    const std::vector<game::SceneLamp> lamps{lamp_at(9, 0, 7), lamp_at(1, 0, 3), lamp_at(5, 0, 5)};
    const auto picked = game::pick_lamps(lamps, {0, 0, 0}, {});
    ASSERT_EQ(picked.size(), 3U);
    EXPECT_EQ(picked[0].id, 3U);
    EXPECT_EQ(picked[1].id, 5U);
    EXPECT_EQ(picked[2].id, 7U);
}

TEST(LampPick, MoreThanTheCapacityKeepsTheNearestAndDropsTheRest) {
    std::vector<game::SceneLamp> lamps;
    for (std::uint32_t i = 1; i <= 12; ++i) {
        lamps.push_back(lamp_at(static_cast<float>(i) * 10.0F, 0.0F, i)); // id == rank by distance
    }
    std::reverse(lamps.begin(), lamps.end()); // the list order must not matter
    const auto picked = game::pick_lamps(lamps, {0, 0, 0}, {});
    ASSERT_EQ(picked.size(), game::kMaxSceneLights);
    EXPECT_EQ(ids_of(picked), (std::set<std::uint32_t>{1, 2, 3, 4, 5, 6, 7, 8}));
}

TEST(LampPick, TwoLampsAlmostLevelForTheLastPlaceDoNotFlickerAsTheEyeWobbles) {
    // Seven lamps well inside, then two rivals for the eighth place at nearly one distance.
    std::vector<game::SceneLamp> lamps;
    for (std::uint32_t i = 1; i <= 7; ++i) {
        lamps.push_back(lamp_at(static_cast<float>(i), 0.0F, i));
    }
    lamps.push_back(lamp_at(50.0F, 0.0F, 100));
    lamps.push_back(lamp_at(0.0F, 50.0F, 200));
    std::vector<std::uint32_t> kept;
    std::set<std::uint32_t> first;
    int changes = 0;
    for (int frame = 0; frame < 200; ++frame) {
        // The eye drifts a centimetre either side of the line that is equidistant from both.
        const float wobble = (frame % 2 == 0 ? 0.01F : -0.01F);
        const auto picked = game::pick_lamps(lamps, {wobble, 0.0F, -wobble}, kept);
        const auto ids = ids_of(picked);
        if (frame == 0) {
            first = ids;
        } else if (ids != first) {
            ++changes;
        }
        kept.clear();
        for (const game::SceneLamp& lamp : picked) {
            kept.push_back(lamp.id);
        }
    }
    EXPECT_EQ(changes, 0) << "the incumbent keeps its place against a rival a centimetre nearer";
}

TEST(LampPick, ACloselyNearerRivalDoesWinOnceItIsClearlyNearer) {
    std::vector<game::SceneLamp> lamps;
    for (std::uint32_t i = 1; i <= 7; ++i) {
        lamps.push_back(lamp_at(static_cast<float>(i), 0.0F, i));
    }
    lamps.push_back(lamp_at(50.0F, 0.0F, 100)); // the incumbent
    lamps.push_back(lamp_at(0.0F, 30.0F, 200)); // far nearer than the incumbent
    const std::vector<std::uint32_t> kept{100};
    const auto picked = game::pick_lamps(lamps, {0, 0, 0}, kept);
    EXPECT_TRUE(ids_of(picked).contains(200U));
    EXPECT_FALSE(ids_of(picked).contains(100U));
}

TEST(LampPick, IsAFunctionOfTheListAndNothingElse) {
    std::vector<game::SceneLamp> lamps;
    for (std::uint32_t i = 1; i <= 20; ++i) {
        lamps.push_back(lamp_at(static_cast<float>((i * 7) % 13), static_cast<float>(i % 3), i));
    }
    const auto a = game::pick_lamps(lamps, {1, 1, 1}, {});
    const auto b = game::pick_lamps(lamps, {1, 1, 1}, {});
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        EXPECT_EQ(a[i].id, b[i].id);
    }
}

// The headlights ---------------------------------------------------------------------------------

game::SceneOptions rig(float day_time) {
    game::SceneOptions o;
    o.seed = 42;
    o.radius_tiles = 16;
    o.camera.x = 100.0F;
    o.camera.y = 8.0F;
    o.camera.z = 100.0F;
    o.show_ship_gauge = false;
    o.show_ledger = false;
    o.day_time = day_time;
    return o;
}

sim::Sim battle() { return sim::Sim::create(sim::skirmish(42, sim::default_data())); }

TEST(Headlights, WhichKindsHaveThem) {
    using K = sim::UnitKind;
    for (const K kind : {K::Tank, K::HoverTank, K::AssaultTank, K::RocketTank, K::Scout,
                         K::MslScout, K::MortarBike, K::Apc, K::Tug, K::Constructor,
                         K::ServiceTruck, K::ServicePod, K::Recycler}) {
        EXPECT_TRUE(game::has_headlights(kind)) << static_cast<int>(kind);
    }
    for (const K kind :
         {K::Scavenger, K::DeployedScavenger, K::Turret, K::DeployedTurret, K::Factory,
          K::DeployedRecycler, K::Power, K::Walker, K::Bomber, K::PowerLung}) {
        EXPECT_FALSE(game::has_headlights(kind)) << static_cast<int>(kind);
    }
}

TEST(Headlights, TheGainIsFullAtNightPartialAtDuskAndExactlyZeroAtNoon) {
    const auto gain = [](game::TimeOfDay t) {
        return game::headlight_gain(game::day_look(game::preset_time(t)));
    };
    EXPECT_EQ(gain(game::TimeOfDay::Noon), 0.0F);
    EXPECT_EQ(gain(game::TimeOfDay::Morning), 0.0F);
    EXPECT_EQ(gain(game::TimeOfDay::Afternoon), 0.0F);
    EXPECT_GT(gain(game::TimeOfDay::Dawn), 0.0F);
    EXPECT_GT(gain(game::TimeOfDay::Dusk), gain(game::TimeOfDay::Dawn));
    EXPECT_LT(gain(game::TimeOfDay::Dusk), gain(game::TimeOfDay::Night));
    EXPECT_EQ(gain(game::TimeOfDay::Night), 1.0F);
}

TEST(Headlights, ANoonSceneListsNoLampsAtAll) {
    const sim::Sim world = battle();
    const game::Scene scene
        = game::build_scene(world, rig(game::preset_time(game::TimeOfDay::Noon)), {});
    EXPECT_TRUE(scene.lights.empty());
}

/// The rig, with the camera over the first player tank so the battle is in view.
game::SceneOptions rig_over_the_army(const sim::Sim& world, float day_time) {
    game::SceneOptions o = rig(day_time);
    for (const sim::Unit& unit : world.units()) {
        if (unit.alive && unit.side == sim::Side::Player && unit.kind == sim::UnitKind::Tank) {
            o.camera.x = static_cast<float>(unit.x.raw) / static_cast<float>(sim::Fixed::kOne)
                         * game::kMetresPerTile;
            o.camera.z = static_cast<float>(unit.y.raw) / static_cast<float>(sim::Fixed::kOne)
                         * game::kMetresPerTile;
            break;
        }
    }
    return o;
}

TEST(Headlights, ANightSceneListsOneLampPerVehicleAndNoneForTheRest) {
    const sim::Sim world = battle();
    const game::SceneOptions options
        = rig_over_the_army(world, game::preset_time(game::TimeOfDay::Night));
    const game::Scene scene = game::build_scene(world, options, {});
    ASSERT_FALSE(scene.lights.empty());
    std::set<std::uint32_t> lit;
    for (const game::SceneLamp& lamp : scene.lights) {
        EXPECT_TRUE(lit.insert(lamp.id).second) << "one lamp per unit";
    }
    std::size_t lamps_expected = 0;
    for (const sim::Unit& unit : world.units()) {
        const bool listed = lit.contains(unit.id.value);
        if (listed) {
            EXPECT_TRUE(game::has_headlights(unit.kind)) << "a kind with no headlights has one";
            EXPECT_TRUE(unit.alive);
        }
        lamps_expected += (listed ? 1U : 0U);
    }
    EXPECT_EQ(lamps_expected, scene.lights.size());
    EXPECT_EQ(scene.eye, (std::array<float, 3>{options.camera.x, 8.0F, options.camera.z}));
}

TEST(Headlights, ALampIsAtTheNoseAndPointsWhereTheHullPointsAndABitDown) {
    const sim::Sim world = battle();
    const sim::Unit* tank = nullptr;
    for (const sim::Unit& unit : world.units()) {
        if (unit.kind == sim::UnitKind::Tank && unit.alive) {
            tank = &unit;
            break;
        }
    }
    ASSERT_NE(tank, nullptr);
    constexpr float kOne = static_cast<float>(sim::Fixed::kOne);
    const float cx = static_cast<float>(tank->x.raw) / kOne * game::kMetresPerTile;
    const float cz = static_cast<float>(tank->y.raw) / kOne * game::kMetresPerTile;
    for (const float heading : {0.0F, 1.0F, 2.5F, -1.2F}) {
        const game::SceneLamp lamp = game::headlight_of(*tank, 3.0F, heading, 1.0F);
        const float ahead = ((lamp.position[0] - cx) * std::sin(heading))
                            + ((lamp.position[2] - cz) * std::cos(heading));
        const float aside = ((lamp.position[0] - cx) * std::cos(heading))
                            - ((lamp.position[2] - cz) * std::sin(heading));
        EXPECT_GT(ahead, 0.5F) << "in front of the hull's centre, at heading " << heading;
        EXPECT_NEAR(aside, 0.0F, 1e-4F) << "on the hull's centre line";
        EXPECT_NEAR(lamp.position[1], 3.0F + game::kHeadlightHeightMetres, 1e-5F);
        const float axis_ahead
            = (lamp.axis[0] * std::sin(heading)) + (lamp.axis[2] * std::cos(heading));
        EXPECT_GT(axis_ahead, 0.95F) << "pointing where the hull points";
        EXPECT_LT(lamp.axis[1], 0.0F) << "a little down: the road, not the sky";
        EXPECT_NEAR(std::sqrt((lamp.axis[0] * lamp.axis[0]) + (lamp.axis[1] * lamp.axis[1])
                              + (lamp.axis[2] * lamp.axis[2])),
                    1.0F, 1e-5F);
        EXPECT_GT(lamp.cos_outer, -1.0F) << "a spot, not a lamp that shines every way";
        EXPECT_GT(lamp.cos_inner, lamp.cos_outer);
    }
}

TEST(Headlights, TheDrivenVehicleHasOneLikeAnyOtherAndItsOwnHeading) {
    const sim::Sim world = battle();
    const sim::Unit* tank = nullptr;
    for (const sim::Unit& unit : world.units()) {
        if (unit.kind == sim::UnitKind::Tank && unit.alive && unit.side == sim::Side::Player) {
            tank = &unit;
            break;
        }
    }
    ASSERT_NE(tank, nullptr);
    game::SceneOptions o = rig(game::preset_time(game::TimeOfDay::Night));
    o.camera.x = static_cast<float>(tank->x.raw) / static_cast<float>(sim::Fixed::kOne)
                 * game::kMetresPerTile;
    o.camera.z = static_cast<float>(tank->y.raw) / static_cast<float>(sim::Fixed::kOne)
                 * game::kMetresPerTile;
    o.facing = game::SceneOptions::Facing{tank->id, 1.3F, 0.0F, 0.0F};
    const game::Scene scene = game::build_scene(world, o, {});
    const auto mine
        = std::find_if(scene.lights.begin(), scene.lights.end(),
                       [&](const game::SceneLamp& l) { return l.id == tank->id.value; });
    ASSERT_NE(mine, scene.lights.end()) << "the vehicle he drives has its lamp";
    EXPECT_NEAR(mine->axis[0], std::sin(1.3F) * std::cos(game::kHeadlightPitchDegrees * 0.0174533F),
                1e-3F)
        << "pointing along the driven hull's own heading";
    EXPECT_GT(scene.lights.size(), 1U) << "and the other vehicles' are there too";
}

// G68: L, the switch. A look and only a look: the flag is the session's, read by the scene, and the
// sim never hears of it. Nothing is drawn to say so; the only evidence is a lamp that is not there.

const sim::Unit* first_of(const sim::Sim& world, sim::UnitKind kind, sim::Side side) {
    for (const sim::Unit& unit : world.units()) {
        if (unit.alive && unit.kind == kind && unit.side == side) {
            return &unit;
        }
    }
    return nullptr;
}

/// Another player's vehicle with a lamp, not `not_this`.
const sim::Unit* another_vehicle(const sim::Sim& world, sim::UnitId not_this) {
    for (const sim::Unit& unit : world.units()) {
        if (unit.alive && unit.side == sim::Side::Player && unit.id != not_this
            && game::has_headlights(unit.kind)) {
            return &unit;
        }
    }
    return nullptr;
}

/// The ids the night scene over the army lists a lamp for, with `dark` switched off.
std::set<std::uint32_t> lamps_listed(const sim::Sim& world, const game::DarkLamps& dark) {
    game::SceneOptions o = rig_over_the_army(world, game::preset_time(game::TimeOfDay::Night));
    o.dark_lamps = &dark;
    return ids_of(game::build_scene(world, o, {}).lights);
}

TEST(HeadlightSwitch, ADarkUnitHasNoLampInTheSceneAndEveryOtherKeepsItsOwn) {
    const sim::Sim world = battle();
    const sim::Unit* tank = first_of(world, sim::UnitKind::Tank, sim::Side::Player);
    ASSERT_NE(tank, nullptr);
    const std::set<std::uint32_t> before = lamps_listed(world, game::DarkLamps{});
    ASSERT_TRUE(before.contains(tank->id.value)) << "lit unless somebody switched it";
    game::DarkLamps dark;
    dark.set(tank->id, true);
    std::set<std::uint32_t> expected = before;
    expected.erase(tank->id.value);
    EXPECT_EQ(lamps_listed(world, dark), expected);
    dark.set(tank->id, false);
    EXPECT_EQ(lamps_listed(world, dark), before) << "and back on, as it was";
}

TEST(HeadlightSwitch, NothingSelectedSwitchesTheDrivenUnitLikeAnyOther) {
    const sim::Sim world = battle();
    const sim::Unit* tank = first_of(world, sim::UnitKind::Tank, sim::Side::Player);
    ASSERT_NE(tank, nullptr);
    game::DarkLamps dark;
    EXPECT_TRUE(game::toggle_headlights(world, {}, tank->id, dark));
    EXPECT_TRUE(dark.is_dark(tank->id));
    EXPECT_TRUE(game::toggle_headlights(world, {}, tank->id, dark));
    EXPECT_FALSE(dark.is_dark(tank->id));
}

TEST(HeadlightSwitch, ASelectionIsWhatSwitchesAndTheDrivenUnitIsLeftAlone) {
    const sim::Sim world = battle();
    const sim::Unit* mine = first_of(world, sim::UnitKind::Tank, sim::Side::Player);
    ASSERT_NE(mine, nullptr);
    const sim::Unit* other = another_vehicle(world, mine->id);
    ASSERT_NE(other, nullptr);
    game::DarkLamps dark;
    const std::array<sim::UnitId, 1> chosen{other->id};
    EXPECT_TRUE(game::toggle_headlights(world, chosen, mine->id, dark));
    EXPECT_TRUE(dark.is_dark(other->id));
    EXPECT_FALSE(dark.is_dark(mine->id));
}

TEST(HeadlightSwitch, ABuildingOrAUnitWithNoLampIsRefusedAndTouchesNothing) {
    const sim::Sim world = battle();
    const sim::Unit* mine = first_of(world, sim::UnitKind::Tank, sim::Side::Player);
    const sim::Unit* factory = first_of(world, sim::UnitKind::Factory, sim::Side::Player);
    ASSERT_NE(mine, nullptr);
    ASSERT_NE(factory, nullptr);
    game::DarkLamps dark;
    const std::array<sim::UnitId, 1> chosen{factory->id};
    EXPECT_FALSE(game::toggle_headlights(world, chosen, mine->id, dark))
        << "a selection that has no lamp does not fall back to the driven unit";
    EXPECT_FALSE(dark.is_dark(mine->id));
    EXPECT_FALSE(dark.is_dark(factory->id));
    const std::array<sim::UnitId, 1> nobody{sim::UnitId{987654}};
    EXPECT_FALSE(game::toggle_headlights(world, nobody, mine->id, dark));
}

TEST(HeadlightSwitch, AMixedSelectionGoesDarkTogetherThenLightTogether) {
    const sim::Sim world = battle();
    const sim::Unit* a = first_of(world, sim::UnitKind::Tank, sim::Side::Player);
    ASSERT_NE(a, nullptr);
    const sim::Unit* b = another_vehicle(world, a->id);
    ASSERT_NE(b, nullptr);
    game::DarkLamps dark;
    dark.set(a->id, true); // one already dark, one lit
    const std::array<sim::UnitId, 2> chosen{a->id, b->id};
    ASSERT_TRUE(game::toggle_headlights(world, chosen, a->id, dark));
    EXPECT_TRUE(dark.is_dark(a->id));
    EXPECT_TRUE(dark.is_dark(b->id)) << "any lit lamp in the group: all go dark";
    ASSERT_TRUE(game::toggle_headlights(world, chosen, a->id, dark));
    EXPECT_FALSE(dark.is_dark(a->id));
    EXPECT_FALSE(dark.is_dark(b->id));
}

TEST(HeadlightSwitch, TheKeyLInASessionSwitchesTheDrivenUnitAndNothingElseHearsOfIt) {
    const sim::Sim world = battle();
    const sim::Unit* tank = first_of(world, sim::UnitKind::Tank, sim::Side::Player);
    ASSERT_NE(tank, nullptr);
    game::Session session{tank->id};
    const game::SceneOptions options = rig(0.5F);
    const auto press = [&](input::KeyEvent key) {
        input::InputFrame frame;
        frame.keys.push_back(key);
        std::vector<sim::Order> orders;
        session.frame(frame, world, options, orders);
        return orders.size();
    };
    press(input::KeyEvent{input::kKeyA, false, false}); // the first frame sends TakeControl
    const std::size_t baseline = press(input::KeyEvent{input::kKeyA, false, false}); // a release
    EXPECT_FALSE(session.dark_lamps().is_dark(tank->id));
    press(input::KeyEvent{input::kKeyL, false, false}); // a release: not a press
    EXPECT_FALSE(session.dark_lamps().is_dark(tank->id));
    press(input::KeyEvent{input::kKeyL, true, false, true}); // Ctrl+L is not L
    EXPECT_FALSE(session.dark_lamps().is_dark(tank->id));
    EXPECT_EQ(press(input::KeyEvent{input::kKeyL, true, false}), baseline) << "no order is sent";
    EXPECT_TRUE(session.dark_lamps().is_dark(tank->id));
    EXPECT_TRUE(session.message().empty()) << "nothing is said";
    press(input::KeyEvent{input::kKeyL, true, false});
    EXPECT_FALSE(session.dark_lamps().is_dark(tank->id));
}

} // namespace

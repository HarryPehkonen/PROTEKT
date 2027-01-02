// G69: THE LIGHT COMES FROM WHERE IT HAPPENED. A shot's light is at the BARREL's end, an impact's
// at the touchdown, each lives a few ticks and no more, and neither can crowd the headlights out of
// the capped list. A look and only a look: nothing here touches the sim.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "protekt/game/flashes.hpp"
#include "protekt/game/lamps.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/sounds.hpp"
#include "protekt/game/time_of_day.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

namespace game = protekt::game;
namespace sim = protekt::sim;

constexpr float kOne = static_cast<float>(sim::Fixed::kOne);

sim::Sim battle() { return sim::Sim::create(sim::skirmish(42, sim::default_data())); }

const sim::Unit* first_of(const sim::Sim& world, sim::UnitKind kind) {
    for (const sim::Unit& unit : world.units()) {
        if (unit.alive && unit.kind == kind && unit.side == sim::Side::Player) {
            return &unit;
        }
    }
    return nullptr;
}

std::array<float, 2> centre_of(const sim::Unit& unit) {
    return {static_cast<float>(unit.x.raw) / kOne * game::kMetresPerTile,
            static_cast<float>(unit.y.raw) / kOne * game::kMetresPerTile};
}

game::SceneOptions rig_over(const sim::Unit& unit, float day_time) {
    game::SceneOptions o;
    o.seed = 42;
    o.radius_tiles = 16;
    o.camera.x = centre_of(unit)[0];
    o.camera.y = 8.0F;
    o.camera.z = centre_of(unit)[1];
    o.show_ship_gauge = false;
    o.show_ledger = false;
    o.day_time = day_time;
    return o;
}

std::vector<game::SceneLamp> flashes_of(const game::Scene& scene) {
    std::vector<game::SceneLamp> out;
    std::copy_if(scene.lights.begin(), scene.lights.end(), std::back_inserter(out),
                 [](const game::SceneLamp& l) { return l.transient; });
    return out;
}

TEST(Flashes, AShotsLightIsAtTheBarrelsEndAndNotTheUnitsCentre) {
    const sim::Sim world = battle();
    const sim::Unit* tank = first_of(world, sim::UnitKind::Tank);
    ASSERT_NE(tank, nullptr);
    game::LightFlashes flashes;
    flashes.muzzle(world.tick(), tank->id, sim::Kick::Light);
    game::SceneOptions o = rig_over(*tank, game::preset_time(game::TimeOfDay::Noon));
    o.flashes = &flashes;
    // The driven tank's gun points where the player aims it: 1.1 rad off +Y.
    o.facing = game::SceneOptions::Facing{tank->id, 1.1F, 0.0F, 0.0F};
    const game::Scene scene = game::build_scene(world, o, {});
    const std::vector<game::SceneLamp> lit = flashes_of(scene);
    ASSERT_EQ(lit.size(), 1U);
    const std::array<float, 2> c = centre_of(*tank);
    const float dx = lit[0].position[0] - c[0];
    const float dz = lit[0].position[2] - c[1];
    EXPECT_GT(std::hypot(dx, dz), 1.5F) << "not at the unit's centre";
    EXPECT_NEAR(std::hypot(dx, dz), game::kTankBarrelTip, 1e-3F) << "at the drawn barrel's tip";
    EXPECT_NEAR((dx * std::sin(1.1F)) + (dz * std::cos(1.1F)), game::kTankBarrelTip, 1e-3F)
        << "along the way the gun points";
    EXPECT_NEAR(lit[0].position[1],
                game::ground_metres(42, tank->x, tank->y) + game::kTankBarrelAxisMetres, 1e-3F);
}

TEST(Flashes, ARaisedBarrelLiftsTheLightWithIt) {
    const sim::Sim world = battle();
    const sim::Unit* tank = first_of(world, sim::UnitKind::Tank);
    ASSERT_NE(tank, nullptr);
    const std::array<float, 3> level = game::muzzle_position(*tank, 0.0F, 0.0F, 0.0F);
    const std::array<float, 3> raised = game::muzzle_position(*tank, 0.0F, 0.0F, 0.5F);
    EXPECT_GT(raised[1], level[1] + 0.5F);
}

TEST(Flashes, AnImpactsLightIsAtTheTouchdownTile) {
    const sim::Sim world = battle();
    const sim::Unit* tank = first_of(world, sim::UnitKind::Tank);
    ASSERT_NE(tank, nullptr);
    const std::int32_t tx
        = static_cast<std::int32_t>(std::floor(centre_of(*tank)[0] / game::kMetresPerTile)) + 3;
    const std::int32_t ty
        = static_cast<std::int32_t>(std::floor(centre_of(*tank)[1] / game::kMetresPerTile)) + 2;
    game::LightFlashes flashes;
    flashes.blast(world.tick(), tx, ty);
    game::SceneOptions o = rig_over(*tank, game::preset_time(game::TimeOfDay::Noon));
    o.flashes = &flashes;
    const game::Scene scene = game::build_scene(world, o, {});
    const std::vector<game::SceneLamp> lit = flashes_of(scene);
    ASSERT_EQ(lit.size(), 1U);
    EXPECT_NEAR(lit[0].position[0], (static_cast<float>(tx) + 0.5F) * game::kMetresPerTile, 1e-3F);
    EXPECT_NEAR(lit[0].position[2], (static_cast<float>(ty) + 0.5F) * game::kMetresPerTile, 1e-3F);
}

TEST(Flashes, NoFlashesIsTheFrameThereWas) {
    const sim::Sim world = battle();
    const sim::Unit* tank = first_of(world, sim::UnitKind::Tank);
    ASSERT_NE(tank, nullptr);
    game::LightFlashes none;
    game::SceneOptions o = rig_over(*tank, game::preset_time(game::TimeOfDay::Night));
    const game::Scene bare = game::build_scene(world, o, {});
    o.flashes = &none;
    const game::Scene with = game::build_scene(world, o, {});
    EXPECT_EQ(bare.lights.size(), with.lights.size());
    EXPECT_TRUE(flashes_of(with).empty());
}

TEST(Flashes, TheyLiveAFewTicksAndTheImpactIsBrighterAndShorter) {
    static_assert(game::kBlastFlashTicks < game::kMuzzleFlashTicks, "the explosion is shorter");
    static_assert(game::kBlastFlashIntensity > game::kMuzzleFlashIntensity[1],
                  "and brighter than even the heavy gun's");
    game::LightFlashes flashes;
    flashes.muzzle(100, sim::UnitId{1}, sim::Kick::Heavy);
    flashes.blast(100, 5, 5);
    EXPECT_EQ(flashes.muzzles(100).size(), 1U);
    EXPECT_FLOAT_EQ(flashes.muzzles(100)[0].level, 1.0F);
    EXPECT_EQ(flashes.muzzles(100 + game::kMuzzleFlashTicks - 1).size(), 1U);
    EXPECT_TRUE(flashes.muzzles(100 + game::kMuzzleFlashTicks).empty()) << "gone, not dim";
    EXPECT_EQ(flashes.blasts(100 + game::kBlastFlashTicks - 1).size(), 1U);
    EXPECT_TRUE(flashes.blasts(100 + game::kBlastFlashTicks).empty());
    EXPECT_TRUE(flashes.muzzles(99).empty()) << "not before it happened";
    // Recording prunes: a long battle does not grow the list.
    for (sim::Tick t = 0; t < 1000; ++t) {
        flashes.muzzle(200 + t, sim::UnitId{1}, sim::Kick::Light);
        flashes.blast(200 + t, 1, 1);
    }
    EXPECT_LE(flashes.muzzles(1199).size(), static_cast<std::size_t>(game::kMuzzleFlashTicks));
}

game::SceneLamp headlamp(float x, std::uint32_t id) {
    game::SceneLamp lamp;
    lamp.position = {x, 0.0F, 0.0F};
    lamp.id = id;
    return lamp;
}

game::SceneLamp flash_at(float x) {
    game::SceneLamp lamp = game::muzzle_lamp({x, 0.0F, 0.0F}, sim::Kick::Light, 1.0F);
    return lamp;
}

TEST(Flashes, FiveShotsInOneFrameTakeThreePlacesAndLeaveFiveHeadlights) {
    std::vector<game::SceneLamp> lamps;
    lamps.reserve(13);
    for (std::uint32_t i = 0; i < 8; ++i) {
        lamps.push_back(headlamp(20.0F + static_cast<float>(i), 10 + i)); // the camera is at 0
    }
    for (int i = 0; i < 5; ++i) {
        lamps.push_back(flash_at(1.0F + static_cast<float>(i))); // far nearer than any headlight
    }
    const std::vector<game::SceneLamp> picked = game::pick_lamps(lamps, {0, 0, 0}, {});
    EXPECT_EQ(picked.size(), game::kMaxSceneLights);
    std::size_t transient = 0;
    std::size_t persistent = 0;
    for (const game::SceneLamp& l : picked) {
        (l.transient ? transient : persistent) += 1;
        if (l.transient) {
            EXPECT_LE(l.position[0], 3.0F) << "the three nearest flashes";
        } else {
            EXPECT_LE(l.id, 14U) << "and the five nearest headlights";
        }
    }
    EXPECT_EQ(transient, game::kMaxFlashLamps);
    EXPECT_EQ(persistent, game::kMaxSceneLights - game::kMaxFlashLamps);
}

TEST(Flashes, ARepairBeamsLightIsNotCrowdedOutByEightNearerHeadlights) {
    // G198: a base at night is full of parked headlights. The two nearest beams keep their light,
    // the nearest headlights take the rest, and a third beam takes no place from them.
    std::vector<game::SceneLamp> lamps;
    lamps.reserve(11);
    for (std::uint32_t i = 0; i < 8; ++i) {
        lamps.push_back(headlamp(1.0F + static_cast<float>(i), 10 + i));
    }
    for (std::uint32_t i = 0; i < 3; ++i) {
        game::SceneLamp beam = headlamp(30.0F + static_cast<float>(i), 100 + i);
        beam.beam = true;
        lamps.push_back(beam);
    }
    std::vector<std::uint32_t> ids;
    ids.reserve(game::kMaxSceneLights);
    for (const game::SceneLamp& lamp : game::pick_lamps(lamps, {0, 0, 0}, {})) {
        ids.push_back(lamp.id);
    }
    EXPECT_EQ(ids, (std::vector<std::uint32_t>{10, 11, 12, 13, 14, 15, 100, 101}));
}

TEST(Flashes, WithRoomToSpareAFlashEvictsNothing) {
    std::vector<game::SceneLamp> lamps;
    lamps.reserve(5);
    for (std::uint32_t i = 0; i < 4; ++i) {
        lamps.push_back(headlamp(20.0F + static_cast<float>(i), 10 + i));
    }
    lamps.push_back(flash_at(1.0F));
    EXPECT_EQ(game::pick_lamps(lamps, {0, 0, 0}, {}).size(), 5U);
}

TEST(Flashes, TheBangIsAnExplosionFromWhereItLandedAndNothingBeyondEarshot) {
    const game::Listener here{100.0F, 100.0F, 0.0F, sim::Side::Player};
    const std::int32_t tile = static_cast<std::int32_t>(100.0F / game::kMetresPerTile);
    // To the listener's right (yaw 0 faces +Z; right is -X) and 10 tiles off.
    const protekt::audio::Voice right
        = game::impact_voice(here, tile - 10, tile)
              .value_or(protekt::audio::Voice{protekt::audio::SoundKind::RadarBlip});
    EXPECT_EQ(right.kind, protekt::audio::SoundKind::Explosion);
    EXPECT_GT(right.pan, 0.9F);
    EXPECT_GT(right.gain, 0.0F);
    EXPECT_LT(right.gain, 1.0F);
    const protekt::audio::Voice left
        = game::impact_voice(here, tile + 10, tile)
              .value_or(protekt::audio::Voice{protekt::audio::SoundKind::RadarBlip});
    EXPECT_LT(left.pan, -0.9F);
    EXPECT_FALSE(game::impact_voice(here, tile + 200, tile).has_value())
        << "beyond earshot: not there";
}

} // namespace

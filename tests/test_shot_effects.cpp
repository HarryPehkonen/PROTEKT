// G201: EVERY WEAPON NAMES ITS OWN FLASH, TRAIL AND IMPACT, AND THE EFFECTS READ THE ROW. Harri,
// 2027-01-01: "It would be nice if there was more animations for different weapons." A look and
// only a look: no hash sees it.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "level_ground.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/shot_looks.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/world/world.hpp"
#include "shot_rig.hpp"

namespace {

namespace game = protekt::game;
namespace sim = protekt::sim;
namespace world = protekt::world;
using protekt::testing::ShotEyes;
using sim::ImpactLook;
using sim::MuzzleLook;
using sim::TrailLook;
using sim::WeaponId;

constexpr std::size_t kBoxVertices = 36;

std::vector<WeaponId> armed_weapons() {
    std::vector<WeaponId> out;
    for (const sim::WeaponSpec& row : sim::kWeaponSpecs) {
        if (row.damage > 0) {
            out.push_back(row.id);
        }
    }
    return out;
}

const char* name_of(WeaponId weapon) { return sim::weapon_spec(weapon).name; }

/// The vertices a battle's shots add to its scene: a shell, a trail, a flash, a burst.
std::vector<game::SceneVertex> effects_of(const sim::Sim& battle, const ShotEyes& eyes,
                                          std::size_t bare, std::size_t* lights = nullptr) {
    game::SceneOptions view = protekt::testing::side_view(8.0F, 20.0F, 8.0F, -0.2F);
    view.flashes = &eyes.flashes;
    view.shell_bursts = &eyes.bursts;
    const game::Scene scene = game::build_scene(battle, view, {});
    if (lights != nullptr) {
        *lights = 0;
        for (const game::GlowRun& run : scene.glows) {
            *lights += run.count;
        }
    }
    EXPECT_GE(scene.vertices.size(), bare);
    return {scene.vertices.begin() + static_cast<std::ptrdiff_t>(bare), scene.vertices.end()};
}

std::size_t bare_size(const sim::Sim& battle) {
    return game::build_scene(battle, protekt::testing::side_view(8.0F, 20.0F, 8.0F, -0.2F), {})
        .vertices.size();
}

/// A hull of every armed kind on each side, two lines eight tiles apart, and nobody's hand on them:
/// they stand and shoot each other.
sim::Sim every_gun() {
    sim::Scenario scenario{};
    scenario.seed = 42;
    int row = 0;
    for (const sim::UnitKind kind :
         {sim::UnitKind::Tank, sim::UnitKind::DeployedTurret, sim::UnitKind::Scout,
          sim::UnitKind::MortarBike, sim::UnitKind::RocketTank, sim::UnitKind::Walker,
          sim::UnitKind::MortarBike}) {
        for (const sim::Side side : {sim::Side::Player, sim::Side::Enemy}) {
            sim::Spawn gun{};
            gun.kind = kind;
            gun.side = side;
            gun.tile_x = side == sim::Side::Player ? 60 : 68;
            gun.tile_y = 60 + (3 * row);
            gun.weapon = row == 6 ? WeaponId::Bouncer : WeaponId::None;
            scenario.spawns.push_back(gun);
        }
        ++row;
    }
    return sim::Sim::create(scenario);
}

bool same(const std::vector<game::SceneVertex>& a, const std::vector<game::SceneVertex>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const game::SceneVertex& x, const game::SceneVertex& y) {
                          return x.position == y.position && x.colour == y.colour
                                 && x.alpha == y.alpha && x.fog == y.fog && x.normal == y.normal;
                      });
}

std::string source(const std::string& path) {
    std::ifstream in(std::string(PROTEKT_SOURCE_DIR) + "/" + path);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

TEST(ShotEffects, EveryWeaponsRowNamesItsFlashItsTrailAndItsImpact) {
    using Look = std::tuple<WeaponId, MuzzleLook, TrailLook, ImpactLook>;
    const std::array<Look, 11> looks{{
        {WeaponId::TankGun, MuzzleLook::Crack, TrailLook::None, ImpactLook::Small},
        {WeaponId::TankGunHeavy, MuzzleLook::Crack, TrailLook::None, ImpactLook::Small},
        {WeaponId::TurretGun, MuzzleLook::HeavyCrack, TrailLook::None, ImpactLook::Medium},
        {WeaponId::Minigun, MuzzleLook::Stutter, TrailLook::None, ImpactLook::Spark},
        {WeaponId::MinigunApc, MuzzleLook::Stutter, TrailLook::None, ImpactLook::Spark},
        {WeaponId::Mortar, MuzzleLook::Thump, TrailLook::Smoke, ImpactLook::Splash},
        {WeaponId::Rocket, MuzzleLook::Backblast, TrailLook::Corkscrew, ImpactLook::Fire},
        {WeaponId::Shotgun, MuzzleLook::Scatter, TrailLook::None, ImpactLook::Spatter},
        {WeaponId::WalkerGun, MuzzleLook::Blaze, TrailLook::None, ImpactLook::Heavy},
        {WeaponId::TowerGun, MuzzleLook::Blaze, TrailLook::None, ImpactLook::Heavy},
        {WeaponId::Bouncer, MuzzleLook::Pop, TrailLook::Dulling, ImpactLook::Flare},
    }};
    EXPECT_EQ(looks.size(), armed_weapons().size()) << "a weapon with no line here";
    for (const auto& [weapon, muzzle, trail, impact] : looks) {
        const sim::WeaponSpec& row = sim::weapon_spec(weapon);
        EXPECT_EQ(row.muzzle, muzzle) << row.name;
        EXPECT_EQ(row.trail, trail) << row.name;
        EXPECT_EQ(row.impact, impact) << row.name;
    }
    for (const WeaponId weapon : armed_weapons()) {
        EXPECT_NE(sim::weapon_spec(weapon).muzzle, MuzzleLook::None) << name_of(weapon);
        EXPECT_NE(sim::weapon_spec(weapon).impact, ImpactLook::None) << name_of(weapon);
    }
}

TEST(ShotEffects, AWeaponWhoseTrailIsNoneHasNothingBehindItsShellAndTheOthersDo) {
    const world::ScopedGround level(protekt::testing::level_ground());
    for (const WeaponId weapon : armed_weapons()) {
        sim::Sim battle = protekt::testing::loaded_gun(weapon);
        const std::size_t bare = bare_size(battle);
        ShotEyes fired;
        protekt::testing::pull_trigger(battle, fired, weapon, sim::Fixed::from_raw(20000));
        for (int tick = 0; tick < 4; ++tick) {
            protekt::testing::step_seen(battle, fired);
        }
        ASSERT_FALSE(battle.projectiles().empty()) << name_of(weapon);
        // No flash and no burst attached: what is left is the shells and what follows them.
        const std::size_t drawn = effects_of(battle, ShotEyes{}, bare).size();
        const std::size_t shells = battle.projectiles().size() * kBoxVertices;
        if (sim::weapon_spec(weapon).trail == TrailLook::None) {
            EXPECT_EQ(drawn, shells) << name_of(weapon) << ": a box a shell and nothing more";
        } else {
            EXPECT_GT(drawn, shells * 4) << name_of(weapon);
        }
    }
}

TEST(ShotEffects, EveryShotFlashesAtItsBarrelAndBurstsWhereItLandsAndThenBothAreGone) {
    const world::ScopedGround level(protekt::testing::level_ground());
    for (const WeaponId weapon : armed_weapons()) {
        sim::Sim battle = protekt::testing::loaded_gun(weapon);
        const std::size_t bare = bare_size(battle);
        ShotEyes eyes;
        protekt::testing::pull_trigger(battle, eyes, weapon, sim::Fixed::from_raw(-9000));
        ASSERT_EQ(eyes.shots.size(), 1U) << name_of(weapon);
        EXPECT_EQ(eyes.shots.front().weapon, weapon);
        ShotEyes no_flash = eyes;
        no_flash.flashes = {};
        EXPECT_GT(effects_of(battle, eyes, bare).size(), effects_of(battle, no_flash, bare).size())
            << name_of(weapon) << ": no flash";
        for (int tick = 0; tick < 200 && eyes.ends.empty(); ++tick) {
            protekt::testing::step_seen(battle, eyes);
        }
        ASSERT_FALSE(eyes.ends.empty()) << name_of(weapon) << ": it never came down";
        EXPECT_EQ(eyes.ends.front().weapon, weapon) << "the landing says whose shell it was";
        ShotEyes no_burst = eyes;
        no_burst.bursts = {};
        EXPECT_GT(effects_of(battle, eyes, bare).size(), effects_of(battle, no_burst, bare).size())
            << name_of(weapon) << ": no burst";
        for (int tick = 0; tick < 120; ++tick) {
            protekt::testing::step_seen(battle, eyes);
        }
        EXPECT_TRUE(effects_of(battle, eyes, bare).empty()) << name_of(weapon) << ": it lingers";
    }
}

TEST(ShotEffects, NoTwoWeaponsOfDifferentGunsDrawOneShot) {
    // The flash, and the burst, of each NAME on the table, as sizes and inks: two rows that were
    // equal would be two names for one look.
    std::set<std::tuple<sim::Tick, std::size_t, float, float, game::Ink>> flashes;
    for (const game::MuzzleShape& shape : game::kMuzzleShapes) {
        flashes.insert({shape.ticks, shape.rays, shape.reach, shape.half, shape.ink});
    }
    EXPECT_EQ(flashes.size(), game::kMuzzleShapes.size());
    std::set<std::tuple<sim::Tick, float, std::size_t, std::size_t, game::Ink>> bursts;
    for (const game::ImpactShape& shape : game::kImpactShapes) {
        bursts.insert({shape.ticks, shape.core, shape.cloud, shape.sparks, shape.core_ink});
    }
    EXPECT_EQ(bursts.size(), game::kImpactShapes.size());
}

TEST(ShotEffects, TheHotPartsAreLightAndNotSurfaces) {
    // A shaded fireball is dark at night (G198): the flame of a flash is a `Scene::glows` run.
    const world::ScopedGround level(protekt::testing::level_ground());
    for (const WeaponId weapon : armed_weapons()) {
        sim::Sim battle = protekt::testing::loaded_gun(weapon);
        const std::size_t bare = bare_size(battle);
        ShotEyes eyes;
        protekt::testing::pull_trigger(battle, eyes, weapon, sim::Fixed::zero());
        std::size_t lights = 0;
        static_cast<void>(effects_of(battle, eyes, bare, &lights));
        EXPECT_GT(lights, 0U) << name_of(weapon);
    }
}

TEST(ShotEffects, TheSameBattleTwiceDrawsTheSameVertices) {
    const world::ScopedGround level(protekt::testing::level_ground());
    const auto watch = [] {
        sim::Sim battle = every_gun();
        ShotEyes eyes;
        std::vector<std::vector<game::SceneVertex>> frames;
        std::size_t shots = 0;
        for (int tick = 0; tick < 900; ++tick) {
            protekt::testing::step_seen(battle, eyes);
            shots += eyes.shots.size();
            if (!eyes.shots.empty() && frames.size() < 40) {
                const sim::Unit* gun = battle.find(eyes.shots.front().shooter);
                game::SceneOptions view = protekt::testing::side_view(0.0F, 0.0F, 9.0F, -0.3F);
                view.camera.x = static_cast<float>(gun->x.floor_int()) * game::kMetresPerTile;
                view.camera.z = static_cast<float>(gun->y.floor_int() - 8) * game::kMetresPerTile;
                view.radius_tiles = 12;
                view.flashes = &eyes.flashes;
                view.shell_bursts = &eyes.bursts;
                const game::Scene scene = game::build_scene(battle, view, {});
                EXPECT_FALSE(scene.glows.empty()) << "a shot with no light in it, tick " << tick;
                frames.push_back(scene.vertices);
            }
        }
        EXPECT_GT(shots, 20U) << "nobody fought";
        return frames;
    };
    const auto once = watch();
    const auto again = watch();
    ASSERT_EQ(once.size(), again.size());
    for (std::size_t i = 0; i < once.size(); ++i) {
        EXPECT_TRUE(same(once.at(i), again.at(i))) << "frame " << i;
    }
}

TEST(ShotEffects, ASmokeTrailLiesOnTheArcTheShellFlew) {
    const world::ScopedGround level(protekt::testing::level_ground());
    for (const WeaponId weapon : {WeaponId::Mortar, WeaponId::Bouncer}) {
        sim::Sim battle = protekt::testing::loaded_gun(weapon);
        const std::size_t bare = bare_size(battle);
        ShotEyes eyes;
        protekt::testing::pull_trigger(battle, eyes, weapon, sim::Fixed::from_int(1));
        std::vector<std::array<float, 2>> flown; // east and up, metres, a place a tick
        int checked = 0;
        while (!battle.projectiles().empty()) {
            const sim::Projectile& shell = battle.projectiles().front();
            flown.push_back(
                {static_cast<float>(shell.x.raw) / 65536.0F * game::kMetresPerTile,
                 static_cast<float>(shell.z.raw) / 65536.0F * game::kMetresPerHeightUnit});
            if (flown.size() > 14 && flown.size() % 5 == 0) {
                // Every vertex behind the shell is within a puff of a place it really was: also
                // just after a bounce, where running the fall backwards would go underground.
                const auto drawn = effects_of(battle, ShotEyes{}, bare);
                float worst = 0.0F;
                for (const game::SceneVertex& v : drawn) {
                    float nearest = 1e9F;
                    for (std::size_t i = 1; i < flown.size(); ++i) {
                        for (const float part : {0.0F, 0.25F, 0.5F, 0.75F, 1.0F}) {
                            const float x = std::lerp(flown[i - 1][0], flown[i][0], part);
                            const float y = std::lerp(flown[i - 1][1], flown[i][1], part);
                            nearest = std::min(nearest,
                                               std::hypot(v.position[0] - x, v.position[1] - y));
                        }
                    }
                    worst = std::max(worst, nearest);
                }
                EXPECT_LT(worst, 1.0F) << name_of(weapon) << ", " << flown.size() << " ticks out";
                ++checked;
            }
            battle.step();
        }
        EXPECT_GT(checked, 3) << name_of(weapon);
    }
}

TEST(ShotEffects, TheBouncersTrailDullsWithEveryBounceAndTheMortarsDoesNot) {
    const world::ScopedGround level(protekt::testing::level_ground());
    // How green the greenest thing behind the shell is, over what a grey of its brightness has.
    const auto greenest_by_bounces = [](WeaponId weapon) {
        sim::Sim battle = protekt::testing::loaded_gun(weapon);
        const std::size_t bare = bare_size(battle);
        ShotEyes eyes;
        protekt::testing::pull_trigger(battle, eyes, weapon, sim::Fixed::from_int(1));
        std::vector<float> green;
        while (!battle.projectiles().empty()) {
            const std::size_t bounces = battle.projectiles().front().bounces;
            const auto drawn = effects_of(battle, ShotEyes{}, bare);
            float most = 0.0F;
            for (std::size_t i = kBoxVertices; i + (3 * kBoxVertices) < drawn.size(); ++i) {
                most = std::max(most, drawn[i].colour[1]
                                          - std::max(drawn[i].colour[0], drawn[i].colour[2]));
            }
            green.resize(bounces + 1);
            green.back() = most;
            battle.step();
        }
        return green;
    };
    const std::vector<float> bouncer = greenest_by_bounces(WeaponId::Bouncer);
    ASSERT_EQ(bouncer.size(), 4U) << "three bounces";
    for (std::size_t i = 1; i < bouncer.size(); ++i) {
        EXPECT_LT(bouncer[i], bouncer[i - 1] - 0.05F) << "after bounce " << i;
    }
    const std::vector<float> mortar = greenest_by_bounces(WeaponId::Mortar);
    ASSERT_EQ(mortar.size(), 1U);
    EXPECT_LT(mortar[0], 0.01F) << "the mortar's smoke is grey";
}

TEST(ShotEffects, ABurstOnAHullStandsOutsideIt) {
    // The sim's point is where the path passed nearest the body's middle, which is inside it.
    const world::ScopedGround level(protekt::testing::level_ground());
    sim::Landing landing{};
    landing.hit = true;
    landing.weapon = WeaponId::TankGun;
    landing.tile_x = 60;
    landing.tile_y = 60;
    landing.x = sim::Fixed::from_int(60);
    landing.y = sim::Fixed::from_int(60);
    landing.vx = sim::Fixed::from_raw(sim::kProjectileSpeedRaw);
    game::ShellBursts bursts;
    bursts.land(10, landing);
    const auto showing = bursts.active(10);
    ASSERT_EQ(showing.size(), 1U);
    EXPECT_NEAR(showing[0].point[0], (60.0F * game::kMetresPerTile) - game::kBurstStandOffMetres,
                1e-3F);
    EXPECT_NEAR(showing[0].point[2], 60.0F * game::kMetresPerTile, 1e-3F);
}

TEST(ShotEffects, TheRoutineNamesNoWeapon) {
    // The effect code reads ROWS. A branch for one gun would have to name it, or its hull, or a
    // look: none of those names is in the file, and no `switch` is.
    const std::string routine = source("src/game/shot_effects.cpp");
    ASSERT_GT(routine.size(), 2000U) << "the file moved: this test reads it";
    for (const char* name :
         {"WeaponId::", "UnitKind::", "MuzzleLook::", "TrailLook::", "ImpactLook::", "Round::",
          "switch", "case ", ".weapon ==", ".weapon !=", ".id ==", ".kind"}) {
        EXPECT_EQ(routine.find(name), std::string::npos) << "the effect routine says " << name;
    }
    // And nothing else draws a shell: the scene hands the whole of it to the routine.
    const std::string scene = source("src/game/scene.cpp");
    ASSERT_GT(scene.size(), 2000U);
    EXPECT_EQ(scene.find(".projectiles()"), std::string::npos)
        << "the scene draws a shell of its own";
    EXPECT_NE(scene.find("append_shot_effects("), std::string::npos);
}

} // namespace

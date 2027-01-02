#pragma once

#include <cmath>
#include <vector>

#include "protekt/game/flashes.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/time_of_day.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

/// G201: ONE SHOT OF ANY WEAPON, seen from the side: what every test of a shot's look fires.
namespace protekt::testing {

inline constexpr int kShotX = 60;
inline constexpr int kShotY = 60;

/// A hull that carries `weapon`, standing alone with its gun loaded. Hold level ground round it.
[[nodiscard]] inline sim::Sim loaded_gun(sim::WeaponId weapon) {
    sim::Spawn gun{};
    gun.side = sim::Side::Player;
    gun.kind = sim::UnitKind::Tank; // whose driver carries the shotgun too
    gun.tile_x = kShotX;
    gun.tile_y = kShotY;
    for (int kind = 0; kind < sim::kUnitKindCount; ++kind) {
        const auto hull = static_cast<sim::UnitKind>(kind);
        if (weapon != sim::WeaponId::None && weapon != sim::WeaponId::Shotgun
            && sim::spec_of(hull).weapon == weapon) {
            gun.kind = hull;
            break;
        }
    }
    if (weapon == sim::WeaponId::Bouncer) { // no kind's own gun: a mortar bike may carry it
        gun.kind = sim::UnitKind::MortarBike;
        gun.weapon = weapon;
    }
    sim::Spawn far{};
    far.side = sim::Side::Enemy;
    far.kind = sim::UnitKind::Factory;
    far.tile_x = 200;
    far.tile_y = 200;
    sim::Scenario scenario{};
    scenario.seed = 42;
    scenario.spawns = {gun, far};
    sim::Sim battle = sim::Sim::create(scenario);
    for (int tick = 0; tick < 120; ++tick) {
        battle.step();
    }
    return battle;
}

/// What the app keeps of a battle for the eye, kept the way `app/game.cpp` keeps it.
struct ShotEyes {
    game::LightFlashes flashes;
    game::ShellBursts bursts;
    std::vector<sim::Sim::Shot> shots; ///< of the last step
    std::vector<sim::Landing> ends{};  ///< every shell that ended on something
};

inline void step_seen(sim::Sim& battle, ShotEyes& eyes) {
    battle.step();
    eyes.shots = battle.shots();
    for (const sim::Sim::Shot& shot : battle.shots()) {
        eyes.flashes.muzzle(
            battle.tick(), shot.shooter, sim::weapon_spec(shot.weapon).kick, shot.weapon,
            std::atan2(static_cast<float>(shot.line_x), static_cast<float>(shot.line_y)));
    }
    for (const sim::Landing& landing : battle.landings()) {
        if (!landing.bounced) {
            eyes.bursts.land(battle.tick(), landing);
            eyes.ends.push_back(landing);
        }
    }
}

/// Pulls the trigger of `weapon` due east with `slope` tiles of rise a tile, and steps once.
inline void pull_trigger(sim::Sim& battle, ShotEyes& eyes, sim::WeaponId weapon, sim::Fixed slope) {
    const sim::UnitId gun = battle.units().front().id;
    const sim::Fixed east = sim::Fixed::from_int(1);
    if (weapon == sim::WeaponId::Shotgun) {
        battle.enqueue(
            sim::Order{gun, sim::orders::FireFan{east, sim::Fixed::zero(), sim::UnitId{}, slope}});
    } else {
        battle.enqueue(sim::Order{
            gun, sim::orders::FireTowards{east, sim::Fixed::zero(), sim::UnitId{}, slope}});
    }
    step_seen(battle, eyes);
}

/// The battle from `back` metres south of the gun, a little ahead of it and above, looking north.
[[nodiscard]] inline game::SceneOptions side_view(float ahead, float back, float up, float pitch) {
    game::SceneOptions view;
    view.seed = 42;
    view.radius_tiles = 24;
    view.camera.x = (static_cast<float>(kShotX) * game::kMetresPerTile) + ahead;
    view.camera.z = (static_cast<float>(kShotY) * game::kMetresPerTile) - back;
    view.camera.y = up;
    view.camera.pitch = pitch;
    view.show_ship_gauge = false;
    view.show_ledger = false;
    return view;
}

} // namespace protekt::testing

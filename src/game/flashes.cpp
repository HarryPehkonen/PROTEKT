#include "protekt/game/flashes.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "protekt/game/scene.hpp"
#include "protekt/game/shot_looks.hpp"
#include "protekt/game/vehicle_shape.hpp"

namespace protekt::game {

namespace {

[[nodiscard]] float level_of(sim::Tick at, sim::Tick now, sim::Tick life) noexcept {
    if (now < at || now - at >= life) {
        return 0.0F;
    }
    return 1.0F - (static_cast<float>(now - at) / static_cast<float>(life));
}

struct Barrel {
    float front; ///< along the aim from the unit's centre, where the barrel leaves the turret
    float tip;   ///< along the aim from the unit's centre: the muzzle's far end
    float axis;  ///< metres over the hull's base
};

[[nodiscard]] Barrel barrel_of(sim::UnitKind kind) noexcept {
    if (kind == sim::UnitKind::Tank) {
        return {kTankTurretFront, kTankBarrelTip, kTankBarrelAxisMetres};
    }
    if (kind == sim::UnitKind::HoverTank) {
        return {kHoverTurretFront, kHoverBarrelTip,
                kHoverTurretBase + ((kHoverBarrelBottom + kHoverBarrelTop) * 0.5F)};
    }
    if (sim::is_turret(kind)) {
        return {kTurretGunFront, kTurretBarrelTip, (kTurretBarrelBottom + kTurretBarrelTop) * 0.5F};
    }
    const ShapeExtent extent = shape_extent(kind);
    const float nose = std::max(extent.along_max, 1.0F);
    return {0.0F, nose, extent.up_max * 0.5F};
}

} // namespace

void LightFlashes::muzzle(sim::Tick at, sim::UnitId shooter, sim::Kick kick, sim::WeaponId weapon,
                          float yaw) {
    std::erase_if(muzzles_, [&](const MuzzleEntry& e) {
        return at - e.at >= std::max(kMuzzleFlashTicks, life_of(shape_of(e.look)));
    });
    muzzles_.push_back(MuzzleEntry{at, shooter, kick, sim::weapon_spec(weapon).muzzle, yaw});
}

void LightFlashes::blast(sim::Tick at, std::int32_t tile_x, std::int32_t tile_y) {
    std::erase_if(blasts_, [&](const BlastEntry& e) { return at - e.at >= kBlastFlashTicks; });
    blasts_.push_back(BlastEntry{at, tile_x, tile_y});
}

std::vector<LightFlashes::Muzzle> LightFlashes::muzzles(sim::Tick now) const {
    std::vector<Muzzle> out;
    for (const MuzzleEntry& e : muzzles_) {
        if (const float level = level_of(e.at, now, kMuzzleFlashTicks); level > 0.0F) {
            out.push_back(Muzzle{e.shooter, e.kick, level});
        }
    }
    return out;
}

std::vector<LightFlashes::Blast> LightFlashes::blasts(sim::Tick now) const {
    std::vector<Blast> out;
    for (const BlastEntry& e : blasts_) {
        if (const float level = level_of(e.at, now, kBlastFlashTicks); level > 0.0F) {
            out.push_back(Blast{e.tile_x, e.tile_y, level});
        }
    }
    return out;
}

std::vector<LightFlashes::Flare> LightFlashes::flares(sim::Tick now) const {
    std::vector<Flare> out;
    for (const MuzzleEntry& e : muzzles_) {
        if (now >= e.at && now - e.at < life_of(shape_of(e.look))) {
            out.push_back(Flare{e.shooter, e.look, e.yaw, e.at, now - e.at});
        }
    }
    return out;
}

std::array<float, 3> muzzle_position(const sim::Unit& unit, float ground, float aim_yaw,
                                     float pitch) noexcept {
    constexpr float kOne = static_cast<float>(sim::Fixed::kOne);
    const Barrel barrel = barrel_of(unit.kind);
    // The barrel is raised about its root at the turret's front: past the root it climbs.
    const float run = barrel.tip - barrel.front;
    const float reach = barrel.front + (run * std::cos(pitch));
    return {static_cast<float>(unit.x.raw) / kOne * kMetresPerTile + (std::sin(aim_yaw) * reach),
            ground + barrel.axis + (run * std::sin(pitch)),
            static_cast<float>(unit.y.raw) / kOne * kMetresPerTile + (std::cos(aim_yaw) * reach)};
}

SceneLamp muzzle_lamp(const std::array<float, 3>& at, sim::Kick kick, float level) noexcept {
    const std::size_t k = static_cast<std::size_t>(kick);
    SceneLamp lamp;
    lamp.position = at;
    lamp.colour = kMuzzleFlashLampColour;
    lamp.intensity = kMuzzleFlashIntensity.at(k) * level;
    lamp.radius = kMuzzleFlashRadius.at(k);
    lamp.transient = true;
    return lamp;
}

SceneLamp blast_lamp(const std::array<float, 3>& at, float level) noexcept {
    SceneLamp lamp;
    lamp.position = at;
    lamp.colour = kBlastFlashLampColour;
    lamp.intensity = kBlastFlashIntensity * level;
    lamp.radius = kBlastFlashRadius;
    lamp.transient = true;
    return lamp;
}

} // namespace protekt::game

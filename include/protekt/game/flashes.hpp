#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "protekt/game/scene_data.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::game {

/// G69: THE LIGHT COMES FROM WHERE IT HAPPENED. A shot lights the area round its BARREL, a shell's
/// burst lights the area round its IMPACT -- each a `SceneLamp` in the light list (G52a), made for
/// a few ticks and gone. A look and only a look: the sim never reads one, and no hash sees it.
///
/// HOW LONG THEY LIVE, in sim ticks (30 a second), all of it, and the light is exactly zero from
/// the tick it ends -- a flash never outlives its entry, so nothing here costs a frame afterwards:
///   * a MUZZLE flash: 4 ticks (133 ms). A frame at 20 fps covers 1.5 ticks and one at 10 fps
///   three,
///     so every shot is lit on at least one frame down to 10 fps.
///   * an IMPACT flash: 3 ticks (100 ms) -- shorter, as a flash of that size is, and so much
///     brighter that it reads as the harder light.
/// Both fall linearly from full on the tick they happen to nothing at the end.
inline constexpr sim::Tick kMuzzleFlashTicks = 4;
inline constexpr sim::Tick kBlastFlashTicks = 3;

/// The numbers. Intensity 1 is a surface lit as bright as noon (a headlight is 1.25); radius is
/// metres, beyond which the light is exactly zero. A heavy gun's muzzle is half again the light's.
inline constexpr std::array<float, sim::kKickCount> kMuzzleFlashIntensity{1.4F, 2.2F};
inline constexpr std::array<float, sim::kKickCount> kMuzzleFlashRadius{7.0F, 10.0F};
inline constexpr float kBlastFlashIntensity = 5.0F; ///< over twice a heavy muzzle's
inline constexpr float kBlastFlashRadius = 24.0F;
inline constexpr float kBlastFlashHeightMetres = 1.0F; ///< over the ground at the impact
inline constexpr std::array<float, 3> kMuzzleFlashLampColour{1.0F, 0.85F, 0.55F};
inline constexpr std::array<float, 3> kBlastFlashLampColour{1.0F, 0.70F, 0.35F};

/// The flashes still alight: `muzzle` and `blast` record one (the sim tick it happened on), and
/// `muzzles` / `blasts` give those younger than their life at `now`, each with its `level` (1 on
/// the tick it happened, 0 at its end). Owned by the app, like `ShellBursts`; recording prunes what
/// has run out, so the list is never longer than what is showing.
class LightFlashes {
public:
    struct Muzzle {
        sim::UnitId shooter{};
        sim::Kick kick{};
        float level{};
    };
    struct Blast {
        std::int32_t tile_x{};
        std::int32_t tile_y{};
        float level{};
    };
    /// G201: one shot's flash as it is DRAWN, for as long as its weapon's row gives it something to
    /// show (`MuzzleShape`), which is not how long its lamp burns.
    struct Flare {
        sim::UnitId shooter{};
        sim::MuzzleLook look{};
        float yaw{}; ///< the line it was fired along, in the `Headings` yaw
        sim::Tick at{};
        sim::Tick age{};
    };
    /// `weapon` names the flash that is drawn (none: a lamp and no more); `yaw` is the shot's line.
    void muzzle(sim::Tick at, sim::UnitId shooter, sim::Kick kick, sim::WeaponId weapon = {},
                float yaw = 0.0F);
    void blast(sim::Tick at, std::int32_t tile_x, std::int32_t tile_y);
    [[nodiscard]] std::vector<Muzzle> muzzles(sim::Tick now) const;
    [[nodiscard]] std::vector<Blast> blasts(sim::Tick now) const;
    [[nodiscard]] std::vector<Flare> flares(sim::Tick now) const;

private:
    struct MuzzleEntry {
        sim::Tick at{};
        sim::UnitId shooter{};
        sim::Kick kick{};
        sim::MuzzleLook look{};
        float yaw{};
    };
    struct BlastEntry {
        sim::Tick at{};
        std::int32_t tile_x{};
        std::int32_t tile_y{};
    };
    std::vector<MuzzleEntry> muzzles_;
    std::vector<BlastEntry> blasts_;
};

/// THE BARREL'S END, in world metres: where the drawn gun's muzzle is, for a unit standing on
/// `ground` (metres; the hull's base when it hovers) whose gun points along `aim_yaw` (the
/// `Headings` yaw, 0 is +Y and positive turns toward +X) raised `pitch` radians (the driven gun's
/// elevation; 0 for every other). The reach and height are the SAME constants the barrel is built
/// from (scene.hpp): the tank's, the hover tank's and the turret's. A kind with no named barrel
/// gets its hull's nose at half its height, which is near enough to light the right side of it.
/// NOTE the sim's own shot leaves the unit's CENTRE at `sim::kMuzzleHeight`; this is the drawn
/// barrel, which is what the eye sees the shot come from.
[[nodiscard]] std::array<float, 3> muzzle_position(const sim::Unit& unit, float ground,
                                                   float aim_yaw, float pitch) noexcept;

/// The two lamps. Both are `transient`: the pick gives them their own few places (`lamps.hpp`).
[[nodiscard]] SceneLamp muzzle_lamp(const std::array<float, 3>& at, sim::Kick kick,
                                    float level) noexcept;
[[nodiscard]] SceneLamp blast_lamp(const std::array<float, 3>& at, float level) noexcept;

} // namespace protekt::game

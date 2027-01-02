#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

#include "protekt/game/scene.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

/// G201: WHAT THE THREE NAMES ON A WEAPON'S ROW LOOK LIKE. `sim::WeaponSpec::muzzle`, `trail` and
/// `impact` each pick one row of one of the tables below, and `append_shot_effects` draws the row:
/// every size, colour and time of every shot is a number here and nowhere else. A new weapon names
/// three looks on its row; a new look is a new row here. Nothing in the effect code asks which
/// weapon it is drawing.
///
/// Metres, sim ticks (30 a second) and linear colours. Every number is PROVISIONAL and Harri's to
/// judge by eye.
namespace protekt::game {

using Ink = std::array<float, 3>;

/// WHAT LEAVES THE BARREL: the flash at its end, and the shell itself.
///
/// The FLASH is made of light (`Scene::glows`: the night does not dim it): `rays` flames, each a
/// string of `beads` balls from `half` wide at the muzzle to `half_tip` at `reach` metres along the
/// gun. Flames beside the middle one lean out by up to `spread` (a tangent). All of it shrinks and
/// dims to nothing over `ticks`. A negative `reach` is fire out of the BACK.
struct MuzzleShape {
    sim::Tick ticks{};
    std::size_t rays{};
    std::size_t beads{};
    float reach{};
    float half{};
    float half_tip{};
    float spread{};
    Ink ink{};
    /// The smoke left at the muzzle: grey balls that grow from `smoke_half` and thin away over
    /// `smoke_ticks`, drifting the way the flame points.
    std::size_t smoke{};
    float smoke_half{};
    sim::Tick smoke_ticks{};
    /// The SHELL: a bright box in its side's colour, half as wide and half as long as this.
    float shell_half{};
    float shell_half_length{};
};

inline constexpr Ink kWhiteHot{1.00F, 0.90F, 0.62F};
inline constexpr Ink kFlame{1.00F, 0.55F, 0.16F};
inline constexpr Ink kBouncerGreen{0.45F, 1.00F, 0.15F};

inline constexpr std::array<MuzzleShape, sim::kMuzzleLookCount> kMuzzleShapes{{
    // none
    {0, 0, 0, 0.0F, 0.0F, 0.0F, 0.0F, {}, 0, 0.0F, 0, 0.08F, 0.08F},
    // crack
    {3, 1, 5, 1.6F, 0.36F, 0.12F, 0.0F, kWhiteHot, 0, 0.0F, 0, 0.09F, 0.50F},
    // heavy crack
    {5, 3, 5, 1.8F, 0.46F, 0.16F, 0.9F, kWhiteHot, 0, 0.0F, 0, 0.14F, 0.50F},
    // stutter
    {2, 1, 3, 0.8F, 0.28F, 0.12F, 0.0F, kWhiteHot, 0, 0.0F, 0, 0.06F, 0.30F},
    // thump
    {4, 1, 2, 0.4F, 0.36F, 0.30F, 0.0F, kFlame, 4, 0.40F, 26, 0.17F, 0.17F},
    // backblast
    {6, 1, 7, -2.8F, 0.50F, 0.16F, 0.0F, kFlame, 5, 0.45F, 24, 0.12F, 0.42F},
    // scatter
    {4, 5, 4, 1.7F, 0.32F, 0.14F, 0.7F, kFlame, 2, 0.30F, 14, 0.08F, 0.08F},
    // blaze
    {9, 3, 7, 3.4F, 0.78F, 0.22F, 0.6F, kWhiteHot, 3, 0.60F, 24, 0.22F, 0.50F},
    // pop
    {4, 1, 2, 0.5F, 0.34F, 0.22F, 0.0F, kBouncerGreen, 2, 0.28F, 16, 0.17F, 0.17F},
}};

/// WHAT FOLLOWS THE SHELL, drawn at the places it was: nothing is stored, so the trail goes when
/// the shell does.
struct TrailShape {
    /// Its own colour for the shell, when it has one; else the shell is its side's.
    bool owns_shell{};
    Ink shell{};
    /// Small dim boxes in the side's colour, a tick apart, right behind the shell: whose it is.
    std::size_t marks{};
    /// The puffs: `per_tick` of them for each tick back, from the tick `after`, growing from `half`
    /// to `half_last` and going from `ink` to `ink_last` as they age, `alpha` to nothing.
    std::size_t puffs{};
    std::size_t per_tick{};
    std::size_t after{};
    float half{};
    float half_last{};
    Ink ink{};
    Ink ink_last{};
    float alpha{};
    /// The LIGHT in it, which is what shows at night: the first `hot` places behind the shell, from
    /// the shell itself and `per_tick` to a tick, hold a ball this wide, each fainter than the
    /// last.
    std::size_t hot{};
    float hot_half{};
    Ink hot_ink{};
    /// The corkscrew: puffs stand off the line by up to `wind` metres, turning by `turn` radians a
    /// tick.
    float wind{};
    float turn{};
    /// How much of the colour and the alpha goes as the shell's bounces are spent: 0 is none of it.
    float dulls{};
};

inline constexpr std::array<TrailShape, sim::kTrailLookCount> kTrailShapes{{
    // none
    {},
    // smoke
    {false,
     {},
     3,
     16,
     2,
     4,
     0.15F,
     0.50F,
     {0.80F, 0.80F, 0.80F},
     {0.58F, 0.58F, 0.60F},
     0.60F,
     12,
     0.14F,
     {1.00F, 0.42F, 0.10F},
     0.0F,
     0.0F,
     0.0F},
    // exhaust
    {false,
     {},
     0,
     24,
     3,
     2,
     0.13F,
     0.36F,
     {0.86F, 0.84F, 0.80F},
     {0.56F, 0.56F, 0.58F},
     0.60F,
     12,
     0.26F,
     kFlame,
     0.0F,
     0.0F,
     0.0F},
    // corkscrew
    {false,
     {},
     0,
     30,
     3,
     1,
     0.13F,
     0.30F,
     {0.90F, 0.87F, 0.82F},
     {0.56F, 0.56F, 0.58F},
     0.65F,
     21,
     0.28F,
     kFlame,
     0.50F,
     1.1F,
     0.0F},
    // dulling
    {true,
     kBouncerGreen,
     3,
     16,
     2,
     4,
     0.15F,
     0.34F,
     {0.45F, 0.95F, 0.25F},
     {0.46F, 0.50F, 0.44F},
     0.65F,
     12,
     0.18F,
     kBouncerGreen,
     0.0F,
     0.0F,
     0.85F},
}};

/// WHERE IT LANDS. Each part is over within `ticks`.
struct ImpactShape {
    sim::Tick ticks{};
    /// The BALL OF LIGHT: `core` metres across its half, shrinking to nothing over `core_ticks`.
    float core{};
    sim::Tick core_ticks{};
    Ink core_ink{};
    /// The fireball's puffs: hot, close in, shrinking, and light as the ball is.
    std::size_t flash{};
    sim::Tick flash_ticks{};
    float flash_half{};
    float flash_half_last{};
    /// The cloud: thrown out to `spread` and up to `rise`, growing and thinning over `ticks`.
    std::size_t cloud{};
    float cloud_half{};
    float cloud_half_last{};
    float rise{};
    float spread{};
    Ink cloud_ink{};
    Ink cloud_ink_last{};
    float cloud_alpha{};
    /// The sparks: `spark_speed` out and `spark_lift` up, metres a tick.
    std::size_t sparks{};
    sim::Tick spark_ticks{};
    float spark_half{};
    float spark_speed{};
    float spark_lift{};
};

inline constexpr Ink kDust{0.56F, 0.48F, 0.40F};
inline constexpr Ink kThinGrey{0.42F, 0.40F, 0.38F};

inline constexpr std::array<ImpactShape, sim::kImpactLookCount> kImpactShapes{{
    // none
    {},
    // spark
    {6,    0.30F, 3,  kWhiteHot, 0,    0, 0.0F, 0.0F,  0,     0.0F, 0.0F,
     0.0F, 0.0F,  {}, {},        0.0F, 3, 6,    0.03F, 0.14F, 0.10F},
    // small
    {14,   0.50F, 4,     kWhiteHot, 0,     0, 0.0F, 0.0F,  2,     0.18F, 0.42F,
     0.7F, 0.5F,  kDust, kThinGrey, 0.55F, 5, 12,   0.05F, 0.15F, 0.11F},
    // medium
    {18,   0.75F, 5,     kWhiteHot, 0,     0, 0.0F, 0.0F,  3,     0.24F, 0.60F,
     1.1F, 0.8F,  kDust, kThinGrey, 0.60F, 8, 16,   0.06F, 0.17F, 0.13F},
    // heavy
    {28,   1.40F, 9,     kWhiteHot, 0,     0,  0.0F, 0.0F,  6,     0.34F, 0.95F,
     2.2F, 1.7F,  kDust, kThinGrey, 0.70F, 14, 26,   0.09F, 0.22F, 0.18F},
    // splash: G11's burst, number for number (`kShell...` in scene.hpp), and the light in it
    {kShellBurstTicks,
     1.10F,
     6,
     kFlame,
     kShellFlashPuffs,
     kShellFlashTicks,
     kShellFlashHalfMetres,
     kShellFlashLastHalfMetres,
     kShellCloudPuffs,
     kShellCloudHalfMetres,
     kShellCloudLastHalfMetres,
     kShellCloudRiseMetres,
     kShellCloudSpreadMetres,
     kShellCloudColour,
     kShellCloudLastColour,
     kShellCloudAlpha,
     kShellSparks,
     kShellSparkTicks,
     kShellSparkHalfMetres,
     kShellSparkSpeedMetres,
     kShellSparkLiftMetres},
    // fire
    {36,
     1.50F,
     14,
     kFlame,
     5,
     12,
     0.70F,
     0.45F,
     7,
     0.45F,
     1.05F,
     3.4F,
     1.1F,
     {0.24F, 0.22F, 0.21F},
     {0.30F, 0.30F, 0.31F},
     0.75F,
     10,
     24,
     0.07F,
     0.16F,
     0.20F},
    // spatter
    {9,     0.26F, 4,     kFlame,    0,     0, 0.0F, 0.0F,  1,     0.16F, 0.42F,
     0.25F, 0.7F,  kDust, kThinGrey, 0.50F, 3, 8,    0.04F, 0.24F, 0.05F},
    // flare
    {24,
     0.95F,
     8,
     kBouncerGreen,
     0,
     0,
     0.0F,
     0.0F,
     6,
     0.28F,
     0.70F,
     0.8F,
     1.7F,
     {0.46F, 0.62F, 0.36F},
     {0.42F, 0.46F, 0.40F},
     0.60F,
     6,
     18,
     0.06F,
     0.18F,
     0.12F},
}};

[[nodiscard]] constexpr const MuzzleShape& shape_of(sim::MuzzleLook look) noexcept {
    return kMuzzleShapes.at(static_cast<std::size_t>(look));
}
[[nodiscard]] constexpr const TrailShape& shape_of(sim::TrailLook look) noexcept {
    return kTrailShapes.at(static_cast<std::size_t>(look));
}
[[nodiscard]] constexpr const ImpactShape& shape_of(sim::ImpactLook look) noexcept {
    return kImpactShapes.at(static_cast<std::size_t>(look));
}

/// How long a muzzle has anything to draw: its flash or its smoke, whichever goes last.
[[nodiscard]] constexpr sim::Tick life_of(const MuzzleShape& shape) noexcept {
    return std::max(shape.ticks, shape.smoke_ticks);
}

} // namespace protekt::game

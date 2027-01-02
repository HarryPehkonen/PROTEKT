#include "protekt/game/shot_effects.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "protekt/game/shot_looks.hpp"

// G201: everything here draws a ROW. There is no weapon and no unit kind in this file, and
// `ShotEffects.TheRoutineNamesNoWeapon` reads it to keep it so: a look that the tables cannot say
// is a new column of theirs, not a branch here.

namespace protekt::game {

namespace {

using math::Vec3;

constexpr float kTau = 6.2831853F;
constexpr float kOne = static_cast<float>(sim::Fixed::kOne);

/// A tracer is brighter than anything it flies over: a unit colour is a thing standing on the
/// ground, but a bolt is a few decimetres wide and must not be lost against grass, rock or a
/// side's own tanks. Two hues, so incoming fire and outgoing fire read apart at a glance --
/// a bright cyan for the viewer's side, a bright orange-yellow for the other.
constexpr Vec3 kOwnBoltColour{0.30F, 1.0F, 1.0F};
constexpr Vec3 kHostileBoltColour{1.0F, 0.85F, 0.10F};
/// A resting bouncer's half-width, and that of the boxes that mark a shell's side behind it.
constexpr float kBoltHalfWidthMetres = 0.12F;
constexpr float kShellTrailShade = 0.55F;
/// No ball of a flash is narrower on screen than this many pixels (of a 720-high frame).
constexpr float kFlashFloorPerMetre = kSparkFloorPerMetre * 1.4F;

[[nodiscard]] Vec3 along(const Vec3& from, const Vec3& way, float metres) noexcept {
    return {from[0] + (way[0] * metres), from[1] + (way[1] * metres), from[2] + (way[2] * metres)};
}

[[nodiscard]] Vec3 blend(const Vec3& from, const Vec3& to, float t) noexcept {
    return {std::lerp(from[0], to[0], t), std::lerp(from[1], to[1], t),
            std::lerp(from[2], to[2], t)};
}

[[nodiscard]] float distance(const Vec3& a, const Vec3& b) noexcept {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

/// The three axes of something flying along `way`; level and due north when it is not moving.
[[nodiscard]] math::Basis axes_of(const Vec3& way) noexcept {
    const float flat = std::hypot(way[0], way[2]);
    return math::basis_from(std::atan2(way[0], way[2]), std::atan2(way[1], flat));
}

/// A box about `centre` with the six faces, in the winding, that the scene gives a unit part:
/// `half` across and `half_length` along `axes.forward`. Unlit: it is a tracer.
void emit_shell_box(std::vector<SceneVertex>& out, const Vec3& centre, const math::Basis& axes,
                    float half, float half_length, const Vec3& colour) {
    const auto corner = [&](float side, float up, float ahead) {
        return along(along(along(centre, axes.right, side * half), axes.up, up * half),
                     axes.forward, ahead * half_length);
    };
    const std::array<Vec3, 8> p{corner(-1.0F, -1.0F, -1.0F), corner(1.0F, -1.0F, -1.0F),
                                corner(1.0F, 1.0F, -1.0F),   corner(-1.0F, 1.0F, -1.0F),
                                corner(-1.0F, -1.0F, 1.0F),  corner(1.0F, -1.0F, 1.0F),
                                corner(1.0F, 1.0F, 1.0F),    corner(-1.0F, 1.0F, 1.0F)};
    constexpr std::array<std::array<std::size_t, 4>, 6> kFaces{
        {{0, 1, 2, 3}, {5, 4, 7, 6}, {4, 0, 3, 7}, {1, 5, 6, 2}, {3, 2, 6, 7}, {4, 5, 1, 0}}};
    for (const std::array<std::size_t, 4>& face : kFaces) {
        for (const std::size_t at : {face[0], face[1], face[2], face[0], face[2], face[3]}) {
            SceneVertex v;
            v.position = p.at(at);
            v.colour = colour;
            out.push_back(v);
        }
    }
}

void emit_cube(std::vector<SceneVertex>& out, const Vec3& centre, float half, const Vec3& colour) {
    emit_shell_box(out, centre, math::basis_from(0.0F, 0.0F), half, half, colour);
}

/// One ball, drawn as it is now and never again.
struct Ball {
    Vec3 at{};
    float half{};
    Vec3 ink{};
    float alpha{};
    float roll{};
    float floor_per_metre{};
};

void emit_ball(std::vector<SceneVertex>& out, const Ball& ball, const Vec3& eye) {
    Particle now;
    now.origin = ball.at;
    now.half_from = ball.half;
    now.half_to = ball.half;
    now.colour_from = ball.ink;
    now.colour_to = ball.ink;
    now.alpha_from = ball.alpha;
    now.alpha_to = ball.alpha;
    now.roll = ball.roll;
    now.floor_per_metre = ball.floor_per_metre;
    emit_particle(out, now, 0, eye);
}

// ------------------------------------------------------------------------------ the muzzle

void emit_flare_light(std::vector<SceneVertex>& out, const MuzzleFlare& flare, const Vec3& eye) {
    const MuzzleShape& shape = shape_of(flare.look);
    if (flare.age >= shape.ticks) {
        return;
    }
    const float level = 1.0F - (static_cast<float>(flare.age) / static_cast<float>(shape.ticks));
    const math::Basis gun = math::basis_from(flare.yaw, flare.pitch);
    // Fire out of the back leaves by the back.
    const Vec3& from = shape.reach < 0.0F ? flare.breech : flare.at;
    for (std::size_t ray = 0; ray < shape.rays; ++ray) {
        // -1 to 1 across the fan; a lone flame goes straight on.
        const float lean
            = shape.rays > 1
                  ? ((2.0F * static_cast<float>(ray)) / static_cast<float>(shape.rays - 1)) - 1.0F
                  : 0.0F;
        const Vec3 way = math::normalise(along(gun.forward, gun.right, lean * shape.spread));
        // The flame draws in as it dies, or its shrinking balls would part into a string of dots.
        const float reach
            = shape.reach * (1.0F - (0.35F * std::abs(lean))) * (0.35F + (0.65F * level));
        for (std::size_t bead = 0; bead < shape.beads; ++bead) {
            // Closer together toward the tip, where they are smaller.
            const float left
                = 1.0F - ((static_cast<float>(bead) + 0.25F) / static_cast<float>(shape.beads));
            const float t = 1.0F - (left * left);
            emit_ball(out,
                      Ball{along(from, way, reach * t),
                           std::lerp(shape.half, shape.half_tip, t) * (0.5F + (0.5F * level)),
                           shape.ink, 0.35F + (0.65F * level), static_cast<float>(flare.age),
                           kFlashFloorPerMetre},
                      eye);
        }
    }
}

void emit_flare_smoke(std::vector<SceneVertex>& out, std::uint64_t seed, const MuzzleFlare& flare,
                      const Vec3& eye) {
    const MuzzleShape& shape = shape_of(flare.look);
    const Vec3 forward = math::basis_from(flare.yaw, flare.pitch).forward;
    for (std::uint32_t puff = 0; puff < shape.smoke; ++puff) {
        const float heading = wake_fraction(seed, flare.shot, puff) * kTau;
        const float push = 0.02F + (0.05F * wake_fraction(seed, flare.shot, puff + 32U));
        Particle smoke;
        smoke.origin = along(flare.at, forward, 0.3F);
        smoke.velocity
            = {(forward[0] * push) + (std::cos(heading) * 0.018F), (forward[1] * push) + 0.014F,
               (forward[2] * push) + (std::sin(heading) * 0.018F)};
        smoke.lifetime = shape.smoke_ticks;
        smoke.half_from = shape.smoke_half * 0.5F;
        smoke.half_to = shape.smoke_half * 1.5F;
        smoke.colour_from = {0.80F, 0.79F, 0.77F};
        smoke.colour_to = {0.55F, 0.55F, 0.57F};
        smoke.alpha_from = 0.55F;
        smoke.alpha_to = 0.0F;
        smoke.roll = wake_fraction(seed, flare.shot, puff + 64U) * kTau;
        smoke.roll_rate = puff_roll_rate(seed, flare.shot, puff + 96U);
        emit_particle(out, smoke, flare.age, eye);
    }
}

// ------------------------------------------------------------------------------ the flight

/// Where a shell was: run backwards a tick at a time, in metres.
struct Flight {
    Vec3 at{};
    Vec3 velocity{}; ///< metres a tick
    float fall{};    ///< what gravity takes of the climb every tick
    float up_keep{}; ///< what each bounce kept, zero when its row does not bounce
    float along_keep{};
    std::uint32_t bounces{};
    std::uint32_t ticks{}; ///< how long it had been flying
};

[[nodiscard]] Flight flight_of(const sim::Projectile& bolt) noexcept {
    const sim::BounceSpec& bounce = sim::weapon_spec(bolt.weapon).bounce;
    return Flight{{static_cast<float>(bolt.x.raw) / kOne * kMetresPerTile,
                   static_cast<float>(bolt.z.raw) / kOne * kMetresPerHeightUnit,
                   static_cast<float>(bolt.y.raw) / kOne * kMetresPerTile},
                  {static_cast<float>(bolt.vx.raw) / kOne * kMetresPerTile,
                   static_cast<float>(bolt.vz.raw) / kOne * kMetresPerHeightUnit,
                   static_cast<float>(bolt.vy.raw) / kOne * kMetresPerTile},
                  static_cast<float>(bolt.gravity.raw) / kOne * kMetresPerHeightUnit,
                  static_cast<float>(bounce.up_keep.raw) / kOne,
                  static_cast<float>(bounce.along_keep.raw) / kOne,
                  bolt.bounces,
                  bolt.age};
}

/// A tick earlier: the sim's own step, undone -- and a bounce undone where the shell would
/// otherwise come up out of the ground. Before it was fired it stands at the gun.
void step_back(Flight& flight, std::uint64_t seed) noexcept {
    if (flight.ticks == 0) {
        return;
    }
    --flight.ticks;
    Vec3 before = flight.velocity;
    before[1] += flight.fall;
    Vec3 was = along(flight.at, before, -1.0F);
    if (flight.bounces > 0) {
        const auto ground = [&](const Vec3& p) {
            return ground_metres(seed, p[0] / kMetresPerTile, p[2] / kMetresPerTile);
        };
        if (was[1] < ground(was)) {
            --flight.bounces;
            if (flight.up_keep > 0.0F && flight.along_keep > 0.0F) {
                before
                    = {flight.velocity[0] / flight.along_keep, -flight.velocity[1] / flight.up_keep,
                       flight.velocity[2] / flight.along_keep};
                was = along(flight.at, before, -1.0F);
            }
            was[1] = std::max(was[1], ground(was));
        }
    }
    flight.at = was;
    flight.velocity = before;
}

/// How much of itself a shell still has: 1 as it leaves the gun, 0 once it has spent every bounce
/// its row gives it. 1 for a shell that does not bounce.
[[nodiscard]] float energy_of(const sim::Projectile& bolt) noexcept {
    const std::uint32_t most = sim::weapon_spec(bolt.weapon).bounce.count;
    return most == 0 ? 1.0F
                     : 1.0F
                           - (static_cast<float>(std::min(bolt.bounces, most))
                              / static_cast<float>(most));
}

/// A resting bouncer (M3): a fat core with four spokes turning as it spins, and eight shrapnel
/// chips flying out to the pulse radius over every pulse interval, so the damage reach is on
/// screen.
constexpr Vec3 kShrapnelColour{1.0F, 0.45F, 0.05F};
constexpr float kSpinPerTick = 0.35F;

void emit_resting_bouncer(std::vector<SceneVertex>& out, const sim::Projectile& bolt,
                          const Vec3& at, const Vec3& colour) {
    emit_cube(out, at, kBoltHalfWidthMetres * 2.0F, colour);
    const float spin = static_cast<float>(bolt.rested) * kSpinPerTick;
    for (int spoke = 0; spoke < 4; ++spoke) {
        const float a = spin + (static_cast<float>(spoke) * kTau / 4.0F);
        emit_cube(out, along(at, {std::cos(a), 0.0F, std::sin(a)}, 0.45F), kBoltHalfWidthMetres,
                  colour);
    }
    const float phase = static_cast<float>(bolt.rested % sim::kBouncer.pulse_interval)
                        / static_cast<float>(sim::kBouncer.pulse_interval);
    const float reach
        = static_cast<float>(sim::kBouncer.pulse_radius.raw) / kOne * kMetresPerTile * phase;
    for (int chip = 0; chip < 8; ++chip) {
        const float a = static_cast<float>(chip) * kTau / 8.0F;
        emit_cube(out, along(at, {std::cos(a), 0.0F, std::sin(a)}, reach),
                  kBoltHalfWidthMetres * 1.3F, kShrapnelColour);
    }
}

/// The places the trail's `count` things stand, newest first: `per_tick` to a tick of flight, from
/// the tick `after`. `draw` is given each one's index, its place and how many ticks back it is.
template <typename Draw>
void for_each_place_behind(const sim::Projectile& bolt, std::uint64_t seed, std::size_t count,
                           std::size_t per_tick, std::size_t after, const Draw& draw) {
    Flight here = flight_of(bolt);
    for (std::size_t skipped = 0; skipped < after; ++skipped) {
        step_back(here, seed);
    }
    Flight next = here;
    step_back(next, seed);
    for (std::size_t n = 0; n < count; ++n) {
        const std::size_t within = n % per_tick;
        if (n > 0 && within == 0) {
            here = next;
            step_back(next, seed);
        }
        const std::size_t whole = after + (n / per_tick);
        const float part = static_cast<float>(within) / static_cast<float>(per_tick);
        draw(n, blend(here.at, next.at, part), static_cast<float>(whole) + part);
    }
}

/// What a shell and everything behind it are drawn by.
struct Shot {
    MuzzleShape shell{};
    TrailShape trail{};
    Vec3 side{}; ///< whose it is
    Flight flight{};
    math::Basis axes{};
    float phase{};   ///< where its corkscrew starts
    float spent{};   ///< how far its colour has gone, 0 to 1
    bool trailing{}; ///< near enough for its trail: over ground that is drawn
};

[[nodiscard]] Shot shot_of(const SceneOptions& options, const sim::Projectile& bolt,
                           sim::Tick now) noexcept {
    const sim::WeaponSpec& row = sim::weapon_spec(bolt.weapon);
    const Vec3 eye{options.camera.x, options.camera.y, options.camera.z};
    const std::uint32_t number
        = (bolt.shooter.value * 0x9E3779B1U) ^ static_cast<std::uint32_t>(now - bolt.age);
    Shot shot;
    shot.shell = shape_of(row.muzzle);
    shot.trail = shape_of(row.trail);
    shot.side = bolt.side == options.viewer_side ? kOwnBoltColour : kHostileBoltColour;
    shot.flight = flight_of(bolt);
    shot.axes = axes_of(shot.flight.velocity);
    shot.phase = wake_fraction(options.seed, number, 0U) * kTau;
    shot.spent = shot.trail.dulls * (1.0F - energy_of(bolt));
    shot.trailing = !bolt.resting
                    && distance(shot.flight.at, eye)
                           < static_cast<float>(options.radius_tiles) * kMetresPerTile * 1.5F;
    return shot;
}

/// Off the line of flight, for a trail that winds: a puff keeps the angle it was `born` with, so
/// the trail stands still in the air while the shell flies on.
[[nodiscard]] Vec3 wound(const Shot& shot, const Vec3& place, float born, float back) noexcept {
    const float angle = shot.phase + (shot.trail.turn * born);
    const float off = shot.trail.wind * std::min(1.0F, back * 0.25F);
    return along(along(place, shot.axes.right, std::cos(angle) * off), shot.axes.up,
                 std::sin(angle) * off);
}

void emit_shell(std::vector<SceneVertex>& out, const SceneOptions& options,
                const sim::Projectile& bolt, sim::Tick now) {
    const Shot shot = shot_of(options, bolt, now);
    if (bolt.resting) {
        emit_resting_bouncer(out, bolt, shot.flight.at, shot.side);
        return;
    }
    emit_shell_box(out, shot.flight.at, shot.axes, shot.shell.shell_half,
                   shot.shell.shell_half_length,
                   shot.trail.owns_shell ? shot.trail.shell : shot.side);
}

void emit_trail_smoke(std::vector<SceneVertex>& out, const SceneOptions& options,
                      const sim::Projectile& bolt, sim::Tick now) {
    const Shot shot = shot_of(options, bolt, now);
    const TrailShape& trail = shot.trail;
    if (!shot.trailing || trail.puffs == 0) {
        return;
    }
    const Vec3 eye{options.camera.x, options.camera.y, options.camera.z};
    for_each_place_behind(
        bolt, options.seed, trail.puffs, trail.per_tick, trail.after,
        [&](std::size_t n, const Vec3& place, float back) {
            const float t = static_cast<float>(n) / static_cast<float>(trail.puffs);
            const float born = static_cast<float>(bolt.age) - back;
            Ball puff;
            puff.at = wound(shot, place, born, back);
            puff.half = std::lerp(trail.half, trail.half_last, t);
            puff.ink = blend(blend(trail.ink, trail.ink_last, t), trail.ink_last, shot.spent);
            puff.alpha = trail.alpha * (1.0F - (0.85F * t)) * (1.0F - (0.5F * shot.spent));
            puff.roll = born;
            emit_ball(out, puff, eye);
        });
}

void emit_trail_light(std::vector<SceneVertex>& out, const SceneOptions& options,
                      const sim::Projectile& bolt, sim::Tick now) {
    const Shot shot = shot_of(options, bolt, now);
    const TrailShape& trail = shot.trail;
    if (!shot.trailing || trail.hot == 0) {
        return;
    }
    const Vec3 eye{options.camera.x, options.camera.y, options.camera.z};
    for_each_place_behind(bolt, options.seed, trail.hot, trail.per_tick, 0,
                          [&](std::size_t n, const Vec3& place, float back) {
                              const float t = static_cast<float>(n) / static_cast<float>(trail.hot);
                              const float born = static_cast<float>(bolt.age) - back;
                              Ball flame;
                              flame.at = wound(shot, place, born, back);
                              flame.half = trail.hot_half * (1.0F - (0.6F * t));
                              flame.ink = blend(trail.hot_ink, trail.ink_last, shot.spent);
                              flame.alpha = (1.0F - t) * (1.0F - (0.8F * shot.spent));
                              flame.roll = born;
                              flame.floor_per_metre = kSparkFloorPerMetre;
                              emit_ball(out, flame, eye);
                          });
}

/// The small boxes in its side's colour: whose shell it is.
void emit_trail_marks(std::vector<SceneVertex>& out, const SceneOptions& options,
                      const sim::Projectile& bolt, sim::Tick now) {
    const Shot shot = shot_of(options, bolt, now);
    if (!shot.trailing || shot.trail.marks == 0) {
        return;
    }
    const Vec3 dim = along({}, shot.side, kShellTrailShade);
    for_each_place_behind(
        bolt, options.seed, shot.trail.marks, 1, 1,
        [&](std::size_t n, const Vec3& place, float /*back*/) {
            emit_cube(out, place, kBoltHalfWidthMetres * (0.8F - (0.2F * static_cast<float>(n))),
                      dim);
        });
}

// ------------------------------------------------------------------------------ the burst

[[nodiscard]] bool in_view(const SceneOptions& options, std::int32_t tile_x,
                           std::int32_t tile_y) noexcept {
    const int dx = tile_x - static_cast<int>(std::floor(options.camera.x / kMetresPerTile));
    const int dy = tile_y - static_cast<int>(std::floor(options.camera.z / kMetresPerTile));
    return std::abs(dx) <= options.radius_tiles && std::abs(dy) <= options.radius_tiles;
}

/// Where a burst stands: where the shell was, or the ground at the middle of its tile.
[[nodiscard]] Vec3 foot_of(const ShellBursts::Burst& burst, std::uint64_t seed) noexcept {
    if (burst.placed) {
        return burst.point;
    }
    const float tile_x = static_cast<float>(burst.tile_x) + 0.5F;
    const float tile_y = static_cast<float>(burst.tile_y) + 0.5F;
    return {tile_x * kMetresPerTile, ground_metres(seed, tile_x, tile_y), tile_y * kMetresPerTile};
}

/// G11's burst, by the row: the cloud, then the sparks (`emit_spark_burst`, the wreck blast's own);
/// its fireball is among the lights, below. Every number is hashed from the frame's seed and
/// the burst's own, so a burst is the same picture every frame of its life and two are not copies.
void emit_burst(std::vector<SceneVertex>& out, std::vector<VertexRun>& emissive,
                const SceneOptions& options, const ShellBursts::Burst& burst) {
    const ImpactShape& shape = shape_of(burst.look);
    const Vec3 eye{options.camera.x, options.camera.y, options.camera.z};
    const Vec3 foot = foot_of(burst, options.seed);
    const std::uint32_t owner = burst.owner;
    const auto chance
        = [&](std::uint32_t salt) { return wake_fraction(options.seed, owner, salt); };
    // The cloud: thrown out and up from the crater, growing and thinning for the whole burst.
    const float ticks = static_cast<float>(shape.ticks);
    for (std::uint32_t puff = 0; puff < shape.cloud; ++puff) {
        const float heading = chance(puff + 128U) * kTau;
        const float out_at = 0.3F + (0.7F * chance(puff + 160U));
        const float up_at = 0.5F + (0.5F * chance(puff + 192U));
        const float reach = shape.spread * out_at;
        Particle cloud;
        cloud.origin = {foot[0] + (std::cos(heading) * reach * 0.25F), foot[1] + shape.cloud_half,
                        foot[2] + (std::sin(heading) * reach * 0.25F)};
        cloud.velocity = {std::cos(heading) * reach * 0.75F / ticks, shape.rise * up_at / ticks,
                          std::sin(heading) * reach * 0.75F / ticks};
        cloud.lifetime = shape.ticks;
        cloud.half_from = shape.cloud_half;
        cloud.half_to = shape.cloud_half_last;
        cloud.colour_from = shape.cloud_ink;
        cloud.colour_to = shape.cloud_ink_last;
        cloud.alpha_from = shape.cloud_alpha;
        cloud.alpha_to = 0.0F;
        cloud.roll = chance(puff + 224U) * kTau;
        cloud.roll_rate = puff_roll_rate(options.seed, owner, puff + 256U);
        emit_particle(out, cloud, burst.age, eye);
    }
    if (shape.sparks > 0) {
        emit_spark_burst(out, emissive, options.seed, owner, {foot[0], foot[1] + 0.3F, foot[2]},
                         shape.sparks, shape.spark_speed, shape.spark_lift, shape.spark_ticks,
                         shape.spark_half, burst.age, eye);
    }
}

void emit_burst_light(std::vector<SceneVertex>& out, const SceneOptions& options,
                      const ShellBursts::Burst& burst) {
    const ImpactShape& shape = shape_of(burst.look);
    const Vec3 eye{options.camera.x, options.camera.y, options.camera.z};
    const Vec3 foot = foot_of(burst, options.seed);
    const auto chance
        = [&](std::uint32_t salt) { return wake_fraction(options.seed, burst.owner, salt); };
    // The fireball is light too: shaded, as G11 had it, its puffs went dark with the night.
    for (std::uint32_t puff = 0; puff < shape.flash; ++puff) {
        const float heading = chance(puff) * kTau;
        const float reach = 0.5F * chance(puff + 32U);
        Particle flash;
        flash.origin = {foot[0] + (std::cos(heading) * reach), foot[1] + shape.flash_half,
                        foot[2] + (std::sin(heading) * reach)};
        flash.lifetime = shape.flash_ticks;
        flash.half_from = shape.flash_half;
        flash.half_to = shape.flash_half_last;
        flash.colour_from = kBlastHotColour;
        flash.colour_to = kBlastCoolColour;
        flash.alpha_from = kShellFlashAlpha;
        flash.alpha_to = 0.3F;
        flash.roll = chance(puff + 96U) * kTau;
        emit_particle(out, flash, burst.age, eye);
    }
    if (burst.age >= shape.core_ticks) {
        return;
    }
    const float level
        = 1.0F - (static_cast<float>(burst.age) / static_cast<float>(shape.core_ticks));
    Vec3 at = foot;
    at[1] += shape.core * 0.9F; // on the ground, not half in it
    // A halo and a heart: one ball's own rim is hard to see past when the night is behind it.
    const float half = shape.core * (0.45F + (0.55F * level));
    const float roll = static_cast<float>(burst.age);
    emit_ball(out, Ball{at, half, shape.core_ink, 0.45F * level, roll, kFlashFloorPerMetre}, eye);
    emit_ball(out, Ball{at, half * 0.7F, shape.core_ink, 0.2F + (0.8F * level), roll + 1.0F, 0.0F},
              eye);
}

[[nodiscard]] std::uint32_t mixed(std::uint32_t owner, std::int32_t raw) noexcept {
    return (owner ^ static_cast<std::uint32_t>(raw)) * 0x9E3779B1U;
}

} // namespace

void ShellBursts::keep(const Burst& burst) {
    // What has run out by now is gone for good: the list never grows past what is showing.
    std::erase_if(entries_, [&](const Burst& entry) {
        return burst.at - entry.at >= shape_of(entry.look).ticks;
    });
    entries_.push_back(burst);
}

void ShellBursts::land(sim::Tick landed_at, std::int32_t tile_x, std::int32_t tile_y) {
    Burst burst;
    burst.at = landed_at;
    burst.tile_x = tile_x;
    burst.tile_y = tile_y;
    burst.owner = (static_cast<std::uint32_t>(landed_at) * 0x9E3779B1U)
                  ^ (static_cast<std::uint32_t>(tile_x) * 0x85EBCA77U)
                  ^ (static_cast<std::uint32_t>(tile_y) * 0xC2B2AE3DU);
    keep(burst);
}

void ShellBursts::land(sim::Tick landed_at, const sim::Landing& landing) {
    const sim::ImpactLook look = sim::weapon_spec(landing.weapon).impact;
    if (shape_of(look).ticks == 0) {
        return;
    }
    Burst burst;
    burst.at = landed_at;
    burst.tile_x = landing.tile_x;
    burst.tile_y = landing.tile_y;
    burst.look = look;
    burst.placed = true;
    burst.point = {static_cast<float>(landing.x.raw) / kOne * kMetresPerTile,
                   static_cast<float>(landing.z.raw) / kOne * kMetresPerHeightUnit,
                   static_cast<float>(landing.y.raw) / kOne * kMetresPerTile};
    if (landing.hit) {
        const Vec3 way{static_cast<float>(landing.vx.raw) / kOne * kMetresPerTile,
                       static_cast<float>(landing.vz.raw) / kOne * kMetresPerHeightUnit,
                       static_cast<float>(landing.vy.raw) / kOne * kMetresPerTile};
        burst.point = along(burst.point, axes_of(way).forward, -kBurstStandOffMetres);
    }
    // Two pellets of one shot may land on one tile in one tick: the point tells them apart.
    burst.owner
        = mixed(mixed(mixed(static_cast<std::uint32_t>(landed_at), landing.x.raw), landing.y.raw),
                static_cast<std::int32_t>(landing.shooter.value));
    keep(burst);
}

std::vector<ShellBursts::Burst> ShellBursts::active(sim::Tick now) const {
    std::vector<Burst> showing;
    for (const Burst& entry : entries_) {
        if (now < entry.at || now - entry.at >= shape_of(entry.look).ticks) {
            continue;
        }
        showing.push_back(entry);
        showing.back().age = now - entry.at;
    }
    return showing;
}

void append_shot_effects(Scene& scene, std::vector<VertexRun>& emissive,
                         const SceneOptions& options, const sim::Sim& sim,
                         std::span<const MuzzleFlare> flares) {
    std::vector<SceneVertex>& out = scene.vertices;
    const Vec3 eye{options.camera.x, options.camera.y, options.camera.z};
    const std::vector<ShellBursts::Burst> bursts = options.shell_bursts != nullptr
                                                       ? options.shell_bursts->active(sim.tick())
                                                       : std::vector<ShellBursts::Burst>{};
    for (const sim::Projectile& bolt : sim.projectiles()) {
        emit_shell(out, options, bolt, sim.tick());
    }
    for (const sim::Projectile& bolt : sim.projectiles()) {
        emit_trail_smoke(out, options, bolt, sim.tick());
    }
    for (const MuzzleFlare& flare : flares) {
        emit_flare_smoke(out, options.seed, flare, eye);
    }
    for (const ShellBursts::Burst& burst : bursts) {
        if (in_view(options, burst.tile_x, burst.tile_y)) {
            emit_burst(out, emissive, options, burst);
        }
    }
    // The lights, in one run: the renderer draws them last, unshaded, over everything else.
    const std::size_t lights_first = out.size();
    for (const sim::Projectile& bolt : sim.projectiles()) {
        emit_trail_light(out, options, bolt, sim.tick());
    }
    for (const MuzzleFlare& flare : flares) {
        emit_flare_light(out, flare, eye);
    }
    for (const ShellBursts::Burst& burst : bursts) {
        if (in_view(options, burst.tile_x, burst.tile_y)) {
            emit_burst_light(out, options, burst);
        }
    }
    if (out.size() > lights_first) {
        scene.glows.push_back({lights_first, out.size() - lights_first});
    }
    for (const sim::Projectile& bolt : sim.projectiles()) {
        emit_trail_marks(out, options, bolt, sim.tick());
    }
}

} // namespace protekt::game

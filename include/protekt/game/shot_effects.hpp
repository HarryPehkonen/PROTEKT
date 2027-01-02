#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "protekt/game/scene.hpp"
#include "protekt/math/math.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::game {

/// A run [first, last) of a vertex list.
struct VertexRun {
    std::size_t first{};
    std::size_t last{};
};

/// One muzzle still showing something: where the drawn barrel ends, where it points, and what the
/// weapon's row calls its flash.
struct MuzzleFlare {
    math::Vec3 at{};
    math::Vec3 breech{}; ///< the back of the hull, behind `at`: where a launcher's fire comes out
    float yaw{};         ///< the `Headings` yaw: 0 is +Y and positive turns toward +X
    float pitch{};       ///< radians up
    sim::MuzzleLook look{};
    sim::Tick age{};
    std::uint32_t shot{}; ///< this shot's own number, which its smoke is scattered by
};

/// G201: THE ONE ROUTINE THAT DRAWS A SHOT, from the barrel to the burst: every flare in `flares`,
/// every shell in the air with what follows it, and every burst in `options.shell_bursts`. It reads
/// the three names on the weapon's row and draws those rows of `shot_looks.hpp`; it never asks
/// which weapon it is. Solid things first, then the lights as one `Scene::glows` run. A pure
/// function of the seed, the tick and the shots: nothing is stored, and nothing is allocated for a
/// shot but its vertices.
void append_shot_effects(Scene& scene, std::vector<VertexRun>& emissive,
                         const SceneOptions& options, const sim::Sim& sim,
                         std::span<const MuzzleFlare> flares);

// What the scene's other effects share with it (scene.cpp).

/// A number in [0, 1) hashed from (`seed`, `owner`, `salt`): every scatter of every effect.
[[nodiscard]] float wake_fraction(std::uint64_t seed, std::uint32_t owner,
                                  std::uint32_t salt) noexcept;
/// How fast a puff rolls, radians a tick, either way: a seeded fraction of the most it may.
[[nodiscard]] float puff_roll_rate(std::uint64_t seed, std::uint32_t owner,
                                   std::uint32_t salt) noexcept;
/// A burst of `count` sparks out of `origin`, `age` ticks old, as one emissive run of the list.
void emit_spark_burst(std::vector<SceneVertex>& out, std::vector<VertexRun>& emissive,
                      std::uint64_t seed, std::uint32_t owner, const math::Vec3& origin,
                      std::size_t count, float speed, float lift, sim::Tick lifetime, float half,
                      sim::Tick age, const math::Vec3& eye);

} // namespace protekt::game

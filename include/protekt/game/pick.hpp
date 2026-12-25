#pragma once

#include <array>
#include <cstdint>

#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/sim.hpp"

/// Turning a click into a thing in the world.
///
/// Two questions, and a click answers both: did it land on a unit (a selection), and where on the
/// ground did it land (an order)? The answer is a value, not a side effect, so the whole of it is
/// testable without a window, a cursor or a GPU.
namespace protekt::game {

inline constexpr float kPickMaxDistanceTiles = 200.0F;
inline constexpr float kPickStepTiles = 0.25F;
inline constexpr float kPickUnitRadiusTiles = 0.75F;
/// A Power Lung's pick box (N3), in metres: the crystal's size and a little over (about 1.8 m
/// across, so a half of 1.25 is the crystal and a hand's breadth of margin). It stands 0.5 tile
/// inside its structure's east edge, so a box this wide STANDS PROUD of the structure's own pick
/// box by a quarter metre -- which is what lets a ray that points at the Lung reach it first, from
/// the east, instead of tying with the wall behind it.
inline constexpr float kPickLungHeightMetres = 4.0F;
inline constexpr float kPickLungHalfMetres = 1.25F;

/// HOW TALL A UNIT IS, in metres: the sim's own per-kind height (`sim::body_height_of`, the drawn
/// model's top, guarded against the mesh to half a millimetre by test_vehicle_height.cpp), at 32
/// height units to the metre. Not a second table: a conversion of the one the sim holds, so the
/// cursor, the eye and the volumes a vehicle fits under cannot disagree about a unit's height.
[[nodiscard]] constexpr float body_height_metres(sim::UnitKind kind) noexcept {
    constexpr float kUnitsPerMetre
        = static_cast<float>(sim::kHeightUnitsPerTile) / static_cast<float>(sim::kTileMetres);
    return static_cast<float>(sim::body_height_of(kind).raw) / static_cast<float>(sim::Fixed::kOne)
           / kUnitsPerMetre;
}

/// The LEAST a unit's pick box stands, in metres: the 1.8 m every vehicle's box was before G19.
/// A floor, not a height: a short hull (a 0.96 m bike, a 1.3 m tank) keeps the click margin above
/// its roof it has always had, so nothing that was clickable stops being clickable.
inline constexpr float kPickBoxFloorMetres = 1.8F;

/// How tall a unit's pick box is, in metres: a factory stands taller than a vehicle. The picker's
/// box and `attack_point`'s middle both read this, so they are the same unit's same body.
[[nodiscard]] float unit_box_height_metres(sim::UnitKind kind) noexcept;
/// The same, for THIS unit: a scaled model (`sim::is_scaled_model`: every
/// building, the factory and deployed recycler included, and the wheeled recycler) is drawn
/// `kBuildingModelScale` times its authored size, so its box is that much taller; every other
/// unit reads the kind's own box.
[[nodiscard]] float unit_box_height_metres(const sim::Unit& unit) noexcept;

/// The eyes a frame is drawn through (G157): `viewer_side`'s, or an observer's when `see_all`. The
/// ONE reading of the two fields for "who may be shown": the world, the pick, the radar panel and
/// the map all ask it, so no one of them can forget the observer.
[[nodiscard]] Eyes eyes_of(const SceneOptions& options) noexcept;

/// THE AVAILABILITY RULE (VIS), the one place it lives. A unit is available to the player -- to
/// the pick, the reticle's mark, Space and the attack list -- only if the world view would DRAW it:
/// inside the camera's drawn radius (`options.radius_tiles`, a box about the camera's tile, the one
/// every draw path culls at) AND not hidden by the viewer's radar reach. The scene's draw paths and
/// the interaction both ask these, so they cannot drift apart.
///
/// A HOSTILE that no friendly radar reaches is hidden (G115: the union over the viewer's side, the
/// driven craft's own `viewer_radar_radius` included; with the knowledge model on, `Sight::Seen`);
/// your own side never is,
/// wherever it stands. The boundary is INSIDE (`<=`), in the same float arithmetic as
/// `radar_marks`. With no viewer unit in `options` (an observer frame) there is no radar to be
/// limited by, and nothing is hidden. Pure functions of `(sim, options, unit)`.
[[nodiscard]] bool hidden_by_reach(const sim::Sim& sim, const SceneOptions& options,
                                   const sim::Unit& unit);
/// True when the unit stands outside the meshed box about the camera's tile: no ground under it.
[[nodiscard]] bool outside_drawn_radius(const SceneOptions& options,
                                        const sim::Unit& unit) noexcept;
/// Both conditions: alive is the caller's business, this is only about where the unit stands.
[[nodiscard]] bool available_to_viewer(const sim::Sim& sim, const SceneOptions& options,
                                       const sim::Unit& unit);

struct Pick {
    /// The unit under the cursor, if any. `valid()` is false for a click on the ground or sky.
    sim::UnitId unit{};
    /// The ground tile the ray met, if it met one. -1/-1 when the ray went over the horizon.
    int tile_x{-1};
    int tile_y{-1};
    /// Distance along the ray to what was hit, in tiles. `kPickMaxDistanceTiles` when nothing was.
    float distance_tiles{kPickMaxDistanceTiles};

    [[nodiscard]] bool has_unit() const noexcept { return unit.valid(); }
    [[nodiscard]] bool has_tile() const noexcept { return tile_x >= 0 && tile_y >= 0; }
};

/// The projection the renderer uses, in one place. A world point in METRES relative to the camera.
/// Returns x and y in pixels (y from the top) and `depth` > 0 in front of the camera, or depth <= 0
/// behind it -- callers must check, because a projected "behind" point lands on screen too.
struct Projected {
    float x{};
    float y{};
    float depth{};
};

[[nodiscard]] Projected project(const Camera& camera, Extent extent, float world_x, float world_y,
                                float world_z) noexcept;

/// The world point a pixel looks at, `distance` metres along the ray. The inverse of `project` for
/// that distance: `project(ray_point(camera, e, px, py, d)) == (px, py)`.
struct RayPoint {
    float x{};
    float y{};
    float z{};
};
[[nodiscard]] RayPoint ray_point(const Camera& camera, Extent extent, float screen_x,
                                 float screen_y, float distance_metres) noexcept;

/// What is under the cursor. Units win over ground: a click on a tank is a selection, and the
/// ground behind it is not the player's intent.
///
/// A unit is hit when the click falls inside its projected box -- `kPickUnitRadiusTiles` either
/// side of its centre, the box standing on the tile it occupies -- and it is the nearest such unit
/// in front of the camera. Ties go to the lower unit id, so a click that hits two overlapping boxes
/// always picks the same one.
[[nodiscard]] Pick pick(const sim::Sim& sim, const SceneOptions& options, float screen_x,
                        float screen_y) noexcept;

} // namespace protekt::game

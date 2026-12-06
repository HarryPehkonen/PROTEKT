#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "protekt/game/scene_data.hpp"

namespace protekt::game {

/// G49a: SCENERY -- plants and stones that are DRAWN and nothing else. They are map data
/// (`[[scenery]]` in a map file), not sim entities: the sim never sees one, a unit drives through
/// it, a bolt flies through it, the radar ignores it. What each kind is made of, and how many
/// triangles it costs, is in `docs/SCENERY.md` and beside each builder in `scenery.cpp`.
///
/// G49b: TWO BUSHES, so a map can put cover in front of a vehicle. `Bush` stands above a mortar
/// bike's drawn top, `Thicket` above a tank's (docs/SCENERY.md has the numbers and where they were
/// read). "Hide" is a PICTURE: the camera looks down, so from a low view a bush covers a vehicle
/// behind it, from higher less, from straight above not at all. It is not a mechanic -- no
/// occlusion test, nothing hidden from the sim or the AI, and `blocking` is still not obeyed.
enum class SceneryKind : std::uint8_t { Tree, Rock, Shrub, Grass, Bush, Thicket };

inline constexpr std::size_t kSceneryKindCount = 6;

/// The kind's name in a map file ("tree", "rock", "shrub", "grass", "bush", "thicket").
[[nodiscard]] std::string_view scenery_kind_name(SceneryKind kind) noexcept;
[[nodiscard]] std::optional<SceneryKind> scenery_kind_from_name(std::string_view name) noexcept;

/// WHAT A PLANT WOULD STOP, RESERVED (G49a). A `[[scenery]]` may say `blocking = "vehicles,bolts"`;
/// the file reader PARSES it and the document STORES it, and NOTHING OBEYS IT: no unit, bolt or
/// radar reads it yet. A later slice will. The bits are the ones that slice will test.
inline constexpr std::uint8_t kBlockVehicles = 1U;
inline constexpr std::uint8_t kBlockBolts = 2U;
inline constexpr std::uint8_t kBlockRadar = 4U;

/// The canonical text of a blocking set: "none", or the names in the order vehicles, bolts, radar
/// joined by commas ("vehicles,bolts"). Bits above the three are ignored.
[[nodiscard]] std::string scenery_blocking_text(std::uint8_t blocking);
/// The inverse: "none", or one to three of the names joined by commas, in any order, each at most
/// once. False (and `blocking` untouched) for anything else.
[[nodiscard]] bool parse_scenery_blocking(std::string_view text, std::uint8_t& blocking);

/// One plant as the scene is told of it: a kind on a TILE of the map, optionally turned quarter
/// turns (`turned` 0..3). Where inside the tile it stands, how big it is and its other turn are a
/// pure function of the tile (`scenery_pose`), so a map reads the same on every machine.
struct SceneryPlant {
    SceneryKind kind{SceneryKind::Tree};
    int x{};
    int y{};
    int turned{};
};

/// A plant's pose: its foot in TILE units (the tile's middle, moved by up to 0.35 of a tile each
/// way), the turn about the up axis in radians and the size multiplier. Pure in the plant.
struct SceneryPose {
    float tile_x{};
    float tile_y{};
    float yaw{};
    float scale{1.0F};
};
[[nodiscard]] SceneryPose scenery_pose(const SceneryPlant& plant) noexcept;

/// The kind's mesh in MODEL space (metres, foot at the origin, y up), flat-shaded with its normals
/// and vertex colours. Built once on first use and kept: the span stays valid for the process.
[[nodiscard]] std::span<const SceneVertex> scenery_mesh(SceneryKind kind);

/// The kind's triangle count.
[[nodiscard]] std::size_t scenery_triangles(SceneryKind kind);

} // namespace protekt::game

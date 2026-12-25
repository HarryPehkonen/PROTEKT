#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/map_file.hpp"

namespace protekt::app {

/// THE EDIT OPERATIONS (G21): what the edit mode does to a map, as functions of the DOCUMENT -- the
/// very `MapDoc` the reader makes and the writer writes -- so every edit is testable on the data,
/// with no picture, and a saved edit is a document the round trip already holds (`save_map_text`).
///
/// THE CORNER CONVENTION (G7). `MapDoc::heights` is a raster of tile heights, and the drawn ground
/// and the sim both put tile (x, y)'s height at the lattice CORNER (x, y) (`sim::face_triangles`,
/// `game::ground_metres`). So a height edit names CORNERS: corner (x, y) is `heights[index(x, y)]`,
/// and the four corners of tile (x, y) are (x, y), (x+1, y), (x, y+1), (x+1, y+1).
///
/// HEIGHT UNITS: 64 to a 2 m tile, 32 to a metre (`world::kHeightUnitsPerTile`). Every height an
/// edit writes is clamped to the file's own range, `world::kMinHeight`..`world::kMaxHeight`.

/// ONE CLICK of RAISE or LOWER moves the brush's centre corner by 8 height units, a quarter of a
/// metre; with Shift held it is the COARSE step, 32 (one metre); with Ctrl it is the FINE step, 1.
/// The steepest climbable grade is 3 in 5 (`sim::kSteepestGradeRise`), 38 units across a tile, so
/// one plain click never makes a cliff of a slope that was not one.
inline constexpr int kEditStep = 8;
inline constexpr int kEditStepCoarse = 32;
inline constexpr int kEditStepFine = 1;

/// THE BRUSH'S RADIUS, in corners (= tiles, 2 m each): 0 is the one corner under the crosshair, 8
/// a disc 17 corners (34 m) across. 2 to start, a 5-corner (10 m) pad. `[` and `]` step it by one.
inline constexpr int kBrushRadiusMin = 0;
inline constexpr int kBrushRadiusMax = 8;
inline constexpr int kBrushRadiusDefault = 2;

struct Corner {
    int x{};
    int y{};
    bool operator==(const Corner&) const = default;
};

/// The corners a brush of `radius` centred on corner (`cx`, `cy`) covers: every corner on the map
/// whose squared distance from the centre is at most radius * (radius + 1) -- a disc that is the
/// one corner at 0, a 3 x 3 square at 1, and rounds off from 2 up. Row-major order. A centre off
/// the map still covers the corners of the disc that are on it.
[[nodiscard]] std::vector<Corner> brush_corners(const MapDoc& map, int cx, int cy, int radius);

/// RAISE (a positive `step`) or LOWER (a negative one) the ground under a brush, WITH A FALLOFF so
/// that repeated clicks build a hill and not a cylinder: a corner at squared distance d2 from the
/// centre moves by step * ((r+1)^2 - d2) / (r+1)^2, rounded AWAY from zero -- the centre by the
/// whole step, every corner the brush covers by at least one unit. Returns how many corners changed
/// (fewer than the brush covers only where the file's height range stopped one). Nothing outside
/// the brush, and nothing but `heights`, is touched.
int raise_ground(MapDoc& map, int cx, int cy, int radius, int step);

/// THE FLATTEN BRUSH, the answer to level ground: every corner under the brush is SET to `height`
/// (clamped to the file's range), no falloff -- a pad, a road or a plateau in one click, with a
/// crisp edge. Returns how many corners changed. Nothing outside the brush is touched.
int flatten_ground(MapDoc& map, int cx, int cy, int radius, int height);

/// THE SMOOTHING BRUSH (G74): takes the edge off ground, so the shoulder of a flat pad is a slope a
/// vehicle can drive up from either side. ONE PASS moves each corner under the brush part of the
/// way toward the mean of its neighbourhood (a (2m+1)^2 box, m = `smooth_window(radius)`, read from
/// the heights as they were before the pass; off the map reads the edge), and:
///   - A FALLOFF, so the brush leaves no new edge where it ends: the weight is the raise brush's
///     own, ((r+1)^2 - d2) over (r+1)^2, SQUARED -- 1 at the centre, 0 in value AND slope at
///     distance r+1 -- and a corner of the disc's rim moves by a rounding error. A hard-edged blur
///     would trade one seam for another at its rim.
///   - A FLOOR, so repeated passes converge and do not level: where the ground's curvature (second
///     difference, per tile^2) is under `kSmoothFloor` the corner is left alone, and above it the
///     corner moves only by the part beyond. A gentle hill is never touched; a step melts to the
///     steepest ramp the floor allows and then STOPS (a pass returns 0).
///   - Half the way to the mean at the centre, per pass.
///   - NOT WORSE: a tile that was drivable (`sim::drivable`, every one of eight headings) and would
///     become a wall keeps its corners' old heights. A tile that was already a wall may change.
/// The footprint is the disc `brush_corners` gives and never grows. Returns how many corners
/// changed. Nothing outside the brush, and nothing but `heights`, is touched.
int smooth_ground(MapDoc& map, int cx, int cy, int radius);

/// How far a pass looks for its mean, in corners either way: a wider brush averages over a wider
/// box, so strength scales with the brush -- `max(1, (radius + 1) / 2)`.
[[nodiscard]] int smooth_window(int radius) noexcept;

/// The curvature (second difference, height units per tile^2) the brush leaves alone: ground that
/// bends less than this is "gently curved" and is never levelled. A step melts to a ramp whose peak
/// slope is about sqrt(2 * floor * rise) a tile.
inline constexpr int kSmoothFloor = 2;

/// THE GROUND-TYPE BRUSH (G44): every TILE under the brush is SET to `kind` (flat, rough, ridge or
/// crater -- the letters `[terrain]` already holds), no falloff and no touch of any height. The
/// terrain raster has one letter per tile and the tile's index is the corner's, so the brush is the
/// very disc `brush_corners` gives, centred on the tile under the crosshair. Returns how many tiles
/// changed (0 when they already were `kind`). Nothing but `terrain` is touched.
int paint_terrain(MapDoc& map, int cx, int cy, int radius, world::Terrain kind);

/// The height at corner (x, y); 0 off the map (the world's edge, `world::MapGround`).
[[nodiscard]] int corner_height(const MapDoc& map, int x, int y);

/// THE PLACEMENTS, written the way the file already says them. Each returns the empty string when
/// it changed the document, or the reason it refused -- and a refused placement changes nothing.
///
/// A SPAWN is a side's base (the FIRST `[[spawn]]` of each side is the one the battle uses,
/// `map_scenario_data`), so placing one MOVES the side's first spawn to the tile, or adds it when
/// the side has none. `side` is "player" or "enemy". Refused off the map or on a `[solid]` tile.
[[nodiscard]] std::string place_spawn(MapDoc& map, std::string_view side, int x, int y);

/// A POOL on tile (x, y), appended last as the file keeps them. Refused off the map, on a `[solid]`
/// tile, and on a tile that already has one (the reader refuses both of those too).
[[nodiscard]] std::string add_pool(MapDoc& map, int x, int y);

/// Takes the pool off tile (x, y). Refused when there is none there.
[[nodiscard]] std::string remove_pool(MapDoc& map, int x, int y);

/// THE SCENERY BRUSH (G49b). A plant is DRAWN AND NOTHING ELSE, so it may stand on any tile, solid
/// or not, and these refuse only what is pointless. Adds a plant of `kind` on tile (x, y), appended
/// last as the file keeps them (turned 0; the plant's own turn and place come from the tile).
/// Refused off the map, and on a tile that ALREADY HOLDS a plant of that kind -- the pose is a pure
/// function of the tile, so a second one would be drawn on top of the first: this is what keeps a
/// held brush from laying one per frame. Returns the empty string when it changed the document,
/// else why not.
[[nodiscard]] std::string add_scenery(MapDoc& map, game::SceneryKind kind, int x, int y);

/// ERASES: takes EVERY plant off tile (x, y), whatever its kind, and returns how many went (0: the
/// document is untouched).
int remove_scenery(MapDoc& map, int x, int y);

/// G129: THE PLANT BRUSH WITH WIDTH. Stands a plant of `kind` on EVERY tile within the brush disc
/// (`brush_corners`: the very disc the ground, flatten and paint tools read, so one radius means
/// one thing) centred on tile (cx, cy), row-major, appended in that order -- the same click on the
/// same map gives the same file. A tile that ALREADY CARRIES A PLANT (of any kind) is left as it
/// is, so a plant is never doubled; off-map tiles are not in the disc. Returns how many were added.
int add_scenery_brush(MapDoc& map, game::SceneryKind kind, int cx, int cy, int radius);

/// THE PLANT DRIP (G160). Harri: "the drip sounds good. Let's just go with 0.25 in a 5x5, and more
/// frequently in a bigger brush". A held plant brush stands ONE plant at a time, one each
/// `plant_drip_seconds(radius)`: `kPlantDripSeconds` in a brush `kPlantDripWidth` tiles wide, and
/// the rate grows with the brush's WIDTH (2 * radius + 1), so a brush twice as wide plants twice as
/// often. Turn `kPlantDripSeconds` to make every brush quicker or slower.
inline constexpr float kPlantDripSeconds = 0.25F;
inline constexpr int kPlantDripWidth = 5;
[[nodiscard]] float plant_drip_seconds(int radius) noexcept;

/// ONE GESTURE'S ORDER: the brush's disc (`brush_corners`), as offsets from its centre tile, each
/// once, SHUFFLED by `seed`. The drip goes round it from `next`; being offsets, it holds good
/// wherever the brush is dragged.
struct PlantDrip {
    int radius{};
    std::vector<Corner> order{};
    std::size_t next{};
};
[[nodiscard]] PlantDrip plant_drip(int radius, std::uint64_t seed);

/// Stands ONE plant of `kind` on the drip's next tile, about centre tile (cx, cy), that is on the
/// map and carries no plant of any kind, and moves the drip on past it. False, and nothing changed,
/// when the disc has no such tile: it is full.
bool drip_scenery(MapDoc& map, game::SceneryKind kind, PlantDrip& drip, int cx, int cy);

/// G129: ERASES every plant on every tile within the same disc; returns how many plants went.
int remove_scenery_brush(MapDoc& map, int cx, int cy, int radius);

/// Whether tile (x, y) holds a plant of `kind`.
[[nodiscard]] bool has_scenery(const MapDoc& map, game::SceneryKind kind, int x, int y);

} // namespace protekt::app

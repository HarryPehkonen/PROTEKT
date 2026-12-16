#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/game/climate.hpp"
#include "protekt/game/scenery.hpp"
#include "protekt/game/time_of_day.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/volume.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace protekt::app {

/// A MAP IS A DOCUMENT (M6). The file is a small strict subset of TOML: a header that names the map
/// and where it came from, and RASTERS that a person can read and edit in a text editor.
///
///   [map]                 name = "...", seed = N, width = W, height = H   (W, H in 2..256, the
///   world's side)
///                         climate = "temperate" | "sand" | "ice" | "regolith"   (optional)
///                         time_of_day = "dawn" | "morning" | "noon" | "afternoon" | "dusk" |
///                         "night"   (optional, G50: WHEN the map is lit -- a look, never a rule;
///                         absent is "noon", the picture every map had; written only when not noon)
///                         day_length_minutes = 0..1440   (optional, G50: 0, the default, never
///                         moves the time; N is a full day in N game minutes; written only when not
///                         0)
///   [terrain]  rows = """  H rows of W letters: f flat, r rough, R ridge, c crater
///   [height]   rows = """  H rows of W integers (-512..512), each right-aligned in a 4-wide column
///   [solid]    rows = """  H rows of W letters: # impassable tile, . open  (the WORLD frame)
///   [[spawn]]   side = "player" | "enemy", x, y
///   [[place]]   name = "...", x, y, w, h        (a named rectangle: "the ambush", "the ramp")
///   [[volume]]  x, y, turned, base, top, mask = """ rows of #, . and 0-9 """  (one solid thing:
///               an extent in its OWN frame set down on the world at (x, y), and the heights it
///               occupies; the very `sim::PlacedVolume`, and a building's mask is the same letters)
///   [[pool]]    x, y        (a BIOMETAL POOL, G20: the very `sim::Pool`, one tile. A map
///               that names any pool has exactly those and no others; a map that says NOTHING
///               about pools keeps the pools the seed lays, as every map did before. Two pools on
///               one tile, or a pool on a `[solid]` tile, is refused.)
///   pools = "none"   in [map], optional (G29): the map says it has NO pools, and plays with none.
///               It is a header key because an empty list cannot be written as a table, and a
///               key beside `climate` is where the map's own facts live; absent files are
///               unchanged. "none" is the only value; with a [[pool]] it is a contradiction and
///               the file is refused.
///   [[scenery]] kind = "tree" | "rock" | "shrub" | "grass" | "bush" | "thicket", x, y   (G49a: a
///   PLANT OR STONE, drawn
///               and NOTHING ELSE. x, y is a tile of the map; where in the tile it stands, its size
///               and its turn come from the tile (`game::scenery_pose`), so a map reads the same
///               everywhere. Optional `turned` = 0..3 adds quarter turns to that. Scenery is not
///               a sim entity: a unit drives through it, a bolt flies through it, the radar and the
///               sim's hash never see it; it may stand on any tile, solid or not, and any number
///               may share one. A kind that is not one of the six is refused by name. (G49b: a
///               "bush" stands over a mortar bike's drawn top and a "thicket" over a tank's -- a
///               PICTURE of cover from a low camera, not a mechanic.)
///               Optional `blocking` = "none" (the default) or any of "vehicles", "bolts",
///               "radar" joined by commas ("vehicles,bolts"): what the plant WOULD stop. **IT IS
///               PARSED AND STORED AND NOT YET OBEYED** -- a loaded map with blocking = "vehicles"
///               blocks NOTHING today; the field is reserved so the format needs no second
///               revision when a later slice makes it mean something. Written only when it is not
///               "none", and `turned` only when it is not 0.)
///
/// THE ROUND TRIP (G20). `write_map(parse_map(text).map) == text` for every file in CANONICAL
/// FORM, which is what `write_map` itself writes, and the shipped Proving Ground is in it. The
/// canonical form is a fixed choice of every freedom the reader allows:
///   - the comment lines before `[map]` are the document's `preamble`, kept verbatim; one
///     blank line then separates every table from the one before it;
///   - tables in a fixed order -- [map] [terrain] [height] [solid], then every [[spawn]],
///     [[place]], [[volume]], [[pool]] and [[scenery]] in the order the file gave them (pools
///     then scenery LAST, so a pool or a plant appended by hand to the end of a file is already
///     canonical); keys in the order this
///     comment lists them, written `key = value`; `climate` always written; `time_of_day` and
///     `day_length_minutes` only when not noon / 0;
///   - integers in plain decimal; a height right-aligned in a 4-wide column, one space between;
///   - strings in double quotes, `"` and `\` escaped with a backslash and nothing else;
///   - a mask of `#` and `.` alone is written in those; a mask with a digit is written in digits,
///     `#` as `9` and an open tile as `.` (the all-open digit mask writes its first tile `0`).
/// A file NOT in canonical form reads to the same document and is written back in canonical form:
/// its MEANING survives, its spelling does not. The one thing the document cannot hold is a comment
/// after `[map]`; the reader keeps the first such line (`MapParse::lost_comment_line`), so a saver
/// can refuse rather than drop it.
///
/// THE MASK'S LETTERS (G15). `#` is a tile solid from `base` to `top`; `.` is open. A DIGIT `d` is
/// a tile solid from `base` to base + d * (top - base) / 9 (`digit_top`): `9` is the whole `top`,
/// exactly as `#` is, `1` a ninth of the way up, and `0` is open, exactly as `.` is. So a shape
/// whose height changes from tile to tile is one volume:
///
///     999999        base = 0, top = 64: a full-height V, seen from above
///     .9999.
///     ..99..
///
/// Every tile shares the volume's `base`; to make a shape wider at the top than at the bottom (his
/// upside-down pyramid), stack several `[[volume]]`s, each with its own base. A map may have any
/// number of them. Heights are height units above the ground under the tile's middle, 32 to a
/// metre. A unit on the ground occupies the heights from its ride height (8) to its head, 8 plus
/// ITS OWN body height (`sim::body_height_of`, G16: its drawn height -- 35.2 for a bike or an APC,
/// 41.6 for a tank, 80 for the recycler): a volume stops it where the two overlap
/// (`sim::volume_stops`), so a tile whose top is 8 or less is driven over by everything, and a
/// volume whose base is at or above a vehicle's head is driven under by that vehicle. A slab with
/// its base at 46 lets a bike under and stops a tank; one at 88 or more lets every vehicle under.
///
/// Rasters are plain text so a diff of two maps shows exactly which tiles moved. `seed` records
/// where a generated map came from, and survives hand edits, which never touch it.
struct MapSpawn {
    std::string side{}; ///< "player" or "enemy"
    int x{};
    int y{};
    bool operator==(const MapSpawn&) const = default;
};

struct MapPlace {
    std::string name{};
    int x{};
    int y{};
    int w{};
    int h{};
    bool operator==(const MapPlace&) const = default;
};

struct MapVolume {
    int x{};
    int y{};
    bool turned{};
    int base{}; ///< height units above the local ground
    int top{};
    int mask_width{};
    int mask_height{};
    std::uint64_t mask_bits{}; ///< row-major, bit `ly * width + lx`, as `sim::SolidMask`
    /// EMPTY for a mask of `#` and `.` only -- the old form, every solid tile the whole height.
    /// For a mask with a digit in it, one level per tile in `mask_bits` order: 0 open, 1..9 the
    /// digit, `#` stored as 9 (`kMaskFullLevel`); `mask_bits` is then the tiles above 0.
    std::vector<std::uint8_t> levels{};
    bool operator==(const MapVolume&) const = default;
};

/// A PLANT OR STONE (G49a), the document's side of `game::SceneryPlant`: drawn, never obeyed.
struct MapScenery {
    game::SceneryKind kind{game::SceneryKind::Tree};
    int x{};
    int y{};
    int turned{}; ///< quarter turns, 0..3
    /// RESERVED: what this would stop (`game::kBlockVehicles` | `kBlockBolts` | `kBlockRadar`).
    /// Parsed, stored and written back; read by NOTHING.
    std::uint8_t blocking{0};
    bool operator==(const MapScenery&) const = default;
};

/// The digit that means the whole height: `#` in a digit mask is stored as it.
inline constexpr int kMaskFullLevel = 9;

/// THE DIGIT RULE (G15): the top of a tile written as digit `level` in a volume from `base` to
/// `top` (whole height units): base + level * (top - base) / 9, in Q16.16 raw, the division
/// rounding down. Exact for every digit when top - base is a multiple of 9; `9` is `top` always.
[[nodiscard]] constexpr sim::Fixed digit_top(int base, int top, int level) noexcept {
    const std::int64_t raw
        = static_cast<std::int64_t>(base) * sim::Fixed::kOne
          + static_cast<std::int64_t>(level) * (top - base) * sim::Fixed::kOne / kMaskFullLevel;
    return sim::Fixed::from_raw(static_cast<std::int32_t>(raw));
}

struct MapDoc {
    std::string name{};
    std::uint64_t seed{};
    int width{};
    int height{};
    /// The map's climate: a look (ground, sky, fog), never a rule. Absent from the header means
    /// Temperate, the look every map had before climates existed; a value that is not a climate is
    /// refused by name.
    game::Climate climate{game::Climate::Temperate};
    /// G50: when in its day the map is lit, and how long a full day takes (0 = the clock never
    /// runs). A look, never a rule. Absent from the header means Noon and 0, the picture every map
    /// had before there was a time of day; a name that is not a preset is refused by name.
    game::TimeOfDay time_of_day{game::TimeOfDay::Noon};
    int day_length_minutes{0};
    std::vector<world::Terrain> terrain{}; ///< width * height, row-major
    std::vector<int> heights{};            ///< width * height, row-major
    std::vector<std::uint8_t> solid{};     ///< width * height, 1 = impassable
    std::vector<MapSpawn> spawns{};
    std::vector<MapPlace> places{};
    std::vector<MapVolume> volumes{};
    /// THE MAP'S OWN BIOMETAL POOLS (G20), in file order. Empty AND `no_pools` unset is "the seed
    /// lays them", exactly as before pools could be written down: the map SAYS NOTHING.
    std::vector<sim::Pool> pools{};
    /// THE MAP SAYS NONE (G29: "Some maps should not have any"). Absence is not emptiness: with
    /// this set the map has no pools and the seed lays none. Written as `pools = "none"` in
    /// `[map]`; never set together with a pool (the reader refuses the file, `add_pool` unsets it,
    /// and `remove_pool` sets it when it takes off the last one).
    bool no_pools{false};
    /// THE MAP'S SCENERY (G49a), in file order: plants and stones that are drawn and do nothing.
    std::vector<MapScenery> scenery{};
    /// The comment lines the file opens with, before `[map]`, each with its newline, verbatim --
    /// what makes a hand-written header survive a save. Empty writes no header comment at all.
    std::string preamble{};
    bool operator==(const MapDoc&) const = default;

    [[nodiscard]] std::size_t index(int x, int y) const {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(width)
               + static_cast<std::size_t>(x);
    }
};

inline constexpr int kMapMinSide = 2;
/// The largest map is the world the game plays (G43): the sim's own constant, so the two cannot
/// drift.
inline constexpr int kMapMaxSide = sim::kMapTiles;
/// What `protekt-map gen` writes with no `--size`: the whole world, the same one `protekt-game
/// --seed N` plays.
inline constexpr int kDefaultMapSide = sim::kMapTiles;

/// The map a seed makes: the seed's world from tile (0, 0), cropped to `size` x `size` (clamped to
/// 2..kMapMaxSide). At the whole world the two spawns are the very bases the seed's own game
/// plays (`Scenario::bases`), so `--seed N` and `gen --seed N` + `--mapfile` are one game; a map
/// too small to hold both bases takes the first and last spawnable tiles of chunk (0, 0). A pure
/// function of its arguments; the seed is recorded in the document.
[[nodiscard]] MapDoc generate_map(std::uint64_t seed, int size);

/// The document as text. A pure function of the document: two writes are byte-identical.
[[nodiscard]] std::string write_map(const MapDoc& map);

struct MapParse {
    MapDoc map{};
    std::string error{}; ///< "line N: ..." when not ok
    bool ok{false};
    /// The first comment line after `[map]`, which the document cannot hold and a write would drop;
    /// 0 when there is none. A save refuses a file with one (`save_map_text`).
    int lost_comment_line{0};
};

/// Reads a map from text. Strict: anything it does not understand is refused with its line.
[[nodiscard]] MapParse parse_map(std::string_view text);
[[nodiscard]] MapParse load_map_file(const std::filesystem::path& path);

/// THE SAVE (G20): the text `parsed` is written back as, or a refusal. Refused, with the line, when
/// the file had a comment after `[map]` (`lost_comment_line`) -- a save never quietly loses what a
/// person wrote -- and refused when the text would not read back as the very same document (which
/// is a bug in the writer, and is checked rather than trusted). Otherwise `ok` and `text` is
/// `write_map(parsed.map)`: the loaded bytes when they were in canonical form.
struct MapSave {
    std::string text{};
    std::string error{};
    bool ok{false};
};
[[nodiscard]] MapSave save_map_text(const MapParse& parsed);

/// THE SAVE TO A FILE (G21), the one place a map is written to disk: `save_map_text(parsed)` and,
/// only when that is ok, its text written over `path` WHOLE -- a temporary beside it, then a
/// rename, so a save that fails part-way never leaves half a map where the map was. `protekt-map
/// save` and the edit mode both write through this, so there is one writer and one set of
/// refusals. On a refusal or a failed write nothing at `path` changes and `error` says why.
[[nodiscard]] MapSave save_map_file(const MapParse& parsed, const std::filesystem::path& path);

/// The map's scenery as the scene is told of it (`SceneOptions::scenery`), in file order.
[[nodiscard]] std::vector<game::SceneryPlant> scenery_plants(const MapDoc& map);

/// The map's volumes as the sim's own world-anchored volumes (`Scenario::volumes`).
[[nodiscard]] std::vector<sim::PlacedVolume> placed_volumes(const MapDoc& map);

/// THE MAP AS THE GROUND A BATTLE IS PLAYED ON: its terrain, heights and solid mask, as the
/// `world::MapGround` the sim and the renderer read (`world::ScopedGround`). Tile (x, y) of the
/// file is world tile (x, y); outside the file the world is impassable.
[[nodiscard]] world::MapGround map_ground(const MapDoc& map);

/// G93: the base each side plays from AS THE MAP NAMES IT -- the first "player" and the first
/// "enemy" `[[spawn]]` -- [0] the human side's, [1] the alien side's. A side the map gives no spawn
/// has none here (the battle would use the seed's draw, which the map cannot know), and the map
/// editor shows nothing for it rather than a wrong number. `map_scenario_data` reads THIS.
[[nodiscard]] std::array<std::optional<sim::BaseTile>, 2> map_bases(const MapDoc& map);

/// `base` with the map's own wiring set on it: the first "player" and the first "enemy" `[[spawn]]`
/// become the two bases (a side with none keeps the seed's draw), and the volumes and the pools are
/// handed to the sim (a map with no `[[pool]]` leaves `base.pools` as it was, so the seed lays
/// them). Later spawns and the named places are read by the parser and used by nothing here.
[[nodiscard]] sim::ScenarioData map_scenario_data(const MapDoc& map, sim::ScenarioData base);

/// Pixels per tile in a `draw_map` image.
inline constexpr int kMapDrawScale = 8;

/// Renders the map to a PNG of (width * kMapDrawScale) x (height * kMapDrawScale): ground shaded
/// by height, impassable ground (`[solid]`, a volume that refuses a unit on the ground) hatched
/// dark red, a volume a grounded unit passes (a slab overhead, a low lip) shaded with a thin red
/// line, craters blue-black, cliff edges (a rise too steep to climb) outlined, named places boxed,
/// spawns as a green (player) or red (enemy) disc, and a pool as a white ring -- the in-game map's
/// and the radar's own mark for one. The bytes are a pure function of the map.
[[nodiscard]] bool draw_map(const MapDoc& map, const std::filesystem::path& path);

} // namespace protekt::app

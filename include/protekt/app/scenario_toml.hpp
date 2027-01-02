#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/sim/scenario.hpp"

namespace protekt::app {

/// The outcome of reading a scenario: the data when `ok`, otherwise `error` says why, in the form
/// "line N: ..." (a whole-file fault names the bound instead of a line).
struct ScenarioParse {
    sim::ScenarioData data{};
    std::string error{};
    bool ok{false};
};

/// Reads a scenario from TOML text. This is a small, STRICT SUBSET of TOML, not a TOML parser:
///
///   * `#` comments and blank lines, anywhere;
///   * the table header `[[group]]`, repeated once per group; groups spawn in the order
///   written;
///   * G99: or, INSTEAD, `[[human.group]]` and `[[alien.group]]` (the same keys, each side its own
///     list, offsets measured from that side's own base and NOT mirrored); a file writes one
///     spelling, never both (refused, naming both lines), and each side needs a group of its own;
///   * G99: `player = true` marks the unit the human drives -- at most one a side, `count` left out
///     means 1 (a seat of more is refused), a kind `sim::can_seat` allows (any that can move; no
///     building), and not a tank group a side's `force` would replace. In a `[[group]]` it marks
///     both sides;
///   * the keys `kind` (a double-quoted string, no escapes), and `count`, `dx`, `dy` (bare integers
///     with an optional leading `-`), one per line as `key = value`, each exactly once per group;
///   * G199: `weapon = "rocket"` in a `[[human.group]]` or `[[alien.group]]`: the gun on its units
///     when it is not the kind's own. One the hull may not carry (`UnitSpec::mounts`) is refused
///     with its line, naming what the hull does carry;
///   * `kind` is a UnitKind in lower case with underscores: tank, turret, factory, hover_tank,
///     mortar_bike, rocket_tank, scavenger, recycler,
///     deployed_recycler or scout;
///   * `count` is 1..kMaxGroupCount, `dx` and `dy` are within +-kMaxOffset, and the groups total
///     at most kMaxSideUnits units a side, counted as the cap counts (`sim::is_commandable`).
///
/// N4, the INITIAL CONDITIONS PER SIDE: the tables `[human]` and `[alien]` (each at most once, any
/// place before or between the groups) with the keys, each at most once:
///
///   * `force = "none" | "light" | "heavy"` -- the TANKS the side opens with: 0, 2, 10. It replaces
///     the composition's `tank` groups with one group of that count; every other kind is untouched.
///     A name that is not one of the three is REFUSED, naming the line and the three -- never
///     defaulted;
///   * `litter = N` -- pieces of scrap lying ON THE GROUND round the side's base, 0..kMaxSideLitter
///     (G108: it was `scrap`, which is now REFUSED naming `litter`);
///   * `bank = N` -- the scrap the side HOLDS at tick 0, 0..the store's capacity (40), refused
///     above it, absent is 0 (G108);
///   * `standing = "factory, power"` -- the BUILDINGS (kinds with a footprint) that start standing,
///     the rest of the composition's buildings being dropped for this side; `""` is none, so the
///     Constructor has to build them. Each named kind must be carried by some `[[group]]`.
///
/// A key a table does not say, and a table a file does not open, leave the side exactly as the
/// composition has it: a file with neither is the scenario it was before N4.
///
/// Anything else is refused with the line it is on: an unknown table or key, a missing or doubled
/// key, a value of the wrong type, a nested table or an array. `weapon` (in a SHARED `[[group]]`)
/// and `key` are refused with their reason, not as misspellings: a shared group carries its kind's
/// own gun, and the function key follows the order of the groups. Nothing is skipped, guessed or
/// defaulted.
///
/// G109, NEUTRAL SCRAP: `[[scrap]]` (repeated, one pile an entry) with `x` and `y` (ABSOLUTE map
/// tiles, 0..kMapTiles-1 -- the table has no side, so no base to measure from and no frame) and
/// `count` (pieces, default 1, 1..kMaxPileCount: one to a tile of the 5 x 5 square a wreck's pieces
/// fall in; a file's piles total at most kMaxPilePieces). Off the map is REFUSED with its line, not
/// clamped. Whether the tile is ground and free of a footprint is the battle's to say, once built
/// (`sim::check_scrap_piles`), and is refused by line too. `[human]`/`[alien]` `litter` is the
/// ground round a base; these are anywhere, and either side's scavengers may take them.
///
/// G82, THE ENEMY'S ECONOMY: a `[script.economy]` table (once) with `deploy = "point"` (the
/// recycler drives to that `[script.points]` tile and deploys), `mine = true|false` (scavengers
/// deploy on the nearest free biometal pool) and `build = ["tank", ...]` (kinds a producer queues,
/// round and round; each must be buildable). A wave may say `from = "built"` (no unit spawns for
/// it: it takes what the factory makes, and a `build` list or a `[script.maintain]` that makes its
/// kinds is required) and `every = TICKS` (a built wave that repeats). Without these keys the
/// parser is what it was.
///
/// G169, THE MINIMUMS: a `[script.maintain]` table (once) of `KIND = COUNT` lines, whose ORDER is
/// their priority. Refused by name: a kind no queue takes, a kind twice, a count below 1, and a
/// total over `kMaxSideUnits`. G199: `KIND:WEAPON = COUNT` (`turret:rocket = 2`) is a minimum of
/// its own, of that kind with that gun; refused by name for a gun the hull may not carry.
///
/// G170, TASK GROUPS: `[script.groups.NAME]` (once a name) with `units` (armed kinds that drive, at
/// least one) and `home` (a point; optional), and on a wave `who = "NAME"` INSTEAD of `units` and
/// `from`. `every` is allowed with it. Any wave may say `why = "one line"`, which orders nothing.
/// Refused by name: `who` beside `units` or `from`, a `who` that is no group, an unknown `home`, a
/// name twice, no units, a building, a kind with no gun. A group nothing can ever fill is not
/// refused: the script trace says so.
///
/// G97, TWO SCRIPTS IN ONE FILE: `[script.alien]` and `[script.human]` (and
/// `[script.alien.points]`,
/// `[[script.human.waves]]`, ... -- `.alien` / `.human` after `script`) are two sections of one
/// file, each read as `[script]` is and kept apart in `ScenarioData::script_alien` /
/// `script_human`. A file spells its script one way: `[script]` OR the two sections, never both
/// (refused, naming both lines). Which one runs is `sim::choose_script`'s to say, not the parser's.
///
/// G81, A RELOADED SCRIPT: `known_waves` are the names of waves an earlier version of the script
/// already SENT; a wave of this file may come `after` one of them. Empty (the default) is the
/// parser exactly as it was: `after` must name a wave written before it in the file.
[[nodiscard]] ScenarioParse load_scenario_data(std::string_view text,
                                               const std::vector<std::string>& known_waves = {});

/// G174: A PLAN -- a file that is SWAPPED INTO a battle and never opens one. The same parser in
/// another mode: it takes the `[script...]` tables (either spelling) and nothing else, so it needs
/// no `[[group]]`, and what sets up a battle (groups, `[human]`, `[alien]`, `[fog]`, `[[scrap]]`, a
/// seed, a light) is refused by name and line. So is a wave's `at`: a plan may go live at any
/// moment, and has no tick to count from but that one (`delay` alone, or `after`). A plan with no
/// wave, hold, task group, economy, minimums or layout is refused too: an empty or half-written
/// file is not a plan. `load_scenario_data` refuses such a file as it always did (no `[[group]]`).
[[nodiscard]] ScenarioParse load_plan_data(std::string_view text,
                                           const std::vector<std::string>& known_waves = {});

/// Whether `text` is to be read as a plan when it is swapped in: it has no group table. (One with
/// a group is a scenario, whose script alone is taken, as since G81.) A function of the text alone,
/// so a dump's versions are read again as they were read in the battle.
[[nodiscard]] bool is_plan_text(std::string_view text);

/// G158: the waves each side has already sent, for a file whose TWO sections are both live.
struct SentWaves {
    std::vector<std::string> human{};
    std::vector<std::string> alien{};
};

/// `load_scenario_data` for a file reloaded under a `--watch`: `[script.human]` may come `after`
/// (or hold `from`) a wave the humans have sent, `[script.alien]` one the aliens have, and neither
/// may name the other's.
[[nodiscard]] ScenarioParse load_watched_scenario(std::string_view text, const SentWaves& sent);
/// The same for a plan (`load_plan_data`) with both sections.
[[nodiscard]] ScenarioParse load_watched_plan(std::string_view text, const SentWaves& sent);

/// G89: THE PARSER'S VOCABULARY AS DATA. The tables a scenario may open and the keys each takes are
/// written ONCE, in `scenario_toml.cpp`; the parser's "is this a key of this table" checks read
/// them and so does `scenario_template()`. A key added to the parser's table is in the template,
/// and a key that is not in it is refused by the parser and absent from the template.
///
/// What a key's value looks like, so the template can say what is accepted without anyone typing
/// it.
enum class Shape : std::uint8_t {
    Kind,         ///< a unit kind, any (a group's `kind`)
    Count,        ///< a group's `count`
    Offset,       ///< a group's `dx` / `dy`
    Seat,         ///< a group's `player` (G99): the unit the human drives
    Litter,       ///< a side's `litter` (G108; was `scrap`)
    Bank,         ///< a side's `bank` (G108)
    Force,        ///< a side's `force`
    Standing,     ///< a side's `standing`
    Bool,         ///< `true` or `false`
    PointName,    ///< the name of a point (`deploy`, a hold's `at`, a layout's `recycler`)
    PointNames,   ///< a list of point names
    UnitKinds,    ///< a list of kinds that can drive (a wave's or hold's `units`)
    ArmedKinds,   ///< a list of kinds that drive and have a gun (a task group's `units`, G170)
    GroupName,    ///< a wave's `who` (G170): a task group of this script
    Text,         ///< a wave's `why` (G170): free text
    BuildKinds,   ///< a list of kinds a factory can build (`build`)
    Tick,         ///< `at`, `delay`
    TickPositive, ///< `every`
    WaveName,     ///< a wave's own `name`
    WaveBefore,   ///< `after`: a wave written earlier
    WaveAny,      ///< a hold's `from`: a wave of this script
    Destination,  ///< `to`: a point or "human"
    FromMode,     ///< a wave's `from`
    WhenCause,    ///< a wave's `when` (G95)
    Enabled,      ///< `[fog] enabled`
    PileTile,     ///< a `[[scrap]]`'s `x` / `y` (G109): an ABSOLUTE tile
    PileCount,    ///< a `[[scrap]]`'s `count` (G109)
    Stance,       ///< a side's or a group's `stance` (G124): a row of `sim::kPostures`
    Leash,        ///< a group's `leash` (G125): whole metres
    FleeOn,       ///< a group's `flee_on` (G125): a whole per cent
    Target,       ///< a side's or a group's `target` (G163): a row of `sim::kTargetChoices`
    Weapon        ///< a side's own group's `weapon` (G199): a gun its hull may carry
};

/// Which of a repeated table's example instances (1, 2, 3 -- bit 0, 1, 2) say a key.
inline constexpr std::uint8_t kInstanceAll = 7;

/// One key of one table: its name, what it takes, a line about it, and its example value in each
/// instance of the table the template writes (a repeated table is written more than once, so the
/// keys that cannot go together -- `at` and `after` -- each find a place to be live).
struct KeySpec {
    std::string_view key;
    Shape shape;
    std::string_view what;
    std::array<std::string_view, 3> examples;
    std::uint8_t instances{kInstanceAll};
};

/// One table of the format: the header as written, what it is for, how many times the template
/// writes it, and its keys in the order the template writes them.
struct TableSpec {
    std::string_view
        header; ///< `[[group]]`, ..., or `[script.layouts.NAME]`, `[script.groups.NAME]`
    std::string_view what;
    int instances;
    std::span<const KeySpec> keys;
    /// G99: written as COMMENTED examples, not live ones: a table that cannot share a file with
    /// another the template writes live (`[[human.group]]` beside `[[group]]`).
    bool commented{false};
};

/// Every table the parser accepts, in the order the parser's refusal lists them.
[[nodiscard]] std::span<const TableSpec> scenario_tables();

/// A template scenario naming every table and key the parser understands, each with a comment, the
/// reserved names and the conventions as they stand, and an example value that PARSES. The text is
/// a function of the tables and nothing else -- no clock, no path -- so it is the same bytes every
/// time.
[[nodiscard]] std::string scenario_template();

/// The kind a file names `name` (`tank`, `hover_tank`, ...), or none; the name a file has for a
/// kind; and every such name, for a refusal.
[[nodiscard]] std::optional<sim::UnitKind> unit_kind_named(std::string_view name) noexcept;
[[nodiscard]] std::string_view unit_kind_name(sim::UnitKind kind) noexcept;
[[nodiscard]] std::string unit_kind_names();

/// G124: THE STANCES A FILE MAY NAME, read off `sim::kPostures` (the one table): "stand, hunt and
/// seek". The parser's refusal, the template and `--help` all say this, so none can drift.
[[nodiscard]] std::string stance_names();

/// G124: the stance table, two lines a row -- `<indent>seek  radar / approach / radar_clear` and
/// what it does -- from `sim::kPostures`, for the `--help` pages.
[[nodiscard]] std::string stance_help(std::string_view indent);

/// G183: the two keys on `I`, a line each, for `--help` and the template: one text, one place.
[[nodiscard]] std::string look_keys_help(std::string_view indent);

/// load_scenario_data over the contents of the file at `path`. A file that cannot be read is an
/// error like any other.
[[nodiscard]] ScenarioParse load_scenario_file(const std::string& path);

} // namespace protekt::app

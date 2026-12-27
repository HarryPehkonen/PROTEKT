#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/sim/objective.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/scrap.hpp"

#include "protekt/sim/sim.hpp"

namespace protekt::sim {

/// A batch of `count` units of one kind, wished onto the tile (dx, dy) from the side's base
/// centre. +x,+y is toward the enemy; in a SHARED composition (`ScenarioData::groups`) the enemy's
/// side mirrors the offsets, and in a side's own (`human_groups`, `alien_groups`, G99) they are
/// measured from that side's own base and are not mirrored. Units of one batch share the wish, and
/// the placement rule nudges each to the nearest free passable tile.
struct Group {
    UnitKind kind{};
    int count{1};
    int dx{};
    int dy{};
    /// G99: THE SEAT. The one unit of this group (count 1) is the one the human drives -- an
    /// ordinary unit in every other way. At most one a side; `can_seat` kinds only.
    bool player{false};
    /// G124: the group's `stance`, which outranks its side's (`SideStart::posture`). Absent: the
    /// side's, and a side with none stands.
    std::optional<Posture> posture{};
    /// G125: the group's `leash` in METRES (absent: `kDefaultLeashMetres`) and `flee_on` in whole
    /// per cent (absent: `kDefaultFleeOn`). Integers: the file refuses `0.25`.
    std::optional<int> leash_metres{};
    std::optional<int> flee_on{};
    /// G163: the group's `target`, which outranks its side's. Absent: the side's, else `Nearest`.
    std::optional<TargetChoice> target_choice{};
};

/// G99/G101: the kinds the game lets the human drive -- the one answer the parser's refusal, the
/// spawner's seat (`seat_unit`) and the app's `player_tank` all ask. A PROPERTY, not a list:
/// anything that can move. A building (the factory, the deployed recycler, scavenger and turret,
/// every structure) cannot, and that is the only exclusion. Unarmed kinds are seats too: he moves
/// and does not shoot. (`is_tank` keeps its other meanings -- the tank rules and the swap.)
[[nodiscard]] constexpr bool can_seat(UnitKind kind) noexcept {
    return spec_of(kind).max_speed.raw > 0;
}

/// A FORCE CLASS (N4, his ruling "None / Light / Heavy -- no vehicles, two, ten"): how many TANKS a
/// side opens with. Counts and nothing else -- no balance is carried in a class.
enum class ForceClass : std::uint8_t { None, Light, Heavy };

/// The tanks a class opens a side with: none 0, light 2, heavy 10.
[[nodiscard]] constexpr int force_tank_count(ForceClass force) noexcept {
    switch (force) {
    case ForceClass::None:
        return 0;
    case ForceClass::Light:
        return 2;
    case ForceClass::Heavy:
        return 10;
    }
    return 0;
}

/// Where a force class's tanks are wished (the placement rule spreads them over free tiles): the
/// middle of the three offsets the built-in tanks use.
inline constexpr int kForceTankDx = 8;
inline constexpr int kForceTankDy = 5;
inline constexpr int kMaxSideLitter = 64; ///< pieces of litter a side may open with, on the ground

/// How ONE side opens (N4). Every field is optional and an absent one leaves the composition and
/// the data's own defaults exactly as they were, so a scenario that names none of this is the
/// scenario it always was.
struct SideStart {
    /// The tank count, by class. Replaces the composition's `tank` groups (HoverTanks and every
    /// other kind are untouched) with ONE group of the class's count, in the first tank group's
    /// place in the spawn order (at the front when the composition has none).
    std::optional<ForceClass> force{};
    /// G108: The pieces of LITTER lying on the ground round this side's base (`litter = N`); absent
    /// is `ScenarioData::scrap_per_side`. Nothing is spent from it: it is scrap to be hauled home.
    std::optional<int> litter{};
    /// G108: THE OPENING BANK (`bank = N`): the scrap this side HOLDS at tick 0, before anything is
    /// mined. Absent is zero (the economy starts dry). Never above the store's capacity: the parser
    /// REFUSES such a value rather than clamping it, so a file never says a number it will not get.
    std::optional<int> bank{};
    /// The BUILDINGS standing at the start: a building group (a kind with a footprint) of the
    /// composition is kept only when its kind is listed; an empty list is none standing, and the
    /// Constructor has to build them. Absent is the composition's own buildings.
    std::optional<std::vector<UnitKind>> standing{};
    /// G124: the side's `stance` (`posture.hpp`): every unit of the side whose group names none,
    /// the side's wave units and what its producers make. Absent is `Stand`, the game as it was.
    std::optional<Posture> posture{};
    /// G163: the side's `target`, for the same units. Absent is `Nearest`.
    std::optional<TargetChoice> target_choice{};

    [[nodiscard]] bool operator==(const SideStart&) const = default;
};

/// G80: A NAMED POINT of the script, in whole tiles. Invisible in play; the enemy commander reads
/// it as a goal.
///
/// G93: THE TABLE DECLARES THE FRAME, a value never does. `Absolute` (`[script.points]`): `x`, `y`
/// are a tile of the map. `Human` / `Alien` (`[script.points.of.human]`, `.of.alien`): `x`, `y` are
/// an offset in tiles from that side's base, until `resolve_points` turns them into a tile (and
/// sets the frame to `Absolute`) -- so after load nothing knows the difference. `[0, 0]` is the
/// base's own tile in a relative table and the map's origin in the absolute one.
enum class PointFrame : std::uint8_t { Absolute, Human, Alien };

struct ScriptPoint {
    std::string name{};
    int x{};
    int y{};
    PointFrame frame{PointFrame::Absolute};
};

/// G95: THE FIRST CAUSE. A wave may say `when = "alien_seen"` instead of `at` / `after`: it is sent
/// on the first think at which this side's shared knowledge holds a SIGHTED human unit
/// (`Sight::Seen` -- reached by a radar now, or hurt by it this tick; a remembered `Stale` one is
/// NOT a sighting), once, and not before `kSeenCooldownTicks` after the last wave that fired on a
/// sighting. With the knowledge model off every living human unit is known, so it fires on the
/// first think.
///
/// G127: THE SECOND CAUSE. `when = "attacked"`: the wave is sent on the first think at which the
/// side has been HIT (`Sim::hits_taken`, `Observation::hits_taken`: one of its units damaged by the
/// other side -- the sim's own record of every hit, the one the `damaged` stance trigger reads)
/// since the wave was loaded, once. Which unit is not asked: a plan runs because a class of thing
/// dinged. There is no `ally_attacked`: for a side's plan every unit of the side is "us", so it
/// would be this word again. No cooldown: two `attacked` waves go on the same hit.
///
/// G162: FIVE MORE, each sent on the first think after the thing happened, once, no cooldown. Like
/// a hit, a thing that happened before the wave was loaded is not its cause.
///   - `UnitBuilt`: one of the side's PRODUCERS finished a unit (`SideTally::built`). A building a
///     Constructor put up, or a unit that turned into its other form, is not that;
///   - `UnitDestroyed`: one of the side's units, a building too, was shot dead by anyone
///     (`SideTally::destroyed`). A recycled unit or a cancelled site did not die;
///   - `BaseHit`: the other side damaged a BUILDING of this side (`SideTally::base_hits`);
///   - `WaveLost`: every unit the wave named in `after` sent is dead. The one cause that reads
///     another key: `after` says WHICH wave, so it must name an earlier one;
///   - `PlanDone`: every wave sent, every hold standing, nothing the plan sent still moving
///     (`ScriptedCommander::plan_lack`).
enum class WaveWhen : std::uint8_t {
    Tick,
    AlienSeen,
    Attacked,
    UnitBuilt,
    UnitDestroyed,
    WaveLost,
    BaseHit,
    PlanDone
};

inline constexpr std::string_view kWhenAlienSeen = "alien_seen"; ///< the file's word for it
inline constexpr std::string_view kWhenAttacked = "attacked";    ///< G127
inline constexpr std::string_view kWhenWaveLost = "wave_lost";   ///< G162
inline constexpr Tick kSeenCooldownTicks = 900; ///< 30 s between two sightings' waves

/// G127: THE CLOSED LIST of causes, the one table the parser reads a `when` from, refuses an
/// unknown one with, and the template (`protekt-map scenario`) prints. `Tick` is not in it: a clock
/// is said with `at` or `after`, never with `when`.
struct WhenCause {
    std::string_view name;
    WaveWhen when;
    std::string_view means; ///< for the refusal and the template
};
inline constexpr std::array<WhenCause, 7> kWhenCauses{{
    {kWhenAlienSeen, WaveWhen::AlienSeen, "the first time the alien side sees a human unit"},
    {kWhenAttacked, WaveWhen::Attacked, "the first time one of this side's units is hit"},
    {"unit_built", WaveWhen::UnitBuilt,
     "the first time one of this side's producers finishes a unit"},
    {"unit_destroyed", WaveWhen::UnitDestroyed,
     "the first time one of this side's units is destroyed"},
    {kWhenWaveLost, WaveWhen::WaveLost,
     "when every unit sent by the wave named in 'after' is dead"},
    {"base_hit", WaveWhen::BaseHit, "the first time one of this side's buildings is hit"},
    {"plan_done", WaveWhen::PlanDone,
     "when every wave is sent, every hold stands and nothing sent is still moving"},
}};

/// G80: ONE WAVE -- units that exist at the enemy base from the start but are HELD until their
/// moment. The moment is `at` ticks into the battle, or `delay` ticks after the wave named `after`
/// was sent (exactly one of the two is said) -- or, G174, neither: `delay` ticks after the script
/// went live (tick 0 for the one the battle opened on, the reload's tick for another). `to` is a
/// point's name, or `kScriptEnemy` for an attack on the nearest player unit.
struct ScriptWave {
    std::string name{};
    std::optional<Tick> at{};
    std::string after{}; ///< G162: with `WaveWhen::WaveLost`, the wave whose loss sends this one
    Tick delay{};
    std::string to{};
    std::vector<UnitKind> units{};
    /// G82: SOURCED FROM THE FACTORY. True: the wave's units are not at the base from the start
    /// (no unit spawns for it) but are claimed, in the order they appear, from what the enemy's
    /// producers build. The wave is sent at its moment once at least one claimed unit is alive.
    bool built{false};
    /// G82: a built wave that REPEATS: every `every` ticks after it was first sent, the units
    /// claimed since go too (zero: sent once, with up to the listed units). Built waves only.
    Tick every{};
    /// G95: what sends it. A cause: neither `at` nor `after` is said (G162: but `WaveLost`, which
    /// needs `after`). Last, so the positional aggregate is what it was.
    WaveWhen when{WaveWhen::Tick};
    /// G121: the line the wave opened on, for a refusal made after the file is read (`[script]`
    /// going live); 0 for a wave built in code.
    int line{0};
    /// G170: THE TASK GROUP that goes (`ScriptGroup::name`); then `units` is empty and `built` is
    /// false. Empty for a wave that names its own units.
    std::string who{};
    /// G170: one line for whoever reads the plan: the trace and the situation report repeat it, and
    /// nothing else reads it.
    std::string why{};
};

/// G170: A TASK GROUP -- `[script.groups.NAME]`: units with a name that a wave can send (`who`).
/// (Not the player's F1-F10 groups, which are his selection.) One slot per entry of `units`; the
/// groups are filled in the order written, from the units nothing else of the plan owns. `home`,
/// when said, is the point its members gather at.
struct ScriptGroup {
    std::string name{};
    std::vector<UnitKind> units{};
    std::string home{};
};

/// G82: THE ENEMY'S ECONOMY -- three things the script may ask the commander to do with the
/// orders the player already has. Empty is none of them.
///   deploy: the NAME of a point; the enemy's recycler drives there (the point is the footprint's
///           north-west tile) and deploys (`orders::Deploy`);
///   mine:   every scavenger the enemy has, now or later, is sent to the nearest biometal pool no
///           deployed scavenger holds and deployed on it (`orders::Deploy`, the player's way);
///   build:  the kinds its producers queue, in this order and round again, one at a time, paid
///           from the scrap the mining earned (`orders::Build`).
struct ScriptEconomy {
    std::string deploy{};
    bool mine{false};
    std::vector<UnitKind> build{};
    [[nodiscard]] bool empty() const noexcept { return deploy.empty() && !mine && build.empty(); }
};

/// G169: A MINIMUM -- one line of `[script.maintain]`: this side keeps `count` units of `kind`, in
/// whichever form each stands (`asset_kind`), and builds no more of them for this line's sake. THE
/// ORDER OF THE LINES IS THE PRIORITY: the first one short is built first.
struct ScriptMinimum {
    UnitKind kind{};
    int count{};
};

/// G84: A HOLD -- units that go to a named point and STAY there. One slot per entry of `units`; a
/// slot is filled by a unit of that kind no wave has taken (the opening ones in id order, then the
/// built ones as they appear -- holds take their built units BEFORE the waves do, so a repeating
/// wave cannot starve a hold). A turret is ordered `Deploy` on the point's tile (it crawls there,
/// puts its gun up and is rooted); every other kind `GuardAt` the point (it goes, then defends it
/// rather than charging). G151: no two units are sent to one place -- the first has the point, each
/// other its own seat beside it (`seat_holds`). `from`, when said, is a wave's name: the hold is
/// ordered only once that wave has been sent.
struct ScriptHold {
    std::string at{};
    std::vector<UnitKind> units{};
    std::string from{};
};

/// `to = "human"`: the other side. G92: the identifier is the sim's, the word is the file's.
inline constexpr std::string_view kScriptEnemy = "human";
/// G121: the other two side words a wave's `to` may be. "human" and "alien" are ABSOLUTE; "enemy"
/// is RELATIVE (the side the script's own section is not) and never survives resolution.
inline constexpr std::string_view kScriptAlien = "alien";
inline constexpr std::string_view kScriptRelativeEnemy = "enemy";

inline constexpr Tick kMaxScriptTick = 216000; ///< two hours at 30 ticks a second
inline constexpr int kWaveDx = -7; ///< where wave units are wished: behind the base cluster
inline constexpr int kWaveDy = -7;

/// G85: A LAYOUT -- one coherent arrangement of the enemy's base, by the NAMES of points (never raw
/// tiles): where its recycler deploys, where its turrets stand and where its tanks hold. The seed
/// picks ONE layout; waves, holds and the economy refer to points by name and are untouched, so one
/// script works with whichever came up. Chosen as a whole because placing each thing at random
/// separately is what leaves turrets defending a place the recycler has nothing to do with.
///   recycler: a point (empty: the script's own `economy.deploy` stands);
///   turrets:  one point per turret; each becomes a hold of one turret there;
///   tanks:    one point per tank; each becomes a hold of one tank there.
struct ScriptLayout {
    std::string name{};
    std::string recycler{};
    std::vector<std::string> turrets{};
    std::vector<std::string> tanks{};
};

/// G80: THE SCRIPT -- what the enemy commander does and when. Empty is today's enemy, exactly.
struct Script {
    std::vector<ScriptPoint> points{};
    std::vector<ScriptWave> waves{};
    ScriptEconomy economy{};
    /// G128: the plan WROTE an `[script.economy]` table (even an empty one). A reload keeps the
    /// live economy when this is false and replaces it whole when true -- so `build = []` is a
    /// STOP and a missing table is a KEEP, two spellings that `economy.empty()` cannot tell apart.
    /// `empty()` below does not read it: whether the plan DOES anything is unchanged.
    bool economy_written{false};
    std::vector<ScriptMinimum> maintain{}; ///< G169: the minimums, in priority order
    /// G169: the plan WROTE a `[script.maintain]` table (even an empty one). At a reload it is to
    /// `maintain` what `economy_written` is to `economy`: absent keeps, empty stops.
    bool maintain_written{false};
    std::vector<ScriptHold> holds{};   ///< G84
    std::vector<ScriptGroup> groups{}; ///< G170: in the order written, which is the priority
    /// G85: the layouts the script offers, in file order. Empty is no choice: the script stands as
    /// written. `resolve_layout` turns this into the one script the battle plays.
    std::vector<ScriptLayout> layouts{};
    /// G85: the layout `resolve_layout` chose (set only on its result, whose `layouts` is empty).
    std::string layout{};
    [[nodiscard]] bool empty() const noexcept {
        return points.empty() && waves.empty() && economy.empty() && maintain.empty()
               && holds.empty() && groups.empty();
    }
};

/// The tick each wave is sent on, in the order the waves are written (an `after` wave resolves to
/// its predecessor's tick plus its delay, a `delay` alone to the delay: the script's own tick 0). A
/// wave whose `after` names no EARLIER wave gets 0; the parser refuses that, so it never reaches
/// here from a file.
[[nodiscard]] std::vector<Tick> wave_ticks(const Script& script);

/// Whether every point is a tile a unit may enter, on the world the battle will be played on
/// (`width` x `height` tiles from the origin, seed `seed`'s ground). Empty when it is; otherwise
/// the reason, naming the point. The sim reads no file: this is the half of the check the parser
/// cannot make, because it needs the ground.
[[nodiscard]] std::string check_script(const Script& script, std::uint64_t seed, int width,
                                       int height);

/// G82: whether the point `economy.deploy` names is a site the enemy's recycler can deploy on,
/// asked of the units that stand at tick 0 (`deploy_site_ok`: on the map, ground a unit may
/// enter, inside no other footprint). Empty when it is, or when there is no deploy; otherwise the
/// reason, NAMING THE POINT. `check_script` makes the half that needs only the ground.
[[nodiscard]] std::string check_script_sites(const Script& script, std::uint64_t seed,
                                             std::span<const Unit> units);

/// G151: THE PLACE OF ONE UNIT OF A HOLD. A turret's is the tile it deploys on (it stands in the
/// middle); any other kind's is the corner a `GuardAt` names, as the point itself always was.
struct HoldSeat {
    UnitKind kind{};
    int x{};
    int y{};
    /// False when no ground within `kHoldSeatTiles` would take it: it has the point, as before.
    bool seated{false};
};

/// G151: how far (Chebyshev, tiles) from its point a hold seats its units: 17 x 17 tiles.
inline constexpr int kHoldSeatTiles = 8;

/// G151: A HOLD GIVES EACH OF ITS UNITS ITS OWN PLACE -- one inner entry per entry of
/// `ScriptHold::units`, in the holds' order. The point first, then the nearest tiles to it (by
/// distance, rows in order on a tie) that are at least `clearance` of the two kinds from every seat
/// given out before (the other holds' too), outside the footprint of the economy's deploy site, and
/// that the unit can get to from the point and stand on (`seat_reached`). Only the BUILDINGS among
/// `units` count: a vehicle may move, and the hold's own turrets must not close their seats to
/// themselves when a script is loaded again. A hold of one unit is seated on its point.
[[nodiscard]] std::vector<std::vector<HoldSeat>> seat_holds(const Script& script,
                                                            std::uint64_t seed,
                                                            std::span<const Unit> units,
                                                            std::span<const PlacedVolume> volumes);

/// G84: whether every unit a hold names can get to its point, asked of the ENEMY units that stand
/// at tick 0 (`hold_ground`: the planner's own route over the real ground and bodies, and a tile
/// the unit can stand and hold on). Empty when they can; otherwise the reason, NAMING THE POINT
/// and the unit that cannot go. A kind with no unit at tick 0 (one only the factory makes) is
/// asked of the ground alone -- the parser and `check_script` already ask that of every point. A
/// point inside the footprint of the economy's deploy site is refused too: open at tick 0, it is
/// the recycler's wall later. G151: and a hold is refused when its units could not all stand round
/// the point TOGETHER (`seat_holds`).
[[nodiscard]] std::string check_script_holds(const Script& script, std::uint64_t seed,
                                             std::span<const Unit> units,
                                             std::span<const PlacedVolume> volumes,
                                             Side side = Side::Enemy);

/// G85: the salt and the multiplier of the layout draw. The salt is the ASCII of "layout85", so the
/// layout's number is not the map's generation seed; the multiplier is the 64-bit golden-ratio odd
/// constant (Knuth), odd so the product loses nothing.
inline constexpr std::uint64_t kLayoutSalt = 0x6C61796F75743835ULL;
inline constexpr std::uint64_t kLayoutMul = 0x9E3779B97F4A7C15ULL;

/// G85: WHICH layout a seed picks out of `count` (> 0): `h = (seed ^ kLayoutSalt) * kLayoutMul;
/// h ^= h >> 32; h % count`. Integers only. The multiply alone would not do: a product's low bits
/// depend only on the seed's low bits, and `% count` reads exactly those, so the xor-fold carries
/// the high half down. One layout: always index 0.
[[nodiscard]] std::size_t layout_index(std::uint64_t seed, std::size_t count) noexcept;

/// G85: the script a battle plays. With no layouts it is `script` unchanged, byte for byte. With
/// layouts it is `script` with the chosen layout folded in -- the layout the seed picks, or the one
/// named by `forced` (`--layout`; empty is the seed's choice): `economy.deploy` becomes its
/// recycler point (when it names one) and a hold is appended per turret point and per tank point
/// (after the script's own holds); `layouts` is then empty and `layout` names the choice. `error`
/// is empty on success; otherwise it names the LAYOUT and the POINT (or the unknown `forced`
/// name and the names that exist).
struct ResolvedScript {
    Script script{};
    std::string error{};
};
[[nodiscard]] ResolvedScript resolve_layout(const Script& script, std::uint64_t seed,
                                            std::string_view forced = {});

/// G85: every layout, not just the chosen one, asked what `check_script_sites` and
/// `check_script_holds` ask of a script (a recycler spot a building cannot occupy, a turret point
/// no unit can hold). Empty when all pass; otherwise `layout 'NAME': ` and the reason, which names
/// the point -- so a typo in a layout the seed did not pick still reads as the typo it is.
[[nodiscard]] std::string check_layouts(const Script& script, std::uint64_t seed,
                                        std::span<const Unit> units,
                                        std::span<const PlacedVolume> volumes,
                                        Side side = Side::Enemy);

/// G109: WHETHER EVERY NEUTRAL PILE'S TILE IS GROUND A HAULER CAN STAND ON, asked of the battle
/// as built (`units` at tick 0, the ground installed). Empty when all are; otherwise the first
/// refusal, NAMING THE PILE, its tile and its LINE: off the `width` x `height` map (a refusal, not
/// a clamp), a crater, or inside a building's footprint (naming the building). The parser checks
/// the bound it can; this is the half that needs the ground and the buildings.
[[nodiscard]] std::string check_scrap_piles(std::span<const ScrapPile> piles, std::uint64_t seed,
                                            std::span<const Unit> units, int width, int height);

/// A base centre, in whole tiles.
struct BaseTile {
    int x{};
    int y{};
};

/// Both base centres: [0] the human side's (the sim's Player), [1] the alien side's (its Enemy).
using Bases = std::array<BaseTile, 2>;

/// G93: WHERE A RELATIVE POINT BECOMES AN ABSOLUTE TILE. Every point of `script` whose frame is
/// `Human` or `Alien` is moved by that side's base in `bases` and made `Absolute`; absolute points
/// are not touched (so a script of absolute points is bit-identical, and a second call changes
/// nothing). Called ONCE per script, at load, where the battle's bases are known: after the map's
/// spawns are merged into the data (`map_scenario_data`) and before `check_script`, so everything
/// downstream -- the checks, the layouts, the commander -- sees tiles and nothing else.
/// A result off the `width` x `height` map is REFUSED BY NAME, as a bad deploy site is: the point,
/// the frame and offset written, the base it was measured from and the tile that came out. On a
/// refusal `script` is left as it was. Empty when every point lands on the map.
[[nodiscard]] std::string resolve_points(Script& script, const Bases& bases, int width, int height);

/// The composition of a skirmish: groups in SPAWN ORDER, the same list for both sides (a side's
/// own differences are `player` and `enemy`, N4). Spawn order is unit id order and function-key
/// order, so the order of the groups is the order of the F-row.
///
/// Plain data, no I/O: the sim reads no file. The bounds below are enforced by the parser that
/// builds one from text, not by skirmish(), which trusts a ScenarioData it is handed.
struct ScenarioData {
    std::vector<Group> groups{};
    /// G99: EACH SIDE'S OWN GROUPS (`[[human.group]]`, `[[alien.group]]`), in written order. A file
    /// writes `groups` OR these (never both): when either is non-empty (`own_groups`), `groups` is
    /// empty and each side spawns from its own list, its offsets measured from ITS OWN base and not
    /// mirrored. `human_groups` is the sim's Player side and `alien_groups` its Enemy, unless he
    /// plays the alien (`alien_chair`).
    std::vector<Group> human_groups{};
    std::vector<Group> alien_groups{};
    /// How many pieces of LITTER lie on the ground round each side's base (C0). One piece is one
    /// load a scavenger must haul home; this is NOT money in the bank (that is `SideStart::bank`,
    /// which starts at zero). A composition that asks for none starts on clean ground.
    int scrap_per_side{kInitialScrapPerSide};
    /// G109: NEUTRAL PILES (`[[scrap]]`), at ABSOLUTE tiles, in written order. No side: the table
    /// has no frame, so there is no base to be relative to. Carried to `Scenario::piles`.
    std::vector<ScrapPile> piles{};
    /// The conditions this composition plays under (OBJ). A composition that says nothing about
    /// them plays the built-in rule -- the war still has to be winnable when the file only lists
    /// units -- and a mission is a composition with its own list.
    std::vector<Objective> objectives = built_in_objectives();
    /// What a side's scrap store holds before any scavenger has deployed. Instant Action is always
    /// `kStoreStartCapacity`; a story-mode mission may supply another.
    std::uint16_t store_capacity{kStoreStartCapacity};
    /// How many biometal pools the map lays. Zero (the default) is "from the terrain seed",
    /// `kMinPools` to `kMaxPools`; a designed map sets its own count.
    int pool_count{0};
    /// G152: WHO SITS IN THE PLAYER'S CHAIR. Everything a file says is said of the HUMANS or of the
    /// ALIENS (`player`, `player_base` and `human_groups` are the humans', `enemy`, `enemy_base`
    /// and `alien_groups` the aliens', whoever plays them). False: the humans are the sim's Player
    /// side, as ever. True (`--alien` on data that `names_sides`): the ALIENS are the Player side,
    /// so he drives the alien's own units at the alien's own base and the humans, at theirs, are
    /// the Enemy side that `script` commands. Set by `choose_script` alone; read by `skirmish`,
    /// `side_groups` and `base_tiles`.
    bool alien_chair{false};
    /// How each side opens (N4); default-constructed is the composition as it stands.
    SideStart player{};
    SideStart enemy{};
    /// WHERE EACH SIDE'S BASE CENTRE IS, when a map says so (a map file's spawn). Absent is the
    /// seed's own draw -- the player in the low quadrant, the enemy in the high one -- exactly as
    /// it always was. The seed's draws are still taken either way, so naming one base does not move
    /// anything else the seed decides.
    std::optional<BaseTile> player_base{};
    std::optional<BaseTile> enemy_base{};
    /// The map's world-anchored volumes, handed through to `Scenario::volumes` untouched.
    std::vector<PlacedVolume> volumes{};
    /// THE MAP'S OWN POOLS (G20: a map file's `[[pool]]`s), handed through to `Scenario::pools`
    /// untouched. Empty (the default) is the seed's lay -- `pool_count`, the bases' clearance and
    /// the side balance, exactly as before -- and a map that names any has those and no others:
    /// the seed's pool draw is its own stream, so skipping it moves nothing else the seed decides.
    std::vector<Pool> pools{};
    /// THE ENEMY'S SCRIPT (G80). Empty is the enemy it always was; otherwise the wave units spawn
    /// at the enemy base AFTER every other enemy spawn, so no existing unit's id or tile moves.
    Script script{};
    /// G97: TWO SCRIPTS IN ONE FILE. What `[script.alien]` and `[script.human]` wrote; `script`
    /// above is what `[script]` wrote (a file spells one way or the other, never both). The sim
    /// reads only `script`: `choose_script` puts the live section there, once, before anything
    /// is built from the data.
    Script script_alien{};
    Script script_human{};
    bool script_sided{false}; ///< the file wrote `[script.alien]` / `[script.human]` tables
    /// G98: THE PLAYER SIDE'S SCRIPT, for `--watch` only (`choose_watch_scripts`): both sides are
    /// scripted, so `script` is the Enemy side's and this is the Player side's. Its wave units
    /// stand at the player's base AFTER every other spawn, so no existing unit's id or tile
    /// moves; empty (every game there ever was) spawns nothing.
    Script player_script{};
    /// THE MAP SAYS NONE (G29): no pools at all, and the seed lays none. Empty `pools` alone is
    /// still "the seed's lay"; this is the one way to say "no pools".
    bool no_pools{false};
    /// G86: `[fog] enabled` -- the knowledge model (`sight.hpp`). G116: ON BY DEFAULT: a battle
    /// that says nothing about fog is played under it; `[fog] enabled = false` (or `--no-fog`)
    /// is how a battle turns it off. Carried to `Scenario::sight`.
    bool sight{true};
};

/// G121: A PLAN CANNOT ATTACK ITSELF, AND "ENEMY" IS THE OTHER SIDE. Resolves every wave's `to` of
/// a script that belongs to the alien side (`owner_alien`) or the human side: "enemy" becomes the
/// other side's word, and a `to` naming the owner's own side is refused. A point of that name wins
/// the word (an old file's `enemy = [x, y]` keeps meaning the point). `whose` names the section
/// in the refusal (`[script.human]`). Empty on success; else `line N: ...` naming the wave and the
/// fix. Safe to call twice.
[[nodiscard]] std::string resolve_wave_sides(Script& script, bool owner_alien,
                                             std::string_view whose);

/// G97: WHERE THE DRIVEN SIDE DECIDES WHICH SCRIPT IS LIVE -- the one place. A file that wrote
/// `[script.alien]` / `[script.human]` has the section of the side the player is NOT driving
/// copied into `data.script` (which the sim and the commander read) and the other ignored: playing
/// human, `[script.alien]` runs and `[script.human]` does nothing; `--alien`, the reverse. A file
/// that wrote `[script]` (or none) is left exactly as it is, except (G121) that its waves' `to` is
/// resolved for the side it scripts -- the one NOT driven -- so `to = "enemy"` becomes that side's
/// enemy and a `to` naming the scripted side itself is REFUSED (the returned text; empty is fine).
/// G152: and WHERE THE DRIVEN SIDE TAKES ITS CHAIR (`ScenarioData::alien_chair`): the script that
/// runs and the units it runs are chosen by one answer, in one place. Safe to call twice.
[[nodiscard]] std::string choose_script(ScenarioData& data, bool playing_alien);

/// G152: whether the data says anything of the humans or the aliens by name: a sided script, a
/// side's own groups, or a `[human]` / `[alien]` table. Only then does `--alien` seat him at the
/// alien base. Data that names no side (the built-in battle, a bare `[[group]]` file) has one
/// composition for both, and there `--alien` stays what it was: names, build lists and shapes.
[[nodiscard]] bool names_sides(const ScenarioData& data) noexcept;

/// G98: WHERE `--watch` DECIDES WHICH SECTION RUNS ON WHICH SIDE -- the one place, beside
/// `choose_script`. BOTH are live, and the names mean what the sim's sides have always meant for a
/// file's points: `[script.human]` is the Player side's (`data.player_script`, at the base
/// `[script.points.of.human]` is relative to) and `[script.alien]` the Enemy side's
/// (`data.script`). No one is driven, so `--alien` has no meaning here and `--watch` refuses it.
/// Needs a file that wrote both sections (`watch_refusal` is the check); otherwise leaves `data` as
/// it was.
void choose_watch_scripts(ScenarioData& data);

/// G98: WHY A FILE CANNOT BE WATCHED, or empty when it can. A watch needs BOTH `[script.alien]`
/// and `[script.human]`, each with something in it; the reason names which is missing, because a
/// watch with one side scripted is a game. Pure; asked of the data BEFORE `choose_*`.
[[nodiscard]] std::string watch_refusal(const ScenarioData& data);

/// G97: the one line the script trace opens with, naming which script is live, e.g.
/// `script: alien side scripted, human side ignored (you are playing human)`. Asked of the data
/// BEFORE `choose_script`.
[[nodiscard]] std::string script_live_line(const ScenarioData& data, bool playing_alien);

inline constexpr int kMaxGroupCount = 64; ///< units in one group, at least 1
inline constexpr int kMaxOffset = 32;     ///< |dx| and |dy| of a group, in tiles

/// G93: the two base centres a battle on (`seed`, `data`) is played from -- a map's spawn when it
/// named one, the seed's own draw otherwise (`skirmish`'s `Scenario::bases`, the same numbers by
/// construction). ALWAYS the humans' first and the aliens' second, whoever is driven (G152). The
/// ground the battle is played on must be installed, as for `skirmish`.
[[nodiscard]] Bases base_tiles(std::uint64_t seed, const ScenarioData& data);

/// The built-in composition, and what a game started with no scenario file plays: 3 tanks, 1 hover
/// tank, 1 factory, 2 turrets, 1 mortar bike, 1 rocket tank and 1 recycler -- ten a side, as ten
/// groups of one, because the three tanks and the two turrets each stand at their own offset.
[[nodiscard]] ScenarioData default_data();

/// G99: true when the sides have groups of their own, so no offset is mirrored.
[[nodiscard]] inline bool own_groups(const ScenarioData& data) noexcept {
    return !data.human_groups.empty() || !data.alien_groups.empty();
}

/// The groups `side` spawns with: the composition's (or the side's own, G99), as the side's own
/// start (N4) changes them.
[[nodiscard]] std::vector<Group> side_groups(const ScenarioData& data, Side side);

/// G99: THE UNIT THE HUMAN DRIVES when `side` is the driven one -- the one place that answers it.
/// The unit its file marked `player = true` when it marked one; otherwise today's rule, the first
/// `Tank` of the side. Invalid (`!valid()`) when the side has none. Marked or not, the unit is an
/// ordinary one: nothing else about it differs.
[[nodiscard]] UnitId seat_unit(const Sim& sim, Side side);

/// The kinds a side spawns with, in spawn order, each group expanded to `count` entries. With no
/// side start named, both sides carry the same list: the enemy mirrors the player slot for slot.
[[nodiscard]] std::vector<UnitKind> side_roster(const ScenarioData& data, Side side);

/// The skirmish for a seed and a composition: each side gets the composition, placed on passable
/// ground in opposite corners. A PURE FUNCTION OF THE SEED AND THE DATA. The seed owns the terrain,
/// the player's base position and the choice of the enemy's base; the data owns what stands there.
/// A seed plus a command list is the whole battle ONLY for the built-in composition: a battle on
/// any other is a seed, a ScenarioData and a command list, and a replay of it must record the data
/// too. The replay format records the seed alone today, so it replays the built-in one.
///
/// Player starts in the low-coordinate quadrant, enemy in the high one, at least 100 tiles apart.
/// Every spawn is nudged to passable ground using world::sample() before it is handed back, so a
/// unit never starts inside a crater.
[[nodiscard]] Scenario skirmish(std::uint64_t seed, const ScenarioData& data);

/// The standard skirmish for a seed: skirmish(seed, default_data()).
[[nodiscard]] Scenario skirmish(std::uint64_t seed);

} // namespace protekt::sim

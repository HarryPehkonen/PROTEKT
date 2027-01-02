#include "protekt/app/scenario_toml.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protekt/app/args.hpp"
#include "protekt/sim/observer.hpp"

namespace protekt::app {

namespace {

using sim::Group;
using sim::UnitKind;

/// The scenario file's name for each kind: the enum's own name, lower case, words joined by an
/// underscore. The one table of these names; the parser reads it and its error message lists it.
struct KindName {
    std::string_view name;
    UnitKind kind;
};
constexpr auto kKindNames = std::to_array<KindName>({
    {"tank", UnitKind::Tank},
    {"turret", UnitKind::Turret},
    {"factory", UnitKind::Factory},
    {"hover_tank", UnitKind::HoverTank},
    {"mortar_bike", UnitKind::MortarBike},
    {"rocket_tank", UnitKind::RocketTank},
    {"scavenger", UnitKind::Scavenger},
    {"recycler", UnitKind::Recycler},
    {"deployed_recycler", UnitKind::DeployedRecycler},
    {"scout", UnitKind::Scout},
    {"assault_tank", UnitKind::AssaultTank},
    {"walker", UnitKind::Walker},
    {"apc", UnitKind::Apc},
    {"bomber", UnitKind::Bomber},
    {"msl_scout", UnitKind::MslScout},
    {"tug", UnitKind::Tug},
    {"constructor", UnitKind::Constructor},
    {"service_truck", UnitKind::ServiceTruck},
    {"service_pod", UnitKind::ServicePod},
    {"power", UnitKind::Power},
    {"relay_bunker", UnitKind::RelayBunker},
    {"armory", UnitKind::Armory},
    {"service_bay", UnitKind::ServiceBay},
    {"gun_tower", UnitKind::GunTower},
    {"training_centre", UnitKind::TrainingCentre},
    {"tech_centre", UnitKind::TechCentre},
    {"bomber_bay", UnitKind::BomberBay},
    {"kiln", UnitKind::Kiln},
    {"gun_spire", UnitKind::GunSpire},
    {"antenna", UnitKind::Antenna},
    {"dower", UnitKind::Dower},
    {"stronghold", UnitKind::Stronghold},
    {"jammer", UnitKind::Jammer},
});
// The kinds a file cannot name are the ones that are never placed as themselves: the deployed forms
// of the scavenger and the turret, and the power lung. Every other kind has a name above. (This
// table was once sized by the kind count, so its three unnamed slots were blank names, and
// `kind = ""` read as a tank.)
static_assert(kKindNames.size() + 3 == static_cast<std::size_t>(sim::kUnitKindCount),
              "a kind was added: name it here, or it cannot be written in a scenario");

/// The force classes by name (N4). The one table; the parser reads it and its error lists it.
struct ForceName {
    std::string_view name;
    sim::ForceClass force;
};
constexpr std::array<ForceName, 3> kForceNames{{
    {"none", sim::ForceClass::None},
    {"light", sim::ForceClass::Light},
    {"heavy", sim::ForceClass::Heavy},
}};

constexpr std::string_view kScriptEnemyName
    = "human"; ///< a wave's `to = "human"`: attack the humans

/// G92: the sides' old names, which are REFUSED, and what each is called now. The one list: the
/// table, `to` and the point-name checks all read it.
constexpr std::string_view kOldPlayerName = "player";
constexpr std::string_view kOldEnemyName = "enemy";

// --- G89: the vocabulary, written once
// ------------------------------------------------------------ The tables a scenario may open and
// the keys each takes. The parser asks these (is this a key of the open table? which one?) and
// `scenario_template()` writes them out, so there is no second list to drift. Each array's ORDER is
// the order the parser's refusals list the keys in, the order of the parser's `index` for the
// tables that dispatch on it, and the order the template writes. A value of an empty string is
// "this instance does not say the key".
constexpr std::array<KeySpec, 9> kGroupKeys{{
    {"kind", Shape::Kind, "what the group is made of", {"\"tank\"", "\"factory\"", "\"recycler\""}},
    {"count", Shape::Count, "how many of it", {"2", "1", "1"}},
    {"dx",
     Shape::Offset,
     "where it is wished: tiles from the base centre along x (+ is toward the other side)",
     {"8", "0", "-4"}},
    {"dy",
     Shape::Offset,
     "where it is wished: tiles from the base centre along y (+ is toward the other side)",
     {"2", "0", "-1"}},
    {"player",
     Shape::Seat,
     "G99: the unit the human drives -- one unit (count left out means 1), any kind that can "
     "move (a scout, a scavenger, a turret, a recycler; not a building), at most one a side; here "
     "it marks the seat on BOTH sides (the alien's mirrored). Nothing else "
     "about the unit changes",
     {"", "", ""}},
    {"stance",
     Shape::Stance,
     "G124: what the group's units do with what they KNOW; outranks the side's [human]/[alien] "
     "stance (left out: the side's, and with none there either 'stand'; an unarmed vehicle never "
     "takes the side's: a service_pod bolts, the others withdraw). A turret has no stance: it "
     "stands and shoots, whatever is written. 'seek', 'hunt' and 'leash' send "
     "a scavenger to scrap and pools and a service_truck to hurt friends",
     {"", "\"stand\"", ""}},
    {"leash",
     Shape::Leash,
     "G125: how far, in METRES, a 'leash' unit of the group chases from its post before it turns "
     "back (left out: 40; a tile is 2 m)",
     {"40", "", ""}},
    {"flee_on",
     Shape::FleeOn,
     "G125: the hull a 'withdraw' unit of the group runs at, in whole PER CENT (left out: 25, and "
     "100 for an unarmed vehicle; 100 runs at the first scratch, 0 is NEVER: it stands however "
     "badly hurt). A scavenger sent to a "
     "pool with no stance of its own runs at this too, and goes back to work",
     {"25", "", ""}},
    {"target",
     Shape::Target,
     "G163: who the group's guns shoot FIRST among the enemies they can see and reach; outranks "
     "the side's [human]/[alien] target (left out: the side's, and a side with none is nearest). "
     "It never sends a unit anywhere, and a target you name outranks it",
     {"\"nearest\"", "", ""}},
}};

/// G99: the keys of `[[human.group]]` and `[[alien.group]]`: the same keys as `[[group]]`, in the
/// same order (the parser reads both by `kGroupKeys`; `same_key_names` below holds them together),
/// G199: and then `weapon`, which a shared group does not take; with their own words -- an offset
/// here is from THE SIDE'S OWN base and is not mirrored -- and
/// their own examples.
constexpr std::array<KeySpec, 10> kSideGroupKeys{{
    {"kind", Shape::Kind, "what the group is made of", {"\"hover_tank\"", "\"factory\"", ""}},
    {"count", Shape::Count, "how many of it (a seat is one unit: leave it out)", {"", "1", ""}},
    {"dx",
     Shape::Offset,
     "where it is wished: tiles from THIS SIDE'S OWN base centre along x (+ is toward the other "
     "side); NOT mirrored, so the number written is the number the map editor shows for this base",
     {"8", "0", ""}},
    {"dy",
     Shape::Offset,
     "where it is wished: tiles from THIS SIDE'S OWN base centre along y (+ is toward the other "
     "side); NOT mirrored",
     {"2", "0", ""}},
    {"player",
     Shape::Seat,
     "the unit the human drives: one unit (count left out means 1), a tank or hover_tank, at most "
     "one a side. The alien side's mark is an ordinary unit, so both sides are equal in force. A "
     "'force' on this side replaces its tank groups, so mark a hover_tank then",
     {"true", "", ""}},
    {"stance",
     Shape::Stance,
     "G124: what this group's units do with what they KNOW; outranks this side's [human]/[alien] "
     "stance",
     {"", "\"seek\"", ""}},
    {"leash",
     Shape::Leash,
     "G125: how far, in METRES, a 'leash' unit of this group chases from its post (left out: 40)",
     {"30", "", ""}},
    {"flee_on",
     Shape::FleeOn,
     "G125: the hull, in whole PER CENT, a 'withdraw' unit of this group runs at (left out: 25, "
     "and 100 for an unarmed vehicle; 0 is NEVER)",
     {"25", "", ""}},
    {"target",
     Shape::Target,
     "G163: who this group's guns shoot FIRST among the enemies they can see and reach; outranks "
     "this side's [human]/[alien] target",
     {"\"armed first\"", "", ""}},
    {"weapon",
     Shape::Weapon,
     "G199: the gun on this group's units, when it is not their kind's own (left out: the kind's). "
     "The reach, the damage, the reload and the price are the weapon's, the hull and the speed the "
     "kind's: `kind = \"turret\"` with `weapon = \"rocket\"` is a rocket turret",
     {"\"tankgun\"", "", ""}},
}};

/// G108: `litter` is what LIES ON THE GROUND (it was called `scrap`, which a file may no longer
/// say); `bank` is what the side HOLDS. The ORDER is the parser's `index`: force 0, litter 1,
/// standing 2, bank 3, stance 4 (G124), target 5 (G163).
constexpr std::string_view kOldLitterKey = "scrap";
constexpr std::array<KeySpec, 6> kSideKeys{{
    {"force",
     Shape::Force,
     "the TANKS this side opens with; replaces the [[group]] tanks",
     {"\"light\"", "", ""}},
    {"litter",
     Shape::Litter,
     "pieces of scrap lying ON THE GROUND round this side's base, for its scavengers to haul home",
     {"8", "", ""}},
    {"standing",
     Shape::Standing,
     "the BUILDINGS that start standing; the rest are dropped, and the Constructor builds them",
     {"\"factory\"", "", ""}},
    {"bank",
     Shape::Bank,
     "scrap this side HOLDS in its store at tick 0, before anything is mined (absent is 0; "
     "'litter' is the pieces on the ground, 'bank' is the money)",
     {"40", "", ""}},
    {"stance",
     Shape::Stance,
     "G124: what this side's units do with what they KNOW, when no order holds them. It is "
     "for its GUNS: every armed unit of the side whose group names no stance of its own, its wave "
     "units and what its factory makes (left out: they stand). No unarmed vehicle takes it, so "
     "'stand' here never idles the side's economy: each keeps its kind's own (a service_pod bolts, "
     "the others withdraw) unless its group names one. A turret has no stance: it stands and "
     "shoots, whatever is written. An order (a wave, a hold, a click) outranks "
     "a written stance for good",
     {"\"stand\"", "", ""}},
    {"target",
     Shape::Target,
     "G163: who this side's guns shoot FIRST among the enemies they can see and reach: every unit "
     "of the side whose group names no target of its own, its wave units and what its factory "
     "makes (left out: nearest)",
     {"\"nearest\"", "", ""}},
}};

constexpr std::array<KeySpec, 1> kFogKeys{{
    {"enabled",
     Shape::Enabled,
     "false turns the knowledge model OFF for this battle (it is ON when the table is left out): "
     "with it on, a side knows only what its own units' radars reach",
     {"false", "", ""}},
}};

constexpr std::array<KeySpec, 3> kEconomyKeys{{
    {"deploy",
     Shape::PointName,
     "the alien recycler drives to this point and deploys",
     {"\"base\"", "", ""}},
    {"mine",
     Shape::Bool,
     "the alien scavengers deploy on the nearest free biometal pool",
     {"true", "", ""}},
    {"build",
     Shape::BuildKinds,
     "what the alien factory queues, in this order, round and round. At a reload, an empty "
     "list (build = []) means STOP building; leave the whole table out to keep what is running",
     {"[\"tank\", \"scout\"]", "", ""}},
}};

constexpr std::array<KeySpec, 11> kWaveKeys{{
    {"name",
     Shape::WaveName,
     "required: what other waves and holds call this wave",
     {"\"probe\"", "\"push\"", "\"answer\""}},
    {"at",
     Shape::Tick,
     "when it is sent: ticks into the battle (say this OR 'after' OR 'when' OR 'delay' alone)",
     {"900", "", ""},
     1},
    {"after",
     Shape::WaveBefore,
     "when it is sent: once this earlier wave was (say this OR 'at' OR 'when'). Beside when = "
     "\"wave_lost\" it names the wave whose loss sends this one",
     {"", "\"probe\"", ""},
     2},
    {"delay",
     Shape::Tick,
     "with 'after': that many ticks later (default 0). ALONE: when it is sent, that many ticks "
     "after this script went live -- the battle's start, or the moment it was swapped in",
     {"", "600", ""},
     2},
    {"when",
     Shape::WhenCause,
     "when it is sent: on a cause, the first time it happens (say this OR 'at' OR 'after'); once "
     "per wave. The causes are listed under WHEN A WAVE IS SENT",
     {"", "", "\"alien_seen\""},
     4},
    {"to", Shape::Destination, "required: where it goes", {"\"human\"", "\"ridge\"", "\"enemy\""}},
    {"units",
     Shape::UnitKinds,
     "the units in it, one entry each (say this OR 'who')",
     {"[\"tank\", \"tank\"]", "[\"tank\"]", ""},
     3},
    {"who",
     Shape::GroupName,
     "INSTEAD of 'units' and 'from': the task group that goes -- whoever of it lives, short if it "
     "must, but not with nobody. It takes no new members until all it sent are dead",
     {"", "", "\"strike\""},
     4},
    {"from",
     Shape::FromMode,
     "where its units come from (default \"start\")",
     {"\"start\"", "\"built\"", ""}},
    {"every",
     Shape::TickPositive,
     "a wave that repeats: sent again this many ticks after each sending; one with a 'who' not "
     "before its group is full again",
     {"", "1800", ""},
     2},
    {"why",
     Shape::Text,
     "a line for whoever reads the plan: the situation report repeats it, and it changes no order",
     {"", "", "\"the tanks are home and he has shown himself\""},
     4},
}};

constexpr std::array<KeySpec, 4> kHoldKeys{{
    {"at",
     Shape::PointName,
     "required: the point the units go to and stay at",
     {"\"ridge\"", "\"gate\"", ""}},
    {"units",
     Shape::UnitKinds,
     "required: the units, one slot each (a turret deploys there, the rest guard it)",
     {"[\"turret\"]", "", ""},
     1},
    {"kinds",
     Shape::UnitKinds,
     "the same key as 'units', under its other name (say one)",
     {"", "[\"tank\", \"tank\"]", ""},
     2},
    {"from",
     Shape::WaveAny,
     "ordered only once this wave has been sent (default: from the start)",
     {"\"probe\"", "", ""}},
}};

/// G170: the keys of `[script.groups.NAME]`.
constexpr std::array<KeySpec, 2> kTaskGroupKeys{{
    {"units",
     Shape::ArmedKinds,
     "required: its units, one slot each",
     {"[\"tank\", \"tank\", \"scout\"]", "", ""}},
    {"home",
     Shape::PointName,
     "the point its members gather at, each sent there once (left out: each stays where it is)",
     {"\"gate\"", "", ""}},
}};

/// G109: the keys of `[[scrap]]`. `x` and `y` are required; `count` defaults to 1. Three instances:
/// three piles, the first leaving `count` out.
constexpr std::array<KeySpec, 3> kPileKeys{{
    {"x",
     Shape::PileTile,
     "required: the tile along x, ABSOLUTE (the map's own tiles, not measured from any base)",
     {"92", "104", "112"}},
    {"y",
     Shape::PileTile,
     "required: the tile along y, ABSOLUTE; the pile belongs to no side, and either side's "
     "scavengers may take its pieces",
     {"88", "96", "70"}},
    {"count",
     Shape::PileCount,
     "how many pieces: the first on the tile and the rest on the ground round it (default 1)",
     {"", "6", "12"}},
}};

constexpr std::array<KeySpec, 3> kLayoutKeys{{
    {"recycler",
     Shape::PointName,
     "the point the recycler deploys at (replaces economy 'deploy')",
     {"\"base\"", "", ""}},
    {"turrets",
     Shape::PointNames,
     "one point per turret; each is a hold of one turret there",
     {"[\"ridge\", \"gate\"]", "", ""}},
    {"tanks",
     Shape::PointNames,
     "one point per tank; each is a hold of one tank there",
     {"[\"ridge\"]", "", ""}},
}};

constexpr std::string_view kLayoutHeader = "[script.layouts.NAME]";
constexpr std::string_view kLayoutPrefix = "[script.layouts.";
static_assert(kLayoutHeader.starts_with(kLayoutPrefix), "one spelling of the layout header");
constexpr std::string_view kTaskGroupHeader = "[script.groups.NAME]"; // G170
constexpr std::string_view kTaskGroupPrefix = "[script.groups.";
static_assert(kTaskGroupHeader.starts_with(kTaskGroupPrefix), "one spelling of the group header");

constexpr std::string_view kGroupHeader = "[[group]]";
constexpr std::string_view kHumanGroupHeader = "[[human.group]]"; // G99
constexpr std::string_view kAlienGroupHeader = "[[alien.group]]"; // G99
constexpr std::string_view kHumanHeader = "[human]";
constexpr std::string_view kAlienHeader = "[alien]";
constexpr std::string_view kScriptHeader = "[script]";
constexpr std::string_view kPointsHeader = "[script.points]";
constexpr std::string_view kAlienPointsHeader = "[script.points.of.alien]"; // G93
constexpr std::string_view kHumanPointsHeader = "[script.points.of.human]"; // G93
constexpr std::string_view kEconomyHeader = "[script.economy]";
constexpr std::string_view kMaintainHeader = "[script.maintain]"; // G169
constexpr std::string_view kWaveHeader = "[[script.waves]]";
constexpr std::string_view kHoldHeader = "[[script.holds]]";
constexpr std::string_view kFogHeader = "[fog]";
constexpr std::string_view kScrapHeader = "[[scrap]]"; // G109

/// The tables, in the order the parser's refusal lists them.
constexpr std::array<TableSpec, 17> kTables{{
    {kGroupHeader,
     "a batch of units the composition spawns, for BOTH sides (the alien's offsets are mirrored); "
     "repeat the table once per batch. Or write [[human.group]] and [[alien.group]] INSTEAD, "
     "never both",
     3, kGroupKeys},
    {kHumanGroupHeader,
     "G99: a batch of units for the HUMAN side only, offsets from the human base (not mirrored); "
     "repeat once per batch, in spawn order. Use [[human.group]] and [[alien.group]] INSTEAD of "
     "[[group]], never both: a file that writes both is refused, naming both lines",
     2, kSideGroupKeys, true},
    {kAlienGroupHeader,
     "G99: a batch of units for the ALIEN side only, offsets from the alien base (not mirrored); "
     "the same keys as [[human.group]], and the same rule: INSTEAD of [[group]], never both",
     2, kSideGroupKeys, true},
    {kHumanHeader, "how the HUMAN side opens; at most once; leave a key out to keep the built-in",
     1, kSideKeys},
    {kAlienHeader, "how the ALIEN side opens; at most once; the same keys as [human]", 1,
     kSideKeys},
    {kScriptHeader,
     "opens a script (written [script.alien] or [script.human] for one side each; plain [script] "
     "is the older spelling); it has no keys of its own, the tables below hold them",
     1,
     {}},
    {kPointsHeader,
     "named tiles of the map, ABSOLUTE, written NAME = [x, y]; waves, holds and layouts refer to "
     "them",
     1,
     {}},
    {kAlienPointsHeader,
     "named tiles measured in tiles FROM THE ALIEN BASE, written NAME = [dx, dy]; [0, 0] is the "
     "base itself; move the base and these follow",
     1,
     {}},
    {kHumanPointsHeader,
     "named tiles measured in tiles FROM THE HUMAN BASE, written NAME = [dx, dy]; [0, 0] is the "
     "base itself; move the base and these follow",
     1,
     {}},
    {kEconomyHeader,
     "what the alien commander does with the orders it has: deploy, mine, "
     "build; at most once",
     1, kEconomyKeys},
    {kMaintainHeader,
     "the MINIMUMS: how many of each kind this side keeps, written KIND = COUNT; at most once",
     1,
     {}},
    {kWaveHeader,
     "a wave: units held back and sent at a moment or on a sighting; repeat once per wave", 3,
     kWaveKeys},
    {kHoldHeader, "a hold: units that go to a point and STAY; repeat once per hold", 2, kHoldKeys},
    {kTaskGroupHeader,
     "a TASK GROUP: units with a name, which a wave can send as one with 'who' (not the F1-F10 "
     "groups of the keyboard); one table per group. THE ORDER THEY ARE WRITTEN IN IS THE PRIORITY: "
     "after the holds, each group's empty slots take the oldest unit of their kind that no hold, "
     "group or wave has. When a new script is swapped in, a group of the same name keeps its "
     "units, "
     "and the rest of the old army is there to be taken",
     1, kTaskGroupKeys},
    {kLayoutHeader,
     "a layout: a whole base arrangement by point names; the seed picks one of those written", 1,
     kLayoutKeys},
    {kFogHeader, "the knowledge model: what a side knows is what it has seen; at most once", 1,
     kFogKeys},
    {kScrapHeader,
     "G109: a NEUTRAL pile of scrap at a map tile, ABSOLUTE and with no side (the ground round a "
     "base is [human]/[alien] `litter`; this is anywhere); repeat once per pile",
     3, kPileKeys},
}};

/// The table with this header (`[[group]]`, ...), by index into `kTables`, or `kTables.size()`.
constexpr std::size_t table_index(std::string_view header) {
    for (std::size_t i = 0; i < kTables.size(); ++i) {
        if (kTables.at(i).header == header) {
            return i;
        }
    }
    return kTables.size();
}

static_assert(table_index(kGroupHeader) == 0 && table_index(kScrapHeader) == 16
                  && table_index(kFogHeader) == 15 && table_index(kLayoutHeader) == 14
                  && table_index(kTaskGroupHeader) == 13 && table_index(kHoldHeader) == 12
                  && table_index(kWaveHeader) == 11 && table_index(kMaintainHeader) == 10
                  && table_index(kEconomyHeader) == 9 && table_index(kHumanPointsHeader) == 8
                  && table_index(kAlienPointsHeader) == 7 && table_index(kPointsHeader) == 6
                  && table_index(kScriptHeader) == 5 && table_index(kAlienHeader) == 4
                  && table_index(kHumanHeader) == 3 && table_index(kAlienGroupHeader) == 2
                  && table_index(kHumanGroupHeader) == 1,
              "the header constants are the table's");

constexpr bool same_key_names() {
    for (std::size_t i = 0; i < kGroupKeys.size(); ++i) {
        if (kGroupKeys.at(i).key != kSideGroupKeys.at(i).key
            || kGroupKeys.at(i).shape != kSideGroupKeys.at(i).shape) {
            return false;
        }
    }
    return true;
}
static_assert(same_key_names(), "a side's own group takes the keys a [[group]] does, in order");
static_assert(kSideGroupKeys.size() == kGroupKeys.size() + 1, "and `weapon` after them (G199)");

/// A wave's `from` values (G82). The one list; the parser reads it and the template lists it.
constexpr std::array<std::string_view, 2> kFromNames{"start", "built"};

/// Where `key` is among `keys`, or `keys.size()`.
std::size_t key_index(std::span<const KeySpec> keys, std::string_view key) {
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i].key == key) {
            return i;
        }
    }
    return keys.size();
}

/// "a, b and c": the keys as the parser's refusals list them.
std::string key_list(std::span<const KeySpec> keys) {
    std::string out;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        out += i == 0 ? "" : (i + 1 == keys.size() ? " and " : ", ");
        out += keys[i].key;
    }
    return out;
}

/// G163: `"nearest", "armed first" or "unarmed first"`, quoted as a file writes them.
std::string target_names() {
    std::string out;
    for (std::size_t i = 0; i < sim::kTargetChoices.size(); ++i) {
        out += i == 0 ? "" : (i + 1 == sim::kTargetChoices.size() ? " or " : ", ");
        out += "\"" + std::string(sim::kTargetChoices.at(i).name) + "\"";
    }
    return out;
}

/// The keys of a group, in the order a missing one is reported.
constexpr std::size_t kKind = 0;
constexpr std::size_t kCount = 1;
constexpr std::size_t kDx = 2;
constexpr std::size_t kPlayer = 4; ///< G99: the seat; the only key a group may leave out
constexpr std::size_t kStance = 5; ///< G124: a group's stance; left out, the side's
constexpr std::size_t kLeash = 6;  ///< G125: metres; left out, `kDefaultLeashMetres`
constexpr std::size_t kFleeOn = 7; ///< G125: whole per cent; left out, `kDefaultFleeOn`
constexpr std::size_t kTarget = 8; ///< G163: a group's `target`; left out, the side's
/// kind, count, dx, dy and player. `dy` is never compared, so it needs no index.
constexpr std::size_t kWeapon = 9; ///< G199: the gun; only a side's own group may say it
constexpr std::size_t kKeyCount = kSideGroupKeys.size();

/// G127: every cause `when` accepts, quoted, with what it means, in the table's order:
/// `"alien_seen" (the first time ...) or "attacked" (the first time ...)`.
std::string when_causes() {
    std::string out;
    for (std::size_t i = 0; i < sim::kWhenCauses.size(); ++i) {
        const sim::WhenCause& cause = sim::kWhenCauses.at(i);
        if (i > 0) {
            out += i + 1 == sim::kWhenCauses.size() ? " or " : ", ";
        }
        out += "\"" + std::string(cause.name) + "\" (" + std::string(cause.means) + ")";
    }
    return out;
}

/// "a..b", for a refusal that names a range.
std::string range_text(int low, int high) {
    return std::to_string(low) + ".." + std::to_string(high);
}

std::string_view trim(std::string_view text) {
    constexpr std::string_view kBlank = " \t\r";
    const std::size_t first = text.find_first_not_of(kBlank);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kBlank) - first + 1);
}

/// True when only blanks, or a comment, are left of the line.
bool rest_is_empty(std::string_view rest) {
    rest = trim(rest);
    return rest.empty() || rest.front() == '#';
}

std::string at_line(int line, const std::string& what) {
    return "line " + std::to_string(line) + ": " + what;
}

/// What a value was written as: the text, and whether it was in double quotes.
struct Value {
    std::string_view text{};
    bool quoted{false};
};

/// Reads the value after `=`: a double-quoted string, or a bare token. Nothing but blanks or a
/// comment may follow it. Returns an empty string on success, the reason otherwise.
std::string read_value(std::string_view raw, Value& value) {
    raw = trim(raw);
    if (!raw.empty() && raw.front() == '"') {
        const std::size_t close = raw.find('"', 1);
        if (close == std::string_view::npos) {
            return "a string is missing its closing quote";
        }
        if (!rest_is_empty(raw.substr(close + 1))) {
            return "unexpected text after the value";
        }
        value = Value{raw.substr(1, close - 1), true};
        return {};
    }
    const std::size_t end = raw.find_first_of(" \t#");
    const std::string_view token = raw.substr(0, end);
    if (end != std::string_view::npos && !rest_is_empty(raw.substr(end))) {
        return "unexpected text after the value";
    }
    value = Value{token, false};
    return {};
}

/// Reads `[a, b, c]` after `=`: each item a double-quoted string or a bare token, split on commas
/// outside quotes. Nothing but blanks or a comment may follow the closing bracket. Returns an empty
/// string on success, the reason otherwise.
std::string read_array(std::string_view raw, std::vector<Value>& items) {
    raw = trim(raw);
    if (raw.empty() || raw.front() != '[') {
        return "wants a list in square brackets, like [1, 2]";
    }
    std::size_t at = 1;
    items.clear();
    while (true) {
        while (at < raw.size() && (raw[at] == ' ' || raw[at] == '\t')) {
            ++at;
        }
        if (at >= raw.size()) {
            return "a list is missing its closing bracket";
        }
        if (raw[at] == ']') {
            break;
        }
        std::size_t end = at;
        Value item;
        if (raw[at] == '"') {
            const std::size_t close = raw.find('"', at + 1);
            if (close == std::string_view::npos) {
                return "a string is missing its closing quote";
            }
            item = Value{raw.substr(at + 1, close - at - 1), true};
            end = close + 1;
        } else {
            end = raw.find_first_of(",] \t#", at);
            if (end == std::string_view::npos) {
                return "a list is missing its closing bracket";
            }
            item = Value{raw.substr(at, end - at), false};
        }
        items.push_back(item);
        while (end < raw.size() && (raw[end] == ' ' || raw[end] == '\t')) {
            ++end;
        }
        if (end >= raw.size()) {
            return "a list is missing its closing bracket";
        }
        if (raw[end] == ',') {
            at = end + 1;
        } else if (raw[end] == ']') {
            at = end;
        } else {
            return "unexpected text in the list";
        }
    }
    if (!rest_is_empty(raw.substr(at + 1))) {
        return "unexpected text after the list";
    }
    return {};
}

std::string describe(const Value& value) {
    if (value.quoted) {
        return "the string \"" + std::string(value.text) + "\"";
    }
    return value.text.empty() ? "nothing" : "'" + std::string(value.text) + "'";
}

std::string kind_names() {
    std::string out;
    for (const KindName& entry : kKindNames) {
        out += out.empty() ? "" : ", ";
        out += entry.name;
    }
    return out;
}

/// G199: the gun called `name` on a `kind`, as a unit stores it (the kind's own is none) -- or why
/// not, naming what that hull may carry.
std::string read_mount(UnitKind kind, std::string_view name, sim::WeaponId& mount) {
    if (const std::optional<sim::WeaponId> named = sim::mount_named(kind, name)) {
        mount = sim::mount_of(kind, *named);
        return {};
    }
    std::string out
        = "'" + std::string(unit_kind_name(kind)) + "' cannot carry '" + std::string(name) + "': ";
    const sim::WeaponId own = sim::spec_of(kind).weapon;
    if (own == sim::WeaponId::None) {
        return out + "it carries no weapon";
    }
    out += "it may carry " + std::string(sim::weapon_spec(own).name) + " (its own)";
    for (const sim::WeaponSpec& weapon : sim::kWeaponSpecs) {
        if (weapon.id != own && sim::may_mount(kind, weapon.id)) {
            out += " or " + std::string(weapon.name);
        }
    }
    return out;
}

/// G199: `turretgun, tankgun, ...`: every gun some hull carries, each name once.
std::string weapon_names() {
    std::string out;
    std::vector<std::string_view> said;
    for (const sim::UnitSpec& hull : sim::kUnitSpecs) {
        for (const sim::WeaponSpec& weapon : sim::kWeaponSpecs) {
            const std::string_view name = weapon.name;
            if ((hull.mounts & sim::mounts_of(weapon.id)) != 0
                && std::find(said.begin(), said.end(), name) == said.end()) {
                said.push_back(name);
                out += (out.empty() ? "" : ", ") + std::string(name);
            }
        }
    }
    return out;
}

/// One group being read: what it has said so far, and where it opened.
struct Pending {
    Group group{};
    std::array<bool, kKeyCount> seen{};
    int header_line{0};
    int count_line{0};    ///< G99: where `count` was said
    int player_line{0};   ///< G99: where `player = true` was said
    std::string weapon{}; ///< G199: what `weapon` said; asked of the kind when the group closes
    int weapon_line{0};
    std::size_t side{
        0}; ///< G99: whose: 0 `[[group]]` (both), 1 `[[human.group]]`, 2 `[[alien.group]]`
};

/// One script wave being read.
struct PendingWave {
    sim::ScriptWave wave{};
    bool has_name{false};
    bool has_to{false};
    bool has_units{false};
    bool has_after{false};
    bool has_when{false};
    bool has_delay{false};
    bool has_from{false};
    bool has_every{false};
    bool has_who{false};
    bool has_why{false};
    int header_line{0};
};

/// One script hold being read (G84).
struct PendingHold {
    sim::ScriptHold hold{};
    bool has_at{false};
    bool has_units{false};
    bool has_from{false};
    int header_line{0};
};

/// One neutral pile being read (G109).
struct PendingPile {
    sim::ScrapPile pile{};
    bool has_x{false};
    bool has_y{false};
    bool has_count{false};
    int header_line{0};
};

/// Reading state for one file. Each member function returns an empty string on success, otherwise
/// the whole error, line number included.
class Reader {
public:
    Reader() = default;
    /// G81: the names of waves an EARLIER version of the script already sent, which `after` may
    /// still name.
    explicit Reader(const std::vector<std::string>& known) : known_waves_{known, known, known} {}
    /// G158: the same, each section knowing only its own side's.
    explicit Reader(const SentWaves& sent) : known_waves_{{{}, sent.alien, sent.human}} {}
    /// G174: reads a PLAN (`load_plan_data`): the script tables only, and no absolute tick.
    Reader& as_plan() {
        plan_ = true;
        return *this;
    }
    std::string line(int number, std::string_view text);
    std::string finish();
    /// The groups read so far; call once, after finish().
    sim::ScenarioData take() { return std::move(data_); }

private:
    std::string header(int number, std::string_view text);
    std::string assignment(int number, std::string_view text);
    std::string store(int number, std::size_t key, const Value& value);
    std::string close_group();
    std::string enter_groups(int number, std::string_view shown, bool own);
    std::string check_seat();
    std::string check_seats();
    [[nodiscard]] const std::vector<Group>& groups_of(std::size_t side) const {
        return !own_groups_ ? data_.groups : (side == 0 ? data_.human_groups : data_.alien_groups);
    }
    std::string side_assignment(int number, std::string_view key, std::string_view raw);
    std::string standing(int number, const Value& value, sim::SideStart& start);
    std::string read_posture(int number, const Value& value, std::optional<sim::Posture>& posture);
    std::string read_target(int number, const Value& value,
                            std::optional<sim::TargetChoice>& choice);
    std::string read_leash_or_flee(int number, std::size_t key, const Value& value);
    std::string point_assignment(int number, std::string_view key, std::string_view raw);
    std::string wave_assignment(int number, std::string_view key, std::string_view raw);
    std::string close_wave();
    std::string hold_assignment(int number, std::string_view key, std::string_view raw);
    std::string close_hold();
    std::string pile_assignment(int number, std::string_view key, std::string_view raw);
    std::string close_pile();
    std::string economy_assignment(int number, std::string_view key, std::string_view raw);
    std::string maintain_assignment(int number, std::string_view key, std::string_view raw);
    std::string layout_header(int number, std::string_view name);
    std::string layout_assignment(int number, std::string_view key, std::string_view raw);
    std::string task_group_header(int number, std::string_view name);
    std::string task_group_assignment(int number, std::string_view key, std::string_view raw);
    std::string close_task_group();
    std::string close_open();
    std::string enter_section(int number, std::size_t section, std::string_view shown);
    std::string check_plan();
    std::string check_script_names();
    std::string check_one_script_names();
    std::string fog_assignment(int number, std::string_view key, std::string_view raw);
    int fog_line_{0};

    /// Which table the lines being read belong to.
    enum class Open : std::uint8_t {
        Nothing,
        Group,
        Player,
        Enemy,
        Script,
        Points,
        Wave,
        Economy,
        Maintain, ///< G169: `[script.maintain]`
        Hold,
        Scrap,     ///< G109: `[[scrap]]`
        TaskGroup, ///< G170: the last of `script().groups` is the one being read
        Layout,    ///< G85: the last of `script().layouts` is the one being read
        Fog        ///< G86: `[fog]`
    };

    /// By section, as `parts_` is: `[script]`, `[script.alien]`, `[script.human]`.
    std::array<std::vector<std::string>, 3> known_waves_{};
    bool plan_{false}; ///< G174: the file is a plan, swapped in: it sets up no battle
    sim::ScenarioData data_{};
    Pending pending_{};
    Open open_{Open::Nothing};
    int side_units_{0};
    /// G99: the groups of one side's own, totalled; the file writes `[[group]]` OR these.
    std::array<int, 2> own_units_{};
    bool own_groups_{false};
    int shared_group_line_{0}; ///< the first `[[group]]`, and the first per-side group header
    int own_group_line_{0};
    std::string shared_group_name_{};
    std::string own_group_name_{};
    std::array<int, 2> own_first_line_{}; ///< the first `[[human.group]]`, `[[alien.group]]`
    std::array<int, 2> seat_line_{};      ///< where each side's `player = true` was said
    std::array<int, 2> force_line_{};     ///< where each side's `force` was said
    /// A side table opens once; where it did, and the keys it has said.
    std::array<int, 2> side_header_{};
    std::array<std::array<bool, kSideKeys.size()>, 2> side_seen_{};
    PendingWave wave_{};
    PendingHold hold_{};
    PendingPile pile_{};
    int pile_pieces_{0}; ///< pieces in the piles read so far, against `kMaxPilePieces`
    /// G97: what is read of ONE script section -- the lines its things opened on and which keys
    /// they have said. There are three sections (`[script]`, `[script.alien]`, `[script.human]`),
    /// each read exactly as `[script]` always was, so each keeps its own.
    struct ScriptPart {
        std::vector<int> hold_lines{}; ///< the line each finished hold opened on
        std::vector<int> wave_lines{}; ///< the line each finished wave opened on
        std::vector<int> point_lines{};
        std::vector<int> group_lines{};   ///< G170: the line each task group opened on
        std::array<bool, 2> group_seen{}; ///< G170: of the last one: units, home said
        std::vector<int> layout_lines{};  ///< the line each layout opened on
        std::vector<std::array<bool, 3>> layout_seen{}; ///< recycler, turrets, tanks said
        int script_line{0};
        std::array<int, 3> points_line{}; ///< G93: where each frame's table opened, by PointFrame
        int economy_line{0};
        int maintain_line{0}; ///< G169
        int deploy_line{0};
        std::array<bool, 3> economy_seen{};
    };
    std::array<ScriptPart, 3> parts_{};
    /// G97: the section being read: 0 is `[script]`, 1 `[script.alien]`, 2 `[script.human]`.
    std::size_t section_{0};
    /// G97: the first header of each spelling, so a file that uses both is refused by name.
    int legacy_line_{0};
    int sided_line_{0};
    std::string legacy_name_{};
    std::string sided_name_{};
    sim::PointFrame points_frame_{sim::PointFrame::Absolute}; ///< the points table being read

    [[nodiscard]] ScriptPart& part() { return parts_.at(section_); }
    [[nodiscard]] sim::Script& script() {
        return section_ == 0 ? data_.script
                             : (section_ == 1 ? data_.script_alien : data_.script_human);
    }

    [[nodiscard]] sim::SideStart& side_start() {
        return open_ == Open::Player ? data_.player : data_.enemy;
    }
    [[nodiscard]] std::size_t side_index() const { return open_ == Open::Player ? 0 : 1; }
};

std::string Reader::line(int number, std::string_view text) {
    text = trim(text);
    if (text.empty() || text.front() == '#') {
        return {};
    }
    return text.front() == '[' ? header(number, text) : assignment(number, text);
}

/// G174: why a plan may not say `what`, a table or a key that is none of the script's.
std::string sets_up_a_battle(std::string_view what) {
    return "'" + std::string(what)
           + "' is not a plan's to say: a plan is swapped into a battle already being fought, "
             "so it has the [script...] tables and nothing that sets a battle up (groups, [human], "
             "[alien], [fog], [[scrap]], a seed, a light)";
}

/// G97: `[script.alien.points]` is `[script.points]` of the alien section. Returns the section
/// (0: not a sided spelling, 1: alien, 2: human) and writes the header as `[script]` spells it.
std::size_t sided_section(std::string_view name, std::string& canon) {
    std::size_t lead = 0;
    while (lead < name.size() && name[lead] == '[') {
        ++lead;
    }
    const std::string_view rest = name.substr(lead);
    constexpr std::array<std::string_view, 2> kSides{"script.alien", "script.human"};
    for (std::size_t i = 0; i < kSides.size(); ++i) {
        const std::string_view side = kSides.at(i);
        if (rest.starts_with(side)
            && (rest.size() == side.size() || rest[side.size()] == '.'
                || rest[side.size()] == ']')) {
            canon = std::string(name.substr(0, lead)) + "script"
                    + std::string(rest.substr(side.size()));
            return i + 1;
        }
    }
    canon = std::string(name);
    return 0;
}

/// Ends whatever table is being read.
std::string Reader::close_open() {
    for (auto close : {&Reader::close_wave, &Reader::close_hold, &Reader::close_task_group,
                       &Reader::close_pile, &Reader::close_group}) {
        if (std::string error = (this->*close)(); !error.empty()) {
            return error;
        }
    }
    return {};
}

std::string Reader::header(int number, std::string_view text) {
    const std::string_view shown = trim(text.substr(0, text.find('#')));
    std::string canon;
    const std::size_t section = sided_section(shown, canon);
    const std::string_view name = canon;
    if (plan_ && !name.starts_with("[script") && !name.starts_with("[[script")) {
        return at_line(number, sets_up_a_battle(shown));
    }
    const bool group
        = name == kGroupHeader || name == kHumanGroupHeader || name == kAlienGroupHeader;
    const bool player = name == kHumanHeader; // the side the sim calls Player
    const bool script = name == kScriptHeader;
    const bool points
        = name == kPointsHeader || name == kAlienPointsHeader || name == kHumanPointsHeader;
    const bool wave = name == kWaveHeader;
    const bool economy = name == kEconomyHeader;
    const bool maintain = name == kMaintainHeader;
    const bool hold = name == kHoldHeader;
    const bool fog = name == kFogHeader;
    const bool scrap = name == kScrapHeader;
    const bool task_group = name.starts_with(kTaskGroupPrefix);
    if (task_group || name.starts_with(kLayoutPrefix)) {
        if (std::string error = close_open(); !error.empty()) {
            return error;
        }
        if (std::string error = enter_section(number, section, shown); !error.empty()) {
            return error;
        }
        return task_group ? task_group_header(number, name) : layout_header(number, name);
    }
    if (!group && !player && !script && !points && !wave && !economy && !maintain && !hold && !fog
        && !scrap && name != kAlienHeader) {
        std::string tables;
        for (std::size_t i = 0; i < kTables.size(); ++i) {
            tables += i == 0 ? "" : (i + 1 == kTables.size() ? " and " : ", ");
            tables += kTables.at(i).header;
        }
        // G92: the old side names are refused by name, saying what the word is now.
        if (name == "[" + std::string(kOldEnemyName) + "]") {
            return at_line(number, "the table '[enemy]' is now '[alien]': the sides are called "
                                   "alien and human in a scenario file");
        }
        if (name == "[" + std::string(kOldPlayerName) + "]") {
            return at_line(number, "the table '[player]' is now '[human]': the sides are called "
                                   "alien and human in a scenario file");
        }
        return at_line(number,
                       "unknown table '" + std::string(shown) + "': the tables are " + tables);
    }
    if (std::string error = close_open(); !error.empty()) {
        return error;
    }
    if (script || points || wave || economy || maintain || hold) {
        if (std::string error = enter_section(number, section, shown); !error.empty()) {
            return error;
        }
    }
    if (group) {
        if (std::string error = enter_groups(number, shown, name != kGroupHeader); !error.empty()) {
            return error;
        }
        pending_ = Pending{};
        pending_.header_line = number;
        pending_.side = name == kGroupHeader ? 0 : (name == kHumanGroupHeader ? 1 : 2);
        open_ = Open::Group;
        return {};
    }
    if (scrap) {
        pile_ = PendingPile{};
        pile_.header_line = number;
        pile_.pile.line = number;
        open_ = Open::Scrap;
        return {};
    }
    if (fog) {
        if (fog_line_ != 0) {
            return at_line(number, "'[fog]' is given twice (first on line "
                                       + std::to_string(fog_line_) + ")");
        }
        fog_line_ = number;
        open_ = Open::Fog;
        return {};
    }
    if (hold) {
        hold_ = PendingHold{};
        hold_.header_line = number;
        open_ = Open::Hold;
        return {};
    }
    if (wave) {
        wave_ = PendingWave{};
        wave_.header_line = number;
        open_ = Open::Wave;
        return {};
    }
    if (points) {
        points_frame_ = name == kAlienPointsHeader   ? sim::PointFrame::Alien
                        : name == kHumanPointsHeader ? sim::PointFrame::Human
                                                     : sim::PointFrame::Absolute;
        int& first = part().points_line.at(static_cast<std::size_t>(points_frame_));
        if (first != 0) {
            return at_line(number, "'" + std::string(shown) + "' is given twice (first on line "
                                       + std::to_string(first) + ")");
        }
        first = number;
        open_ = Open::Points;
        return {};
    }
    if (script || economy || maintain) {
        int& first = script    ? part().script_line
                     : economy ? part().economy_line
                               : part().maintain_line;
        if (first != 0) {
            return at_line(number, "'" + std::string(shown) + "' is given twice (first on line "
                                       + std::to_string(first) + ")");
        }
        first = number;
        if (economy) {
            this->script().economy_written = true; // G128: written, even if it says nothing
        }
        if (maintain) {
            this->script().maintain_written = true; // G169: likewise
        }
        open_ = script ? Open::Script : (economy ? Open::Economy : Open::Maintain);
        return {};
    }
    open_ = player ? Open::Player : Open::Enemy;
    if (side_header_.at(side_index()) != 0) {
        return at_line(number, "'" + std::string(name) + "' is given twice (first on line "
                                   + std::to_string(side_header_.at(side_index())) + ")");
    }
    side_header_.at(side_index()) = number;
    return {};
}

/// G99: a header of a group table. A file spells its groups ONE way -- `[[group]]` (one list for
/// both sides, the alien's offsets mirrored) or `[[human.group]]` / `[[alien.group]]` (each side
/// its own) -- and the header that makes it both is refused, by name, with the line of the first.
std::string Reader::enter_groups(int number, std::string_view shown, bool own) {
    int& first = own ? own_group_line_ : shared_group_line_;
    std::string& first_name = own ? own_group_name_ : shared_group_name_;
    if (first == 0) {
        first = number;
        first_name = std::string(shown);
    }
    const int other = own ? shared_group_line_ : own_group_line_;
    if (other != 0) {
        return at_line(number,
                       "'" + std::string(shown) + "' cannot share a file with '"
                           + (own ? shared_group_name_ : own_group_name_) + "' (line "
                           + std::to_string(other)
                           + "): write the groups as [[group]] (one list for both sides, the "
                             "alien's offsets mirrored) or as [[human.group]] and [[alien.group]] "
                             "(each side its own, from its own base), not both");
    }
    own_groups_ = own;
    return {};
}

/// G97: a header of a script table. A file spells its script ONE way -- `[script]` (the side the
/// player is not driving) or `[script.alien]` / `[script.human]` (one section per side) -- and
/// the header that makes it both is refused, by name, with the line of the first.
std::string Reader::enter_section(int number, std::size_t section, std::string_view shown) {
    int& first = section == 0 ? legacy_line_ : sided_line_;
    std::string& first_name = section == 0 ? legacy_name_ : sided_name_;
    if (first == 0) {
        first = number;
        first_name = std::string(shown);
    }
    const int other = section == 0 ? sided_line_ : legacy_line_;
    if (other != 0) {
        return at_line(number,
                       "'" + std::string(shown) + "' cannot share a file with '"
                           + (section == 0 ? sided_name_ : legacy_name_) + "' (line "
                           + std::to_string(other)
                           + "): write the script as [script] (the side you are not driving) or "
                             "as [script.alien] and [script.human] (one section for each side)");
    }
    section_ = section;
    data_.script_sided = data_.script_sided || section != 0;
    return {};
}

std::string Reader::assignment(int number, std::string_view text) {
    const std::size_t equals = text.find('=');
    if (equals == std::string_view::npos) {
        return at_line(number, "expected 'key = value' or a [[group]] header");
    }
    if (open_ == Open::Nothing && plan_) {
        return at_line(number, sets_up_a_battle(trim(text.substr(0, equals))));
    }
    if (open_ == Open::Nothing) {
        return at_line(number, "a key outside a table: open one with [[group]], [human], "
                               "[alien] or a script table first");
    }
    const std::string_view key = trim(text.substr(0, equals));
    if (open_ == Open::Script) {
        return at_line(number, "'[script]' (and '[script.alien]', '[script.human]') has no keys of "
                               "its own: the points go under [script.points], the economy "
                               "under [script.economy] and each wave under [[script.waves]] "
                               "(or the same with .alien or .human after 'script')");
    }
    if (open_ == Open::Fog) {
        return fog_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::TaskGroup) {
        return task_group_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::Layout) {
        return layout_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::Economy) {
        return economy_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::Maintain) {
        return maintain_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::Points) {
        return point_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::Wave) {
        return wave_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::Scrap) {
        return pile_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ == Open::Hold) {
        return hold_assignment(number, key, text.substr(equals + 1));
    }
    if (open_ != Open::Group) {
        return side_assignment(number, key, text.substr(equals + 1));
    }
    if (key == "weapon" && pending_.side == 0) {
        return at_line(number, "'weapon' is not a field: a weapon is a property of the kind, and "
                               "a per-unit loadout is not built yet");
    }
    if (key == "key") {
        return at_line(number, "'key' is not a field: a group's function key follows its order in "
                               "the file");
    }
    const std::span<const KeySpec> keys = pending_.side == 0
                                              ? std::span<const KeySpec>(kGroupKeys)
                                              : std::span<const KeySpec>(kSideGroupKeys);
    const std::size_t index = key_index(keys, key);
    if (index == keys.size()) {
        return at_line(number,
                       "unknown key '" + std::string(key) + "': a group has " + key_list(keys));
    }
    if (pending_.seen.at(index)) {
        return at_line(number, "'" + std::string(key) + "' is given twice in one group");
    }
    Value value;
    if (const std::string error = read_value(text.substr(equals + 1), value); !error.empty()) {
        return at_line(number, "'" + std::string(key) + "': " + error);
    }
    return store(number, index, value);
}

/// A key of `[fog]` (G86): `enabled = true|false`.
std::string Reader::fog_assignment(int number, std::string_view key, std::string_view raw) {
    if (key_index(kFogKeys, key) == kFogKeys.size()) {
        return at_line(number, "unknown key '" + std::string(key) + "' in [fog]: it has "
                                   + key_list(kFogKeys));
    }
    Value value;
    if (const std::string error = read_value(raw, value); !error.empty()) {
        return at_line(number, "'enabled': " + error);
    }
    if (value.quoted || (value.text != "true" && value.text != "false")) {
        return at_line(number, "'enabled' wants true or false");
    }
    data_.sight = value.text == "true";
    return {};
}

/// G93: the header of the table a point of `frame` is written under.
constexpr std::string_view frame_header(sim::PointFrame frame) {
    return frame == sim::PointFrame::Alien   ? kAlienPointsHeader
           : frame == sim::PointFrame::Human ? kHumanPointsHeader
                                             : kPointsHeader;
}

/// `name = [x, y]` under [script.points]: a tile of the map. G93: under `.of.alien` / `.of.human`,
/// `name = [dx, dy]`: tiles from that side's base.
std::string Reader::point_assignment(int number, std::string_view key, std::string_view raw) {
    const bool bare = !key.empty() && std::all_of(key.begin(), key.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
               || c == '_' || c == '-';
    });
    if (!bare) {
        return at_line(number, "a point's name is letters, digits, '_' and '-', got '"
                                   + std::string(key) + "'");
    }
    if (key == kScriptEnemyName) {
        return at_line(number, "'human' is the human base in a wave's 'to', and cannot also "
                               "be a point's name");
    }
    const std::string_view this_table = frame_header(points_frame_);
    for (std::size_t i = 0; i < script().points.size(); ++i) {
        const sim::ScriptPoint& point = script().points[i];
        if (point.name != key) {
            continue;
        }
        if (point.frame == points_frame_) {
            return at_line(number, "point '" + std::string(key) + "' is given twice");
        }
        // G93: one name, one frame. Both places are named, so neither has to be hunted for.
        return at_line(number,
                       "point '" + std::string(key)
                           + "' is in two frames: " + std::string(frame_header(point.frame))
                           + " (line " + std::to_string(part().point_lines.at(i)) + ") and "
                           + std::string(this_table)
                           + "; a name has one frame, and waves, holds and layouts could not "
                             "tell which is meant");
    }
    std::vector<Value> items;
    if (const std::string error = read_array(raw, items); !error.empty()) {
        return at_line(number, "point '" + std::string(key) + "': " + error);
    }
    std::array<int, 2> tile{};
    if (items.size() != 2 || items[0].quoted || items[1].quoted
        || !parse_number(items[0].text, tile[0]) || !parse_number(items[1].text, tile[1])) {
        return at_line(number,
                       "point '" + std::string(key) + "' wants two whole numbers, "
                           + (points_frame_ == sim::PointFrame::Absolute ? "[x, y]" : "[dx, dy]"));
    }
    if (points_frame_ == sim::PointFrame::Absolute) {
        if (tile[0] < 0 || tile[1] < 0 || tile[0] >= sim::kMapTiles || tile[1] >= sim::kMapTiles) {
            return at_line(number, "point '" + std::string(key) + "' [" + std::to_string(tile[0])
                                       + ", " + std::to_string(tile[1])
                                       + "] is off the map: tiles run 0.."
                                       + std::to_string(sim::kMapTiles - 1));
        }
    } else if (std::abs(tile[0]) >= sim::kMapTiles || std::abs(tile[1]) >= sim::kMapTiles) {
        // Where a base is is the map's to say (not known here); but no base can bring THIS onto a
        // map the size of the biggest one. The exact bound is `resolve_points`', at load.
        return at_line(number, "point '" + std::string(key) + "' [" + std::to_string(tile[0]) + ", "
                                   + std::to_string(tile[1]) + "] is further from a base than the "
                                   + std::to_string(sim::kMapTiles)
                                   + "-tile map is wide: offsets run "
                                   + std::to_string(1 - sim::kMapTiles) + ".."
                                   + std::to_string(sim::kMapTiles - 1));
    }
    script().points.push_back(sim::ScriptPoint{std::string(key), tile[0], tile[1], points_frame_});
    part().point_lines.push_back(number);
    return {};
}

/// Why `build` (G82) and `[script.maintain]` (G169) refuse a kind no queue takes.
constexpr const char* kCannotBeBuilt = " cannot be built: it has no price or no build time, so no "
                                       "factory's queue takes it";

/// A key of `[script.economy]` (G82): deploy, mine, build.
std::string Reader::economy_assignment(int number, std::string_view key, std::string_view raw) {
    const std::string who = "'" + std::string(key) + "'";
    sim::ScriptEconomy& economy = script().economy;
    const std::size_t index = key_index(kEconomyKeys, key); // deploy 0, mine 1, build 2
    if (index == kEconomyKeys.size()) {
        return at_line(number, "unknown key " + who + " in [script.economy]: it has "
                                   + key_list(kEconomyKeys));
    }
    if (part().economy_seen.at(index)) {
        return at_line(number, who + " is given twice in [script.economy]");
    }
    part().economy_seen.at(index) = true;
    if (index == 2) {
        std::vector<Value> items;
        if (const std::string error = read_array(raw, items); !error.empty()) {
            return at_line(number, who + ": " + error);
        }
        for (const Value& item : items) {
            const auto found
                = std::find_if(kKindNames.begin(), kKindNames.end(),
                               [&](const KindName& entry) { return entry.name == item.text; });
            if (!item.quoted || found == kKindNames.end()) {
                return at_line(number, "unknown kind " + describe(item)
                                           + " in 'build': the kinds are " + kind_names());
            }
            if (!sim::is_queueable(found->kind)) {
                return at_line(number, "'" + std::string(item.text) + "'" + kCannotBeBuilt);
            }
            economy.build.push_back(found->kind);
        }
        // G128: `build = []` is legal and means STOP building (a reload carries it through);
        // leaving the whole table out means KEEP what is running.
        return {};
    }
    Value value;
    if (const std::string error = read_value(raw, value); !error.empty()) {
        return at_line(number, who + ": " + error);
    }
    if (index == 1) {
        if (value.quoted || (value.text != "true" && value.text != "false")) {
            return at_line(number, "'mine' wants true or false, got " + describe(value));
        }
        economy.mine = value.text == "true";
        return {};
    }
    if (!value.quoted || value.text.empty()) {
        return at_line(number,
                       "'deploy' wants the double-quoted name of a point, got " + describe(value));
    }
    economy.deploy = std::string(value.text);
    part().deploy_line = number;
    return {};
}

/// G169: `KIND = COUNT` under `[script.maintain]`. The order of the lines is the priority, so it is
/// the order they are kept in; there is no key that says it a second time. G199: `KIND:WEAPON`
/// keeps that many with THAT gun, and `turret = 2` beside `turret:rocket = 2` is four turrets.
std::string Reader::maintain_assignment(int number, std::string_view key, std::string_view raw) {
    const std::string who = "'" + std::string(key) + "'";
    const std::size_t colon = key.find(':');
    const std::string_view kind = key.substr(0, colon);
    const auto found = std::find_if(kKindNames.begin(), kKindNames.end(),
                                    [&](const KindName& entry) { return entry.name == kind; });
    if (found == kKindNames.end()) {
        return at_line(number, "unknown kind " + who
                                   + " in [script.maintain]: each line is KIND = COUNT, and the "
                                     "kinds are "
                                   + kind_names());
    }
    if (!sim::is_queueable(found->kind)) {
        return at_line(number, who + kCannotBeBuilt);
    }
    sim::WeaponId weapon{};
    if (colon != std::string_view::npos) {
        if (const std::string error = read_mount(found->kind, key.substr(colon + 1), weapon);
            !error.empty()) {
            return at_line(number, error);
        }
    }
    std::vector<sim::ScriptMinimum>& lines = script().maintain;
    int total = 0;
    for (const sim::ScriptMinimum& line : lines) {
        if (line.kind == found->kind && line.weapon == weapon) {
            return at_line(number, who + " is given twice in [script.maintain]");
        }
        total += line.count;
    }
    Value value;
    if (const std::string error = read_value(raw, value); !error.empty()) {
        return at_line(number, who + ": " + error);
    }
    int count = 0;
    if (value.quoted || !parse_number(value.text, count) || count < 1) {
        return at_line(number, who + " wants a whole number, 1 or more, got " + describe(value)
                                   + " (leave the line out to keep none)");
    }
    if (count > sim::kMaxSideUnits - total) { // (not `total + count`, which could overflow)
        return at_line(number, who + " brings the minimums to "
                                   + std::to_string(static_cast<std::int64_t>(total) + count)
                                   + " units, and the most a side may have is "
                                   + std::to_string(sim::kMaxSideUnits));
    }
    lines.push_back(sim::ScriptMinimum{found->kind, count, weapon});
    return {};
}

/// A key of a wave: name, at, after, delay, to, units, who, from, every, why.
std::string Reader::wave_assignment(int number, std::string_view key, std::string_view raw) {
    const std::string who = "'" + std::string(key) + "'";
    const auto once = [&](bool& seen) -> std::string {
        if (seen) {
            return at_line(number, who + " is given twice in one wave");
        }
        seen = true;
        return {};
    };
    sim::ScriptWave& wave = wave_.wave;
    if (key == "units") {
        if (std::string error = once(wave_.has_units); !error.empty()) {
            return error;
        }
        std::vector<Value> items;
        if (const std::string error = read_array(raw, items); !error.empty()) {
            return at_line(number, who + ": " + error);
        }
        for (const Value& item : items) {
            const auto found
                = std::find_if(kKindNames.begin(), kKindNames.end(),
                               [&](const KindName& entry) { return entry.name == item.text; });
            if (!item.quoted || found == kKindNames.end()) {
                return at_line(number, "unknown kind " + describe(item)
                                           + " in 'units': the kinds are " + kind_names());
            }
            if (sim::has_footprint(found->kind)) {
                return at_line(number, "'" + std::string(item.text)
                                           + "' is a building: a wave is units that can drive");
            }
            wave.units.push_back(found->kind);
        }
        if (wave.units.empty()) {
            return at_line(number, "'units' is empty: a wave needs at least one unit");
        }
        return {};
    }
    Value value;
    if (key_index(kWaveKeys, key) == kWaveKeys.size()) {
        return at_line(number, "unknown key " + who + ": a wave has " + key_list(kWaveKeys));
    }
    if (const std::string error = read_value(raw, value); !error.empty()) {
        return at_line(number, who + ": " + error);
    }
    if (key == "at" || key == "delay" || key == "every") {
        int ticks = 0;
        if (value.quoted || !parse_number(value.text, ticks)) {
            return at_line(number,
                           who + " wants an integer number of ticks, got " + describe(value));
        }
        if (ticks < 0 || ticks > static_cast<int>(sim::kMaxScriptTick)) {
            return at_line(number, who + " is " + std::to_string(ticks) + ", outside 0.."
                                       + std::to_string(sim::kMaxScriptTick));
        }
        if (key == "at") {
            if (plan_) {
                return at_line(number,
                               "'at' is a tick of the battle, and a plan may go live at any "
                               "moment: write 'delay', the ticks after this plan goes live "
                               "(or after the wave named in 'after')");
            }
            if (wave.at.has_value()) {
                return at_line(number, "'at' is given twice in one wave");
            }
            wave.at = static_cast<sim::Tick>(ticks);
        } else if (key == "every") {
            if (std::string error = once(wave_.has_every); !error.empty()) {
                return error;
            }
            if (ticks < 1) {
                return at_line(number, "'every' is " + std::to_string(ticks)
                                           + ": a wave that repeats needs a positive number of "
                                             "ticks between its sendings");
            }
            wave.every = static_cast<sim::Tick>(ticks);
        } else {
            if (std::string error = once(wave_.has_delay); !error.empty()) {
                return error;
            }
            wave.delay = static_cast<sim::Tick>(ticks);
        }
        return {};
    }
    if (!value.quoted) {
        return at_line(number, who + " wants a double-quoted string, got " + describe(value));
    }
    if (key == "name") {
        if (std::string error = once(wave_.has_name); !error.empty()) {
            return error;
        }
        for (const sim::ScriptWave& done : script().waves) {
            if (done.name == value.text) {
                return at_line(number, "a wave called \"" + std::string(value.text)
                                           + "\" is already written");
            }
        }
        wave.name = std::string(value.text);
    } else if (key == "after") {
        if (std::string error = once(wave_.has_after); !error.empty()) {
            return error;
        }
        wave.after = std::string(value.text);
    } else if (key == "when") {
        if (std::string error = once(wave_.has_when); !error.empty()) {
            return error;
        }
        // G127: the closed list, read from its one table; an unknown cause is refused with it.
        const auto cause
            = std::find_if(sim::kWhenCauses.begin(), sim::kWhenCauses.end(),
                           [&](const sim::WhenCause& c) { return c.name == value.text; });
        if (cause == sim::kWhenCauses.end()) {
            // G172: a word of the alphabet that is not a wave's is refused as what it is.
            const auto fact
                = std::find_if(sim::kFacts.begin(), sim::kFacts.end(),
                               [&](const sim::FactRow& row) { return row.name == value.text; });
            if (fact != sim::kFacts.end()) {
                return at_line(number, "\"" + std::string(fact->name) + "\" is "
                                           + (fact->sort == sim::FactSort::Situation
                                                  ? "a situation (" + std::string(fact->means)
                                                        + "), and no wave is sent on one"
                                                  : "no cause: a wave sent once another was says "
                                                    "'after'")
                                           + ". 'when' is one of " + when_causes());
            }
            return at_line(number,
                           "'when' is one of " + when_causes() + ", got " + describe(value));
        }
        wave.when = cause->when;
    } else if (key == "from") {
        if (std::string error = once(wave_.has_from); !error.empty()) {
            return error;
        }
        if (std::find(kFromNames.begin(), kFromNames.end(), value.text) == kFromNames.end()) {
            return at_line(number, "'from' is \"built\" (what the factory makes) or \"start\" "
                                   "(the default: units standing at the base), got "
                                       + describe(value));
        }
        wave.built = value.text == kFromNames.back();
    } else if (key == "who" || key == "why") { // G170
        if (std::string error = once(key == "who" ? wave_.has_who : wave_.has_why);
            !error.empty()) {
            return error;
        }
        (key == "who" ? wave.who : wave.why) = std::string(value.text);
    } else {
        if (std::string error = once(wave_.has_to); !error.empty()) {
            return error;
        }
        wave.to = std::string(value.text);
    }
    return {};
}

/// Ends the wave being read, if any: what it must say, it must have said.
std::string Reader::close_wave() {
    if (open_ != Open::Wave) {
        return {};
    }
    const int line = wave_.header_line;
    const sim::ScriptWave& wave = wave_.wave;
    const std::string label = wave_.has_name ? "wave \"" + wave.name + "\"" : "this wave";
    if (!wave_.has_name) {
        return at_line(line, "this wave has no 'name'");
    }
    if (!wave_.has_to) {
        return at_line(line, label + " has no 'to': a point's name, or \"human\"");
    }
    if (wave_.has_who && (wave_.has_units || wave_.has_from)) { // G170
        return at_line(line, label + " says both 'who' and '" + (wave_.has_units ? "units" : "from")
                                 + "': a task group's wave is made of the group's units, so it "
                                   "names none and says nothing of where they come from");
    }
    if (!wave_.has_units && !wave_.has_who) {
        return at_line(line, label + " has no 'units', and no 'who' to say which task group goes");
    }
    {
        // G95: exactly one of three says when. The refusal names which were said.
        std::vector<std::string> said;
        if (wave.at.has_value()) {
            said.emplace_back("'at'");
        }
        const bool lost = wave.when == sim::WaveWhen::WaveLost;
        if (wave_.has_after && !lost) { // G162: there it says WHICH wave, not when
            said.emplace_back("'after'");
        }
        if (wave_.has_when) {
            said.emplace_back("'when'");
        }
        if (said.size() > 1) {
            std::string all;
            for (std::size_t i = 0; i < said.size(); ++i) {
                all += (i == 0 ? "" : (i + 1 == said.size() ? " and " : ", ")) + said.at(i);
            }
            return at_line(line, label + " says both " + all + ": exactly one says when");
        }
        // G174: `delay` alone says when too: that long after the script went live.
        if (said.empty() && !wave_.has_delay) {
            return at_line(line, label
                                     + " says neither 'at', 'after' nor 'when': exactly one "
                                       "says when (or 'delay' alone: that many ticks after this "
                                       "script goes live)");
        }
        if (wave_.has_after && wave.after.empty()) {
            return at_line(line, label + " comes 'after' \"\", which names no wave");
        }
        if (wave_.has_delay && !said.empty() && !wave_.has_after) {
            return at_line(line, label + " says both " + said.front()
                                     + " and 'delay': a delay is counted from the wave named in "
                                       "'after', or, alone, from when this script goes live");
        }
    }
    if (wave.when == sim::WaveWhen::WaveLost) {
        const std::string cause = " is sent 'when' \"" + std::string(sim::kWhenWaveLost) + "\"";
        if (!wave_.has_after) {
            return at_line(line, label + cause
                                     + " and does not say which wave: name an earlier one with "
                                       "'after'");
        }
        if (wave_.has_delay) {
            return at_line(line,
                           label + cause
                               + ", the moment the wave it comes 'after' is lost: it takes no "
                                 "'delay'");
        }
    }
    if (wave_.has_every && !wave.built && !wave_.has_who) {
        return at_line(line, label
                                 + " has 'every' but is not 'from = \"built\"': only what the "
                                   "factory makes can keep coming (or a task group, with 'who')");
    }
    if (wave.built) {
        for (const sim::UnitKind kind : wave.units) {
            if (!sim::is_queueable(kind)) {
                const auto named
                    = std::find_if(kKindNames.begin(), kKindNames.end(),
                                   [kind](const KindName& e) { return e.kind == kind; });
                return at_line(line, label + " is 'from = \"built\"' but '"
                                         + std::string(named->name) + "' cannot be built");
            }
        }
    }
    script().waves.push_back(wave);
    part().wave_lines.push_back(line);
    open_ = Open::Nothing;
    return {};
}

/// `[script.groups.NAME]` (G170): opens a task group.
std::string Reader::task_group_header(int number, std::string_view name) {
    if (name.back() != ']') {
        return at_line(number, "unknown table '" + std::string(name) + "': it needs a closing ']'");
    }
    const std::string_view group
        = name.substr(kTaskGroupPrefix.size(), name.size() - kTaskGroupPrefix.size() - 1);
    const bool bare = !group.empty() && std::all_of(group.begin(), group.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
               || c == '_' || c == '-';
    });
    if (!bare) {
        return at_line(number, "a task group's name is letters, digits, '_' and '-', got '"
                                   + std::string(group) + "'");
    }
    for (std::size_t i = 0; i < script().groups.size(); ++i) {
        if (script().groups.at(i).name == group) {
            return at_line(number, "task group '" + std::string(group)
                                       + "' is given twice (first on line "
                                       + std::to_string(part().group_lines.at(i)) + ")");
        }
    }
    script().groups.push_back(sim::ScriptGroup{std::string(group), {}, {}});
    part().group_lines.push_back(number);
    part().group_seen = {};
    open_ = Open::TaskGroup;
    return {};
}

/// A key of a task group (G170): units, home.
std::string Reader::task_group_assignment(int number, std::string_view key, std::string_view raw) {
    sim::ScriptGroup& group = script().groups.back();
    const std::string who = "'" + std::string(key) + "'";
    const std::string in = " in task group '" + group.name + "'";
    const std::size_t index = key_index(kTaskGroupKeys, key); // units 0, home 1
    if (index == kTaskGroupKeys.size()) {
        return at_line(number, "unknown key " + who + in + ": a task group has "
                                   + key_list(kTaskGroupKeys));
    }
    if (part().group_seen.at(index)) {
        return at_line(number, who + " is given twice" + in);
    }
    part().group_seen.at(index) = true;
    if (index == 1) {
        Value value;
        if (const std::string error = read_value(raw, value); !error.empty()) {
            return at_line(number, who + in + ": " + error);
        }
        if (!value.quoted || value.text.empty()) {
            return at_line(number, who + in + " wants the double-quoted name of a point, got "
                                       + describe(value));
        }
        group.home = std::string(value.text);
        return {};
    }
    std::vector<Value> items;
    if (const std::string error = read_array(raw, items); !error.empty()) {
        return at_line(number, who + in + ": " + error);
    }
    for (const Value& item : items) {
        const auto found
            = std::find_if(kKindNames.begin(), kKindNames.end(),
                           [&](const KindName& entry) { return entry.name == item.text; });
        if (!item.quoted || found == kKindNames.end()) {
            return at_line(number, "unknown kind " + describe(item) + in + ": the kinds are "
                                       + kind_names());
        }
        const std::string kind = "'" + std::string(item.text) + "'" + in;
        if (sim::has_footprint(found->kind)) {
            return at_line(number, kind + " is a building: a task group is units that can drive");
        }
        if (!sim::is_armed(found->kind)) {
            return at_line(number, kind
                                       + " has no gun: a task group is sent to fight, and the "
                                         "workers have the economy");
        }
        group.units.push_back(found->kind);
    }
    if (group.units.empty()) {
        return at_line(number, who + " is empty" + in + ": it needs at least one unit");
    }
    return {};
}

/// Ends the task group being read, if any.
std::string Reader::close_task_group() {
    if (open_ != Open::TaskGroup) {
        return {};
    }
    if (script().groups.back().units.empty()) {
        return at_line(part().group_lines.back(),
                       "task group '" + script().groups.back().name + "' has no 'units'");
    }
    open_ = Open::Nothing;
    return {};
}

/// `[script.layouts.NAME]` (G85): opens a layout.
std::string Reader::layout_header(int number, std::string_view name) {
    constexpr std::string_view prefix = kLayoutPrefix;
    if (name.back() != ']') {
        return at_line(number, "unknown table '" + std::string(name) + "': it needs a closing ']'");
    }
    const std::string_view layout = name.substr(prefix.size(), name.size() - prefix.size() - 1);
    const bool bare = !layout.empty() && std::all_of(layout.begin(), layout.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
               || c == '_' || c == '-';
    });
    if (!bare) {
        return at_line(number, "a layout's name is letters, digits, '_' and '-', got '"
                                   + std::string(layout) + "'");
    }
    for (std::size_t i = 0; i < script().layouts.size(); ++i) {
        if (script().layouts.at(i).name == layout) {
            return at_line(number, "layout '" + std::string(layout)
                                       + "' is given twice (first on line "
                                       + std::to_string(part().layout_lines.at(i)) + ")");
        }
    }
    script().layouts.push_back(sim::ScriptLayout{std::string(layout), {}, {}, {}});
    part().layout_lines.push_back(number);
    part().layout_seen.push_back({});
    open_ = Open::Layout;
    return {};
}

/// A key of a layout (G85): recycler, turrets, tanks -- each names POINTS, never tiles.
std::string Reader::layout_assignment(int number, std::string_view key, std::string_view raw) {
    sim::ScriptLayout& layout = script().layouts.back();
    const std::string who = "'" + std::string(key) + "'";
    const std::string in = " in layout '" + layout.name + "'";
    const std::size_t index = key_index(kLayoutKeys, key); // recycler 0, turrets 1, tanks 2
    if (index == kLayoutKeys.size()) {
        return at_line(number,
                       "unknown key " + who + in + ": a layout has " + key_list(kLayoutKeys));
    }
    if (part().layout_seen.back().at(index)) {
        return at_line(number, who + " is given twice" + in);
    }
    part().layout_seen.back().at(index) = true;
    if (index == 0) {
        Value value;
        if (const std::string error = read_value(raw, value); !error.empty()) {
            return at_line(number, who + in + ": " + error);
        }
        if (!value.quoted) {
            return at_line(number,
                           who + in + " wants a double-quoted point name, got " + describe(value));
        }
        layout.recycler = std::string(value.text);
        return {};
    }
    std::vector<Value> items;
    if (const std::string error = read_array(raw, items); !error.empty()) {
        return at_line(number, who + in + ": " + error);
    }
    for (const Value& item : items) {
        if (!item.quoted) {
            return at_line(number, who + in + " wants quoted point names, got " + describe(item));
        }
        (index == 1 ? layout.turrets : layout.tanks).push_back(std::string(item.text));
    }
    return {};
}

/// A key of a hold (G84): at, units (or kinds), from.
std::string Reader::hold_assignment(int number, std::string_view key, std::string_view raw) {
    const std::string who = "'" + std::string(key) + "'";
    if (key == "units" || key == "kinds") {
        if (hold_.has_units) {
            return at_line(number, "a hold's kinds are given twice ('units' and 'kinds' are the "
                                   "same key)");
        }
        hold_.has_units = true;
        std::vector<Value> items;
        if (const std::string error = read_array(raw, items); !error.empty()) {
            return at_line(number, who + ": " + error);
        }
        for (const Value& item : items) {
            const auto found
                = std::find_if(kKindNames.begin(), kKindNames.end(),
                               [&](const KindName& entry) { return entry.name == item.text; });
            if (!item.quoted || found == kKindNames.end()) {
                return at_line(number, "unknown kind " + describe(item) + " in " + who
                                           + ": the kinds are " + kind_names());
            }
            if (sim::has_footprint(found->kind)) {
                return at_line(number, "'" + std::string(item.text)
                                           + "' is a building: a hold is units that can go there");
            }
            hold_.hold.units.push_back(found->kind);
        }
        if (hold_.hold.units.empty()) {
            return at_line(number, who + " is empty: a hold needs at least one unit");
        }
        return {};
    }
    if (key_index(kHoldKeys, key) == kHoldKeys.size()) {
        return at_line(number, "unknown key " + who + ": a hold has at, units (or kinds) and from");
    }
    Value value;
    if (const std::string error = read_value(raw, value); !error.empty()) {
        return at_line(number, who + ": " + error);
    }
    if (!value.quoted) {
        return at_line(number, who + " wants a double-quoted string, got " + describe(value));
    }
    bool& seen = key == "at" ? hold_.has_at : hold_.has_from;
    if (seen) {
        return at_line(number, who + " is given twice in one hold");
    }
    seen = true;
    (key == "at" ? hold_.hold.at : hold_.hold.from) = std::string(value.text);
    return {};
}

/// Ends the hold being read, if any.
std::string Reader::close_hold() {
    if (open_ != Open::Hold) {
        return {};
    }
    if (!hold_.has_at) {
        return at_line(hold_.header_line, "this hold has no 'at': a point's name");
    }
    if (!hold_.has_units) {
        return at_line(hold_.header_line, "the hold at \"" + hold_.hold.at + "\" has no 'units'");
    }
    script().holds.push_back(hold_.hold);
    part().hold_lines.push_back(hold_.header_line);
    open_ = Open::Nothing;
    return {};
}

/// A key of `[[scrap]]` (G109): `x`, `y`, `count`, each at most once.
std::string Reader::pile_assignment(int number, std::string_view key, std::string_view raw) {
    const std::string who = "'" + std::string(key) + "'";
    if (key_index(kPileKeys, key) == kPileKeys.size()) {
        return at_line(number,
                       "unknown key " + who + " in [[scrap]]: a pile has " + key_list(kPileKeys));
    }
    bool& seen = key == "x" ? pile_.has_x : (key == "y" ? pile_.has_y : pile_.has_count);
    if (seen) {
        return at_line(number, who + " is given twice in one pile");
    }
    seen = true;
    Value value;
    if (const std::string error = read_value(raw, value); !error.empty()) {
        return at_line(number, who + ": " + error);
    }
    int amount = 0;
    if (value.quoted || !parse_number(value.text, amount)) {
        return at_line(number, who + " wants an integer, got " + describe(value));
    }
    if (key == "count") {
        if (amount < 1 || amount > sim::kMaxPileCount) {
            return at_line(number,
                           "'count' is " + std::to_string(amount) + ", outside "
                               + range_text(1, sim::kMaxPileCount)
                               + " (one piece to a tile of the 5 x 5 square a pile lies in)");
        }
        if (pile_pieces_ + amount > sim::kMaxPilePieces) {
            return at_line(number, "the piles total " + std::to_string(pile_pieces_ + amount)
                                       + " pieces, over " + std::to_string(sim::kMaxPilePieces)
                                       + ": the ground holds " + std::to_string(sim::kMaxScrap)
                                       + " and each side's litter may take "
                                       + std::to_string(sim::kMaxSideLitter));
        }
        pile_.pile.count = amount;
        return {};
    }
    // The map is `kMapTiles` wide at most; a smaller map's edge is the battle's to refuse
    // (`sim::check_scrap_piles`, with this line), since it is not known here. Off the map is a
    // refusal, never a clamp.
    if (amount < 0 || amount >= sim::kMapTiles) {
        return at_line(number, who + " is " + std::to_string(amount) + ", off the map: tiles run "
                                   + range_text(0, sim::kMapTiles - 1));
    }
    (key == "x" ? pile_.pile.x : pile_.pile.y) = amount;
    return {};
}

std::string Reader::close_pile() {
    if (open_ != Open::Scrap) {
        return {};
    }
    if (!pile_.has_x || !pile_.has_y) {
        return at_line(pile_.header_line, std::string("this [[scrap]] has no '")
                                              + (pile_.has_x ? "y" : "x")
                                              + "': a pile is placed at an x and a y, and has no "
                                                "side to be placed relative to");
    }
    pile_pieces_ += pile_.pile.count;
    if (pile_pieces_ > sim::kMaxPilePieces) {
        return at_line(pile_.header_line, "the piles total " + std::to_string(pile_pieces_)
                                              + " pieces, over "
                                              + std::to_string(sim::kMaxPilePieces));
    }
    data_.piles.push_back(pile_.pile);
    open_ = Open::Nothing;
    return {};
}

/// The cross-checks that need the whole file: every `to` is a point or "human", every `after`
/// names an EARLIER wave, and the alien units still fit.
/// G97: each of the three sections is checked as `[script]` always was; a name is looked for in
/// its own section only.
std::string Reader::check_script_names() {
    for (section_ = 0; section_ < parts_.size(); ++section_) {
        if (std::string error = check_one_script_names(); !error.empty()) {
            return error;
        }
    }
    section_ = 0;
    return {};
}

/// G170: a wave with neither `units` nor a group that exists sends nobody. (`units` is never empty
/// in a file, so a wave without them has said `who`.)
bool wave_names_no_group(const sim::Script& script, const sim::ScriptWave& wave) {
    return wave.units.empty()
           && std::none_of(script.groups.begin(), script.groups.end(),
                           [&](const sim::ScriptGroup& g) { return g.name == wave.who; });
}

std::string Reader::check_one_script_names() {
    sim::Script& script = this->script();
    const std::vector<std::string>& sent = known_waves_.at(section_);
    for (std::size_t i = 0; i < script.waves.size(); ++i) {
        script.waves.at(i).line = part().wave_lines.at(i); // G121: for a refusal made at go-live
    }
    int wave_units = 0;
    for (std::size_t i = 0; i < script.waves.size(); ++i) {
        const sim::ScriptWave& wave = script.waves.at(i);
        const int line = part().wave_lines.at(i);
        if (!wave.built) {
            wave_units += static_cast<int>(std::count_if(wave.units.begin(), wave.units.end(),
                                                         sim::is_commandable)); // G147
        } else {
            if (script.economy.build.empty() && script.maintain.empty()) {
                return at_line(line, "wave \"" + wave.name
                                         + "\" is 'from = \"built\"' and [script.economy] has no "
                                           "'build' list and there is no [script.maintain], so "
                                           "nothing will ever be built for it");
            }
            for (const sim::UnitKind kind : wave.units) {
                const bool kept = std::any_of( // G169: a minimum makes units too
                    script.maintain.begin(), script.maintain.end(),
                    [kind](const sim::ScriptMinimum& line) { return line.kind == kind; });
                if (!kept
                    && std::find(script.economy.build.begin(), script.economy.build.end(), kind)
                           == script.economy.build.end()) {
                    const auto named
                        = std::find_if(kKindNames.begin(), kKindNames.end(),
                                       [kind](const KindName& e) { return e.kind == kind; });
                    return at_line(line, "wave \"" + wave.name + "\" wants a '"
                                             + std::string(named->name)
                                             + "', which [script.economy]'s 'build' never makes "
                                               "and [script.maintain] never asks for");
                }
            }
        }
        if (wave_names_no_group(script, wave)) { // G170
            return at_line(line, "wave \"" + wave.name + "\" sends 'who' \"" + wave.who
                                     + "\", which is no task group of this script "
                                       "([script.groups.NAME])");
        }
        const bool known
            = wave.to == sim::kScriptEnemy || wave.to == sim::kScriptAlien
              || wave.to == sim::kScriptRelativeEnemy
              || std::any_of(script.points.begin(), script.points.end(),
                             [&](const sim::ScriptPoint& p) { return p.name == wave.to; });
        if (!known) {
            return at_line(line, "wave \"" + wave.name + "\" goes 'to' \"" + wave.to
                                     + "\", which is no point in [script.points] and not "
                                       "\"human\", \"alien\" or \"enemy\"");
        }
        if (!wave.after.empty()) { // none: an `at`, a cause, or (G174) a `delay` alone
            bool earlier = std::find(sent.begin(), sent.end(), wave.after) != sent.end();
            for (std::size_t j = 0; j < i; ++j) {
                earlier = earlier || script.waves.at(j).name == wave.after;
            }
            if (!earlier) {
                return at_line(line, "wave \"" + wave.name + "\" comes 'after' \"" + wave.after
                                         + "\", which is no wave written before it"
                                         + (sent.empty()
                                                ? std::string()
                                                : " and none an earlier script version has sent"));
            }
        }
    }
    // G121: a SIDED section's owner is known now, so "enemy" resolves and a plan that names its own
    // side is refused here; `[script]`'s owner is the driven side's to decide (`choose_script`).
    if (section_ != 0) {
        if (std::string error = sim::resolve_wave_sides(
                script, section_ == 1, section_ == 1 ? "[script.alien]" : "[script.human]");
            !error.empty()) {
            return error;
        }
    }
    for (std::size_t i = 0; i < script.layouts.size(); ++i) {
        const sim::ScriptLayout& layout = script.layouts.at(i);
        const int line = part().layout_lines.at(i);
        if (layout.recycler.empty() && layout.turrets.empty() && layout.tanks.empty()) {
            return at_line(line, "layout '" + layout.name
                                     + "' places nothing: it needs a recycler, turrets or tanks");
        }
        std::vector<std::string> named = layout.turrets;
        named.insert(named.end(), layout.tanks.begin(), layout.tanks.end());
        if (!layout.recycler.empty()) {
            named.push_back(layout.recycler);
        }
        for (const std::string& point : named) {
            if (!std::any_of(script.points.begin(), script.points.end(),
                             [&](const sim::ScriptPoint& p) { return p.name == point; })) {
                return at_line(line, "layout '" + layout.name + "' names point '" + point
                                         + "', which is no point in [script.points]");
            }
        }
    }
    for (std::size_t i = 0; i < script.holds.size(); ++i) {
        const sim::ScriptHold& hold = script.holds.at(i);
        const int line = part().hold_lines.at(i);
        if (!std::any_of(script.points.begin(), script.points.end(),
                         [&](const sim::ScriptPoint& p) { return p.name == hold.at; })) {
            return at_line(line, "the hold is 'at' \"" + hold.at
                                     + "\", which is no point in [script.points]");
        }
        if (!hold.from.empty()
            && !std::any_of(script.waves.begin(), script.waves.end(),
                            [&](const sim::ScriptWave& w) { return w.name == hold.from; })
            && std::find(sent.begin(), sent.end(), hold.from) == sent.end()) {
            return at_line(line, "the hold at \"" + hold.at + "\" is 'from' \"" + hold.from
                                     + "\", which is no wave of this script");
        }
    }
    for (std::size_t i = 0; i < script.groups.size(); ++i) { // G170
        const sim::ScriptGroup& group = script.groups.at(i);
        if (!group.home.empty()
            && std::none_of(script.points.begin(), script.points.end(),
                            [&](const sim::ScriptPoint& p) { return p.name == group.home; })) {
            return at_line(part().group_lines.at(i),
                           "task group '" + group.name + "' has its 'home' at \"" + group.home
                               + "\", which is no point in [script.points]");
        }
    }
    if (!script.economy.deploy.empty()) {
        const bool named = std::any_of(
            script.points.begin(), script.points.end(),
            [&](const sim::ScriptPoint& p) { return p.name == script.economy.deploy; });
        if (!named) {
            return at_line(part().deploy_line, "'deploy' names \"" + script.economy.deploy
                                                   + "\", which is no point in [script.points]");
        }
    }
    const int alien_units = own_groups_ ? own_units_.at(1) : side_units_;
    if (alien_units + wave_units > sim::kMaxSideUnits) {
        return "the alien groups and waves total " + std::to_string(alien_units + wave_units)
               + " units, and the most is " + std::to_string(sim::kMaxSideUnits);
    }
    const std::vector<sim::Tick> ticks = sim::wave_ticks(script);
    for (std::size_t i = 0; i < ticks.size(); ++i) {
        if (ticks.at(i) > sim::kMaxScriptTick) {
            return at_line(part().wave_lines.at(i), "wave \"" + script.waves.at(i).name
                                                        + "\" is sent after tick "
                                                        + std::to_string(sim::kMaxScriptTick));
        }
    }
    return {};
}

/// `force`, `litter`, `standing`, `bank`, `stance` or `target` in a side table (N4, G108, G124,
/// G163).
std::string Reader::side_assignment(int number, std::string_view key, std::string_view raw) {
    constexpr std::size_t kLitter = 1;
    constexpr std::size_t kStanding = 2;
    constexpr std::size_t kBank = 3;
    constexpr std::size_t kSideStance = 4;
    constexpr std::size_t kSideTarget = 5;
    // force 0, litter 1, standing 2, bank 3, stance 4, target 5
    const std::size_t index = key_index(kSideKeys, key);
    if (key == kOldLitterKey) {
        // G108: refused by name, never read as a bank: an old file's `scrap = 40` meant forty
        // pieces on the ground, not forty in the store.
        return at_line(number,
                       "the key 'scrap' is now 'litter' (the pieces of scrap lying on the "
                       "ground round the base); 'bank' is what the side holds in its store");
    }
    if (index == kSideKeys.size()) {
        return at_line(number, "unknown key '" + std::string(key) + "': a side table has "
                                   + key_list(kSideKeys));
    }
    if (side_seen_.at(side_index()).at(index)) {
        return at_line(number, "'" + std::string(key) + "' is given twice in one table");
    }
    Value value;
    if (const std::string error = read_value(raw, value); !error.empty()) {
        return at_line(number, "'" + std::string(key) + "': " + error);
    }
    sim::SideStart& start = side_start();
    if (index == kLitter || index == kBank) {
        int amount = 0;
        const std::string name(key);
        if (value.quoted || !parse_number(value.text, amount)) {
            return at_line(number, "'" + name + "' wants an integer, got " + describe(value));
        }
        // A bank above the store's capacity is REFUSED, not clamped: the store would clamp it on
        // the first tick, so a file that says 60 would quietly play 40.
        const int most
            = index == kBank ? static_cast<int>(data_.store_capacity) : sim::kMaxSideLitter;
        if (amount < 0 || amount > most) {
            return at_line(number, "'" + name + "' is " + std::to_string(amount) + ", outside 0.."
                                       + std::to_string(most)
                                       + (index == kBank ? " (the store's capacity)" : ""));
        }
        (index == kBank ? start.bank : start.litter) = amount;
    } else if (index == kSideTarget) {
        if (std::string error = read_target(number, value, start.target_choice); !error.empty()) {
            return error;
        }
    } else {
        if (!value.quoted) {
            return at_line(number, "'" + std::string(key) + "' wants a double-quoted string, got "
                                       + describe(value));
        }
        if (index == kStanding) {
            if (std::string error = standing(number, value, start); !error.empty()) {
                return error;
            }
        } else if (index == kSideStance) {
            if (std::string error = read_posture(number, value, start.posture); !error.empty()) {
                return error;
            }
        } else {
            std::string known;
            for (const ForceName& entry : kForceNames) {
                known += known.empty() ? "" : ", ";
                known += entry.name;
                if (entry.name == value.text) {
                    start.force = entry.force;
                }
            }
            if (!start.force.has_value()) {
                return at_line(number, "unknown force class '" + std::string(value.text)
                                           + "': the classes are " + known);
            }
        }
    }
    side_seen_.at(side_index()).at(index) = true;
    if (index == 0) {
        force_line_.at(side_index()) = number;
    }
    return {};
}

/// G125: `0.25` -> 25, `0.5` -> 50, `1.0` -> 100: the whole per cent a FRACTION of one meant, when
/// it is one; -1 otherwise. Read off the digits (no float is parsed), so the refusal can name it.
int percent_of_fraction(std::string_view text) {
    const std::size_t point = text.find('.');
    if (point == std::string_view::npos || point == 0 || point + 1 >= text.size()) {
        return -1;
    }
    const std::string_view whole = text.substr(0, point);
    std::string_view frac = text.substr(point + 1);
    if (whole != "0" && whole != "1") {
        return -1;
    }
    if (!std::all_of(frac.begin(), frac.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return -1;
    }
    while (frac.size() > 2 && frac.back() == '0') {
        frac.remove_suffix(1);
    }
    if (frac.size() > 2) {
        return -1; // 0.255 is no whole per cent
    }
    int hundredths = (frac.at(0) - '0') * 10 + (frac.size() == 2 ? frac.at(1) - '0' : 0);
    hundredths += whole == "1" ? 100 : 0;
    return hundredths >= sim::kMinFleeOn && hundredths <= sim::kMaxFleeOn ? hundredths : -1;
}

/// G125: a group's `leash` (whole METRES, `kMinLeashMetres..kMaxLeashMetres`) or `flee_on` (whole
/// PER CENT, 0..100; 0 is NEVER). Integers only: a fraction such as `0.25` is refused, naming the
/// integer it meant (`flee_on = 25`), because the sim holds no floats and a per cent is a per cent
/// everywhere.
std::string Reader::read_leash_or_flee(int number, std::size_t key, const Value& value) {
    const bool leash = key == kLeash;
    const int low = leash ? sim::kMinLeashMetres : sim::kMinFleeOn;
    const int high = leash ? sim::kMaxLeashMetres : sim::kMaxFleeOn;
    const std::string what
        = leash ? "'leash' is a whole number of metres, " + range_text(low, high)
                : "'flee_on' is a whole per cent of the hull, " + range_text(low, high);
    int number_value = 0;
    if (value.quoted || !parse_number(value.text, number_value)) {
        std::string hint;
        if (!leash && !value.quoted) {
            if (const int percent = percent_of_fraction(value.text); percent >= 0) {
                hint = ": " + std::string(value.text)
                       + " of the hull is written flee_on = " + std::to_string(percent)
                       + " (an INTEGER per cent; the sim holds no floats)";
            }
        }
        return at_line(number, what + ", not " + describe(value) + hint);
    }
    if (number_value < low || number_value > high) {
        return at_line(number, what + ", not " + std::to_string(number_value));
    }
    if (leash) {
        pending_.group.leash_metres = number_value;
    } else {
        pending_.group.flee_on = number_value;
    }
    pending_.seen.at(key) = true;
    return {};
}

/// G124: a `stance` value, a side's or a group's: a double-quoted name of a row of THE TABLE
/// (`sim::kPostures`), or a refusal naming every row there is.
std::string Reader::read_posture(int number, const Value& value,
                                 std::optional<sim::Posture>& posture) {
    if (value.quoted) {
        posture = sim::posture_named(value.text);
    }
    if (!value.quoted || !posture.has_value()) {
        return at_line(number, "'stance' is " + describe(value) + ", not a stance: the stances are "
                                   + stance_names());
    }
    return {};
}

/// G163: a `target` value, a side's or a group's: a double-quoted name of THE CLOSED LIST
/// (`sim::kTargetChoices`), or a refusal naming all of it.
std::string Reader::read_target(int number, const Value& value,
                                std::optional<sim::TargetChoice>& choice) {
    if (value.quoted) {
        choice = sim::target_choice_named(value.text);
    }
    if (!value.quoted || !choice.has_value()) {
        return at_line(number, "'target' is " + describe(value) + ", not a target choice: it is "
                                   + target_names());
    }
    return {};
}

/// `standing = "factory, power"`: a comma-separated list of building kinds, empty for none.
std::string Reader::standing(int number, const Value& value, sim::SideStart& start) {
    std::vector<UnitKind> kinds;
    std::string_view rest = trim(value.text);
    while (!rest.empty()) {
        const std::size_t comma = rest.find(',');
        const std::string_view item = trim(rest.substr(0, comma));
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        const auto found = std::find_if(kKindNames.begin(), kKindNames.end(),
                                        [&](const KindName& entry) { return entry.name == item; });
        if (found == kKindNames.end()) {
            return at_line(number, "unknown kind '" + std::string(item) + "': the kinds are "
                                       + kind_names());
        }
        if (!sim::has_footprint(found->kind)) {
            return at_line(number, "'" + std::string(item)
                                       + "' is not a building: 'standing' "
                                         "lists the buildings that start standing");
        }
        kinds.push_back(found->kind);
    }
    start.standing = std::move(kinds);
    return {};
}

std::string Reader::store(int number, std::size_t key, const Value& value) {
    const std::string name(kSideGroupKeys.at(key).key);
    if (key == kWeapon) { // G199: the kind may be written after it, so `close_group` judges it
        if (!value.quoted) {
            return at_line(number, "'weapon' wants a double-quoted string, got " + describe(value));
        }
        pending_.weapon = std::string(value.text);
        pending_.weapon_line = number;
        pending_.seen.at(key) = true;
        return {};
    }
    if (key == kKind) {
        if (!value.quoted) {
            return at_line(number, "'kind' wants a double-quoted string, got " + describe(value));
        }
        for (const KindName& entry : kKindNames) {
            if (entry.name == value.text) {
                pending_.group.kind = entry.kind;
                pending_.seen.at(key) = true;
                return {};
            }
        }
        return at_line(number, "unknown kind '" + std::string(value.text) + "': the kinds are "
                                   + kind_names());
    }
    if (key == kStance) {
        std::optional<sim::Posture> posture;
        if (std::string error = read_posture(number, value, posture); !error.empty()) {
            return error;
        }
        pending_.group.posture = posture;
        pending_.seen.at(key) = true;
        return {};
    }
    if (key == kTarget) {
        std::optional<sim::TargetChoice> choice;
        if (std::string error = read_target(number, value, choice); !error.empty()) {
            return error;
        }
        pending_.group.target_choice = choice;
        pending_.seen.at(key) = true;
        return {};
    }
    if (key == kPlayer) {
        if (value.quoted || (value.text != "true" && value.text != "false")) {
            return at_line(number, "'player' wants true or false, got " + describe(value));
        }
        pending_.group.player = value.text == "true";
        pending_.player_line = number;
        pending_.seen.at(key) = true;
        return {};
    }
    if (key == kLeash || key == kFleeOn) {
        return read_leash_or_flee(number, key, value);
    }
    int number_value = 0;
    if (value.quoted || !parse_number(value.text, number_value)) {
        return at_line(number, "'" + name + "' wants an integer, got " + describe(value));
    }
    if (key == kCount) {
        pending_.count_line = number;
    }
    const int low = key == kCount ? 1 : -sim::kMaxOffset;
    const int high = key == kCount ? sim::kMaxGroupCount : sim::kMaxOffset;
    if (number_value < low || number_value > high) {
        return at_line(number, "'" + name + "' is " + std::to_string(number_value) + ", outside "
                                   + std::to_string(low) + ".." + std::to_string(high));
    }
    int& field = key == kCount ? pending_.group.count
                 : key == kDx  ? pending_.group.dx
                               : pending_.group.dy;
    field = number_value;
    pending_.seen.at(key) = true;
    return {};
}

/// Ends the group being read, if any: every key must have been said, and the side's total must
/// still fit. Both are reported at the line the group opened on.
std::string Reader::close_group() {
    if (open_ != Open::Group) {
        open_ = Open::Nothing;
        return {};
    }
    // `player` may be left out (not a seat), and so may `count` of a seat (one unit): the rest
    // are said, each group.
    for (std::size_t i = 0; i < kPlayer; ++i) {
        if (i == kCount && pending_.group.player) {
            continue;
        }
        if (!pending_.seen.at(i)) {
            return at_line(pending_.header_line,
                           "this group has no '" + std::string(kGroupKeys.at(i).key) + "'");
        }
    }
    if (pending_.group.player) {
        if (std::string error = check_seat(); !error.empty()) {
            return error;
        }
    }
    if (pending_.seen.at(kWeapon)) {
        const std::string error
            = read_mount(pending_.group.kind, pending_.weapon, pending_.group.weapon);
        if (!error.empty()) {
            return at_line(pending_.weapon_line, error);
        }
    }
    int& total = pending_.side == 0 ? side_units_ : own_units_.at(pending_.side - 1);
    // G147: only what counts against the cap: a building or a deployed scavenger takes no place.
    total += sim::is_commandable(pending_.group.kind) ? pending_.group.count : 0;
    if (total > sim::kMaxSideUnits) {
        return at_line(pending_.header_line, "this group takes a side to " + std::to_string(total)
                                                 + " units, and the most is "
                                                 + std::to_string(sim::kMaxSideUnits));
    }
    if (pending_.side != 0) {
        own_first_line_.at(pending_.side - 1) = own_first_line_.at(pending_.side - 1) == 0
                                                    ? pending_.header_line
                                                    : own_first_line_.at(pending_.side - 1);
    }
    (pending_.side == 0 ? data_.groups
                        : (pending_.side == 1 ? data_.human_groups : data_.alien_groups))
        .push_back(pending_.group);
    open_ = Open::Nothing;
    return {};
}

/// G99: `player = true` on the group just read: one unit, a kind the game lets him drive, and the
/// first mark of the side (a shared group marks both sides, which are alike by construction).
std::string Reader::check_seat() {
    if (pending_.seen.at(kCount) && pending_.group.count != 1) {
        return at_line(pending_.count_line,
                       "'count' is " + std::to_string(pending_.group.count)
                           + " on a 'player = true' group: the seat is the one unit he drives, so "
                             "leave 'count' out or say 1");
    }
    if (!sim::can_seat(pending_.group.kind)) {
        std::string named;
        for (const KindName& entry : kKindNames) {
            if (entry.kind == pending_.group.kind) {
                named = std::string(entry.name);
            }
        }
        return at_line(pending_.player_line,
                       "'player = true' is on a '" + named
                           + "', which cannot be the seat: the seat "
                             "is a unit that can move, and a '"
                           + named
                           + "' never moves (it is a "
                             "building, or a unit already deployed into one)");
    }
    // Both sides of a shared group, the one side of a side's own.
    const std::size_t first = pending_.side == 2 ? 1 : 0;
    const std::size_t last = pending_.side == 1 ? 0 : 1;
    for (std::size_t side = first; side <= last; ++side) {
        if (seat_line_.at(side) != 0) {
            return at_line(pending_.player_line, "a second 'player = true' on the "
                                                     + std::string(side == 0 ? "human" : "alien")
                                                     + " side (the first is " + "on line "
                                                     + std::to_string(seat_line_.at(side))
                                                     + "): a side has one seat");
        }
    }
    for (std::size_t side = first; side <= last; ++side) {
        seat_line_.at(side) = pending_.player_line;
    }
    return {};
}

/// G99: a seat must survive its side's start: a `force` replaces every `tank` group of the side, so
/// a marked tank would be dropped in silence. Refused by name instead.
std::string Reader::check_seats() {
    const std::array<const sim::SideStart*, 2> starts{&data_.player, &data_.enemy};
    for (std::size_t side = 0; side < 2; ++side) {
        if (seat_line_.at(side) == 0 || !starts.at(side)->force.has_value()) {
            continue;
        }
        for (const Group& group : groups_of(side)) {
            if (group.player && group.kind == UnitKind::Tank) {
                return at_line(seat_line_.at(side),
                               "'player = true' marks a 'tank', and the 'force' on line "
                                   + std::to_string(force_line_.at(side))
                                   + " replaces every tank group of this side: mark a "
                                     "'hover_tank', or leave 'force' out");
            }
        }
    }
    return {};
}

/// G174: a plan has no units to check; it must have something to do. A file emptied or cut short by
/// a save would otherwise read as "stand the side down".
std::string Reader::check_plan() {
    const auto idle = [](const sim::Script& s) {
        return s.waves.empty() && s.holds.empty() && s.groups.empty() && s.layouts.empty()
               && !s.economy_written && !s.maintain_written;
    };
    if (idle(data_.script) && idle(data_.script_alien) && idle(data_.script_human)) {
        return "the file has no [[group]], so it is read as a plan, and it has no wave, no hold, "
               "no task group, no layout, no [script.economy] and no [script.maintain]: a plan "
               "with nothing to do is not a plan";
    }
    return check_script_names();
}

std::string Reader::finish() {
    if (std::string error = close_open(); !error.empty()) {
        return error;
    }
    if (plan_) {
        return check_plan();
    }
    if (!own_groups_ && data_.groups.empty()) {
        return "the file has no [[group]]: a scenario needs units, 1.."
               + std::to_string(sim::kMaxSideUnits) + " a side";
    }
    if (own_groups_) { // G99: a side's own groups: each side has some
        for (std::size_t side = 0; side < 2; ++side) {
            if (own_first_line_.at(side) == 0) {
                return "the file has " + own_group_name_ + " (line "
                       + std::to_string(own_group_line_) + ") but no "
                       + (side == 0 ? "[[human.group]]" : "[[alien.group]]")
                       + ": a scenario needs units for each side, 1.."
                       + std::to_string(sim::kMaxSideUnits) + " a side";
            }
        }
    }
    if (std::string error = check_script_names(); !error.empty()) {
        return error;
    }
    if (std::string error = check_seats(); !error.empty()) {
        return error;
    }
    // A building cannot be asked to stand when the composition does not carry it: there would be
    // nowhere to put it, and a quiet nothing is how a typo hides.
    const std::array<const sim::SideStart*, 2> starts{&data_.player, &data_.enemy};
    for (std::size_t side = 0; side < starts.size(); ++side) {
        const auto& standing_kinds = starts.at(side)->standing;
        if (!standing_kinds.has_value()) {
            continue;
        }
        for (const UnitKind kind : standing_kinds.value()) {
            const std::vector<Group>& carrying = groups_of(side);
            const bool carried = std::any_of(carrying.begin(), carrying.end(),
                                             [kind](const Group& g) { return g.kind == kind; });
            if (!carried) {
                const auto named
                    = std::find_if(kKindNames.begin(), kKindNames.end(),
                                   [kind](const KindName& e) { return e.kind == kind; });
                return at_line(side_header_.at(side),
                               "'standing' names '" + std::string(named->name) + "', which no "
                                   + (own_groups_
                                          ? (side == 0 ? "[[human.group]]" : "[[alien.group]]")
                                          : "[[group]]")
                                   + " carries");
            }
        }
    }
    return {};
}

ScenarioParse read_all(std::string_view text, Reader reader) {
    ScenarioParse parse;
    int number = 0;
    while (!text.empty()) {
        const std::size_t newline = text.find('\n');
        ++number;
        parse.error = reader.line(number, text.substr(0, newline));
        if (!parse.error.empty()) {
            return parse;
        }
        text = newline == std::string_view::npos ? std::string_view{} : text.substr(newline + 1);
    }
    parse.error = reader.finish();
    parse.ok = parse.error.empty();
    if (parse.ok) {
        parse.data = reader.take();
    }
    return parse;
}

} // namespace

ScenarioParse load_scenario_data(std::string_view text, const std::vector<std::string>& known) {
    return read_all(text, Reader(known));
}

ScenarioParse load_watched_scenario(std::string_view text, const SentWaves& sent) {
    return read_all(text, Reader(sent));
}

ScenarioParse load_plan_data(std::string_view text, const std::vector<std::string>& known) {
    return read_all(text, Reader(known).as_plan());
}

ScenarioParse load_watched_plan(std::string_view text, const SentWaves& sent) {
    return read_all(text, Reader(sent).as_plan());
}

bool is_plan_text(std::string_view text) {
    while (!text.empty()) {
        const std::size_t newline = text.find('\n');
        const std::string_view line = trim(text.substr(0, newline));
        const std::string_view header = trim(line.substr(0, line.find('#')));
        if (header == kGroupHeader || header == kHumanGroupHeader || header == kAlienGroupHeader) {
            return false;
        }
        text = newline == std::string_view::npos ? std::string_view{} : text.substr(newline + 1);
    }
    return true;
}

ScenarioParse load_scenario_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        ScenarioParse parse;
        parse.error = "cannot read '" + path + "'";
        return parse;
    }
    std::ostringstream text;
    text << file.rdbuf();
    return load_scenario_data(text.str());
}

// --- G89: the template, written from the tables above --------------------------------------------

namespace {

/// Appends `text` as comment lines, the first starting `prefix` and the rest lined up under the
/// text, wrapped at a word before column 98.
void comment(std::string& out, std::string_view prefix, std::string_view text) {
    constexpr std::size_t kWidth = 98;
    const std::string under = "#" + std::string(prefix.size() - 1, ' ');
    std::string line(prefix);
    bool empty = true;
    while (!text.empty()) {
        const std::size_t space = text.find(' ');
        const std::string_view word = text.substr(0, space);
        text = space == std::string_view::npos ? std::string_view{} : text.substr(space + 1);
        if (!empty && line.size() + 1 + word.size() > kWidth) {
            out += line + "\n";
            line = under;
            empty = true;
        }
        line += empty ? "" : " ";
        line += word;
        empty = false;
    }
    out += line + "\n";
}

/// The kinds, by what they can do, as a comma-separated list.
std::string kinds_where(bool (*keep)(sim::UnitKind)) {
    std::string out;
    for (const KindName& entry : kKindNames) {
        if (keep(entry.kind)) {
            out += out.empty() ? "" : ", ";
            out += entry.name;
        }
    }
    return out;
}

bool any_kind(sim::UnitKind /*kind*/) { return true; }
bool is_unit(sim::UnitKind kind) { return !sim::has_footprint(kind); }
bool is_building(sim::UnitKind kind) { return sim::has_footprint(kind); }
bool is_built(sim::UnitKind kind) { return sim::is_queueable(kind); }
bool is_soldier(sim::UnitKind kind) { return is_unit(kind) && sim::is_armed(kind); }

std::string range(int low, int high) { return std::to_string(low) + ".." + std::to_string(high); }

std::string_view trigger_name(sim::Trigger trigger) {
    switch (trigger) {
    case sim::Trigger::Always:
        return "always";
    case sim::Trigger::Radar:
        return "radar";
    case sim::Trigger::WeaponsRange:
        return "weapons_range";
    case sim::Trigger::Damaged:
        return "damaged";
    case sim::Trigger::AllyDamaged:
        return "ally_damaged";
    case sim::Trigger::Never:
        return "never";
    }
    return "?";
}

std::string_view movement_name(sim::Movement movement) {
    switch (movement) {
    case sim::Movement::Stay:
        return "stay";
    case sim::Movement::Approach:
        return "approach";
    case sim::Movement::Flee:
        return "flee";
    case sim::Movement::Roam:
        return "roam";
    }
    return "?";
}

std::string_view returns_name(sim::ReturnsOn returns_on) {
    switch (returns_on) {
    case sim::ReturnsOn::Never:
        return "never";
    case sim::ReturnsOn::RadarClear:
        return "radar_clear";
    case sim::ReturnsOn::Leash:
        return "leash";
    case sim::ReturnsOn::TargetDestroyed:
        return "target_destroyed";
    case sim::ReturnsOn::NoLongerDamaged:
        return "no_longer_damaged";
    }
    return "?";
}

/// G124: a row's three columns as the ruling writes them: `radar / approach / radar_clear`.
std::string stance_columns(const sim::PostureRow& row) {
    return std::string(trigger_name(row.trigger)) + " / " + std::string(movement_name(row.movement))
           + " / " + std::string(returns_name(row.returns_on));
}

/// What a key of this shape accepts, in a line.
std::string accepts(Shape shape) {
    const std::string ticks = range(0, static_cast<int>(sim::kMaxScriptTick));
    switch (shape) {
    case Shape::Kind:
        return "a double-quoted unit kind, any of UNIT KINDS above";
    case Shape::Count:
        return "an integer " + range(1, sim::kMaxGroupCount)
               + "; a side's groups and waves total at most " + std::to_string(sim::kMaxSideUnits)
               + " units";
    case Shape::Offset:
        return "an integer " + range(-sim::kMaxOffset, sim::kMaxOffset);
    case Shape::PileTile:
        return "an integer " + range(0, sim::kMapTiles - 1)
               + ", off the map is refused, not clamped (a smaller map's edge, a crater and a "
                 "building's footprint are refused when the battle is built, naming the line)";
    case Shape::PileCount:
        return "an integer " + range(1, sim::kMaxPileCount)
               + " (one piece to a tile of the 5 x 5 square the pile lies in); a file's piles "
                 "total at most "
               + std::to_string(sim::kMaxPilePieces);
    case Shape::Seat:
        return "true (or false, which marks nothing), bare; at most once a side; the kind must be "
               "one that can move: "
               + kinds_where(sim::can_seat);
    case Shape::Litter:
        return "an integer " + range(0, sim::kMaxSideLitter);
    case Shape::Bank:
        return "an integer " + range(0, sim::kStoreStartCapacity)
               + " (the store's capacity; more is refused, not clamped)";
    case Shape::Force: {
        std::string out = "a double-quoted class: ";
        for (const ForceName& entry : kForceNames) {
            out += std::string(entry.name) + " ("
                   + std::to_string(sim::force_tank_count(entry.force)) + " tanks), ";
        }
        out.resize(out.size() - 2);
        return out;
    }
    case Shape::Standing:
        return "one double-quoted string of comma-separated building kinds (\"\" is none); each "
               "must be carried by some [[group]]";
    case Shape::Bool:
    case Shape::Enabled:
        return "true or false, bare (no quotes)";
    case Shape::PointName:
        return "a double-quoted name written under [script.points]";
    case Shape::PointNames:
        return "a list of double-quoted names written under [script.points]";
    case Shape::UnitKinds:
        return "a list of double-quoted unit kinds that can drive (no buildings), at least one";
    case Shape::BuildKinds:
        return "a list of double-quoted kinds a factory can build; [] is allowed (it means stop)";
    case Shape::Tick:
        return "an integer " + ticks + " (30 ticks are one second)";
    case Shape::TickPositive:
        return "an integer " + range(1, static_cast<int>(sim::kMaxScriptTick))
               + "; only with from = \"built\" or a 'who'";
    case Shape::WaveName:
        return "double-quoted text, different for every wave";
    case Shape::WaveBefore:
        return "a double-quoted name of a wave written EARLIER in this file";
    case Shape::GroupName:
        return "a double-quoted NAME of a [script.groups.NAME] of this script";
    case Shape::ArmedKinds:
        return "a list of double-quoted kinds that drive and have a gun, at least one: "
               + kinds_where(is_soldier);
    case Shape::Text:
        return "double-quoted text, one line";
    case Shape::WhenCause:
        // G127: every cause of the parser's table, in its order.
        return "one of " + when_causes() + ". \"" + std::string(sim::kWhenAlienSeen)
               + "\": the alien side has SIGHTED a human unit now (a radar reached it, or it was "
                 "hurt this tick; a unit only remembered does not count), never sooner than "
               + std::to_string(sim::kSeenCooldownTicks)
               + " ticks after another wave sent this way; with [fog] off every human unit is "
                 "known and it is sent at once. \""
               + std::string(sim::kWhenAttacked)
               + "\": a unit of the wave's side was damaged by the other side since the script "
                 "was loaded (which unit is not asked). \""
               + std::string(sim::kWhenWaveLost)
               + "\" needs 'after' = the earlier wave to be lost. Each is sent ONCE and takes no "
                 "'delay'";
    case Shape::WaveAny:
        return "a double-quoted name of a wave of this script";
    case Shape::Destination:
        return "a double-quoted name written under [script.points], or a side: \"human\" or "
               "\"alien\" (an attack on the nearest unit of that side), or \"enemy\" (the side "
               "this script is NOT: human in [script.alien], alien in [script.human]). A plan "
               "cannot attack its own side: that is refused";
    case Shape::Leash:
        return "an integer " + range(sim::kMinLeashMetres, sim::kMaxLeashMetres)
               + ", METRES from the unit's post (a tile is 2 m: 40 is 20 tiles); only a 'leash' "
                 "stance reads it";
    case Shape::FleeOn:
        return "an integer " + range(sim::kMinFleeOn, sim::kMaxFleeOn)
               + ", a whole PER CENT of the hull (25, never 0.25: the sim holds no floats; 0 is "
                 "NEVER, it does not run); only a 'withdraw' or 'bolt' stance (and a scavenger "
                 "posted at a pool) reads it";
    case Shape::Stance: {
        std::string out = "a double-quoted stance, a row of THE STANCE TABLE (trigger / movement / "
                          "returns on): ";
        for (const sim::PostureRow& row : sim::kPostures) {
            out += "\"" + std::string(row.name) + "\" (" + stance_columns(row) + ": "
                   + std::string(row.what) + "); ";
        }
        out.resize(out.size() - 2);
        return out + ". Any other word is refused, naming these";
    }
    case Shape::Target: {
        std::string out = "a double-quoted choice: ";
        for (const sim::TargetChoiceRow& row : sim::kTargetChoices) {
            out += "\"" + std::string(row.name) + "\" (" + std::string(row.what) + "), ";
        }
        out.resize(out.size() - 2);
        return out + ". Any other word is refused, naming these";
    }
    case Shape::Weapon:
        return "a double-quoted weapon THIS HULL MAY CARRY: a turret its turretgun or a rocket, "
               "every other armed kind its own gun and no other. Anything else is refused, naming "
               "what the hull carries. The weapons: "
               + weapon_names();
    case Shape::FromMode:
        return "\"" + std::string(kFromNames.front()) + "\" (units standing at the base) or \""
               + std::string(kFromNames.back())
               + "\" (what the factory makes; needs [script.economy] build or [script.maintain] to "
                 "make "
                 "them)";
    }
    return {};
}

/// An example point: the tile a `NAME = [x, y]` line of [script.points] writes -- or, G93, the
/// offset a `NAME = [dx, dy]` line of a relative table writes.
struct PointExample {
    std::string_view name;
    int x;
    int y;
};
constexpr std::array<PointExample, 3> kPointExamples{{
    {"base", 200, 200},
    {"ridge", 180, 170},
    {"gate", 150, 200},
}};
constexpr std::array<PointExample, 2> kAlienExamples{{
    {"alien_yard", 0, 0},
    {"alien_gate", -6, 4},
}};
constexpr std::array<PointExample, 2> kHumanExamples{{
    {"human_camp", 0, 0},
    {"human_ridge", 8, 5},
}};

/// The text before the first table: what this file is, how to read it, and the reserved names.
std::string preamble() {
    std::string out;
    out += "# PROTEKT scenario template -- every table and key the scenario parser accepts.\n#\n";
    comment(out, "# ",
            "Written by `protekt-map scenario` from the same table the parser reads "
            "(src/app/scenario_toml.cpp), so a key is in this file exactly when the parser accepts "
            "it. This file PARSES as it stands and is a small scenario you can play. Worked "
            "examples that play are in assets/scenarios/.");
    out += "#\n#   protekt-game --scenario THIS_FILE\n#\n";
    out += "# THE FORMAT is a strict subset of TOML, not TOML. Unknown tables and unknown keys "
           "are\n"
           "# REFUSED, by name and line; nothing is skipped, guessed or defaulted. Only [[group]] "
           "is\n"
           "# required, once or more; every other table may be left out.\n#\n";
    out += "# KEYS ON WHAT YOU SEE, WHILE PLAYING IT\n" + look_keys_help("#   ") + "#\n";
    out += "# TWO SCRIPTS IN ONE FILE (G97)\n";
    comment(out, "#   ",
            "A script tells the side you are not driving what to do. Write one for each side: "
            "[script.alien] and [script.human], each with its own points, economy, waves, holds, "
            "groups and layouts (a table is spelled with .alien or .human after `script`: "
            "[script.alien.points], [[script.human.waves]]). The section for the side you "
            "DRIVE is ignored -- playing human, [script.human] does nothing; with --alien, "
            "[script.alien] does nothing. "
            "A name (a point, a wave) belongs to its own section: the two may reuse a name. The "
            "older spelling [script], [script.points], ... still works: [script] is the side you "
            "are NOT driving (the alien playing human, the human with --alien), so its side is "
            "known only once you choose; a file uses it OR the two sections, never both (that is "
            "refused). "
            "Below, the tables are written once for the alien side and a small human section "
            "follows.");
    out += "#\n# VALUES\n";
    comment(out, "#   ",
            "TOML has no bareword values: a string is always double-quoted (no escapes), so "
            "kind = tank is refused and kind = \"tank\" is not. The only unquoted values are whole "
            "integers (an optional leading -) and true or false. A list is on one line, [\"a\", "
            "\"b\"]. A # starts a comment anywhere. Each key is said at most once in a table.");
    out += "#\n# RESERVED AND NAMED\n";
    comment(
        out, "#   ",
        "A wave's `to` may be a side: \"human\" or \"alien\" (an attack on the nearest unit of "
        "that side) or \"enemy\" -- RELATIVE: the side this script is NOT, so it is human in "
        "[script.alien], alien in [script.human], and in [script] the side you are driving. A plan "
        "cannot attack its own side (`to = \"human\"` in [script.human], or in a [script] that "
        "ended up the human's): that is refused, and `to = \"enemy\"` is what to write. So no "
        "point may be named \""
            + std::string(kScriptEnemyName)
            + "\". A point's, a layout's or a task group's name is letters, digits, '_' and '-' "
              "and nothing "
              "else, so it cannot contain '@'. A wave's name is any double-quoted text, "
              "different for every wave.");
    comment(
        out, "#   ",
        "`weapon` and `key` are refused in a [[group]] with their reason: a shared group has its "
        "kind's own gun (only [[human.group]] and [[alien.group]] take `weapon`), and a group's "
        "function key follows its order in the file.");
    out += "#\n# UNIT KINDS\n";
    const auto list = [&out](std::string_view label, bool (*keep)(sim::UnitKind)) {
        out += "#   " + std::string(label) + "\n";
        comment(out, "#       ", kinds_where(keep));
    };
    list("any (a [[group]]'s kind):", any_kind);
    list("that drive (a wave's or a hold's units):", is_unit);
    list("buildings (a side's `standing`):", is_building);
    list("a factory can build (economy `build`, and a wave that is from = \"built\"):", is_built);
    out += "#\n# WHEN A WAVE IS SENT\n";
    comment(out, "#   ",
            "A wave says exactly one of `at` (ticks into the battle), `after` (a wave written "
            "earlier, plus `delay`) and `when` (a cause: "
                + when_causes()
                + "). Or `delay` ALONE: that many ticks after this script went live, which is the "
                  "battle's start or the moment it was swapped in. `every` needs from = "
                  "\"built\" or a `who`.");
    return out;
}

/// The header line of one instance of a table: a layout's or a task group's NAME is filled in.
std::string header_line(const TableSpec& table) {
    if (table.header == kLayoutHeader) {
        return std::string(kLayoutPrefix) + "yard]";
    }
    if (table.header == kTaskGroupHeader) {
        return std::string(kTaskGroupPrefix) + "strike]";
    }
    return std::string(table.header);
}

/// G97: a script table's header spelled for one side's section: `[[script.waves]]` becomes
/// `[[script.alien.waves]]`. Any other table is returned as it is.
std::string sided_header(std::string header, std::string_view side) {
    const std::size_t at = header.find("script");
    if (at == std::string::npos || header.find("[script", 0) == std::string::npos) {
        return header;
    }
    header.insert(at + 6, "." + std::string(side));
    return header;
}

/// G97: the human side's section of the template: small, and it parses beside the alien's.
constexpr std::string_view kHumanSectionExample = "[script.human]\n"
                                                  "[script.human.points]\n"
                                                  "ridge = [180, 170]\n"
                                                  "[script.human.points.of.human]\n"
                                                  "camp = [0, 0]\n"
                                                  "[script.human.economy]\n"
                                                  "mine = true\n"
                                                  "[[script.human.waves]]\n"
                                                  "name = \"human probe\"\n"
                                                  "to = \"ridge\"\n"
                                                  "units = [\"tank\"]\n"
                                                  "at = 1800\n"
                                                  "[[script.human.holds]]\n"
                                                  "at = \"camp\"\n"
                                                  "units = [\"turret\"]\n";

} // namespace

std::span<const TableSpec> scenario_tables() { return kTables; }

std::optional<sim::UnitKind> unit_kind_named(std::string_view name) noexcept {
    for (const KindName& entry : kKindNames) {
        if (entry.name == name) {
            return entry.kind;
        }
    }
    return std::nullopt;
}

std::string_view unit_kind_name(sim::UnitKind kind) noexcept {
    for (const KindName& entry : kKindNames) {
        if (entry.kind == kind) {
            return entry.name;
        }
    }
    return sim::to_string(kind); // a form no file names
}

std::string unit_kind_names() { return kind_names(); }

std::string stance_names() {
    std::string out;
    for (std::size_t i = 0; i < sim::kPostures.size(); ++i) {
        out += i == 0 ? "" : (i + 1 == sim::kPostures.size() ? " and " : ", ");
        out += sim::kPostures.at(i).name;
    }
    return out;
}

std::string stance_help(std::string_view indent) {
    std::size_t width = 0;
    for (const sim::PostureRow& row : sim::kPostures) {
        width = std::max(width, row.name.size());
    }
    std::string out;
    for (const sim::PostureRow& row : sim::kPostures) {
        out += std::string(indent) + std::string(row.name)
               + std::string(width - row.name.size() + 2, ' ') + stance_columns(row) + "\n"
               + std::string(indent) + std::string(width + 2, ' ') + std::string(row.what) + "\n";
    }
    return out;
}

std::string look_keys_help(std::string_view indent) {
    return std::string(indent)
           + "i       info     on the unit under the crosshair; i again, any other key, or five "
             "seconds off it closes\n"
           + std::string(indent)
           + "ctrl-i  inspect  the battle frozen, from a free camera (only with --inspect); ctrl-i "
             "again returns\n";
}

std::string scenario_template() {
    std::string out = preamble();
    for (const TableSpec& table : kTables) {
        out += "\n# " + std::string(60, '-') + "\n";
        // G99: a table that cannot share a file with the live ones above is written COMMENTED OUT,
        // each line behind `# `: take the comment marks off (and the other spelling out) to use it.
        const std::string live = table.commented ? "# " : "";
        out += "# " + std::string(table.header)
               + (table.commented ? "  (written commented out)" : "") + "\n";
        comment(out, "# ", table.what);
        if (table.commented) {
            comment(out, "# ",
                    "use these INSTEAD of [[group]], never both: delete the [[group]] tables above "
                    "and take the `# ` off these lines");
        }
        std::array<bool, 64> documented{};
        for (int instance = 0; instance < table.instances; ++instance) {
            out += live + sided_header(header_line(table), "alien") + "\n";
            if (table.header == kPointsHeader) {
                comment(out, "# ",
                        "NAME = [x, y]: a tile of the map, each 0.."
                            + std::to_string(sim::kMapTiles - 1)
                            + ". ABSOLUTE: [0, 0] is the map's own corner tile. A point name is "
                              "written in ONE of the three point tables, never two (the table "
                              "says which frame it is in; the numbers never do).");
                for (const PointExample& point : kPointExamples) {
                    out += std::string(point.name) + " = [" + std::to_string(point.x) + ", "
                           + std::to_string(point.y) + "]\n";
                }
                continue;
            }
            if (table.header == kMaintainHeader) { // G169
                comment(
                    out, "# ",
                    "KIND = COUNT: THE ORDER OF THE LINES IS THE PRIORITY -- the first one "
                    "short is built first, one that is lost is built again, and when all are "
                    "kept it stops. A deployed scavenger or turret counts, and so does one "
                    "already in a queue. A line that waits for scrap is waited for; a kind "
                    "that costs more than the store can hold is passed over. With a `build` "
                    "list as well the minimums come first, and the list (which has no end) "
                    "runs only while none is short; leave `build` out and the side stops "
                    "here. At a reload an empty table means STOP; leave the whole table out "
                    "to keep the minimums that are running. KIND:WEAPON = COUNT keeps that many "
                    "with another gun than the kind's own, and is counted apart: `turret = 2` "
                    "and `turret:rocket = 2` are four turrets, two with rockets. Each costs "
                    "what its weapon costs.");
                comment(out, "#   takes: ",
                        "a kind a factory can build (listed above), each at most once, and an "
                        "integer, 1 or more; together at most "
                            + std::to_string(sim::kMaxSideUnits) + " units");
                out += "scavenger = 3\nturret = 4\ntank = 6\n";
                continue;
            }
            if (table.header == kAlienPointsHeader || table.header == kHumanPointsHeader) {
                const bool alien = table.header == kAlienPointsHeader;
                comment(out, "# ",
                        std::string("NAME = [dx, dy]: whole tiles FROM THE ")
                            + (alien ? "ALIEN" : "HUMAN")
                            + " BASE (a negative number is a smaller x or y than the base). "
                              "RELATIVE: [0, 0] is the "
                              "base's own tile, so the points here follow the base when the map "
                              "editor moves it, and no number needs editing. The result is "
                              "worked out when the game loads, and must be on the map.");
                for (const PointExample& point :
                     alien ? std::span<const PointExample>(kAlienExamples)
                           : std::span<const PointExample>(kHumanExamples)) {
                    out += std::string(point.name) + " = [" + std::to_string(point.x) + ", "
                           + std::to_string(point.y) + "]\n";
                }
                continue;
            }
            for (std::size_t k = 0; k < table.keys.size(); ++k) {
                const KeySpec& key = table.keys[k];
                const std::string_view value = key.examples.at(static_cast<std::size_t>(instance));
                if (((key.instances >> instance) & 1) == 0 || value.empty()) {
                    continue;
                }
                if (!documented.at(k)) {
                    documented.at(k) = true;
                    comment(out, "# ", key.what);
                    comment(out, "#   takes: ", accepts(key.shape));
                }
                out += live + std::string(key.key) + " = " + std::string(value) + "\n";
            }
        }
        // A key no instance says (a shared group's seat, which no live example can use) is shown as
        // one commented line, with its words.
        for (const KeySpec& key : table.keys) {
            if (key.shape == Shape::Seat
                && std::all_of(key.examples.begin(), key.examples.end(),
                               [](std::string_view example) { return example.empty(); })) {
                comment(out, "# ", key.what);
                comment(out, "#   takes: ", accepts(key.shape));
                out += "# " + std::string(key.key) + " = true\n";
            }
        }
    }
    out += "\n# " + std::string(60, '-') + "\n";
    out += "# [script.human]\n";
    comment(out, "# ",
            "G97: the human side's script, the same tables again with `human` after `script`. The "
            "script tables above are the ALIEN's (`[script.alien...]`); this is the other one. "
            "Only the section of the side you are NOT driving runs: playing human, "
            "[script.alien] does and this does nothing; with --alien it is the other way round.");
    out += kHumanSectionExample;
    return out;
}

} // namespace protekt::app

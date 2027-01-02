#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/help.hpp"

/// G197: THE TABLE of what more than one program has to know about protekt-game's command line: the
/// flags the launcher offers, and the rules about flags that are given together. The parser asks it
/// about the rules, `--help` and `--options` print it, and the launcher builds its panel from
/// `--options`. A flag that is in no group and not on the panel has no row: it is the parser's and
/// `--help`'s alone.
///
/// A NEW FLAG IN A GROUP is one row here, next to the group's others, and its line in the parser.
namespace protekt::app::cli {

struct Row {
    std::string_view name;
    std::string_view operand; ///< what follows it, as `--help` writes it; empty: nothing does
    /// The words it takes, commas between; for a flag that takes none, the word it stands for among
    /// its group's.
    std::string_view values;
    /// Who lists its values, when they are not here: words for protekt-game (`--list-times`), which
    /// prints a line `NAME VALUE` for each, or for the program they begin with.
    std::string_view values_from;
    std::string_view group;    ///< of an `ExactlyOne` or `AtMostOne` rule; empty: of none
    std::string_view fallback; ///< what it is when it is not given
    std::string_view text;     ///< `--help`'s
    std::string_view example;  ///< words to paste after protekt-game
};

enum class Kind : std::uint8_t {
    ExactlyOne, ///< one of the group's rows, or the group's fallback when none is given
    AtMostOne,  ///< one of the group's rows, or none
    Excludes,   ///< the first of `flags` with any of the rest
    Requires,   ///< the first of `flags` without any of the rest
};

/// `refusal` is a sentence with a `{}` for each flag it names: of a group, all that were given but
/// the last, then the last; of `Excludes`, the one that is not the first. `why` follows a colon.
struct Rule {
    Kind kind;
    std::string_view group; ///< what the parser asks by; the group of rows for the first two kinds
    std::span<const std::string_view> flags; ///< of the last two kinds; the first two have rows
    std::string_view refusal;
    std::string_view why;
};

/// The sentence for a group that has no better one.
inline constexpr std::string_view kOneChoice = "{} and {} are one choice, and may be given once";

/// In the order the launcher writes them in a command. A group's rows stand together.
inline constexpr std::array<Row, 9> kRows{{
    {.name = "--scenario",
     .operand = "FILE",
     .values = "",
     .values_from = "protekt-map missions",
     .group = "",
     .fallback = "the built-in battle",
     .text
     = "play the composition in this TOML file instead of the built-in one (make a template with "
       "protekt-map scenario --out FILE). A [script] in it is the side you are NOT driving; a "
       "wave's to = \"enemy\" is the side its script is against. G161: a DIRECTORY is a mission: "
       "its "
       "map.map is the ground (so no --mapfile), its plan is active.toml, else the one .toml in "
       "scenarios/; a [doctrine.SIDE] in its mission.toml gives a scripted side a manager (G176)",
     .example = "--scenario missions/easy"},
    {.name = "--alien",
     .operand = "",
     .values = "alien",
     .values_from = "",
     .group = "mode",
     .fallback = "human",
     .text = "(one of: human, alien, watch -- one only; the choice is the side you drive, or none) "
             "play the alien side: names, build lists and kit follow; its own units, base and "
             "script if the scenario names the sides (neither flag: human)",
     .example = "--alien"},
    {.name = "--watch",
     .operand = "",
     .values = "watch",
     .values_from = "",
     .group = "mode",
     .fallback = "human",
     .text
     = "(one of: human, alien, watch -- one only; the choice is the side you drive, or none) "
       "G98: watch --scenario's [script.alien] and [script.human] fight each other: no orders, no "
       "fog for you, a free camera (WASD, Q/E, Shift, mouse; Esc leaves); G176: P writes a dump",
     .example = "--scenario missions/contest --watch"},
    {.name = "--fog",
     .operand = "",
     .values = "on",
     .values_from = "",
     .group = "fog",
     .fallback = "the mission's",
     .text = "G86: fog of war ON (the default since G116): you see only what your units' radars "
             "reach; "
             "forces it on over a scenario's [fog] enabled = false",
     .example = "--fog"},
    {.name = "--no-fog",
     .operand = "",
     .values = "off",
     .values_from = "",
     .group = "fog",
     .fallback = "the mission's",
     .text = "G116: fog of war OFF for this battle: every enemy is seen and known, as before G86 "
             "(the "
             "scenario's [fog] enabled = false, from the command line)",
     .example = "--no-fog"},
    {.name = "--gpu",
     .operand = "NAME|list|check [NAME]",
     .values = "",
     .values_from = "--gpu list",
     .group = "",
     .fallback = "the game's own pick",
     .text = "the Vulkan device, by name: its driver is chosen first (list shows them; your "
             "VK_ICD_FILENAMES wins; no such device is an error). check says whether that device, "
             "or the "
             "one a run with no --gpu gets, can present here: it opens a hidden window, and no "
             "game",
     .example = "--gpu list"},
    {.name = "--time-of-day",
     .operand = "NAME",
     .values = "",
     .values_from = "--list-times",
     .group = "",
     .fallback = "the map's",
     .text = "look at the map at dawn|morning|noon|afternoon|dusk|night instead of its own (never "
             "saved)",
     .example = "--time-of-day dusk"},
    {.name = "--day-length",
     .operand = "MINUTES",
     .values = "",
     .values_from = "--list-times",
     .group = "",
     .fallback = "the map's",
     .text = "let the day pass: MINUTES of play (1..1440) for midnight to midnight, starting from "
             "the "
             "map's time of day or --time-of-day (default: the map's day_length_minutes, 0 = "
             "fixed)",
     .example = "--day-length 20"},
    {.name = "--fullscreen",
     .operand = "",
     .values = "on",
     .values_from = "",
     .group = "",
     .fallback = "off",
     .text = "start in full screen",
     .example = "--fullscreen"},
}};

// Who excludes whom beside the groups: the flags, then the rules that name them.
inline constexpr std::array<std::string_view, 2> kWatchNoEdit{"--watch", "--edit"};
inline constexpr std::array<std::string_view, 2> kWatchNoAfterlife{"--watch", "--afterlife"};
inline constexpr std::array<std::string_view, 2> kWatchNoInspect{"--watch", "--inspect"};
inline constexpr std::array<std::string_view, 2> kWatchNoAlien{"--watch", "--alien"};
inline constexpr std::array<std::string_view, 2> kWatchNoTrace{"--watch", "--script-trace"};
inline constexpr std::array<std::string_view, 11> kLoadTakesNo{
    "--load", "--seed",   "--mapfile", "--scenario", "--layout",      "--alien",
    "--fog",  "--no-fog", "--edit",    "--watch",    "--watch-script"};
inline constexpr std::array<std::string_view, 2> kHeadlessNoFullscreen{"--headless",
                                                                       "--fullscreen"};
inline constexpr std::string_view kWatchWhy
    = "a watch has no one to drive and two commanders to report on";

/// In the order they are asked: the first that is broken is the one that is said, so a pair with
/// words of its own stands before its group.
inline constexpr std::array<Rule, 9> kRules{{
    {Kind::Excludes, "mode", kWatchNoEdit, "--watch takes no {}", kWatchWhy},
    {Kind::Excludes, "mode", kWatchNoAfterlife,
     "--watch takes no {} (nobody is driven in a watch, so no seat can die)", kWatchWhy},
    {Kind::Excludes, "mode", kWatchNoInspect,
     "--watch takes no {} (a watch already sees every unit, with no fog for you)", kWatchWhy},
    {Kind::Excludes, "mode", kWatchNoAlien,
     "--watch takes no {} (nobody is driven in a watch: [script.human] is the player side's, "
     "[script.alien] the enemy's)",
     kWatchWhy},
    {Kind::Excludes, "mode", kWatchNoTrace, "--watch takes no {}", kWatchWhy},
    {Kind::ExactlyOne, "mode", {}, kOneChoice, ""},
    {Kind::AtMostOne, "fog", {}, "{} and {} contradict each other", "give one"},
    {Kind::Excludes, "load", kLoadTakesNo, "--load takes no {}",
     "the dump carries its own map, scenario, seed, side and fog"},
    {Kind::Excludes, "window", kHeadlessNoFullscreen, "{} needs a window; --headless has none", ""},
}};

/// Whether `kind` is the rule of a group of rows.
[[nodiscard]] constexpr bool is_group(Kind kind) {
    return kind == Kind::ExactlyOne || kind == Kind::AtMostOne;
}

/// What is wrong with a table, or empty. `kRows` and `kRules` are put to it as they are compiled.
[[nodiscard]] constexpr std::string_view table_fault(std::span<const Row> rows,
                                                     std::span<const Rule> rules) {
    for (const Rule& rule : rules) {
        if (rule.kind > Kind::Requires) {
            return "a rule is of no kind there is";
        }
        if (is_group(rule.kind) ? !rule.flags.empty() : rule.flags.size() < 2) {
            return "a rule names its flags when it is not a group's, and only then";
        }
    }
    std::string_view before;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::string_view group = rows[i].group;
        if (!rows[i].values.empty() && !rows[i].values_from.empty()) {
            return "a row has its values, or says who lists them";
        }
        if (group.empty() || group == before) {
            before = group;
            continue;
        }
        before = group;
        if (std::ranges::count_if(
                rules, [&](const Rule& rule) { return is_group(rule.kind) && rule.group == group; })
            != 1) {
            return "a row's group has one rule";
        }
        if (std::ranges::find(rows.first(i), group, &Row::group) != rows.first(i).end()) {
            return "a group's rows stand together";
        }
    }
    return {};
}
static_assert(table_fault(kRows, kRules).empty());

/// The row of `name`, or null.
[[nodiscard]] constexpr const Row* find_row(std::string_view name) {
    for (const Row& row : kRows) {
        if (row.name == name) {
            return &row;
        }
    }
    return nullptr;
}

/// The `--help` entry of a row. A name with no row does not compile.
[[nodiscard]] consteval OptionSpec help_entry(std::string_view name) {
    const Row* row = find_row(name);
    if (row == nullptr) {
        throw std::logic_error("no such row");
    }
    return {row->name, row->operand, row->text};
}

/// How `--options` writes a kind, and the kind of that name.
[[nodiscard]] std::string_view kind_name(Kind kind);
[[nodiscard]] std::optional<Kind> kind_named(std::string_view name);

/// The flags of a group of `rows`, in their order.
[[nodiscard]] std::vector<std::string_view> members(std::string_view group,
                                                    std::span<const Row> rows = kRows);

/// A rule's sentence about `flags`, which are in the table's order. `why` is left off on request.
[[nodiscard]] std::string sentence(const Rule& rule, std::span<const std::string_view> flags,
                                   bool with_why = true);

/// Why what was given breaks a rule of `group`, or empty: the sentence for the first rule broken.
[[nodiscard]] std::string group_conflict(std::string_view group,
                                         std::span<const std::string_view> given,
                                         bool with_why = true, std::span<const Row> rows = kRows,
                                         std::span<const Rule> rules = kRules);

/// What a group's rule says of all its rows together.
[[nodiscard]] std::string group_rule(std::string_view group);

/// `--help`'s entries with each group's rule put under the last of its rows. `words` keeps the
/// text that is made here, and must outlive the entries.
[[nodiscard]] std::vector<OptionSpec> with_group_rules(std::span<const OptionSpec> entries,
                                                       std::vector<std::string>& words);

/// `--options`: a line for each row, `name takes_value values group default description` with a tab
/// between; an empty line; a line for each rule, `kind group flags sentence`. `-` stands for
/// nothing, and values that another command lists are `from COMMAND`.
/// A rule about more than two flags keeps its `{}`.
void print_options(std::ostream& out);

} // namespace protekt::app::cli

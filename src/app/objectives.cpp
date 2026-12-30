#include "protekt/app/objectives.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <optional>
#include <utility>

#include "protekt/app/args.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::app {

namespace {

using sim::ObjectiveRule;

/// The words a mission writes its conditions with, by `ObjectiveRule`.
constexpr std::array<std::string_view, 3> kRuleNames{"destroy", "hold", "survive"};
/// What each takes between its braces, as a refusal shows it.
constexpr std::array<std::string_view, 3> kRuleForms{
    "{ kind = \"KIND\" }", "{ at = \"POINT\", for = SECONDS }", "{ for = SECONDS }"};
constexpr sim::Tick kSecond = sim::kTicksPerSecond;
constexpr sim::Tick kMostSeconds = sim::kMaxScriptTick / kSecond;

[[nodiscard]] std::string_view name_of(ObjectiveRule rule) noexcept {
    return kRuleNames.at(static_cast<std::size_t>(rule));
}

[[nodiscard]] std::string in_quotes(std::string_view text) { return "'" + std::string(text) + "'"; }

[[nodiscard]] std::string on_line(int line, const std::string& why) {
    return "line " + std::to_string(line) + ": " + why;
}

/// The `[objectives.SIDE]` a mission writes a people's conditions under.
[[nodiscard]] std::string table_of(std::size_t people) {
    return "[objectives." + std::string(kPeoples.at(people)) + "]";
}

/// Reads a `{ key = value, ... }` from the front of `text`, the values words or quoted strings.
class InlineTable {
public:
    explicit InlineTable(std::string_view text) : text_(text) { skip(); }

    /// Takes `c`, and the blanks after it, when it is next.
    [[nodiscard]] bool take(char c) {
        if (text_.empty() || text_.front() != c) {
            return false;
        }
        text_.remove_prefix(1);
        skip();
        return true;
    }
    /// The letters, digits, `_` and `-` that are next: a key, or a bare value.
    [[nodiscard]] std::string_view word() {
        std::size_t length = 0;
        while (length < text_.size()
               && (std::isalnum(static_cast<unsigned char>(text_[length])) != 0
                   || text_[length] == '_' || text_[length] == '-')) {
            ++length;
        }
        const std::string_view found = text_.substr(0, length);
        text_.remove_prefix(length);
        skip();
        return found;
    }
    /// The string whose opening quote was taken, or nothing when it is never closed.
    [[nodiscard]] std::optional<std::string_view> rest_of_string() {
        const std::size_t close = text_.find('"');
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view found = text_.substr(0, close);
        text_.remove_prefix(close + 1);
        skip();
        return found;
    }
    [[nodiscard]] bool only_comment() const { return text_.empty() || text_.front() == '#'; }
    /// Whether a string is next. Its opening quote is taken WITHOUT the blanks after it.
    [[nodiscard]] bool open_string() {
        if (text_.empty() || text_.front() != '"') {
            return false;
        }
        text_.remove_prefix(1);
        return true;
    }

private:
    void skip() { text_.remove_prefix(std::min(text_.find_first_not_of(" \t\r"), text_.size())); }
    std::string_view text_;
};

/// One value of a condition: its text, and whether it was quoted.
struct Value {
    std::string_view text{};
    bool quoted{false};
};

/// Puts `value` where `key` says in `made`. Empty when it fits, else why not.
[[nodiscard]] std::string take_value(MissionObjective& made, std::string_view key,
                                     const Value& value) {
    if (key == "for") {
        sim::Tick seconds = 0;
        if (value.quoted || !parse_number(value.text, seconds) || seconds < 1
            || seconds > kMostSeconds) {
            return "'for' is a whole number of seconds 1.." + std::to_string(kMostSeconds)
                   + ", got " + in_quotes(value.text);
        }
        made.ticks = seconds * kSecond;
        return {};
    }
    if (key == "at") {
        if (!value.quoted || value.text.empty()) {
            return "'at' is the \"name\" of a point of that side's script, got "
                   + in_quotes(value.text);
        }
        made.point = std::string(value.text);
        return {};
    }
    const std::optional<sim::UnitKind> kind
        = value.quoted ? unit_kind_named(value.text) : std::nullopt;
    if (!kind.has_value()) {
        return "'kind' is the \"name\" of a kind of unit, got " + in_quotes(value.text)
               + ": the kinds are " + unit_kind_names();
    }
    made.kind = sim::plain_form(*kind); // one unit, whichever form it stands in
    return {};
}

/// Whether a condition of `rule` says `key`.
[[nodiscard]] bool takes(ObjectiveRule rule, std::string_view key) noexcept {
    switch (rule) {
    case ObjectiveRule::Destroy:
        return key == "kind";
    case ObjectiveRule::Hold:
        return key == "at" || key == "for";
    case ObjectiveRule::Survive:
        return key == "for";
    }
    return false;
}

/// The names of `ticks` as a clock has them, whole seconds: `2:41`.
[[nodiscard]] std::string clock_text(sim::Tick ticks) {
    const sim::Tick seconds = ticks / kSecond;
    return std::format("{}:{:02}", seconds / 60, seconds % 60);
}

/// `text` for a reader: the underscores of a name are spaces.
[[nodiscard]] std::string spoken(std::string_view text) {
    std::string said{text};
    std::replace(said.begin(), said.end(), '_', ' ');
    return said;
}

/// `text` in the HUD's capitals.
[[nodiscard]] std::string capitals(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char letter) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
    });
    return text;
}

/// Which `sim::Side` a people plays: the humans are the player's, but in the alien's chair.
[[nodiscard]] sim::Side side_of(std::size_t people, bool playing_alien) noexcept {
    return (people == 0) != playing_alien ? sim::Side::Player : sim::Side::Enemy;
}

/// What a plan wrote for a people: `[script.human]` or `[script.alien]`.
[[nodiscard]] const sim::Script& script_of(const sim::ScenarioData& plan, std::size_t people) {
    return people == 0 ? plan.script_human : plan.script_alien;
}

[[nodiscard]] const sim::ScriptPoint* point_of(const sim::Script& script, std::string_view name) {
    const auto found
        = std::find_if(script.points.begin(), script.points.end(),
                       [name](const sim::ScriptPoint& point) { return point.name == name; });
    return found == script.points.end() ? nullptr : &*found;
}

} // namespace

std::string read_objective(std::size_t people, std::string_view key, std::string_view text,
                           int line, std::vector<MissionObjective>& objectives) {
    const auto* const named = std::find(kRuleNames.begin(), kRuleNames.end(), key);
    if (named == kRuleNames.end()) {
        return in_quotes(key) + " is no objective: they are hold, survive, destroy";
    }
    MissionObjective made;
    made.people = people;
    made.rule = static_cast<ObjectiveRule>(named - kRuleNames.begin());
    made.line = line;
    std::string form = in_quotes(key) + " is written " + std::string(key) + " = "
                       + std::string(kRuleForms.at(static_cast<std::size_t>(made.rule)));
    InlineTable table{text};
    if (!table.take('{')) {
        return form;
    }
    std::vector<std::string_view> said;
    while (!table.take('}')) {
        if (!said.empty() && !table.take(',')) {
            return form + ", with a comma between its values and a } to close it";
        }
        const std::string_view part = table.word();
        if (part.empty() || !table.take('=')) {
            return form;
        }
        if (!takes(made.rule, part)) {
            return in_quotes(part) + " is no part of " + in_quotes(key) + ", which is written "
                   + std::string(kRuleForms.at(static_cast<std::size_t>(made.rule)));
        }
        if (std::find(said.begin(), said.end(), part) != said.end()) {
            return in_quotes(part) + " is given twice in " + in_quotes(key);
        }
        said.push_back(part);
        Value value;
        value.quoted = table.open_string();
        if (value.quoted) {
            const std::optional<std::string_view> string = table.rest_of_string();
            if (!string.has_value()) {
                return in_quotes(part) + ": the string is never closed";
            }
            value.text = *string;
        } else {
            value.text = table.word();
        }
        if (std::string why = take_value(made, part, value); !why.empty()) {
            return why;
        }
    }
    if (!table.only_comment()) {
        return "there is something after the } of " + in_quotes(key);
    }
    for (const std::string_view part : {"at", "for", "kind"}) {
        if (takes(made.rule, part) && std::find(said.begin(), said.end(), part) == said.end()) {
            return in_quotes(key) + " has no " + in_quotes(part) + ": it is written "
                   + std::string(kRuleForms.at(static_cast<std::size_t>(made.rule)));
        }
    }
    objectives.push_back(std::move(made));
    return {};
}

std::string objectives_refusal(std::span<const MissionObjective> objectives,
                               const sim::ScenarioData& plan, const ManagedMission& managed) {
    for (const MissionObjective& objective : objectives) {
        const std::string section = "[script." + std::string(kPeoples.at(objective.people)) + "]";
        const sim::Script& script = script_of(plan, objective.people);
        if (script.empty() && script.layouts.empty()
            && !managed.doctrines.at(objective.people).has_value()) {
            return on_line(objective.line, table_of(objective.people)
                                               + " is for a side the mission does not script: its "
                                                 "plan has no "
                                               + section
                                               + (plan.script_sided || plan.script.empty()
                                                      ? ""
                                                      : " (a plain [script] names no side)"));
        }
        if (objective.rule == ObjectiveRule::Hold && point_of(script, objective.point) == nullptr) {
            return on_line(objective.line, "'hold' is at " + in_quotes(objective.point)
                                               + ", which is no point of " + section
                                               + " in the plan the mission opens with");
        }
    }
    return {};
}

std::string bind_objectives(std::span<const MissionObjective> objectives, sim::ScenarioData& data,
                            std::uint64_t seed, bool playing_alien, int width, int height) {
    if (objectives.empty()) {
        return {};
    }
    const sim::Bases bases = sim::base_tiles(seed, data);
    std::vector<sim::Objective> bound;
    for (const MissionObjective& objective : objectives) {
        const sim::Side own = side_of(objective.people, playing_alien);
        sim::Objective made;
        made.verdict
            = own == sim::Side::Player ? sim::WarOutcome::PlayerWon : sim::WarOutcome::PlayerLost;
        made.rule = objective.rule;
        made.mission = true;
        made.ticks = objective.ticks;
        made.side = own;
        if (objective.rule == ObjectiveRule::Destroy) {
            made.side = own == sim::Side::Player ? sim::Side::Enemy : sim::Side::Player;
            made.kind = objective.kind;
        }
        if (objective.rule == ObjectiveRule::Hold) {
            const sim::ScriptPoint* const point
                = point_of(script_of(data, objective.people), objective.point);
            if (point == nullptr) { // `objectives_refusal` says it better, and is asked first
                return on_line(objective.line,
                               "there is no point " + in_quotes(objective.point) + " to hold");
            }
            // As a script's own points are: made a tile, and refused off the map or on a mountain.
            sim::Script only;
            only.points.push_back(*point);
            std::string why = sim::resolve_points(only, bases, width, height);
            if (why.empty()) {
                why = sim::check_script(only, seed, width, height);
            }
            if (!why.empty()) {
                return on_line(objective.line, "'hold': " + why);
            }
            made.point = objective.point;
            made.x = only.points.front().x;
            made.y = only.points.front().y;
        }
        bound.push_back(std::move(made));
    }
    data.objectives = sim::with_built_in(std::move(bound));
    return {};
}

std::string objectives_text(std::span<const MissionObjective> objectives) {
    constexpr std::string_view kBuiltIn = "a side whose recycler is destroyed has lost\n";
    if (objectives.empty()) {
        return "no objectives: " + std::string(kBuiltIn);
    }
    std::string text;
    for (std::size_t people = 0; people < kPeoples.size(); ++people) {
        std::string lines;
        for (const MissionObjective& objective : objectives) {
            if (objective.people != people) {
                continue;
            }
            const sim::Tick seconds = objective.ticks / kSecond;
            switch (objective.rule) {
            case ObjectiveRule::Hold:
                lines += std::format("  - holding {} for {} s on end: a gun of its own within {} "
                                     "tiles of it, and no hostile gun; a tick it is not held "
                                     "starts the count again\n",
                                     objective.point, seconds, sim::kObjectiveHoldTiles);
                break;
            case ObjectiveRule::Survive:
                lines += std::format("  - surviving: its recycler is alive {} s into the battle\n",
                                     seconds);
                break;
            case ObjectiveRule::Destroy:
                lines
                    += std::format("  - destroying every {} the {} side has had (one it never "
                                   "had does not count)\n",
                                   spoken(unit_kind_name(objective.kind)), kPeoples.at(1 - people));
                break;
            }
        }
        text += table_of(people)
                + (lines.empty() ? std::string(": none of its own\n")
                                 : std::format(": the {} side wins by the first of these:\n{}",
                                               kPeoples.at(people), lines));
    }
    return text + "and after these, for both: " + std::string(kBuiltIn);
}

std::vector<std::string> objective_hud(const sim::Sim& sim, sim::Side side) {
    std::vector<std::string> lines;
    for (std::size_t i = 0; i < sim.objectives().size(); ++i) {
        const sim::Objective& objective = sim.objectives().at(i);
        if (!objective.mission || sim::winner_of(objective) != side) {
            continue;
        }
        if (objective.rule == ObjectiveRule::Destroy) {
            lines.push_back(capitals("destroy every " + spoken(unit_kind_name(objective.kind))));
            continue;
        }
        const sim::Tick banked = sim.objective_ticks(i);
        std::string line = objective.rule == ObjectiveRule::Hold
                               ? "hold the " + spoken(objective.point)
                               : std::string("survive");
        line += "  " + clock_text(banked) + " of " + clock_text(objective.ticks);
        // What stops a clock is asked of the battle now; a decided war's stand still for good.
        if (!sim.decided_by().has_value()) {
            if (objective.rule == ObjectiveRule::Survive) {
                line += sim.has_recycler(objective.side) ? "" : "  stopped - no recycler";
            } else if (const sim::GroundHeld who = sim.ground_held(objective); !who.held()) {
                line += who.hostile ? "  stopped - hostiles there" : "  stopped - nobody there";
            }
        }
        lines.push_back(capitals(std::move(line)));
    }
    return lines;
}

std::string objective_line(const sim::Sim& sim, std::size_t index, bool playing_alien) {
    const sim::Objective& objective = sim.objectives().at(index);
    const bool human = (sim::winner_of(objective) == sim::Side::Player) != playing_alien;
    const bool met = sim.decided_by() == std::optional{index};
    std::string line = "objective: " + std::string(kPeoples.at(human ? 0 : 1)) + " ";
    const std::string banked = ", " + std::to_string(sim.objective_ticks(index)) + " of "
                               + std::to_string(objective.ticks) + " ticks";
    switch (objective.rule) {
    case ObjectiveRule::Hold: {
        const sim::GroundHeld who = sim.ground_held(objective);
        const std::string where = "the " + spoken(objective.point);
        if (met || who.held()) {
            line += "holds " + where;
        } else {
            line += "does not hold " + where
                    + (who.hostile ? " (hostile guns there)" : " (none of its guns there)");
        }
        line += banked;
        break;
    }
    case ObjectiveRule::Survive:
        line += (met || sim.has_recycler(objective.side) ? "survives"
                                                         : "has no recycler to survive with")
                + banked;
        break;
    case ObjectiveRule::Destroy:
        line += (met ? "has destroyed every " : "is to destroy every ")
                + spoken(unit_kind_name(objective.kind));
        break;
    }
    return line + (met ? ": met, and the war is decided" : "");
}

// The block is the sim's own list, sides and tiles as they were bound, so a replay needs neither
// the mission's directory nor its plan's points: `player hold X Y TICKS NAME`, `enemy survive
// TICKS`, `player destroy KIND`. The side is the one it is a WIN for.
std::string write_objectives(const sim::Sim& sim) {
    std::string text;
    for (const sim::Objective& objective : sim.objectives()) {
        if (!objective.mission) {
            continue;
        }
        text += std::string(sim::to_string(sim::winner_of(objective))) + ' '
                + std::string(name_of(objective.rule)) + ' ';
        switch (objective.rule) {
        case ObjectiveRule::Hold:
            text += std::to_string(objective.x) + ' ' + std::to_string(objective.y) + ' '
                    + std::to_string(objective.ticks) + ' ' + objective.point;
            break;
        case ObjectiveRule::Survive:
            text += std::to_string(objective.ticks);
            break;
        case ObjectiveRule::Destroy:
            text += unit_kind_name(objective.kind);
            break;
        }
        text += '\n';
    }
    return text;
}

namespace {

/// One line of the block, without its newline; nothing when it is none.
[[nodiscard]] std::optional<sim::Objective> parse_line(std::string_view line) {
    std::vector<std::string_view> words;
    for (std::size_t from = 0; from <= line.size();) {
        const std::size_t to = std::min(line.find(' ', from), line.size());
        words.push_back(line.substr(from, to - from));
        from = to + 1;
    }
    if (words.size() < 3) {
        return std::nullopt;
    }
    const bool player = words.at(0) == sim::to_string(sim::Side::Player);
    if (!player && words.at(0) != sim::to_string(sim::Side::Enemy)) {
        return std::nullopt;
    }
    sim::Objective made;
    made.mission = true;
    made.verdict = player ? sim::WarOutcome::PlayerWon : sim::WarOutcome::PlayerLost;
    made.side = player ? sim::Side::Player : sim::Side::Enemy;
    const auto ticks = [&made](std::string_view word) {
        return parse_number(word, made.ticks) && made.ticks >= 1
               && made.ticks <= sim::kMaxScriptTick;
    };
    const auto tile = [](std::string_view word, int& value) {
        return parse_number(word, value) && value >= 0 && value < sim::kMapTiles;
    };
    if (words.at(1) == name_of(ObjectiveRule::Hold) && words.size() == 6) {
        made.rule = ObjectiveRule::Hold;
        made.point = std::string(words.at(5));
        const bool good = tile(words.at(2), made.x) && tile(words.at(3), made.y)
                          && ticks(words.at(4)) && !made.point.empty();
        return good ? std::optional{made} : std::nullopt;
    }
    if (words.at(1) == name_of(ObjectiveRule::Survive) && words.size() == 3) {
        made.rule = ObjectiveRule::Survive;
        return ticks(words.at(2)) ? std::optional{made} : std::nullopt;
    }
    if (words.at(1) == name_of(ObjectiveRule::Destroy) && words.size() == 3) {
        const std::optional<sim::UnitKind> kind = unit_kind_named(words.at(2));
        made.side = player ? sim::Side::Enemy : sim::Side::Player;
        made.kind = kind.value_or(made.kind);
        return kind.has_value() ? std::optional{made} : std::nullopt;
    }
    return std::nullopt;
}

} // namespace

std::string parse_objectives(std::string_view body, std::vector<sim::Objective>& objectives) {
    if (body.empty()) {
        return "it is empty";
    }
    while (!body.empty()) {
        const std::size_t end = body.find('\n');
        const std::string_view line = body.substr(0, end);
        std::optional<sim::Objective> made
            = end == std::string_view::npos ? std::nullopt : parse_line(line);
        if (!made.has_value()) {
            return in_quotes(line) + " is no objective";
        }
        objectives.push_back(std::move(*made));
        body.remove_prefix(end + 1);
    }
    return {};
}

} // namespace protekt::app

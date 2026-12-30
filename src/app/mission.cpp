#include "protekt/app/mission.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

#include "protekt/app/args.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/objectives.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/alphabet.hpp"
#include "protekt/sim/scenario.hpp"

namespace protekt::app {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kBlockQuote = "\"\"\"";

[[nodiscard]] std::string_view trim(std::string_view text) {
    constexpr std::string_view kBlank = " \t\r";
    const std::size_t first = text.find_first_not_of(kBlank);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kBlank) - first + 1);
}

/// Nothing but blanks, or a comment: what may follow a header or a value on its line.
[[nodiscard]] bool only_comment(std::string_view text) {
    const std::string_view rest = trim(text);
    return rest.empty() || rest.front() == '#';
}

/// A table's or a key's name: letters, digits, `_`, `-`, and a table's dots.
[[nodiscard]] bool is_name(std::string_view text) {
    constexpr std::string_view kNameLetters
        = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.";
    return !text.empty() && text.find_first_not_of(kNameLetters) == std::string_view::npos;
}

/// Where the string that opens `text` closes (the index of its last quote), or npos.
[[nodiscard]] std::size_t string_end(std::string_view text) {
    for (std::size_t i = 1; i < text.size(); ++i) {
        if (text[i] == '\\') {
            ++i;
        } else if (text[i] == '"') {
            return i;
        }
    }
    return std::string_view::npos;
}

/// Reads the value `text` opens, taking further lines from `in` for a `"""` block. Empty when it
/// reads, else why not.
[[nodiscard]] std::string value_refusal(std::string_view text, std::istream& in, int& line) {
    if (text.starts_with(kBlockQuote)) {
        std::string row{text.substr(kBlockQuote.size())};
        std::size_t close = row.find(kBlockQuote);
        while (close == std::string::npos) {
            if (!std::getline(in, row)) {
                return "the \"\"\" that opens this text is never closed";
            }
            ++line;
            close = row.find(kBlockQuote);
        }
        return only_comment(std::string_view{row}.substr(close + kBlockQuote.size()))
                   ? std::string{}
                   : "there is something after the closing \"\"\"";
    }
    if (text.starts_with('"')) {
        const std::size_t close = string_end(text);
        if (close == std::string_view::npos) {
            return "the string is never closed";
        }
        return only_comment(text.substr(close + 1)) ? std::string{}
                                                    : "there is something after the closing quote";
    }
    const std::string_view word = trim(text.substr(0, text.find('#')));
    std::int64_t number = 0;
    if (word == "true" || word == "false" || parse_number(word, number)) {
        return {};
    }
    return "a value is a \"string\", a \"\"\" block, a whole number, true or false";
}

[[nodiscard]] std::string on_line(int line, std::string_view why) {
    return "line " + std::to_string(line) + ": " + std::string{why};
}

/// The names of the `.toml` files in `folder`, sorted; not one that starts with a dot (an
/// editor's).
[[nodiscard]] std::vector<std::string> plans_in(const fs::path& folder) {
    std::vector<std::string> plans;
    std::error_code ignored;
    std::error_code failed;
    for (fs::directory_iterator it(folder, failed); !failed && it != fs::directory_iterator{};
         it.increment(failed)) {
        const std::string name = it->path().filename().string();
        if (it->path().extension() == ".toml" && !name.starts_with('.')
            && it->is_regular_file(ignored)) {
            plans.push_back(name);
        }
    }
    std::sort(plans.begin(), plans.end());
    return plans;
}

/// The plan of the mission in `dir`: `active.toml` if it is there, else the one plan in
/// `scenarios/`.
void find_plan(const fs::path& dir, Mission& mission) {
    std::error_code ignored;
    const fs::path active = dir / "active.toml";
    if (fs::exists(active, ignored)) {
        mission.plan = active.string();
        if (!fs::is_regular_file(active, ignored)) {
            mission.error = "'" + mission.plan + "' is not a file";
        }
        return;
    }
    const fs::path folder = dir / "scenarios";
    const std::vector<std::string> plans = plans_in(folder);
    if (plans.empty()) {
        mission.error = "the mission has no plan: looked for '" + active.string()
                        + "', then for a .toml file in '" + folder.string() + "'";
        return;
    }
    if (plans.size() > 1) {
        std::string names;
        for (const std::string& name : plans) {
            names += (names.empty() ? "" : ", ") + name;
        }
        mission.error = "the mission has " + std::to_string(plans.size()) + " plans in '"
                        + folder.string() + "' (" + names + ") and no '" + active.string()
                        + "' to say which is played";
        return;
    }
    mission.plan = (folder / plans.front()).string();
}

/// The thresholds `table` tunes, or null when it is not one of the two tables that do.
[[nodiscard]] ai::Thresholds* thresholds_of(MissionSettings& settings, std::string_view table) {
    if (table == "thresholds.human") {
        return &settings.thresholds.at(0);
    }
    return table == "thresholds.alien" ? &settings.thresholds.at(1) : nullptr;
}

/// Sets the number `key` names. Empty when it is one and `text` is a value for it, else why not.
[[nodiscard]] std::string threshold_refusal(ai::Thresholds& thresholds, std::string_view key,
                                            std::string_view text) {
    const auto row
        = std::find_if(ai::kThresholds.begin(), ai::kThresholds.end(),
                       [key](const ai::ThresholdRow& known) { return known.name == key; });
    if (row == ai::kThresholds.end()) {
        std::string names;
        for (const ai::ThresholdRow& known : ai::kThresholds) {
            names += (names.empty() ? "" : ", ") + std::string{known.name};
        }
        return "is no threshold: they are " + names;
    }
    const std::string_view word = trim(text.substr(0, text.find('#')));
    std::int64_t number = 0;
    if (!parse_number(word, number) || number < row->low || number > row->high) {
        return "is a whole number " + std::to_string(row->low) + ".." + std::to_string(row->high)
               + ", got '" + std::string{word} + "'";
    }
    thresholds.*(row->value) = static_cast<int>(number);
    return {};
}

/// The doctrine `table` opens, or null when it is not one of the two tables that are one.
[[nodiscard]] ai::Doctrine* open_doctrine(MissionSettings& settings, std::string_view table) {
    if (table == "doctrine.human") {
        return &settings.doctrines.at(0).emplace();
    }
    return table == "doctrine.alien" ? &settings.doctrines.at(1).emplace() : nullptr;
}

/// The people whose `[objectives.SIDE]` `table` is, or none.
[[nodiscard]] std::optional<std::size_t> objectives_of(std::string_view table) {
    for (std::size_t people = 0; people < kPeoples.size(); ++people) {
        if (table == "objectives." + std::string(kPeoples.at(people))) {
            return people;
        }
    }
    return std::nullopt;
}

/// Reads one `event -> state` into `rules`. Empty when it is one, else why not.
[[nodiscard]] std::string rule_refusal(std::vector<ai::DoctrineRule>& rules,
                                       std::string_view text) {
    constexpr std::string_view kArrow = "->";
    const std::size_t arrow = text.find(kArrow);
    const std::string quoted = "'" + std::string(text) + "'";
    if (arrow == std::string_view::npos) {
        return quoted + " is no rule: one is \"event -> state\"";
    }
    const std::string_view event = trim(text.substr(0, arrow));
    const std::string_view state = trim(text.substr(arrow + kArrow.size()));
    if (event.empty() || !is_state_name(state)) {
        return quoted
               + " is no rule: one is \"event -> state\", and a state is the name of a file in "
                 "states/, without its .toml";
    }
    const auto row = std::find_if(sim::kFacts.begin(), sim::kFacts.end(),
                                  [event](const sim::FactRow& fact) { return fact.name == event; });
    if (row == sim::kFacts.end()) {
        std::string names;
        for (const sim::FactRow& fact : sim::kFacts) {
            names += (names.empty() ? "" : ", ") + std::string{fact.name};
        }
        return "'" + std::string(event) + "' is no event: they are " + names;
    }
    const auto twice = std::find_if(rules.begin(), rules.end(), [&](const ai::DoctrineRule& rule) {
        return rule.event == row->when;
    });
    if (twice != rules.end()) {
        return "'" + std::string(event) + "' has two rules, to " + twice->state + " and to "
               + std::string(state) + ": an event has one";
    }
    rules.push_back(ai::DoctrineRule{row->when, std::string(state)});
    return {};
}

/// Reads a `[ "...", ]` list of rules that `text` opens, over as many lines of `in` as it takes.
/// Empty when it reads; else why not, and `line` is the line it stopped at.
[[nodiscard]] std::string rules_refusal(std::vector<ai::DoctrineRule>& rules, std::string_view text,
                                        std::istream& in, int& line) {
    constexpr std::string_view kNoList
        = "'when' is a list of rules, [\"event -> state\", \"event -> state\"]";
    std::string row{trim(text)};
    if (!row.starts_with('[')) {
        return std::string{kNoList};
    }
    std::string_view rest = trim(std::string_view{row}.substr(1));
    bool needs_comma = false;
    while (true) {
        if (only_comment(rest)) {
            if (!std::getline(in, row)) {
                return "the [ that opens 'when' is never closed";
            }
            ++line;
            rest = trim(row);
            continue;
        }
        if (rest.front() == ']') {
            return only_comment(rest.substr(1)) ? std::string{}
                                                : "there is something after the ] of 'when'";
        }
        if (needs_comma) {
            if (rest.front() != ',') {
                return "the rules of 'when' have a comma between them";
            }
            needs_comma = false;
            rest = trim(rest.substr(1));
            continue;
        }
        const std::size_t close = rest.front() == '"' ? string_end(rest) : std::string_view::npos;
        if (close == std::string_view::npos) {
            return std::string{kNoList};
        }
        if (std::string why = rule_refusal(rules, rest.substr(1, close - 1)); !why.empty()) {
            return why;
        }
        needs_comma = true;
        rest = trim(rest.substr(close + 1));
    }
}

/// Reads one key of a doctrine. Empty when it reads, else why not.
[[nodiscard]] std::string doctrine_refusal(ai::Doctrine& doctrine, std::string_view key,
                                           std::string_view text, std::istream& in, int& line) {
    if (key == "when") {
        return rules_refusal(doctrine.rules, text, in, line);
    }
    const std::string named = "'" + std::string(key) + "' ";
    if (key == "dwell") {
        std::int64_t ticks = 0;
        const std::string_view word = trim(text.substr(0, text.find('#')));
        if (!parse_number(word, ticks) || ticks < 1 || ticks > sim::kMaxScriptTick) {
            return named + "is a whole number of ticks, 30 a second, 1.."
                   + std::to_string(sim::kMaxScriptTick) + ", got '" + std::string(word) + "'";
        }
        doctrine.dwell = static_cast<sim::Tick>(ticks);
        return {};
    }
    if (key != "start" && key != "default") {
        return named + "is no key of a doctrine: they are start, default, dwell, when";
    }
    const std::string_view value = trim(text);
    const std::size_t close = value.starts_with('"') ? string_end(value) : std::string_view::npos;
    if (close == std::string_view::npos || !only_comment(value.substr(close + 1))
        || !is_state_name(value.substr(1, close - 1))) {
        return named + "is a \"state\": the name of a file in states/, without its .toml";
    }
    (key == "start" ? doctrine.start : doctrine.fallback) = value.substr(1, close - 1);
    return {};
}

/// The two tables a doctrine may be, humans first.
constexpr std::array<std::string_view, 2> kDoctrineTables{"[doctrine.human]", "[doctrine.alien]"};

/// What the doctrines lack, once the file is read; empty when nothing.
[[nodiscard]] std::string doctrines_lack(const MissionSettings& settings) {
    for (std::size_t side = 0; side < kDoctrineTables.size(); ++side) {
        const std::optional<ai::Doctrine>& doctrine = settings.doctrines.at(side);
        if (doctrine.has_value() && (doctrine->start.empty() || doctrine->fallback.empty())) {
            return std::string(kDoctrineTables.at(side)) + " has no '"
                   + (doctrine->start.empty() ? "start" : "default") + "'";
        }
    }
    return {};
}

/// Every state `doctrine` names, once or more.
[[nodiscard]] std::vector<std::string> named_by(const ai::Doctrine& doctrine) {
    std::vector<std::string> named{doctrine.start, doctrine.fallback};
    for (const ai::DoctrineRule& rule : doctrine.rules) {
        named.push_back(rule.state);
    }
    return named;
}

/// Why the state in `path` cannot be played by the sides that name it, or empty; its bytes go to
/// `text`. `[script]` is the side that is not driven, so the humans' is judged from the alien's
/// chair.
[[nodiscard]] std::string state_refusal(const fs::path& path, std::string_view state,
                                        const Mission& mission, std::string& text) {
    if (!read_file(path, text)) {
        return "it cannot be read";
    }
    const ScenarioParse plan = load_plan_data(text);
    if (!plan.ok) {
        return plan.error;
    }
    if (plan.data.script_sided) {
        return "a state is written with a plain [script], and this has [script.human] or "
               "[script.alien]";
    }
    for (std::size_t side = 0; side < kDoctrineTables.size(); ++side) {
        const std::optional<ai::Doctrine>& doctrine = mission.doctrines.at(side);
        if (doctrine.has_value() && doctrine->names(state)) {
            sim::ScenarioData data = plan.data;
            if (std::string why = sim::choose_script(data, side == 0); !why.empty()) {
                return std::string(kDoctrineTables.at(side)) + " names it: " + why;
            }
        }
    }
    return {};
}

/// G175: reads every state of the mission in `dir`, and refuses a doctrine that names another.
void find_states(const fs::path& dir, const std::string& settings, Mission& mission) {
    const fs::path folder = dir / "states";
    for (const std::string& file : plans_in(folder)) {
        const std::string state = fs::path(file).stem().string();
        std::string text;
        if (const std::string why = state_refusal(folder / file, state, mission, text);
            !why.empty()) {
            mission.error = (folder / file).string() + ": " + why;
            return;
        }
        mission.states.push_back(state);
        mission.managed.states.push_back(StatePlan{state, std::move(text)});
    }
    for (std::size_t side = 0; side < kDoctrineTables.size(); ++side) {
        const std::optional<ai::Doctrine>& doctrine = mission.doctrines.at(side);
        if (!doctrine.has_value()) {
            continue;
        }
        for (const std::string& state : named_by(*doctrine)) {
            if (std::find(mission.states.begin(), mission.states.end(), state)
                == mission.states.end()) {
                const fs::path file = folder / fs::path(state).replace_extension(".toml");
                mission.error = settings;
                mission.error.append(": ")
                    .append(kDoctrineTables.at(side))
                    .append(" names the state '")
                    .append(state)
                    .append("', and there is no '")
                    .append(file.string())
                    .append("'");
                return;
            }
        }
    }
}

} // namespace

bool is_state_name(std::string_view text) {
    return is_name(text) && text.find('.') == std::string_view::npos;
}

const StatePlan* ManagedMission::state(std::string_view name) const {
    const auto found = std::find_if(states.begin(), states.end(),
                                    [name](const StatePlan& plan) { return plan.name == name; });
    return found == states.end() ? nullptr : &*found;
}

std::string read_managed(ManagedMission& mission) {
    MissionSettings read = read_mission_settings(mission.settings);
    if (!read.error.empty()) {
        return "the mission: " + read.error;
    }
    std::set<std::string_view> names;
    for (const StatePlan& state : mission.states) {
        if (!is_state_name(state.name)) {
            return "'" + state.name + "' is no state's name";
        }
        if (!names.insert(state.name).second) {
            return "the state '" + state.name + "' is there twice";
        }
    }
    bool any = false;
    for (std::size_t side = 0; side < kDoctrineTables.size(); ++side) {
        const std::optional<ai::Doctrine>& doctrine = read.doctrines.at(side);
        if (!doctrine.has_value()) {
            continue;
        }
        any = true;
        for (const std::string& state : named_by(*doctrine)) {
            if (mission.state(state) == nullptr) {
                return std::string(kDoctrineTables.at(side)) + " names the state '" + state
                       + "', and it is not there";
            }
        }
    }
    if (!any) {
        return "the mission has no doctrine";
    }
    mission.thresholds = read.thresholds;
    mission.doctrines = std::move(read.doctrines);
    return {};
}

MissionSettings read_mission_settings(std::string_view text) {
    MissionSettings read;
    std::istringstream in{std::string{text}};
    std::string raw;
    std::set<std::string> tables;
    std::set<std::string> keys;            // of the table being read
    ai::Thresholds* thresholds = nullptr;  // the ones the table being read tunes, if it does
    ai::Doctrine* doctrine = nullptr;      // the one it is, if it is one
    std::optional<std::size_t> objectives; // G189: the people whose the table is, if it is one
    int line = 0;
    const auto refused = [&read](int at, std::string_view why) {
        read.error = on_line(at, why);
        return read;
    };
    while (std::getline(in, raw)) {
        ++line;
        const std::string_view row = trim(raw);
        if (only_comment(row)) {
            continue;
        }
        if (row.front() == '[') {
            const std::size_t close = row.find(']');
            const std::string_view name
                = close == std::string_view::npos ? std::string_view{} : row.substr(1, close - 1);
            if (!is_name(name) || !only_comment(row.substr(close + 1))) {
                return refused(line, "a table header is [name]");
            }
            if (!tables.insert(std::string{name}).second) {
                return refused(line, "the table [" + std::string{name} + "] is opened twice");
            }
            keys.clear();
            thresholds = thresholds_of(read, name);
            doctrine = open_doctrine(read, name);
            if (doctrine == nullptr && (name == "doctrine" || name.starts_with("doctrine."))) {
                return refused(line, "there is no table [" + std::string{name}
                                         + "]: a doctrine is one side's, [doctrine.human] or "
                                           "[doctrine.alien]");
            }
            objectives = objectives_of(name);
            if (!objectives.has_value()
                && (name == "objectives" || name.starts_with("objectives."))) {
                return refused(line, "there is no table [" + std::string{name}
                                         + "]: an objective is one side's, [objectives.human] or "
                                           "[objectives.alien]");
            }
            continue;
        }
        const std::size_t equals = row.find('=');
        const std::string key{trim(row.substr(0, equals))};
        if (equals == std::string_view::npos || !is_name(key)) {
            return refused(line, "expected 'key = value'");
        }
        if (tables.empty()) {
            return refused(line, "'" + key + "' comes before any [table]");
        }
        if (!keys.insert(key).second) {
            return refused(line, "'" + key + "' is given twice in one table");
        }
        if (thresholds != nullptr) {
            if (const std::string why = threshold_refusal(*thresholds, key, row.substr(equals + 1));
                !why.empty()) {
                std::string said = "'";
                said.append(key).append("' ").append(why);
                return refused(line, said);
            }
            continue;
        }
        if (doctrine != nullptr) {
            if (const std::string why
                = doctrine_refusal(*doctrine, key, row.substr(equals + 1), in, line);
                !why.empty()) {
                return refused(line, why);
            }
            continue;
        }
        if (objectives.has_value()) {
            if (const std::string why = read_objective(
                    *objectives, key, trim(row.substr(equals + 1)), line, read.objectives);
                !why.empty()) {
                return refused(line, why);
            }
            continue;
        }
        const int opened = line;
        if (const std::string why = value_refusal(trim(row.substr(equals + 1)), in, line);
            !why.empty()) {
            std::string said = "'";
            said.append(key).append("': ").append(why);
            return refused(opened, said);
        }
    }
    read.error = doctrines_lack(read);
    return read;
}

Mission find_mission(const fs::path& dir) {
    Mission mission;
    std::error_code ignored;
    const fs::path map = dir / "map.map";
    if (!fs::is_regular_file(map, ignored)) {
        mission.error = "the mission has no ground: looked for '" + map.string() + "'";
        return mission;
    }
    mission.map = map.string();
    const fs::path settings = dir / "mission.toml";
    mission.has_settings = fs::exists(settings, ignored);
    if (mission.has_settings) {
        std::string text;
        if (!fs::is_regular_file(settings, ignored) || !read_file(settings, text)) {
            mission.error = "cannot read '" + settings.string() + "'";
            return mission;
        }
        const MissionSettings read = read_mission_settings(text);
        if (!read.error.empty()) {
            mission.error = settings.string() + ": " + read.error;
            return mission;
        }
        mission.thresholds = read.thresholds;
        mission.doctrines = read.doctrines;
        mission.objectives = read.objectives;
        if (read.doctrines.at(0).has_value() || read.doctrines.at(1).has_value()) {
            find_states(dir, settings.string(), mission);
            if (!mission.error.empty()) {
                return mission;
            }
            mission.managed.settings = std::move(text);
            mission.managed.thresholds = read.thresholds;
            mission.managed.doctrines = read.doctrines;
        }
    }
    find_plan(dir, mission);
    return mission;
}

} // namespace protekt::app

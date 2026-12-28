#include "protekt/app/mission.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <sstream>
#include <system_error>
#include <vector>

#include "protekt/app/args.hpp"
#include "protekt/app/dump.hpp"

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
    std::vector<std::string> plans;
    std::error_code failed;
    for (fs::directory_iterator it(folder, failed); !failed && it != fs::directory_iterator{};
         it.increment(failed)) {
        const std::string name = it->path().filename().string();
        if (it->path().extension() == ".toml" && !name.starts_with('.')
            && it->is_regular_file(ignored)) {
            plans.push_back(name);
        }
    }
    if (plans.empty()) {
        mission.error = "the mission has no plan: looked for '" + active.string()
                        + "', then for a .toml file in '" + folder.string() + "'";
        return;
    }
    if (plans.size() > 1) {
        std::sort(plans.begin(), plans.end());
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

} // namespace

MissionSettings read_mission_settings(std::string_view text) {
    MissionSettings read;
    std::istringstream in{std::string{text}};
    std::string raw;
    std::set<std::string> tables;
    std::set<std::string> keys;           // of the table being read
    ai::Thresholds* thresholds = nullptr; // the ones the table being read tunes, if it does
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
        const int opened = line;
        if (const std::string why = value_refusal(trim(row.substr(equals + 1)), in, line);
            !why.empty()) {
            std::string said = "'";
            said.append(key).append("': ").append(why);
            return refused(opened, said);
        }
    }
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
    }
    find_plan(dir, mission);
    return mission;
}

} // namespace protekt::app

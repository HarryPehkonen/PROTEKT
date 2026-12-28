#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/manager.hpp"
#include "protekt/ai/situations.hpp"

namespace protekt::app {

/// G161: A MISSION DIRECTORY, resolved to the two files a battle is played from. It is a way of
/// finding files and nothing else: what it finds is played exactly as `--mapfile map` and
/// `--scenario plan` play it.
///
///     missions/<name>/
///         map.map               the ground, and the directory is its only authority
///         mission.toml          the brief, the look floor (unused yet), the thresholds and the
///                               doctrines
///         states/<name>.toml    G175: the plans a doctrine names
///         active.toml           the plan, when it exists
///         scenarios/<name>.toml else the plan, when there is exactly one
struct Mission {
    std::string map{};
    std::string plan{};
    bool has_settings{false};                   ///< there is a `mission.toml` (it may be left out)
    std::array<ai::Thresholds, 2> thresholds{}; ///< G172: humans first, as `sim::Bases`
    /// G175: humans first; none for a side that has none. Nothing acts on one yet.
    std::array<std::optional<ai::Doctrine>, 2> doctrines{};
    std::vector<std::string> states{}; ///< every state there is, sorted; empty with no doctrine
    /// Why the directory cannot be played, a sentence naming the file it looked for; empty when it
    /// can.
    std::string error{};
};

/// Finds the files of the mission in `dir`. The map and the plan are looked for, not read: what is
/// inside them is refused by their own parsers. Names starting with a dot are nobody's plan (an
/// editor's lock and swap files). G175: with a doctrine, every state IS read, and refused by name
/// when it is not a plan with a plain `[script]` that the side naming it can play. What only the
/// ground or the battle can say (a point off the map) is still the swap's to refuse.
[[nodiscard]] Mission find_mission(const std::filesystem::path& dir);

/// What a `mission.toml` says that something reads.
struct MissionSettings {
    std::array<ai::Thresholds, 2> thresholds{}; ///< humans first; what is not said is the default
    std::array<std::optional<ai::Doctrine>, 2> doctrines{}; ///< G175: humans first
    std::string error{}; ///< empty when it reads, else "line N: ..."
};

/// Reads a `mission.toml`. The same kind of strict subset of TOML the other files take -- `[table]`
/// headers, `key = value` with a string, a `"""` block, a whole number, `true` or `false`, and `#`
/// comments. G172: `[thresholds.human]` and `[thresholds.alien]` take the names of
/// `ai::kThresholds` and whole numbers in their ranges, and nothing else. G175: `[doctrine.human]`
/// and `[doctrine.alien]` take `start`, `default` (both needed), `dwell` (ticks; 900 when it is not
/// said) and `when`, a list of "event -> state" that may run over lines; no other `[doctrine...]`
/// is taken. Whether a state exists is `find_mission`'s to say. WHICH other tables and keys there
/// are is not checked, because nothing acts on one yet.
[[nodiscard]] MissionSettings read_mission_settings(std::string_view text);

} // namespace protekt::app

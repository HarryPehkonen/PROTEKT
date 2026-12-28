#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <string_view>

#include "protekt/ai/situations.hpp"

namespace protekt::app {

/// G161: A MISSION DIRECTORY, resolved to the two files a battle is played from. It is a way of
/// finding files and nothing else: what it finds is played exactly as `--mapfile map` and
/// `--scenario plan` play it.
///
///     missions/<name>/
///         map.map               the ground, and the directory is its only authority
///         mission.toml          the brief, the look floor (unused yet) and the thresholds
///         active.toml           the plan, when it exists
///         scenarios/<name>.toml else the plan, when there is exactly one
struct Mission {
    std::string map{};
    std::string plan{};
    bool has_settings{false};                   ///< there is a `mission.toml` (it may be left out)
    std::array<ai::Thresholds, 2> thresholds{}; ///< G172: humans first, as `sim::Bases`
    /// Why the directory cannot be played, a sentence naming the file it looked for; empty when it
    /// can.
    std::string error{};
};

/// Finds the files of the mission in `dir`. The map and the plan are looked for, not read: what is
/// inside them is refused by their own parsers. Names starting with a dot are nobody's plan (an
/// editor's lock and swap files).
[[nodiscard]] Mission find_mission(const std::filesystem::path& dir);

/// What a `mission.toml` says that something reads.
struct MissionSettings {
    std::array<ai::Thresholds, 2> thresholds{}; ///< humans first; what is not said is the default
    std::string error{};                        ///< empty when it reads, else "line N: ..."
};

/// Reads a `mission.toml`. The same kind of strict subset of TOML the other files take -- `[table]`
/// headers, `key = value` with a string, a `"""` block, a whole number, `true` or `false`, and `#`
/// comments. G172: `[thresholds.human]` and `[thresholds.alien]` take the names of
/// `ai::kThresholds` and whole numbers in their ranges, and nothing else. WHICH other tables and
/// keys there are is not checked, because nothing acts on one yet.
[[nodiscard]] MissionSettings read_mission_settings(std::string_view text);

} // namespace protekt::app

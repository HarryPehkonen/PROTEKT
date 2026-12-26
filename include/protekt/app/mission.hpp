#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace protekt::app {

/// G161: A MISSION DIRECTORY, resolved to the two files a battle is played from. It is a way of
/// finding files and nothing else: what it finds is played exactly as `--mapfile map` and
/// `--scenario plan` play it.
///
///     missions/<name>/
///         map.map               the ground, and the directory is its only authority
///         mission.toml          the brief and the look floor: must parse, changes nothing yet
///         active.toml           the plan, when it exists
///         scenarios/<name>.toml else the plan, when there is exactly one
struct Mission {
    std::string map{};
    std::string plan{};
    bool has_settings{false}; ///< there is a `mission.toml` (it may be left out)
    /// Why the directory cannot be played, a sentence naming the file it looked for; empty when it
    /// can.
    std::string error{};
};

/// Finds the files of the mission in `dir`. The map and the plan are looked for, not read: what is
/// inside them is refused by their own parsers. Names starting with a dot are nobody's plan (an
/// editor's lock and swap files).
[[nodiscard]] Mission find_mission(const std::filesystem::path& dir);

/// Whether `text` reads as a `mission.toml`: empty when it does, else "line N: ...". The same kind
/// of strict subset of TOML the other files take -- `[table]` headers, `key = value` with a string,
/// a `"""` block, a whole number, `true` or `false`, and `#` comments. WHICH tables and keys there
/// are is not checked, because nothing acts on one yet.
[[nodiscard]] std::string mission_settings_refusal(std::string_view text);

} // namespace protekt::app

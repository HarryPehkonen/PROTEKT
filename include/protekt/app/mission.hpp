#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/manager.hpp"
#include "protekt/ai/situations.hpp"
#include "protekt/sim/objective.hpp"

namespace protekt::app {

/// The two peoples, in the order everything a mission says by side is kept in.
inline constexpr std::array<std::string_view, 2> kPeoples{"human", "alien"};

/// One state of a doctrine: its name, and its file's bytes.
struct StatePlan {
    std::string name{};
    std::string text{};
    bool operator==(const StatePlan&) const = default;
};

/// G176: WHAT A MISSION'S MANAGERS RUN ON: its `mission.toml` and its states, the bytes as they
/// were read ONCE when the battle was opened -- so what was checked is what is played, and what a
/// dump carries -- and what the first of them says.
struct ManagedMission {
    std::string settings{}; ///< `mission.toml`; empty when there is no doctrine
    std::vector<StatePlan> states{};
    std::array<ai::Thresholds, 2> thresholds{};             ///< humans first
    std::array<std::optional<ai::Doctrine>, 2> doctrines{}; ///< humans first
    [[nodiscard]] const StatePlan* state(std::string_view name) const;
};

/// A `ManagedMission` from its bytes alone, as a dump has them. The refusal, or empty: settings
/// that do not read or have no doctrine, a state's name that is none or is there twice, a state a
/// doctrine names that is not there. Whether a state is a plan is the swap's to say.
[[nodiscard]] std::string read_managed(ManagedMission& mission);

/// Whether `text` may name a state: a file's name without its `.toml`, so no path.
[[nodiscard]] bool is_state_name(std::string_view text);

/// G189: ONE CONDITION A SIDE WINS BY, as a `[objectives.SIDE]` table of a `mission.toml` writes
/// it.
struct MissionObjective {
    std::size_t people{}; ///< whose it is and whom it is a win for: 0 human, 1 alien
    sim::ObjectiveRule rule{sim::ObjectiveRule::Destroy};
    std::string point{};                         ///< `hold`: a point of that side's script
    sim::Tick ticks{};                           ///< `hold`, `survive`: `for`, in ticks
    sim::UnitKind kind{sim::UnitKind::Recycler}; ///< `destroy`: the OTHER side's
    int line{};                                  ///< where it is written, for a refusal
    bool operator==(const MissionObjective&) const = default;
};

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
    /// G175: humans first; none for a side that has none.
    std::array<std::optional<ai::Doctrine>, 2> doctrines{};
    /// G189: in the order written, which is the order they are asked in; empty with no table.
    std::vector<MissionObjective> objectives{};
    std::vector<std::string> states{}; ///< every state there is, sorted; empty with no doctrine
    ManagedMission managed{};          ///< G176: the bytes of the same; empty with no doctrine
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
    std::vector<MissionObjective> objectives{};             ///< G189: in the order written
    std::string error{}; ///< empty when it reads, else "line N: ..."
};

/// Reads a `mission.toml`. The same kind of strict subset of TOML the other files take -- `[table]`
/// headers, `key = value` with a string, a `"""` block, a whole number, `true` or `false`, and `#`
/// comments. G172: `[thresholds.human]` and `[thresholds.alien]` take the names of
/// `ai::kThresholds` and whole numbers in their ranges, and nothing else. G175: `[doctrine.human]`
/// and `[doctrine.alien]` take `start`, `default` (both needed), `dwell` (ticks; 900 when it is not
/// said) and `when`, a list of "event -> state" that may run over lines; no other `[doctrine...]`
/// is taken. G189: `[objectives.human]` and `[objectives.alien]` take `hold = { at = "POINT", for =
/// SECONDS }`, `survive = { for = SECONDS }` and `destroy = { kind = "KIND" }`, each at most once.
/// Whether a state exists is `read_managed`'s to say, and whether a point does
/// `objectives_refusal`'s. WHICH other tables and keys there are is not checked, because nothing
/// acts on them yet.
[[nodiscard]] MissionSettings read_mission_settings(std::string_view text);

} // namespace protekt::app

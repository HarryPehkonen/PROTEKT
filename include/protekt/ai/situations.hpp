#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/sim/alphabet.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::ai {

/// G172: THE NUMBERS THAT TUNE THE SITUATIONS, for one side: `[thresholds.alien]` and
/// `[thresholds.human]` of a `mission.toml`. A mission changes a number; it cannot write a rule.
struct Thresholds {
    int scavengers{3};        ///< `economy_ready`: scavengers deployed on pools
    int army{6};              ///< `army_ready`: armed vehicles free to be sent
    int keep_scrap{40};       ///< `scrap_short`: the bank is under this
    int base_threatened{3};   ///< `base_threatened`: hostile armed units seen near the base ...
    int base_radius{30};      ///< ... within this many tiles of it, the rim included
    int harvester_sighted{1}; ///< `harvester_sighted`: hostile scavengers seen
    bool operator==(const Thresholds&) const = default;
};

/// One key of a `[thresholds.SIDE]` table: its name, its number, and what it may be. A count of
/// zero would be a situation that is always true, so only `keep_scrap` may be zero (never short).
struct ThresholdRow {
    std::string_view name;
    int Thresholds::* value;
    int low;
    int high;
};
inline constexpr std::array<ThresholdRow, 6> kThresholds{{
    {"scavengers", &Thresholds::scavengers, 1, sim::kMaxSideUnits},
    {"army", &Thresholds::army, 1, sim::kMaxSideUnits},
    {"keep_scrap", &Thresholds::keep_scrap, 0, std::numeric_limits<std::uint16_t>::max()},
    {"base_threatened", &Thresholds::base_threatened, 1, sim::kMaxSideUnits},
    {"base_radius", &Thresholds::base_radius, 1, sim::kMapTiles},
    {"harvester_sighted", &Thresholds::harvester_sighted, 1, sim::kMaxSideUnits},
}};

/// Which situations are true, one flag a row of `sim::kSituations`.
struct Situations {
    std::array<bool, sim::kSituations.size()> flags{};
    /// False for a fact that is no situation.
    [[nodiscard]] bool holds(sim::Fact fact) const noexcept;
    bool operator==(const Situations&) const = default;
};

/// The living enemy units this side has in sight now (`sim::Sight::Seen`), where they stand; every
/// one with the knowledge model off.
[[nodiscard]] std::vector<sim::UnitView> seen_enemies(const sim::Observation& observation);

/// G172: WHICH SITUATIONS ARE TRUE NOW for the side whose view and commander these are. A pure
/// function: it changes nothing. A doctrine's rules act on them (`ai::Manager`).
///   - `economy_ready`: a recycler is deployed and `scavengers` scavengers are deployed on pools;
///   - `army_ready`: `army` armed vehicles (a gun, and it drives: a turret that is up does not) are
///     the reserve's, or in a task group that is not out;
///   - `defences_ready`: the live plan has holds, and every slot of every one, a hold still waiting
///     for its `from` wave too, has a unit standing at its seat (`PlanHold::standing`);
///   - `scrap_short`: the bank is under `keep_scrap`;
///   - `base_threatened`: `base_threatened` hostile armed units are SEEN within `base_radius` tiles
///     of one deployed recycler of the side's, or of `base` while it has none;
///   - `harvester_sighted`: `harvester_sighted` hostile scavengers, either form, are SEEN.
/// SEEN is `sim::Sight::Seen`: a remembered unit is where something was. With the knowledge model
/// off every living enemy is seen. `base` is the side's base tile (`sim::base_tiles`); a side with
/// neither that nor a recycler has no base to threaten.
[[nodiscard]] Situations situations(const sim::Observation& observation,
                                    const ScriptedCommander& commander,
                                    const Thresholds& thresholds,
                                    std::optional<sim::BaseTile> base);

} // namespace protekt::ai

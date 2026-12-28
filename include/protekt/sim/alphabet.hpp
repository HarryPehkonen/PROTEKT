#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace protekt::sim {

/// G172: THE ALPHABET -- every thing that can be said to have happened, or to be so, in a plan or a
/// mission. It is CLOSED: a new one is a row here with a name, never a condition a file composes.
/// Two sorts. An EVENT happens at a moment; a SITUATION is true or false now, by a number a mission
/// may tune (`ai::situations`, `ai::Thresholds`).
///
/// A wave's `when` (`ScriptWave::when`, where `Tick` is "by the clock") takes the events below,
/// each sent once:
///
/// G95: THE FIRST CAUSE. A wave may say `when = "alien_seen"` instead of `at` / `after`: it is sent
/// on the first think at which this side's shared knowledge holds a SIGHTED human unit
/// (`Sight::Seen` -- reached by a radar now, or hurt by it this tick; a remembered `Stale` one is
/// NOT a sighting), once, and not before `kSeenCooldownTicks` after the last wave that fired on a
/// sighting. With the knowledge model off every living human unit is known, so it fires on the
/// first think.
///
/// G127: THE SECOND CAUSE. `when = "attacked"`: the wave is sent on the first think at which the
/// side has been HIT (`Sim::hits_taken`, `Observation::hits_taken`: one of its units damaged by the
/// other side -- the sim's own record of every hit, the one the `damaged` stance trigger reads)
/// since the wave was loaded, once. Which unit is not asked: a plan runs because a class of thing
/// dinged. There is no `ally_attacked`: for a side's plan every unit of the side is "us", so it
/// would be this word again. No cooldown: two `attacked` waves go on the same hit.
///
/// G162: FIVE MORE, each sent on the first think after the thing happened, once, no cooldown. Like
/// a hit, a thing that happened before the wave was loaded is not its cause.
///   - `UnitBuilt`: one of the side's PRODUCERS finished a unit (`SideTally::built`). A building a
///     Constructor put up, or a unit that turned into its other form, is not that;
///   - `UnitDestroyed`: one of the side's units, a building too, was shot dead by anyone
///     (`SideTally::destroyed`). A recycled unit or a cancelled site did not die;
///   - `BaseHit`: the other side damaged a BUILDING of this side (`SideTally::base_hits`);
///   - `WaveLost`: every unit the wave named in `after` sent is dead. The one cause that reads
///     another key: `after` says WHICH wave, so it must name an earlier one;
///   - `PlanDone`: every wave sent, every hold standing, nothing the plan sent still moving
///     (`ScriptedCommander::plan_lack`).
enum class Fact : std::uint8_t {
    Tick, ///< no fact: a clock. It has no name, and is said with `at`, `after` or `delay`
    AlienSeen,
    Attacked,
    UnitBuilt,
    UnitDestroyed,
    WaveLost,
    BaseHit,
    PlanDone,
    WaveSent, ///< G172: a wave went. For a doctrine: a wave that follows a wave says `after`
    // G172: the situations. What makes each true is said once, at `ai::situations`.
    EconomyReady,
    ArmyReady,
    DefencesReady,
    ScrapShort,
    BaseThreatened,
    HarvesterSighted
};
/// What a wave's `when` holds: `Tick`, or a fact of the sort `WaveCause`.
using WaveWhen = Fact;

inline constexpr std::string_view kWhenAlienSeen = "alien_seen"; ///< the file's word for it
inline constexpr std::string_view kWhenAttacked = "attacked";    ///< G127
inline constexpr std::string_view kWhenWaveLost = "wave_lost";   ///< G162

/// Who may ask for a fact.
enum class FactSort : std::uint8_t {
    WaveCause, ///< an event a wave's `when` takes too
    Event,     ///< an event for the doctrine alone
    Situation  ///< true or false now; for the doctrine alone
};

struct FactRow {
    std::string_view name;
    Fact when;
    std::string_view means; ///< for the refusals and the template
    FactSort sort{FactSort::WaveCause};
};

/// THE ONE NAME TABLE. The parser reads a name from it, refuses an unknown one with it, and the
/// template (`protekt-map scenario`) and the situation report print it.
inline constexpr std::array<FactRow, 14> kFacts{{
    {kWhenAlienSeen, Fact::AlienSeen, "the first time the alien side sees a human unit"},
    {kWhenAttacked, Fact::Attacked, "the first time one of this side's units is hit"},
    {"unit_built", Fact::UnitBuilt, "the first time one of this side's producers finishes a unit"},
    {"unit_destroyed", Fact::UnitDestroyed, "the first time one of this side's units is destroyed"},
    {kWhenWaveLost, Fact::WaveLost, "when every unit sent by the wave named in 'after' is dead"},
    {"base_hit", Fact::BaseHit, "the first time one of this side's buildings is hit"},
    {"plan_done", Fact::PlanDone,
     "when every wave is sent, every hold stands and nothing sent is still moving"},
    {"wave_sent", Fact::WaveSent, "a wave of the plan was sent", FactSort::Event},
    {"economy_ready", Fact::EconomyReady,
     "the recycler is deployed and enough scavengers are deployed on pools", FactSort::Situation},
    {"army_ready", Fact::ArmyReady,
     "enough armed vehicles are in the reserve or in a task group that is not out",
     FactSort::Situation},
    {"defences_ready", Fact::DefencesReady,
     "the plan has holds and every slot of them has a unit standing at its seat",
     FactSort::Situation},
    {"scrap_short", Fact::ScrapShort, "the bank is under what is to be kept", FactSort::Situation},
    {"base_threatened", Fact::BaseThreatened, "enough hostile armed units are seen near the base",
     FactSort::Situation},
    {"harvester_sighted", Fact::HarvesterSighted, "enough hostile scavengers are seen",
     FactSort::Situation},
}};

/// The rows of `kFacts` of one sort, in its order.
template <FactSort kSort> [[nodiscard]] constexpr auto facts_of() {
    constexpr auto kIs = [](const FactRow& row) { return row.sort == kSort; };
    std::array<FactRow, static_cast<std::size_t>(std::count_if(kFacts.begin(), kFacts.end(), kIs))>
        rows{};
    std::copy_if(kFacts.begin(), kFacts.end(), rows.begin(), kIs);
    return rows;
}

using WhenCause = FactRow;
inline constexpr auto kWhenCauses = facts_of<FactSort::WaveCause>(); ///< what `when` takes (G127)
inline constexpr auto kSituations = facts_of<FactSort::Situation>(); ///< G172

} // namespace protekt::sim

#pragma once

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>

#include "protekt/ai/scripted.hpp"
#include "protekt/ai/situations.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"

namespace protekt::app {

/// G172: what the `situation` rows are judged by: the mission's numbers for the side, and the
/// side's base tile (`ai::situations`).
struct SituationRules {
    ai::Thresholds thresholds{};
    std::optional<sim::BaseTile> base{};
};

/// G83: THE SITUATION REPORT -- what a side's commander knows and what it plans to do next, as a
/// FILE a strategist outside the simulation can read and a machine can parse.
///
/// Built from `sim::Observation` (the commander's own view) and the commander's plan -- nothing
/// else, so it can say no more than the commander could act on. Plain text, one fact per line, a
/// fixed order, integers only (no floating point).
///
/// G171: IT SAYS ONLY WHAT THE SIDE KNOWS. The other side's units are `contact` rows, from the
/// knowledge model (`Observation::sightings`, `remembered`): one a radar reaches now is `seen`; one
/// reached before is `stale`, at the place and with the hit points it was LAST SEEN with; one
/// never reached, or forgotten, has no row. The grammar, version 2:
///
///   protekt-situation 2
///   tick N
///   side enemy|player            player only in a watch's PATH.human
///   map W H                      tiles
///   units N / CAP                own units that count against the unit cap (no building)
///   scrap ORE capacity CAP       THIS side's bank and its store's size
///   phase unscripted|holding|attacking|spent
///   point NAME X Y               one per named point, in the script's order
///   pools infinite               a pool stores no amount: it is a place, and never runs dry
///   pool X Y                     one per pool, in the sim's order
///   litter N                     pieces of scrap on the ground
///   event hits_taken N           times the other side hit one of this side's units, so far
///   event built N                units its producers finished
///   event destroyed N            its units (buildings too) that died
///   event base_hits N            hits by the other side on its buildings
///   situation NAME 0|1           G172: one per situation of `sim::kSituations`, in its order
///   economy deploy NAME|none
///   economy mine 0|1
///   economy build KIND...|none
///   economy deploy_tries N gave_up 0|1
///   maintain KIND have N want M  one per minimum, in the script's order; `have` is what stands
///                                (G199: KIND is `turret:rocket` for one with another gun)
///   wave I due TICK|unknown sent 0|1 built 0|1 units N to DEST after NAME|- [who GROUP]
///        name NAME... [why "..."]                                      (one line)
///   hold at NAME slots N filled N active 0|1 from NAME|-
///   group slots N filled N state home|out units ID...|none name NAME...
///   reserve N                    own units nothing owns (no hold, group or wave), of `units`
///   own-count KIND N deployed M  one per kind the side has, both forms counted as one
///   own ID KIND X Y hp HP idle 0|1 queued Q
///   contact ID KIND X Y hp HP seen TICK stale TICK state seen|stale
///   end
///
/// A NAME that ends its line may have spaces. Lines starting `#` are commentary and say what is
/// deliberately left out; a parser skips them.
///
/// `contact`: `seen` is the tick it was last reached and `stale` the last tick it is still known
/// (`seen` + `sim::kSightMemoryTicks`) unless it is reached again. With the knowledge model off
/// (`Observation::fog`) every living enemy is `seen` at `tick`.
///
/// DELIBERATELY LEFT OUT -- because `Observation` does not give it to a commander, or because it
/// would not be a fact: the OTHER side's units it does not know of; the OTHER side's bank and
/// store, and its build queues; every unit's order, heading and speed (`stance`, velocity, Q16.16
/// positions: a tile is what a map reads); the terrain seed; the position of each piece of litter
/// (only the count); the player's script, if it had one. Nothing here is estimated: a unit is
/// listed where the observation puts it, or for a `stale` contact where it last did.
///
/// `situation`: `ai::situations` says what makes each true, by the numbers in `rules`.
///
/// COST: one pass over the units, pools and waves, appending integers to one string -- a few
/// microseconds for a hundred units -- and one small file write (see `write_situation_report`).
[[nodiscard]] std::string situation_report(const sim::Observation& observation,
                                           const ai::ScriptedCommander& commander, int width,
                                           int height, sim::Side side = sim::Side::Enemy,
                                           const SituationRules& rules = {});

/// Writes `text` to `path`, replacing what was there, by writing a sibling and renaming it over,
/// so a strategist reading the path never sees half a report. False when it cannot.
[[nodiscard]] bool write_situation_report(const std::filesystem::path& path,
                                          const std::string& text);

/// How often the game writes one: every this many ticks (ten seconds of play), and on the first.
inline constexpr unsigned kSituationPeriodTicks = 300;

/// G171: ONE SIDE'S REPORT, KEPT UP TO DATE IN ONE FILE as the battle runs: the game has one, a
/// watch one for each side.
class SituationWriter {
public:
    /// `err` outlives it.
    SituationWriter(std::filesystem::path path, sim::Side side, int width, int height,
                    const SituationRules& rules, std::ostream& err);

    /// Call it every tick, after the side's think and before anything is enqueued. Writes when a
    /// report is due. It only reads, so it cannot touch the battle. A file that cannot be written
    /// is said once, then tried again next time.
    void update(const sim::Observation& observation, const ai::ScriptedCommander& commander);

private:
    std::filesystem::path path_;
    sim::Side side_;
    int width_;
    int height_;
    SituationRules rules_;
    std::ostream* err_;
    sim::Tick next_{0};
    bool warned_{false};
};

} // namespace protekt::app

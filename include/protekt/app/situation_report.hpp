#pragma once

#include <filesystem>
#include <string>

#include "protekt/ai/scripted.hpp"
#include "protekt/sim/commander.hpp"

namespace protekt::app {

/// G83: THE SITUATION REPORT -- what the enemy commander knows and what it plans to do next, as a
/// FILE a strategist outside the simulation can read and a machine can parse.
///
/// Built from `sim::Observation` (the commander's own view) and the commander's plan -- nothing
/// else, so it can say no more than the commander could act on. Plain text, one fact per line, a
/// fixed order, integers only (no floating point). The grammar, version 1:
///
///   protekt-situation 1
///   tick N
///   side enemy
///   map W H                      tiles
///   scrap ORE capacity CAP       THIS side's bank and its store's size
///   phase unscripted|holding|attacking|spent
///   point NAME X Y               one per named point, in the script's order
///   pools infinite               a pool stores no amount: it is a place, and never runs dry
///   pool X Y                     one per pool, in the sim's order
///   litter N                     pieces of scrap on the ground
///   economy deploy NAME|none
///   economy mine 0|1
///   economy build KIND...|none
///   economy deploy_tries N gave_up 0|1
///   wave I due TICK|unknown sent 0|1 built 0|1 units N to DEST after NAME|- name NAME...
///   own ID KIND X Y hp HP idle 0|1 queued Q
///   enemy ID KIND X Y hp HP      (the OTHER side: the player's)
///   end
///
/// `wave`'s NAME runs to the end of the line (names have spaces). Lines starting `#` are
/// commentary and say what is deliberately left out; a parser skips them.
///
/// DELIBERATELY LEFT OUT -- because `Observation` does not give it to a commander, or because it
/// would not be a fact: the OTHER side's bank and store, and its build queues; every unit's
/// order, heading and speed (`stance`, velocity, Q16.16 positions: a tile is what a map reads);
/// the terrain seed; the position of each piece of litter (only the count); the player's script,
/// if it had one. Nothing here is estimated: a unit is listed where the observation puts it.
///
/// COST: one pass over the units, pools and waves, appending integers to one string -- a few
/// microseconds for a hundred units -- and one small file write (see `write_situation_report`).
[[nodiscard]] std::string situation_report(const sim::Observation& observation,
                                           const ai::ScriptedCommander& commander, int width,
                                           int height);

/// Writes `text` to `path`, replacing what was there, by writing a sibling and renaming it over,
/// so a strategist reading the path never sees half a report. False when it cannot.
[[nodiscard]] bool write_situation_report(const std::filesystem::path& path,
                                          const std::string& text);

/// How often the game writes one: every this many ticks (ten seconds of play), and on the first.
inline constexpr unsigned kSituationPeriodTicks = 300;

} // namespace protekt::app

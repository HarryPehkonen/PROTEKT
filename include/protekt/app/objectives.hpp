#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/mission.hpp"
#include "protekt/sim/objective.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// G189: A MISSION SAYS WHAT WINNING MEANS. What a `mission.toml` writes is read here, bound to the
/// battle's ground and chairs, and said back in every place it is said: the HUD, the trace, a dump
/// and `protekt-map check`. The JUDGING is the sim's (`sim::Objective`, `Sim::war_outcome`).

/// Reads one line of an `[objectives.SIDE]` table, `key = text`, into `objectives`. Empty when it
/// reads, else why not.
[[nodiscard]] std::string read_objective(std::size_t people, std::string_view key,
                                         std::string_view text, int line,
                                         std::vector<MissionObjective>& objectives);

/// What only the plan can say: "line N: ..." for an objective of a side the mission does not script
/// (its plan has no `[script.SIDE]` and `managed` no doctrine for it), or a hold at a point that
/// side's script has not got. Empty when all are good.
[[nodiscard]] std::string objectives_refusal(std::span<const MissionObjective> objectives,
                                             const sim::ScenarioData& plan,
                                             const ManagedMission& managed);

/// Puts `objectives` before `data`'s built-in pair, each hold's point resolved to its tile as a
/// script's are. The bases, the ground and the chairs are the battle's: call it with the ground
/// installed and the live script chosen. The refusal, "line N: ...", or empty. With no objectives
/// `data` is not touched.
[[nodiscard]] std::string bind_objectives(std::span<const MissionObjective> objectives,
                                          sim::ScenarioData& data, std::uint64_t seed,
                                          bool playing_alien, int width, int height);

/// What `protekt-map check` says: per side, in words, what winning means.
[[nodiscard]] std::string objectives_text(std::span<const MissionObjective> objectives);

/// The HUD's lines for `side`'s own objectives, a row each in the letters the HUD has: `HOLD THE
/// GAP 2:41 OF 3:00`, and why when the clock is stopped. Empty when a mission gives it none.
[[nodiscard]] std::vector<std::string> objective_hud(const sim::Sim& sim, sim::Side side);

/// `objectives().at(index)` as the trace has it: `objective: human holds the gap, 512 of 1800
/// ticks`. `playing_alien` says which side the humans are.
[[nodiscard]] std::string objective_line(const sim::Sim& sim, std::size_t index,
                                         bool playing_alien);

/// The dump's `objectives` block: the mission's own conditions as the sim has them, a line each;
/// and the block read back. Empty from a battle with none.
[[nodiscard]] std::string write_objectives(const sim::Sim& sim);
[[nodiscard]] std::string parse_objectives(std::string_view body,
                                           std::vector<sim::Objective>& objectives);

} // namespace protekt::app

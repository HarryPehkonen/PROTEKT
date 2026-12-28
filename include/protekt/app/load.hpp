#pragma once

#include <array>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/side_manager.hpp"
#include "protekt/game/stats.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::app {

/// G149: A DUMP LOADED TO BE PLAYED ON (`protekt-game --load FILE`).
///
/// The battle is `replay_dump`'s own -- the replay the simulator and the tests run, watched rather
/// than copied -- so a load needs nothing but the dump: its map, its composition, its seed. What
/// differs is what a DISAGREEMENT means. To the simulator and to a test a hash that does not match
/// is a failure; to somebody who wants to see what an old save does under a new build it is a
/// WARNING, and the battle starts anyway.
struct LoadedBattle {
    bool ok{false};
    /// Why nothing could be loaded: the dump's own text does not read in this build.
    std::string error{};
    /// The battle at the dump's tick, with the orders the dump held pending. The map's ground is
    /// NOT installed any more: install it again (`world::ScopedGround`) before stepping.
    std::optional<sim::Sim> sim{};
    /// The enemy commander, which THOUGHT ALONG with the replay, its orders thrown away (the log
    /// has the real ones): its waves, posts and build list stand where the battle left them.
    /// Nothing in a dump says them, and a commander bound afresh would start its script over.
    ai::ScriptedCommander enemy{};
    /// G176: the same of a watch's Player side, and of each people's manager, humans first: what it
    /// is in, since when, and what has happened there are nowhere else.
    ai::ScriptedCommander player{};
    std::array<std::optional<SideManager>, 2> managers{};
    sim::Bases bases{}; ///< G172: the bases it was built from, humans first
    /// The statistics screen's counts from tick zero.
    std::optional<game::BattleStats> stats{};
    /// Every way this is not the battle that was saved, one sentence each, in plain words. Empty
    /// when this build wrote the dump and the replay reached its hash.
    std::vector<std::string> warnings{};
    /// The same in a few words the HUD's font can draw; empty when there are no warnings.
    std::string notice{};
};

/// How often the replay says how far it has come: about every two seconds on the machine this was
/// measured on (45,000 ticks in 10 s).
inline constexpr sim::Tick kLoadProgressTicks = 9000;

/// Replays `dump` to its own tick, saying how far it has come on `progress`, one flushed line every
/// `kLoadProgressTicks` and one at the end.
[[nodiscard]] LoadedBattle load_battle(const Dump& dump, std::ostream& progress);

/// The seat a loaded battle is played from: the unit the dump was driving, when it is a living unit
/// of his that can be driven; else the scenario's own seat, when that lives; else his first living
/// vehicle; else the dump's, wreck and all.
[[nodiscard]] sim::UnitId load_seat(const sim::Sim& sim, sim::UnitId driven);

/// Where the driver was facing and looking when the dump was written, in radians: the last line of
/// its `input` block. The sim does not hold it (a hull's heading is the helm's). Nothing when the
/// block is empty, does not say, or is about another unit than `seat`.
struct LoadedLook {
    float heading{};
    float view_yaw{};
    float view_pitch{};
};
[[nodiscard]] std::optional<LoadedLook> load_look(const Dump& dump, sim::UnitId seat);

} // namespace protekt::app

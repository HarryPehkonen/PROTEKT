#pragma once

#include <cstdint>
#include <vector>

#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"

namespace protekt::ai {

/// The trivial opponent M2 ships with, and the baseline any cleverer commander must beat.
/// Frozen rules, so it is testable without asserting anything about the sim:
///   - it does nothing except on ticks where tick % period_ticks == 0;
///   - for each of its own living COMBATANTS (tank, hover tank, mortar
///     bike, rocket tank: `ai::is_combatant`) it orders an Attack on the nearest living enemy, ties
///     to the lowest id (its own position is the reference point);
///   - for each of its own TURRETS it orders GuardAt its current tile, so it holds the line;
///   - it never orders a factory, and never orders a unit it does not own.
///
/// G80, WITH A SCRIPT (`set_script`): the combatants are NOT all sent. A unit in a wave is left
/// alone until the wave's tick (the first think at or after it), then ordered once to the wave's
/// named point (GuardAt: go there, hold, engage what comes) -- or, for `to = "enemy"`, Attack on
/// the nearest enemy at every think, as above. A combatant in no wave is ordered ONCE to GuardAt
/// the tile it opened on, and defends its base. Turrets are as above. Without `set_script`, or with
/// an empty script, none of this applies and the commander is exactly what it was.
class ScriptedCommander final : public sim::ICommander {
public:
    explicit ScriptedCommander(std::uint32_t period_ticks = 30) noexcept;
    void think(const sim::Observation& observation, std::vector<sim::Order>& out) override;

    /// Binds a script to the units of the side, as the tick-0 observation shows them: the wave
    /// units are the LAST ones the side spawned (`skirmish` puts them after everything else), in
    /// the order the waves are written. An empty script leaves the commander unscripted.
    void set_script(const sim::Script& script, const sim::Observation& opening);

private:
    struct WaveState {
        std::vector<sim::UnitId> ids{};
        sim::Tick at{};
        int after{-1}; ///< index of the wave this one follows, -1 for an absolute `at`
        sim::Tick delay{};
        bool to_enemy{false};
        sim::Fixed x{};
        sim::Fixed y{};
        bool sent{false};
        sim::Tick sent_tick{};
    };
    struct Home {
        sim::UnitId unit{};
        std::int32_t x{};
        std::int32_t y{};
    };
    void think_scripted(const sim::Observation& observation, std::vector<sim::Order>& out);
    [[nodiscard]] bool already_ordered(sim::UnitId unit) const;

    std::uint32_t period_ticks_;
    bool scripted_{false};
    std::vector<WaveState> waves_{};
    std::vector<Home> homes_{};
    std::vector<std::uint32_t> ordered_{}; ///< ids given their one GuardAt
};

} // namespace protekt::ai

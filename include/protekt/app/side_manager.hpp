#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/manager.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"

namespace protekt::app {

/// What a plan is checked against when it is swapped in (`apply_script_version`).
struct BattleGround {
    std::uint64_t seed{};
    int width{sim::kMapTiles};
    int height{sim::kMapTiles};
    std::string layout{};
    sim::Bases bases{};
};

/// G176: ONE SIDE'S MANAGER, IN COMMAND: `ai::Manager` chooses, and this gives the state's plan to
/// the side's commander by the one reload path. The game, a watch, a load and `rederive_dump` all
/// have this one, so they cannot differ in when it is asked or in what a refusal leaves behind.
///
/// ASK IT ONCE A TICK, before the commander's think, with the view that think will read.
class SideManager {
public:
    /// The manager of `people` (0 human, 1 alien), whose doctrine `mission` must have.
    SideManager(const ManagedMission& mission, std::size_t people, BattleGround ground);

    /// What came of one asking.
    struct Turn {
        std::string said{};                     ///< a sentence about the side; empty: it stays
        std::optional<ScriptVersion> version{}; ///< the plan that went live; none: nothing did
    };
    /// Asks, and swaps in what it names. A state that cannot be applied leaves the plan live and
    /// the manager in the state it was in (`ai::Manager::refused`); that is said once, here.
    [[nodiscard]] Turn turn(const sim::Observation& now, ai::ScriptedCommander& commander);

    /// The same beside a RECORDED battle, which is what happened whatever is chosen now: `recorded`
    /// is this side's version of this tick, or null. Its text goes live and the manager is in its
    /// state. Returns how the manager would have it otherwise, or empty; a state chosen now, not in
    /// the record and refused by this commander is no difference: the battle refused it too.
    [[nodiscard]] std::string follow(const sim::Observation& now, ai::ScriptedCommander& commander,
                                     const ScriptVersion* recorded);

    /// Where it stands and why: "30_push (wave_sent)".
    [[nodiscard]] const std::string& standing() const noexcept { return standing_; }
    [[nodiscard]] std::size_t people() const noexcept { return people_; }

private:
    [[nodiscard]] ScriptApply apply(const std::string& text, const sim::Observation& now,
                                    ai::ScriptedCommander& commander) const;
    [[nodiscard]] const std::string& text_of(std::string_view state) const;

    std::vector<StatePlan> states_;
    std::size_t people_;
    BattleGround ground_;
    ai::Manager manager_;
    std::string standing_{"no state"};
};

} // namespace protekt::app

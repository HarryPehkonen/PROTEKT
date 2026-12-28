#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/ai/situations.hpp"
#include "protekt/sim/alphabet.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::ai {

/// G175: one line of a doctrine, `event -> state`. The event is any row of `sim::kFacts`.
struct DoctrineRule {
    sim::Fact event{};
    std::string state{};
    bool operator==(const DoctrineRule&) const = default;
};

/// G175: ONE SIDE'S DOCTRINE, `[doctrine.alien]` or `[doctrine.human]` of a `mission.toml`: which
/// plan it goes to when. A state is a plan file, `states/NAME.toml`. An event has one rule at most.
struct Doctrine {
    std::string start{};
    std::string fallback{};            ///< `default`: entering it re-arms the situations
    sim::Tick dwell{900};              ///< the least time in a state
    std::vector<DoctrineRule> rules{}; ///< in written order, which is their priority
    /// Whether it says `state` anywhere.
    [[nodiscard]] bool names(std::string_view state) const;
    bool operator==(const Doctrine&) const = default;
};

/// What the manager says: stay, or go to a state, and the rule that chose it.
struct Decision {
    std::string to{};                   ///< empty: stay
    std::optional<DoctrineRule> rule{}; ///< none for `start`, which no rule chooses
    [[nodiscard]] bool stay() const noexcept { return to.empty(); }
    bool operator==(const Decision&) const = default;
};

/// G175: THE MANAGER -- which state next, for one side. It reads no file, has no clock but the
/// observation's tick and draws nothing: the same inputs give the same changes. Nothing in the game
/// calls it yet. THE RULES, all of them:
///   - its first answer is `start`;
///   - for `dwell` ticks after a change it stays, and remembers what happens;
///   - then the FIRST rule in written order whose event has happened since the state was entered
///     wins. One that leads to the live state is passed over;
///   - an EVENT has happened if its count grew since the state was entered. `wave_sent`,
///     `wave_lost` and `plan_done` are the live plan's (`ScriptedCommander::plan_events`), and
///     `alien_seen` is a hostile unit that comes into sight: one in view all along does not;
///   - a SITUATION has happened if it BECAME true since the state was entered and still is;
///   - entering `default` counts every situation true at that moment as having just become true;
///   - a change forgets everything remembered.
///
/// THE CALLER asks it once at each think of `commander`, before that think, and when it names a
/// state has the commander `reload` that state's plan before the think: the wave events are read
/// off the live plan, so they are the state's only if the plan is.
class Manager {
public:
    /// `thresholds` and `base` are what `situations` takes.
    Manager(Doctrine doctrine, const Thresholds& thresholds, std::optional<sim::BaseTile> base);

    /// At a tick `commander` does not think at it stays and looks at nothing. A change is one line
    /// of the commander's script trace.
    [[nodiscard]] Decision decide(const sim::Observation& observation,
                                  const ScriptedCommander& commander);

    /// The live state; empty before the first answer.
    [[nodiscard]] const std::string& state() const noexcept { return state_; }

private:
    /// Notes what has happened since the last look.
    void look(const sim::Observation& observation, const ScriptedCommander& commander,
              const Situations& now);
    Decision enter(Decision decision, const sim::Observation& observation,
                   const ScriptedCommander& commander, const Situations& now);

    Doctrine doctrine_;
    Thresholds thresholds_;
    std::optional<sim::BaseTile> base_;
    std::string state_{};
    sim::Tick entered_{};
    // One entry a row of `sim::kFacts`:
    std::array<bool, sim::kFacts.size()> happened_{};       ///< since the state was entered
    std::array<std::uint32_t, sim::kFacts.size()> marks_{}; ///< the counts when it was
    // As of the last look:
    Situations was_{};
    std::vector<sim::UnitId> in_sight_{};
};

} // namespace protekt::ai

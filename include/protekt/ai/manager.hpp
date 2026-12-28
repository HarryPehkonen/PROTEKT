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
struct ManagerDecision {
    std::string to{};                   ///< empty: stay
    std::optional<DoctrineRule> rule{}; ///< none for `start`, which no rule chooses
    [[nodiscard]] bool stay() const noexcept { return to.empty(); }
    bool operator==(const ManagerDecision&) const = default;
};

/// G175: THE MANAGER -- which state next, for one side. It reads no file, has no clock but the
/// observation's tick and draws nothing: the same inputs give the same changes. The game's caller
/// is `app::SideManager`. THE RULES, all of them:
///   - its first answer is `start`;
///   - for `dwell` ticks after a change it stays, and remembers what happens;
///   - then the FIRST rule in written order whose event has happened since the state was entered
///     wins. One that leads to the live state is passed over;
///   - an EVENT has happened if its count grew since the state was entered. `wave_sent`,
///     `wave_lost` and `plan_done` are the live plan's (`ScriptedCommander::plan_events`), and
///     `alien_seen` is a hostile unit that comes into sight: one in view all along does not;
///   - a SITUATION has happened if it BECAME true since the state was entered and still is;
///   - entering `default` counts every situation true at that moment as having just become true;
///   - a change forgets everything remembered;
///   - G176: a state that could not be applied (`refused`) was never entered: it stays where it
///     was, remembering what it did, and passes that rule over until another one has won.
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
    [[nodiscard]] ManagerDecision decide(const sim::Observation& observation,
                                         const ScriptedCommander& commander);

    /// G176: the state the last `decide` named could not be applied. Not even `start`: then it is
    /// in no state, the rules are asked from that tick on, and the plan it opened with stays live.
    void refused();

    /// G176: it is in `state` from now on, whatever it would have chosen: a recorded battle says
    /// so.
    void put_in(const std::string& state, const sim::Observation& observation,
                const ScriptedCommander& commander);

    /// The live state; empty before the first answer, and while none could be applied.
    [[nodiscard]] const std::string& state() const noexcept { return now_.state; }

private:
    /// Notes what has happened since the last look.
    void look(const sim::Observation& observation, const ScriptedCommander& commander,
              const Situations& now);
    void enter(const std::string& state, const sim::Observation& observation,
               const Situations& now);

    Doctrine doctrine_;
    Thresholds thresholds_;
    std::optional<sim::BaseTile> base_;
    /// Everything it remembers, so that a change can be taken back.
    struct Memory {
        bool started{false};
        std::string state{};
        sim::Tick entered{};
        // One entry a row of `sim::kFacts`:
        std::array<bool, sim::kFacts.size()> happened{};       ///< since the state was entered
        std::array<std::uint32_t, sim::kFacts.size()> marks{}; ///< the counts when it was
        std::array<bool, sim::kFacts.size()> refused{}; ///< the rule of this event led nowhere
        // As of the last look:
        Situations was{};
        std::vector<sim::UnitId> in_sight{};
    };
    Memory now_{};
    Memory before_{};                         ///< as it was when it last named a state
    std::optional<DoctrineRule> last_rule_{}; ///< the one that named it
};

} // namespace protekt::ai

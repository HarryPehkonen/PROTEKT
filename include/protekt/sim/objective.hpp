#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "protekt/sim/outcome.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::sim {

/// What an `Objective` asks for (G189).
enum class ObjectiveRule : std::uint8_t {
    Destroy, ///< `side` has lost every unit of `kind` it had
    Hold,    ///< `side` has held a point for `ticks` ticks on end
    Survive  ///< `side`'s recycler is alive at tick `ticks`
};

/// G189: how near a held point counts, in tiles each way (Chebyshev, the tile a unit stands in):
/// the square a script's hold seats its units in (`kHoldSeatTiles`), so a unit a plan sends to hold
/// a point is always near enough to be holding it. A point has no radius of its own.
inline constexpr int kObjectiveHoldTiles = 8;

/// ONE WAY THE WAR ENDS, as data rather than as code (OBJ). The condition fires when every unit of
/// `kind` that `side` started with is gone; the verdict is what that means for the player. The list
/// is ordered and the order is the meaning: the first condition that fires hands down the verdict,
/// so a scenario can rule that losing your hauler loses the war before anything about recyclers is
/// asked.
///
/// It fires only for a side that HAD such a unit: a scenario that gives nobody a recycler asks
/// nothing of this condition, which is how a rig or a sandbox stays undecided for ever.
struct Objective {
    WarOutcome verdict{WarOutcome::Undecided};
    Side side{Side::Player};
    UnitKind kind{UnitKind::Recycler};
    ObjectiveRule rule{ObjectiveRule::Destroy};
    /// G189: a MISSION's own (`[objectives.SIDE]`), not the built-in rule. A battle that has one is
    /// decided ONCE: the first verdict stands, whatever happens after it.
    bool mission{false};
    std::string point{}; ///< `Hold`: the point's name, for whoever reads it
    int x{};             ///< `Hold`: its tile
    int y{};
    Tick ticks{}; ///< `Hold`: how long on end; `Survive`: until when

    /// Plain data, compared as plain data: a scenario's conditions can be held up against
    /// another's.
    friend bool operator==(const Objective&, const Objective&) = default;
};

/// The conditions the game plays unless its scenario says otherwise: your recycler lost is a loss,
/// theirs destroyed is a win, and the loss is checked first so a pair that dies together reads as a
/// loss. THIS IS THE ONE PLACE the built-in rule lives -- `ScenarioData`'s own default carries it,
/// so a game started from a scenario file that mentions no conditions still has a war to win.
[[nodiscard]] std::vector<Objective> built_in_objectives();

/// G189: a mission's own conditions, and AFTER them the built-in pair: his win outranks the
/// default, and a side whose recycler dies first has still lost.
[[nodiscard]] std::vector<Objective> with_built_in(std::vector<Objective> own);

/// G189: the side a condition is a win for.
[[nodiscard]] constexpr Side winner_of(const Objective& objective) noexcept {
    return objective.verdict == WarOutcome::PlayerWon ? Side::Player : Side::Enemy;
}

/// G189: who stands on a `Hold`'s ground. It is held when `own && !hostile`.
struct GroundHeld {
    bool own{false};     ///< a living, finished, armed unit of the objective's side
    bool hostile{false}; ///< ... of the other's
    [[nodiscard]] bool held() const noexcept { return own && !hostile; }
    friend bool operator==(const GroundHeld&, const GroundHeld&) = default;
};

/// G189: said to whoever listens (`Sim::objective_notes`) when a mission's condition is met, when a
/// hold's clock starts or stops, and once a second while a clock runs.
struct ObjectiveNote {
    Tick tick{};
    std::size_t index{}; ///< into `Sim::objectives()`
};
using ObjectiveSink = std::function<void(const ObjectiveNote&)>;

} // namespace protekt::sim

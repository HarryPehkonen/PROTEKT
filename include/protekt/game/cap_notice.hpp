#pragma once

#include <string>

#include "protekt/sim/sim.hpp"

namespace protekt::game {

/// G146: THE CAP SAYS SO IN PLAY. The one sentence for a build refused by the unit cap (G132,
/// `sim::at_unit_cap`), either side: it names the number and the way out. The player reads it on
/// his message line; for the enemy it goes to the situation report.
[[nodiscard]] std::string unit_cap_message();

/// Whether `side` is at the cap now, asked of the sim's own count and predicate.
[[nodiscard]] bool side_full(const sim::Sim& sim, sim::Side side) noexcept;

/// THE BUILD THAT WAS ACCEPTED AND THEN STOPPED: a batch ordered under the cap reaches it part-way,
/// and its producer idles with no press to answer. `update`, asked once a frame, is true ONCE per
/// crossing: when the player's side is full and one of his producers has an entry waiting on that.
/// It re-arms when the side is below the cap again. Reads the sim, writes nothing into it.
class UnitCapNotice {
public:
    [[nodiscard]] bool update(const sim::Sim& sim) noexcept;

private:
    bool told_{false};
};

} // namespace protekt::game

#include "protekt/game/cap_notice.hpp"

#include <algorithm>
#include <string>
#include <vector>

#include "protekt/sim/spec.hpp"

namespace protekt::game {

std::string unit_cap_message() {
    return "side at its unit cap (" + std::to_string(sim::kMaxSideUnits)
           + "): nothing more can be built until a unit is recycled or lost";
}

bool side_full(const sim::Sim& sim, sim::Side side) noexcept {
    return sim::at_unit_cap(sim::side_unit_count(sim.units(), side));
}

bool UnitCapNotice::update(const sim::Sim& sim) noexcept {
    if (!side_full(sim, sim::Side::Player)) {
        told_ = false; // below the cap: the next crossing is a new one
        return false;
    }
    if (told_) {
        return false;
    }
    // Waiting on the cap, as `production_step` waits: an entry not started (`left` 0), or one
    // finished with no place to arrive in (held at 1). One still counting down is not refused yet.
    const std::vector<sim::Unit>& units = sim.units();
    told_ = std::any_of(units.begin(), units.end(), [](const sim::Unit& unit) {
        return unit.alive && unit.side == sim::Side::Player && sim::is_producer(unit.kind)
               && unit.queue.count > 0 && unit.queue.left <= 1;
    });
    return told_;
}

} // namespace protekt::game

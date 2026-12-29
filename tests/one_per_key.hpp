#pragma once

#include <algorithm>
#include <cstddef>

#include "protekt/game/row.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::game {

/// A RIG'S LAYOUT: every vehicle of `side` under an F key of its own, in spawn order from F1, as he
/// could have laid them out with shift + F1..F10. The game itself puts units of one kind together
/// (G186), so a test whose subject is not the seating, and which wants "the tank on F1 and the
/// other tank on F2", says so with this. With more than ten vehicles the rest are seated as
/// `RowState::update` seats them.
inline void lay_out_one_per_key(RowState& row, const sim::Sim& sim, sim::Side side,
                                sim::UnitId driven = {}) {
    row = RowState{};
    RowState dealt; // who `update` seats at all: no building, no deployed scavenger, not the driven
    dealt.update(sim, side, 0, driven);
    std::size_t key = kRowFirstGroup;
    for (const sim::Unit& unit : sim.units()) {
        const bool seated = std::any_of(
            dealt.slots.begin() + kRowFirstGroup, dealt.slots.end(), [&unit](const RowSlot& slot) {
                return std::find(slot.units.begin(), slot.units.end(), unit.id) != slot.units.end();
            });
        if (seated && key < kRowSlots) {
            row.slots.at(key++).units.push_back(unit.id);
        }
    }
    row.update(sim, side, 0, driven);
}

} // namespace protekt::game

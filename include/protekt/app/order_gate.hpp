#pragma once

#include <cstddef>
#include <iosfwd>
#include <string_view>
#include <vector>

#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// A COMMANDER ORDERS ITS OWN SIDE'S UNITS, AND A REFUSAL IS SAID (G152). The sim takes an order
/// for any living unit and does not ask who gave it (`Sim::enqueue`: ownership is the commander's
/// business), so this is where a scripted commander's orders are asked whose unit they name: one
/// for the other side's unit is dropped, and said once a unit, by name, on the trace:
///
///   [30] order refused: the human commander named unit 5 (recycler), which is the alien side's
///
/// A pass over a side's own orders changes nothing, so a battle in which nobody oversteps is the
/// battle it always was. An unknown unit's order is left for the sim, which has always dropped it.
class OrderGate {
public:
    explicit OrderGate(sim::Side side) noexcept : side_(side) {}

    /// Who commands and who else there is, in a file's words (`human`, `alien`); `to` may be null.
    void say(std::ostream* to, std::string_view own, std::string_view other) noexcept {
        to_ = to;
        own_ = own;
        other_ = other;
    }

    /// Drops from `orders`, from index `from` on (what this commander has just added), every order
    /// for a unit of the other side.
    void check(const sim::Sim& sim, std::vector<sim::Order>& orders, std::size_t from);

private:
    sim::Side side_;
    std::ostream* to_{nullptr};
    std::string_view own_{"scripted"};
    std::string_view other_{"other"};
    std::vector<sim::UnitId> said_{};
};

} // namespace protekt::app

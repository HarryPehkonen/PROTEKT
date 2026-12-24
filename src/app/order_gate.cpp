#include "protekt/app/order_gate.hpp"

#include <algorithm>
#include <ostream>

#include "protekt/sim/observer.hpp"

namespace protekt::app {

void OrderGate::check(const sim::Sim& sim, std::vector<sim::Order>& orders, std::size_t from) {
    const auto foreign = [&](const sim::Order& order) {
        const sim::Unit* unit = sim.find(order.unit);
        if (unit == nullptr || unit->side == side_) {
            return false;
        }
        if (to_ != nullptr && std::find(said_.begin(), said_.end(), unit->id) == said_.end()) {
            said_.push_back(unit->id);
            *to_ << '[' << sim.tick() << "] order refused: the " << own_ << " commander named unit "
                 << unit->id.value << " (" << sim::to_string(unit->kind) << "), which is the "
                 << other_ << " side's\n";
        }
        return true;
    };
    const auto first = orders.begin() + static_cast<std::ptrdiff_t>(std::min(from, orders.size()));
    orders.erase(std::remove_if(first, orders.end(), foreign), orders.end());
}

} // namespace protekt::app

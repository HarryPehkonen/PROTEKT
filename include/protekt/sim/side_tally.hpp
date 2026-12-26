#pragma once

#include <cstdint>

namespace protekt::sim {

/// G162: WHAT HAPPENED TO ONE SIDE so far in the battle, counted -- what a plan's `when` causes
/// read (`WaveWhen`), beside `Sim::hits_taken`. A wave remembers the count it was loaded at and
/// goes once the count has grown past it. DERIVED every step from what the step did, so a replay
/// rebuilds it; NOT in the state hash. Each count saturates.
struct SideTally {
    std::uint32_t built{};     ///< units one of its producers finished
    std::uint32_t destroyed{}; ///< its units shot dead, by whomever; a building is one, a Lung not
    std::uint32_t base_hits{}; ///< hits by the other side on one of its buildings
};

} // namespace protekt::sim

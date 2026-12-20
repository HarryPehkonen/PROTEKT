// G116: FOG IS ON BY DEFAULT, so `skirmish(seed)` plays under the knowledge model. A test whose
// subject is not fog -- one that wants a commander or a picker that can see every enemy from the
// first tick, or a hash recorded before the default flipped -- asks for the battle the old way.
#pragma once

#include <cstdint>

#include "protekt/sim/scenario.hpp"

namespace protekt::testing {

[[nodiscard]] inline sim::Scenario fogless_skirmish(std::uint64_t seed) {
    sim::Scenario scenario = sim::skirmish(seed);
    scenario.sight = false;
    return scenario;
}

} // namespace protekt::testing

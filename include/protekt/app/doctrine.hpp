#pragma once

#include <string>

#include "protekt/app/mission.hpp"

namespace protekt::app {

/// G175: WHAT A MISSION'S DOCTRINES ARE, for a person: `protekt-map check DIR`. For each side that
/// has one: its rules in the order they are tried, each state with the rules that lead to it, the
/// states no rule leads to or out of, and a warning when `attacked` is written above `base_hit`.
[[nodiscard]] std::string doctrine_text(const Mission& mission);

} // namespace protekt::app

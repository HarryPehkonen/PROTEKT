#include "protekt/ai/scripted.hpp"
#include "protekt/ai/utility.hpp"
#include "protekt/sim/commander.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace protekt::ai {

ScriptedCommander::ScriptedCommander(std::uint32_t period_ticks) noexcept
    : period_ticks_(period_ticks) {}

namespace {

/// The nearest enemy to `unit`, ties to the lowest id (the observation is in id order).
const sim::UnitView* nearest_enemy(const sim::Observation& observation, const sim::UnitView& unit) {
    const sim::UnitView* nearest = nullptr;
    std::int64_t nearest_d2 = 0;
    for (const sim::UnitView& enemy : observation.enemy) {
        const std::int64_t dx = static_cast<std::int64_t>(enemy.x) - unit.x;
        const std::int64_t dy = static_cast<std::int64_t>(enemy.y) - unit.y;
        const std::int64_t d2 = dx * dx + dy * dy;
        if (nearest == nullptr || d2 < nearest_d2) { // strict: ties keep the lowest id
            nearest = &enemy;
            nearest_d2 = d2;
        }
    }
    return nearest;
}

} // namespace

void ScriptedCommander::set_script(const sim::Script& script, const sim::Observation& opening) {
    scripted_ = false;
    waves_.clear();
    homes_.clear();
    ordered_.clear();
    if (script.waves.empty()) {
        return;
    }
    std::size_t total = 0;
    for (const sim::ScriptWave& wave : script.waves) {
        total += wave.units.size();
    }
    const std::size_t first_wave_unit = opening.own.size() > total ? opening.own.size() - total : 0;
    std::size_t next = first_wave_unit;
    for (std::size_t w = 0; w < script.waves.size(); ++w) {
        const sim::ScriptWave& wave = script.waves.at(w);
        WaveState state;
        state.name = wave.name;
        state.at = wave.at.value_or(0);
        state.delay = wave.delay;
        for (std::size_t i = 0; i < w && !wave.at.has_value(); ++i) {
            if (script.waves.at(i).name == wave.after) {
                state.after = static_cast<int>(i);
            }
        }
        state.to_enemy = wave.to == sim::kScriptEnemy;
        for (const sim::ScriptPoint& point : script.points) {
            if (point.name == wave.to) {
                state.x = sim::Fixed::from_int(point.x);
                state.y = sim::Fixed::from_int(point.y);
            }
        }
        for (std::size_t i = 0; i < wave.units.size() && next < opening.own.size(); ++i, ++next) {
            state.ids.push_back(opening.own.at(next).id);
        }
        waves_.push_back(std::move(state));
    }
    for (std::size_t i = 0; i < first_wave_unit; ++i) {
        const sim::UnitView& unit = opening.own.at(i);
        homes_.push_back(Home{unit.id, unit.x, unit.y});
    }
    scripted_ = true;
}

std::vector<std::string> ScriptedCommander::sent_wave_names() const {
    std::vector<std::string> names;
    for (const WaveState& wave : waves_) {
        if (wave.sent) {
            names.push_back(wave.name);
        }
    }
    return names;
}

std::string ScriptedCommander::reload(const sim::Script& script, const sim::Observation& now,
                                      int* unfilled) {
    // Everything is decided on local copies, so a refusal leaves the commander as it was.
    std::vector<WaveState> next;
    std::vector<sim::UnitId> held;
    for (const WaveState& wave : waves_) {
        if (wave.sent) {
            next.push_back(wave); // as it was: units, orders and tick
            continue;
        }
        for (const sim::UnitId id : wave.ids) {
            const bool alive = std::any_of(now.own.begin(), now.own.end(),
                                           [&](const sim::UnitView& u) { return u.id == id; });
            if (alive) {
                held.push_back(id);
            }
        }
    }
    const std::size_t retired = next.size();
    int missing = 0;
    for (std::size_t w = 0; w < script.waves.size(); ++w) {
        const sim::ScriptWave& wave = script.waves.at(w);
        WaveState state;
        state.name = wave.name;
        state.at = wave.at.value_or(0);
        state.delay = wave.delay;
        if (!wave.at.has_value()) {
            // The new script's own earlier waves first, then a wave already sent.
            for (std::size_t i = 0; i < next.size() && state.after < 0; ++i) {
                const std::size_t j = next.size() - 1 - i; // latest first
                const bool in_new = j >= retired;
                if (next.at(j).name == wave.after && (in_new ? true : next.at(j).sent)) {
                    state.after = static_cast<int>(j);
                }
            }
            if (state.after < 0) {
                return "wave \"" + wave.name + "\" comes after \"" + wave.after
                       + "\", which is no earlier wave of this script and has not been sent";
            }
        }
        state.to_enemy = wave.to == sim::kScriptEnemy;
        for (const sim::ScriptPoint& point : script.points) {
            if (point.name == wave.to) {
                state.x = sim::Fixed::from_int(point.x);
                state.y = sim::Fixed::from_int(point.y);
            }
        }
        for (const sim::UnitKind kind : wave.units) {
            const auto found = std::find_if(held.begin(), held.end(), [&](sim::UnitId id) {
                const auto it = std::find_if(now.own.begin(), now.own.end(),
                                             [&](const sim::UnitView& u) { return u.id == id; });
                return it != now.own.end() && it->kind == kind;
            });
            if (found == held.end()) {
                ++missing;
            } else {
                state.ids.push_back(*found);
                held.erase(found);
            }
        }
        next.push_back(std::move(state));
    }
    waves_ = std::move(next);
    scripted_ = true;
    if (unfilled != nullptr) {
        *unfilled = missing;
    }
    return {};
}

bool ScriptedCommander::already_ordered(sim::UnitId unit) const {
    return std::find(ordered_.begin(), ordered_.end(), unit.value) != ordered_.end();
}

void ScriptedCommander::think_scripted(const sim::Observation& observation,
                                       std::vector<sim::Order>& out) {
    // Which waves are due: in written order, so an `after` wave sees its predecessor's real tick.
    for (WaveState& wave : waves_) {
        if (wave.sent) {
            continue;
        }
        if (wave.after < 0) {
            wave.sent = observation.tick >= wave.at;
        } else {
            const WaveState& before = waves_.at(static_cast<std::size_t>(wave.after));
            wave.sent = before.sent && observation.tick >= before.sent_tick + wave.delay;
        }
        wave.sent_tick = wave.sent ? observation.tick : 0;
    }
    for (const sim::UnitView& unit : observation.own) {
        const WaveState* mine = nullptr;
        for (const WaveState& wave : waves_) {
            if (std::find(wave.ids.begin(), wave.ids.end(), unit.id) != wave.ids.end()) {
                mine = &wave;
            }
        }
        if (mine != nullptr) {
            if (!mine->sent) {
                continue; // held until its moment
            }
            if (mine->to_enemy) {
                if (const sim::UnitView* target = nearest_enemy(observation, unit)) {
                    out.push_back(sim::Order{unit.id, sim::orders::Attack{target->id}});
                }
            } else if (!already_ordered(unit.id)) {
                ordered_.push_back(unit.id.value);
                out.push_back(sim::Order{unit.id, sim::orders::GuardAt{mine->x, mine->y}});
            }
        } else if (unit.kind == sim::UnitKind::Turret) {
            out.push_back(sim::Order{unit.id, sim::orders::GuardAt{sim::Fixed::from_int(unit.x),
                                                                   sim::Fixed::from_int(unit.y)}});
        } else if (is_combatant(unit.kind) && !already_ordered(unit.id)) {
            // Not in any wave: it defends the tile it opened on.
            std::int32_t hx = unit.x;
            std::int32_t hy = unit.y;
            for (const Home& home : homes_) {
                if (home.unit == unit.id) {
                    hx = home.x;
                    hy = home.y;
                }
            }
            ordered_.push_back(unit.id.value);
            out.push_back(sim::Order{
                unit.id, sim::orders::GuardAt{sim::Fixed::from_int(hx), sim::Fixed::from_int(hy)}});
        }
    }
}

void ScriptedCommander::think(const sim::Observation& observation, std::vector<sim::Order>& out) {
    // A period of zero means "never": there is no tick it is a multiple of.
    if (period_ticks_ == 0 || observation.tick % period_ticks_ != 0) {
        return;
    }
    if (scripted_) {
        think_scripted(observation, out);
        return;
    }
    for (const sim::UnitView& unit : observation.own) {
        if (unit.kind == sim::UnitKind::Turret) {
            out.push_back(sim::Order{unit.id, sim::orders::GuardAt{sim::Fixed::from_int(unit.x),
                                                                   sim::Fixed::from_int(unit.y)}});
        } else if (is_combatant(unit.kind)) {
            // Every combatant is ordered to attack the nearest enemy. The sim's attack stance is
            // what makes the roles differ: a unit closes only until its OWN weapon range reaches
            // the target and then holds, so the mortar bike (range 14) stands off where a tank (12)
            // would still be walking, and the rocket tank closes with the tanks. The bike then
            // moves between its shots (the sim's doing, not this order's). No state needed.
            const sim::UnitView* nearest = nearest_enemy(observation, unit);
            if (nearest != nullptr) {
                out.push_back(sim::Order{unit.id, sim::orders::Attack{nearest->id}});
            }
        }
    }
}

} // namespace protekt::ai

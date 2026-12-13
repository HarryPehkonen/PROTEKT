#include "protekt/ai/scripted.hpp"
#include "protekt/ai/utility.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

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

ScriptedCommander::WaveState ScriptedCommander::make_wave(const sim::Script& script,
                                                          const sim::ScriptWave& wave) const {
    WaveState state;
    state.name = wave.name;
    state.at = wave.at.value_or(0);
    state.delay = wave.delay;
    state.to_enemy = wave.to == sim::kScriptEnemy;
    state.to = wave.to;
    state.after_name = wave.after;
    for (const sim::ScriptPoint& point : script.points) {
        if (point.name == wave.to) {
            state.x = sim::Fixed::from_int(point.x);
            state.y = sim::Fixed::from_int(point.y);
        }
    }
    state.built = wave.built;
    state.every = wave.every;
    if (wave.built) {
        state.kinds = wave.units;
    }
    return state;
}

void ScriptedCommander::bind_economy(const sim::Script& script) {
    economy_ = script.economy;
    points_ = script.points;
    has_site_ = false;
    for (const sim::ScriptPoint& point : script.points) {
        if (!economy_.deploy.empty() && point.name == economy_.deploy) {
            has_site_ = true;
            site_x_ = point.x;
            site_y_ = point.y;
        }
    }
    next_build_ = 0;
    deploy_tries_ = 0; // a new script's site is asked afresh
    deploy_gave_up_ = false;
}

void ScriptedCommander::bind_holds(const sim::Script& script) {
    holds_.clear();
    for (const sim::ScriptHold& hold : script.holds) {
        HoldState state;
        state.at = hold.at;
        state.from = hold.from;
        state.kinds = hold.units;
        state.ids.assign(hold.units.size(), sim::UnitId{});
        for (const sim::ScriptPoint& point : script.points) {
            if (point.name == hold.at) {
                state.x = point.x;
                state.y = point.y;
            }
        }
        holds_.push_back(std::move(state));
    }
}

void ScriptedCommander::set_script(const sim::Script& script, const sim::Observation& opening) {
    scripted_ = false;
    waves_.clear();
    homes_.clear();
    ordered_.clear();
    claims_.clear();
    seen_.clear();
    opening_.clear();
    deploy_done_ = false;
    bind_economy(script);
    bind_holds(script);
    if (script.waves.empty() && script.economy.empty() && script.holds.empty()) {
        return;
    }
    for (const sim::UnitView& unit : opening.own) {
        opening_.push_back(unit.id.value);
    }
    std::size_t total = 0;
    for (const sim::ScriptWave& wave : script.waves) {
        total += wave.built ? 0 : wave.units.size();
    }
    const std::size_t first_wave_unit = opening.own.size() > total ? opening.own.size() - total : 0;
    std::size_t next = first_wave_unit;
    for (std::size_t w = 0; w < script.waves.size(); ++w) {
        const sim::ScriptWave& wave = script.waves.at(w);
        WaveState state = make_wave(script, wave);
        for (std::size_t i = 0; i < w && !wave.at.has_value(); ++i) {
            if (script.waves.at(i).name == wave.after) {
                state.after = static_cast<int>(i);
            }
        }
        for (std::size_t i = 0; !wave.built && i < wave.units.size() && next < opening.own.size();
             ++i, ++next) {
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
    const auto is_built_unit = [&](sim::UnitId id) {
        return std::find(opening_.begin(), opening_.end(), id.value) == opening_.end();
    };
    const auto kind_of_held = [&](sim::UnitId id) {
        const auto it = std::find_if(now.own.begin(), now.own.end(),
                                     [&](const sim::UnitView& u) { return u.id == id; });
        return it->kind; // held units are alive in `now.own`, checked above
    };
    int missing = 0;
    for (std::size_t w = 0; w < script.waves.size(); ++w) {
        const sim::ScriptWave& wave = script.waves.at(w);
        WaveState state = make_wave(script, wave);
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
        for (const sim::UnitKind kind : wave.units) {
            const auto found = std::find_if(held.begin(), held.end(), [&](sim::UnitId id) {
                return kind_of_held(id) == kind && is_built_unit(id) == wave.built;
            });
            if (found == held.end()) {
                // A built wave is filled as the producers make units: nothing is short.
                missing += wave.built ? 0 : 1;
            } else {
                state.ids.push_back(*found);
                held.erase(found);
            }
        }
        next.push_back(std::move(state));
    }
    waves_ = std::move(next);
    bind_economy(script);
    bind_holds(script);
    scripted_ = true;
    if (unfilled != nullptr) {
        *unfilled = missing;
    }
    return {};
}

bool ScriptedCommander::already_ordered(sim::UnitId unit) const {
    return std::find(ordered_.begin(), ordered_.end(), unit.value) != ordered_.end();
}

namespace {

bool is_alive_own(const sim::Observation& observation, sim::UnitId id) {
    return std::any_of(observation.own.begin(), observation.own.end(),
                       [&](const sim::UnitView& u) { return u.id == id; });
}

bool contains(const std::vector<sim::UnitId>& ids, sim::UnitId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

bool contains_raw(const std::vector<std::uint32_t>& ids, std::uint32_t id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

std::int64_t distance2(std::int32_t ax, std::int32_t ay, std::int32_t bx, std::int32_t by) {
    const std::int64_t dx = static_cast<std::int64_t>(ax) - bx;
    const std::int64_t dy = static_cast<std::int64_t>(ay) - by;
    return dx * dx + dy * dy;
}

} // namespace

void ScriptedCommander::think_economy(const sim::Observation& observation,
                                      std::vector<sim::Order>& out) {
    // DEPLOY: the first recycler on wheels that holds no order goes to the site.
    if (has_site_ && !deploy_done_ && !deploy_gave_up_) {
        deploy_done_ = std::any_of(
            observation.own.begin(), observation.own.end(),
            [](const sim::UnitView& u) { return u.kind == sim::UnitKind::DeployedRecycler; });
        if (!deploy_done_) {
            for (const sim::UnitView& unit : observation.own) {
                if (unit.kind != sim::UnitKind::Recycler || !unit.idle) {
                    continue;
                }
                if (deploy_tries_ >= kDeployTries) {
                    deploy_gave_up_ = true; // asked and refused each time: the site is bad
                } else {
                    ++deploy_tries_;
                    out.push_back(sim::Order{unit.id, sim::orders::Deploy{site_x_, site_y_}});
                }
                break;
            }
        }
    }
    // MINE: each idle scavenger takes the nearest free pool, in unit-id order, so two scavengers
    // never choose the same one in a think.
    if (economy_.mine) {
        std::erase_if(claims_, [&](const Claim& claim) {
            return !std::any_of(
                observation.own.begin(), observation.own.end(), [&](const sim::UnitView& u) {
                    return u.id == claim.scavenger && u.kind == sim::UnitKind::Scavenger && !u.idle;
                });
        });
        const auto held = [&](std::size_t pool_index) {
            const sim::Pool& pool = observation.pools.at(pool_index);
            const auto on_pool = [&](const sim::UnitView& u) {
                return u.kind == sim::UnitKind::DeployedScavenger && u.x == pool.tile_x
                       && u.y == pool.tile_y;
            };
            return std::any_of(observation.own.begin(), observation.own.end(), on_pool)
                   || std::any_of(observation.enemy.begin(), observation.enemy.end(), on_pool)
                   || std::any_of(claims_.begin(), claims_.end(),
                                  [&](const Claim& c) { return c.pool == pool_index; });
        };
        for (const sim::UnitView& unit : observation.own) {
            if (unit.kind != sim::UnitKind::Scavenger || !unit.idle) {
                continue;
            }
            bool found = false;
            std::size_t best = 0;
            std::int64_t best_d2 = 0;
            for (std::size_t i = 0; i < observation.pools.size(); ++i) {
                if (held(i)) {
                    continue;
                }
                const sim::Pool& pool = observation.pools.at(i);
                const std::int64_t d2 = distance2(unit.x, unit.y, pool.tile_x, pool.tile_y);
                if (!found || d2 < best_d2) { // strict: ties keep the lowest pool
                    found = true;
                    best = i;
                    best_d2 = d2;
                }
            }
            if (found) {
                const sim::Pool& pool = observation.pools.at(best);
                claims_.push_back(Claim{unit.id, best});
                out.push_back(sim::Order{unit.id, sim::orders::Deploy{pool.tile_x, pool.tile_y}});
            }
        }
    }
    // BUILD: an empty queue is given the next kind that fits the store; a queue that holds an
    // entry is left to the sim, which waits for the scrap and never cancels.
    if (!economy_.build.empty()) {
        // One bank pays every queue, lowest id first (the sim's rule), so a second producer only
        // starves behind the first -- measured: a deployed recycler's tank waited 13000 ticks
        // behind a factory's. The factory builds; the recycler does only when no factory stands.
        const bool factory_stands = std::any_of(
            observation.own.begin(), observation.own.end(),
            [](const sim::UnitView& u) { return u.kind == sim::UnitKind::Factory && u.hp != 0; });
        for (const sim::UnitView& unit : observation.own) {
            if (!sim::is_producer(unit.kind) || unit.queued != 0 || unit.hp == 0
                || (factory_stands && unit.kind != sim::UnitKind::Factory)) {
                continue;
            }
            for (std::size_t tried = 0; tried < economy_.build.size(); ++tried) {
                const std::size_t at = (next_build_ + tried) % economy_.build.size();
                const sim::UnitKind kind = economy_.build.at(at);
                if (sim::spec_of(kind).cost > observation.capacity) {
                    continue; // the store could not hold its price: waiting would be for ever
                }
                next_build_ = (at + 1) % economy_.build.size();
                out.push_back(sim::Order{unit.id, sim::orders::Build{kind, 0}});
                break;
            }
        }
    }
}

void ScriptedCommander::claim_built(const sim::Observation& observation) {
    for (const sim::UnitView& unit : observation.own) {
        const std::uint32_t id = unit.id.value;
        if (std::find(opening_.begin(), opening_.end(), id) != opening_.end()
            || std::find(seen_.begin(), seen_.end(), id) != seen_.end()) {
            continue;
        }
        seen_.push_back(id);
        if (std::any_of(holds_.begin(), holds_.end(),
                        [&](const HoldState& h) { return contains(h.ids, unit.id); })) {
            continue; // a hold has it
        }
        for (WaveState& wave : waves_) {
            if (!wave.built || (wave.sent && wave.every == 0)) {
                continue;
            }
            const auto wanted = std::count(wave.kinds.begin(), wave.kinds.end(), unit.kind);
            if (wanted == 0) {
                continue;
            }
            long held = 0;
            for (const sim::UnitId other : wave.ids) {
                const auto it = std::find_if(observation.own.begin(), observation.own.end(),
                                             [&](const sim::UnitView& u) { return u.id == other; });
                held += it != observation.own.end() && it->kind == unit.kind ? 1 : 0;
            }
            if (wave.every != 0 || held < wanted) {
                wave.ids.push_back(unit.id);
                break;
            }
        }
    }
}

bool ScriptedCommander::hold_active(const HoldState& hold) const {
    if (hold.from.empty()) {
        return true;
    }
    return std::any_of(waves_.begin(), waves_.end(),
                       [&](const WaveState& w) { return w.sent && w.name == hold.from; });
}

void ScriptedCommander::fill_holds(const sim::Observation& observation) {
    const auto taken = [&](sim::UnitId id) {
        return std::any_of(holds_.begin(), holds_.end(),
                           [&](const HoldState& h) { return contains(h.ids, id); })
               || std::any_of(waves_.begin(), waves_.end(),
                              [&](const WaveState& w) { return contains(w.ids, id); });
    };
    for (HoldState& hold : holds_) {
        for (std::size_t slot = 0; slot < hold.ids.size(); ++slot) {
            if (hold.ids.at(slot).value != 0 && !is_alive_own(observation, hold.ids.at(slot))) {
                hold.ids.at(slot)
                    = sim::UnitId{}; // it fell: the next one of its kind takes its place
            }
            if (hold.ids.at(slot).value != 0) {
                continue;
            }
            for (const sim::UnitView& unit : observation.own) { // id order: the lowest id first
                if (unit.kind == hold.kinds.at(slot) && unit.hp != 0 && !taken(unit.id)) {
                    hold.ids.at(slot) = unit.id;
                    break;
                }
            }
        }
    }
}

ScriptedCommander::HoldState* ScriptedCommander::hold_of(sim::UnitId unit) {
    for (HoldState& hold : holds_) {
        if (contains(hold.ids, unit)) {
            return &hold;
        }
    }
    return nullptr;
}

void ScriptedCommander::think_scripted(const sim::Observation& observation,
                                       std::vector<sim::Order>& out) {
    think_economy(observation, out);
    fill_holds(observation); // before the waves: a repeating wave would take every unit of its kind
    claim_built(observation);
    // Which waves are due: in written order, so an `after` wave sees its predecessor's real tick.
    for (WaveState& wave : waves_) {
        std::vector<sim::UnitId> ready;
        if (wave.built) {
            for (const sim::UnitId id : wave.ids) {
                if (is_alive_own(observation, id) && !contains(wave.released, id)) {
                    ready.push_back(id);
                }
            }
        }
        if (!wave.sent) {
            bool due = false;
            if (wave.after < 0) {
                due = observation.tick >= wave.at;
            } else {
                const WaveState& before = waves_.at(static_cast<std::size_t>(wave.after));
                due = before.sent && observation.tick >= before.sent_tick + wave.delay;
            }
            // A built wave goes out when there is something of it to send.
            wave.sent = due && (!wave.built || !ready.empty());
            wave.sent_tick = wave.sent ? observation.tick : 0;
            if (wave.sent && wave.every != 0) {
                wave.next_send = observation.tick + wave.every;
            }
        } else if (wave.built && wave.every != 0 && observation.tick >= wave.next_send
                   && !ready.empty()) {
            wave.next_send = observation.tick + wave.every;
        } else {
            ready.clear(); // nothing is released this think
        }
        // What the sending lets go: a one-shot built wave all it holds; a repeating one what is
        // held when the beat comes.
        for (const sim::UnitId id : ready) {
            if (wave.sent) {
                wave.released.push_back(id);
            }
        }
    }
    for (const sim::UnitView& unit : observation.own) {
        if (HoldState* hold = hold_of(unit.id); hold != nullptr && hold_active(*hold)) {
            if (!contains_raw(hold->ordered, unit.id.value)) {
                hold->ordered.push_back(unit.id.value);
                const bool turret = sim::is_turret(unit.kind);
                // Already up on the point (a reload kept the same hold): nothing to take down.
                const bool up_there = unit.kind == sim::UnitKind::DeployedTurret
                                      && unit.x == hold->x && unit.y == hold->y;
                if (turret && !up_there) {
                    out.push_back(sim::Order{unit.id, sim::orders::Deploy{hold->x, hold->y}});
                } else if (!turret) {
                    out.push_back(
                        sim::Order{unit.id, sim::orders::GuardAt{sim::Fixed::from_int(hold->x),
                                                                 sim::Fixed::from_int(hold->y)}});
                }
            }
            continue; // ordered, once; the default posts below never override a hold
        }
        const WaveState* mine = nullptr;
        for (const WaveState& wave : waves_) {
            if (std::find(wave.ids.begin(), wave.ids.end(), unit.id) != wave.ids.end()) {
                mine = &wave;
            }
        }
        if (mine != nullptr) {
            if (!mine->sent || (mine->built && !contains(mine->released, unit.id))) {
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

ScriptedCommander::Plan ScriptedCommander::plan(const sim::Observation& observation) const {
    Plan result;
    result.scripted = scripted_;
    result.points = points_;
    result.economy = economy_;
    result.deploy_tries = deploy_tries_;
    result.deploy_gave_up = deploy_gave_up_;
    for (const HoldState& hold : holds_) {
        PlanHold out;
        out.at = hold.at;
        out.from = hold.from;
        out.slots = hold.ids.size();
        out.filled = static_cast<std::size_t>(
            std::count_if(hold.ids.begin(), hold.ids.end(), [&](sim::UnitId id) {
                return id.value != 0 && is_alive_own(observation, id);
            }));
        out.active = hold_active(hold);
        result.holds.push_back(std::move(out));
    }
    for (const WaveState& wave : waves_) {
        PlanWave out;
        out.name = wave.name;
        out.sent = wave.sent;
        out.after = wave.after < 0 ? std::string{} : wave.after_name;
        out.to = wave.to;
        out.built = wave.built;
        if (wave.after < 0) {
            out.due = wave.at;
        } else if (const WaveState& before = waves_.at(static_cast<std::size_t>(wave.after));
                   before.sent) {
            out.due = before.sent_tick + wave.delay;
        }
        for (const sim::UnitId id : wave.ids) {
            if (is_alive_own(observation, id) && !contains(wave.released, id)) {
                ++out.units;
            }
        }
        result.waves.push_back(std::move(out));
    }
    return result;
}

} // namespace protekt::ai

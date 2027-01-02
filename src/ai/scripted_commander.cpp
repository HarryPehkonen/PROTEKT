#include "protekt/ai/scripted.hpp"
#include "protekt/ai/utility.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <string_view>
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

/// G87: THE ONE PLACE A TARGET IS CHOSEN, and so the one place a memory is kept from being fired
/// on. Fog off it is what it always was: Attack the nearest enemy. Fog on: Attack the nearest
/// SEEN enemy; failing one, MoveTo the place the nearest STALE one was last seen (never an Attack:
/// a memory is not a target); an Unseen one is not considered. Nothing known: no order.
/// G88: what `engage_order` may be asked to add. `near_r > 0` ignores any enemy farther than that
/// many tiles from (`near_x`, `near_y`) -- a guard answers what comes at its post, it does not
/// cross the map; `search` says where to MoveTo when, fog on, nothing at all is known.
struct EngageOpts {
    int near_x{};
    int near_y{};
    int near_r{};
    bool search{false};
    int search_x{};
    int search_y{};
};

/// Whether an enemy at `at` is one the post answers (`near_r`; with none, every enemy is).
bool near_post(const sim::UnitView& at, const EngageOpts& opts) {
    const std::int64_t px = static_cast<std::int64_t>(at.x) - opts.near_x;
    const std::int64_t py = static_cast<std::int64_t>(at.y) - opts.near_y;
    return opts.near_r <= 0
           || px * px + py * py <= static_cast<std::int64_t>(opts.near_r) * opts.near_r;
}

/// G163: A UNIT'S OWN `target`, for the order that names its target. An Attack outranks the gun's
/// own pick, so an order that always named the nearest would make `target` a dead letter on every
/// unit this commander moves. It decides only among what the gun can shoot FROM HERE -- known now,
/// in the weapon's range, with a line over the ground, and (`opts`) near the post it guards -- so
/// no unit drives past the nearest for its choice: with nothing of the first rank there (or the
/// choice `Nearest`) it is `nearest`.
const sim::UnitView* first_in_reach(const sim::Observation& observation, const sim::UnitView& unit,
                                    const sim::UnitView* nearest, const EngageOpts& opts) {
    if (nearest == nullptr || sim::chosen_first(unit.target_choice, nearest->kind)) {
        return nearest;
    }
    const std::int64_t range
        = sim::weapon_spec(sim::weapon_of(unit.kind, unit.weapon)).range.raw; // G199: its own gun
    const sim::UnitView* best = nullptr;
    std::int64_t best_d2 = 0;
    for (std::size_t i = 0; i < observation.enemy.size(); ++i) {
        const sim::UnitView& enemy = observation.enemy[i];
        if (!sim::chosen_first(unit.target_choice, enemy.kind)
            || (observation.fog
                && (i >= observation.sightings.size()
                    || observation.sightings[i].sight != sim::Sight::Seen))) {
            continue;
        }
        if (!near_post(enemy, opts)) {
            continue;
        }
        const std::int64_t dx = static_cast<std::int64_t>(enemy.raw_x) - unit.raw_x;
        const std::int64_t dy = static_cast<std::int64_t>(enemy.raw_y) - unit.raw_y;
        const std::int64_t d2 = dx * dx + dy * dy;
        if (d2 > range * range || (best != nullptr && d2 >= best_d2)) { // ties keep the lowest id
            continue;
        }
        if (observation.terrain.has_value()
            && !sim::can_see(*observation.terrain, sim::Fixed::from_raw(unit.raw_x),
                             sim::Fixed::from_raw(unit.raw_y), sim::Fixed::from_raw(enemy.raw_x),
                             sim::Fixed::from_raw(enemy.raw_y), enemy.kind)) {
            continue;
        }
        best = &enemy;
        best_d2 = d2;
    }
    return best != nullptr ? best : nearest;
}

std::optional<sim::Order> engage_order(const sim::Observation& observation,
                                       const sim::UnitView& unit, const EngageOpts& opts = {}) {
    if (!observation.fog) {
        if (const sim::UnitView* target
            = first_in_reach(observation, unit, nearest_enemy(observation, unit), opts)) {
            return sim::Order{unit.id, sim::orders::Attack{target->id}};
        }
        return std::nullopt;
    }
    const std::size_t count = std::min(
        {observation.enemy.size(), observation.sightings.size(), observation.remembered.size()});
    const sim::UnitView* seen = nullptr;
    const sim::UnitView* stale = nullptr;
    std::int64_t seen_d2 = 0;
    std::int64_t stale_d2 = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const sim::Sight sight = observation.sightings.at(i).sight;
        if (sight == sim::Sight::Unseen) {
            continue;
        }
        const sim::UnitView& at
            = sight == sim::Sight::Seen ? observation.enemy.at(i) : observation.remembered.at(i);
        if (!near_post(at, opts)) {
            continue;
        }
        const std::int64_t dx = static_cast<std::int64_t>(at.x) - unit.x;
        const std::int64_t dy = static_cast<std::int64_t>(at.y) - unit.y;
        const std::int64_t d2 = dx * dx + dy * dy;
        const sim::UnitView*& best = sight == sim::Sight::Seen ? seen : stale;
        std::int64_t& best_d2 = sight == sim::Sight::Seen ? seen_d2 : stale_d2;
        if (best == nullptr || d2 < best_d2) { // strict: ties keep the lowest id
            best = &at;
            best_d2 = d2;
        }
    }
    if (seen != nullptr) {
        return sim::Order{unit.id,
                          sim::orders::Attack{first_in_reach(observation, unit, seen, opts)->id}};
    }
    if (stale != nullptr) {
        return sim::Order{unit.id, sim::orders::MoveTo{sim::Fixed::from_int(stale->x),
                                                       sim::Fixed::from_int(stale->y)}};
    }
    if (opts.search) { // G88: nothing known: go and look, never at a place it has no right to know
        return sim::Order{unit.id, sim::orders::MoveTo{sim::Fixed::from_int(opts.search_x),
                                                       sim::Fixed::from_int(opts.search_y)}};
    }
    return std::nullopt;
}

/// G88: the enemy's base, as far as this side ever learned it: the last Factory (or deployed
/// recycler, or stronghold) it knew of, Seen or Stale. Kept by the commander from what it was
/// shown -- the sim's memory forgets after `kSightMemoryTicks`, a base is not forgotten.
bool is_base_kind(sim::UnitKind kind) {
    return kind == sim::UnitKind::Factory || kind == sim::UnitKind::DeployedRecycler
           || kind == sim::UnitKind::Stronghold;
}

/// G87: whether the side has a Seen enemy right now.
bool any_seen(const sim::Observation& observation) {
    return std::any_of(observation.sightings.begin(), observation.sightings.end(),
                       [](const sim::Sighting& s) { return s.sight == sim::Sight::Seen; });
}

/// G95: whether the side SIGHTS a human unit now -- what a wave's `when = "alien_seen"` waits for.
/// `Seen` only: a `Stale` one is where a unit WAS, not a unit in view. With the model off
/// (`fog` false) the side knows every living human unit, as `known_enemies` says, so any is one.
bool sights_human(const sim::Observation& observation) {
    return observation.fog ? any_seen(observation) : !observation.enemy.empty();
}

/// G95: whether some human unit is known only as it WAS.
bool remembers_human(const sim::Observation& observation) {
    return observation.fog
           && std::any_of(observation.sightings.begin(), observation.sightings.end(),
                          [](const sim::Sighting& s) { return s.sight == sim::Sight::Stale; });
}

/// The trace's words for a count that has not grown.
std::string_view not_counted(sim::WaveWhen when) {
    switch (when) {
    case sim::WaveWhen::UnitBuilt:
        return "no producer has finished a unit";
    case sim::WaveWhen::UnitDestroyed:
        return "no unit has been lost";
    case sim::WaveWhen::BaseHit:
        return "no building has been hit";
    default:
        return "nothing has been hit";
    }
}

/// G151: the buildings this side knows of, its own and the other's, as `seat_holds` asks for them.
std::vector<sim::Unit> known_buildings(const sim::Observation& now) {
    std::vector<sim::Unit> buildings;
    const auto take = [&buildings](const std::vector<sim::UnitView>& views) {
        for (const sim::UnitView& view : views) {
            if (!sim::has_footprint(view.kind)) {
                continue;
            }
            sim::Unit& unit = buildings.emplace_back();
            unit.id = view.id;
            unit.kind = view.kind;
            unit.side = view.side;
            unit.x = sim::Fixed::from_raw(view.raw_x);
            unit.y = sim::Fixed::from_raw(view.raw_y);
            unit.turned = view.turned;
            unit.hp = view.hp;
            unit.alive = true;
        }
    };
    take(now.own);
    take(sim::known_enemies(now));
    return buildings;
}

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

const sim::UnitView* own_view(const sim::Observation& observation, sim::UnitId id) {
    const auto it = std::find_if(observation.own.begin(), observation.own.end(),
                                 [&](const sim::UnitView& u) { return u.id == id; });
    return it == observation.own.end() ? nullptr : &*it;
}

/// G170: the slot a kept unit of `kind` takes: the one it had, when that still fits and is empty,
/// else the first empty one of its kind; `kinds.size()` for none.
template <typename Empty>
std::size_t slot_for(const std::vector<sim::UnitKind>& kinds, sim::UnitKind kind, std::size_t had,
                     const Empty& empty) {
    const auto fits = [&](std::size_t slot) {
        return slot < kinds.size() && kinds.at(slot) == sim::asset_kind(kind) && empty(slot);
    };
    std::size_t slot = 0;
    while (!fits(had) && slot < kinds.size() && !fits(slot)) {
        ++slot;
    }
    return fits(had) ? had : slot;
}

std::int64_t distance2(std::int32_t ax, std::int32_t ay, std::int32_t bx, std::int32_t by) {
    const std::int64_t dx = static_cast<std::int64_t>(ax) - bx;
    const std::int64_t dy = static_cast<std::int64_t>(ay) - by;
    return dx * dx + dy * dy;
}

} // namespace

std::optional<std::uint32_t> cause_count(const sim::Observation& observation, sim::Fact fact) {
    switch (fact) {
    case sim::Fact::Attacked:
        return observation.hits_taken;
    case sim::Fact::UnitBuilt:
        return observation.tally.built;
    case sim::Fact::UnitDestroyed:
        return observation.tally.destroyed;
    case sim::Fact::BaseHit:
        return observation.tally.base_hits;
    default:
        return std::nullopt;
    }
}

ScriptedCommander::WaveState ScriptedCommander::make_wave(const sim::Script& script,
                                                          const sim::ScriptWave& wave,
                                                          const sim::Observation& now) const {
    WaveState state;
    state.name = wave.name;
    // G174: `delay` with nothing before it counts from now, the tick this plan goes live.
    const bool from_now = !wave.at.has_value() && wave.after.empty();
    state.at = from_now ? now.tick + wave.delay : wave.at.value_or(0);
    state.delay = wave.delay;
    state.to = wave.to;
    state.after_name = wave.after;
    state.when = wave.when;
    // G127: what happened before the wave was loaded is not its cause.
    state.mark = cause_count(now, wave.when).value_or(0);
    bool is_point = false;
    for (const sim::ScriptPoint& point : script.points) {
        if (point.name == wave.to) {
            is_point = true;
            state.x = sim::Fixed::from_int(point.x);
            state.y = sim::Fixed::from_int(point.y);
        }
    }
    // G121: a side word, resolved and checked hostile before the script went live; a point of
    // the same name wins it, as it does in the parser.
    state.to_enemy = !is_point && (wave.to == sim::kScriptEnemy || wave.to == sim::kScriptAlien);
    state.built = wave.built;
    state.every = wave.every;
    state.who = wave.who;
    state.because = wave.why;
    for (std::size_t i = 0; i < script.groups.size() && !wave.who.empty(); ++i) {
        if (script.groups.at(i).name == wave.who) {
            state.group = static_cast<int>(i);
        }
    }
    if (wave.built) {
        state.kinds = wave.units;
    }
    return state;
}

void ScriptedCommander::bind_economy(const sim::Script& script, bool keep) {
    points_ = script.points;
    told_minimum_.clear(); // G169: a new plan's trace says where its minimums stand, once
    told_passed_.clear();
    if (keep) {
        // G128: a plan with no `[script.economy]` table leaves the live economy as it was --
        // deploy site (and the tries made at it), mine, the build list and where it had got to.
        return;
    }
    economy_ = script.economy;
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

void ScriptedCommander::bind_posts(const sim::Script& script, const sim::Observation& now) {
    const std::vector<HoldState> old_holds = std::move(holds_);
    const std::vector<GroupState> old_groups = std::move(groups_);
    holds_.clear();
    groups_.clear();
    // G170: a group's home is seated as a hold is, after the holds: their seats are what they were.
    sim::Script posts;
    posts.points = script.points;
    posts.economy = script.economy;
    posts.holds = script.holds;
    for (const sim::ScriptGroup& group : script.groups) {
        if (!group.home.empty()) {
            posts.holds.push_back(sim::ScriptHold{group.home, group.units, {}});
        }
    }
    std::vector<std::vector<sim::HoldSeat>> seats;
    if (now.terrain.has_value() && !posts.holds.empty()) {
        seats = sim::seat_holds(posts, *now.terrain, known_buildings(now), now.volumes);
    }
    const auto seats_of = [&](std::size_t post) {
        const sim::ScriptHold& hold = posts.holds.at(post);
        std::vector<sim::HoldSeat> mine;
        if (!seats.empty()) {
            mine = std::move(seats.at(post));
        } else { // a hand-built view knows no ground to seat anyone on
            for (const sim::ScriptPoint& point : script.points) {
                for (std::size_t i = 0; i < hold.units.size() && point.name == hold.at; ++i) {
                    mine.push_back(sim::HoldSeat{hold.units.at(i), point.x, point.y, false});
                }
            }
        }
        mine.resize(hold.units.size());
        return mine;
    };
    for (std::size_t i = 0; i < script.holds.size(); ++i) {
        const sim::ScriptHold& hold = script.holds.at(i);
        HoldState state;
        state.at = hold.at;
        state.from = hold.from;
        state.kinds = hold.units;
        state.ids.assign(hold.units.size(), sim::UnitId{});
        state.point_found
            = std::any_of(script.points.begin(), script.points.end(),
                          [&](const sim::ScriptPoint& point) { return point.name == hold.at; });
        state.seats = seats_of(i);
        // Two holds may share a point: the first here takes from the first there, and so on.
        const auto same = [&](const auto& other) { return other.at == hold.at; };
        auto nth = std::count_if(holds_.begin(), holds_.end(), same);
        for (const HoldState& old : old_holds) {
            if (same(old) && nth-- == 0) {
                keep_hold(state, old, now);
            }
        }
        holds_.push_back(std::move(state));
    }
    std::size_t post = script.holds.size();
    for (const sim::ScriptGroup& group : script.groups) {
        GroupState state;
        state.name = group.name;
        state.kinds = group.units;
        state.members.resize(group.units.size());
        if (!group.home.empty()) {
            state.seats = seats_of(post++);
        }
        for (const GroupState& old : old_groups) {
            if (old.name == group.name) {
                keep_group(state, old, now);
            }
        }
        groups_.push_back(std::move(state));
    }
}

void ScriptedCommander::keep_hold(HoldState& hold, const HoldState& old,
                                  const sim::Observation& now) {
    for (std::size_t had = 0; had < old.ids.size(); ++had) {
        const sim::UnitView* unit = own_view(now, old.ids.at(had));
        if (unit == nullptr) {
            continue;
        }
        const std::size_t slot = slot_for(hold.kinds, unit->kind, had, [&](std::size_t at) {
            return hold.ids.at(at).value == 0;
        });
        if (slot == hold.kinds.size()) {
            continue;
        }
        hold.ids.at(slot) = unit->id;
        if (unit->kind == sim::UnitKind::DeployedTurret) {
            // It is rooted: its seat is where it stands, and whoever was to have that has its.
            sim::HoldSeat& seat = hold.seats.at(slot);
            for (sim::HoldSeat& other : hold.seats) {
                if (other.x == unit->x && other.y == unit->y) {
                    std::swap(other, seat);
                }
            }
            seat = sim::HoldSeat{seat.kind, unit->x, unit->y, true};
        }
    }
}

void ScriptedCommander::keep_group(GroupState& group, const GroupState& old,
                                   const sim::Observation& now) {
    for (std::size_t had = 0; had < old.members.size(); ++had) {
        const Member& before = old.members.at(had);
        const sim::UnitView* unit = own_view(now, before.id);
        if (unit == nullptr) {
            continue;
        }
        const std::size_t slot = slot_for(group.kinds, unit->kind, had, [&](std::size_t at) {
            return group.members.at(at).id.value == 0;
        });
        if (slot == group.kinds.size()) {
            continue;
        }
        Member& member = group.members.at(slot);
        member = before;
        if (!group.seats.empty()) {
            member.x = sim::Fixed::from_int(group.seats.at(slot).x);
            member.y = sim::Fixed::from_int(group.seats.at(slot).y);
        } else if (old.out >= 0) {
            member.x = sim::Fixed::from_int(unit->x);
            member.y = sim::Fixed::from_int(unit->y);
        }
        member.posted
            = before.posted && old.out < 0 && member.x == before.x && member.y == before.y;
    }
}

// ---- G170: ONE OWNER PER UNIT

ScriptedCommander::Owner ScriptedCommander::find_owner(sim::UnitId unit, std::size_t& count) const {
    Owner owner;
    count = 0;
    const auto listed = [&](Owner::What what, std::size_t index) {
        if (count++ == 0) {
            owner = Owner{what, index};
        }
    };
    for (std::size_t i = 0; i < holds_.size(); ++i) {
        if (contains(holds_.at(i).ids, unit)) {
            listed(Owner::What::Hold, i);
        }
    }
    for (std::size_t i = 0; i < groups_.size(); ++i) {
        const std::vector<Member>& members = groups_.at(i).members;
        if (std::any_of(members.begin(), members.end(),
                        [&](const Member& m) { return m.id == unit; })) {
            listed(Owner::What::Group, i);
        }
    }
    for (std::size_t i = 0; i < waves_.size(); ++i) {
        const WaveState& wave = waves_.at(i);
        // A retired wave is a record, and a group's wave has only borrowed the group's units.
        if (!wave.retired && wave.group < 0 && contains(wave.ids, unit)) {
            listed(Owner::What::Wave, i);
        }
    }
    return owner;
}

ScriptedCommander::Owner ScriptedCommander::owner_of(sim::UnitId unit) const {
    std::size_t count = 0;
    return find_owner(unit, count);
}

std::size_t ScriptedCommander::owner_count(sim::UnitId unit) const {
    std::size_t count = 0;
    (void)find_owner(unit, count);
    return count;
}

const sim::UnitView* ScriptedCommander::lowest_reserve(const sim::Observation& observation,
                                                       sim::UnitKind kind) const {
    const sim::UnitView* lowest = nullptr;
    for (const sim::UnitView& unit : observation.own) {
        if (unit.kind == kind && unit.hp != 0
            && (lowest == nullptr || unit.id.value < lowest->id.value)
            && owner_of(unit.id).reserve()) {
            lowest = &unit;
        }
    }
    return lowest;
}

void ScriptedCommander::claim(sim::UnitId unit, Owner::What by) {
    const bool told
        = std::erase_if(errands_, [&](const Errand& errand) { return errand.unit == unit; }) != 0;
    // A hold not active yet leaves its unit at the post it opened on, so that order still stands.
    if (told || by != Owner::What::Hold) {
        std::erase(ordered_, unit.value);
        std::erase(stilled_, unit.value);
    }
}

const ScriptedCommander::Errand* ScriptedCommander::errand_of(sim::UnitId unit) const {
    const auto it = std::find_if(errands_.begin(), errands_.end(),
                                 [&](const Errand& errand) { return errand.unit == unit; });
    return it == errands_.end() ? nullptr : &*it;
}

ScriptedCommander::Errand ScriptedCommander::errand_from(const WaveState& wave, sim::UnitId unit) {
    return Errand{unit, wave.to_enemy, wave.x, wave.y, true};
}

void ScriptedCommander::keep_errands(const sim::Observation& now) {
    for (const sim::UnitView& unit : now.own) {
        const Owner owner = owner_of(unit.id);
        std::optional<Errand> post; // a hold's or a home's, which kept their own "told once"
        bool told = false;
        if (owner.what == Owner::What::Hold) {
            const HoldState& hold = holds_.at(owner.index);
            const auto slot = std::find(hold.ids.begin(), hold.ids.end(), unit.id);
            const sim::HoldSeat& seat
                = hold.seats.at(static_cast<std::size_t>(slot - hold.ids.begin()));
            told = contains_raw(hold.ordered, unit.id.value);
            if (hold_active(hold)) {
                post = Errand{unit.id, false, sim::Fixed::from_int(seat.x),
                              sim::Fixed::from_int(seat.y), false};
            }
        } else if (const WaveState* wave = wave_of(owner); wave != nullptr) {
            if (!held_back(owner, unit.id)) {
                errands_.push_back(errand_from(*wave, unit.id));
            }
        } else if (owner.what == Owner::What::Group) {
            const std::vector<Member>& members = groups_.at(owner.index).members;
            const auto member = std::find_if(members.begin(), members.end(),
                                             [&](const Member& m) { return m.id == unit.id; });
            told = member->posted;
            post = Errand{unit.id, false, member->x, member->y, false};
        }
        if (post.has_value()) {
            errands_.push_back(*post);
            std::erase(ordered_, unit.id.value);
            if (told) {
                ordered_.push_back(unit.id.value);
            }
        }
    }
}

bool ScriptedCommander::WaveState::holds_back(sim::UnitId unit) const {
    return !sent || (built && !contains(released, unit));
}

const ScriptedCommander::WaveState* ScriptedCommander::wave_of(const Owner& owner) const {
    if (owner.what == Owner::What::Wave) {
        return &waves_.at(owner.index);
    }
    if (owner.what == Owner::What::Group && groups_.at(owner.index).out >= 0) {
        return &waves_.at(static_cast<std::size_t>(groups_.at(owner.index).out));
    }
    return nullptr;
}

bool ScriptedCommander::held_back(const Owner& owner, sim::UnitId unit) const {
    if (owner.what == Owner::What::Hold) {
        return !hold_active(holds_.at(owner.index));
    }
    return owner.what == Owner::What::Wave && waves_.at(owner.index).holds_back(unit);
}

/// Whether the group is at home and some wave of the plan is still to send it.
bool ScriptedCommander::awaits_wave(std::size_t group) const {
    return groups_.at(group).out < 0
           && std::any_of(
               waves_.begin(), waves_.end(),
               [&](const WaveState& wave) {
                   return wave.group == static_cast<int>(group) && (!wave.sent || wave.every != 0);
               });
}

void ScriptedCommander::send_group(WaveState& wave, std::size_t index,
                                   const std::vector<sim::UnitId>& ready, sim::Tick tick) {
    GroupState& group = groups_.at(static_cast<std::size_t>(wave.group));
    group.out = static_cast<int>(index);
    wave.went = ready.size();
    wave.asked = group.kinds.size();
    wave.went_tick = tick;
    wave.told_sent = false;
    for (const sim::UnitId id : ready) {
        wave.ids.push_back(id);
        std::erase(ordered_, id.value); // it may have gone out with another wave before
    }
}

void ScriptedCommander::set_script(const sim::Script& script, const sim::Observation& opening) {
    scripted_ = false;
    waves_.clear();
    seen_fired_ = false;
    seen_fired_tick_ = 0;
    plan_rested_ = false;
    homes_.clear();
    ordered_.clear();
    errands_.clear();
    holds_.clear(); // a script set afresh inherits nothing
    groups_.clear();
    claims_.clear();
    seen_.clear();
    opening_.clear();
    deploy_done_ = false;
    version_ = 1;
    told_deploy_done_ = false;
    bind_economy(script, false);
    maintain_ = script.maintain;
    bind_posts(script, opening);
    if (trace_ != nullptr) {
        trace_at(opening.tick) << "script loaded (version 1): " << script.waves.size()
                               << " wave(s), " << script.holds.size() << " hold(s)";
        if (!script.groups.empty()) {
            *trace_ << ", " << script.groups.size() << " task group(s)";
        }
        *trace_ << '\n';
    }
    if (script.waves.empty() && script.economy.empty() && script.maintain.empty()
        && script.holds.empty() && script.groups.empty()) {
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
        WaveState state = make_wave(script, wave, opening);
        const bool follows = !wave.at.has_value() && !wave.after.empty() && state.names_wave();
        for (std::size_t i = 0; i < w && follows; ++i) {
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
    std::vector<int> moved(waves_.size(), -1); // where each sent wave of the old list is now
    for (std::size_t w = 0; w < waves_.size(); ++w) {
        const WaveState& wave = waves_.at(w);
        for (const sim::UnitId id : wave.ids) {
            if (!wave.retired && wave.holds_back(id) && is_alive_own(now, id)) {
                held.push_back(id);
            }
        }
        if (wave.sent) {
            // G174: A RECORD of what went: name, units, tick. With no `every` and none but the
            // units it let go, it claims nobody and sends nobody again.
            moved.at(w) = static_cast<int>(next.size());
            WaveState record = wave;
            record.ids = wave.sent_ids();
            record.every = 0;
            record.retired = true;
            record.group = -1;
            // What it came after was sent before it, so it is earlier in this list too.
            record.after = wave.after < 0 ? -1 : moved.at(static_cast<std::size_t>(wave.after));
            next.push_back(std::move(record));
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
        WaveState state = make_wave(script, wave, now);
        if (!wave.at.has_value() && !wave.after.empty() && state.names_wave()) {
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
        mark_loss(state, next, now);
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
    keep_errands(now); // asked of the plan that ends here, before any of it is replaced
    waves_ = std::move(next);
    plan_rested_ = false; // G162: a new plan is done when IT is
    bind_economy(script, !script.economy_written);
    const bool had_minimums = !maintain_.empty();
    if (script.maintain_written) {
        maintain_ = script.maintain;
    }
    bind_posts(script, now);
    std::erase_if(errands_, [&](const Errand& errand) {
        return !owner_of(errand.unit).reserve() || !is_alive_own(now, errand.unit);
    });
    // G174, G170: every reserve unit is offered again, as one built this moment is (`claim_built`):
    // what a dropped wave held, and what no earlier plan wanted. Not one out in the field: that is
    // no longer what the factory makes, and only a hold or a task group calls it back.
    std::erase_if(seen_, [&](std::uint32_t id) {
        const Errand* errand = errand_of(sim::UnitId{id});
        return owner_of(sim::UnitId{id}).reserve() && (errand == nullptr || !errand->sent);
    });
    scripted_ = true;
    ++version_;
    told_deploy_done_ = false;
    if (trace_ != nullptr) {
        trace_at(now.tick) << "script reloaded at tick " << now.tick << " (version " << version_
                           << ")";
        if (missing > 0) {
            *trace_ << ", " << missing << " unit(s) its waves ask for are not held, sent short";
        }
        *trace_ << '\n';
        trace_reload(script, now.tick, had_minimums);
    }
    if (unfilled != nullptr) {
        *unfilled = missing;
    }
    return {};
}

/// G128, G169: said once, so a reload is never silent about which of the three it was: kept,
/// stopped or replaced. A side that has no minimums and is given none hears nothing of them.
void ScriptedCommander::trace_reload(const sim::Script& script, sim::Tick tick,
                                     bool had_minimums) const {
    if (!script.economy_written) {
        trace_at(tick) << "economy: kept (no table)\n";
    } else if (economy_.build.empty()) {
        trace_at(tick) << "economy: build stopped (empty list)\n";
    } else {
        trace_at(tick) << "economy: build [";
        for (std::size_t i = 0; i < economy_.build.size(); ++i) {
            *trace_ << (i == 0 ? "" : ", ") << sim::spec_of(economy_.build.at(i)).name;
        }
        *trace_ << "]\n";
    }
    if (!script.maintain_written) {
        if (had_minimums) {
            trace_at(tick) << "maintain: kept (no table)\n";
        }
    } else if (maintain_.empty()) {
        trace_at(tick) << "maintain: stopped (empty table)\n";
    } else {
        trace_at(tick) << "maintain: ";
        for (std::size_t i = 0; i < maintain_.size(); ++i) {
            const sim::ScriptMinimum& line = maintain_.at(i);
            *trace_ << (i == 0 ? "" : ", ") << sim::mounted_name(line.kind, line.weapon) << ' '
                    << line.count;
        }
        *trace_ << '\n';
    }
}

bool ScriptedCommander::already_ordered(sim::UnitId unit) const {
    return std::find(ordered_.begin(), ordered_.end(), unit.value) != ordered_.end();
}

void ScriptedCommander::think_economy(const sim::Observation& observation,
                                      std::vector<sim::Order>& out) {
    deploy_idle_recycler_ = false;
    mine_idle_ = 0;
    mine_sent_ = 0;
    build_idle_ = 0;
    build_busy_ = 0;
    build_no_fit_ = false;
    build_ordered_ = false;
    build_withheld_ = false;
    // G132: THE UNIT CAP, asked of the view with the sim's one predicate. G147: `own_unit_count`,
    // what the side can command, never `own.size()` -- its buildings are in that list too.
    build_capped_ = sim::at_unit_cap(sim::own_unit_count(observation));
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
                deploy_idle_recycler_ = true;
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
        // G87: a pool held by an enemy this side cannot see is, for it, free (it learns on
        // arrival). Fog off, `known_enemies` is the whole `enemy` list: unchanged.
        const std::vector<sim::UnitView> known = sim::known_enemies(observation);
        const auto held = [&](std::size_t pool_index) {
            const sim::Pool& pool = observation.pools.at(pool_index);
            const auto on_pool = [&](const sim::UnitView& u) {
                return u.kind == sim::UnitKind::DeployedScavenger && u.x == pool.tile_x
                       && u.y == pool.tile_y;
            };
            return std::any_of(observation.own.begin(), observation.own.end(), on_pool)
                   || std::any_of(known.begin(), known.end(), on_pool)
                   || std::any_of(claims_.begin(), claims_.end(),
                                  [&](const Claim& c) { return c.pool == pool_index; });
        };
        for (const sim::UnitView& unit : observation.own) {
            if (unit.kind != sim::UnitKind::Scavenger || !unit.idle) {
                continue;
            }
            ++mine_idle_;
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
                ++mine_sent_;
                const sim::Pool& pool = observation.pools.at(best);
                claims_.push_back(Claim{unit.id, best});
                out.push_back(sim::Order{unit.id, sim::orders::Deploy{pool.tile_x, pool.tile_y}});
            }
        }
    }
    think_build(observation, out);
}

namespace {

/// G199: a stock is counted by kind, in either form, and by the gun on it.
std::size_t slot_of(sim::UnitKind kind, sim::WeaponId weapon) {
    return static_cast<std::size_t>(sim::asset_kind(kind)) * sim::kWeaponCount
           + static_cast<std::size_t>(weapon);
}
std::size_t slot_of(const sim::ScriptMinimum& line) { return slot_of(line.kind, line.weapon); }

/// What one unit of a minimum costs: its weapon's price on its hull (G199).
int price_of(const sim::ScriptMinimum& line) { return sim::price_of(line.kind, line.weapon); }

/// G169: whether the store, as it stands, could ever hold the price of `kind`.
bool store_holds(const sim::Observation& observation, sim::UnitKind kind,
                 sim::WeaponId weapon = sim::WeaponId::None) {
    return sim::price_of(kind, weapon) <= observation.capacity;
}

} // namespace

ScriptedCommander::Stock ScriptedCommander::stock_of(const sim::Observation& observation) {
    Stock stock;
    for (const sim::UnitView& unit : observation.own) {
        if (unit.hp == 0) {
            continue;
        }
        ++stock.living.at(slot_of(unit.kind, unit.weapon));
        for (std::size_t i = 0; i < unit.queued && i < unit.queue.size(); ++i) {
            const std::size_t slot = slot_of(unit.queue.at(i), unit.queue_weapons.at(i));
            ++stock.queued.at(slot);
            // An entry pays on the tick it starts, and only the front one starts.
            stock.unpaid.at(slot) += i == 0 && unit.queue_started ? 0 : 1;
        }
    }
    return stock;
}

ScriptedCommander::Ask ScriptedCommander::ask_minimums(const sim::Observation& observation,
                                                       const Stock& stock) const {
    int promised = 0; // the scrap the lines so far have been promised and have not taken
    for (const sim::ScriptMinimum& line : maintain_) {
        if (!store_holds(observation, line.kind, line.weapon)) {
            continue; // waiting would be for ever
        }
        const std::size_t slot = slot_of(line);
        const bool waits = promised > observation.ore;
        if (stock.living.at(slot) + stock.queued.at(slot) < line.count) {
            return Ask{waits ? Ask::What::Wait : Ask::What::Build, line};
        }
        promised += stock.unpaid.at(slot) * price_of(line);
    }
    return Ask{promised > observation.ore ? Ask::What::Wait : Ask::What::Kept, {}};
}

void ScriptedCommander::note_minimums(const sim::Observation& observation, const Stock& stock,
                                      bool producer) {
    minimum_why_ = MinimumWhy::Kept;
    for (const sim::ScriptMinimum& line : maintain_) {
        const std::size_t slot = slot_of(line);
        if (stock.living.at(slot) >= line.count) {
            continue;
        }
        if (!store_holds(observation, line.kind, line.weapon)) {
            minimum_why_ = MinimumWhy::KeptButPassed;
            continue;
        }
        minimum_ = line;
        minimum_living_ = stock.living.at(slot);
        const bool unpaid
            = stock.unpaid.at(slot) == stock.queued.at(slot) && price_of(line) > observation.ore;
        minimum_why_ = build_capped_                ? MinimumWhy::Capped
                       : !producer                  ? MinimumWhy::NoProducer
                       : stock.queued.at(slot) == 0 ? MinimumWhy::Producer
                       : unpaid                     ? MinimumWhy::Scrap
                                                    : MinimumWhy::Building;
        return;
    }
}

/// BUILD: an empty queue is given the first minimum that is short (G169), else the next kind of
/// the list that fits the store; a queue that holds an entry is left to the sim, which waits for
/// the scrap and never cancels.
void ScriptedCommander::think_build(const sim::Observation& observation,
                                    std::vector<sim::Order>& out) {
    const bool minimums = !maintain_.empty();
    Stock stock = minimums ? stock_of(observation) : Stock{};
    // G169: a producer still being built takes no queue (the sim refuses it), so the minimums do
    // not wait for one. Without them it is counted, as it always was.
    const auto stands = [&](const sim::UnitView& u) {
        return sim::is_producer(u.kind) && u.hp != 0 && !(minimums && u.building);
    };
    if ((minimums || !economy_.build.empty())
        && !build_capped_) { // G132: at the cap the list is not touched
        // One bank pays every queue, lowest id first (the sim's rule), so a second producer only
        // starves behind the first -- measured: a deployed recycler's tank waited 13000 ticks
        // behind a factory's. The factory builds; the recycler does only when no factory stands.
        const bool factory_stands = std::any_of(
            observation.own.begin(), observation.own.end(),
            [&](const sim::UnitView& u) { return u.kind == sim::UnitKind::Factory && stands(u); });
        for (const sim::UnitView& unit : observation.own) {
            if (!stands(unit) || (factory_stands && unit.kind != sim::UnitKind::Factory)) {
                continue;
            }
            if (unit.queued != 0) {
                ++build_busy_;
                continue;
            }
            ++build_idle_;
            if (const Ask ask = ask_minimums(observation, stock); ask.what != Ask::What::Kept) {
                build_withheld_ = true;
                if (ask.what == Ask::What::Build) {
                    out.push_back(
                        sim::Order{unit.id, sim::orders::Build{ask.line.kind, 0, ask.line.weapon}});
                    ++stock.queued.at(slot_of(ask.line)); // so the next producer does not fill it
                    ++stock.unpaid.at(slot_of(ask.line));
                }
                continue;
            }
            bool fitted = false;
            for (std::size_t tried = 0; tried < economy_.build.size(); ++tried) {
                const std::size_t at = (next_build_ + tried) % economy_.build.size();
                const sim::UnitKind kind = economy_.build.at(at);
                if (!store_holds(observation, kind)) {
                    continue; // the store could not hold its price: waiting would be for ever
                }
                next_build_ = (at + 1) % economy_.build.size();
                out.push_back(sim::Order{unit.id, sim::orders::Build{kind, 0}});
                build_ordered_ = true;
                build_kind_ = kind;
                fitted = true;
                break;
            }
            build_no_fit_ = build_no_fit_ || !fitted;
        }
    }
    if (minimums) {
        note_minimums(observation, stock, build_idle_ + build_busy_ > 0);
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
        if (!owner_of(unit.id).reserve()) {
            continue; // a hold or a task group has it, or (after a reload) a wave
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
                claim(unit.id, Owner::What::Wave);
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
    for (HoldState& hold : holds_) {
        for (std::size_t slot = 0; slot < hold.ids.size(); ++slot) {
            sim::UnitId& id = hold.ids.at(slot);
            if (id.value != 0 && !is_alive_own(observation, id)) {
                id = sim::UnitId{}; // it fell: the next one of its kind takes its place
            }
            if (id.value != 0) {
                continue;
            }
            if (const sim::UnitView* unit = lowest_reserve(observation, hold.kinds.at(slot));
                unit != nullptr) {
                claim(unit->id, Owner::What::Hold);
                id = unit->id;
            }
        }
    }
}

void ScriptedCommander::fill_groups(const sim::Observation& observation) {
    for (GroupState& group : groups_) {
        bool lives = false;
        for (Member& member : group.members) {
            if (!is_alive_own(observation, member.id)) {
                member = Member{};
            }
            lives = lives || member.id.value != 0;
        }
        if (!lives) {
            group.out = -1; // all it sent is dead: it is made up again
        }
        if (group.out >= 0) {
            continue;
        }
        for (std::size_t slot = 0; slot < group.members.size(); ++slot) {
            Member& member = group.members.at(slot);
            if (member.id.value != 0) {
                continue;
            }
            const sim::UnitView* unit = lowest_reserve(observation, group.kinds.at(slot));
            if (unit == nullptr) {
                continue;
            }
            claim(unit->id, Owner::What::Group);
            const bool home = !group.seats.empty();
            member = Member{unit->id, sim::Fixed::from_int(home ? group.seats.at(slot).x : unit->x),
                            sim::Fixed::from_int(home ? group.seats.at(slot).y : unit->y), false};
        }
    }
}

ScriptedCommander::HoldState* ScriptedCommander::hold_of(sim::UnitId unit) {
    const Owner owner = owner_of(unit);
    return owner.what == Owner::What::Hold ? &holds_.at(owner.index) : nullptr;
}

bool ScriptedCommander::think_script_claim(const sim::UnitView& unit,
                                           std::vector<sim::Order>& out) {
    const Owner owner = owner_of(unit.id);
    // G170: one a reload left in the reserve on an errand keeps to it, stance or not.
    if (owner.reserve() && errand_of(unit.id) == nullptr) {
        return false;
    }
    const bool waiting = held_back(owner, unit.id);
    if (waiting && !contains_raw(stilled_, unit.id.value)) {
        stilled_.push_back(unit.id.value);
        out.push_back(sim::Order{unit.id, sim::orders::Stop{}});
    }
    return true;
}

bool ScriptedCommander::sighting_due(WaveState& wave, const sim::Observation& observation) const {
    // G95: a sighting, once per wave, and a cooldown after any wave a sighting sent.
    const bool sighted = sights_human(observation);
    const bool cooling
        = seen_fired_ && observation.tick < seen_fired_tick_ + sim::kSeenCooldownTicks;
    wave.due_tick = seen_fired_tick_ + sim::kSeenCooldownTicks;
    if (!sighted) {
        wave.why = remembers_human(observation) ? WaveState::Why::SeenRemembered
                                                : WaveState::Why::SeenNothing;
    } else {
        wave.why = cooling ? WaveState::Why::SeenCooldown : WaveState::Why::None;
    }
    return sighted && !cooling;
}

bool ScriptedCommander::cause_due(WaveState& wave, const sim::Observation& observation) const {
    if (wave.when == sim::WaveWhen::AlienSeen) {
        return sighting_due(wave, observation);
    }
    if (wave.happened) {
        wave.why = WaveState::Why::None;
    } else if (wave.when == sim::WaveWhen::PlanDone) {
        wave.why = plan_lack_;
    } else if (wave.when == sim::WaveWhen::WaveLost) {
        const Sent sent = sent_by(waves_, wave.after_name, observation);
        wave.lost_alive = sent.alive;
        if (!sent.went) {
            wave.why = WaveState::Why::AfterNotStarted;
        } else if (sent.units == 0) {
            wave.why = WaveState::Why::LostNobodySent;
        } else if (sent.alive != 0) {
            wave.why = WaveState::Why::LostAlive;
        } else {
            wave.why = sent.units > wave.mark ? WaveState::Why::None : WaveState::Why::LostBefore;
        }
    } else {
        // G127, G162: its count has grown since the wave was loaded: once, no cooldown.
        const bool grown = cause_count(observation, wave.when).value_or(0) > wave.mark;
        wave.why = grown ? WaveState::Why::None : WaveState::Why::NotCounted;
    }
    wave.happened = wave.why == WaveState::Why::None;
    return wave.happened;
}

ScriptedCommander::Sent ScriptedCommander::sent_by(const std::vector<WaveState>& waves,
                                                   const std::string& name,
                                                   const sim::Observation& observation) {
    Sent sent;
    for (const WaveState& wave : waves) {
        if (!wave.sent || wave.name != name) {
            continue;
        }
        sent.went = true;
        for (const sim::UnitId id : wave.sent_ids()) {
            ++sent.units;
            sent.alive += is_alive_own(observation, id) ? 1U : 0U;
        }
    }
    return sent;
}

void ScriptedCommander::mark_loss(WaveState& wave, const std::vector<WaveState>& waves,
                                  const sim::Observation& now) {
    if (wave.when == sim::WaveWhen::WaveLost) {
        const Sent sent = sent_by(waves, wave.after_name, now);
        wave.mark = sent.alive == 0 ? sent.units : 0;
    }
}

bool ScriptedCommander::waits_for_plan(const WaveState& wave) const {
    // `after` names an earlier wave, so the walk ends.
    for (const WaveState* at = &wave; !at->sent;
         at = &waves_.at(static_cast<std::size_t>(at->after))) {
        if (at->when == sim::WaveWhen::PlanDone) {
            return true;
        }
        if (at->after < 0) {
            return false;
        }
    }
    return false;
}

bool ScriptedCommander::sent_is_moving(const sim::Observation& observation) const {
    return std::any_of(
        observation.own.begin(), observation.own.end(), [&](const sim::UnitView& unit) {
            if (unit.raw_vx == 0 && unit.raw_vy == 0) {
                return false;
            }
            return (has_site_ && unit.kind == sim::UnitKind::Recycler)
                   || std::any_of(claims_.begin(), claims_.end(),
                                  [&](const Claim& c) { return c.scavenger == unit.id; })
                   || std::any_of(holds_.begin(), holds_.end(),
                                  [&](const HoldState& h) { return contains(h.ids, unit.id); })
                   || owner_of(unit.id).what == Owner::What::Group
                   || std::any_of(waves_.begin(), waves_.end(), [&](const WaveState& w) {
                          return w.sent && contains(w.sent_ids(), unit.id);
                      });
        });
}

ScriptedCommander::WaveState::Why
ScriptedCommander::plan_lack(const sim::Observation& observation) const {
    if (std::any_of(waves_.begin(), waves_.end(),
                    [&](const WaveState& w) { return !w.sent && !waits_for_plan(w); })) {
        return WaveState::Why::PlanWave;
    }
    const auto stands = [&](const HoldState& hold) {
        if (!hold_active(hold)) { // every other wave has gone: its own waits for the plan
            return true;
        }
        for (std::size_t slot = 0; slot < hold.ids.size(); ++slot) {
            const sim::UnitId id = hold.ids.at(slot);
            const auto unit = std::find_if(observation.own.begin(), observation.own.end(),
                                           [&](const sim::UnitView& u) { return u.id == id; });
            if (unit == observation.own.end() || !contains_raw(hold.ordered, id.value)
                || (sim::is_turret(unit->kind) && unit->kind != sim::UnitKind::DeployedTurret)) {
                return false;
            }
        }
        return true;
    };
    if (!std::all_of(holds_.begin(), holds_.end(), stands)) {
        return WaveState::Why::PlanHold;
    }
    return sent_is_moving(observation) ? WaveState::Why::PlanMoving : WaveState::Why::None;
}

void ScriptedCommander::think_scripted(const sim::Observation& observation,
                                       std::vector<sim::Order>& out) {
    think_economy(observation, out);
    fill_holds(observation); // before the waves: a repeating wave would take every unit of its kind
    fill_groups(observation);
    claim_built(observation);
    // G162: asked once, of the plan as the last think left it, so no wave's turn below changes it.
    plan_lack_ = plan_lack(observation);
    const bool rests = plan_lack_ == WaveState::Why::None;
    if (rests && !plan_rested_) {
        plan_lack_ = WaveState::Why::PlanMoving; // still now; done if it is still at the next think
    }
    plan_rested_ = rests;
    // Which waves are due: in written order, so an `after` wave sees its predecessor's real tick.
    for (std::size_t w = 0; w < waves_.size(); ++w) {
        WaveState& wave = waves_.at(w);
        std::vector<sim::UnitId> ready;
        const GroupState* group
            = wave.group < 0 ? nullptr : &groups_.at(static_cast<std::size_t>(wave.group));
        if (group != nullptr) { // G170: whoever lives of it (`fill_groups` cleared the dead)
            for (const Member& member : group->members) {
                if (member.id.value != 0) {
                    ready.push_back(member.id);
                }
            }
        }
        const bool sends_who_is_ready = wave.built || group != nullptr;
        if (wave.built) {
            for (const sim::UnitId id : wave.ids) {
                if (is_alive_own(observation, id) && !contains(wave.released, id)) {
                    ready.push_back(id);
                }
            }
        }
        if (!wave.sent) {
            bool due = false;
            if (wave.caused()) {
                due = cause_due(wave, observation);
            } else if (wave.after < 0) {
                due = observation.tick >= wave.at;
                wave.why = WaveState::Why::At; // G90: stored where it is decided
                wave.due_tick = wave.at;
            } else {
                const WaveState& before = waves_.at(static_cast<std::size_t>(wave.after));
                due = before.sent && observation.tick >= before.sent_tick + wave.delay;
                wave.why
                    = before.sent ? WaveState::Why::AfterDelay : WaveState::Why::AfterNotStarted;
                wave.due_tick = before.sent_tick + wave.delay;
            }
            if (due && sends_who_is_ready && ready.empty()) {
                wave.why = WaveState::Why::NoUnits;
            }
            // A built wave, or a group's, goes out when there is something of it to send.
            wave.sent = due && (!sends_who_is_ready || !ready.empty());
            wave.sent_tick = wave.sent ? observation.tick : 0;
            if (wave.sent && wave.when == sim::WaveWhen::AlienSeen) {
                seen_fired_ = true;
                seen_fired_tick_ = observation.tick;
            }
            if (wave.sent && wave.every != 0) {
                wave.next_send = observation.tick + wave.every;
            }
        } else if (sends_who_is_ready && wave.every != 0 && observation.tick >= wave.next_send
                   && !ready.empty()
                   && (group == nullptr
                       || (group->out < 0 && ready.size() == group->kinds.size()))) {
            wave.next_send = observation.tick + wave.every;
        } else {
            ready.clear(); // nothing is released this think
        }
        // What the sending lets go: a one-shot built wave all it holds; a repeating one what is
        // held when the beat comes.
        if (!wave.sent || ready.empty()) {
            continue;
        }
        if (group != nullptr) {
            send_group(wave, w, ready, observation.tick);
        } else {
            wave.released.insert(wave.released.end(), ready.begin(), ready.end());
        }
    }
    note_base(observation);
    for (HoldState& hold : holds_) {
        hold.sent_now.clear();
    }
    const sim::UnitId scout = think_scout(observation, out);
    note_wounds(observation);
    for (const sim::UnitView& unit : observation.own) {
        if (scout.value != 0 && unit.id == scout) {
            continue; // on its errand: no post, no wave, no attack this think
        }
        const Owner owner = owner_of(unit.id);
        if (sim::posture_governs(unit.kind, unit.posture)) {
            // G124: ITS STANCE MOVES IT, unless the script has a use for it. A unit no wave and no
            // hold wants is given no default post (no guard, no answer, no search): the stance is
            // its whole order. One the script holds for its moment is told to STOP, once -- an
            // explicit order, which outranks a stance -- so it waits for its wave where it is.
            if (!think_script_claim(unit, out)) {
                continue;
            }
        } else if (observation.fog) {
            // G94: a unit still held for its moment (a wave not sent, a hold not active, G170: a
            // task group a wave is to send) is not pulled off it by a wound; every other combatant
            // may go and look.
            const bool waiting = held_back(owner, unit.id)
                                 || (owner.what == Owner::What::Group && awaits_wave(owner.index));
            if (!waiting && think_search(observation, unit, out)) {
                continue;
            }
        }
        if (HoldState* hold = hold_of(unit.id); hold != nullptr && hold_active(*hold)) {
            if (!contains_raw(hold->ordered, unit.id.value)) {
                hold->ordered.push_back(unit.id.value);
                const bool turret = sim::is_turret(unit.kind);
                const auto slot = std::find(hold->ids.begin(), hold->ids.end(), unit.id);
                const sim::HoldSeat& seat
                    = hold->seats.at(static_cast<std::size_t>(slot - hold->ids.begin()));
                // Already up on its seat (a reload kept the same hold): nothing to take down.
                const bool up_there = unit.kind == sim::UnitKind::DeployedTurret && unit.x == seat.x
                                      && unit.y == seat.y;
                if (trace_ != nullptr) { // G90: said on the hold's line, from this very decision
                    hold->sent_now += (hold->sent_now.empty() ? "" : ", ");
                    hold->sent_now
                        += std::string(sim::spec_of(unit.kind).name) + " "
                           + std::to_string(unit.id.value)
                           + (turret ? (up_there ? " already up" : " to deploy") : " to guard");
                }
                if (turret && !up_there) {
                    out.push_back(sim::Order{unit.id, sim::orders::Deploy{seat.x, seat.y}});
                } else if (!turret) {
                    out.push_back(
                        sim::Order{unit.id, sim::orders::GuardAt{sim::Fixed::from_int(seat.x),
                                                                 sim::Fixed::from_int(seat.y)}});
                }
            }
            continue; // ordered, once; the default posts below never override a hold
        }
        const WaveState* wave = wave_of(owner);
        if (owner.what == Owner::What::Group && wave == nullptr) { // G170: at home, told once
            std::vector<Member>& members = groups_.at(owner.index).members;
            const auto member = std::find_if(members.begin(), members.end(),
                                             [&](const Member& m) { return m.id == unit.id; });
            if (!member->posted) {
                member->posted = true;
                out.push_back(sim::Order{unit.id, sim::orders::GuardAt{member->x, member->y}});
            }
            continue;
        }
        if (wave != nullptr && held_back(owner, unit.id)) {
            continue; // held until its moment
        }
        std::optional<Errand> errand;
        if (wave != nullptr) {
            errand = errand_from(*wave, unit.id);
        } else if (const Errand* kept = errand_of(unit.id); kept != nullptr && owner.reserve()) {
            errand = *kept;
        }
        if (errand.has_value()) {
            if (errand->to_enemy) {
                EngageOpts opts;
                opts.search = observation.fog;
                opts.search_x = last_base_x_;
                opts.search_y = last_base_y_;
                if (const std::optional<sim::Order> order = engage_order(observation, unit, opts)) {
                    out.push_back(*order);
                }
            } else if (!already_ordered(unit.id)) {
                ordered_.push_back(unit.id.value);
                out.push_back(sim::Order{unit.id, sim::orders::GuardAt{errand->x, errand->y}});
            }
        } else if (unit.kind == sim::UnitKind::Turret) {
            out.push_back(sim::Order{unit.id, sim::orders::GuardAt{sim::Fixed::from_int(unit.x),
                                                                   sim::Fixed::from_int(unit.y)}});
        } else if (is_combatant(unit.kind)) {
            // Not in any wave: it defends the tile it opened on.
            std::int32_t hx = unit.x;
            std::int32_t hy = unit.y;
            for (const Home& home : homes_) {
                if (home.unit == unit.id) {
                    hx = home.x;
                    hy = home.y;
                }
            }
            if (observation.fog) {
                // G88: a guard answers what is known to be at its post. A Seen enemy (a radar's,
                // or one that has just hurt us) is attacked; a remembered one is gone toward; when
                // nothing within reach is known, a guard that went out goes home again.
                EngageOpts opts;
                opts.near_x = hx;
                opts.near_y = hy;
                opts.near_r = kDefendTiles;
                if (const std::optional<sim::Order> order = engage_order(observation, unit, opts)) {
                    out.push_back(*order);
                    if (!contains_raw(responding_, unit.id.value)) {
                        responding_.push_back(unit.id.value);
                    }
                    continue;
                }
                if (contains_raw(responding_, unit.id.value)) {
                    std::erase(responding_, unit.id.value);
                    std::erase(ordered_, unit.id.value); // so the post below is given again
                }
            }
            if (already_ordered(unit.id)) {
                continue;
            }
            ordered_.push_back(unit.id.value);
            out.push_back(sim::Order{
                unit.id, sim::orders::GuardAt{sim::Fixed::from_int(hx), sim::Fixed::from_int(hy)}});
        }
    }
    if (trace_ != nullptr) {
        trace_things(observation);
    }
}

void ScriptedCommander::note_base(const sim::Observation& observation) {
    if (!observation.fog) {
        return;
    }
    for (const sim::UnitView& known : sim::known_enemies(observation)) {
        if (is_base_kind(known.kind) && known.hp != 0) {
            last_base_x_ = known.x;
            last_base_y_ = known.y;
        }
    }
}

/// Whether the scout's job may not be given to `unit`: it takes reserve units only (G170), and of
/// those not one still in the field on an order it was left with.
bool ScriptedCommander::on_mission(sim::UnitId unit) const {
    const Owner owner = owner_of(unit);
    if (owner.reserve()) {
        const Errand* errand = errand_of(unit);
        return errand != nullptr && errand->sent;
    }
    // A plan with no task group, in a battle never reloaded, gives the orders it always gave: there
    // a unit that waits for its wave may still be lent to the scouting.
    const bool as_before = groups_.empty() && version_ == 1;
    return !(as_before && owner.what == Owner::What::Wave && held_back(owner, unit));
}

namespace {

int area_of(int tile_x, int tile_y) {
    const int ax = std::clamp(tile_x / ScriptedCommander::kScoutAreaTiles, 0,
                              ScriptedCommander::kScoutGrid - 1);
    const int ay = std::clamp(tile_y / ScriptedCommander::kScoutAreaTiles, 0,
                              ScriptedCommander::kScoutGrid - 1);
    return ay * ScriptedCommander::kScoutGrid + ax;
}

int area_centre(int index, bool y_axis) {
    const int cell
        = y_axis ? index / ScriptedCommander::kScoutGrid : index % ScriptedCommander::kScoutGrid;
    return cell * ScriptedCommander::kScoutAreaTiles + ScriptedCommander::kScoutAreaTiles / 2;
}

} // namespace

int ScriptedCommander::best_area(const sim::Observation& observation,
                                 const sim::UnitView& scout) const {
    constexpr int kAreas = kScoutGrid * kScoutGrid;
    const std::size_t count = std::min(observation.enemy.size(), observation.sightings.size());
    int best = -1;
    int best_score = 0;
    for (int a = 0; a < kAreas; ++a) {
        const std::int64_t looked = covered_.at(static_cast<std::size_t>(a));
        // A stale sighting in this area that nobody has looked at since it was made.
        bool stale_here = false;
        for (std::size_t i = 0; i < count && !stale_here; ++i) {
            const sim::Sighting& sighting = observation.sightings.at(i);
            if (sighting.sight == sim::Sight::Stale && i < observation.remembered.size()
                && area_of(observation.remembered.at(i).x, observation.remembered.at(i).y) == a
                && looked < static_cast<std::int64_t>(sighting.last_seen)) {
                stale_here = true;
            }
        }
        const bool unscouted = static_cast<std::int64_t>(observation.tick) - looked > kRescoutTicks;
        if (!unscouted && !stale_here) {
            continue;
        }
        const int cx = area_centre(a, false);
        const int cy = area_centre(a, true);
        if (observation.terrain.has_value() && !sim::tile_passable(*observation.terrain, cx, cy)) {
            continue;
        }
        const int ax = a % kScoutGrid;
        const int ay = a / kScoutGrid;
        const bool rim = ax == 0 || ay == 0 || ax == kScoutGrid - 1 || ay == kScoutGrid - 1;
        const int score = std::abs(cx - scout.x) + std::abs(cy - scout.y) + (rim ? kEdgePenalty : 0)
                          - (stale_here ? kStaleSightBonus : 0);
        if (best < 0 || score < best_score) { // strict: ties keep the lowest area
            best = a;
            best_score = score;
        }
    }
    return best;
}

sim::UnitId ScriptedCommander::think_scout(const sim::Observation& observation,
                                           std::vector<sim::Order>& out) {
    if (!observation.fog) {
        return sim::UnitId{}; // the model is off: nothing here exists
    }
    constexpr int kAreas = kScoutGrid * kScoutGrid;
    if (covered_.empty()) {
        covered_.assign(static_cast<std::size_t>(kAreas),
                        -static_cast<std::int64_t>(kRescoutTicks) - 1);
    }
    // What our own radars reach now: those areas' centres are looked at.
    for (const sim::UnitView& own : observation.own) {
        const int radius = sim::sight_radius_tiles(own.kind);
        if (own.hp == 0 || radius == 0) {
            continue;
        }
        for (int a = 0; a < kAreas; ++a) {
            const std::int64_t dx = static_cast<std::int64_t>(area_centre(a, false)) - own.x;
            const std::int64_t dy = static_cast<std::int64_t>(area_centre(a, true)) - own.y;
            if (dx * dx + dy * dy <= static_cast<std::int64_t>(radius) * radius) {
                covered_.at(static_cast<std::size_t>(a)) = observation.tick;
            }
        }
    }
    if (any_seen(observation)) {
        // FOUND something: the scout is a unit like the rest again. Let it be given its post (an
        // unwaved combatant goes home once more), and the whole army reads the same sighting.
        if (scout_.value != 0) {
            std::erase(ordered_, scout_.value);
        }
        scout_ = sim::UnitId{};
        scout_goal_ = -1;
        return sim::UnitId{};
    }
    // The cheapest fast combatant with no errand; the one already out keeps the job while it holds.
    const sim::UnitView* pick = nullptr;
    for (const sim::UnitView& own : observation.own) {
        if (own.hp == 0 || !is_combatant(own.kind) || sim::is_turret(own.kind)
            || sim::spec_of(own.kind).max_speed.raw <= sim::kTankSpeedRaw || on_mission(own.id)
            || sim::posture_governs(own.kind, own.posture)) { // G124: its stance is its errand
            continue;
        }
        if (pick == nullptr || sim::spec_of(own.kind).cost() < sim::spec_of(pick->kind).cost()) {
            pick = &own; // strict: ties keep the lowest id
        }
    }
    if (pick == nullptr) {
        scout_ = sim::UnitId{};
        scout_goal_ = -1;
        return sim::UnitId{};
    }
    if (pick->id != scout_) {
        scout_ = pick->id;
        scout_goal_ = -1;
    }
    // Arrived (idle again) or refused by the sim: the goal's area has been looked at, or tried.
    if (scout_goal_ >= 0 && pick->idle && observation.tick > goal_tick_) {
        covered_.at(static_cast<std::size_t>(scout_goal_)) = observation.tick;
    }
    const int best = best_area(observation, *pick);
    if (best >= 0 && best != scout_goal_) {
        scout_goal_ = best;
        goal_tick_ = observation.tick;
        out.push_back(sim::Order{
            pick->id, sim::orders::MoveTo{sim::Fixed::from_int(area_centre(best, false)),
                                          sim::Fixed::from_int(area_centre(best, true))}});
    } else if (best < 0) {
        scout_goal_ = -1; // everything looked at lately: it stands where it is
    }
    return scout_;
}

void ScriptedCommander::think(const sim::Observation& observation, std::vector<sim::Order>& out) {
    if (!thinks_at(observation.tick)) {
        return;
    }
    if (scripted_) {
        think_scripted(observation, out);
        return;
    }
    const sim::UnitId scout = think_scout(observation, out);
    note_wounds(observation);
    for (const sim::UnitView& unit : observation.own) {
        if (scout.value != 0 && unit.id == scout) {
            continue;
        }
        if (sim::posture_governs(unit.kind, unit.posture)) {
            continue; // G124: its stance moves it; this commander has no order for it
        }
        if (observation.fog && think_search(observation, unit, out)) {
            continue; // G94: it is out looking for whoever hurt it
        }
        if (unit.kind == sim::UnitKind::Turret) {
            out.push_back(sim::Order{unit.id, sim::orders::GuardAt{sim::Fixed::from_int(unit.x),
                                                                   sim::Fixed::from_int(unit.y)}});
        } else if (is_combatant(unit.kind)) {
            // Every combatant is ordered to attack the nearest enemy. The sim's attack stance is
            // what makes the roles differ: a unit closes only until its OWN weapon range reaches
            // the target and then holds, so the mortar bike (range 14) stands off where a tank (12)
            // would still be walking, and the rocket tank closes with the tanks. The bike then
            // moves between its shots (the sim's doing, not this order's). No state needed.
            if (const std::optional<sim::Order> order = engage_order(observation, unit)) {
                out.push_back(*order);
            }
        }
    }
}

// ---- G94: WHERE IS THAT COMING FROM
// ------------------------------------------------------------------------------- The state is
// per unit and lives here, in the commander, built from what `Observation` shows: a unit's hp one
// think to the next (a drop is a wound), and the enemy memory the side holds (who it last reached
// since the previous think, and where it was). Fog only: `note_wounds` and `think_search` do
// nothing, and keep nothing, with the model off.

namespace {

int cheb(int ax, int ay, int bx, int by) { return std::max(std::abs(ax - bx), std::abs(ay - by)); }

bool is_searcher(const sim::UnitView& unit) {
    return unit.hp != 0 && is_combatant(unit.kind) && !sim::is_turret(unit.kind);
}

} // namespace

void ScriptedCommander::note_wounds(const sim::Observation& observation) {
    if (!observation.fog) {
        return;
    }
    const sim::Tick since
        = observation.tick > period_ticks_ ? observation.tick - period_ticks_ : sim::Tick{0};
    std::vector<SearchMemo> next;
    next.reserve(observation.own.size());
    for (const sim::UnitView& unit : observation.own) { // id order, so `next` stays in id order
        if (!is_searcher(unit)) {
            continue;
        }
        SearchMemo memo;
        if (const auto it
            = std::find_if(memos_.begin(), memos_.end(),
                           [&](const SearchMemo& m) { return m.id == unit.id.value; });
            it != memos_.end()) {
            memo = *it;
        } else {
            memo.id = unit.id.value;
            memo.hp = unit.hp;
        }
        if (unit.hp < memo.hp) {
            // Hurt since the last think. By whom: the enemy this side reached since then (a radar
            // sighting or the reveal of a hit), the nearest to it, ties the lowest id; where it
            // stood is where the shot came from. None known: from where it stands.
            memo.wounded = true;
            memo.wound_tick = observation.tick;
            memo.wound_x = unit.x;
            memo.wound_y = unit.y;
            memo.shooter = 0;
            const std::size_t count
                = std::min({observation.enemy.size(), observation.sightings.size(),
                            observation.remembered.size()});
            std::int64_t best_d2 = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const sim::Sighting& sighting = observation.sightings.at(i);
                if (sighting.sight == sim::Sight::Unseen || sighting.last_seen <= since) {
                    continue;
                }
                const sim::UnitView& at = sighting.sight == sim::Sight::Seen
                                              ? observation.enemy.at(i)
                                              : observation.remembered.at(i);
                const std::int64_t dx = static_cast<std::int64_t>(at.x) - unit.x;
                const std::int64_t dy = static_cast<std::int64_t>(at.y) - unit.y;
                if (memo.shooter == 0 || dx * dx + dy * dy < best_d2) {
                    memo.shooter = observation.enemy.at(i).id.value;
                    memo.wound_x = at.x;
                    memo.wound_y = at.y;
                    best_d2 = dx * dx + dy * dy;
                }
            }
        }
        memo.hp = unit.hp;
        next.push_back(memo);
    }
    memos_ = std::move(next); // a unit that died or left is forgotten
}

void ScriptedCommander::end_search(SearchMemo& memo, const sim::Observation& observation,
                                   std::string_view why) {
    memo.searching = false;
    memo.leg = -1;
    // Its post is given again (a hold, a GuardAt, home): the search took the unit off it.
    std::erase(ordered_, memo.id);
    if (HoldState* hold = hold_of(sim::UnitId{memo.id}); hold != nullptr) {
        std::erase(hold->ordered, memo.id);
    }
    if (const Owner owner = owner_of(sim::UnitId{memo.id}); owner.what == Owner::What::Group) {
        for (Member& member : groups_.at(owner.index).members) {
            member.posted = member.posted && member.id.value != memo.id;
        }
    }
    if (trace_ != nullptr) {
        trace_at(observation.tick) << "unit " << memo.id << " search_nearby: " << why << '\n';
    }
}

bool ScriptedCommander::think_search(const sim::Observation& observation, const sim::UnitView& unit,
                                     std::vector<sim::Order>& out) {
    const auto found = std::find_if(memos_.begin(), memos_.end(),
                                    [&](const SearchMemo& m) { return m.id == unit.id.value; });
    if (found == memos_.end()) {
        return false;
    }
    SearchMemo& memo = *found;
    const sim::Tick now = observation.tick;
    const bool sighted = any_seen(observation);
    const auto start = [&](int cx, int cy) {
        memo.searching = true;
        memo.wounded = false; // answered
        memo.cx = cx;
        memo.cy = cy;
        memo.start = now;
        memo.leg = -1;
        memo.leg_tick = now;
        if (trace_ != nullptr) {
            trace_at(now) << "unit " << memo.id
                          << " search_nearby: nothing sighted, sweeping from (" << cx << ',' << cy
                          << ")\n";
        }
    };
    if (memo.searching) {
        if (sighted) {
            end_search(memo, observation, "ended, an enemy is sighted");
            return false; // the unit is a unit like the rest again: this very think
        }
        if (now - memo.start >= kSearchTicks) {
            end_search(memo, observation, "ended, out of time");
            return false;
        }
        if (memo.wounded) {
            if (cheb(memo.wound_x, memo.wound_y, memo.cx, memo.cy) > kSearchNewTiles) {
                end_search(memo, observation, "ended, hurt somewhere new");
                start(memo.wound_x, memo.wound_y);
            } else {
                memo.wounded = false; // the same place: it is already looking there
            }
        }
    } else {
        if (!memo.wounded || sighted || now - memo.wound_tick > kSearchWoundTicks) {
            return false;
        }
        if (memo.shooter != 0
            && std::none_of(observation.enemy.begin(), observation.enemy.end(),
                            [&](const sim::UnitView& e) { return e.id.value == memo.shooter; })) {
            return false; // the one that hurt it is dead: there is nobody to find
        }
        start(memo.wound_x, memo.wound_y);
    }
    // Still driving to the current leg: leave it alone until it arrives, is refused, or its time
    // is up. (Arrival is read from where the unit is -- within two tiles of the goal, the sim's own
    // stop radius being one -- so the next leg goes out before the sim ends this one (G145: a
    // MoveTo that has arrived goes idle); and "stopped" from its velocity, twice running.)
    if (memo.leg >= 0) {
        const std::int64_t gx = (static_cast<std::int64_t>(memo.tx) << 16) - unit.raw_x;
        const std::int64_t gy = (static_cast<std::int64_t>(memo.ty) << 16) - unit.raw_y;
        const std::int64_t reach = static_cast<std::int64_t>(kSearchArriveTiles) << 16;
        const bool arrived = gx * gx + gy * gy <= reach * reach;
        memo.still = unit.raw_vx == 0 && unit.raw_vy == 0 ? memo.still + 1 : 0;
        const bool done = arrived || memo.still >= 2 || (unit.idle && now > memo.leg_tick)
                          || now - memo.leg_tick >= kSearchLegTicks;
        if (!done) {
            return true;
        }
    }
    memo.still = 0;
    constexpr int kMapTiles = kScoutGrid * kScoutAreaTiles;
    constexpr std::array<std::pair<int, int>, kSearchSlots> kSlots{
        {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};
    while (true) {
        if (++memo.leg >= kSearchLegs) {
            end_search(memo, observation, "swept every ring, nothing found");
            return false;
        }
        int x = memo.cx;
        int y = memo.cy;
        if (memo.leg > 0) {
            const int k = memo.leg - 1;
            const int ring = k / kSearchSlots + 1;
            const auto& [ox, oy] = kSlots.at(static_cast<std::size_t>(k % kSearchSlots));
            x += ox * ring * kSearchRingTiles;
            y += oy * ring * kSearchRingTiles;
        }
        x = std::clamp(x, 1, kMapTiles - 2);
        y = std::clamp(y, 1, kMapTiles - 2);
        if (observation.terrain.has_value() && !sim::tile_passable(*observation.terrain, x, y)) {
            continue; // a rock or a wall: the next point of the ring
        }
        if (memo.leg == 0 && cheb(unit.x, unit.y, x, y) <= 2) {
            continue; // already at the place it was hurt from
        }
        memo.leg_tick = now;
        memo.tx = x;
        memo.ty = y;
        out.push_back(sim::Order{
            unit.id, sim::orders::MoveTo{sim::Fixed::from_int(x), sim::Fixed::from_int(y)}});
        if (trace_ != nullptr) {
            trace_at(now) << "unit " << memo.id << " search_nearby: leg " << memo.leg << " of "
                          << kSearchLegs - 1 << " to (" << x << ',' << y << ")\n";
        }
        return true;
    }
}

// ---- G90: WHY NOTHING HAPPENED
// ------------------------------------------------------------------- One plain line per script
// thing per think, in the order the script wrote them: waves, holds, the economy. Every reason
// below was STORED by the code that made the decision (`think_scripted`, `think_economy`); nothing
// here looks at the world and works a reason out for itself.

std::ostream& ScriptedCommander::trace_at(sim::Tick tick) const {
    return *trace_ << '[' << tick << "] ";
}

void ScriptedCommander::trace_note(sim::Tick tick, std::string_view text) const {
    if (trace_ != nullptr) {
        trace_at(tick) << text << '\n';
    }
}

std::string ScriptedCommander::wave_line(WaveState& wave, const sim::Observation& observation) {
    const sim::Tick now = observation.tick;
    std::string line = "wave \"" + wave.name + "\"";
    if (wave.after >= 0) {
        line += " after \"" + wave.after_name + "\"";
    }
    for (const sim::WhenCause& cause : sim::kWhenCauses) {
        if (wave.when == cause.when) {
            line += "  when " + std::string(cause.name);
        }
    }
    if (!wave.sent) {
        const std::string to_go
            = std::to_string(wave.due_tick > now ? wave.due_tick - now : sim::Tick{0}) + " to go";
        const std::string at_now = " (tick " + std::to_string(now) + ")";
        switch (wave.why) {
        case WaveState::Why::At:
            return line + " at " + std::to_string(wave.at) + "  waiting (tick "
                   + std::to_string(now) + ", " + to_go + ")";
        case WaveState::Why::AfterNotStarted:
            return line + "  blocked: that wave has not started";
        case WaveState::Why::AfterDelay:
            return line + "  waiting: that wave was sent, delay " + std::to_string(wave.delay)
                   + " ends at tick " + std::to_string(wave.due_tick) + " (tick "
                   + std::to_string(now) + ", " + to_go + ")";
        case WaveState::Why::NoUnits:
            if (wave.group >= 0) {
                return line + "  due but held back: task group \"" + wave.who + "\" has nobody yet";
            }
            return line + "  due but held back: no unit of its kinds is built and claimed yet";
        case WaveState::Why::SeenNothing:
            return line + "  waiting (nothing sighted, tick " + std::to_string(now) + ")";
        case WaveState::Why::SeenRemembered:
            return line + "  waiting (nothing sighted, only remembered, tick " + std::to_string(now)
                   + ")";
        case WaveState::Why::SeenCooldown:
            return line + "  waiting (sighted, cooldown ends at tick "
                   + std::to_string(wave.due_tick) + ", tick " + std::to_string(now) + ")";
        case WaveState::Why::NotCounted:
            return line + "  waiting: " + std::string(not_counted(wave.when)) + at_now;
        case WaveState::Why::LostNobodySent:
            return line + "  blocked: that wave went with no unit, so it cannot be lost";
        case WaveState::Why::LostAlive:
            return line + "  waiting: " + std::to_string(wave.lost_alive) + " of its unit(s) live"
                   + at_now;
        case WaveState::Why::LostBefore:
            return line + "  waiting: that wave was lost before this script was loaded" + at_now;
        case WaveState::Why::PlanWave:
            return line + "  waiting: a wave has not been sent" + at_now;
        case WaveState::Why::PlanHold:
            return line + "  waiting: a hold is not standing" + at_now;
        case WaveState::Why::PlanMoving:
            return line + "  waiting: a unit the plan sent is still moving" + at_now;
        case WaveState::Why::None:
            break;
        }
        return line + "  not yet considered";
    }
    std::size_t alive = 0;
    for (const sim::UnitId id : wave.ids) {
        alive += is_alive_own(observation, id) ? 1 : 0;
    }
    if (!wave.told_sent) {
        wave.told_sent = true;
        const bool group = wave.group >= 0; // G170: one with `every` says so at every sending
        line += "  sent at tick " + std::to_string(group ? wave.went_tick : wave.sent_tick)
                + " to \"" + wave.to + "\" with " + std::to_string(alive) + " unit(s)"
                + (wave.caused() ? ", once" : "");
        if (group) {
            line += ": " + wave.who + " goes, " + std::to_string(wave.went) + " of "
                    + std::to_string(wave.asked);
        }
        return line + (wave.because.empty() ? "" : ": " + wave.because);
    }
    if (!wave.told_dead && !wave.ids.empty() && alive == 0 && wave.every == 0) {
        wave.told_dead = true;
        return line + "  sent at tick " + std::to_string(wave.sent_tick)
               + ", all its units are dead";
    }
    return {}; // said already, once
}

std::string ScriptedCommander::hold_line(HoldState& hold, const sim::Observation& observation) {
    const std::string line = "hold \"" + hold.at + "\"";
    if (!hold.point_found) {
        return line + "  refused: no point of that name in [script.points]";
    }
    if (!hold_active(hold)) {
        return line + "  blocked: waits for wave \"" + hold.from + "\", which has not been sent";
    }
    if (!hold.sent_now.empty()) {
        return line + "  sent (" + hold.sent_now + ")";
    }
    std::size_t filled = 0;
    for (const sim::UnitId id : hold.ids) {
        filled += id.value != 0 && is_alive_own(observation, id) ? 1 : 0;
    }
    const std::string of = std::to_string(filled) + " of " + std::to_string(hold.ids.size());
    if (filled < hold.ids.size()) {
        hold.told_full = false;
        return line + "  waiting for units: " + of
               + " slots filled (a free unit of the slot's kind, "
                 "taken by no wave)";
    }
    if (!hold.told_full) {
        hold.told_full = true;
        return line + "  holding: " + of + " slots filled";
    }
    return {};
}

/// G170: on change only, so a group that waits an hour for a tank says so once.
std::string ScriptedCommander::group_line(GroupState& group) const {
    const auto made = [&](sim::UnitKind kind) {
        return std::find(economy_.build.begin(), economy_.build.end(), kind) != economy_.build.end()
               || std::any_of(maintain_.begin(), maintain_.end(),
                              [&](const sim::ScriptMinimum& line) { return line.kind == kind; });
    };
    std::size_t filled = 0;
    std::string never; // the kinds of empty slots that nothing in the plan will ever make
    std::vector<sim::UnitKind> named;
    for (std::size_t slot = 0; slot < group.kinds.size(); ++slot) {
        const sim::UnitKind kind = group.kinds.at(slot);
        if (group.members.at(slot).id.value != 0) {
            ++filled;
        } else if (!made(kind) && std::find(named.begin(), named.end(), kind) == named.end()) {
            named.push_back(kind);
            never += (never.empty() ? "" : ", ") + std::string(sim::spec_of(kind).name);
        }
    }
    const std::string of = std::to_string(filled) + " of " + std::to_string(group.kinds.size());
    std::string line = "task group \"" + group.name + "\"  ";
    if (group.out >= 0) {
        line += "out with wave \"" + waves_.at(static_cast<std::size_t>(group.out)).name
                + "\": " + of + " live";
    } else if (filled == group.kinds.size()) {
        line += "full: " + of;
    } else if (!never.empty()) {
        line += of + ", and nothing will ever fill it: " + never
                + " is in no build list and no minimum, and none is free";
    } else {
        line += "waiting for units: " + of;
    }
    if (line == group.told) {
        return {};
    }
    group.told = line;
    return line;
}

void ScriptedCommander::trace_economy(const sim::Observation& observation) {
    const auto say = [&](const std::string& text) { trace_at(observation.tick) << text << '\n'; };
    if (!economy_.deploy.empty()) {
        const std::string line = "economy deploy \"" + economy_.deploy + "\"";
        if (!has_site_) {
            say(line + "  refused: no point of that name in [script.points]");
        } else if (deploy_done_) {
            if (!told_deploy_done_) {
                told_deploy_done_ = true;
                say(line + "  done: the recycler is deployed");
            }
        } else if (deploy_gave_up_) {
            say(line + "  gave up after " + std::to_string(deploy_tries_)
                + " tries: the recycler is still on wheels");
        } else if (deploy_tries_ > 0) {
            say(line + "  waiting for the recycler to reach it (asked "
                + std::to_string(deploy_tries_) + " time(s))");
        } else if (!deploy_idle_recycler_) {
            say(line + "  waiting: no idle recycler to send");
        } else {
            say(line + "  waiting");
        }
    }
    if (economy_.mine) {
        const std::string line = "economy mine";
        if (mine_idle_ == 0) {
            say(line + "  waiting: no idle scavenger");
        } else {
            say(line + "  active: " + std::to_string(mine_sent_) + " of "
                + std::to_string(mine_idle_) + " idle scavenger(s) sent to a pool"
                + (mine_sent_ < mine_idle_ ? " (no free pool for the rest)" : ""));
        }
    }
    trace_maintain(observation);
    if (!economy_.build.empty() && build_capped_) {
        // G132: said ONCE per crossing (the flag is cleared the first think below the cap), not
        // once per think: the ordinary status line is silent while the side is full.
        if (!told_capped_) {
            told_capped_ = true;
            say("economy build  side at its unit cap (" + std::to_string(sim::kMaxSideUnits)
                + "); not building");
        }
    } else if (!economy_.build.empty()) {
        told_capped_ = false;
        const std::string line = "economy build";
        if (build_ordered_) {
            say(line + "  ordered " + std::string(sim::spec_of(build_kind_).name));
        } else if (build_withheld_) {
            say(line + "  waiting: the minimums come first");
        } else if (build_no_fit_) {
            say(line + "  waiting: nothing in its list fits the store (capacity "
                + std::to_string(observation.capacity) + ")");
        } else if (build_busy_ > 0) {
            say(line + "  waiting: " + std::to_string(build_busy_)
                + " producer(s) still hold an entry in the queue");
        } else {
            say(line + "  waiting: no producer stands");
        }
    }
}

/// G169: one line when it CHANGES, so a side that waits an hour for a tank says so once; and once
/// for each kind the store cannot hold, until it can.
void ScriptedCommander::trace_maintain(const sim::Observation& observation) {
    if (maintain_.empty()) {
        return;
    }
    const auto say = [&](const std::string& text) { trace_at(observation.tick) << text << '\n'; };
    std::erase_if(told_passed_, [&](std::size_t slot) {
        return std::any_of(maintain_.begin(), maintain_.end(), [&](const sim::ScriptMinimum& line) {
            return slot_of(line) == slot && store_holds(observation, line.kind, line.weapon);
        });
    });
    for (const sim::ScriptMinimum& line : maintain_) {
        if (!store_holds(observation, line.kind, line.weapon)
            && std::find(told_passed_.begin(), told_passed_.end(), slot_of(line))
                   == told_passed_.end()) {
            told_passed_.push_back(slot_of(line));
            say("maintain: " + sim::mounted_name(line.kind, line.weapon) + " passed over: it costs "
                + std::to_string(price_of(line)) + " and the store holds "
                + std::to_string(observation.capacity));
        }
    }
    std::string text = "maintain: " + sim::mounted_name(minimum_.kind, minimum_.weapon) + ' '
                       + std::to_string(minimum_living_) + " of " + std::to_string(minimum_.count)
                       + ", ";
    switch (minimum_why_) {
    case MinimumWhy::Kept:
        text = "maintain: all kept";
        break;
    case MinimumWhy::KeptButPassed:
        text = "maintain: all kept but what the store cannot hold";
        break;
    case MinimumWhy::Capped:
        text += "side at its unit cap (" + std::to_string(sim::kMaxSideUnits) + ")";
        break;
    case MinimumWhy::NoProducer:
        text += "waiting: no producer stands";
        break;
    case MinimumWhy::Scrap:
        text += "waiting for scrap (" + std::to_string(price_of(minimum_)) + ")";
        break;
    case MinimumWhy::Building:
        text += "building";
        break;
    case MinimumWhy::Producer:
        text += "waiting for a producer";
        break;
    }
    if (text != told_minimum_) {
        told_minimum_ = text;
        say(text);
    }
}

void ScriptedCommander::trace_things(const sim::Observation& observation) {
    for (WaveState& wave : waves_) {
        if (const std::string line = wave_line(wave, observation); !line.empty()) {
            trace_at(observation.tick) << line << '\n';
        }
    }
    for (HoldState& hold : holds_) {
        if (const std::string line = hold_line(hold, observation); !line.empty()) {
            trace_at(observation.tick) << line << '\n';
        }
    }
    for (GroupState& group : groups_) {
        if (const std::string line = group_line(group); !line.empty()) {
            trace_at(observation.tick) << line << '\n';
        }
    }
    trace_economy(observation);
    trace_->flush(); // a battle that dies, or an author tailing the file, loses nothing
}

/// G172: whether a held unit stands at `seat` (`kSeatTiles`), a turret with its gun up.
bool ScriptedCommander::at_seat(const sim::UnitView& unit, const sim::HoldSeat& seat) {
    const std::int64_t dx = unit.raw_x - (static_cast<std::int64_t>(seat.x) << sim::Fixed::kShift);
    const std::int64_t dy = unit.raw_y - (static_cast<std::int64_t>(seat.y) << sim::Fixed::kShift);
    constexpr std::int64_t kReach = static_cast<std::int64_t>(kSeatTiles) << sim::Fixed::kShift;
    return (!sim::is_turret(unit.kind) || unit.kind == sim::UnitKind::DeployedTurret)
           && dx * dx + dy * dy <= kReach * kReach;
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
        std::copy_if(hold.ids.begin(), hold.ids.end(), std::back_inserter(out.units),
                     [&](sim::UnitId id) { return is_alive_own(observation, id); });
        for (std::size_t slot = 0; slot < hold.ids.size(); ++slot) {
            const sim::UnitView* unit = own_view(observation, hold.ids.at(slot));
            out.standing += unit != nullptr && at_seat(*unit, hold.seats.at(slot)) ? 1U : 0U;
        }
        result.holds.push_back(std::move(out));
    }
    for (const GroupState& group : groups_) {
        PlanGroup out;
        out.name = group.name;
        out.slots = group.kinds.size();
        out.out = group.out >= 0;
        for (const Member& member : group.members) {
            if (is_alive_own(observation, member.id)) {
                out.units.push_back(member.id);
            }
        }
        result.groups.push_back(std::move(out));
    }
    const Stock stock = stock_of(observation);
    for (const sim::ScriptMinimum& line : maintain_) {
        result.maintain.push_back(
            PlanMinimum{line.kind, stock.living.at(slot_of(line)), line.count, line.weapon});
    }
    result.reserve = static_cast<std::size_t>(std::count_if(
        observation.own.begin(), observation.own.end(), [&](const sim::UnitView& unit) {
            return unit.hp != 0 && sim::is_commandable(unit.kind) && owner_of(unit.id).reserve();
        }));
    for (const WaveState& wave : waves_) {
        PlanWave out;
        out.who = wave.who;
        out.why = wave.because;
        out.name = wave.name;
        out.sent = wave.sent;
        out.after = wave.after < 0 ? std::string{} : wave.after_name;
        out.to = wave.to;
        out.built = wave.built;
        if (wave.caused()) {
            if (wave.sent) {
                out.due = wave.sent_tick; // a cause has no tick until it came
            }
        } else if (wave.after < 0) {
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
        if (wave.group >= 0 && !wave.sent) {
            out.units = result.groups.at(static_cast<std::size_t>(wave.group)).units.size();
        }
        result.waves.push_back(std::move(out));
    }
    return result;
}

ScriptedCommander::PlanEvents
ScriptedCommander::plan_events(const sim::Observation& observation) const {
    PlanEvents events;
    for (const WaveState& wave : waves_) {
        if (!wave.sent || wave.retired) {
            continue;
        }
        ++events.sent;
        const std::vector<sim::UnitId>& ids = wave.sent_ids();
        const bool lost = !ids.empty() && std::none_of(ids.begin(), ids.end(), [&](sim::UnitId id) {
            return is_alive_own(observation, id);
        });
        events.lost += lost ? 1U : 0U;
    }
    events.done = scripted_ && plan_lack_ == WaveState::Why::None;
    return events;
}

} // namespace protekt::ai

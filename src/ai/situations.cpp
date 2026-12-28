#include "protekt/ai/situations.hpp"

#include <algorithm>
#include <vector>

#include "protekt/sim/sight.hpp"
#include "protekt/sim/spec.hpp"

namespace protekt::ai {

namespace {

/// The enemy units this side sees now, where they stand.
std::vector<sim::UnitView> seen_enemies(const sim::Observation& observation) {
    std::vector<sim::UnitView> seen;
    for (std::size_t i = 0; i < observation.enemy.size(); ++i) {
        const sim::UnitView& unit = observation.enemy.at(i);
        const bool in_sight = !observation.fog
                              || (i < observation.sightings.size()
                                  && observation.sightings.at(i).sight == sim::Sight::Seen);
        if (in_sight && unit.hp != 0) {
            seen.push_back(unit);
        }
    }
    return seen;
}

/// The tiles this side's base stands on: its deployed recyclers', or `base` while it has none.
std::vector<sim::BaseTile> bases_of(const sim::Observation& observation,
                                    std::optional<sim::BaseTile> base) {
    std::vector<sim::BaseTile> tiles;
    for (const sim::UnitView& unit : observation.own) {
        if (unit.kind == sim::UnitKind::DeployedRecycler && unit.hp != 0) {
            tiles.push_back(sim::BaseTile{unit.x, unit.y});
        }
    }
    if (tiles.empty() && base.has_value()) {
        tiles.push_back(*base);
    }
    return tiles;
}

bool economy_ready(const sim::Observation& observation, const Thresholds& thresholds) {
    const auto dug_in = [&](const sim::UnitView& unit) {
        return unit.kind == sim::UnitKind::DeployedScavenger && unit.hp != 0
               && std::any_of(observation.pools.begin(), observation.pools.end(),
                              [&](const sim::Pool& pool) {
                                  return pool.tile_x == unit.x && pool.tile_y == unit.y;
                              });
    };
    return !bases_of(observation, std::nullopt).empty()
           && std::count_if(observation.own.begin(), observation.own.end(), dug_in)
                  >= thresholds.scavengers;
}

bool army_ready(const sim::Observation& observation, const ScriptedCommander& commander,
                const ScriptedCommander::Plan& plan, const Thresholds& thresholds) {
    const auto to_send = [&](const sim::UnitView& unit) {
        if (unit.hp == 0 || !sim::is_armed(unit.kind)
            || sim::spec_of(unit.kind).max_speed.raw <= 0) {
            return false;
        }
        const ScriptedCommander::Owner owner = commander.owner_of(unit.id);
        return owner.reserve()
               || (owner.what == ScriptedCommander::Owner::What::Group
                   && !plan.groups.at(owner.index).out);
    };
    return std::count_if(observation.own.begin(), observation.own.end(), to_send)
           >= thresholds.army;
}

bool defences_ready(const ScriptedCommander::Plan& plan) {
    return !plan.holds.empty()
           && std::all_of(
               plan.holds.begin(), plan.holds.end(),
               [](const ScriptedCommander::PlanHold& hold) { return hold.standing == hold.slots; });
}

bool base_threatened(const std::vector<sim::UnitView>& seen,
                     const std::vector<sim::BaseTile>& bases, const Thresholds& thresholds) {
    return std::any_of(bases.begin(), bases.end(), [&](const sim::BaseTile& base) {
        const auto near = [&](const sim::UnitView& unit) {
            const std::int64_t dx = static_cast<std::int64_t>(unit.x) - base.x;
            const std::int64_t dy = static_cast<std::int64_t>(unit.y) - base.y;
            const std::int64_t radius = thresholds.base_radius;
            return sim::is_armed(unit.kind) && dx * dx + dy * dy <= radius * radius;
        };
        return std::count_if(seen.begin(), seen.end(), near) >= thresholds.base_threatened;
    });
}

bool harvester_sighted(const std::vector<sim::UnitView>& seen, const Thresholds& thresholds) {
    return std::count_if(seen.begin(), seen.end(),
                         [](const sim::UnitView& unit) {
                             return sim::asset_kind(unit.kind) == sim::UnitKind::Scavenger;
                         })
           >= thresholds.harvester_sighted;
}

} // namespace

bool Situations::holds(sim::Fact fact) const noexcept {
    for (std::size_t i = 0; i < flags.size(); ++i) {
        if (sim::kSituations.at(i).when == fact) {
            return flags.at(i);
        }
    }
    return false;
}

Situations situations(const sim::Observation& observation, const ScriptedCommander& commander,
                      const Thresholds& thresholds, std::optional<sim::BaseTile> base) {
    const ScriptedCommander::Plan plan = commander.plan(observation);
    const std::vector<sim::UnitView> seen = seen_enemies(observation);
    const auto is_so = [&](sim::Fact fact) {
        switch (fact) {
        case sim::Fact::EconomyReady:
            return economy_ready(observation, thresholds);
        case sim::Fact::ArmyReady:
            return army_ready(observation, commander, plan, thresholds);
        case sim::Fact::DefencesReady:
            return defences_ready(plan);
        case sim::Fact::ScrapShort:
            return observation.ore < thresholds.keep_scrap;
        case sim::Fact::BaseThreatened:
            return base_threatened(seen, bases_of(observation, base), thresholds);
        case sim::Fact::HarvesterSighted:
            return harvester_sighted(seen, thresholds);
        default:
            return false; // an event: it is no row of `kSituations`
        }
    };
    Situations now;
    for (std::size_t i = 0; i < now.flags.size(); ++i) {
        now.flags.at(i) = is_so(sim::kSituations.at(i).when);
    }
    return now;
}

} // namespace protekt::ai

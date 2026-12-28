#include "protekt/ai/manager.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <utility>

#include "protekt/sim/sight.hpp"

namespace protekt::ai {

namespace {

std::size_t row_of(sim::Fact fact) {
    return static_cast<std::size_t>(
        std::find_if(sim::kFacts.begin(), sim::kFacts.end(),
                     [fact](const sim::FactRow& row) { return row.when == fact; })
        - sim::kFacts.begin());
}

std::vector<sim::UnitId> ids_in_sight(const sim::Observation& observation) {
    std::vector<sim::UnitId> ids;
    for (const sim::UnitView& unit : seen_enemies(observation)) {
        ids.push_back(unit.id);
    }
    return ids;
}

/// What the trace says of a change.
std::string change_line(const std::string& from, const Decision& decision, sim::Tick after) {
    if (!decision.rule.has_value()) {
        return "manager: " + decision.to + " (start)";
    }
    const std::string_view event = sim::kFacts.at(row_of(decision.rule->event)).name;
    return "manager: " + from + " -> " + decision.to + " (" + std::string(event) + "), after "
           + std::to_string(after) + " ticks";
}

} // namespace

bool Doctrine::names(std::string_view state) const {
    return start == state || fallback == state
           || std::any_of(rules.begin(), rules.end(),
                          [state](const DoctrineRule& rule) { return rule.state == state; });
}

Manager::Manager(Doctrine doctrine, const Thresholds& thresholds, std::optional<sim::BaseTile> base)
    : doctrine_(std::move(doctrine)), thresholds_(thresholds), base_(base) {}

Decision Manager::decide(const sim::Observation& observation, const ScriptedCommander& commander) {
    if (!commander.thinks_at(observation.tick)) {
        return {};
    }
    const Situations now = situations(observation, commander, thresholds_, base_);
    if (state_.empty()) {
        return enter(Decision{doctrine_.start, std::nullopt}, observation, commander, now);
    }
    look(observation, commander, now);
    if (observation.tick - entered_ < doctrine_.dwell) {
        return {};
    }
    const auto rule = std::find_if(
        doctrine_.rules.begin(), doctrine_.rules.end(), [this](const DoctrineRule& line) {
            return line.state != state_ && happened_.at(row_of(line.event));
        });
    return rule == doctrine_.rules.end()
               ? Decision{}
               : enter(Decision{rule->state, *rule}, observation, commander, now);
}

void Manager::look(const sim::Observation& observation, const ScriptedCommander& commander,
                   const Situations& now) {
    const std::vector<sim::UnitId> in_sight = ids_in_sight(observation);
    const auto is_new = [this](sim::UnitId id) {
        return std::find(in_sight_.begin(), in_sight_.end(), id) == in_sight_.end();
    };
    const ScriptedCommander::PlanEvents plan = commander.plan_events(observation);
    for (std::size_t i = 0; i < sim::kFacts.size(); ++i) {
        const sim::FactRow& row = sim::kFacts.at(i);
        bool& happened = happened_.at(i);
        if (row.sort == sim::FactSort::Situation) {
            happened = now.holds(row.when) && (happened || !was_.holds(row.when));
            continue;
        }
        switch (row.when) {
        case sim::Fact::AlienSeen:
            happened = happened || std::any_of(in_sight.begin(), in_sight.end(), is_new);
            break;
        case sim::Fact::WaveSent:
            happened = happened || plan.sent != 0;
            break;
        case sim::Fact::WaveLost:
            happened = happened || plan.lost != 0;
            break;
        case sim::Fact::PlanDone:
            happened = happened || plan.done;
            break;
        default:
            happened = happened || cause_count(observation, row.when).value_or(0) > marks_.at(i);
        }
    }
    was_ = now;
    in_sight_ = in_sight;
}

Decision Manager::enter(Decision decision, const sim::Observation& observation,
                        const ScriptedCommander& commander, const Situations& now) {
    commander.trace_note(observation.tick,
                         change_line(state_, decision, observation.tick - entered_));
    state_ = decision.to;
    entered_ = observation.tick;
    for (std::size_t i = 0; i < sim::kFacts.size(); ++i) {
        const sim::Fact fact = sim::kFacts.at(i).when;
        marks_.at(i) = cause_count(observation, fact).value_or(0);
        // False for an event: `holds` knows situations alone.
        happened_.at(i) = state_ == doctrine_.fallback && now.holds(fact);
    }
    was_ = now;
    in_sight_ = ids_in_sight(observation);
    return decision;
}

} // namespace protekt::ai

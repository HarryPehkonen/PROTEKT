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
std::string change_line(const std::string& from, const ManagerDecision& decision, sim::Tick after) {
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

ManagerDecision Manager::decide(const sim::Observation& observation,
                                const ScriptedCommander& commander) {
    if (!commander.thinks_at(observation.tick)) {
        return {};
    }
    const Situations now = situations(observation, commander, thresholds_, base_);
    ManagerDecision decision;
    if (!now_.started) {
        decision.to = doctrine_.start;
    } else {
        look(observation, commander, now);
        if (observation.tick - now_.entered < doctrine_.dwell) {
            return {};
        }
        const auto rule = std::find_if(
            doctrine_.rules.begin(), doctrine_.rules.end(), [this](const DoctrineRule& line) {
                const std::size_t row = row_of(line.event);
                return line.state != now_.state && now_.happened.at(row) && !now_.refused.at(row);
            });
        if (rule == doctrine_.rules.end()) {
            return {};
        }
        decision = ManagerDecision{rule->state, *rule};
    }
    commander.trace_note(observation.tick, change_line(now_.state.empty() ? "no state" : now_.state,
                                                       decision, observation.tick - now_.entered));
    before_ = now_;
    last_rule_ = decision.rule;
    enter(decision.to, observation, now);
    return decision;
}

void Manager::refused() {
    if (last_rule_.has_value()) {
        now_ = before_;
        now_.refused.at(row_of(last_rule_->event)) = true;
    } else {
        now_.state.clear();
    }
}

void Manager::put_in(const std::string& state, const sim::Observation& observation,
                     const ScriptedCommander& commander) {
    enter(state, observation, situations(observation, commander, thresholds_, base_));
}

void Manager::look(const sim::Observation& observation, const ScriptedCommander& commander,
                   const Situations& now) {
    const std::vector<sim::UnitId> in_sight = ids_in_sight(observation);
    const auto is_new = [this](sim::UnitId id) {
        return std::find(now_.in_sight.begin(), now_.in_sight.end(), id) == now_.in_sight.end();
    };
    const ScriptedCommander::PlanEvents plan = commander.plan_events(observation);
    for (std::size_t i = 0; i < sim::kFacts.size(); ++i) {
        const sim::FactRow& row = sim::kFacts.at(i);
        bool& happened = now_.happened.at(i);
        if (row.sort == sim::FactSort::Situation) {
            happened = now.holds(row.when) && (happened || !now_.was.holds(row.when));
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
            happened
                = happened || cause_count(observation, row.when).value_or(0) > now_.marks.at(i);
        }
    }
    now_.was = now;
    now_.in_sight = in_sight;
}

void Manager::enter(const std::string& state, const sim::Observation& observation,
                    const Situations& now) {
    now_ = Memory{};
    now_.started = true;
    now_.state = state;
    now_.entered = observation.tick;
    for (std::size_t i = 0; i < sim::kFacts.size(); ++i) {
        const sim::Fact fact = sim::kFacts.at(i).when;
        now_.marks.at(i) = cause_count(observation, fact).value_or(0);
        // False for an event: `holds` knows situations alone.
        now_.happened.at(i) = state == doctrine_.fallback && now.holds(fact);
    }
    now_.was = now;
    now_.in_sight = ids_in_sight(observation);
}

} // namespace protekt::ai

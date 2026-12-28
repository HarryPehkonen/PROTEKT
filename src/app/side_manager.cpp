#include "protekt/app/side_manager.hpp"

#include <algorithm>
#include <utility>

#include "protekt/sim/alphabet.hpp"

namespace protekt::app {

namespace {

/// "30_push (wave_sent)": a state, and the event that chose it.
std::string because(const ai::ManagerDecision& decision) {
    std::string_view why = "start";
    if (decision.rule.has_value()) {
        why = std::find_if(sim::kFacts.begin(), sim::kFacts.end(), [&](const sim::FactRow& row) {
                  return row.when == decision.rule->event;
              })->name;
    }
    return decision.to + " (" + std::string(why) + ")";
}

} // namespace

SideManager::SideManager(const ManagedMission& mission, std::size_t people, BattleGround ground)
    : states_(mission.states), people_(people), ground_(std::move(ground)),
      manager_(mission.doctrines.at(people).value_or(ai::Doctrine{}), mission.thresholds.at(people),
               ground_.bases.at(people)) {}

const std::string& SideManager::text_of(std::string_view state) const {
    static const std::string kNone; // which no plan is, so it is refused like any other
    const auto found = std::find_if(states_.begin(), states_.end(),
                                    [state](const StatePlan& plan) { return plan.name == state; });
    return found == states_.end() ? kNone : found->text;
}

ScriptApply SideManager::apply(const std::string& text, const sim::Observation& now,
                               ai::ScriptedCommander& commander) const {
    // A plain `[script]` is the side nobody drives, so the humans' is read from the alien's chair.
    return apply_script_version(text, commander, now, ground_.seed, ground_.width, ground_.height,
                                ground_.layout, &ground_.bases, people_ == 0);
}

SideManager::Turn SideManager::turn(const sim::Observation& now, ai::ScriptedCommander& commander) {
    Turn turn;
    const ai::ManagerDecision decision = manager_.decide(now, commander);
    if (decision.stay()) {
        return turn;
    }
    const std::string& text = text_of(decision.to);
    const ScriptApply applied = apply(text, now, commander);
    if (applied.ok) {
        standing_ = because(decision);
        turn.said = "goes to " + standing_;
        turn.version = ScriptVersion{now.tick, text, people_, decision.to};
        return turn;
    }
    manager_.refused();
    turn.said = "cannot go to " + because(decision) + ": " + applied.error + "; it stays in "
                + standing_ + ", with the plan it has";
    commander.trace_note(now.tick, "manager: " + turn.said);
    return turn;
}

std::string SideManager::follow(const sim::Observation& now, ai::ScriptedCommander& commander,
                                const ScriptVersion* recorded) {
    const ai::ManagerDecision decision = manager_.decide(now, commander);
    const std::string would
        = decision.stay() ? std::string("stays in ") + standing_ : "goes to " + because(decision);
    if (recorded == nullptr) {
        if (decision.stay()) {
            return {};
        }
        manager_.refused();
        ai::ScriptedCommander rehearsal = commander;
        rehearsal.set_trace(nullptr);
        return apply(text_of(decision.to), now, rehearsal).ok
                   ? would + ", and in the record it stays in " + standing_
                   : std::string{};
    }
    const ScriptApply applied = apply(recorded->text, now, commander);
    if (!applied.ok) {
        if (!decision.stay()) {
            manager_.refused();
        }
        return "cannot go to " + recorded->state + " as in the record: " + applied.error;
    }
    if (decision.to == recorded->state) {
        standing_ = because(decision);
        return {};
    }
    manager_.put_in(recorded->state, now, commander);
    standing_ = recorded->state + " (as recorded)";
    return would + ", and in the record it goes to " + recorded->state;
}

} // namespace protekt::app

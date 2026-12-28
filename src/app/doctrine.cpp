#include "protekt/app/doctrine.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <string_view>

#include "protekt/ai/manager.hpp"
#include "protekt/sim/alphabet.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::app {

namespace {

using Rules = std::vector<ai::DoctrineRule>;

/// The event's name, and what makes it so for a side with a doctrine: the table's words, but for
/// the two whose words there are about a wave.
struct Words {
    std::string_view name;
    std::string_view means;
};
[[nodiscard]] Words words_of(sim::Fact event) {
    const auto* const row
        = std::find_if(sim::kFacts.begin(), sim::kFacts.end(),
                       [event](const sim::FactRow& known) { return known.when == event; });
    switch (event) {
    case sim::Fact::AlienSeen:
        return {row->name, "a hostile unit comes into this side's sight"};
    case sim::Fact::WaveLost:
        return {row->name, "every unit a wave of the plan sent is dead"};
    default:
        break;
    }
    // A wave goes once, "the first time"; a doctrine asks again in every state.
    std::string_view means = row->means;
    for (const std::string_view once : {"the first time ", "when "}) {
        if (means.starts_with(once)) {
            means.remove_prefix(once.size());
        }
    }
    return {row->name, means};
}

[[nodiscard]] std::string line_of(const ai::DoctrineRule& rule) {
    return std::string(words_of(rule.event).name) + " -> " + rule.state;
}

[[nodiscard]] Rules::const_iterator rule_for(const Rules& rules, sim::Fact event) {
    return std::find_if(rules.begin(), rules.end(),
                        [event](const ai::DoctrineRule& rule) { return rule.event == event; });
}

/// One state: what it is, the rules that lead to it, and whether none does or none leads on.
[[nodiscard]] std::string state_text(const ai::Doctrine& doctrine, const std::string& state) {
    std::string from;
    bool leads_out = false;
    for (const ai::DoctrineRule& rule : doctrine.rules) {
        if (rule.state == state) {
            from += (from.empty() ? "" : ", ") + std::string(words_of(rule.event).name);
        } else {
            leads_out = true;
        }
    }
    std::string text;
    const auto say = [&text](std::string_view part) {
        text += (text.empty() ? "" : "; ") + std::string(part);
    };
    const bool is_start = state == doctrine.start;
    if (is_start) {
        say("the start");
    }
    if (state == doctrine.fallback) {
        say("the default (a situation already true on arrival counts)");
    }
    if (!from.empty()) {
        say("from " + from);
    } else {
        say(is_start ? "no rule leads to it" : "no rule leads to it, so it is never entered");
    }
    if (!leads_out && (is_start || !from.empty())) {
        say("no rule leads out of it");
    }
    return "    " + state + ": " + text + "\n";
}

/// `attacked` counts every hit on the side and `base_hit` the ones on its buildings, in the same
/// step (`tally_hits` in the sim), so the second never happens without the first.
[[nodiscard]] std::string shadow_warning(const Rules& rules) {
    const auto attacked = rule_for(rules, sim::Fact::Attacked);
    const auto base_hit = rule_for(rules, sim::Fact::BaseHit);
    if (attacked >= base_hit || base_hit == rules.end()) {
        return {};
    }
    const std::string then = attacked->state == base_hit->state
                                 ? line_of(*base_hit) + " never wins"
                                 : line_of(*base_hit) + " can win only in " + attacked->state
                                       + ", where attacked is passed over";
    return "  WARNING: attacked is written above base_hit, and a hit on a building is both: " + then
           + ". Write base_hit first.\n";
}

[[nodiscard]] std::string side_text(std::string_view table, const ai::Doctrine& doctrine,
                                    const std::vector<std::string>& states) {
    std::string text
        = std::format("{}: starts in {}, and stays at least {} ticks ({}.{} s) in a state\n", table,
                      doctrine.start, doctrine.dwell, doctrine.dwell / 30, doctrine.dwell % 30 / 3);
    if (doctrine.rules.empty()) {
        text += "  it has no rules, so it stays there\n";
    } else {
        text
            += "  then the first of these that has happened since the state was entered decides:\n";
    }
    for (std::size_t i = 0; i < doctrine.rules.size(); ++i) {
        const ai::DoctrineRule& rule = doctrine.rules.at(i);
        text
            += std::format("    {}. {}   ({})\n", i + 1, line_of(rule), words_of(rule.event).means);
    }
    text += "  states:\n";
    for (const std::string& state : states) {
        text += state_text(doctrine, state);
    }
    return text + shadow_warning(doctrine.rules);
}

} // namespace

std::string doctrine_text(const Mission& mission) {
    constexpr std::array<std::string_view, 2> kTables{"[doctrine.human]", "[doctrine.alien]"};
    std::string text;
    for (std::size_t side = 0; side < kTables.size(); ++side) {
        if (const std::optional<ai::Doctrine>& doctrine = mission.doctrines.at(side);
            doctrine.has_value()) {
            text += side_text(kTables.at(side), *doctrine, mission.states);
        }
    }
    return text.empty() ? "no doctrine: each side keeps the plan it opens with\n" : text;
}

} // namespace protekt::app

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace protekt::sim {

/// G163: WHO A UNIT SHOOTS FIRST (protekt-plan/SCRIPT-LANGUAGE.md, "Target choice is `nearest`
/// unless a later key says otherwise"), among the enemies it can see and reach: a side's or a
/// group's `target`. It orders the candidates and nothing else -- never who IS one (range, line,
/// sight, a friend in the lane). A named target (an Attack order, the trigger) outranks it. The
/// order itself is `shot_before` (spec.hpp, which knows what a kind carries).
enum class TargetChoice : std::uint8_t {
    Nearest = 0,
    ArmedFirst = 1,
    UnarmedFirst = 2,
};

struct TargetChoiceRow {
    std::string_view name; ///< what a scenario file writes
    TargetChoice choice;
    std::string_view what; ///< one line for the template
};

/// THE CLOSED LIST: the parser, its refusal and the scenario template all read it.
inline constexpr std::array<TargetChoiceRow, 3> kTargetChoices{{
    {"nearest", TargetChoice::Nearest, "the nearest, whatever it is (the default)"},
    {"armed first", TargetChoice::ArmedFirst,
     "the nearest that carries a weapon; with none in reach, the nearest"},
    {"unarmed first", TargetChoice::UnarmedFirst,
     "the nearest that carries no weapon; with none in reach, the nearest"},
}};

/// The choice a file's word names, or empty when it names none.
[[nodiscard]] constexpr std::optional<TargetChoice>
target_choice_named(std::string_view name) noexcept {
    for (const TargetChoiceRow& row : kTargetChoices) {
        if (row.name == name) {
            return row.choice;
        }
    }
    return std::nullopt;
}

} // namespace protekt::sim

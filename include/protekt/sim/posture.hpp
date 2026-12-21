#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace protekt::sim {

/// G124: THE STANCE TABLE (protekt-plan/SCRIPT-LANGUAGE.md, "THE STANCE TABLE -- three columns,
/// six presets, closed", ruled 2026-12-18). A unit's stance is what it does with what it KNOWS. A
/// scenario names it with the key `stance` (`[alien] stance = "seek"`, `[[alien.group]] stance =
/// "hunt"`, the same for the human side); the C++ type is `Posture`, because `Stance` was already
/// the name of a unit's ORDER state (`units.hpp`) and the two must not be confused: an order is
/// what a unit was told, a posture is what it does when it has not been told anything.
///
/// The table is CLOSED: three columns with fixed value lists, and a named preset is a ROW. A new
/// posture is a new row here and nothing else -- the parser's value list, the scenario template
/// and the `--help` text all read `kPostures`, so they cannot drift from it.

/// WHAT WAKES IT. `Radar` is the unit's OWN radar (`on_own_radar`), never its side's shared
/// picture.
enum class Trigger : std::uint8_t {
    Always,       ///< it goes looking: nothing has to be seen
    Radar,        ///< a contact on its own radar
    WeaponsRange, ///< it can shoot something now (the gun's own auto-engagement)
    Damaged,      ///< it was hit (G125)
    AllyDamaged,  ///< a friend on its own radar was hit (G125)
    Never,        ///< it fires at nothing
};

/// WHAT IT DOES ABOUT IT.
enum class Movement : std::uint8_t {
    Stay,     ///< never moves for a posture reason
    Approach, ///< walks to the LAST SIGHTED tile of the contact, updated while it stays seen
    Flee,     ///< runs (G125)
};

/// WHEN IT GOES BACK. Meaningful only with `Approach`. G124 builds no return leg: `RadarClear`
/// STOPS the unit where its sighting ran out, and the walk home is G125's.
enum class ReturnsOn : std::uint8_t {
    Never,
    RadarClear,
    Leash,           ///< G125
    TargetDestroyed, ///< G125
    NoLongerDamaged, ///< G125
};

/// A row of the table, by its index in `kPostures`. `Stand` is zero, so a default-constructed
/// unit, spawn or view stands -- exactly the behaviour the game had before the table.
enum class Posture : std::uint8_t {
    Stand = 0,
    Hunt = 1,
    Seek = 2,
};

struct PostureRow {
    std::string_view name; ///< what a scenario file writes
    Posture posture;
    Trigger trigger;
    Movement movement;
    ReturnsOn returns_on;
    std::string_view what; ///< one line for the template and `--help`
};

/// THE TABLE. `retaliate`, `leash`, `defend` and `withdraw` need the return leg (G125) and are not
/// rows yet, so a file that names one is refused with the list below.
inline constexpr std::array<PostureRow, 3> kPostures{{
    {"stand", Posture::Stand, Trigger::WeaponsRange, Movement::Stay, ReturnsOn::Never,
     "never moves for a stance reason; fires at what its weapon reaches (the default)"},
    {"hunt", Posture::Hunt, Trigger::Always, Movement::Approach, ReturnsOn::Never,
     "never waits: heads for the enemy base, engages what its own radar finds on the way, and "
     "never returns"},
    {"seek", Posture::Seek, Trigger::Radar, Movement::Approach, ReturnsOn::RadarClear,
     "goes after a contact on its OWN radar (not a friend's), to where it was last sighted, and "
     "stops when its radar is clear"},
}};

[[nodiscard]] constexpr bool rows_in_order() noexcept {
    for (std::size_t i = 0; i < kPostures.size(); ++i) {
        if (static_cast<std::size_t>(kPostures.at(i).posture) != i) {
            return false;
        }
    }
    return true;
}
static_assert(rows_in_order(), "a Posture is its row's index in kPostures");
static_assert(kPostures.front().posture == Posture::Stand, "the default is the first row");

/// The row of `posture`.
[[nodiscard]] constexpr const PostureRow& posture_row(Posture posture) noexcept {
    const auto at = static_cast<std::size_t>(posture);
    return kPostures.at(at < kPostures.size() ? at : 0);
}

/// The row a file's word names, or empty when it names none.
[[nodiscard]] constexpr std::optional<Posture> posture_named(std::string_view name) noexcept {
    for (const PostureRow& row : kPostures) {
        if (row.name == name) {
            return row.posture;
        }
    }
    return std::nullopt;
}

/// G124: a posture's walk to a sighting is done within this many tiles of it (a tile short of the
/// spot is "there": the spot is usually where an enemy body stood).
inline constexpr int kPostureArriveTiles = 2;

/// What a unit with no order does about a posture, held on the unit (`Unit::posture_leg`). Only a
/// unit whose posture moves ever leaves `Free`.
enum class PostureLeg : std::uint8_t {
    Free = 0,     ///< nothing under way; it acts on its posture when it holds no order
    Approach = 1, ///< the posture's own errand: the stance (MoveTo, or Idle in range) is its doing
    Ordered = 2,  ///< an explicit order reached it: AN ORDER OUTRANKS A STANCE, for good
};

} // namespace protekt::sim

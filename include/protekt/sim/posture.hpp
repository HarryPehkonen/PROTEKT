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
    /// G166: straight on in its last heading, turning at what it cannot cross. In no row: it is
    /// what `hunt` is for a worker (`movement_for`, units.hpp).
    Roam,
};

/// WHEN IT GOES BACK -- to its POST (`Unit::post`), by THE RETURN LEG (G125, below).
enum class ReturnsOn : std::uint8_t {
    Never,
    RadarClear,      ///< nothing of the enemy is left on its OWN radar
    Leash,           ///< the chase would take it further than its leash from its post (G125)
    TargetDestroyed, ///< in the ruling's list; no row uses it yet
    NoLongerDamaged, ///< in the ruling's list; no row uses it yet
};

/// A row of the table, by its index in `kPostures`. `Stand` is zero, so a default-constructed
/// unit, spawn or view stands -- exactly the behaviour the game had before the table.
enum class Posture : std::uint8_t {
    Stand = 0,
    Hunt = 1,
    Seek = 2,
    Leash = 3,     ///< G125
    Retaliate = 4, ///< G125
    Defend = 5,    ///< G125
    Withdraw = 6,  ///< G125
    Bolt = 7,      ///< G165
};

struct PostureRow {
    std::string_view name; ///< what a scenario file writes
    Posture posture;
    Trigger trigger;
    Movement movement;
    ReturnsOn returns_on;
    std::string_view what; ///< one line for the template and `--help`
};

/// THE TABLE. G124's three rows, then G125's four, which rest on the return leg, then G165's
/// `bolt`: `withdraw`'s shape, woken by the SIGHT of a hostile and not by its touch.
inline constexpr std::array<PostureRow, 8> kPostures{{
    {"stand", Posture::Stand, Trigger::WeaponsRange, Movement::Stay, ReturnsOn::Never,
     "never moves for a stance reason; fires at what its weapon reaches (the default "
     "of whatever is armed)"},
    {"hunt", Posture::Hunt, Trigger::Always, Movement::Approach, ReturnsOn::Never,
     "never waits: heads for the enemy base, engages what its own radar finds on the way, and "
     "never returns; a scavenger or service truck roams straight on instead, turning at what it "
     "cannot cross, and works what its own radar finds"},
    {"seek", Posture::Seek, Trigger::Radar, Movement::Approach, ReturnsOn::RadarClear,
     "goes after a contact on its OWN radar (not a friend's), to where it was last sighted, and "
     "walks back to its post when its radar is clear; to a scavenger the contact is the nearest "
     "scrap or free pool, to a service truck the nearest hurt friend"},
    {"leash", Posture::Leash, Trigger::Radar, Movement::Approach, ReturnsOn::Leash,
     "goes after a contact on its own radar, but never further than its leash (metres, 40 unless "
     "the group says) from its post: the leash, not the enemy, ends the chase; a "
     "scavenger or service truck works inside it"},
    {"retaliate", Posture::Retaliate, Trigger::Damaged, Movement::Approach, ReturnsOn::RadarClear,
     "ignores what it sees until it is HIT; then it goes to where the shot came from, fights "
     "what its radar finds, walks back when its radar is clear, and stays provoked all battle; a "
     "scavenger or service truck works as on seek, and no hit breaks it off, whatever flee_on "
     "says"},
    {"defend", Posture::Defend, Trigger::AllyDamaged, Movement::Approach, ReturnsOn::RadarClear,
     "when a friend on its OWN radar is hit, goes to the place the friend was hit FROM, and "
     "walks back to its post when its radar is clear; for an ARMED friend a service truck goes "
     "behind it and mends it, and a scavenger goes half way to the threat to draw the fire"},
    {"withdraw", Posture::Withdraw, Trigger::Damaged, Movement::Flee, ReturnsOn::RadarClear,
     "hit with its hull at or below flee_on per cent (unless the group says, 25, and 100 for a "
     "worker with no gun; 0 is NEVER), it runs to the nearest friendly service bay or service "
     "truck, or with neither to its post; a constructor or a recycler runs AWAY from the nearest "
     "hostile instead, up to 20 tiles; back when its radar is clear"},
    {"bolt", Posture::Bolt, Trigger::Radar, Movement::Flee, ReturnsOn::RadarClear,
     "runs where 'withdraw' runs, but as soon as a hostile is on its OWN radar, before it is hit; "
     "back when its radar is clear"},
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
    Return = 3,   ///< G125: THE RETURN LEG -- a MoveTo to `Unit::post`, and it resumes there
    Flee = 4,     ///< G125: running from a hit (`Movement::Flee`): to its refuge, or (G173) away
    Cornered = 5, ///< G125: it would flee and has nowhere to go: it stands and fights (logged)
};

/// G125: THE POST (`stationed_at`, his word): where a unit with a returning posture goes back to.
/// The post's place is `Unit::post_x/post_y`; its KIND says what "resumed" means on arrival.
enum class PostKind : std::uint8_t {
    None = 0,  ///< no post: `hunt`, `stand`, or a unit an order took for good
    Place = 1, ///< where it stood when it took the posture (spawned, or made): it halts there
    Guard = 2, ///< a `GuardAt` put it there (a `[[script.holds]]` entry): it guards it again
    Pool = 3,  ///< a scavenger's biometal pool: it DEPLOYS there again -- back to work
};

/// G125: THE LEASH, in METRES as the file writes it (`kTileMetres` = 2, so 40 m is 20 tiles), and
/// the range a group's `leash` may say.
inline constexpr int kDefaultLeashMetres = 40;
inline constexpr int kMinLeashMetres = 2;
inline constexpr int kMaxLeashMetres = 512;
/// The metres a tile is (`kTileMetres`, units.hpp, which asserts the two agree) and the raw units
/// a tile is (`Fixed::kOne`), so the leash is a raw distance with no float on the way.
inline constexpr int kPostureTileMetres = 2;
inline constexpr std::int32_t kPostureTileRaw = 65536;
[[nodiscard]] constexpr std::int32_t leash_raw_of(int metres) noexcept {
    return metres * (kPostureTileRaw / kPostureTileMetres);
}

/// G125: `flee_on`, an INTEGER PER CENT of the hull (never a fraction: the sim holds no floats). A
/// unit hit with `hp * 100 <= max_hp * flee_on` flees; 100 is the coward, who runs at a scratch,
/// and 0 is NEVER (G148): no damage is enough.
inline constexpr int kDefaultFleeOn = 25;
/// G165: and of a WORKER, which has no gun to stay for: the first scratch (`default_flee_on`).
inline constexpr int kWorkerFleeOn = 100;
inline constexpr int kFleeOnNever = 0;
inline constexpr int kMinFleeOn = kFleeOnNever;
inline constexpr int kMaxFleeOn = 100;

/// G125: whether a hull of `hp` out of `max_hp` is at or below `flee_on` per cent. Integers only.
/// NEVER is never, even of a hull of nothing.
[[nodiscard]] constexpr bool hull_at_or_below(int hp, int max_hp, int flee_on) noexcept {
    return flee_on != kFleeOnNever
           && static_cast<long long>(hp) * 100 <= static_cast<long long>(max_hp) * flee_on;
}

/// G125: whether a posture HAS a post to go back to -- every row but `stand` (it never leaves)
/// and `hunt` (it never returns).
[[nodiscard]] constexpr bool posture_has_post(Posture posture) noexcept {
    return posture != Posture::Stand && posture != Posture::Hunt;
}

} // namespace protekt::sim

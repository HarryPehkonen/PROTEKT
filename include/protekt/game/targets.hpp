#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include "protekt/sim/sim.hpp"

namespace protekt::game {

struct SceneOptions;

/// How many targets the list holds: keys 1-9 for the nearest nine, 0 for the tenth.
inline constexpr std::size_t kAttackListRows = 10;

/// One row of the attack list: the key that names it, what it is, how far, and which unit.
struct TargetRow {
    int key{}; ///< 1-9, or 0 for the tenth
    sim::UnitKind kind{};
    sim::UnitId id{};
    int metres{}; ///< whole metres, tiles * kMetresPerTile, rounded half up
    /// G139: a HOLE in the repair list -- the slot's patient is mended (or dead, or out of reach).
    /// It keeps its key and draws as a gap; it names no unit, so `id` is empty.
    bool blank{false};
};

/// The nearest living hostiles of `from`'s side, within `radius_tiles` of `centre`, nearest first,
/// ties to the lower id, at most `kAttackListRows`. EMPTY when `centre` is not a living unit of
/// `from` -- there is nothing to measure from, so there is no list. Pure: same sim, same list.
///
/// With `view` given, a hostile is listed only if `available_to_viewer` under it (VIS): the list
/// never names what the world view does not draw. Null leaves the radius as the only bound.
[[nodiscard]] std::vector<TargetRow> nearest_enemies(const sim::Sim& sim, sim::Side from,
                                                     sim::UnitId centre, int radius_tiles,
                                                     const SceneOptions* view = nullptr);

/// THE REPAIR LIST (AC, Harri: "the nearest ten assets of mine that need repair, in order of
/// vicinity ... the max range ... is within radar range"): the living units of `side` that are
/// HURT -- below their kind's full hit points, the same test `repair_target` makes -- within
/// `radius_tiles` of `centre`, nearest first, ties to the lower id, at most `kAttackListRows`,
/// keyed and measured exactly as the attack list is. Anything whole is not here, so there are
/// often fewer than ten.
///
/// `trucks` are the service trucks that would be sent. A patient is listed only if one of them is
/// NOT the patient (a truck cannot mend itself, and the sim refuses the order). `centre` -- the
/// driven hull -- IS a patient when hurt (G12, Harri: "I should be able to call a service truck to
/// service my tank"), 0 m away, so first; the crosshair's `repair_target` still never offers it,
/// because a player cannot point at the hull he sits in. EMPTY when
/// `centre` is not a living unit of `side`. Pure: same sim, same list. The reach is the caller's:
/// the driven craft's radar (`viewer_radar_radius`). `cap` is how many rows; the open repair list
/// (G139) asks for every patient so that a bound slot is found however many are hurt.
[[nodiscard]] std::vector<TargetRow> nearest_wounded(const sim::Sim& sim, sim::Side side,
                                                     sim::UnitId centre, int radius_tiles,
                                                     std::span<const sim::UnitId> trucks,
                                                     std::size_t cap = kAttackListRows);

} // namespace protekt::game

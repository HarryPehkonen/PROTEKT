#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "protekt/sim/units.hpp"

namespace protekt::sim {

/// G86: WHAT A SIDE'S RADARS REACH -- the knowledge model behind the `[fog] enabled` toggle. (The
/// renderer's own "fog" is the haze on the horizon and has nothing to do with this: the model is
/// named for what it is, sight.)
///
/// A side KNOWS an enemy unit when one of its own living units' radar reaches it this tick, and
/// goes on knowing it, STALE, for `kSightMemoryTicks` after the last tick it was reached. The
/// sim stays honest: nothing here changes a unit, an order or the hash -- the model only answers
/// "what does this side know", and the VIEW (the world, the pick, the attack list) filters by it.
/// OFF by default (`Scenario::sight`), and then none of this runs.

/// How long an enemy last seen at tick T is still known, in ticks: 900, thirty seconds. Long
/// enough that a scout that turns back does not make a column it just found vanish and reappear;
/// short enough that a ghost does not claim a spot a tank left a minute ago.
inline constexpr Tick kSightMemoryTicks = 900;

/// A turret's, a gun tower's and a gun spire's sight: their gun's 16 tiles and four more, so a
/// sentry never fires at what its side cannot see.
inline constexpr int kSentrySightTiles = 20;

/// THE TABLE (tiles; integers). Every vehicle looks as far as its radar panel does
/// (`radar_radius_tiles`: 40, the scout 80), so what the sim knows and what the radar draws are one
/// number. A sentry (a turret standing or crawling, a gun tower, a gun spire) sees
/// `kSentrySightTiles`. EVERYTHING ELSE IS BLIND (0): the factory, the deployed recycler, the
/// deployed scavenger on its pool, the power plant and the other buildings, and the power lung.
/// A building has no eyes of its own -- a base is watched by the units standing at it -- and
/// the alien Antenna's and the relay bunker's functions are not built, so they stay blind until
/// they are.
[[nodiscard]] constexpr int sight_radius_tiles(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::Turret:
    case UnitKind::DeployedTurret:
    case UnitKind::GunTower:
    case UnitKind::GunSpire:
        return kSentrySightTiles;
    case UnitKind::Factory:
    case UnitKind::DeployedRecycler:
    case UnitKind::DeployedScavenger:
    case UnitKind::Power:
    case UnitKind::RelayBunker:
    case UnitKind::Armory:
    case UnitKind::ServiceBay:
    case UnitKind::TrainingCentre:
    case UnitKind::TechCentre:
    case UnitKind::BomberBay:
    case UnitKind::Kiln:
    case UnitKind::Antenna:
    case UnitKind::Dower:
    case UnitKind::Stronghold:
    case UnitKind::Jammer:
    case UnitKind::PowerLung:
        return 0;
    default:
        return radar_radius_tiles(kind);
    }
}

/// Whether `viewer`'s radar reaches `other` right now: both alive, the viewer not blind, and the
/// squared distance between their centres, in raw Q16.16 and so exact, within the radius squared
/// (the rim counts). Integers only.
[[nodiscard]] bool radar_reaches(const Unit& viewer, const Unit& other) noexcept;

/// G124: IS `other` ON `viewer`'S OWN RADAR? `radar_reaches` (its own radius, nobody else's) AND a
/// line over the ground from the viewer to some part of the other's body (`can_see`, the test a gun
/// aims by). One unit's eyes, never its side's shared picture: the question a posture's `radar`
/// trigger asks. Integers only. (The side's knowledge, `SideKnowledge::update`, asks only the
/// radius: a radar sees over a hill, a posture's tank does not act on what it cannot see.)
[[nodiscard]] bool on_own_radar(const Unit& viewer, const Unit& other, std::uint64_t seed) noexcept;

/// What a side knows of one enemy unit.
enum class Sight : std::uint8_t {
    Unseen = 0, ///< never seen, or forgotten: not known
    Stale = 1,  ///< seen before, not reached now: known as it WAS (`Sighting::last`)
    Seen = 2,   ///< reached by a friendly radar this tick: known as it IS
};

/// One enemy unit, as one side knows it: how, and the tick it was last reached.
struct Sighting {
    Sight sight{Sight::Unseen};
    Tick last_seen{};
    bool operator==(const Sighting&) const = default;
};

/// One remembered enemy: the id, the tick it was last reached, and the unit AS IT WAS then -- the
/// place a Stale unit is remembered at, never its true one.
struct Memory {
    UnitId id{};
    Tick seen{};
    Unit then{};
};

/// ONE SIDE'S KNOWLEDGE of the other: the enemies it has reached, in unit-table order (so
/// ascending id), each with the tick it was last reached. Rebuilt each tick by `update` from the
/// previous list and the units -- no hash map, no unordered walk.
class SideKnowledge {
public:
    /// Called once a tick, with the tick the units now stand at. A unit reached now is kept at
    /// `now`; one not reached stays while `now - seen <= kSightMemoryTicks` and it is alive.
    ///
    /// G88, BEING SHOT AT IS SEEING: `revealed` lists the enemy units that hurt a unit of this side
    /// this tick (the sim's `Impact` shooters). Each is kept at `now` exactly as a radar sighting
    /// is -- the same Memory, the same decay, no second store -- wherever it stands, radar or not.
    /// It is the SIDE that learns, so a victim killed by the hit still tells its side who did it.
    void update(std::span<const Unit> units, Side side, Tick now,
                std::span<const UnitId> revealed = {});

    [[nodiscard]] std::span<const Memory> known() const noexcept { return known_; }
    /// What this side knows of the unit `id`, as of tick `now`.
    [[nodiscard]] Sighting sighting(UnitId id, Tick now) const noexcept;
    /// The unit as last reached, or null when not known.
    [[nodiscard]] const Memory* find(UnitId id) const noexcept;

private:
    std::vector<Memory> known_{};
};

} // namespace protekt::sim

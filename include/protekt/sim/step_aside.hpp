#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>

#include "protekt/sim/units.hpp"
#include "protekt/sim/volume.hpp"

/// WHO MAY BE TOLD TO STEP ASIDE, AND WHERE TO. The one rule of it, for a building's site (G180,
/// `game::read_site`) and for a producer's door (G190, `production_step`).
namespace protekt::sim {

/// What keeps a building off a site, or a built unit off its door: the first of these that is true,
/// in this order.
enum class SiteBlock : std::uint8_t {
    None,      ///< nothing, or only vehicles that can be swept
    Ground,    ///< off the map, or ground no unit may enter
    Driven,    ///< the unit the player is in: his hands are on it
    Extractor, ///< a deployed scavenger: it can never move
    Building,  ///< a building, or one still being built
    Enemy,     ///< a unit of the other side
    Pool,      ///< a biometal pool (a building's site only)
    NoRoom,    ///< a vehicle of the side's own with no free tile to go to
};

/// One vehicle to be swept: where it stands and the tile it goes to.
struct Swept {
    UnitId unit{};
    TileXY from{};
    TileXY to{};
};

/// How often one unit is told to step aside for one thing before it is given up as immovable.
inline constexpr int kSweepTries = 8;

/// What `unit`, in the way of something `side` wants to stand there, is to it: `None` is a vehicle
/// to be swept. `driven` is the player's own unit.
[[nodiscard]] SiteBlock block_of(const Unit& unit, Side side, UnitId driven) noexcept;

/// The tile `unit` steps aside to, off `site`, or none: the nearest tile to it that is off the
/// site, standable, held by nobody and given to nobody before it (`given`), and reached by the
/// planner's own route (`seat_reached`). Of two as near, the one farther from `builder` (when there
/// is one); then the lower row; then the lower column.
[[nodiscard]] std::optional<TileXY> tile_beside(std::uint64_t seed, std::span<const Unit> units,
                                                std::span<const PlacedVolume> volumes,
                                                const Unit& unit, const Footprint& site,
                                                const Unit* builder, std::span<const Swept> given);

/// G190: how often a producer that waits for room looks again for somebody to tell: two seconds, in
/// which a vehicle told to go has gone.
inline constexpr std::uint32_t kDoorAgainTicks = 60;

/// G190: WHAT A PRODUCER WITH NO ROOM FOR ITS FINISHED UNIT SAYS. `Swept`: `unit` was told to leave
/// `from` for `to`, so that `kind` can stand at `door`. `Waits`: nobody can be moved for it,
/// because of `block`; `unit` (none for `Ground`) holds `from`, on the nearest door. Said ONCE a
/// finished unit: the producer then waits, and the unit arrives the first tick there is room. An
/// observer's: never hashed, never replayed.
struct DoorNote {
    enum class Kind : std::uint8_t { Swept, Waits };
    Kind what{Kind::Swept};
    std::uint32_t tick{};
    UnitId producer{};
    UnitKind kind{};
    TileXY door{};
    SiteBlock block{SiteBlock::None};
    UnitId unit{};
    TileXY from{};
    TileXY to{};
};
using DoorSink = std::function<void(const DoorNote&)>;

} // namespace protekt::sim

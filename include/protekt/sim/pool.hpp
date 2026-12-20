#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "protekt/sim/units.hpp"

namespace protekt::sim {

/// A BIOMETAL POOL (Harri, 2026-10-31): an INFINITE source at a fixed place. It stores no amount --
/// it is a position, and the tile is all there is of it. A scavenger deployed on one extracts there
/// (`Sim`'s store step); the pool itself never changes, so it is scenario data and is not hashed.
struct Pool {
    int tile_x{};
    int tile_y{};
    bool operator==(const Pool&) const = default;
};

/// A map lays this many pools, from its terrain seed: `kMinPools` to `kMaxPools` inclusive. A
/// designed map names its own count (`ScenarioData::pool_count`).
inline constexpr int kMinPools = 3;
inline constexpr int kMaxPools = 10;

/// How a pool is placed: no nearer than `kPoolEdgeTiles` to the map's edge, no nearer than
/// `kPoolBaseClearTiles` to a base centre (the opening scrap rings reach 12), and, while the map
/// has room, `kPoolSpacingTiles` from every other pool. Placement is a sequence of hashed
/// candidates, so a pool is a pure function of the seed.
inline constexpr int kPoolEdgeTiles = 8;
inline constexpr int kPoolBaseClearTiles = 14;
inline constexpr int kPoolSpacingTiles = 24;

/// How many pools the seed lays: a number in [kMinPools, kMaxPools].
[[nodiscard]] int pool_count_for(std::uint64_t seed) noexcept;

/// `count` pools on passable ground, none within `kPoolBaseClearTiles` of a tile in `bases`. A
/// PURE FUNCTION of (seed, count, bases). The spacing relaxes by halves until `count` fit, so the
/// count asked for is the count returned unless the ground has no room at all.
///
/// BALANCED BY SIDE (Harri, 2026-11-02: "no seed can hand one side the economy"). A candidate's
/// side is whichever base is NEARER -- the perpendicular bisector between two bases -- and each
/// side gets `count / bases.size()` pools; the leftover pools go to sides the seed picks. Inside a
/// side the positions are as random as ever and every rejection above still applies. Only if the
/// ground cannot hold a side's share even at a spacing of 1 does the count outrank the balance.
[[nodiscard]] std::vector<Pool> lay_pools(std::uint64_t seed, int count,
                                          std::span<const Pool> bases);

/// The pool whose tile is (`tile_x`, `tile_y`), or nullptr.
[[nodiscard]] const Pool* pool_at(std::span<const Pool> pools, int tile_x, int tile_y) noexcept;

/// True when a living deployed scavenger of EITHER side stands on the pool: ONE SCAVENGER PER POOL.
[[nodiscard]] bool pool_taken(std::span<const Unit> units, const Pool& pool) noexcept;

/// The height of a side's GOLD band: the room its deployed scavengers added, `capacity - base`.
/// The bottom of the store is the band, the base is the green above it.
[[nodiscard]] std::uint16_t store_fast_band(std::span<const Unit> units, Side side,
                                            std::uint16_t base) noexcept;

/// The store a side's scavengers have built: `base` plus `kStoreCapacityPerDeployed` for every
/// living DEPLOYED scavenger the side has. DERIVED from the unit table, never stored, so it falls
/// the tick a deployed scavenger dies and cannot disagree with the units.
[[nodiscard]] std::uint16_t store_capacity(std::span<const Unit> units, Side side,
                                           std::uint16_t base) noexcept;

/// What a bank holds after `amount` is paid INTO it with a store of `capacity` (G114, Harri: "if I
/// have room for 40 units and I hold 20, and I get a refund of 60, I only get 20 of it so I possess
/// 40, which is my maximum at the time -- I lose the 40"). The bank rises by `amount` as far as the
/// capacity allows and no further; the rest is LOST, not scattered. A bank already above the
/// capacity is not lowered here (the store's own clamp does that). Pure integer arithmetic.
[[nodiscard]] constexpr std::uint16_t store_credit(std::uint16_t bank, std::uint16_t amount,
                                                   std::uint16_t capacity) noexcept {
    const int room = capacity > bank ? static_cast<int>(capacity) - static_cast<int>(bank) : 0;
    return static_cast<std::uint16_t>(bank + (static_cast<int>(amount) < room ? amount : room));
}

} // namespace protekt::sim

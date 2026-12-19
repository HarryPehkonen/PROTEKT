#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "protekt/sim/fixed.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::sim {

/// A piece of wreckage on the ground: where a destroyed unit's hull came apart. A LIGHTWEIGHT
/// ENTITY, not a `Unit` -- it has no id, no side, no hp and takes no orders, so the roster, the
/// commander and the AI cannot see it and no unit's decision path changes when the ground is
/// littered. A scavenger walks to it and carries it home (C2); the litter itself is C1.
struct Scrap {
    Fixed x{};
    Fixed y{};
};

/// How many pieces a wreck leaves, and how far out they land (whole tiles, each piece at the
/// CENTRE of the tile it lands on). Four pieces inside two tiles reads as "a tank died here"
/// rather than as a carpet of debris.
inline constexpr int kScrapPerWreck = 4;
inline constexpr int kScrapScatterRadius = 2;
/// The side of the scatter square, in tiles: the wreck's own tile plus `kScrapScatterRadius` each
/// way. The span is what the settle step walks while a piece of one wreck already holds a tile.
inline constexpr int kScrapSpan = (2 * kScrapScatterRadius) + 1;

/// HOW FAR A DEPLOY'S SWEEP WILL SHOVE A PIECE (G2): a deployer (a recycler, a turret) clears the
/// ground it takes, and a piece goes to the nearest tile a unit may enter outside it, but no
/// farther than this many tiles from that ground's edge. A piece with no tile inside the reach is
/// destroyed rather than buried (see `sweep_deploy_ground`). Eight is the width of a recycler's own
/// footprint, so the reach is a ring as wide as the building.
inline constexpr int kSweepReachTiles = 8;

/// G109: A NEUTRAL PILE a scenario file puts at a map tile (`[[scrap]]`): `count` pieces on and
/// round (`x`, `y`). NO SIDE: it is laid into the same `Scrap` list as everything else, and a
/// scavenger of whichever side reaches a piece first banks it. `line` is where the file wrote it,
/// kept so a refusal made later (the ground is known only once the battle is built) can name it;
/// 0 for a pile made in code.
struct ScrapPile {
    int x{};
    int y{};
    int count{1};
    int line{0};
};

/// THE BOUND ON ONE PILE'S `count`: one piece to a tile of the scatter square (5 x 5 = 25), the
/// same square a wreck's pieces fall in, where no two pieces of one pile share a tile. More would
/// have to stack, and a stack of pieces is not "a pile on and around a tile" but one spot.
inline constexpr int kMaxPileCount = kScrapSpan * kScrapSpan;

/// The ground stops collecting litter here. Four pieces a wreck is 128 wrecks' worth, so a war that
/// never ends leaves a bounded amount of state behind it; the cap is a dial, not a promise.
inline constexpr std::size_t kMaxScrap = 512;

/// G109: THE BOUND ON ALL A FILE'S PILES TOGETHER: what is left of the ground's `kMaxScrap` once
/// both sides have laid their fullest litter (64 each, `kMaxSideLitter`). A file whose piles add up
/// to more is REFUSED at the pile that crosses it, rather than having its last piles quietly not
/// laid when the ground fills.
inline constexpr int kMaxPilePieces = static_cast<int>(kMaxScrap) - (2 * 64);

/// THE FIELD A BATTLE OPENS WITH (C0). His words for instant action: *"each side gets a
/// non-deployed recycler, some scrap, some vehicles."* Scrap began as wreck litter and a second
/// life as something a hauler carries home, but the map started CLEAN -- so the hauler had nothing
/// to fetch until a fight had already happened and the ledger could not move before then. A
/// skirmish now opens with a field of it near each base.
///
/// ONE PIECE IS ONE LOAD (a recycle returns 2), so this is a dozen loads a side has to HAUL HOME:
/// LITTER ON THE GROUND, not money in the bank (G108: the bank opens at zero, and `bank = N` in a
/// scenario file is what a side holds before anything is mined). An ECONOMY DIAL, and his to set.
/// The rings start outside the base cluster, which spans
/// +-3 tiles of a base centre, so no piece opens under a hull, and reach 12 tiles so the ground is
/// never judged bare before it is walked.
inline constexpr int kInitialScrapPerSide = 12;
inline constexpr int kInitialScrapFirstRing = 4;
inline constexpr int kInitialScrapRadius = 12;

/// Lays `pieces` pieces on passable ground around (centre_x, centre_y): nearest ring first, and
/// each ring taken in `mix` order so the field lies AROUND the base rather than in a wedge of it. A
/// PURE FUNCTION of (seed, centre, pieces) -- the terrain comes from the seed and the order from
/// the hash, so nothing is random and a replay lays the same field.
void seed_field(std::vector<Scrap>& out, std::uint64_t seed, int pieces, int centre_x,
                int centre_y) noexcept;

/// G109: lays pile number `index` (its place in the file) of `count` pieces: the FIRST on the
/// pile's own tile -- the coordinate the author wrote has biometal on it -- and the rest by the
/// wreck's rule (a hash of the seed, the pile and the piece picks a free tile of the scatter
/// square, never one twice), appended in a fixed order, stopping at `kMaxScrap`. A pure function
/// of its arguments. Where the pieces END UP is `settle_litter`'s: a piece on a crater or under a
/// building moves to the nearest tile a hauler can reach.
void lay_pile(std::vector<Scrap>& out, std::uint64_t seed, int index, int x, int y,
              int count) noexcept;

/// Scatters `kScrapPerWreck` pieces around (x, y): the wreck's own tile plus a whole-tile offset
/// each way, appended to `out` in a fixed order, stopping at `kMaxScrap`.
///
/// WHERE each piece lands is a pure function of (seed, the dead unit's id, the piece's index) --
/// the same arithmetic-hash trick the camo paint uses -- so a replay scatters the same field
/// without the sim holding an RNG, and the same battle always produces the same litter in the same
/// places.
///
/// `pieces` is how many (a destroyed unit leaves the full `kScrapPerWreck`; a recycle the store
/// could not absorb leaves one per unit of refund that did not fit).
void scatter(std::vector<Scrap>& out, std::uint64_t seed, UnitId id, Fixed x, Fixed y,
             int pieces = kScrapPerWreck) noexcept;

} // namespace protekt::sim
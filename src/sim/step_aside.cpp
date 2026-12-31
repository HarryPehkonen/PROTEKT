#include "protekt/sim/step_aside.hpp"

#include <algorithm>
#include <tuple>
#include <vector>

#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace protekt::sim {
namespace {

/// How far off the site a free tile is looked for, and of how many the way is asked: each is a plan
/// of the route, and the preview asks once a frame.
constexpr int kAsideReachTiles = 6;
constexpr int kAsideRoutes = 16;

[[nodiscard]] TileXY tile_at(const Unit& unit) noexcept {
    return TileXY{static_cast<std::uint8_t>(unit.x.floor_int()),
                  static_cast<std::uint8_t>(unit.y.floor_int())};
}

[[nodiscard]] int square_gap(TileXY a, TileXY b) noexcept {
    const int dx = int{a.x} - int{b.x};
    const int dy = int{a.y} - int{b.y};
    return (dx * dx) + (dy * dy);
}

/// Whether anybody of `units` is, or is about to be, on the ground `mover` would stand on in the
/// middle of `tile`. Another turret needs room for its mount, not only its tile.
[[nodiscard]] bool taken(std::span<const Unit> units, const Unit& mover, TileXY tile) noexcept {
    return std::any_of(units.begin(), units.end(), [&](const Unit& other) {
        if (!other.alive || other.id == mover.id) {
            return false;
        }
        if (tile_at(other) == tile || (other.aside.walking && other.aside.tile == tile)) {
            return true;
        }
        if (!is_turret(mover.kind) || !is_turret(other.kind)) {
            return false;
        }
        const std::int64_t half = Fixed::kOne / 2;
        const std::int64_t dx = (std::int64_t{tile.x} * Fixed::kOne) + half - other.x.raw;
        const std::int64_t dy = (std::int64_t{tile.y} * Fixed::kOne) + half - other.y.raw;
        const std::int64_t keep = clearance(mover.kind, other.kind);
        return (dx * dx) + (dy * dy) < keep * keep;
    });
}

} // namespace

SiteBlock block_of(const Unit& unit, Side side, UnitId driven) noexcept {
    if (has_footprint(unit.kind)) {
        return SiteBlock::Building;
    }
    if (unit.side != side) {
        return SiteBlock::Enemy;
    }
    if (unit.id == driven) {
        return SiteBlock::Driven;
    }
    if (profile(unit.kind).mobile || unit.kind == UnitKind::DeployedTurret) {
        return SiteBlock::None;
    }
    return unit.kind == UnitKind::DeployedScavenger ? SiteBlock::Extractor : SiteBlock::Building;
}

std::optional<TileXY> tile_beside(std::uint64_t seed, std::span<const Unit> units,
                                  std::span<const PlacedVolume> volumes, const Unit& unit,
                                  const Footprint& site, const Unit* builder,
                                  std::span<const Swept> given) {
    const TileXY from = tile_at(unit);
    std::vector<std::tuple<int, int, int, int>> near; // the order they are asked in
    for (int y = site.y - kAsideReachTiles; y < site.y + site.height + kAsideReachTiles; ++y) {
        for (int x = site.x - kAsideReachTiles; x < site.x + site.width + kAsideReachTiles; ++x) {
            if (site.covers(x, y) || !tile_passable(seed, x, y)) {
                continue;
            }
            const TileXY tile{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)};
            const int away = builder != nullptr ? square_gap(tile, tile_at(*builder)) : 0;
            near.emplace_back(square_gap(tile, from), -away, y, x);
        }
    }
    std::sort(near.begin(), near.end());
    int asked = 0;
    for (const auto& [gap, away, y, x] : near) {
        const TileXY tile{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)};
        if (building_blocks(units, x, y) || taken(units, unit, tile)
            || std::any_of(given.begin(), given.end(),
                           [&tile](const Swept& other) { return other.to == tile; })) {
            continue;
        }
        if (seat_reached(seed, units, volumes, unit.kind, from.x, from.y, x, y)) {
            return tile;
        }
        if (++asked == kAsideRoutes) {
            break;
        }
    }
    return std::nullopt;
}

} // namespace protekt::sim

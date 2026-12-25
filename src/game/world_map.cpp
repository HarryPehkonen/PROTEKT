#include "protekt/game/world_map.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "protekt/game/atlas.hpp"
#include "protekt/game/radar.hpp" // radar_panel, radar_nav_half: the oval's diameter, its mark
#include "protekt/game/scene.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::game {

namespace {

/// A point exactly on a cell's edge (a unit standing on a whole tile coordinate) belongs to the
/// cell that starts there; float rounding must not tip it into the one before.
constexpr float kCellSlack = 1.0e-3F;
constexpr float kReferenceHeight = 720.0F;

[[nodiscard]] float tiles(const sim::Fixed& value) noexcept {
    return static_cast<float>(value.raw) / static_cast<float>(sim::Fixed::kOne);
}

/// The mean colour of each terrain family's ground tiles, once: the same atlas the ground samples.
[[nodiscard]] const std::array<MapColour, world::kTerrainCount>& palette() {
    static const std::array<MapColour, world::kTerrainCount> kPalette = [] {
        std::array<MapColour, world::kTerrainCount> colours{};
        const std::vector<std::uint8_t> pixels = atlas_pixels();
        const AtlasManifest& manifest = atlas_manifest();
        for (int type = 0; type < world::kTerrainCount; ++type) {
            double red = 0.0;
            double green = 0.0;
            double blue = 0.0;
            double count = 0.0;
            for (const std::string_view name :
                 kGroundVariantNames.at(static_cast<std::size_t>(type))) {
                const TileCell cell = tile_cell(manifest.tile(name));
                for (std::uint32_t y = 0; y < kTileSide; ++y) {
                    for (std::uint32_t x = 0; x < kTileSide; ++x) {
                        const std::size_t at
                            = (static_cast<std::size_t>((cell.row * kTileSide) + y) * kAtlasSide
                               + ((cell.col * kTileSide) + x))
                              * 4U;
                        red += pixels.at(at);
                        green += pixels.at(at + 1U);
                        blue += pixels.at(at + 2U);
                        count += 1.0;
                    }
                }
            }
            colours.at(static_cast<std::size_t>(type)) = MapColour{
                static_cast<float>(red / count / 255.0), static_cast<float>(green / count / 255.0),
                static_cast<float>(blue / count / 255.0)};
        }
        return colours;
    }();
    return kPalette;
}

/// A FACTORY's blip is the larger square; everything else is a vehicle's dot, the same for an asset
/// and for an enemy sighting of it. A turret is NOT a building here (a point defence, G53), and the
/// unit the player DRIVES is drawn as him (`driven`), never as its kind -- see `kMapBuildingHalf`
/// for what the big square is for. The radar does not use this: `radar.cpp` sizes its own marks as
/// fractions of its panel, from no unit kind, so it never had this bug.
[[nodiscard]] float blip_half(const sim::Unit& unit, float scale, bool driven = false) noexcept {
    const bool building = !driven && unit.kind == sim::UnitKind::Factory;
    return (building ? kMapBuildingHalf : kMapUnitHalf) * scale;
}

} // namespace

WorldMapLayout world_map_layout(Extent extent) noexcept {
    const float height = static_cast<float>(extent.height);
    // The corner inset is a fixed 24 px of the 720-high frame the UI was drawn at, so it scales
    // with the frame height like the roster strip. The square's side is HALF THE RADAR'S MAJOR
    // DIAMETER (`kWorldMapRadarFraction`, the owner's call, see world_map.hpp). The frame HEIGHT
    // only caps it on a frame too short to hold the square.
    const float margin = kPanelMarginPixels * (height / kReferenceHeight);
    const float side
        = std::min(radar_panel(extent).width * kWorldMapRadarFraction, height - (2.0F * margin));
    const float per_tile = std::max(side / static_cast<float>(kWorldMapTiles),
                                    1.0F / static_cast<float>(kWorldMapTiles));
    const float size = per_tile * static_cast<float>(kWorldMapTiles);
    // Bottom-left, where BZ2 puts its minimap and where the radar also sits: the two views swap
    // into the same corner rather than each claiming its own.
    return WorldMapLayout{margin, height - margin - size, size, per_tile};
}

float map_furniture_scale(const WorldMapLayout& layout) noexcept {
    const float ratio = layout.size / kWorldMapReferencePixels;
    return std::clamp(ratio, kMapMinFurnitureScale, kMapMaxFurnitureScale);
}

MapPoint map_point(const WorldMapLayout& layout, float tile_x, float tile_y) noexcept {
    return MapPoint{layout.x + (tile_x * layout.pixels_per_tile),
                    layout.y + layout.size - (tile_y * layout.pixels_per_tile)};
}

MapCell map_cell(const WorldMapLayout& layout, MapPoint point) noexcept {
    const auto cell = [&](float offset) {
        return std::clamp(
            static_cast<int>(std::floor((offset / layout.pixels_per_tile) + kCellSlack)), 0,
            kWorldMapTiles - 1);
    };
    return MapCell{cell(point.x - layout.x), cell(layout.y + layout.size - point.y)};
}

const std::vector<world::Terrain>& map_terrain_grid(std::uint64_t seed) {
    static thread_local std::uint64_t cached_seed{};
    static thread_local std::uint64_t cached_epoch{};
    static thread_local std::vector<world::Terrain> cached;
    if (!cached.empty() && cached_seed == seed && cached_epoch == world::ground_epoch()) {
        return cached;
    }
    constexpr int kChunks = kWorldMapTiles / world::kChunkSize;
    constexpr std::size_t kSide = static_cast<std::size_t>(kWorldMapTiles);
    constexpr std::size_t kChunkSide = static_cast<std::size_t>(world::kChunkSize);
    cached.assign(static_cast<std::size_t>(kWorldMapTiles) * kWorldMapTiles, world::Terrain::Flat);
    for (int cy = 0; cy < kChunks; ++cy) {
        for (int cx = 0; cx < kChunks; ++cx) {
            const world::Chunk chunk = world::generate(seed, cx, cy);
            for (int ty = 0; ty < world::kChunkSize; ++ty) {
                for (int tx = 0; tx < world::kChunkSize; ++tx) {
                    const int x = (cx * world::kChunkSize) + tx;
                    const int y = (cy * world::kChunkSize) + ty;
                    cached.at((static_cast<std::size_t>(y) * kSide) + static_cast<std::size_t>(x))
                        = chunk.tiles
                              .at((static_cast<std::size_t>(ty) * kChunkSide)
                                  + static_cast<std::size_t>(tx))
                              .terrain;
                }
            }
        }
    }
    cached_seed = seed;
    cached_epoch = world::ground_epoch();
    return cached;
}

MapColour map_terrain_colour(world::Terrain terrain) {
    const auto at = static_cast<std::size_t>(terrain);
    return palette().at(at < palette().size() ? at : 0U);
}

std::vector<RingSegment> ring_segments(float cx, float cy, float outer, float inner, int segments) {
    std::vector<RingSegment> ring;
    if (segments < 3 || inner <= 0.0F || outer <= inner) {
        return ring;
    }
    ring.reserve(static_cast<std::size_t>(segments));
    constexpr float kTurn = 6.2831853F;
    // From the top, clockwise on a screen whose y runs down: x follows sin, y follows -cos.
    const auto corner = [&](float radius, int step) {
        const float angle = kTurn * static_cast<float>(step) / static_cast<float>(segments);
        return std::array<float, 2>{cx + (radius * std::sin(angle)),
                                    cy - (radius * std::cos(angle))};
    };
    for (int step = 0; step < segments; ++step) {
        ring.push_back(RingSegment{corner(outer, step), corner(outer, step + 1),
                                   corner(inner, step + 1), corner(inner, step)});
    }
    return ring;
}

WorldMap world_map(const sim::Sim& sim, Extent extent, Eyes eyes, sim::UnitId driven,
                   const NavMarks* marks, const RadarActivity* activity, sim::UnitId target) {
    WorldMap map;
    map.layout = world_map_layout(extent);
    const float scale = static_cast<float>(extent.height) / kReferenceHeight;
    // THE ONE LOOP from a unit to the map, and it keeps only the viewer's own living units.
    for (const sim::Unit& unit : sim.units()) {
        if (!unit.alive || unit.side != eyes.side) {
            continue;
        }
        const MapPoint at = map_point(map.layout, tiles(unit.x), tiles(unit.y));
        map.assets.push_back(MapAsset{unit.id, unit.kind, at.x, at.y,
                                      blip_half(unit, scale, unit.id == driven),
                                      unit.id == driven});
    }
    // THE ENEMY, as the side's radars see it and no more (G115: RADARS ARE SHARED): what ANY of
    // `eyes.side`'s living units reaches -- a scavenger's sighting over the hill is on the map
    // though the driven craft is far outside it. The panel has no radius of its own to widen: it is
    // the whole world, so the driven craft's reach no longer limits what it lists. The sweep still
    // sets how strongly a still blip shows. An observer's list is everybody, steady
    // (`side_detections`).
    const std::vector<RadarDetection> seen = side_detections(sim, eyes, sim.tick(), activity);
    map.blips.reserve(seen.size());
    for (const RadarDetection& detection : seen) {
        const sim::Unit* enemy = sim.find(detection.unit);
        if (enemy == nullptr) {
            continue;
        }
        const MapPoint at = map_point(map.layout, tiles(enemy->x), tiles(enemy->y));
        map.blips.push_back(
            MapBlip{enemy->id, at.x, at.y, blip_half(*enemy, scale), detection.alpha});
    }
    // THE TARGET DIAMOND: a living hostile the side sees (the same test as the blips), so the two
    // views can never disagree about whether there is a target. It is NOT one of `blips`: those
    // come and go with the sweep, this lasts as long as the player's mark.
    const sim::Unit* marked = target.valid() ? sim.find(target) : nullptr;
    if (marked != nullptr && marked->alive && marked->side != eyes.side
        && marked->kind != sim::UnitKind::PowerLung && side_sees(sim, eyes, *marked)) {
        const MapPoint at = map_point(map.layout, tiles(marked->x), tiles(marked->y));
        map.target = MapTarget{at.x, at.y, blip_half(*marked, scale) * kMapTargetFit};
    }
    for (const sim::Pool& pool : sim.pools()) {
        const MapPoint at = map_point(map.layout, static_cast<float>(pool.tile_x) + 0.5F,
                                      static_cast<float>(pool.tile_y) + 0.5F);
        map.pools.push_back(MapPool{at.x, at.y, kMapPoolRingRadius * scale});
    }
    if (marks != nullptr) {
        const float half = radar_nav_half(radar_panel(extent));
        for (const NavMarks::Mark& mark : marks->marks()) {
            const MapPoint at = map_point(map.layout, static_cast<float>(mark.tile_x) + 0.5F,
                                          static_cast<float>(mark.tile_y) + 0.5F);
            map.marks.push_back(MapMark{mark.slot, at.x, at.y, half, mark.highlighted});
        }
    }
    return map;
}

float map_line_heading(const SceneOptions& options, const sim::Unit& unit, MapLineAims aims) {
    // THE ONE PLACE the white line's direction is chosen. The HULL is where the player would move
    // going forward (his ruling); the MUZZLE is `facing->heading + facing->turret`, the turret's
    // angle being measured from the hull. `aims` is `kMapLineAims`, in world_map.hpp: flip that one
    // constant to point the line along the muzzle instead.
    if (options.facing.has_value() && options.facing->unit == unit.id) {
        const float hull = options.facing->heading;
        return aims == MapLineAims::Muzzle ? hull + options.facing->turret : hull;
    }
    // Nothing is facing this unit (a headless or observer frame): the velocity heading it had.
    return options.headings != nullptr ? options.headings->of(unit) : 0.0F;
}

MapAsset map_view_marker(const WorldMapLayout& layout, float camera_x, float camera_z,
                         float frame_scale) noexcept {
    const float max = static_cast<float>(kWorldMapTiles);
    const MapPoint at = map_point(layout, std::clamp(camera_x / 2.0F, 0.0F, max),
                                  std::clamp(camera_z / 2.0F, 0.0F, max));
    return MapAsset{sim::UnitId{}, sim::UnitKind{}, at.x, at.y, kMapViewMarkerHalf * frame_scale,
                    true};
}

std::array<MapPoint, 4> map_heading_needle(const MapAsset& asset, float heading_radians) noexcept {
    // The sim's heading drives a tank forward as world (sin h, cos h); the map's y is flipped into
    // the frame's y, so the needle points along (sin h, -cos h) in screen space. See world_map.hpp.
    const float dir_x = std::sin(heading_radians);
    const float dir_y = -std::cos(heading_radians);
    // The needle's length and width grow with the blip it belongs to, so the 3 mm reference length
    // stays 3 mm only at the reference blip size and the needle always reads as the blip's own.
    const float blip_scale = std::min(asset.half / kMapUnitHalf, kMapNeedleMaxScale);
    const float from = asset.half;
    const float to = asset.half + (kMapHeadingLinePixels * blip_scale);
    const float wing = kMapHeadingLineHalfPixels * blip_scale;
    const auto at = [&](float along, float across) {
        return MapPoint{asset.px + (dir_x * along) - (dir_y * across),
                        asset.py + (dir_y * along) + (dir_x * across)};
    };
    // The four corners of the thin quad: base-left, base-right, tip-right, tip-left. Order matches
    // emit_quad's winding so the face points at the camera on the map's HUD layer.
    return std::array<MapPoint, 4>{at(from, wing), at(from, -wing), at(to, -wing), at(to, wing)};
}

} // namespace protekt::game

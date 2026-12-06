#include "protekt/app/map_edit.hpp"

#include <algorithm>
#include <cstddef>

#include "protekt/sim/pool.hpp"
#include "protekt/world/world.hpp"

namespace protekt::app {

namespace {

[[nodiscard]] bool on_map(const MapDoc& map, int x, int y) noexcept {
    return x >= 0 && y >= 0 && x < map.width && y < map.height;
}

[[nodiscard]] int clamp_height(int height) noexcept {
    return std::clamp(height, world::kMinHeight, world::kMaxHeight);
}

[[nodiscard]] std::string tile_name(int x, int y) {
    return "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
}

/// Why a tile cannot take a placement, or empty when it can.
[[nodiscard]] std::string placement_refusal(const MapDoc& map, int x, int y) {
    if (!on_map(map, x, y)) {
        return "tile " + tile_name(x, y) + " is off the map";
    }
    if (map.solid[map.index(x, y)] != 0) {
        return "tile " + tile_name(x, y) + " is [solid]: nothing there can be reached";
    }
    return {};
}

} // namespace

std::vector<Corner> brush_corners(const MapDoc& map, int cx, int cy, int radius) {
    const int r = std::clamp(radius, kBrushRadiusMin, kBrushRadiusMax);
    const int reach = r * (r + 1);
    std::vector<Corner> out;
    for (int y = cy - r; y <= cy + r; ++y) {
        for (int x = cx - r; x <= cx + r; ++x) {
            const int dx = x - cx;
            const int dy = y - cy;
            if ((dx * dx) + (dy * dy) <= reach && on_map(map, x, y)) {
                out.push_back(Corner{x, y});
            }
        }
    }
    return out;
}

int raise_ground(MapDoc& map, int cx, int cy, int radius, int step) {
    if (step == 0) {
        return 0;
    }
    const int r = std::clamp(radius, kBrushRadiusMin, kBrushRadiusMax);
    const int span = (r + 1) * (r + 1);
    const int size = step > 0 ? step : -step;
    int changed = 0;
    for (const Corner& corner : brush_corners(map, cx, cy, r)) {
        const int dx = corner.x - cx;
        const int dy = corner.y - cy;
        const int weight = span - ((dx * dx) + (dy * dy));      // 1..span: the falloff
        const int amount = ((size * weight) + span - 1) / span; // rounded away from zero
        int& height = map.heights[map.index(corner.x, corner.y)];
        const int moved = clamp_height(height + (step > 0 ? amount : -amount));
        if (moved != height) {
            height = moved;
            ++changed;
        }
    }
    return changed;
}

int flatten_ground(MapDoc& map, int cx, int cy, int radius, int height) {
    const int level = clamp_height(height);
    int changed = 0;
    for (const Corner& corner : brush_corners(map, cx, cy, radius)) {
        int& at = map.heights[map.index(corner.x, corner.y)];
        if (at != level) {
            at = level;
            ++changed;
        }
    }
    return changed;
}

int paint_terrain(MapDoc& map, int cx, int cy, int radius, world::Terrain kind) {
    int changed = 0;
    for (const Corner& tile : brush_corners(map, cx, cy, radius)) {
        world::Terrain& at = map.terrain[map.index(tile.x, tile.y)];
        if (at != kind) {
            at = kind;
            ++changed;
        }
    }
    return changed;
}

int corner_height(const MapDoc& map, int x, int y) {
    return on_map(map, x, y) ? map.heights[map.index(x, y)] : 0;
}

std::string place_spawn(MapDoc& map, std::string_view side, int x, int y) {
    if (side != "player" && side != "enemy") {
        return "a spawn's side is \"player\" or \"enemy\"";
    }
    if (std::string why = placement_refusal(map, x, y); !why.empty()) {
        return why;
    }
    // The FIRST spawn of the side is the base the battle uses (`map_scenario_data`): that one
    // moves.
    const auto first = std::find_if(map.spawns.begin(), map.spawns.end(),
                                    [&](const MapSpawn& spawn) { return spawn.side == side; });
    if (first == map.spawns.end()) {
        map.spawns.push_back(MapSpawn{std::string{side}, x, y});
    } else {
        first->x = x;
        first->y = y;
    }
    return {};
}

std::string add_pool(MapDoc& map, int x, int y) {
    if (std::string why = placement_refusal(map, x, y); !why.empty()) {
        return why;
    }
    const sim::Pool pool{x, y};
    if (std::find(map.pools.begin(), map.pools.end(), pool) != map.pools.end()) {
        return "a pool is already on tile " + tile_name(x, y);
    }
    map.pools.push_back(pool);
    map.no_pools = false; // naming a pool retracts "none" (G29)
    return {};
}

std::string remove_pool(MapDoc& map, int x, int y) {
    const auto found = std::find(map.pools.begin(), map.pools.end(), sim::Pool{x, y});
    if (found == map.pools.end()) {
        return "there is no pool on tile " + tile_name(x, y);
    }
    map.pools.erase(found);
    map.no_pools = map.pools.empty(); // the LAST one gone is "none", not "nothing said" (G29)
    return {};
}

bool has_scenery(const MapDoc& map, game::SceneryKind kind, int x, int y) {
    return std::any_of(map.scenery.begin(), map.scenery.end(), [&](const MapScenery& plant) {
        return plant.kind == kind && plant.x == x && plant.y == y;
    });
}

std::string add_scenery(MapDoc& map, game::SceneryKind kind, int x, int y) {
    if (!on_map(map, x, y)) {
        return "tile " + tile_name(x, y) + " is off the map";
    }
    if (has_scenery(map, kind, x, y)) {
        return "a " + std::string{game::scenery_kind_name(kind)} + " already stands on tile "
               + tile_name(x, y);
    }
    MapScenery plant;
    plant.kind = kind;
    plant.x = x;
    plant.y = y;
    map.scenery.push_back(plant);
    return {};
}

int remove_scenery(MapDoc& map, int x, int y) {
    const auto gone
        = std::remove_if(map.scenery.begin(), map.scenery.end(),
                         [&](const MapScenery& plant) { return plant.x == x && plant.y == y; });
    const int count = static_cast<int>(map.scenery.end() - gone);
    map.scenery.erase(gone, map.scenery.end());
    return count;
}

} // namespace protekt::app

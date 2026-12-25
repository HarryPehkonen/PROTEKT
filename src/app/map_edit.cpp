#include "protekt/app/map_edit.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "protekt/rng.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/steering.hpp"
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

int smooth_window(int radius) noexcept {
    return std::max(1, (std::clamp(radius, kBrushRadiusMin, kBrushRadiusMax) + 1) / 2);
}

namespace {

/// Whether a vehicle cannot drive INTO tile (x, y) in some heading of the eight, by the sim's own
/// rule (`sim::drivable`, which is `press_beats`). Off the map reads 0, the world's edge.
[[nodiscard]] bool is_wall(const MapDoc& map, int x, int y) {
    const auto height = [&](int hx, int hy) { return corner_height(map, hx, hy); };
    for (int hy = -1; hy <= 1; ++hy) {
        for (int hx = -1; hx <= 1; ++hx) {
            if ((hx != 0 || hy != 0) && !sim::drivable(height, x, y, hx, hy)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

int smooth_ground(MapDoc& map, int cx, int cy, int radius) {
    const int r = std::clamp(radius, kBrushRadiusMin, kBrushRadiusMax);
    const int span = (r + 1) * (r + 1);
    const int reach = smooth_window(r);
    const std::int64_t samples = static_cast<std::int64_t>((2 * reach) + 1) * ((2 * reach) + 1);
    // THE FLOOR IS A CURVATURE. A box of `reach` either way sees a surface of second difference k
    // (per tile^2, both axes together) at a mean distance of about k * reach * (reach + 1) / 6 from
    // its own centre, so the deviation the floor tolerates grows with the box:
    // kSmoothFloor * reach * (reach + 1) / 3 (a fixed deviation would level a wide brush's hill).
    const std::int64_t floor3 = samples * kSmoothFloor * reach * (reach + 1);
    // The weight is ((span - d2) / span)^2 and the rate half: a corner moves by
    // excess * (span - d2)^2 / (2 * span^2), `excess` being how far it is from the box mean past
    // the floor. All in units of 1 / (3 * samples), so the whole is integers.
    const std::int64_t whole = 6 * samples * span * span;
    struct Move {
        Corner at;
        int from;
        int to;
    };
    std::vector<Move> moves;
    for (const Corner& corner : brush_corners(map, cx, cy, r)) {
        const int dx = corner.x - cx;
        const int dy = corner.y - cy;
        std::int64_t sum = 0;
        for (int y = corner.y - reach; y <= corner.y + reach; ++y) {
            for (int x = corner.x - reach; x <= corner.x + reach; ++x) {
                sum += map.heights[map.index(std::clamp(x, 0, map.width - 1),
                                             std::clamp(y, 0, map.height - 1))];
            }
        }
        const int own = map.heights[map.index(corner.x, corner.y)];
        const std::int64_t away = sum - (samples * own); // the box mean less its own, times samples
        const std::int64_t excess = (3 * (away < 0 ? -away : away)) - floor3;
        if (excess <= 0) {
            continue; // inside the floor: gently curved enough, left as it is
        }
        const std::int64_t weight = span - ((dx * dx) + (dy * dy));
        // To the nearest height unit, a tie toward zero: a corner that would move by under half a
        // unit stays, so the rim of the brush, whose weight is tiny, does not move at all.
        const std::int64_t moved = ((2 * excess * weight * weight) + whole - 1) / (2 * whole);
        const int to = clamp_height(own + static_cast<int>(away < 0 ? -moved : moved));
        if (moved != 0 && to != own) {
            moves.push_back(Move{corner, own, to});
        }
    }
    // NOT WORSE THAN IT FOUND IT: a blur can pull the foot of a slope toward the cliff beside it,
    // so any tile that was drivable and would become a wall by the sim's rule keeps the heights it
    // had (its moved corners go back), until no such tile is left. A tile that was a wall may
    // change.
    std::vector<Corner> tiles;
    for (const Move& move : moves) {
        for (int ty = move.at.y - 1; ty <= move.at.y; ++ty) {
            for (int tx = move.at.x - 1; tx <= move.at.x; ++tx) {
                if (on_map(map, tx, ty)
                    && std::find(tiles.begin(), tiles.end(), Corner{tx, ty}) == tiles.end()) {
                    tiles.push_back(Corner{tx, ty});
                }
            }
        }
    }
    std::vector<Corner> sound;
    for (const Corner& tile : tiles) {
        if (!is_wall(map, tile.x, tile.y)) {
            sound.push_back(tile);
        }
    }
    for (const Move& move : moves) {
        map.heights[map.index(move.at.x, move.at.y)] = move.to;
    }
    for (bool again = true; again;) {
        again = false;
        for (const Corner& tile : sound) {
            if (!is_wall(map, tile.x, tile.y)) {
                continue;
            }
            for (Move& move : moves) {
                const bool corner_of = move.at.x >= tile.x && move.at.x <= tile.x + 1
                                       && move.at.y >= tile.y && move.at.y <= tile.y + 1;
                if (corner_of && move.to != move.from) {
                    move.to = move.from;
                    map.heights[map.index(move.at.x, move.at.y)] = move.from;
                    again = true;
                }
            }
        }
    }
    return static_cast<int>(std::count_if(moves.begin(), moves.end(),
                                          [](const Move& move) { return move.to != move.from; }));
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

namespace {

/// The tiles that carry a plant already, of any kind: one lookup for a whole disc.
[[nodiscard]] std::vector<char> planted_tiles(const MapDoc& map) {
    std::vector<char> taken(
        static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height), 0);
    for (const MapScenery& plant : map.scenery) {
        if (on_map(map, plant.x, plant.y)) {
            taken[static_cast<std::size_t>(map.index(plant.x, plant.y))] = 1;
        }
    }
    return taken;
}

} // namespace

int add_scenery_brush(MapDoc& map, game::SceneryKind kind, int cx, int cy, int radius) {
    std::vector<char> taken = planted_tiles(map);
    int added = 0;
    for (const Corner& tile : brush_corners(map, cx, cy, radius)) { // row-major, on the map
        char& there = taken[static_cast<std::size_t>(map.index(tile.x, tile.y))];
        if (there == 0) {
            there = 1;
            MapScenery plant;
            plant.kind = kind;
            plant.x = tile.x;
            plant.y = tile.y;
            map.scenery.push_back(plant);
            ++added;
        }
    }
    return added;
}

float plant_drip_seconds(int radius) noexcept {
    const int width = (2 * std::clamp(radius, kBrushRadiusMin, kBrushRadiusMax)) + 1;
    return kPlantDripSeconds * static_cast<float>(kPlantDripWidth) / static_cast<float>(width);
}

PlantDrip plant_drip(int radius, std::uint64_t seed) {
    PlantDrip drip;
    drip.radius = std::clamp(radius, kBrushRadiusMin, kBrushRadiusMax);
    // The brush's own disc, whole: taken in the middle of a sheet just big enough to hold it.
    MapDoc sheet;
    sheet.width = (2 * drip.radius) + 1;
    sheet.height = sheet.width;
    drip.order = brush_corners(sheet, drip.radius, drip.radius, drip.radius);
    for (Corner& offset : drip.order) {
        offset.x -= drip.radius;
        offset.y -= drip.radius;
    }
    rng::SplitMix64 stream(seed);
    for (std::size_t left = drip.order.size(); left > 1; --left) { // Fisher-Yates
        std::swap(drip.order[left - 1],
                  drip.order[stream.bounded(static_cast<std::uint32_t>(left))]);
    }
    return drip;
}

bool drip_scenery(MapDoc& map, game::SceneryKind kind, PlantDrip& drip, int cx, int cy) {
    const std::vector<char> taken = planted_tiles(map);
    for (std::size_t tried = 0; tried < drip.order.size(); ++tried) {
        const Corner offset = drip.order[drip.next];
        drip.next = (drip.next + 1) % drip.order.size();
        const int x = cx + offset.x;
        const int y = cy + offset.y;
        if (on_map(map, x, y) && taken[static_cast<std::size_t>(map.index(x, y))] == 0) {
            MapScenery plant;
            plant.kind = kind;
            plant.x = x;
            plant.y = y;
            map.scenery.push_back(plant);
            return true;
        }
    }
    return false;
}

int remove_scenery_brush(MapDoc& map, int cx, int cy, int radius) {
    std::vector<char> under(
        static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height), 0);
    for (const Corner& tile : brush_corners(map, cx, cy, radius)) {
        under[static_cast<std::size_t>(map.index(tile.x, tile.y))] = 1;
    }
    const auto gone
        = std::remove_if(map.scenery.begin(), map.scenery.end(), [&](const MapScenery& plant) {
              return on_map(map, plant.x, plant.y)
                     && under[static_cast<std::size_t>(map.index(plant.x, plant.y))] != 0;
          });
    const int count = static_cast<int>(map.scenery.end() - gone);
    map.scenery.erase(gone, map.scenery.end());
    return count;
}

} // namespace protekt::app

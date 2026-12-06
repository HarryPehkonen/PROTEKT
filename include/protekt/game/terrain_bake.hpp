#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "protekt/game/climate.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/scene_data.hpp"
#include "protekt/game/site_ground.hpp"
#include "protekt/game/terrain_cache.hpp"
#include "protekt/sim/volume.hpp"

namespace protekt::game {

/// HOW MANY TERRAIN TILES HAVE BEEN MESHED, process-wide, since the program started.
/// `build_terrain` adds the window it builds (every frame, when there is no bake) and `TerrainBake`
/// adds each tile it builds (once, then again only when something that feeds that tile changes).
/// G47b's proof that the ground is no longer rebuilt every frame is this number standing still
/// while frames go by.
[[nodiscard]] std::uint64_t terrain_tiles_built() noexcept;
void count_terrain_tiles_built(std::uint64_t tiles) noexcept;

/// THE TERRAIN, BAKED (G47b). The ground mesh, its colours and its SMOOTHED NORMALS are built once
/// per tile and kept; a frame copies the window it draws out of the bake instead of building and
/// smoothing 6,724 tiles from the per-tile memo (`TerrainCache`) -- 11.2 ms of the 13.5 ms
/// `build_scene` at radius 40 (docs/FRAMECOST.md, G47a).
///
/// THE FRAME IS THE SAME BYTES. The bake is not an approximation of `build_terrain` followed by
/// `smooth_vertex_normals`; it is the same answer computed ahead of time, and the tests hold it to
/// that (`TerrainBake.*`: the vertex list, bit for bit, against the old path). Three things make
/// that true that a plain cache of the vertex list would not:
///   * THE EDGE RING. The live smoothing sees only the faces inside the window, so a vertex on the
///     window's border carries a normal blended from fewer faces than the same vertex in the
///     middle of the world. The bake holds the interior value (all four faces), and `append`
///     recomputes the border's own vertices from the faces inside THIS window each frame: ~330
///     tiles, not 6,724.
///   * SHARED CORNERS. Smoothing blends faces that share an exact position, so a unit or a volume
///     with a vertex exactly on a terrain corner (a volume's foot is drawn down to the lowest
///     corner of its tile) is blended with the ground there, and the ground with it. The bake takes
///     the terrain out of the frame's smoothing pass, so `find_shared`/`settle_shared` do that
///     blend for exactly those positions, from the same faces in the same order.
///   * FOG. The fog is the CAMERA's distance, not the ground's. The bake holds the ground with no
///     fog (as `build_terrain` makes it) and the caller fogs the copy, as it always has: 0.1-0.2
///     ms. No shader and no picture changes.
///
/// WHAT FEEDS A TILE, and what invalidates it, per tile:
///   * the tile's terrain type and its four corner heights, which come from the world (a map edit
///     installs a new ground and the editor makes a new `TerrainCache`: both are noticed through
///     `TerrainCache::serial` and `world::ground_epoch`, and each chunk of tiles is then CHECKED
///     against the cache before it is next drawn -- only the tiles whose answer changed are
///     rebuilt, and their 3x3 neighbours renormalised);
///   * a site (`SiteGroundMap`), a blocked tile, overhead shade (`ground_blocked`,
///     `ground_overhead`): these are SPARSE, so each frame builds the set of tiles they touch and
///     compares it with last frame's; a tile whose answer changed is rebuilt.
///   * the seed and the climate: a different one empties the bake (a climate is chosen per
///     battle, not per frame).
///
/// OWNED BY THE CALLER, like `TerrainCache`, and handed to `build_scene` as a non-owned pointer
/// (`SceneOptions::terrain_bake`). It only works WITH a `TerrainCache` for the same seed; without
/// one `build_scene` builds the ground the old way.
class TerrainBake final {
public:
    TerrainBake();
    ~TerrainBake();
    TerrainBake(const TerrainBake&) = delete;
    TerrainBake& operator=(const TerrainBake&) = delete;
    TerrainBake(TerrainBake&&) = delete;
    TerrainBake& operator=(TerrainBake&&) = delete;

    /// Appends the window's terrain to `out`: 6 vertices a tile in `build_terrain`'s order, with
    /// the normals the frame's smoothing pass would have left, EXCEPT where a unit or a volume
    /// shares a corner with the ground (`find_shared`), and with no fog (fog is 0, as built).
    void append(std::vector<SceneVertex>& out, const TerrainCache& cache, std::uint64_t seed,
                Climate climate, int centre_x, int centre_y, int radius, const SiteGroundMap& sites,
                std::span<const sim::PlacedVolume> volumes);

    /// A vertex of the rest of the world that sits exactly on a corner of the terrain just
    /// appended, and so is blended with it by smoothing.
    struct SharedCorner {
        std::size_t index{};           ///< into the frame's vertex list
        std::array<float, 3> normal{}; ///< the vertex's face normal before smoothing
        int tile_x{};                  ///< the terrain corner it sits on
        int tile_y{};
    };

    /// Finds them among the vertices [first, last) less the `skip` runs (which the smoothing pass
    /// leaves alone), BEFORE that pass runs, remembering their normals. Cheap when there are none
    /// (the usual case): one pair of float tests a vertex.
    [[nodiscard]] std::vector<SharedCorner> find_shared(std::span<const SceneVertex> vertices,
                                                        std::size_t first, std::size_t last,
                                                        std::span<const VertexRange> skip) const;

    /// AFTER the smoothing pass (which was run with the terrain range skipped): blends each shared
    /// position's terrain faces and the other world's faces together, exactly as the one pass over
    /// everything did, and writes the result to both.
    void settle_shared(std::vector<SceneVertex>& vertices, std::span<const SharedCorner> shared,
                       float crease_degrees) const;

    /// What the last `append` did, for the tests and the cost tool.
    struct Report {
        std::size_t tiles_built{};       ///< tiles whose mesh was built (new, or invalidated)
        std::size_t tiles_renormalled{}; ///< tiles whose smoothed normals were recomputed
        std::size_t border_vertices{};   ///< window-border vertices recomputed for this window
        std::size_t overlay_changes{};   ///< tiles invalidated because a site/volume answer moved
        std::size_t tiles_checked{};     ///< tiles compared with the ground after a map edit
        std::size_t tiles_held{};        ///< tiles the bake holds in all
        std::size_t shared_corners{};    ///< other-world vertices found on a terrain corner
    };
    [[nodiscard]] const Report& report() const noexcept;

    /// Drops everything; the next `append` bakes from nothing.
    void clear();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace protekt::game

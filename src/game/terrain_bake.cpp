#include "protekt/game/terrain_bake.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <unordered_map>

#include "protekt/game/atlas.hpp"
#include "protekt/game/blocked_ground.hpp"
#include "protekt/math/math.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::game {

namespace {

using math::Vec3;

/// The process-wide count `terrain_tiles_built` reads (a function's static: not a global variable).
std::atomic<std::uint64_t>& tiles_built_counter() noexcept {
    static std::atomic<std::uint64_t> counter{0};
    return counter;
}

constexpr int kChunkBits = 4;
constexpr int kChunkSide = 1 << kChunkBits; ///< tiles a chunk is wide
constexpr int kChunkTiles = kChunkSide * kChunkSide;
constexpr int kLattice = kChunkSide + 1; ///< tint corners a chunk is wide: the far edge's too

/// A tile's quad is two triangles over its corners (0 = (x, y), 1 = (x+1, y), 2 = (x+1, y+1),
/// 3 = (x, y+1)), in `build_terrain`'s order: 0 1 2, 0 2 3.
constexpr std::array<std::size_t, 6> kSlotCorner{0, 1, 2, 0, 2, 3};
constexpr std::array<int, 4> kCornerDx{0, 1, 1, 0};
constexpr std::array<int, 4> kCornerDy{0, 0, 1, 1};
/// The vertex slots that sit at each corner, ascending (the order the list holds them in).
constexpr std::array<std::array<int, 2>, 4> kSlotsAt{{{0, 3}, {1, -1}, {2, 4}, {5, -1}}};

constexpr Vec3 kNoGroundGain{1.0F, 1.0F, 1.0F};

enum : std::uint8_t { kBlockedBit = 1, kOverheadBit = 2, kSiteBit = 4 };
constexpr unsigned kSiteKindShift = 4;

/// The normal of one terrain quad (`build_terrain`'s own: the cross product of the diagonals).
Vec3 terrain_normal(const Vec3& p00, const Vec3& p10, const Vec3& p11, const Vec3& p01) {
    const Vec3 across{p01[0] - p10[0], p01[1] - p10[1], p01[2] - p10[2]};
    const Vec3 along{p11[0] - p00[0], p11[1] - p00[1], p11[2] - p00[2]};
    return math::normalise(math::cross(across, along));
}

/// A triangle's weight in the smoothing pass: half the length of the cross product.
float triangle_weight(const Vec3& a, const Vec3& b, const Vec3& c) {
    const Vec3 ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const Vec3 ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    const Vec3 doubled = math::cross(ab, ac);
    return std::sqrt(math::dot(doubled, doubled)) * 0.5F;
}

/// One face's corner at a position, as the smoothing pass holds it.
struct Face {
    Vec3 normal{}; ///< unit
    float weight{};
};

/// THE BLEND, copied from `smooth_vertex_normals`'s run loop line for line (it is the same sum in
/// the same order; TerrainBake.* holds the two to the same bytes): `faces` are the corners at ONE
/// position in list order, `out[i]` is corner i's smoothed normal.
void blend(std::span<const Face> faces, float cos_crease, std::span<Vec3> out) {
    const std::size_t count = faces.size();
    if (count == 1) {
        out[0] = faces[0].normal;
        return;
    }
    std::array<Vec3, 8> small{};
    std::vector<Vec3> big(count > small.size() ? count : 0);
    const std::span<Vec3> sums
        = count > small.size() ? std::span<Vec3>(big) : std::span<Vec3>(small);
    const auto sum_of = [&](std::size_t i) -> Vec3& { return sums[i]; };
    for (std::size_t i = 0; i < count; ++i) {
        const Face& own = faces[i];
        for (std::size_t axis = 0; axis < 3; ++axis) {
            sum_of(i).at(axis) += own.normal.at(axis) * own.weight;
        }
        for (std::size_t j = i + 1; j < count; ++j) {
            const Face& other = faces[j];
            if (math::dot(own.normal, other.normal) >= cos_crease) {
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    sum_of(i).at(axis) += other.normal.at(axis) * other.weight;
                    sum_of(j).at(axis) += own.normal.at(axis) * own.weight;
                }
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const Vec3& sum = sum_of(i);
        const float length = std::sqrt(math::dot(sum, sum));
        out[i] = length > 0.0F ? Vec3{sum[0] / length, sum[1] / length, sum[2] / length}
                               : faces[i].normal;
    }
}

[[nodiscard]] std::uint64_t pack(int x, int y) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32U)
           | static_cast<std::uint32_t>(y);
}
[[nodiscard]] int unpack_x(std::uint64_t key) noexcept {
    return static_cast<int>(static_cast<std::uint32_t>(key >> 32U));
}
[[nodiscard]] int unpack_y(std::uint64_t key) noexcept {
    return static_cast<int>(static_cast<std::uint32_t>(key & 0xFFFFFFFFU));
}

struct TileRec {
    std::array<std::int16_t, 4> height{}; ///< the four corners, in the world's units
    std::uint8_t terrain{};
    std::uint8_t flags{}; ///< blocked / overhead / site (+ kind): what the sparse layers said
    bool geo{false};      ///< the mesh below is built and current
    bool smooth{false};   ///< the normals below are the smoothed ones, from current neighbours
    bool lit{false};      ///< the quad has a normal (a degenerate one is left unlit)
    Vec3 unit{};          ///< the quad's normal, unit length (as the smoothing pass reads it)
    float weight_a{};     ///< area weight of vertices 0 1 2
    float weight_b{};     ///< area weight of vertices 3 4 5
};

struct Chunk {
    std::array<TileRec, kChunkTiles> rec{};
    std::vector<SceneVertex> verts
        = std::vector<SceneVertex>(static_cast<std::size_t>(kChunkTiles) * 6U);
    std::vector<Vec3> tint{}; ///< kLattice x kLattice, filled on the chunk's first build
    std::uint64_t serial{0};
    std::uint64_t epoch{0};
};

[[nodiscard]] std::uint64_t chunk_key(int tx, int ty) noexcept {
    return pack(tx >> kChunkBits, ty >> kChunkBits);
}
[[nodiscard]] std::size_t local_of(int tx, int ty) noexcept {
    return (static_cast<std::size_t>(ty & (kChunkSide - 1)) * static_cast<std::size_t>(kChunkSide))
           + static_cast<std::size_t>(tx & (kChunkSide - 1));
}

/// What a tile's answer to the SPARSE layers is, packed. The one function the bake builds a tile
/// from and the overlay diff compares with, so they cannot disagree.
[[nodiscard]] std::uint8_t flags_of(std::span<const sim::PlacedVolume> volumes,
                                    const SiteGroundMap& sites, int tx, int ty) {
    std::uint8_t flags = 0;
    const bool blocked = ground_blocked(volumes, tx, ty);
    if (blocked) {
        flags |= kBlockedBit;
    }
    if (!blocked && ground_overhead(volumes, tx, ty)) {
        flags |= kOverheadBit;
    }
    const std::optional<SiteKind> site = sites.at(tx, ty);
    if (site.has_value()) {
        flags = static_cast<std::uint8_t>(flags | kSiteBit
                                          | (static_cast<unsigned>(*site) << kSiteKindShift));
    }
    return flags;
}

} // namespace

std::uint64_t terrain_tiles_built() noexcept {
    return tiles_built_counter().load(std::memory_order_relaxed);
}

void count_terrain_tiles_built(std::uint64_t tiles) noexcept {
    tiles_built_counter().fetch_add(tiles, std::memory_order_relaxed);
}

struct TerrainBake::Impl {
    std::unordered_map<std::uint64_t, std::unique_ptr<Chunk>> chunks;
    bool have_identity{false};
    std::uint64_t seed{};
    Climate climate{};
    /// last frame's sparse layers: (tile key, flags), sorted by key
    std::vector<std::pair<std::uint64_t, std::uint8_t>> overlay;
    Report report;

    // ---- the frame being served (set by `append`, read by the helpers) ----
    const TerrainCache* cache{nullptr};
    std::span<const sim::PlacedVolume> volumes{};
    const SiteGroundMap* sites{nullptr};
    std::uint64_t serial{0};
    std::uint64_t epoch{0};
    int x0{0};
    int y0{0};
    int x1{-1};
    int y1{-1};
    std::size_t first_vertex{0};
    float cos_crease{};

    // ---- constant for an identity ----
    std::array<std::array<UvRect, kGroundVariantCount>, world::kTerrainCount> tiles{};
    std::array<UvRect, kSiteKindCount> site_tiles{};
    UvRect blocked_tile{};
    Vec3 base{};
    const ClimateLook* look{nullptr};

    Chunk* last_chunk{nullptr};
    std::uint64_t last_key{~0ULL};

    [[nodiscard]] int width() const noexcept { return x1 - x0 + 1; }
    [[nodiscard]] bool in_window(int tx, int ty) const noexcept {
        return tx >= x0 && tx <= x1 && ty >= y0 && ty <= y1;
    }

    void reset_identity(std::uint64_t new_seed, Climate new_climate) {
        chunks.clear();
        overlay.clear();
        last_chunk = nullptr;
        last_key = ~0ULL;
        seed = new_seed;
        climate = new_climate;
        have_identity = true;
        const AtlasManifest& atlas = atlas_manifest();
        base = terrain_base_colour();
        look = &climate_look(climate);
        for (int t = 0; t < world::kTerrainCount; ++t) {
            for (int v = 0; v < kGroundVariantCount; ++v) {
                tiles.at(static_cast<std::size_t>(t)).at(static_cast<std::size_t>(v))
                    = atlas.rect(terrain_variant_name(static_cast<world::Terrain>(t), v));
            }
        }
        for (std::size_t kind = 0; kind < site_tiles.size(); ++kind) {
            site_tiles.at(kind) = atlas.rect(site_ground(static_cast<SiteKind>(kind)).tile);
        }
        blocked_tile = atlas.rect(kBlockedGroundTile);
        cos_crease = std::cos(kCreaseAngleDegrees * (math::kPi / 180.0F));
    }

    /// The chunk holding tile (tx, ty) if the bake has one. No check against the ground.
    [[nodiscard]] Chunk* find_chunk(int tx, int ty) {
        const std::uint64_t key = chunk_key(tx, ty);
        if (last_chunk != nullptr && key == last_key) {
            return last_chunk;
        }
        const auto it = chunks.find(key);
        Chunk* found = it == chunks.end() ? nullptr : it->second.get();
        if (found != nullptr) {
            last_key = key;
            last_chunk = found;
        }
        return found;
    }

    [[nodiscard]] std::uint8_t terrain_at(int tx, int ty) const noexcept {
        return static_cast<std::uint8_t>(cache->terrain(tx, ty));
    }

    /// A tile's record is current if it still matches what the world and the sparse layers say.
    [[nodiscard]] bool matches(const TileRec& rec, int tx, int ty) const {
        return rec.terrain == terrain_at(tx, ty) && rec.height[0] == cache->height_units(tx, ty)
               && rec.height[1] == cache->height_units(tx + 1, ty)
               && rec.height[2] == cache->height_units(tx + 1, ty + 1)
               && rec.height[3] == cache->height_units(tx, ty + 1)
               && rec.flags == flags_of(volumes, *sites, tx, ty);
    }

    /// Something that feeds tile (tx, ty) changed: its mesh is stale and so are the smoothed
    /// normals of every tile that shares a corner with it (the 3x3 round it).
    void invalidate(int tx, int ty) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                Chunk* chunk = find_chunk(tx + dx, ty + dy);
                if (chunk == nullptr) {
                    continue;
                }
                TileRec& rec = chunk->rec.at(local_of(tx + dx, ty + dy));
                rec.smooth = false;
                if (dx == 0 && dy == 0) {
                    rec.geo = false;
                }
            }
        }
    }

    /// The chunk for tile (tx, ty), made if it is new, and CHECKED against the ground if the ground
    /// has been replaced since it was last looked at: only the tiles whose answer moved are
    /// invalidated.
    [[nodiscard]] Chunk& chunk_for(int tx, int ty) {
        const std::uint64_t key = chunk_key(tx, ty);
        Chunk* chunk = nullptr;
        if (last_chunk != nullptr && key == last_key) {
            chunk = last_chunk;
        } else {
            std::unique_ptr<Chunk>& slot = chunks[key];
            if (slot == nullptr) {
                slot = std::make_unique<Chunk>();
                slot->serial = serial;
                slot->epoch = epoch;
            }
            chunk = slot.get();
            last_key = key;
            last_chunk = chunk;
        }
        if (chunk->serial != serial || chunk->epoch != epoch) {
            const int ox = (tx >> kChunkBits) << kChunkBits;
            const int oy = (ty >> kChunkBits) << kChunkBits;
            chunk->serial = serial;
            chunk->epoch = epoch;
            for (int ly = 0; ly < kChunkSide; ++ly) {
                for (int lx = 0; lx < kChunkSide; ++lx) {
                    const TileRec& rec = chunk->rec.at(local_of(ox + lx, oy + ly));
                    if (rec.geo) {
                        ++report.tiles_checked;
                        if (!matches(rec, ox + lx, oy + ly)) {
                            invalidate(ox + lx, oy + ly);
                        }
                    }
                }
            }
        }
        return *chunk;
    }

    /// Every corner of the chunk's tint lattice, once: `ground_tint` is asked once per unique
    /// corner (a quarter of what the per-tile build asked), and never again for this chunk.
    void ensure_tint(Chunk& chunk, int ox, int oy) const {
        if (!chunk.tint.empty()) {
            return;
        }
        chunk.tint.reserve(static_cast<std::size_t>(kLattice) * kLattice);
        for (int ly = 0; ly < kLattice; ++ly) {
            for (int lx = 0; lx < kLattice; ++lx) {
                chunk.tint.push_back(ground_tint(seed, ox + lx, oy + ly));
            }
        }
    }

    /// Builds tile (tx, ty)'s mesh: `build_terrain`'s per-tile body, with the tint from the
    /// lattice.
    void build_geometry(Chunk& chunk, int tx, int ty) {
        const int ox = (tx >> kChunkBits) << kChunkBits;
        const int oy = (ty >> kChunkBits) << kChunkBits;
        ensure_tint(chunk, ox, oy);
        TileRec& rec = chunk.rec.at(local_of(tx, ty));
        const world::Terrain terrain = cache->terrain(tx, ty);
        const std::uint8_t flags = flags_of(volumes, *sites, tx, ty);
        const bool blocked = (flags & kBlockedBit) != 0;
        const bool has_site = (flags & kSiteBit) != 0;
        const UvRect& tile
            = blocked    ? blocked_tile
              : has_site ? site_tiles.at(static_cast<std::size_t>(flags >> kSiteKindShift) & 3U)
                         : tiles.at(static_cast<std::size_t>(terrain))
                               .at(static_cast<std::size_t>(variant_index(terrain, tx, ty)));
        const auto metres = [&](int x, int y) {
            return static_cast<float>(cache->height_units(x, y)) * kMetresPerHeightUnit;
        };
        const float x0m = static_cast<float>(tx) * kMetresPerTile;
        const float x1m = static_cast<float>(tx + 1) * kMetresPerTile;
        const float z0m = static_cast<float>(ty) * kMetresPerTile;
        const float z1m = static_cast<float>(ty + 1) * kMetresPerTile;
        const Vec3 p00{x0m, metres(tx, ty), z0m};
        const Vec3 p10{x1m, metres(tx + 1, ty), z0m};
        const Vec3 p11{x1m, metres(tx + 1, ty + 1), z1m};
        const Vec3 p01{x0m, metres(tx, ty + 1), z1m};
        const float shade = (flags & kOverheadBit) != 0 ? kOverheadShade : 1.0F;
        const bool painted = blocked || has_site;
        const int orientation = painted ? 0 : orientation_index(terrain, tx, ty);
        const Vec3 normal = terrain_normal(p00, p10, p11, p01);
        const std::array<Vec3, 4> corners{p00, p10, p11, p01};
        std::array<SceneVertex, 4> v{};
        for (std::size_t k = 0; k < 4; ++k) {
            const std::size_t lx
                = static_cast<std::size_t>(tx - ox) + static_cast<std::size_t>(kCornerDx.at(k));
            const std::size_t ly
                = static_cast<std::size_t>(ty - oy) + static_cast<std::size_t>(kCornerDy.at(k));
            const Vec3 tint = chunk.tint.at((ly * static_cast<std::size_t>(kLattice)) + lx);
            const Vec3& gain
                = painted ? kNoGroundGain : look->ground_gain.at(static_cast<std::size_t>(terrain));
            const Vec3 colour{base[0] * tint[0] * gain[0] * shade,
                              base[1] * tint[1] * gain[1] * shade,
                              base[2] * tint[2] * gain[2] * shade};
            const auto uv = oriented_corner_uv(tile, orientation, static_cast<int>(k));
            v.at(k) = SceneVertex{corners.at(k), colour, 1.0F, uv.at(0), uv.at(1), 0.0F, normal};
        }
        const std::span<SceneVertex> out
            = std::span<SceneVertex>(chunk.verts).subspan(local_of(tx, ty) * 6U, 6U);
        for (std::size_t slot = 0; slot < 6; ++slot) {
            out[slot] = v.at(kSlotCorner.at(slot));
        }
        // what the smoothing pass would read off this face
        const float length = std::sqrt(math::dot(normal, normal));
        rec.lit = length > 0.0F;
        rec.unit
            = rec.lit ? Vec3{normal[0] / length, normal[1] / length, normal[2] / length} : Vec3{};
        rec.weight_a = triangle_weight(out[0].position, out[1].position, out[2].position);
        rec.weight_b = triangle_weight(out[3].position, out[4].position, out[5].position);
        rec.terrain = static_cast<std::uint8_t>(terrain);
        rec.flags = flags;
        rec.height = {cache->height_units(tx, ty), cache->height_units(tx + 1, ty),
                      cache->height_units(tx + 1, ty + 1), cache->height_units(tx, ty + 1)};
        rec.geo = true;
        rec.smooth = false;
        ++report.tiles_built;
        count_terrain_tiles_built(1);
    }

    /// One face of a position's group, with where it came from.
    struct Member {
        Face face{};
        int tile_x{};
        int tile_y{};
        int slot{};
    };

    /// The faces at position (px, py) in LIST ORDER: the four tiles round it in row order, and in
    /// each the slots at that corner in ascending order. `restricted` keeps only the tiles inside
    /// the window being drawn, which is what the live pass sees.
    std::size_t gather(int px, int py, bool restricted, std::array<Member, 6>& group) {
        std::size_t count = 0;
        for (int qy = py - 1; qy <= py; ++qy) {
            for (int qx = px - 1; qx <= px; ++qx) {
                if (restricted && !in_window(qx, qy)) {
                    continue;
                }
                Chunk* chunk = find_chunk(qx, qy);
                if (chunk == nullptr) {
                    continue;
                }
                const TileRec& rec = chunk->rec.at(local_of(qx, qy));
                if (!rec.geo || !rec.lit) {
                    continue;
                }
                const int dx = px - qx;
                const int dy = py - qy;
                const std::size_t corner
                    = dy == 0 ? static_cast<std::size_t>(dx) : (dx == 1 ? 2U : 3U);
                for (const int slot : kSlotsAt.at(corner)) {
                    if (slot < 0) {
                        continue;
                    }
                    group.at(count++) = Member{
                        Face{rec.unit, slot < 3 ? rec.weight_a : rec.weight_b}, qx, qy, slot};
                }
            }
        }
        return count;
    }

    /// Smooths every window tile whose normals are stale, from the tiles round it (all of which
    /// exist: `append` built the ring beyond the window first). Each corner position is worked
    /// once and written to every stale tile that owns a vertex there.
    void smooth_pending() {
        std::vector<std::pair<int, int>> pending;
        for (int ty = y0; ty <= y1; ++ty) {
            for (int tx = x0; tx <= x1; ++tx) {
                const Chunk* chunk = find_chunk(tx, ty);
                if (!chunk->rec.at(local_of(tx, ty)).smooth) {
                    pending.emplace_back(tx, ty);
                }
            }
        }
        if (pending.empty()) {
            return;
        }
        const int w = width() + 1;
        std::vector<std::uint8_t> done(
            static_cast<std::size_t>(w) * static_cast<std::size_t>(y1 - y0 + 2), 0);
        std::array<Member, 6> group{};
        std::array<Face, 6> faces{};
        std::array<Vec3, 6> result{};
        for (const auto& [tx, ty] : pending) {
            for (std::size_t c = 0; c < 4; ++c) {
                const int px = tx + kCornerDx.at(c);
                const int py = ty + kCornerDy.at(c);
                std::uint8_t& mark
                    = done.at((static_cast<std::size_t>(py - y0) * static_cast<std::size_t>(w))
                              + static_cast<std::size_t>(px - x0));
                if (mark != 0) {
                    continue;
                }
                mark = 1;
                const std::size_t count = gather(px, py, false, group);
                if (count == 0) {
                    continue;
                }
                for (std::size_t i = 0; i < count; ++i) {
                    faces.at(i) = group.at(i).face;
                }
                blend(std::span<const Face>(faces.data(), count), cos_crease,
                      std::span<Vec3>(result.data(), count));
                for (std::size_t i = 0; i < count; ++i) {
                    const Member& m = group.at(i);
                    if (!in_window(m.tile_x, m.tile_y)) {
                        continue;
                    }
                    Chunk* chunk = find_chunk(m.tile_x, m.tile_y);
                    if (chunk->rec.at(local_of(m.tile_x, m.tile_y)).smooth) {
                        continue; // already right; and not ours to write
                    }
                    chunk->verts
                        .at((local_of(m.tile_x, m.tile_y) * 6U) + static_cast<std::size_t>(m.slot))
                        .normal
                        = result.at(i);
                }
            }
        }
        for (const auto& [tx, ty] : pending) {
            find_chunk(tx, ty)->rec.at(local_of(tx, ty)).smooth = true;
        }
        report.tiles_renormalled = pending.size();
    }
};

TerrainBake::TerrainBake() : impl_(std::make_unique<Impl>()) {}
TerrainBake::~TerrainBake() = default;

const TerrainBake::Report& TerrainBake::report() const noexcept { return impl_->report; }

void TerrainBake::clear() {
    impl_->chunks.clear();
    impl_->overlay.clear();
    impl_->have_identity = false;
    impl_->last_chunk = nullptr;
    impl_->last_key = ~0ULL;
}

void TerrainBake::append(std::vector<SceneVertex>& out, const TerrainCache& cache,
                         std::uint64_t seed, Climate climate, int centre_x, int centre_y,
                         int radius, const SiteGroundMap& sites,
                         std::span<const sim::PlacedVolume> volumes) {
    Impl& s = *impl_;
    using Member = Impl::Member;
    s.report = Report{};
    if (!s.have_identity || s.seed != seed || s.climate != climate) {
        s.reset_identity(seed, climate);
    }
    s.cache = &cache;
    s.sites = &sites;
    s.volumes = volumes;
    s.serial = cache.serial();
    s.epoch = world::ground_epoch();

    // ---- the sparse layers: which tiles a volume or a site touches, and what they say ----
    std::vector<std::uint64_t> keys;
    for (const sim::PlacedVolume& placed : volumes) {
        const sim::SolidMask& extent = placed.volume.extent;
        const int wide = placed.turned ? extent.height : extent.width;
        const int deep = placed.turned ? extent.width : extent.height;
        for (int ty = placed.y; ty < placed.y + deep; ++ty) {
            for (int tx = placed.x; tx < placed.x + wide; ++tx) {
                if (sim::placed_solid_at(placed, tx, ty)) {
                    keys.push_back(pack(tx, ty));
                }
            }
        }
    }
    for (const auto& entry : sites.tiles()) {
        keys.push_back(pack(entry.first.first, entry.first.second));
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    std::vector<std::pair<std::uint64_t, std::uint8_t>> overlay;
    overlay.reserve(keys.size());
    for (const std::uint64_t key : keys) {
        overlay.emplace_back(key, flags_of(volumes, sites, unpack_x(key), unpack_y(key)));
    }
    {
        // a tile on either side that the other lacks, or on both with another answer, is stale
        std::size_t a = 0;
        std::size_t b = 0;
        const auto& before = s.overlay;
        const auto stale = [&](std::uint64_t key) {
            s.invalidate(unpack_x(key), unpack_y(key));
            ++s.report.overlay_changes;
        };
        while (a < before.size() || b < overlay.size()) {
            if (b == overlay.size() || (a < before.size() && before[a].first < overlay[b].first)) {
                stale(before[a++].first);
            } else if (a == before.size() || overlay[b].first < before[a].first) {
                stale(overlay[b++].first);
            } else {
                if (before[a].second != overlay[b].second) {
                    stale(overlay[b].first);
                }
                ++a;
                ++b;
            }
        }
    }
    s.overlay = std::move(overlay);

    // ---- the window, and the ring of tiles one beyond it that smoothing needs to see ----
    s.x0 = centre_x - radius - 1;
    s.x1 = centre_x + radius;
    s.y0 = centre_y - radius - 1;
    s.y1 = centre_y + radius;
    for (int ty = s.y0 - 1; ty <= s.y1 + 1; ++ty) {
        for (int tx = s.x0 - 1; tx <= s.x1 + 1; ++tx) {
            Chunk& chunk = s.chunk_for(tx, ty);
            if (!chunk.rec.at(local_of(tx, ty)).geo) {
                s.build_geometry(chunk, tx, ty);
            }
        }
    }
    s.smooth_pending();

    // ---- copy the window, a row of a chunk at a time ----
    const int width = s.width();
    s.first_vertex = out.size();
    // The window, and room for the rest of the frame after it: a vector reserved to exactly the
    // ground reallocates (and copies the whole ground) on the first sky vertex pushed.
    const std::size_t window_vertices
        = static_cast<std::size_t>(width) * static_cast<std::size_t>(s.y1 - s.y0 + 1) * 6U;
    out.reserve(out.size() + window_vertices + (window_vertices / 3U) + 16384U);
    for (int ty = s.y0; ty <= s.y1; ++ty) {
        int tx = s.x0;
        while (tx <= s.x1) {
            Chunk* chunk = s.find_chunk(tx, ty);
            const int run = std::min(s.x1 - tx + 1, kChunkSide - (tx & (kChunkSide - 1)));
            const auto first
                = chunk->verts.begin() + static_cast<std::ptrdiff_t>(local_of(tx, ty) * 6U);
            out.insert(out.end(), first, first + (static_cast<std::ptrdiff_t>(run) * 6));
            tx += run;
        }
    }

    // ---- the border: this window's own faces, which are fewer than the interior's ----
    std::array<Member, 6> group{};
    std::array<Face, 6> faces{};
    std::array<Vec3, 6> result{};
    const auto border_position = [&](int px, int py) {
        return px == s.x0 || px == s.x1 + 1 || py == s.y0 || py == s.y1 + 1;
    };
    const auto fix_border = [&](int tx, int ty) {
        for (std::size_t c = 0; c < 4; ++c) {
            const int px = tx + kCornerDx.at(c);
            const int py = ty + kCornerDy.at(c);
            if (!border_position(px, py)) {
                continue;
            }
            const std::size_t count = s.gather(px, py, true, group);
            for (std::size_t i = 0; i < count; ++i) {
                faces.at(i) = group.at(i).face;
            }
            blend(std::span<const Face>(faces.data(), count), s.cos_crease,
                  std::span<Vec3>(result.data(), count));
            for (std::size_t i = 0; i < count; ++i) {
                const Member& m = group.at(i);
                if (m.tile_x != tx || m.tile_y != ty) {
                    continue; // each tile on the border does its own
                }
                const std::size_t at
                    = s.first_vertex
                      + ((static_cast<std::size_t>(ty - s.y0) * static_cast<std::size_t>(width)
                          + static_cast<std::size_t>(tx - s.x0))
                         * 6U)
                      + static_cast<std::size_t>(m.slot);
                out.at(at).normal = result.at(i);
                ++s.report.border_vertices;
            }
        }
    };
    for (int ty = s.y0; ty <= s.y1; ++ty) {
        if (ty == s.y0 || ty == s.y1) {
            for (int tx = s.x0; tx <= s.x1; ++tx) {
                fix_border(tx, ty);
            }
        } else {
            fix_border(s.x0, ty);
            fix_border(s.x1, ty);
        }
    }
    s.report.tiles_held = s.chunks.size() * static_cast<std::size_t>(kChunkTiles);
}

std::vector<TerrainBake::SharedCorner>
TerrainBake::find_shared(std::span<const SceneVertex> vertices, std::size_t first, std::size_t last,
                         std::span<const VertexRange> skip) const {
    Impl& s = *impl_; // the report is the bake's own scratch: a const frame step may note it
    std::vector<SharedCorner> found;
    last = std::min(last, vertices.size());
    std::size_t next_skip = 0;
    for (std::size_t i = first; i < last; ++i) {
        while (next_skip < skip.size() && skip[next_skip].last <= i) {
            ++next_skip;
        }
        if (next_skip < skip.size() && i >= skip[next_skip].first) {
            i = skip[next_skip].last - 1;
            continue;
        }
        const SceneVertex& v = vertices[i];
        const float fx = v.position[0] / kMetresPerTile;
        const float fz = v.position[2] / kMetresPerTile;
        const float tx = std::floor(fx);
        const float ty = std::floor(fz);
        if (tx != fx || ty != fz) {
            continue;
        }
        const int cx = static_cast<int>(tx);
        const int cy = static_cast<int>(ty);
        if (cx < s.x0 || cx > s.x1 + 1 || cy < s.y0 || cy > s.y1 + 1) {
            continue;
        }
        const float length = std::sqrt(math::dot(v.normal, v.normal));
        if (!(length > 0.0F)) {
            continue; // not lit: the smoothing pass leaves it alone
        }
        if (static_cast<float>(s.cache->height_units(cx, cy)) * kMetresPerHeightUnit
            != v.position[1]) {
            continue;
        }
        found.push_back(SharedCorner{i, v.normal, cx, cy});
    }
    s.report.shared_corners = found.size();
    return found;
}

void TerrainBake::settle_shared(std::vector<SceneVertex>& vertices,
                                std::span<const SharedCorner> shared, float crease_degrees) const {
    Impl& s = *impl_;
    if (shared.empty()) {
        return;
    }
    const float cos_crease = std::cos(crease_degrees * (math::kPi / 180.0F));
    std::vector<SharedCorner> order(shared.begin(), shared.end());
    std::sort(order.begin(), order.end(), [](const SharedCorner& l, const SharedCorner& r) {
        if (l.tile_y != r.tile_y) {
            return l.tile_y < r.tile_y;
        }
        if (l.tile_x != r.tile_x) {
            return l.tile_x < r.tile_x;
        }
        return l.index < r.index;
    });
    const int width = s.width();
    std::array<Impl::Member, 6> terrain{};
    std::vector<Face> faces;
    std::vector<Vec3> result;
    std::size_t at = 0;
    while (at < order.size()) {
        std::size_t end = at + 1;
        while (end < order.size() && order[end].tile_x == order[at].tile_x
               && order[end].tile_y == order[at].tile_y) {
            ++end;
        }
        const std::size_t count = s.gather(order[at].tile_x, order[at].tile_y, true, terrain);
        faces.clear();
        for (std::size_t i = 0; i < count; ++i) {
            faces.push_back(terrain.at(i).face);
        }
        for (std::size_t k = at; k < end; ++k) {
            const SharedCorner& corner = order[k];
            const std::size_t triangle = corner.index - (corner.index % 3U);
            const float length = std::sqrt(math::dot(corner.normal, corner.normal));
            faces.push_back(Face{Vec3{corner.normal[0] / length, corner.normal[1] / length,
                                      corner.normal[2] / length},
                                 triangle_weight(vertices.at(triangle).position,
                                                 vertices.at(triangle + 1).position,
                                                 vertices.at(triangle + 2).position)});
        }
        result.assign(faces.size(), Vec3{});
        blend(faces, cos_crease, result);
        for (std::size_t i = 0; i < count; ++i) {
            const Impl::Member& m = terrain.at(i);
            const std::size_t index
                = s.first_vertex
                  + ((static_cast<std::size_t>(m.tile_y - s.y0) * static_cast<std::size_t>(width)
                      + static_cast<std::size_t>(m.tile_x - s.x0))
                     * 6U)
                  + static_cast<std::size_t>(m.slot);
            vertices.at(index).normal = result.at(i);
        }
        for (std::size_t k = at; k < end; ++k) {
            vertices.at(order[k].index).normal = result.at(count + (k - at));
        }
        at = end;
    }
}

} // namespace protekt::game

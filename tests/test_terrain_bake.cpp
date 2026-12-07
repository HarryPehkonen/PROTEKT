// THE TERRAIN BAKE (G47b). The ground's mesh and smoothed normals are built once per tile and
// copied per frame (game/terrain_bake.hpp). Harri's acceptance: the ground looks the same, costs a
// fraction, and editing a map still feels immediate. "Looks the same" is held here the way this
// project holds everything: the VERTEX LIST, bit for bit, against the old path that builds and
// smooths the ground every frame -- through the border ring, a volume's foot on the ground, a site
// that comes and goes, and a map edit.
#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "protekt/app/map_file.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/terrain_bake.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace protekt {
namespace {

[[nodiscard]] app::MapDoc proving_ground() {
    const app::MapParse parsed
        = app::load_map_file(std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map");
    EXPECT_TRUE(parsed.ok) << parsed.error;
    return parsed.map;
}

[[nodiscard]] sim::Sim battle_on(const app::MapDoc& map) {
    return sim::Sim::create(
        sim::skirmish(map.seed, app::map_scenario_data(map, sim::default_data())));
}

[[nodiscard]] game::SceneOptions looking_at(std::uint64_t seed, float tile_x, float tile_y,
                                            int radius) {
    game::SceneOptions o;
    o.seed = seed;
    o.radius_tiles = radius;
    o.camera.x = tile_x * game::kMetresPerTile;
    o.camera.z = tile_y * game::kMetresPerTile;
    o.camera.y = 8.0F;
    o.show_ship_gauge = false;
    o.show_ledger = false;
    return o;
}

/// A vertex as its thirteen 32-bit words: bytes, so a NaN or a -0.0 is not "equal" by accident.
using Words = std::array<std::uint32_t, sizeof(game::SceneVertex) / sizeof(std::uint32_t)>;
static_assert(sizeof(game::SceneVertex) == 13U * sizeof(std::uint32_t));

/// The first index at which the two lists differ (bytes, not "close"), or -1 when they are one
/// list.
[[nodiscard]] long first_difference(const std::vector<game::SceneVertex>& a,
                                    const std::vector<game::SceneVertex>& b) {
    if (a.size() != b.size()) {
        return static_cast<long>(std::min(a.size(), b.size()));
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::bit_cast<Words>(a.at(i)) != std::bit_cast<Words>(b.at(i))) {
            return static_cast<long>(i);
        }
    }
    return -1;
}

/// One frame twice: the ground built every frame, and the ground from `bake`. Everything else in
/// the frame is the same call. Returns the baked scene; fails with the first differing vertex.
game::Scene baked_frame_equals_old(const sim::Sim& sim, game::SceneOptions options,
                                   const game::TerrainCache& cache, game::TerrainBake& bake,
                                   const std::string& what) {
    options.terrain = &cache;
    options.terrain_bake = nullptr;
    const game::Scene old = game::build_scene(sim, options, {});
    options.terrain_bake = &bake;
    game::Scene baked = game::build_scene(sim, options, {});
    const long at = first_difference(old.vertices, baked.vertices);
    EXPECT_EQ(at, -1L) << what << ": vertex " << at << " of " << old.vertices.size() << " (old) / "
                       << baked.vertices.size() << " (baked) differs";
    return baked;
}

TEST(TerrainBake, AFrameFromTheBakeIsTheOldFramesBytes_OnSeedGroundAcrossClimates) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    for (const game::Climate climate : {game::Climate::Temperate, game::Climate::Sand,
                                        game::Climate::Ice, game::Climate::Regolith}) {
        game::TerrainBake bake;
        // the window slides a tile at a time, jumps, and sits still: the ring changes under it
        for (const auto& [x, y] :
             {std::pair{60.4F, 70.6F}, std::pair{61.4F, 70.6F}, std::pair{61.4F, 71.6F},
              std::pair{120.0F, 30.0F}, std::pair{120.0F, 30.0F}, std::pair{5.5F, 3.5F}}) {
            game::SceneOptions o = looking_at(42, x, y, 14);
            o.climate = climate;
            baked_frame_equals_old(sim, o, cache, bake,
                                   "climate " + std::to_string(static_cast<int>(climate)) + " at "
                                       + std::to_string(x) + "," + std::to_string(y));
        }
    }
}

TEST(TerrainBake, AFrameFromTheBakeIsTheOldFramesBytes_OnTheProvingGroundWithItsVolumes) {
    const app::MapDoc map = proving_ground();
    const world::ScopedGround guard(app::map_ground(map));
    const sim::Sim sim = battle_on(map);
    ASSERT_FALSE(sim.volumes().empty());
    const game::TerrainCache cache{map.seed};
    game::TerrainBake bake;
    std::size_t shared = 0;
    // every window over the map's middle: the kerb's feet land on terrain corners somewhere here
    for (int y = 8; y < map.height; y += 9) {
        for (int x = 8; x < map.width; x += 11) {
            game::SceneOptions o = looking_at(map.seed, static_cast<float>(x) + 0.5F,
                                              static_cast<float>(y) + 0.5F, 16);
            o.climate = map.climate;
            (void)baked_frame_equals_old(sim, o, cache, bake,
                                         "proving ground at " + std::to_string(x) + ","
                                             + std::to_string(y));
            shared += bake.report().shared_corners;
        }
    }
    EXPECT_GT(shared, 0U) << "no volume ever stood on a terrain corner here, so the shared-corner "
                             "path was never run: this test proves nothing about it";
}

TEST(TerrainBake, TheGroundIsBuiltOnceAndNotAgainWhileTheWindowStandsStill) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    game::TerrainBake bake;
    game::SceneOptions o = looking_at(42, 60.5F, 60.5F, 20);
    o.terrain = &cache;
    o.terrain_bake = &bake;
    const std::uint64_t before = game::terrain_tiles_built();
    (void)game::build_scene(sim, o, {});
    const std::uint64_t first = game::terrain_tiles_built() - before;
    EXPECT_GT(first, 42U * 42U) << "the first frame bakes the window (and its ring)";
    for (int frame = 0; frame < 5; ++frame) {
        (void)game::build_scene(sim, o, {});
    }
    EXPECT_EQ(game::terrain_tiles_built() - before, first)
        << "five more frames over the same ground built terrain again: the per-frame rebuild "
           "G47a measured is still there";
    EXPECT_EQ(bake.report().tiles_built, 0U);
    EXPECT_EQ(bake.report().tiles_renormalled, 0U);
}

TEST(TerrainBake, WithoutABakeTheGroundIsBuiltEveryFrame_TheCounterSaysSo) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    game::SceneOptions o = looking_at(42, 60.5F, 60.5F, 20);
    o.terrain = &cache;
    const std::uint64_t before = game::terrain_tiles_built();
    for (int frame = 0; frame < 5; ++frame) {
        (void)game::build_scene(sim, o, {});
    }
    EXPECT_EQ(game::terrain_tiles_built() - before, 5U * 42U * 42U);
}

TEST(TerrainBake, MovingTheCameraOneTileBuildsOnlyTheRowThatCameIn) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    game::TerrainBake bake;
    game::SceneOptions o = looking_at(42, 60.5F, 60.5F, 20);
    o.terrain = &cache;
    o.terrain_bake = &bake;
    (void)game::build_scene(sim, o, {});
    o.camera.x += game::kMetresPerTile;
    (void)game::build_scene(sim, o, {});
    EXPECT_LE(bake.report().tiles_built, 2U * 44U) << "one new column of tiles, not the window";
    EXPECT_GT(bake.report().tiles_built, 0U);
}

[[nodiscard]] world::MapGround rolling_ground(int side) {
    world::MapGround g;
    g.width = side;
    g.height = side;
    g.tiles.resize(static_cast<std::size_t>(side) * static_cast<std::size_t>(side));
    g.solid.assign(g.tiles.size(), 0);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            world::Tile& t
                = g.tiles.at((static_cast<std::size_t>(y) * static_cast<std::size_t>(side))
                             + static_cast<std::size_t>(x));
            t.height = static_cast<std::int16_t>(((x * 7) % 23 + (y * 5) % 19) * 6);
            t.terrain = static_cast<world::Terrain>((x + 2 * y) % 4);
        }
    }
    return g;
}

TEST(TerrainBake, AMapEditRebuildsTheTilesItTouchedAndNoOthers_AndTheFrameStaysTheSame) {
    constexpr int kSide = 48;
    world::MapGround ground = rolling_ground(kSide);
    world::install_ground(ground);
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    game::TerrainBake bake;
    {
        const game::TerrainCache cache{42};
        game::SceneOptions o = looking_at(42, 24.5F, 24.5F, 12);
        baked_frame_equals_old(sim, o, cache, bake, "before the edit");
    }
    // RAISE ONE TILE, as the editor does: a new ground is installed and a new cache made. A tile's
    // height is the corner of the four tiles that meet there, so four tiles' meshes change and
    // the 4x4 block round them is renormalised.
    ground.tiles.at((24U * static_cast<std::size_t>(kSide)) + 24U).height += 80;
    world::install_ground(ground);
    {
        const game::TerrainCache cache{42};
        game::SceneOptions o = looking_at(42, 24.5F, 24.5F, 12);
        baked_frame_equals_old(sim, o, cache, bake, "after raising one tile");
        EXPECT_EQ(bake.report().tiles_built, 4U) << "one raised corner is four tiles' mesh";
        EXPECT_EQ(bake.report().tiles_renormalled, 16U);
        EXPECT_GT(bake.report().tiles_checked, 0U);
    }
    // PAINT ONE TILE'S TYPE: only that tile's own mesh (its texture) changes.
    ground.tiles.at((30U * static_cast<std::size_t>(kSide)) + 20U).terrain = world::Terrain::Crater;
    world::install_ground(ground);
    {
        const game::TerrainCache cache{42};
        game::SceneOptions o = looking_at(42, 24.5F, 24.5F, 12);
        baked_frame_equals_old(sim, o, cache, bake, "after painting one tile");
        EXPECT_EQ(bake.report().tiles_built, 1U);
    }
    // NOTHING CHANGED but the cache was remade (the editor remakes it on every edit, a pool
    // paint included): the tiles are CHECKED, none rebuilt.
    {
        const game::TerrainCache cache{42};
        game::SceneOptions o = looking_at(42, 24.5F, 24.5F, 12);
        baked_frame_equals_old(sim, o, cache, bake, "after an edit that changed no ground");
        EXPECT_EQ(bake.report().tiles_built, 0U);
        EXPECT_GT(bake.report().tiles_checked, 0U);
    }
    world::clear_ground();
}

TEST(TerrainBake, ASiteThatComesAndGoesRepaintsItsTilesAndOnlyThose) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    ASSERT_FALSE(sim.pools().empty());
    const game::TerrainCache cache{42};
    game::TerrainBake bake;
    const sim::Pool& pool = sim.pools().front();
    game::SceneOptions o = looking_at(42, static_cast<float>(pool.tile_x) + 0.5F,
                                      static_cast<float>(pool.tile_y) + 0.5F, 10);
    o.show_pools = false;
    baked_frame_equals_old(sim, o, cache, bake, "pools off");
    o.show_pools = true;
    baked_frame_equals_old(sim, o, cache, bake, "pools on");
    EXPECT_EQ(bake.report().tiles_built, 25U) << "a pool alters a 5x5 patch, no more";
    EXPECT_GE(bake.report().overlay_changes, 25U) << "every pool's patch, in view or not";
    o.show_pools = false;
    baked_frame_equals_old(sim, o, cache, bake, "pools off again");
    EXPECT_EQ(bake.report().tiles_built, 25U);
}

TEST(TerrainBake, ADifferentClimateOrSeedEmptiesTheBake) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    game::TerrainBake bake;
    game::SceneOptions o = looking_at(42, 60.5F, 60.5F, 8);
    baked_frame_equals_old(sim, o, cache, bake, "temperate");
    o.climate = game::Climate::Ice;
    baked_frame_equals_old(sim, o, cache, bake, "ice");
    EXPECT_EQ(bake.report().tiles_built, 20U * 20U) << "a new look is rebuilt, ring and all";
}

TEST(TerrainBake, WithACacheOfAnotherSeedTheGroundIsBuiltTheOldWay) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{7};
    game::TerrainBake bake;
    game::SceneOptions o = looking_at(42, 60.5F, 60.5F, 8);
    o.terrain = &cache;
    o.terrain_bake = &bake;
    (void)game::build_scene(sim, o, {});
    EXPECT_EQ(bake.report().tiles_held, 0U) << "a cache that is not this seed's feeds nothing";
}

// G50: THE BAKE SURVIVES A NEW SUN. The light is in the fragment shader (`u_sun_direction`) and the
// bake stores NORMALS, not lit colours, so a different time of day -- a different sun angle, sky,
// fog -- must not invalidate a baked tile. The proof is the counters: every preset, and a clock
// that moves every frame, rebuild and renormalise nothing, and the baked frame is still the old
// frame's bytes.
TEST(TerrainBake, ANewSunAngleOrATimeOfDayThatMovesRebuildsNoTile) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    game::TerrainBake bake;
    game::SceneOptions o = looking_at(42, 60.5F, 60.5F, 8);
    baked_frame_equals_old(sim, o, cache, bake, "noon");
    o.terrain = &cache;
    o.terrain_bake = &bake;
    const std::uint64_t before = game::terrain_tiles_built();
    for (const game::TimeOfDay preset :
         {game::TimeOfDay::Dawn, game::TimeOfDay::Morning, game::TimeOfDay::Afternoon,
          game::TimeOfDay::Dusk, game::TimeOfDay::Night, game::TimeOfDay::Noon}) {
        o.day_time = game::preset_time(preset);
        (void)game::build_scene(sim, o, {});
        EXPECT_EQ(bake.report().tiles_built, 0U) << game::time_of_day_name(preset);
        EXPECT_EQ(bake.report().tiles_renormalled, 0U) << game::time_of_day_name(preset);
    }
    for (int frame = 0; frame < 40; ++frame) { // a day that runs: the sun moves every frame
        o.day_time = static_cast<float>(frame) / 40.0F;
        (void)game::build_scene(sim, o, {});
        EXPECT_EQ(bake.report().tiles_built, 0U) << "frame " << frame;
    }
    EXPECT_EQ(game::terrain_tiles_built(), before) << "no ground was built for any of it";
    // ...and the baked frame under a non-noon sun is still the old path's frame, bit for bit.
    game::SceneOptions dusk = looking_at(42, 60.5F, 60.5F, 8);
    dusk.day_time = game::preset_time(game::TimeOfDay::Dusk);
    baked_frame_equals_old(sim, dusk, cache, bake, "dusk");
    dusk.day_time = game::preset_time(game::TimeOfDay::Night);
    baked_frame_equals_old(sim, dusk, cache, bake, "night");
}

} // namespace
} // namespace protekt

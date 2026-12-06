// G49a: SCENERY -- plants in the map, drawn and nothing else. A map's `[[scenery]]` tables are a
// document's data: read, written back and reread to the same kinds at the same places. Nothing
// here blocks anything; `blocking` is parsed and stored and obeyed by no one.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/app/map_file.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/scenery.hpp"
#include "protekt/game/terrain_bake.hpp"
#include "protekt/game/terrain_cache.hpp"
#include "protekt/game/vehicle_shape.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

namespace {

namespace app = protekt::app;
namespace game = protekt::game;
namespace sim = protekt::sim;

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string proving_ground_with(const std::string& extra) {
    return slurp(std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map") + extra;
}

constexpr const char* kThreeKinds = "\n[[scenery]]\nkind = \"tree\"\nx = 10\ny = 12\n"
                                    "\n[[scenery]]\nkind = \"rock\"\nx = 11\ny = 12\nturned = 2\n"
                                    "\n[[scenery]]\nkind = \"shrub\"\nx = 12\ny = 13\n";

// THE RED (written before any of the feature existed): the file below is refused today because
// `[[scenery]]` is an unknown table.
TEST(Scenery, ThreeKindsRoundTripThroughSaveAndLoad) {
    const std::string text = proving_ground_with(kThreeKinds);
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;

    const std::filesystem::path path
        = std::filesystem::temp_directory_path() / "protekt_g49a_scenery.map";
    const app::MapSave saved = app::save_map_file(parsed, path);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(slurp(path.string()), text) << "scenery after the pools is canonical form";

    const app::MapParse again = app::load_map_file(path);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_EQ(again.map, parsed.map);
    std::filesystem::remove(path);
}

// G49b THE RED, written before the two kinds existed. Spelled in names and numbers only, so it
// FAILS on the tree before the change instead of failing to compile: "bush" is refused as an
// unknown kind.
constexpr const char* kAllSixKinds = "\n[[scenery]]\nkind = \"tree\"\nx = 10\ny = 12\n"
                                     "\n[[scenery]]\nkind = \"rock\"\nx = 11\ny = 12\nturned = 2\n"
                                     "\n[[scenery]]\nkind = \"shrub\"\nx = 12\ny = 13\n"
                                     "\n[[scenery]]\nkind = \"grass\"\nx = 13\ny = 13\n"
                                     "\n[[scenery]]\nkind = \"bush\"\nx = 14\ny = 14\nturned = 1\n"
                                     "\n[[scenery]]\nkind = \"thicket\"\nx = 15\ny = 15\n";

TEST(Scenery, EveryKindIncludingBushAndThicketRoundTripsThroughSaveAndLoad) {
    const std::string text = proving_ground_with(kAllSixKinds);
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    ASSERT_EQ(parsed.map.scenery.size(), 6U);

    const std::filesystem::path path
        = std::filesystem::temp_directory_path() / "protekt_g49b_six_kinds.map";
    const app::MapSave saved = app::save_map_file(parsed, path);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(slurp(path.string()), text);

    const app::MapParse again = app::load_map_file(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(again.ok) << again.error;
    ASSERT_EQ(again.map.scenery.size(), 6U);
    const std::array<std::pair<const char*, std::pair<int, int>>, 6> want{{{"tree", {10, 12}},
                                                                           {"rock", {11, 12}},
                                                                           {"shrub", {12, 13}},
                                                                           {"grass", {13, 13}},
                                                                           {"bush", {14, 14}},
                                                                           {"thicket", {15, 15}}}};
    for (std::size_t i = 0; i < want.size(); ++i) {
        const app::MapScenery& plant = again.map.scenery.at(i);
        EXPECT_EQ(game::scenery_kind_name(plant.kind), want.at(i).first);
        EXPECT_EQ(plant.x, want.at(i).second.first);
        EXPECT_EQ(plant.y, want.at(i).second.second);
    }
    EXPECT_EQ(again.map, parsed.map);
}

namespace sim_units = protekt::sim;

/// Metres from the ground to the top of a drawn vehicle: the hull stands at the ride height
/// (`kRideHeight`, 0.25 m -- the same hover under every kind) and the machine's drawn top is
/// `shape_extent(kind).up_max` above the hull's base (src/game/vehicle_shape.cpp).
float vehicle_top_above_ground(sim_units::UnitKind kind) {
    const float ride = static_cast<float>(sim_units::kRideHeight.raw)
                       / static_cast<float>(sim_units::Fixed::kOne)
                       * (static_cast<float>(sim_units::kTileMetres)
                          / static_cast<float>(sim_units::kHeightUnitsPerTile));
    return ride + game::shape_extent(kind).up_max;
}

/// The least size multiplier the pose ever gives a plant of `kind` (the range is a per-kind table;
/// this reads it through the pure function, over a sweep of tiles).
float smallest_scale(game::SceneryKind kind) {
    float least = 1e9F;
    for (int i = 0; i < 4000; ++i) {
        least = std::min(least, game::scenery_pose({kind, i % 97, i / 97, 0}).scale);
    }
    return least;
}

float top_of(game::SceneryKind kind) {
    float top = -1e9F;
    for (const game::SceneVertex& v : game::scenery_mesh(kind)) {
        top = std::max(top, v.position[1]);
    }
    return top;
}

/// The widest the mesh reaches across (x or z), in metres: twice the farthest vertex from the axis.
float width_of(game::SceneryKind kind) {
    float reach = 0.0F;
    for (const game::SceneVertex& v : game::scenery_mesh(kind)) {
        reach = std::max(reach, std::max(std::abs(v.position[0]), std::abs(v.position[2])));
    }
    return 2.0F * reach;
}

// THE HEIGHT TEST: "the height that will hide mortar bikes, and one that will hide tanks". Read
// from the drawing, never typed: the smallest bush of its kind (model top x the smallest pose
// scale) must stand a margin above the vehicle's drawn top, or a bush level with a turret hides
// nothing.
TEST(Scenery, ABushStandsAboveAMortarBikeAndAThicketAboveATank) {
    const std::optional<game::SceneryKind> bush_named = game::scenery_kind_from_name("bush");
    const std::optional<game::SceneryKind> thicket_named = game::scenery_kind_from_name("thicket");
    ASSERT_TRUE(bush_named.has_value()) << "no 'bush' kind yet";
    ASSERT_TRUE(thicket_named.has_value()) << "no 'thicket' kind yet";
    const game::SceneryKind bush_kind = bush_named.value_or(game::SceneryKind::Bush);
    const game::SceneryKind thicket_kind = thicket_named.value_or(game::SceneryKind::Thicket);

    const float bike = vehicle_top_above_ground(sim_units::UnitKind::MortarBike);
    const float tank = vehicle_top_above_ground(sim_units::UnitKind::Tank);
    const float bush_least = top_of(bush_kind) * smallest_scale(bush_kind);
    const float thicket_least = top_of(thicket_kind) * smallest_scale(thicket_kind);
    std::cout << "[g49b] mortar bike top above ground " << bike << " m (shape_extent up_max "
              << game::shape_extent(sim_units::UnitKind::MortarBike).up_max << " + ride)\n"
              << "[g49b] tank top above ground        " << tank << " m (shape_extent up_max "
              << game::shape_extent(sim_units::UnitKind::Tank).up_max << " + ride)\n"
              << "[g49b] bush model top " << top_of(bush_kind) << " m, smallest drawn "
              << bush_least << " m\n"
              << "[g49b] thicket model top " << top_of(thicket_kind) << " m, smallest drawn "
              << thicket_least << " m\n";
    std::cout << "[g49b] bush " << width_of(bush_kind) << " m across, thicket "
              << width_of(thicket_kind) << " m across, shrub " << width_of(game::SceneryKind::Shrub)
              << " m across x " << top_of(game::SceneryKind::Shrub) << " m high\n";
    EXPECT_GT(width_of(bush_kind), 1.3F * top_of(bush_kind))
        << "wider than tall: a bush, not a box";
    EXPECT_GT(width_of(thicket_kind), 1.3F * top_of(thicket_kind));
    constexpr float kMargin = 0.10F; // "slightly above"
    EXPECT_GE(bush_least, bike + kMargin);
    EXPECT_GE(thicket_least, tank + kMargin);
    EXPECT_GT(tank, bike) << "two different heights: the tank is the taller vehicle";
    EXPECT_GT(top_of(thicket_kind), top_of(bush_kind));
    EXPECT_GT(bush_least, 1.1F) << "the shrub (1.1 m) hides nothing";
}

// ---- the document ----------------------------------------------------------------------------

TEST(Scenery, KindsPositionsTurnsAndBlockingComeBackAsTheDocument) {
    const std::string text = proving_ground_with(
        "\n[[scenery]]\nkind = \"tree\"\nx = 10\ny = 12\n"
        "\n[[scenery]]\nkind = \"rock\"\nx = 11\ny = 12\nturned = 2\nblocking = "
        "\"vehicles,bolts\"\n"
        "\n[[scenery]]\nkind = \"grass\"\nx = 12\ny = 13\nblocking = \"radar\"\n");
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    ASSERT_EQ(parsed.map.scenery.size(), 3U);
    EXPECT_EQ(parsed.map.scenery[0].kind, game::SceneryKind::Tree);
    EXPECT_EQ(parsed.map.scenery[0].x, 10);
    EXPECT_EQ(parsed.map.scenery[0].y, 12);
    EXPECT_EQ(parsed.map.scenery[0].blocking, 0U) << "the default is none";
    EXPECT_EQ(parsed.map.scenery[1].kind, game::SceneryKind::Rock);
    EXPECT_EQ(parsed.map.scenery[1].turned, 2);
    EXPECT_EQ(parsed.map.scenery[1].blocking, game::kBlockVehicles | game::kBlockBolts);
    EXPECT_EQ(parsed.map.scenery[2].kind, game::SceneryKind::Grass);
    EXPECT_EQ(parsed.map.scenery[2].blocking, game::kBlockRadar);
    EXPECT_EQ(app::write_map(parsed.map), text) << "this spelling is the canonical one";
}

TEST(Scenery, AFileWithoutSceneryIsUnchanged) {
    const std::string text
        = slurp(std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map");
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_TRUE(parsed.map.scenery.empty());
    EXPECT_EQ(app::write_map(parsed.map), text);
}

TEST(Scenery, BadSceneryIsRefusedByName) {
    const auto refused = [](const std::string& body) {
        return app::parse_map(proving_ground_with("\n[[scenery]]\n" + body));
    };
    EXPECT_NE(refused("kind = \"cactus\"\nx = 1\ny = 1\n").error.find("cactus"), std::string::npos);
    EXPECT_FALSE(refused("kind = \"tree\"\nx = 9999\ny = 1\n").ok) << "off the map";
    EXPECT_FALSE(refused("kind = \"tree\"\nx = 1\n").ok) << "needs y";
    EXPECT_FALSE(refused("kind = \"tree\"\nx = 1\ny = 1\nturned = 4\n").ok);
    EXPECT_FALSE(refused("kind = \"tree\"\nx = 1\ny = 1\nheight = 3\n").ok) << "unknown key";
    for (const char* bad : {"walls", "vehicles,vehicles", "vehicles,", "", ",bolts", "Vehicles"}) {
        EXPECT_FALSE(
            refused(std::string{"kind = \"tree\"\nx = 1\ny = 1\nblocking = \""} + bad + "\"\n").ok)
            << "blocking = \"" << bad << "\"";
    }
    EXPECT_TRUE(refused("kind = \"tree\"\nx = 1\ny = 1\nblocking = \"none\"\n").ok);
    EXPECT_TRUE(refused("kind = \"tree\"\nx = 1\ny = 1\nblocking = \"radar,vehicles,bolts\"\n").ok);
}

TEST(Scenery, BlockingIsStoredAndWrittenBackInCanonicalOrderAndObeyedByNoOne) {
    const app::MapParse parsed = app::parse_map(proving_ground_with(
        "\n[[scenery]]\nkind = \"tree\"\nx = 10\ny = 12\nblocking = \"radar,vehicles\"\n"));
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_NE(app::write_map(parsed.map).find("blocking = \"vehicles,radar\""), std::string::npos);
    // NOT OBEYED: the sim a map makes is the very same sim with or without a blocking plant.
    app::MapDoc bare = parsed.map;
    bare.scenery.clear();
    const auto hash = [](const app::MapDoc& map) {
        return sim::Sim::create(
                   sim::skirmish(map.seed, app::map_scenario_data(map, sim::default_data())))
            .state_hash();
    };
    EXPECT_EQ(hash(parsed.map), hash(bare)) << "scenery is not a sim entity";
}

// ---- the kinds ---------------------------------------------------------------------------------

TEST(Scenery, EveryKindIsAMeshOfLitColouredTriangles) {
    // The triangle counts are the ones docs/SCENERY.md states.
    const std::array<std::size_t, game::kSceneryKindCount> expected{274, 180, 69, 14, 200, 328};
    for (std::size_t i = 0; i < game::kSceneryKindCount; ++i) {
        const auto kind = static_cast<game::SceneryKind>(i);
        const auto mesh = game::scenery_mesh(kind);
        EXPECT_EQ(mesh.size() % 3U, 0U);
        EXPECT_EQ(game::scenery_triangles(kind), expected.at(i)) << game::scenery_kind_name(kind);
        float low = 1e9F;
        float high = -1e9F;
        for (const game::SceneVertex& v : mesh) {
            const float length = std::sqrt((v.normal[0] * v.normal[0]) + (v.normal[1] * v.normal[1])
                                           + (v.normal[2] * v.normal[2]));
            EXPECT_NEAR(length, 1.0F, 1e-3F) << "a lit normal, not the 'unlit' zero";
            for (const float c : v.colour) {
                EXPECT_GE(c, 0.0F);
                EXPECT_LE(c, 1.0F);
            }
            EXPECT_EQ(v.alpha, 1.0F);
            EXPECT_EQ(v.fog, 0.0F) << "an instance carries the fog";
            low = std::min(low, v.position[1]);
            high = std::max(high, v.position[1]);
        }
        EXPECT_GT(high - low, 0.4F) << "it has height";
        EXPECT_LT(high, 6.0F) << "and not a skyscraper";
        EXPECT_EQ(game::scenery_kind_from_name(game::scenery_kind_name(kind)), kind);
    }
    EXPECT_FALSE(game::scenery_kind_from_name("cactus").has_value());
}

TEST(Scenery, ATreeIsABrownTrunkUnderAGreenCrownAndNotACone) {
    const auto mesh = game::scenery_mesh(game::SceneryKind::Tree);
    float trunk_top = -1e9F;
    std::size_t brown = 0;
    std::size_t green_total = 0;
    for (const game::SceneVertex& v : mesh) {
        const bool is_green = v.colour[1] > v.colour[0] * 1.3F && v.colour[1] > v.colour[2] * 1.3F;
        const bool is_brown = v.colour[0] > v.colour[2] * 1.3F && v.colour[0] >= v.colour[1];
        brown += is_brown ? 1U : 0U;
        green_total += is_green ? 1U : 0U;
        if (is_brown) {
            trunk_top = std::max(trunk_top, v.position[1]);
        }
    }
    EXPECT_GT(brown, 0U);
    EXPECT_GT(green_total, brown * 10U) << "mostly crown";
    // Not a cone on a stick: the crown is several masses, so its width at mid height is not a
    // straight taper. Its lowest green sits below the trunk's top (it wraps the trunk).
    float lowest_green = 1e9F;
    float highest_green = -1e9F;
    for (const game::SceneVertex& v : mesh) {
        if (v.colour[1] > v.colour[0] * 1.3F) {
            lowest_green = std::min(lowest_green, v.position[1]);
            highest_green = std::max(highest_green, v.position[1]);
        }
    }
    EXPECT_LT(lowest_green, trunk_top) << "the crown wraps the trunk's top";
    EXPECT_GT(highest_green, trunk_top) << "and rises well above it";
}

TEST(Scenery, APoseIsAPureFunctionOfThePlantAndStaysInItsTile) {
    for (int i = 0; i < 200; ++i) {
        const game::SceneryPlant plant{static_cast<game::SceneryKind>(i % 6), i % 37, i % 53,
                                       i % 4};
        const game::SceneryPose a = game::scenery_pose(plant);
        const game::SceneryPose b = game::scenery_pose(plant);
        EXPECT_EQ(a.tile_x, b.tile_x);
        EXPECT_EQ(a.tile_y, b.tile_y);
        EXPECT_EQ(a.yaw, b.yaw);
        EXPECT_EQ(a.scale, b.scale);
        EXPECT_GE(a.tile_x, static_cast<float>(plant.x) + 0.1F);
        EXPECT_LE(a.tile_x, static_cast<float>(plant.x) + 0.9F);
        EXPECT_GE(a.tile_y, static_cast<float>(plant.y) + 0.1F);
        EXPECT_LE(a.tile_y, static_cast<float>(plant.y) + 0.9F);
        EXPECT_GE(a.scale, 0.7F);
        EXPECT_LE(a.scale, 1.4F);
    }
    const game::SceneryPose p0 = game::scenery_pose({game::SceneryKind::Tree, 5, 5, 0});
    const game::SceneryPose p1 = game::scenery_pose({game::SceneryKind::Tree, 5, 5, 1});
    EXPECT_NEAR(p1.yaw - p0.yaw, 1.5707963F, 1e-5F) << "turned is quarter turns on top";
}

// ---- the scene: beside the ground, never in it -----------------------------------------------

game::SceneOptions looking_at(float tile_x, float tile_y, int radius) {
    game::SceneOptions o;
    o.seed = 42;
    o.radius_tiles = radius;
    o.camera.x = tile_x * game::kMetresPerTile;
    o.camera.z = tile_y * game::kMetresPerTile;
    o.camera.y = 8.0F;
    o.show_ship_gauge = false;
    o.show_ledger = false;
    return o;
}

std::vector<game::SceneryPlant> field(int around_x, int around_y, int count) {
    std::vector<game::SceneryPlant> plants;
    plants.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        plants.push_back({static_cast<game::SceneryKind>(i % 3), around_x + ((i * 7) % 17) - 8,
                          around_y + ((i * 11) % 15) - 7, i % 4});
    }
    return plants;
}

bool same_vertices(const std::vector<game::SceneVertex>& a,
                   const std::vector<game::SceneVertex>& b) {
    return a.size() == b.size()
           && std::memcmp(a.data(), b.data(), a.size() * sizeof(game::SceneVertex)) == 0;
}

TEST(Scenery, ThePlantsRideBesideTheVerticesAndNeverInThem) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    game::SceneOptions bare = looking_at(60.5F, 70.5F, 14);
    bare.terrain = &cache;
    const game::Scene without = game::build_scene(sim, bare, {});
    EXPECT_TRUE(without.scenery.empty());

    const std::vector<game::SceneryPlant> plants = field(60, 70, 120);
    game::SceneOptions with = bare;
    with.scenery = plants;
    const game::Scene scene = game::build_scene(sim, with, {});
    EXPECT_TRUE(same_vertices(without.vertices, scene.vertices))
        << "scenery must not appear among the vertices (the ground's, the units', anyone's)";
    EXPECT_EQ(without.world_vertex_count, scene.world_vertex_count);

    ASSERT_EQ(scene.scenery.size(), 3U) << "one batch per kind present";
    std::size_t sent = 0;
    for (const game::SceneryBatch& batch : scene.scenery) {
        sent += batch.instances.size();
        EXPECT_FALSE(batch.mesh.empty());
        for (const game::SceneryInstance& i : batch.instances) {
            // the foot is on the ground the mesh draws
            const float ground
                = game::ground_metres(42, i.x / game::kMetresPerTile, i.z / game::kMetresPerTile);
            EXPECT_NEAR(i.y, ground, 1e-4F);
            EXPECT_GE(i.fog, 0.0F);
            EXPECT_LE(i.fog, 1.0F);
        }
    }
    EXPECT_EQ(sent, plants.size()) << "every plant is in this window";
}

TEST(Scenery, OnlyThePlantsInTheWindowAreSent) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    game::SceneOptions o = looking_at(60.5F, 70.5F, 10);
    const std::vector<game::SceneryPlant> plants{{game::SceneryKind::Tree, 60, 70, 0},
                                                 {game::SceneryKind::Tree, 69, 79, 0},
                                                 {game::SceneryKind::Tree, 90, 70, 0},
                                                 {game::SceneryKind::Rock, 60, 100, 0}};
    o.scenery = plants;
    const game::Scene scene = game::build_scene(sim, o, {});
    ASSERT_EQ(scene.scenery.size(), 1U);
    EXPECT_EQ(scene.scenery[0].instances.size(), 2U);
}

TEST(Scenery, ChangingTheSceneryDoesNotInvalidateTheBakedGround) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    const game::TerrainCache cache{42};
    game::TerrainBake bake;
    game::SceneOptions o = looking_at(60.5F, 70.5F, 14);
    o.terrain = &cache;
    o.terrain_bake = &bake;
    (void)game::build_scene(sim, o, {});
    EXPECT_GT(bake.report().tiles_built, 0U) << "the first frame bakes the window";
    const std::vector<game::SceneryPlant> a = field(60, 70, 60);
    const std::vector<game::SceneryPlant> b = field(62, 68, 200);
    for (const auto& plants : {a, b, std::vector<game::SceneryPlant>{}, a}) {
        o.scenery = plants;
        const game::Scene scene = game::build_scene(sim, o, {});
        EXPECT_EQ(bake.report().tiles_built, 0U) << "a plant moved no ground";
        EXPECT_EQ(bake.report().tiles_renormalled, 0U);
        EXPECT_EQ(bake.report().overlay_changes, 0U);
    }
}

} // namespace

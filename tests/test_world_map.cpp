// N4 + BZ2R: the square world map. R turns the radar into a square map of the whole world, your own
// assets and your nav marks on it (drawn as the radar draws them) and NOTHING of the enemy's, and
// it is a pure view.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

#include "protekt/game/interaction.hpp"
#include "protekt/game/nav_marks.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/world_map.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::game {
namespace {

using sim::Side;
using sim::Spawn;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr Extent kExtent{1280, 720};

struct Rig {
    sim::Sim sim;
    SceneOptions options;
    std::vector<UnitId> own;
    std::vector<UnitId> enemy;
};

[[nodiscard]] Rig make_rig(std::vector<Spawn> extra = {}) {
    Rig rig{};
    std::vector<Spawn> spawns{
        {UnitKind::Tank, Side::Player, 40, 40},    {UnitKind::Tank, Side::Player, 44, 41},
        {UnitKind::Factory, Side::Player, 30, 30}, {UnitKind::MortarBike, Side::Player, 200, 220},
        {UnitKind::Tank, Side::Enemy, 38, 60},     {UnitKind::Factory, Side::Enemy, 230, 230},
        {UnitKind::Turret, Side::Enemy, 120, 130}};
    spawns.insert(spawns.end(), extra.begin(), extra.end());
    rig.sim = sim::Sim::create(sim::Scenario{kSeed, spawns});
    for (const sim::Unit& unit : rig.sim.units()) {
        (unit.side == Side::Player ? rig.own : rig.enemy).push_back(unit.id);
    }
    rig.options.seed = kSeed;
    rig.options.extent = kExtent;
    rig.options.camera = Camera{80.0F, height_metres(kSeed, 40, 40) + 3.0F, 60.0F, 0.0F, -0.12F};
    rig.options.viewer_unit = rig.own.at(0);
    return rig;
}

[[nodiscard]] WorldMap map_of(const Rig& rig, const NavMarks* marks = nullptr) {
    return world_map(rig.sim, rig.options.extent, Side::Player, rig.options.viewer_unit, marks);
}

[[nodiscard]] bool same_bytes(const Scene& a, const Scene& b) {
    return a.vertices.size() == b.vertices.size()
           && (a.vertices.empty()
               || std::memcmp(a.vertices.data(), b.vertices.data(),
                              a.vertices.size() * sizeof(SceneVertex))
                      == 0);
}

TEST(WorldMap, TheKeyROpensAndClosesAndNoOtherKeyDoes) {
    input::InputFrame frame{};
    EXPECT_FALSE(input::world_map_toggled(frame));
    frame.keys.push_back(input::KeyEvent{input::kKeyR, true, false});
    EXPECT_TRUE(input::world_map_toggled(frame));
    input::InputFrame release{};
    release.keys.push_back(input::KeyEvent{input::kKeyR, false, false});
    EXPECT_FALSE(input::world_map_toggled(release));
    input::InputFrame modified{};
    modified.keys.push_back(input::KeyEvent{input::kKeyR, true, false, true, false});
    EXPECT_FALSE(input::world_map_toggled(modified));
    for (const std::int32_t other : {input::kKeyTab, input::kKeyM, input::kKeyN, input::kKeyG,
                                     input::kKeyC, input::kKeyEscape}) {
        input::InputFrame not_it{};
        not_it.keys.push_back(input::KeyEvent{other, true, false});
        EXPECT_FALSE(input::world_map_toggled(not_it)) << other;
    }
}

TEST(WorldMap, OIsNotTheMapAnyMoreBecauseBZ2UsesItForObjectives) {
    // 18 is HID 'O'. BZ2's O means OBJECTIVES, so it must not keep opening the map by habit: the
    // old binding would make the key do two things the day objectives are built.
    for (const float shift : {0.0F, 1.0F}) {
        input::InputFrame frame{};
        frame.keys.push_back(input::KeyEvent{18, true, false, shift != 0.0F, false});
        EXPECT_FALSE(input::world_map_toggled(frame));
    }
}

TEST(WorldMap, TheMapReplacesTheRadarRatherThanSittingOnTopOfIt) {
    // BZ2's R turns the radar into the map in the same corner. The radar's face is the near-black
    // {0.04, 0.05, 0.06} and nothing else in a frame uses it, so "is the radar drawn?" is a count.
    Rig rig = make_rig();
    SceneOptions radar_options = rig.options;
    radar_options.show_world_map = false;
    SceneOptions map_options = rig.options;
    map_options.show_world_map = true;
    const Scene radar_scene = build_scene(rig.sim, radar_options);
    const Scene map_scene = build_scene(rig.sim, map_options);
    const auto faces = [](const Scene& scene) {
        std::size_t count = 0;
        for (const SceneVertex& vertex : scene.vertices) {
            if (vertex.colour[0] == 0.04F && vertex.colour[1] == 0.05F
                && vertex.colour[2] == 0.06F) {
                ++count;
            }
        }
        return count;
    };
    EXPECT_GT(faces(radar_scene), 0U) << "the radar's own face must be drawn when no map is up";
    EXPECT_EQ(faces(map_scene), 0U) << "the map must replace the radar, not be stacked on it";
    // And the map itself is really there, so the zero above is not just an empty frame.
    EXPECT_GT(map_scene.vertices.size(), std::size_t{0});
}

TEST(WorldMap, RThatIsNotAnyOtherBindingsKey) {
    // R must not be a key another binding already answers to: the interaction layer must do
    // nothing at all with it (the map toggle is the app's, a view).
    Rig rig = make_rig();
    Interaction player{rig.own.at(0)};
    input::InputFrame frame{};
    frame.keys.push_back(input::KeyEvent{input::kKeyR, true, false});
    player.handle(frame, rig.sim, rig.options);
    EXPECT_TRUE(player.selection().empty());
    EXPECT_TRUE(player.take_orders().empty());
    EXPECT_TRUE(player.message().empty());
    EXPECT_FALSE(player.go_armed());
}

TEST(WorldMap, AClosedMapDrawsNothingAndAnOpenOneDrawsTheWorldInsteadOfTheRadar) {
    Rig rig = make_rig();
    const Scene plain = build_scene(rig.sim, rig.options);
    SceneOptions closed = rig.options;
    closed.show_world_map = false;
    EXPECT_TRUE(same_bytes(plain, build_scene(rig.sim, closed)));

    SceneOptions open = rig.options;
    open.show_world_map = true;
    const Scene with_map = build_scene(rig.sim, open);
    EXPECT_GT(with_map.vertices.size(), std::size_t{0}) << "the map itself must be drawn";
    // BZ2R changed this: R turns the radar INTO the map, so the map is not the old frame with a
    // picture appended -- the radar's vertices are gone and the map's are in their place.
    EXPECT_FALSE(same_bytes(plain, with_map));
    // And closing it again returns the very same frame.
    EXPECT_TRUE(same_bytes(plain, build_scene(rig.sim, rig.options)));
}

TEST(WorldMap, NoCaptionIsDrawnAboveTheMap) {
    // Harri, 2026-11-03: "Please remove the 'WORLD MAP - R CLOSES'. It's not needed." The caption
    // was a black plate and light glyphs in the frame's own light grey, centred above the square.
    // Nothing of the HUD may stand in the strip above the map's frame now: the strip the caption
    // used to fill, from 25 reference pixels above the frame to the frame's top edge.
    Rig rig = make_rig();
    SceneOptions open = rig.options;
    open.show_world_map = true;
    const Scene scene = build_scene(rig.sim, open);
    ASSERT_GT(scene.vertices.size(), scene.world_vertex_count);
    const WorldMapLayout layout = world_map_layout(open.extent);
    const float scale = map_furniture_scale(layout);
    const float frame_top = layout.y - (3.0F * scale);
    std::size_t in_strip = 0;
    std::size_t on_map = 0;
    for (std::size_t i = scene.world_vertex_count; i < scene.vertices.size(); ++i) {
        const SceneVertex& v = scene.vertices.at(i);
        const Projected p
            = project(open.camera, open.extent, v.position[0], v.position[1], v.position[2]);
        if (p.x >= layout.x && p.x <= layout.x + layout.size) {
            if (p.y >= layout.y) {
                ++on_map;
            } else if (p.y > frame_top - (25.0F * scale) && p.y < frame_top - 0.5F) {
                ++in_strip;
            }
        }
    }
    EXPECT_GT(on_map, 0U) << "the map itself is drawn, so the empty strip is not an empty frame";
    EXPECT_EQ(in_strip, 0U) << "something is drawn where the caption was";
}

TEST(WorldMap, TheTransformPutsTheFirstLastAndMiddleTilesInTheirExactCells) {
    for (const Extent extent : {Extent{1280, 720}, Extent{720, 1280}, Extent{1920, 1080}}) {
        const WorldMapLayout layout = world_map_layout(extent);
        const auto cell_of = [&](float tile_x, float tile_y) {
            const MapPoint at = map_point(layout, tile_x, tile_y);
            return map_cell(layout, at);
        };
        EXPECT_EQ(cell_of(0.5F, 0.5F), (MapCell{0, 0}));
        EXPECT_EQ(cell_of(255.5F, 255.5F), (MapCell{255, 255}));
        EXPECT_EQ(cell_of(128.5F, 128.5F), (MapCell{128, 128}));
        EXPECT_EQ(cell_of(17.5F, 200.5F), (MapCell{17, 200}));
        // The corners of the map are the corners of its first and last cells: west edge is x of
        // tile 0, east edge is x of tile 256, and north is up (a larger y is a smaller pixel y).
        EXPECT_FLOAT_EQ(map_point(layout, 0.0F, 0.0F).x, layout.x);
        EXPECT_NEAR(map_point(layout, 256.0F, 0.0F).x, layout.x + layout.size, 1e-3F);
        EXPECT_NEAR(map_point(layout, 0.0F, 0.0F).y, layout.y + layout.size, 1e-3F);
        EXPECT_NEAR(map_point(layout, 0.0F, 256.0F).y, layout.y, 1e-3F);
    }
}

TEST(WorldMap, AnAssetAndAMarkLandInTheCellOfTheirOwnTile) {
    Rig rig = make_rig();
    NavMarks marks;
    ASSERT_EQ(marks.place(0, 0).outcome, NavMarks::Outcome::Placed);
    ASSERT_EQ(marks.place(255, 255).outcome, NavMarks::Outcome::Placed);
    ASSERT_EQ(marks.place(128, 77).outcome, NavMarks::Outcome::Placed);
    const WorldMap map = map_of(rig, &marks);
    const std::vector<NavMarks::Mark> dropped = marks.marks();
    ASSERT_EQ(map.marks.size(), 3U);
    for (std::size_t i = 0; i < dropped.size(); ++i) {
        EXPECT_EQ(map.marks.at(i).slot, dropped.at(i).slot);
        // A mark's centre is its cell, whatever the cell: even the first and last are not clipped.
        EXPECT_EQ(map_cell(map.layout, MapPoint{map.marks.at(i).px, map.marks.at(i).py}),
                  (MapCell{dropped.at(i).tile_x, dropped.at(i).tile_y}));
    }
    ASSERT_FALSE(map.assets.empty());
    for (const MapAsset& asset : map.assets) {
        const sim::Unit* unit = rig.sim.find(asset.id);
        ASSERT_NE(unit, nullptr);
        EXPECT_EQ(map_cell(map.layout, MapPoint{asset.px, asset.py}),
                  (MapCell{unit->x.floor_int(), unit->y.floor_int()}));
    }
}

TEST(WorldMap, TheDotsAreSlightlyLargerThanRound10LeftThem) {
    // Harri, round 11 (AE): "can they be slightly larger? I know I asked for them to be smaller,
    // but I think they are a bit too small now." Round 10 halved a vehicle's dot to 1.5 a side-half
    // at 720 (it was 3.0) and a building's square to 5.0 (it was 10.0); a third of the way back
    // is 2.0 and 6.5. Literals, so the test cannot follow the constant, and two frame heights so
    // the scale is seen to apply.
    for (const std::uint32_t height : {720U, 1440U}) {
        Rig rig = make_rig();
        const float scale = static_cast<float>(height) / 720.0F;
        const WorldMap map = world_map(rig.sim, Extent{1280, height}, Side::Player,
                                       rig.options.viewer_unit, nullptr);
        std::size_t vehicles = 0;
        std::size_t buildings = 0;
        for (const MapAsset& asset : map.assets) {
            const sim::Unit* unit = rig.sim.find(asset.id);
            ASSERT_NE(unit, nullptr);
            if (unit->kind == UnitKind::Factory) {
                EXPECT_NEAR(asset.half, 6.5F * scale, 1.0e-4F) << "height " << height;
                ++buildings;
            } else {
                EXPECT_NEAR(asset.half, 2.0F * scale, 1.0e-4F)
                    << "a vehicle's own dot, height " << height;
                ++vehicles;
            }
        }
        EXPECT_GT(vehicles, 0U);
        EXPECT_GT(buildings, 0U);
    }
}

TEST(WorldMap, ResizingTheDotLeavesTheDrivenNeedleItsThreeMillimetres) {
    // The needle is scaled by the frame's scale (the blip's half over the reference half), not by
    // the dot's own size, so a resized dot keeps the 3 mm line Harri asked for (2026-10-23):
    // 11.34 px at 720, a literal.
    Rig rig = make_rig();
    const WorldMap map = map_of(rig);
    const auto driven = std::find_if(map.assets.begin(), map.assets.end(),
                                     [](const MapAsset& a) { return a.driven; });
    ASSERT_NE(driven, map.assets.end());
    const std::array<MapPoint, 4> needle = map_heading_needle(*driven, 0.0F);
    const float base_y = (needle.at(0).y + needle.at(1).y) * 0.5F;
    const float tip_y = (needle.at(2).y + needle.at(3).y) * 0.5F;
    EXPECT_NEAR(base_y - tip_y, 11.34F, 0.01F) << "its length";
    EXPECT_NEAR(driven->py - base_y, 2.0F, 0.01F) << "starting at the dot's edge";
}

TEST(WorldMap, AnEnemyBlipOnTheMapIsTheSameSizeDotAsYours) {
    Rig rig = make_rig();
    const WorldMap map = map_of(rig);
    // The tank at 20 tiles is the first blip; the enemy factory at 230,230 is the second, seen
    // since G115 by the player's mortar bike at 200,220 (30 tiles off) though not by the driven
    // tank.
    ASSERT_EQ(map.blips.size(), 2U);
    EXPECT_NEAR(map.blips.front().half, 2.0F, 1.0e-4F) << "at 720, a literal";
}

TEST(WorldMap, TheMapIsSquareWhateverTheAspectOfTheScreen) {
    for (const Extent extent : {Extent{1280, 720}, Extent{720, 1280}, Extent{2400, 600},
                                Extent{800, 800}, Extent{1920, 1080}, Extent{640, 360}}) {
        const WorldMapLayout layout = world_map_layout(extent);
        const MapPoint origin = map_point(layout, 0.0F, 0.0F);
        const MapPoint east = map_point(layout, 256.0F, 0.0F);
        const MapPoint north = map_point(layout, 0.0F, 256.0F);
        EXPECT_NEAR(east.x - origin.x, origin.y - north.y, 1e-2F)
            << extent.width << "x" << extent.height;
        // One tile is the same number of pixels along both axes.
        const MapPoint one_east = map_point(layout, 1.0F, 0.0F);
        const MapPoint one_north = map_point(layout, 0.0F, 1.0F);
        EXPECT_NEAR(one_east.x - origin.x, origin.y - one_north.y, 1e-3F);
        EXPECT_GT(layout.pixels_per_tile, 0.0F);
        // It fits inside the frame, in the BOTTOM-LEFT corner: BZ2's minimap footprint, where the
        // radar also sits (the two swap into the same corner).
        const float margin
            = protekt::game::kPanelMarginPixels * (static_cast<float>(extent.height) / 720.0F);
        EXPECT_NEAR(layout.x, margin, 0.01F);
        EXPECT_NEAR(layout.y + layout.size, static_cast<float>(extent.height) - margin, 0.01F);
        EXPECT_GE(layout.y, 0.0F);
        EXPECT_LE(layout.x + layout.size, static_cast<float>(extent.width) + 0.01F);
    }
}

TEST(WorldMap, TheSquareIsHalfTheRadarsMajorDiameter) {
    // Harri, 2026-11-03: "The map is too big. It should be about half the height and width." The
    // square was the radar's whole width (330.24 px at 1280x720); it is now half of it, and its
    // height is its width because it is a square.
    for (const Extent extent : {Extent{1280, 720}, Extent{1920, 1080}, Extent{2560, 1440}}) {
        const WorldMapLayout layout = world_map_layout(extent);
        const RadarPanel panel = radar_panel(extent);
        EXPECT_NEAR(layout.size, panel.width * 0.5F, 0.01F) << extent.width << "x" << extent.height;
    }
    const RadarPanel radar = radar_panel(Extent{1280, 720});
    const WorldMapLayout map = world_map_layout(Extent{1280, 720});
    EXPECT_NEAR(radar.width, 330.24F, 0.01F) << "the size it was";
    EXPECT_NEAR(map.size, 165.12F, 0.01F) << "the size it is, both ways";
    // A frame too short for the square shrinks it to fit between the two margins, not off the top.
    const WorldMapLayout short_frame = world_map_layout(Extent{2400, 200});
    EXPECT_LE(short_frame.size, 200.0F);
    EXPECT_GE(short_frame.y, 0.0F);
}

TEST(WorldMap, FurnitureScalesWithThePanelNotTheFrame) {
    // The furniture constants are drawn for BZ2's 162.56 px reference panel. The square is half the
    // radar's diameter -- 165 px at 1280 wide -- so the factor sits at about 1.0 there.
    const float reference = map_furniture_scale(world_map_layout(Extent{1280, 720}));
    EXPECT_NEAR(reference, 1.0F, 0.05F);
    // A smaller frame's panel is smaller than the reference, and its blobs shrink in proportion.
    const float smaller = map_furniture_scale(world_map_layout(Extent{640, 360}));
    EXPECT_LT(smaller, reference);
    EXPECT_GE(smaller, protekt::game::kMapMinFurnitureScale);
    // The floor and ceiling keep the dots readable and the blobs blobs at the extremes.
    const float huge = map_furniture_scale(world_map_layout(Extent{3840, 2160}));
    EXPECT_LE(huge, protekt::game::kMapMaxFurnitureScale);
    EXPECT_GT(huge, reference) << "a bigger frame's panel grows its blobs";
}

TEST(WorldMap, NoEnemyAssetIsEverDrawn) {
    Rig rig = make_rig();
    ASSERT_GE(rig.enemy.size(), 3U) << "enemies certainly exist on this seed";
    ASSERT_GE(rig.own.size(), 3U);
    NavMarks marks;
    (void)marks.place(60, 60);
    const WorldMap map = map_of(rig, &marks);
    for (const MapAsset& asset : map.assets) {
        EXPECT_EQ(std::count(rig.enemy.begin(), rig.enemy.end(), asset.id), 0)
            << "enemy unit " << asset.id.value << " is on the map";
        EXPECT_EQ(rig.sim.find(asset.id)->side, Side::Player);
    }
    // Every own living asset is there, and the count says nothing else is.
    EXPECT_EQ(map.assets.size(), rig.own.size());
    // The enemy factory is a building and the enemy's own: neither it nor a tile near it is drawn.
    for (const MapAsset& asset : map.assets) {
        EXPECT_NE(rig.sim.find(asset.id)->side, Side::Enemy);
    }
    // Even asked as the enemy's viewer the map shows only that viewer's own side: it never has a
    // way to be handed the other one.
    const WorldMap theirs = world_map(rig.sim, kExtent, Side::Enemy, rig.enemy.front(), nullptr);
    for (const MapAsset& asset : theirs.assets) {
        EXPECT_EQ(std::count(rig.own.begin(), rig.own.end(), asset.id), 0);
    }
}

TEST(WorldMap, OwnUnitsAreDrawnTheDrivenOneIsMarkedApartAndADeadOneStops) {
    Rig rig = make_rig({{UnitKind::Tank, Side::Enemy, 47, 41},
                        {UnitKind::Tank, Side::Enemy, 47, 42},
                        {UnitKind::Tank, Side::Enemy, 46, 40}});
    WorldMap map = map_of(rig);
    ASSERT_EQ(map.assets.size(), rig.own.size());
    int driven = 0;
    for (const MapAsset& asset : map.assets) {
        if (asset.driven) {
            ++driven;
            EXPECT_EQ(asset.id, rig.options.viewer_unit);
        }
    }
    EXPECT_EQ(driven, 1);

    // Fight until a (non-driven) own unit dies; it must leave the map and nothing else may.
    UnitId lost{};
    for (int tick = 0; tick < 6000 && !lost.valid(); ++tick) {
        rig.sim.step();
        for (const UnitId id : rig.own) {
            if (!rig.sim.find(id)->alive && id != rig.options.viewer_unit) {
                lost = id;
            }
        }
    }
    ASSERT_TRUE(lost.valid()) << "nothing died, so nothing is proved";
    map = map_of(rig);
    EXPECT_EQ(std::count_if(map.assets.begin(), map.assets.end(),
                            [&](const MapAsset& a) { return a.id == lost; }),
              0);
    std::size_t alive = 0;
    for (const UnitId id : rig.own) {
        alive += rig.sim.find(id)->alive ? 1U : 0U;
    }
    EXPECT_EQ(map.assets.size(), alive);
}

TEST(WorldMap, MarksAppearInSlotOrderWithTheirHighlightAndAnOverwriteMovesOne) {
    Rig rig = make_rig();
    NavMarks marks;
    EXPECT_TRUE(map_of(rig, &marks).marks.empty()) << "no phantom marks before any is placed";
    EXPECT_TRUE(map_of(rig, nullptr).marks.empty());
    ASSERT_EQ(marks.place(10, 20).slot, 0);
    ASSERT_EQ(marks.place(30, 40).slot, 1);
    ASSERT_EQ(marks.place(50, 60).slot, 2);
    ASSERT_TRUE(marks.toggle(1));
    WorldMap map = map_of(rig, &marks);
    ASSERT_EQ(map.marks.size(), 3U);
    EXPECT_EQ(map.marks.at(0).slot, 0);
    EXPECT_EQ(map.marks.at(1).slot, 1);
    EXPECT_EQ(map.marks.at(2).slot, 2);
    EXPECT_FALSE(map.marks.at(0).highlighted);
    EXPECT_TRUE(map.marks.at(1).highlighted);
    EXPECT_FALSE(map.marks.at(2).highlighted);
    // Seven more fill the table, and the eleventh overwrites slot 0: still ten, one moved.
    for (int p = 4; p <= 11; ++p) {
        (void)marks.place(p * 10, 5);
    }
    map = map_of(rig, &marks);
    ASSERT_EQ(map.marks.size(), 10U);
    EXPECT_EQ(map_cell(map.layout, MapPoint{map.marks.at(0).px, map.marks.at(0).py}),
              (MapCell{110, 5}));
    // The drawn marks add vertices, and one more mark is more.
    SceneOptions open = rig.options;
    open.show_world_map = true;
    NavMarks two;
    (void)two.place(10, 20);
    (void)two.place(30, 40);
    const std::size_t none = build_scene(rig.sim, open).vertices.size();
    open.nav_marks = &two;
    const std::size_t with_two = build_scene(rig.sim, open).vertices.size();
    (void)two.place(70, 80);
    const std::size_t with_three = build_scene(rig.sim, open).vertices.size();
    EXPECT_GT(with_two, none);
    EXPECT_GT(with_three, with_two);
}

TEST(WorldMap, AMarkIsTheRadarsSize) {
    // His ruling, 2026-10-26: the mark is "EXACTLY the same as in the radar" -- the plus has no
    // number on the map either, and its size is the radar's own.
    Rig rig = make_rig();
    NavMarks marks;
    (void)marks.place(100, 100);
    const WorldMap map = map_of(rig, &marks);
    ASSERT_EQ(map.marks.size(), 1U);
    EXPECT_FLOAT_EQ(map.marks.at(0).half, radar_nav_half(radar_panel(kExtent)));
}

TEST(WorldMap, ThePaletteIsTheGroundsOwn) {
    // The map's colour for a terrain is the mean of that terrain family's own atlas tiles, so it
    // cannot disagree with the ground: four families, four different colours, none black.
    std::vector<MapColour> seen;
    for (int t = 0; t < world::kTerrainCount; ++t) {
        const MapColour colour = map_terrain_colour(static_cast<world::Terrain>(t));
        EXPECT_GT(colour.r + colour.g + colour.b, 0.2F);
        EXPECT_EQ(std::count(seen.begin(), seen.end(), colour), 0);
        seen.push_back(colour);
    }
}

TEST(WorldMap, TheMapIsAPureViewAndTwoRunsAreByteIdentical) {
    const auto run = [] {
        Rig rig = make_rig();
        NavMarks marks;
        (void)marks.place(60, 60);
        (void)marks.place(0, 0);
        (void)marks.place(255, 255);
        (void)marks.toggle(1);
        SceneOptions open = rig.options;
        open.show_world_map = true;
        open.nav_marks = &marks;
        const std::uint64_t before = rig.sim.state_hash();
        const Scene scene = build_scene(rig.sim, open);
        EXPECT_EQ(rig.sim.state_hash(), before) << "drawing the map changed the sim";
        return scene;
    };
    EXPECT_TRUE(same_bytes(run(), run()));
}

} // namespace
} // namespace protekt::game
namespace protekt::game {
namespace {

TEST(WorldMap, TheTerrainGridAgreesWithTheWorldTileForTile) {
    const std::vector<world::Terrain>& grid = map_terrain_grid(kSeed);
    ASSERT_EQ(grid.size(), static_cast<std::size_t>(kWorldMapTiles) * kWorldMapTiles);
    for (const int x : {0, 1, 63, 64, 127, 128, 200, 255}) {
        for (const int y : {0, 5, 63, 64, 130, 192, 254, 255}) {
            EXPECT_EQ(grid.at(static_cast<std::size_t>((y * kWorldMapTiles) + x)),
                      world::sample(kSeed, x, y).terrain)
                << x << "," << y;
        }
    }
}

} // namespace
} // namespace protekt::game

namespace protekt::game {
namespace {

// THE NEEDLE POINTS WHERE THE TANK IS GOING. A heading is the sim's yaw: 0 is world forward and a
// tank drives along (sin h, cos h) in world x/y (player.cpp). The map flips the world's y into the
// frame's y (map_point), so the same motion on the map is (sin h, -cos h). Get that sign wrong and
// the needle points south while the tank drives north -- a compass that lies is worse than none.
TEST(WorldMap, TheNeedlePointsAlongTheTanksHeadingNotAwayFromIt) {
    MapAsset blip{};
    blip.px = 500.0F;
    blip.py = 300.0F;
    blip.half = kMapUnitHalf; // the reference blip, so the needle is its nominal 3 mm
    const float reach = kMapUnitHalf + kMapHeadingLinePixels;

    // The midpoint of the base edge and of the tip edge; the needle's direction is tip - base.
    const auto direction = [&blip](float heading) {
        const std::array<MapPoint, 4> needle = map_heading_needle(blip, heading);
        const MapPoint base{(needle.at(0).x + needle.at(1).x) * 0.5F,
                            (needle.at(0).y + needle.at(1).y) * 0.5F};
        const MapPoint tip{(needle.at(2).x + needle.at(3).x) * 0.5F,
                           (needle.at(2).y + needle.at(3).y) * 0.5F};
        return std::array<float, 2>{tip.x - base.x, tip.y - base.y};
    };

    // NORTH: world forward, yaw 0. The tank drives toward +y in the world; the map's y grows DOWN,
    // so the needle must point UP the frame -- negative y, and no x.
    const std::array<float, 2> north = direction(0.0F);
    EXPECT_NEAR(north.at(0), 0.0F, 0.01F);
    EXPECT_NEAR(north.at(1), -kMapHeadingLinePixels, 0.01F);

    // EAST: yaw pi/2, the tank drives toward +x. The needle points RIGHT, and no y.
    const std::array<float, 2> east = direction(static_cast<float>(M_PI) * 0.5F);
    EXPECT_NEAR(east.at(0), kMapHeadingLinePixels, 0.01F);
    EXPECT_NEAR(east.at(1), 0.0F, 0.01F);

    // SOUTH: yaw pi. Down the frame, not up: the needle must NOT point north for a tank reversing.
    const std::array<float, 2> south = direction(static_cast<float>(M_PI));
    EXPECT_NEAR(south.at(0), 0.0F, 0.01F);
    EXPECT_NEAR(south.at(1), kMapHeadingLinePixels, 0.01F);

    // WEST: yaw 3pi/2, pointing left.
    const std::array<float, 2> west = direction(static_cast<float>(M_PI) * 1.5F);
    EXPECT_NEAR(west.at(0), -kMapHeadingLinePixels, 0.01F);
    EXPECT_NEAR(west.at(1), 0.0F, 0.01F);

    // The needle starts at the blip's edge and ends `reach` out along it: it is a needle FROM the
    // blip, not a cross through it. Checked on the north case, where both edges sit on one axis.
    const std::array<MapPoint, 4> needle = map_heading_needle(blip, 0.0F);
    const float base_y = (needle.at(0).y + needle.at(1).y) * 0.5F;
    const float tip_y = (needle.at(2).y + needle.at(3).y) * 0.5F;
    EXPECT_NEAR(base_y, blip.py - kMapUnitHalf, 0.01F);
    EXPECT_NEAR(tip_y, blip.py - reach, 0.01F);
    // And its width is the nominal 1.8 px at the reference blip: 0.9 either side of the centre
    // line.
    EXPECT_NEAR(std::abs(needle.at(0).x - needle.at(1).x) * 0.5F, kMapHeadingLineHalfPixels, 0.01F);
}

// THE WHITE LINE ON THE MAP TRACKS TURNING (Harri, 2026-11-01: "the white line on the map that
// shows my direction doesn't change until I start to move. It should track as I'm turning."). It
// used to be the unit's VELOCITY heading, which a tank that is only turning does not have. He made
// the design call himself: the line points where he WOULD MOVE going forward, the HULL's heading,
// "that sounds wrong to me, but I think it's the right choice" -- and asked for the muzzle's
// direction to be one change away. `kMapLineAims` is that one change.

/// The frame with the world map up, the viewer's hull facing `heading` and its turret `turret`
/// further round, the tank standing still. The headings table is the app's own: it was observed
/// once, with the tank at rest, so it remembers the velocity heading 0.
[[nodiscard]] Scene map_frame(Rig& rig, const Headings& headings, float heading, float turret) {
    SceneOptions open = rig.options;
    open.show_world_map = true;
    open.headings = &headings;
    open.facing = SceneOptions::Facing{rig.own.at(0), heading, turret, 0.0F};
    return build_scene(rig.sim, open);
}

/// Whether the HUD halves of two frames are the same bytes. The facing also turns the drawn tank,
/// so the WORLD half differs between frames that only the map's line should tell apart.
[[nodiscard]] bool same_vertex(const SceneVertex& a, const SceneVertex& b) {
    return a.position == b.position && a.colour == b.colour && a.alpha == b.alpha && a.u == b.u
           && a.v == b.v && a.fog == b.fog;
}

[[nodiscard]] bool same_hud(const Scene& a, const Scene& b) {
    if (a.vertices.size() != b.vertices.size() || a.world_vertex_count != b.world_vertex_count) {
        return false;
    }
    for (std::size_t i = a.world_vertex_count; i < a.vertices.size(); ++i) {
        if (!same_vertex(a.vertices.at(i), b.vertices.at(i))) {
            return false;
        }
    }
    return true;
}

/// The screen direction (pixels, y down) from the driven blip's centre to the centroid of the
/// vertices that differ between `with` and `without`: the needle, the only thing that moved.
[[nodiscard]] std::array<float, 2> needle_direction(const Rig& rig, const Scene& with,
                                                    const Scene& without) {
    const WorldMap map = map_of(rig);
    const MapAsset* blip = nullptr;
    for (const MapAsset& asset : map.assets) {
        if (asset.driven) {
            blip = &asset;
        }
    }
    if (blip == nullptr || with.vertices.size() != without.vertices.size()) {
        ADD_FAILURE() << "the two frames must differ only in the needle";
        return {0.0F, 0.0F};
    }
    float sum_x = 0.0F;
    float sum_y = 0.0F;
    int count = 0;
    for (std::size_t i = with.world_vertex_count; i < with.vertices.size(); ++i) {
        if (same_vertex(with.vertices.at(i), without.vertices.at(i))) {
            continue;
        }
        const SceneVertex& v = with.vertices.at(i);
        const Projected p
            = project(rig.options.camera, kExtent, v.position[0], v.position[1], v.position[2]);
        sum_x += p.x;
        sum_y += p.y;
        ++count;
    }
    if (count == 0) {
        return {0.0F, 0.0F};
    }
    return {(sum_x / static_cast<float>(count)) - blip->px,
            (sum_y / static_cast<float>(count)) - blip->py};
}

TEST(MapLine, TracksTheHullWhileTheTankOnlyTurns) {
    Rig rig = make_rig();
    Headings headings;
    headings.observe(rig.sim); // standing still: the velocity heading is the remembered 0
    const Scene north = map_frame(rig, headings, 0.0F, 0.0F);
    const Scene east = map_frame(rig, headings, static_cast<float>(M_PI) * 0.5F, 0.0F);
    EXPECT_FALSE(same_hud(north, east)) << "a turn with no movement must move the line";
    // And it points where the hull points: east is right on the map, north is up.
    const std::array<float, 2> to_east = needle_direction(rig, east, north);
    EXPECT_GT(to_east.at(0), 3.0F);
    EXPECT_LT(std::abs(to_east.at(1)), std::abs(to_east.at(0)) * 0.5F);
    const std::array<float, 2> to_north = needle_direction(rig, north, east);
    EXPECT_LT(to_north.at(1), -3.0F);
    EXPECT_LT(std::abs(to_north.at(0)), std::abs(to_north.at(1)) * 0.5F);
}

TEST(MapLine, TheTurretsAimDoesNotMoveItWhileTheChoiceIsTheHull) {
    Rig rig = make_rig();
    Headings headings;
    headings.observe(rig.sim);
    ASSERT_EQ(kMapLineAims, MapLineAims::Hull) << "this test is about the shipped choice";
    EXPECT_TRUE(
        same_hud(map_frame(rig, headings, 0.7F, 0.0F), map_frame(rig, headings, 0.7F, 1.2F)))
        << "the turret swinging round with the hull held still changes nothing on the map";
}

TEST(MapLine, TheOtherChoiceIsTheMuzzleAndIsOneConstantAway) {
    Rig rig = make_rig();
    SceneOptions options = rig.options;
    options.facing = SceneOptions::Facing{rig.own.at(0), 0.7F, 0.5F, 0.0F};
    const sim::Unit& you = *rig.sim.find(rig.own.at(0));
    EXPECT_FLOAT_EQ(map_line_heading(options, you, MapLineAims::Hull), 0.7F);
    EXPECT_FLOAT_EQ(map_line_heading(options, you, MapLineAims::Muzzle), 1.2F)
        << "the muzzle is the hull's heading plus the turret's angle from it "
           "(SceneOptions::Facing)";
    EXPECT_FLOAT_EQ(map_line_heading(options, you), map_line_heading(options, you, kMapLineAims))
        << "and the default is the named constant, not a second copy of the choice";
}

TEST(MapLine, AUnitWithNoFacingKeepsItsVelocityHeading) {
    // A headless or observer frame has no facing; the line then reads the table as it always did.
    Rig rig = make_rig();
    Headings headings;
    headings.observe(rig.sim);
    SceneOptions options = rig.options;
    options.headings = &headings;
    const sim::Unit& you = *rig.sim.find(rig.own.at(0));
    EXPECT_FLOAT_EQ(map_line_heading(options, you), headings.of(you));
}

// ============================================================ the pools (Harri, 2026-11-02)
// "In BattleZone 2, the map shows the locations of all biometal pools."

/// A rig with `pools` on the map: your units near (40,40), the pools in the far corners and the
/// middle, none of them anywhere near the radar's reach of the viewer.
[[nodiscard]] Rig make_pool_rig(std::vector<sim::Pool> pools) {
    Rig rig = make_rig();
    sim::Scenario scenario{
        kSeed, {{UnitKind::Tank, Side::Player, 40, 40}, {UnitKind::Tank, Side::Enemy, 38, 60}}};
    scenario.pools = std::move(pools);
    rig.sim = sim::Sim::create(scenario);
    rig.options.show_world_map = true;
    rig.options.viewer_unit = rig.sim.units().front().id;
    rig.options.viewer_side = Side::Player;
    return rig;
}

TEST(WorldMapPools, EveryPoolIsOnTheMapWhereverItIsAndNotOnlyThoseInSight) {
    const Rig rig = make_pool_rig({sim::Pool{41, 41}, sim::Pool{220, 30}, sim::Pool{128, 200}});
    const WorldMap map = map_of(rig);

    ASSERT_EQ(map.pools.size(), 3U) << "the near one and both that are 100+ tiles out of the radar";
    for (std::size_t i = 0; i < map.pools.size(); ++i) {
        const sim::Pool& pool = rig.sim.pools().at(i);
        const MapPoint at = map_point(map.layout, static_cast<float>(pool.tile_x) + 0.5F,
                                      static_cast<float>(pool.tile_y) + 0.5F);
        EXPECT_FLOAT_EQ(map.pools.at(i).px, at.x) << "pool " << i << " at the middle of its tile";
        EXPECT_FLOAT_EQ(map.pools.at(i).py, at.y);
        EXPECT_GT(map.pools.at(i).radius, 0.0F);
    }
}

TEST(WorldMapPools, APoolsMarkIsJustABitBiggerThanAnAssetDotAndHasItsOwnSize) {
    // Harri, round 11 (AS): "They could be just a bit bigger than the dots that represent assets
    // like tanks." A vehicle's dot is `kMapUnitHalf` (2.0) a side-half. The ring's OUTER radius is
    // its own constant, 3.5 reference pixels (1.75 times the dot's half-size, 7 px across against
    // the dot's 4), pinned as a literal so neither the dot's nor the building's constant can drag
    // it along.
    EXPECT_FLOAT_EQ(kMapPoolRingRadius, 3.5F);
    const Rig rig = make_pool_rig({sim::Pool{128, 128}});
    const WorldMap map = map_of(rig);
    ASSERT_EQ(map.pools.size(), 1U);
    ASSERT_FALSE(map.assets.empty());
    float dot = map.assets.front().half;
    for (const MapAsset& asset : map.assets) {
        dot = std::min(dot, asset.half);
    }
    const float ratio = map.pools.front().radius / dot;
    EXPECT_GT(ratio, 1.2F) << "bigger than the dot, or it hides behind a unit on the pool";
    EXPECT_LE(ratio, 2.0F) << "but only a bit: not twice the dot";
    EXPECT_NEAR(ratio, 1.75F, 1.0e-4F);
    EXPECT_LT(map.pools.front().radius, kMapBuildingHalf * map_furniture_scale(map.layout))
        << "no longer building-sized: that was the square";
}

TEST(WorldMapPools, TheRingGeometryIsRoundAndNotASquare) {
    const int n = kMapPoolRingSegments;
    ASSERT_GE(n, 16) << "few enough segments and a circle is a polygon you can see";
    const std::vector<RingSegment> ring = ring_segments(10.0F, 20.0F, 3.5F, 2.5F, n);
    ASSERT_EQ(ring.size(), static_cast<std::size_t>(n));
    const auto distance = [](const std::array<float, 2>& p) {
        return std::hypot(p.at(0) - 10.0F, p.at(1) - 20.0F);
    };
    for (const RingSegment& seg : ring) {
        // Every corner of the outer edge is the same distance from the middle, and so is every
        // corner of the inner edge: a square's corners are 1.41 times its edges' middles.
        EXPECT_NEAR(distance(seg.outer_a), 3.5F, 1.0e-4F);
        EXPECT_NEAR(distance(seg.outer_b), 3.5F, 1.0e-4F);
        EXPECT_NEAR(distance(seg.inner_a), 2.5F, 1.0e-4F);
        EXPECT_NEAR(distance(seg.inner_b), 2.5F, 1.0e-4F);
        // ...and an edge's middle is within the polygon's own sag of the true circle.
        const std::array<float, 2> mid{(seg.outer_a.at(0) + seg.outer_b.at(0)) / 2.0F,
                                       (seg.outer_a.at(1) + seg.outer_b.at(1)) / 2.0F};
        EXPECT_GT(distance(mid), 3.5F * 0.99F);
    }
    // Neighbours share a corner: a closed ring with no gap.
    for (int i = 0; i < n; ++i) {
        const RingSegment& now = ring.at(static_cast<std::size_t>(i));
        const RingSegment& next = ring.at(static_cast<std::size_t>((i + 1) % n));
        EXPECT_NEAR(now.outer_b.at(0), next.outer_a.at(0), 1.0e-4F);
        EXPECT_NEAR(now.outer_b.at(1), next.outer_a.at(1), 1.0e-4F);
    }
}

TEST(WorldMapPools, TheRingIsThinAndNotADisc) {
    EXPECT_LE(kMapPoolRingBar, 1.5F) << "no thicker than the old square's bar";
    EXPECT_LE(kMapPoolRingBar, kMapPoolRingRadius * 0.35F)
        << "an outline, a fraction of the radius";
    EXPECT_GT(kMapPoolRingBar, 0.0F);
    const float inner = kMapPoolRingRadius - kMapPoolRingBar;
    EXPECT_LT(1.0F - ((inner * inner) / (kMapPoolRingRadius * kMapPoolRingRadius)), 0.6F)
        << "less than 60% of the circle's area is ink: the middle is open";
}

/// The vertices a map adds for its pools: `with` minus `without` (same map, no pools), which is one
/// run in the middle because the pools' marks are laid down together.
[[nodiscard]] std::vector<SceneVertex> pool_vertices(const Rig& with, const Rig& without) {
    const std::vector<SceneVertex> a = build_scene(with.sim, with.options).vertices;
    const std::vector<SceneVertex> b = build_scene(without.sim, without.options).vertices;
    std::size_t first = 0;
    while (first < b.size() && a.at(first).position == b.at(first).position) {
        ++first;
    }
    return {a.begin() + static_cast<std::ptrdiff_t>(first),
            a.begin() + static_cast<std::ptrdiff_t>(first + (a.size() - b.size()))};
}

TEST(WorldMapPools, ThePoolsMarkIsDrawnAsTwoRingsOfSegmentsAndEveryCornerIsOnACircle) {
    // Both far past the radar's reach: the map replaces the radar, so a pool the radar outlined
    // would take its outline off the frame as the map comes up and muddy the count.
    const Rig with = make_pool_rig({sim::Pool{128, 128}, sim::Pool{220, 30}});
    const Rig without = make_pool_rig({});
    const auto map_part = [](const Rig& rig) {
        SceneOptions off = rig.options;
        off.show_world_map = false;
        return build_scene(rig.sim, rig.options).vertices.size()
               - build_scene(rig.sim, off).vertices.size();
    };
    // A marker is a black ring under a white ring, each `kMapPoolRingSegments` quads of 6 vertices.
    const std::size_t per_pool = 2U * static_cast<std::size_t>(kMapPoolRingSegments) * 6U;
    EXPECT_EQ(map_part(with) - map_part(without), 2U * per_pool);
    EXPECT_GT(map_part(without), 0U) << "the map itself is drawn either way";

    // ONE pool, and the corners it puts on the screen: about the middle of them, every one lies at
    // one of four distances (the black edge's outer and inner, the white ring's outer and inner),
    // which a square outline could not do (its corners are 1.41 times further than its sides).
    const Rig one = make_pool_rig({sim::Pool{128, 128}});
    const std::vector<SceneVertex> marks = pool_vertices(one, without);
    ASSERT_EQ(marks.size(), per_pool);
    // In PIXELS: a vertex projected back through the camera (a circle on the screen is an ellipse
    // in the world once the panel is off the view's axis, so the world's own distances prove
    // nothing).
    std::vector<std::array<double, 2>> pixels;
    pixels.reserve(marks.size());
    std::array<double, 2> centre{};
    for (const SceneVertex& v : marks) {
        const Projected at = project(one.options.camera, one.options.extent, v.position.at(0),
                                     v.position.at(1), v.position.at(2));
        pixels.push_back({static_cast<double>(at.x), static_cast<double>(at.y)});
        centre.at(0) += static_cast<double>(at.x) / static_cast<double>(marks.size());
        centre.at(1) += static_cast<double>(at.y) / static_cast<double>(marks.size());
    }
    std::vector<double> reach;
    reach.reserve(marks.size());
    for (const std::array<double, 2>& p : pixels) {
        reach.push_back(std::hypot(p.at(0) - centre.at(0), p.at(1) - centre.at(1)));
    }
    const double widest = *std::max_element(reach.begin(), reach.end());
    // As fractions of the widest: radius + 1 edge px (black outer), radius (white outer),
    // radius - bar (white inner), radius - bar - 1 edge px (black inner), all at one scale.
    const double outer = kMapPoolRingRadius + 1.0F;
    const std::array<double, 4> expected{1.0, kMapPoolRingRadius / outer,
                                         (kMapPoolRingRadius - kMapPoolRingBar) / outer,
                                         (kMapPoolRingRadius - kMapPoolRingBar - 1.0F) / outer};
    for (const double r : reach) {
        bool on_a_circle = false;
        for (const double e : expected) {
            on_a_circle = on_a_circle || std::abs((r / widest) - e) < 0.03;
        }
        EXPECT_TRUE(on_a_circle) << "a corner at " << (r / widest) << " of the widest";
    }
}

TEST(WorldMapPools, AMapWithNoPoolsShowsNone) {
    EXPECT_TRUE(map_of(make_pool_rig({})).pools.empty());
}

} // namespace
// ---------------------------------------------------------------- the enemy, as the radar's blips

TEST(WorldMapBlips, AStationaryEnemyBlipsOnASweepFadesWithinASecondAndIsGoneBetween) {
    Rig rig = make_rig();
    const UnitId tank = rig.enemy.at(0); // 20 tiles from the viewer: inside the radar's 40
    ASSERT_EQ(rig.sim.tick(), 0U);
    ASSERT_EQ(rig.sim.find(tank)->vx.raw, 0);
    const auto blip_of = [&](UnitId id) -> std::optional<MapBlip> {
        const WorldMap map = map_of(rig);
        for (const MapBlip& blip : map.blips) {
            if (blip.id == id) {
                return blip;
            }
        }
        return std::nullopt;
    };
    float last = 2.0F;
    for (int tick = 0; tick <= 2 * static_cast<int>(protekt::game::kRadarSweepIntervalTicks) + 5;
         ++tick) {
        const protekt::sim::Tick now = rig.sim.tick();
        const std::optional<MapBlip> blip = blip_of(tank);
        const bool sweeping
            = now % protekt::game::kRadarSweepIntervalTicks < protekt::game::kRadarBlipFadeTicks;
        ASSERT_EQ(blip.has_value(), sweeping) << "tick " << now;
        ASSERT_EQ(rig.sim.find(tank)->vx.raw, 0) << "this enemy never moves in the rig";
        if (blip.has_value()) {
            const MapPoint where = map_point(
                map_of(rig).layout, static_cast<float>(rig.sim.find(tank)->x.raw) / 65536.0F,
                static_cast<float>(rig.sim.find(tank)->y.raw) / 65536.0F);
            EXPECT_FLOAT_EQ(blip->px, where.x);
            EXPECT_FLOAT_EQ(blip->py, where.y);
            if (now % protekt::game::kRadarSweepIntervalTicks == 0) {
                EXPECT_EQ(blip->alpha, 1.0F);
            } else {
                EXPECT_LT(blip->alpha, last) << "fading, tick " << now;
            }
            last = blip->alpha;
        }
        rig.sim.step();
    }
}

TEST(WorldMapBlips, OnlyWhatTheRadarCanReachAndNeverAnAsset) {
    Rig rig = make_rig();
    const WorldMap map = map_of(rig); // tick 0 is a sweep
    // The tank at 20 tiles, and (G115) the factory at 230,230 that the mortar bike at 200,220
    // reaches; the turret at 120,130 is beyond every friendly radar.
    ASSERT_EQ(map.blips.size(), 2U);
    EXPECT_EQ(map.blips.front().id, rig.enemy.at(0));
    EXPECT_EQ(map.assets.size(), rig.own.size()) << "assets are still your side alone";
    for (const MapAsset& asset : map.assets) {
        EXPECT_NE(asset.id, map.blips.front().id);
    }
    // G115: no driven unit no longer means no blips -- the map is the SIDE's, so it still lists
    // what the side's living radars reach (the same two).
    EXPECT_EQ(world_map(rig.sim, kExtent, Side::Player, UnitId{}, nullptr).blips.size(), 2U);
}

TEST(WorldMapBlips, AMovingEnemyIsOnTheMapBetweenSweepsToo) {
    Rig rig = make_rig();
    rig.sim.enqueue(protekt::sim::Order{
        rig.enemy.at(0), protekt::sim::orders::MoveTo{protekt::sim::Fixed::from_int(38),
                                                      protekt::sim::Fixed::from_int(75)}});
    for (int step = 0; step < 20; ++step) {
        rig.sim.step();
    }
    ASSERT_NE(rig.sim.tick() % protekt::game::kRadarSweepIntervalTicks, 0U);
    ASSERT_GE(rig.sim.tick() % protekt::game::kRadarSweepIntervalTicks,
              protekt::game::kRadarBlipFadeTicks - 10U);
    ASSERT_NE(rig.sim.find(rig.enemy.at(0))->vy.raw, 0) << "it is moving";
    for (int step = 0; step < 60; ++step) {
        const WorldMap map = map_of(rig);
        const bool shown = std::any_of(map.blips.begin(), map.blips.end(), [&](const MapBlip& b) {
            return b.id == rig.enemy.at(0) && b.alpha == 1.0F;
        });
        const sim::Unit* tank = rig.sim.find(rig.enemy.at(0));
        ASSERT_EQ(shown, tank->vx.raw != 0 || tank->vy.raw != 0) << rig.sim.tick();
        rig.sim.step();
    }
}

TEST(WorldMapBlips, AnEnemyThatFiredLatelyIsOnTheMapBetweenSweepsAndGoneAfterTheTail) {
    Rig rig = make_rig();
    const UnitId tank = rig.enemy.at(0);
    protekt::game::RadarActivity activity;
    const std::array<sim::Sim::Shot, 1> shots{sim::Sim::Shot{tank, rig.own.at(0)}};
    activity.observe(rig.sim.units(), shots, 31);
    const auto shown = [&](protekt::sim::Tick now) {
        // The map reads `sim.tick()`, so step the rig to `now` (nothing here moves the enemy).
        while (rig.sim.tick() < now) {
            rig.sim.step();
        }
        const WorldMap map = world_map(rig.sim, kExtent, Side::Player, rig.options.viewer_unit,
                                       nullptr, &activity);
        return std::any_of(map.blips.begin(), map.blips.end(),
                           [&](const MapBlip& b) { return b.id == tank && b.alpha == 1.0F; });
    };
    ASSERT_EQ(rig.sim.find(tank)->vx.raw, 0);
    EXPECT_TRUE(shown(100)) << "between sweeps, because it fired";
    EXPECT_TRUE(shown(181));
    EXPECT_FALSE(shown(182)) << "five seconds on, and no sweep is passing";
}

// ---- AQ: the target diamond. `t` marks a hostile; the radar and the map each draw a diamond round
// it that lives as long as the MARK does (until `t` again, or it dies), not as long as the blip.

/// The rig plus a hostile turret that never moves: a stationary enemy is on the radar only as a
/// sweep passes, which is the case where a mark tied to the blip would flicker.
struct TargetRig {
    Rig rig;
    UnitId target;
};

[[nodiscard]] TargetRig make_target_rig() {
    TargetRig out{make_rig({{UnitKind::Turret, Side::Enemy, 40, 55}}), UnitId{}};
    out.target = out.rig.enemy.back();
    return out;
}

[[nodiscard]] std::size_t scene_size(const TargetRig& t, bool map, UnitId lock) {
    SceneOptions options = t.rig.options;
    options.show_world_map = map;
    options.readout_lock = lock;
    return build_scene(t.rig.sim, options).vertices.size();
}

/// Look straight at `id` with the crosshair on it, as the point-readout tests do.
void look_at_unit(SceneOptions& options, const sim::Sim& world, UnitId id) {
    const sim::Unit* unit = world.find(id);
    const float one = static_cast<float>(sim::Fixed::kOne);
    const float x = static_cast<float>(unit->x.raw) / one * kMetresPerTile;
    const float z = static_cast<float>(unit->y.raw) / one * kMetresPerTile;
    options.camera.y
        = ground_metres(kSeed, unit->x, unit->y) + (unit_box_height_metres(unit->kind) * 0.5F);
    options.camera.pitch = 0.0F;
    options.viewer_side = Side::Player;
    options.driven_unit = options.viewer_unit;
    options.radius_tiles = 60;
    options.camera.yaw = std::atan2(x - options.camera.x, z - options.camera.z);
    options.aim = Aim{640.0F, 360.0F};
}

// ---- G115: RADARS ARE SHARED. The map draws what the SIDE's radars reach, wherever the driven
// craft stands. The rig's driven tank is at 40,40 and the enemy turret at 120,130 (107 tiles off).

TEST(SharedRadar, AFarSightingByAFriendlyScavengerIsOnTheMapAndTheTargetDiamond) {
    const Rig lone = make_rig();
    const WorldMap lone_map = map_of(lone);
    EXPECT_TRUE(std::none_of(lone_map.blips.begin(), lone_map.blips.end(), [&](const MapBlip& b) {
        return b.id == lone.enemy.back();
    })) << "control: the tank alone does not reach it";
    Rig rig = make_rig({{UnitKind::Scavenger, Side::Player, 100, 110}});
    const UnitId turret = rig.enemy.back();
    bool shown = false;
    for (int tick = 0; tick < static_cast<int>(kRadarSweepIntervalTicks) && !shown; ++tick) {
        const WorldMap map = map_of(rig);
        shown = std::any_of(map.blips.begin(), map.blips.end(),
                            [&](const MapBlip& b) { return b.id == turret; });
        rig.sim.step();
    }
    EXPECT_TRUE(shown) << "a still turret appears as a sweep passes";
    EXPECT_TRUE(
        world_map(rig.sim, kExtent, Side::Player, rig.options.viewer_unit, nullptr, nullptr, turret)
            .target.has_value())
        << "a marked target the side sees gets its diamond";
}

TEST(TargetMark, TheRadarDrawsADiamondRoundTheTarget) {
    TargetRig t = make_target_rig();
    const RadarPanel panel = radar_panel(kExtent);
    const int reach = viewer_radar_radius(t.rig.sim, t.rig.options.viewer_unit);
    const std::optional<RadarTarget> mark
        = radar_target(t.rig.sim.units(), t.rig.options.viewer_unit, 0.0F, panel, reach, t.target);
    if (!mark.has_value()) {
        FAIL() << "no diamond on the radar";
    }
    const RadarTarget ring = *mark;
    EXPECT_GT(ring.half, 0.0F);
    // The diamond is round the dot: it is the dot's own centre, and it is bigger than the dot.
    for (const RadarMark& dot :
         radar_marks(t.rig.sim.units(), t.rig.options.viewer_unit, 0.0F, panel, reach)) {
        if (dot.unit == t.target) {
            EXPECT_NEAR(ring.px, dot.px, 1.0F);
            EXPECT_NEAR(ring.py, dot.py, 1.0F);
            EXPECT_GT(ring.half, dot.half);
        }
    }
    EXPECT_GT(scene_size(t, false, t.target), scene_size(t, false, UnitId{}))
        << "and the radar's frame draws it";
}

TEST(TargetMark, TheMapDrawsTheSameDiamond) {
    TargetRig t = make_target_rig();
    const WorldMap with = world_map(t.rig.sim, kExtent, Side::Player, t.rig.options.viewer_unit,
                                    nullptr, nullptr, t.target);
    if (!with.target.has_value()) {
        FAIL() << "no diamond on the map";
    }
    const MapTarget ring = *with.target;
    const MapPoint where = map_point(with.layout, 40.0F, 55.0F);
    EXPECT_NEAR(ring.px, where.x, 1.0F);
    EXPECT_NEAR(ring.py, where.y, 1.0F);
    EXPECT_GT(ring.half, 0.0F);
    EXPECT_FALSE(map_of(t.rig).target.has_value()) << "no lock, no diamond";
    EXPECT_GT(scene_size(t, true, t.target), scene_size(t, true, UnitId{}));
}

TEST(TargetMark, ItSurvivesTheSweepThatTakesTheBlipAway) {
    // THE LIFETIME RULE. The turret is still, so its blip is there for the first second of each
    // five-second sweep and gone for the rest. The diamond is player intent: it is drawn at every
    // tick of the sweep, by the same four bars, and does not follow the blip.
    TargetRig t = make_target_rig();
    bool blip_seen = false;
    bool blip_gone = false;
    for (int tick = 0; tick < 2 * static_cast<int>(kRadarSweepIntervalTicks); ++tick) {
        const WorldMap plain = map_of(t.rig);
        const bool blip = std::any_of(plain.blips.begin(), plain.blips.end(),
                                      [&](const MapBlip& b) { return b.id == t.target; });
        (blip ? blip_seen : blip_gone) = true;
        const WorldMap marked = world_map(t.rig.sim, kExtent, Side::Player,
                                          t.rig.options.viewer_unit, nullptr, nullptr, t.target);
        ASSERT_TRUE(marked.target.has_value()) << "tick " << t.rig.sim.tick();
        if (tick % 25 == 0) {
            EXPECT_EQ(scene_size(t, false, t.target) - scene_size(t, false, UnitId{}), 24U)
                << "radar, tick " << t.rig.sim.tick();
            EXPECT_EQ(scene_size(t, true, t.target) - scene_size(t, true, UnitId{}), 24U)
                << "map, tick " << t.rig.sim.tick();
        }
        t.rig.sim.step();
    }
    EXPECT_TRUE(blip_seen);
    EXPECT_TRUE(blip_gone) << "the test only means something if the blip really does go";
}

TEST(TargetMark, TAgainClearsItAndTheViewsLoseTheDiamond) {
    TargetRig t = make_target_rig();
    Rig& rig = t.rig;
    // Point the crosshair at the turret, as the point-readout tests do.
    look_at_unit(rig.options, rig.sim, t.target);
    Interaction player{rig.options.viewer_unit};
    input::InputFrame press{};
    press.keys.push_back(input::KeyEvent{input::kKeyT, true, false});
    player.handle(press, rig.sim, rig.options);
    ASSERT_EQ(player.readout_lock(), t.target) << "t on an enemy asset marks it";
    EXPECT_TRUE(world_map(rig.sim, kExtent, Side::Player, rig.options.viewer_unit, nullptr, nullptr,
                          player.readout_lock())
                    .target.has_value());
    player.handle(press, rig.sim, rig.options);
    EXPECT_FALSE(player.readout_lock().valid()) << "t again clears it";
    EXPECT_FALSE(world_map(rig.sim, kExtent, Side::Player, rig.options.viewer_unit, nullptr,
                           nullptr, player.readout_lock())
                     .target.has_value());
}

TEST(TargetMark, DestroyingTheTargetClearsItEverywhere) {
    TargetRig t = make_target_rig();
    sim::Sim& world = t.rig.sim;
    // Kill it by hand: a dead unit is `alive == false` in the table, and that is all the views see.
    const sim::UnitId id = t.target;
    sim::Sim alive = world;
    ASSERT_TRUE(radar_target(alive.units(), t.rig.options.viewer_unit, 0.0F, radar_panel(kExtent),
                             viewer_radar_radius(alive, t.rig.options.viewer_unit), id)
                    .has_value());
    std::vector<sim::Unit> units(alive.units().begin(), alive.units().end());
    for (sim::Unit& unit : units) {
        if (unit.id == id) {
            unit.alive = false;
        }
    }
    EXPECT_FALSE(radar_target(units, t.rig.options.viewer_unit, 0.0F, radar_panel(kExtent),
                              viewer_radar_radius(alive, t.rig.options.viewer_unit), id)
                     .has_value())
        << "a dead unit has no diamond on the radar";
    // The map: a target that is not in the sim at all (an empty world) is no diamond either.
    const sim::Sim gone
        = sim::Sim::create(sim::Scenario{kSeed, {{UnitKind::Tank, Side::Player, 40, 40}}});
    EXPECT_FALSE(
        world_map(gone, kExtent, Side::Player, t.rig.options.viewer_unit, nullptr, nullptr, id)
            .target.has_value());
    // And the key's own lock goes with the unit (Interaction's update, as the readout tests pin).
    Interaction player{t.rig.options.viewer_unit};
    look_at_unit(t.rig.options, world, id);
    input::InputFrame press{};
    press.keys.push_back(input::KeyEvent{input::kKeyT, true, false});
    player.handle(press, world, t.rig.options);
    ASSERT_EQ(player.readout_lock(), id);
    player.handle(input::InputFrame{}, gone, t.rig.options);
    EXPECT_FALSE(player.readout_lock().valid());
}

TEST(WorldMap, YouAreNotABuildingTheTurretYouDriveIsDrawnAsYou) {
    // G53, Harri: "Suddenly the map indicator of my location and direction is HUGE ... only when
    // I'm in a turret." A turret was a building to `blip_half`, 6.5, so the unit he drives was
    // 3.25x a tank's dot. The driven unit is drawn as HIM (a vehicle's 2.0), whatever its kind.
    // Literals, so the test cannot follow the constant. Player turrets at 60,60 and 70,70.
    Rig rig = make_rig(
        {{UnitKind::Turret, Side::Player, 60, 60}, {UnitKind::Turret, Side::Player, 70, 70}});
    const UnitId mine = rig.own.back();
    const UnitId other = rig.own.at(rig.own.size() - 2);
    const WorldMap map = world_map(rig.sim, kExtent, Side::Player, mine, nullptr);
    const auto find = [&](UnitId id) {
        return std::find_if(map.assets.begin(), map.assets.end(),
                            [&](const MapAsset& a) { return a.id == id; });
    };
    ASSERT_NE(find(mine), map.assets.end());
    ASSERT_NE(find(other), map.assets.end());
    EXPECT_TRUE(find(mine)->driven);
    EXPECT_NEAR(find(mine)->half, 2.0F, 1.0e-4F) << "the turret he is sitting in";
    // And EVERY turret: a point defence is not a factory ("the turret's green dot is huge too").
    EXPECT_NEAR(find(other)->half, 2.0F, 1.0e-4F) << "a turret he is not in";
    // A Factory is still the building's square.
    for (const MapAsset& asset : map.assets) {
        if (rig.sim.find(asset.id)->kind == UnitKind::Factory) {
            EXPECT_NEAR(asset.half, 6.5F, 1.0e-4F);
        }
    }
}

TEST(WorldMap, TheNeedleIsCappedWhateverTheFrameOrBlipSize) {
    // The needle grows with the frame (the blip's half over `kMapUnitHalf`) only up to
    // `kMapNeedleMaxScale` (1.5), so a 4K frame is not a slab: at 2160 high (scale 3) it is 1.5x
    // its 11.34 px, not 3x. At the reference frame it is still 3 mm, 11.34 px (the test above).
    Rig rig = make_rig();
    const WorldMap map
        = world_map(rig.sim, Extent{3840, 2160}, Side::Player, rig.options.viewer_unit, nullptr);
    const auto driven = std::find_if(map.assets.begin(), map.assets.end(),
                                     [](const MapAsset& a) { return a.driven; });
    ASSERT_NE(driven, map.assets.end());
    EXPECT_NEAR(driven->half, 6.0F, 1.0e-4F);
    const std::array<MapPoint, 4> needle = map_heading_needle(*driven, 0.0F);
    const float base_y = (needle.at(0).y + needle.at(1).y) * 0.5F;
    const float tip_y = (needle.at(2).y + needle.at(3).y) * 0.5F;
    EXPECT_NEAR(base_y - tip_y, 11.34F * 1.5F, 0.01F);
    // A building-sized blip handed to the needle does not make a slab either.
    MapAsset big{};
    big.half = 6.5F;
    const std::array<MapPoint, 4> slab = map_heading_needle(big, 0.0F);
    EXPECT_LE(((slab.at(0).y + slab.at(1).y) * 0.5F) - ((slab.at(2).y + slab.at(3).y) * 0.5F),
              11.34F * 1.5F + 0.01F);
}

TEST(WorldMap, TheEditorsMarkerIsWhereTheCameraIsAndPointsWhereItLooks) {
    const WorldMapLayout layout = world_map_layout(kExtent);
    // Camera metres to tiles: 2 m a tile. Camera at tile (40, 60) looking east (yaw +90 degrees).
    const MapAsset at = map_view_marker(layout, 80.0F, 120.0F, 1.0F);
    const MapPoint expect = map_point(layout, 40.0F, 60.0F);
    EXPECT_NEAR(at.px, expect.x, 1.0e-3F);
    EXPECT_NEAR(at.py, expect.y, 1.0e-3F);
    EXPECT_TRUE(at.driven) << "it is drawn in the player's white";
    EXPECT_GT(at.half, kMapUnitHalf) << "big: he has asked for that";
    // Off the map (the editor flies past the edge) it stays on the map's edge.
    const MapAsset off = map_view_marker(layout, -500.0F, 9000.0F, 1.0F);
    EXPECT_NEAR(off.px, layout.x, 1.0e-3F);
    EXPECT_NEAR(off.py, layout.y, 1.0e-3F);
}

TEST(WorldMap, TheEditorFrameCarriesTheMapAndItFollowsTheLook) {
    Rig rig = make_rig();
    SceneOptions options = rig.options;
    options.viewer_unit = UnitId{};
    options.show_world_map = true;
    options.map_follows_camera = true;
    const auto white_near
        = [&](const Scene& scene, const Camera& eye, const MapPoint& p, float within) {
              std::size_t count = 0;
              for (std::size_t i = scene.world_vertex_count; i < scene.vertices.size(); ++i) {
                  const SceneVertex& v = scene.vertices.at(i);
                  if (v.colour[0] != 1.0F || v.colour[1] != 1.0F || v.colour[2] != 1.0F) {
                      continue;
                  }
                  const Projected q
                      = project(eye, options.extent, v.position[0], v.position[1], v.position[2]);
                  if (std::abs(q.x - p.x) < within && std::abs(q.y - p.y) < within) {
                      ++count;
                  }
              }
              return count;
          };
    const WorldMapLayout layout = world_map_layout(options.extent);
    const MapPoint here
        = map_point(layout, options.camera.x / kMetresPerTile, options.camera.z / kMetresPerTile);
    options.camera.yaw = 0.0F; // north
    const Camera north_eye = options.camera;
    const Scene north = build_scene(rig.sim, options);
    options.camera.yaw = 3.14159265F; // south
    const Scene south = build_scene(rig.sim, options);
    EXPECT_GT(white_near(north, north_eye, here, 8.0F), 0U) << "the marker is at his position";
    EXPECT_FALSE(same_bytes(north, south)) << "and the needle follows the view";
    SceneOptions plain = options;
    plain.map_follows_camera = false;
    plain.camera = north_eye;
    EXPECT_GT(white_near(north, north_eye, here, 8.0F),
              white_near(build_scene(rig.sim, plain), north_eye, here, 8.0F));
}

} // namespace protekt::game

// G21: THE EDIT MODE. Harri (2026-11-22): "Of course no enemies would be present in edit mode."
// So: a still world with NO battle in it -- no unit of either side, no tick ever stepped -- and
// leaving it writes no battle into anything: not the file (which only ever gets the canonical
// writer's map), and not the world the next game reads (the ground it installed is taken down).
// And the mode's hands: the crosshair is the brush, the click edits the corner under it, and the
// save is the round trip's own, refusals and all.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

#include "protekt/app/map_edit.hpp"
#include "protekt/app/map_editor.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/world/ground.hpp"

namespace {

namespace app = protekt::app;
namespace game = protekt::game;
namespace input = protekt::input;
namespace sim = protekt::sim;
namespace world = protekt::world;

constexpr game::Extent kExtent{320, 180};
constexpr float kFrameSeconds = 1.0F / 30.0F;

std::string slurp(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string proving_ground_text() {
    return slurp(std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map");
}

/// A scratch copy of a map's text, removed when the test ends.
class ScratchMap {
public:
    explicit ScratchMap(const std::string& name, const std::string& text)
        : path_(std::filesystem::temp_directory_path() / name) {
        std::ofstream file(path_, std::ios::binary | std::ios::trunc);
        file << text;
    }
    ~ScratchMap() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    ScratchMap(const ScratchMap&) = delete;
    ScratchMap& operator=(const ScratchMap&) = delete;
    ScratchMap(ScratchMap&&) = delete;
    ScratchMap& operator=(ScratchMap&&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    [[nodiscard]] app::MapParse load() const { return app::load_map_file(path_); }

private:
    std::filesystem::path path_;
};

input::InputFrame keys(std::int32_t scancode, bool ctrl = false) {
    input::InputFrame frame;
    frame.keys.push_back(input::KeyEvent{scancode, true, false, ctrl});
    frame.keys.push_back(input::KeyEvent{scancode, false, false, ctrl});
    return frame;
}

input::InputFrame click(input::MouseButton button, bool shift = false, bool ctrl = false) {
    input::InputFrame frame;
    frame.clicks.push_back(input::Click{0, 0, button, true, shift, ctrl});
    frame.clicks.push_back(input::Click{0, 0, button, false, shift, ctrl});
    return frame;
}

input::InputFrame press(input::MouseButton button, bool down = true) {
    input::InputFrame frame;
    frame.clicks.push_back(input::Click{0, 0, button, down, false, false});
    return frame;
}

/// Every height on the map, summed: a raise anywhere inside the map moves it by the brush's whole
/// falloff, whichever corner the crosshair is on, so this counts applications even if the rising
/// ground moves the aim.
long long height_sum(const app::MapDoc& map) {
    long long sum = 0;
    for (const int h : map.heights) {
        sum += h;
    }
    return sum;
}

/// The camera over the middle of the Proving Ground, looking steeply down a little north of it.
game::Camera over_the_middle() {
    game::Camera camera;
    camera.x = 30.0F * game::kMetresPerTile;
    camera.z = 34.0F * game::kMetresPerTile;
    camera.y = 40.0F;
    camera.yaw = 3.14159265F; // north, toward row 0
    camera.pitch = -1.1F;
    return camera;
}

// ---- 3. EDIT MODE DOES NOT SIMULATE -------------------------------------------------------------

TEST(MapEditor, NoBattleUnitExistsAndNoTickIsEverStepped) {
    const ScratchMap scratch{"protekt_g21_still.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    EXPECT_TRUE(editor.world().units().empty()) << editor.world().units().size() << " units";
    EXPECT_TRUE(editor.world().scraps().empty());
    const std::uint64_t hash = editor.world().state_hash();

    // Fly, look, raise, lower, flatten, place: a minute of editing.
    for (int frame = 0; frame < 60; ++frame) {
        input::InputFrame hands;
        hands.keys.push_back(input::KeyEvent{input::kKeyW, true});
        hands.mouse_dx = 3.0F;
        if (frame % 10 == 0) {
            hands.clicks.push_back(input::Click{0, 0, input::MouseButton::Left, true});
        }
        (void)editor.frame(hands, kExtent, kFrameSeconds);
        if (frame % 10 == 9) {
            (void)editor.scene(); // drawing it steps nothing either
        }
    }
    EXPECT_EQ(editor.world().tick(), 0U);
    EXPECT_TRUE(editor.world().units().empty());
    EXPECT_EQ(editor.world().state_hash(), hash);
}

TEST(MapEditor, LeavingWithoutASaveWritesNothingAndTakesItsGroundDown) {
    const std::string text = proving_ground_text();
    const ScratchMap scratch{"protekt_g21_leave.map", text};
    {
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        EXPECT_TRUE(world::ground_installed());
        editor.place_camera(over_the_middle());
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        EXPECT_TRUE(editor.unsaved());
        // The first Ctrl+Q with an edit unsaved only warns; the second leaves.
        EXPECT_EQ(editor.frame(keys(input::kKeyQ, true), kExtent, kFrameSeconds),
                  app::EditRequest::Stay);
        EXPECT_NE(editor.message().find("unsaved"), std::string::npos) << editor.message();
        EXPECT_EQ(editor.frame(keys(input::kKeyQ, true), kExtent, kFrameSeconds),
                  app::EditRequest::Quit);
    }
    EXPECT_EQ(slurp(scratch.path()), text);  // the file is the file he had
    EXPECT_FALSE(world::ground_installed()); // and the world is the seed's again
}

TEST(MapEditor, ASavedEditIsTheMapAndNoBattleIsWrittenIntoIt) {
    const ScratchMap scratch{"protekt_g21_saved.map", proving_ground_text()};
    const app::MapDoc original = scratch.load().map;
    app::MapDoc edited;
    {
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        editor.place_camera(over_the_middle());
        for (int frame = 0; frame < 5; ++frame) {
            (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        }
        EXPECT_EQ(editor.frame(keys(input::kKeyS, true), kExtent, kFrameSeconds),
                  app::EditRequest::Stay);
        EXPECT_FALSE(editor.unsaved()) << editor.message();
        edited = editor.doc();
        // Ctrl+Q after a save leaves at once.
        EXPECT_EQ(editor.frame(keys(input::kKeyQ, true), kExtent, kFrameSeconds),
                  app::EditRequest::Quit);
    }
    // The file is exactly the canonical writer's text of the edited document -- nothing else: the
    // same spawns (not where any unit stood), no pools (the seed still lays them), the one volume.
    EXPECT_EQ(slurp(scratch.path()), app::write_map(edited));
    EXPECT_EQ(edited.spawns, original.spawns);
    EXPECT_EQ(edited.pools, original.pools);
    EXPECT_EQ(edited.volumes, original.volumes);
    EXPECT_NE(edited.heights, original.heights);
}

// ---- THE CROSSHAIR IS THE BRUSH -----------------------------------------------------------------

TEST(MapEditor, LeftClickRaisesAndRightClickLowersTheCornerUnderTheCrosshair) {
    const ScratchMap scratch{"protekt_g21_click.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    const std::optional<app::EditAim> aim = editor.aim();
    ASSERT_TRUE(aim.has_value());
    const app::Corner centre = aim.value_or(app::EditAim{}).corner;
    const app::MapDoc before = editor.doc();

    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    app::MapDoc expected = before;
    (void)app::raise_ground(expected, centre.x, centre.y, app::kBrushRadiusDefault, app::kEditStep);
    EXPECT_EQ(editor.doc(), expected);
    EXPECT_EQ(app::corner_height(editor.doc(), centre.x, centre.y),
              app::corner_height(before, centre.x, centre.y) + 8);

    // The raise moved the ground the crosshair is on; aim at the same corner again to lower it.
    editor.place_camera(over_the_middle());
    (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    ASSERT_EQ(editor.aim().value_or(app::EditAim{}).corner, centre);
    (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.doc(), before); // up 8 and down 8, the same falloff: the very map again

    // Shift is the coarse step, Ctrl the fine one.
    (void)editor.frame(click(input::MouseButton::Left, true), kExtent, kFrameSeconds);
    EXPECT_EQ(app::corner_height(editor.doc(), centre.x, centre.y),
              app::corner_height(before, centre.x, centre.y) + app::kEditStepCoarse);
}

TEST(MapEditor, TheFlattenBrushPicksUpAHeightAndLaysAPadAtIt) {
    const ScratchMap scratch{"protekt_g21_flatten.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 1), kExtent, kFrameSeconds); // `2`: FLATTEN
    EXPECT_EQ(editor.tool(), app::EditTool::Flatten);
    const app::Corner centre = editor.aim().value_or(app::EditAim{}).corner;

    // Right click picks up the height under the crosshair; two wheel notches lift it by 16.
    (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.flatten_height(), app::corner_height(editor.doc(), centre.x, centre.y));
    input::InputFrame wheel;
    wheel.wheel = 2;
    (void)editor.frame(wheel, kExtent, kFrameSeconds);
    const int pad = app::corner_height(editor.doc(), centre.x, centre.y) + 16;
    EXPECT_EQ(editor.flatten_height(), pad);
    // `]` twice: radius 4.
    (void)editor.frame(keys(input::kKeyRightBracket), kExtent, kFrameSeconds);
    (void)editor.frame(keys(input::kKeyRightBracket), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.radius(), 4);

    const app::MapDoc before = editor.doc();
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    app::MapDoc expected = before;
    (void)app::flatten_ground(expected, centre.x, centre.y, 4, pad);
    EXPECT_EQ(editor.doc(), expected);
}

TEST(MapEditor, APoolOnAMapThatNamedNoneKeepsTheSeedsPoolsAndAddsOne) {
    const ScratchMap scratch{"protekt_g21_pool.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    // The Proving Ground names no pool, so the still world shows the seed's.
    ASSERT_TRUE(editor.doc().pools.empty());
    const std::vector<sim::Pool> seed_pools = editor.world().pools();
    ASSERT_FALSE(seed_pools.empty());

    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 4), kExtent, kFrameSeconds); // `5`: POOL
    const std::optional<app::EditAim> aim = editor.aim();
    ASSERT_TRUE(aim.has_value());
    const app::EditAim at = aim.value_or(app::EditAim{});
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);

    std::vector<sim::Pool> expected = seed_pools;
    expected.push_back(sim::Pool{at.tile_x, at.tile_y});
    EXPECT_EQ(editor.doc().pools, expected) << editor.message();
    EXPECT_EQ(editor.world().pools(), expected); // and the mode shows the pools it will play
    EXPECT_TRUE(editor.world().units().empty());

    // Right click takes it off again; the seed's stay written down.
    (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.doc().pools, seed_pools);
}

TEST(MapEditor, ASpawnClickMovesThatSidesSpawnToTheTileUnderTheCrosshair) {
    const ScratchMap scratch{"protekt_g21_spawn.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 3), kExtent, kFrameSeconds); // `4`: ENEMY SPAWN
    const app::EditAim at = editor.aim().value_or(app::EditAim{});
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    app::MapDoc expected = scratch.load().map;
    ASSERT_EQ(app::place_spawn(expected, "enemy", at.tile_x, at.tile_y), "");
    EXPECT_EQ(editor.doc(), expected) << editor.message();
}

// ---- THE SAVE IS THE ROUND TRIP'S ---------------------------------------------------------------

TEST(MapEditor, ASaveTheRoundTripRefusesIsRefusedHereAndF12StaysInTheMode) {
    const std::string text = proving_ground_text() + "\n# his note at the end\n";
    const ScratchMap scratch{"protekt_g21_refused.map", text};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.frame(keys(input::kKeyS, true), kExtent, kFrameSeconds),
              app::EditRequest::Stay);
    EXPECT_NE(editor.message().find("comment"), std::string::npos) << editor.message();
    EXPECT_TRUE(editor.unsaved());
    EXPECT_EQ(editor.frame(keys(input::kKeyF12), kExtent, kFrameSeconds), app::EditRequest::Stay);
    EXPECT_EQ(slurp(scratch.path()), text);
}

TEST(MapEditor, F12SavesAndAsksForABattleOnTheSavedFile) {
    const ScratchMap scratch{"protekt_g21_play.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.frame(keys(input::kKeyF12), kExtent, kFrameSeconds), app::EditRequest::Play);
    EXPECT_FALSE(editor.unsaved());
    const app::MapParse back = scratch.load();
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map, editor.doc());
}

// ---- G25: THE BRUSH KEEPS GOING, AND MOVES WHILE IT DOES ---------------------------------------
//
// Harri: "after a very short delay, keeping the mouse button down would keep raising or lowering
// ... I could also MOVE the brush as it's doing its thing." A held button repeats the same brush
// after `kEditRepeatDelaySeconds` (0.30 s), every `kEditRepeatSeconds` (0.10 s) after that; while
// it repeats, it paints wherever the crosshair now is, filling the corners a fast drag skips.

constexpr float kTick = 0.05F; // frames that fall well clear of the 0.30 and 0.10 boundaries

TEST(MapEditor, AHeldButtonRepeatsTheSameBrushAfterTheDelay) {
    EXPECT_FLOAT_EQ(app::kEditRepeatDelaySeconds, 0.30F);
    EXPECT_FLOAT_EQ(app::kEditRepeatSeconds, 0.10F);
    const ScratchMap scratch{"protekt_g25_hold.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(input::InputFrame{}, kExtent, kTick);
    const app::Corner centre = editor.aim().value_or(app::EditAim{}).corner;
    const app::MapDoc before = editor.doc();
    app::MapDoc once = before;
    (void)app::raise_ground(once, centre.x, centre.y, app::kBrushRadiusDefault, app::kEditStep);
    const long long kernel = height_sum(once) - height_sum(before);
    ASSERT_GT(kernel, 0);
    const auto applications = [&]() {
        const long long moved = height_sum(editor.doc()) - height_sum(before);
        EXPECT_EQ(moved % kernel, 0) << "a whole number of brushes";
        return moved / kernel;
    };
    const auto hold = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            (void)editor.frame(input::InputFrame{}, kExtent, kTick);
        }
    };

    // A tap is still one raise, however long after it the frames run.
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kTick);
    hold(20);
    EXPECT_EQ(applications(), 1);

    (void)editor.frame(press(input::MouseButton::Left), kExtent, kTick);
    EXPECT_EQ(applications(), 2) << "the press itself raises at once";
    hold(5); // 0.25 s held
    EXPECT_EQ(applications(), 2) << "inside the delay nothing repeats";
    hold(2); // 0.35 s: the first repeat, at 0.30
    EXPECT_EQ(applications(), 3);
    hold(20); // 1.35 s: repeats at 0.30, 0.40, ... 1.30 -- eleven
    EXPECT_EQ(applications(), 13);
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kTick);
    hold(20);
    EXPECT_EQ(applications(), 13) << "the release stops it";

    // The right button LOWERS the same way.
    (void)editor.frame(press(input::MouseButton::Right), kExtent, kTick);
    hold(7); // 0.35 s
    (void)editor.frame(press(input::MouseButton::Right, false), kExtent, kTick);
    EXPECT_EQ(applications(), 11) << "the press and one repeat, down";
}

TEST(MapEditor, DraggingWhileItRepeatsPaintsAnUnbrokenRidge) {
    const ScratchMap scratch{"protekt_g25_drag.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKeyMinus), kExtent, kTick);
    (void)editor.frame(keys(input::kKeyMinus), kExtent, kTick);
    ASSERT_EQ(editor.radius(), 0) << "one corner a brush, so every painted corner shows";
    const app::MapDoc before = editor.doc();

    (void)editor.frame(press(input::MouseButton::Left), kExtent, kTick);
    // Looking about inside the delay does not paint: a tap that jiggles is still a tap.
    input::InputFrame look;
    look.mouse_dy = -20.0F;
    (void)editor.frame(look, kExtent, kTick);
    (void)editor.frame(look, kExtent, kTick);
    EXPECT_EQ(height_sum(editor.doc()) - height_sum(before), app::kEditStep);
    for (int i = 0; i < 5; ++i) {
        (void)editor.frame(input::InputFrame{}, kExtent, kTick); // past the delay, standing still
    }
    const app::Corner start = editor.aim().value_or(app::EditAim{}).corner;
    // Now a steady drag north, a frame at a time, faster than the repeat could keep up with
    // alone: about a corner and more a frame at 30 frames a second.
    for (int i = 0; i < 8; ++i) {
        (void)editor.frame(look, kExtent, kFrameSeconds);
    }
    const app::Corner end = editor.aim().value_or(app::EditAim{}).corner;
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kFrameSeconds);
    ASSERT_EQ(end.x, start.x) << "looking up along the yaw keeps the column";
    ASSERT_LT(end.y, start.y - 6) << "not vacuous: the brush travelled";
    for (int y = end.y; y <= start.y; ++y) {
        EXPECT_GT(app::corner_height(editor.doc(), start.x, y),
                  app::corner_height(before, start.x, y))
            << "corner (" << start.x << "," << y << ") on the stroke was not painted";
    }
    for (int y = end.y; y <= start.y; ++y) {
        EXPECT_EQ(app::corner_height(editor.doc(), start.x + 2, y),
                  app::corner_height(before, start.x + 2, y))
            << "off the stroke";
    }
}

TEST(MapEditor, OnlyTheGroundBrushesRepeatAndTheFlattenPickUpDoesNot) {
    const ScratchMap scratch{"protekt_g25_tools.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 1), kExtent, kTick); // `2`: FLATTEN
    const app::MapDoc before = editor.doc();
    (void)editor.frame(press(input::MouseButton::Right), kExtent, kTick); // pick up a height
    for (int i = 0; i < 20; ++i) {
        (void)editor.frame(input::InputFrame{}, kExtent, kTick);
    }
    (void)editor.frame(press(input::MouseButton::Right, false), kExtent, kTick);
    EXPECT_EQ(editor.doc(), before) << "a held pick-up changes nothing";

    (void)editor.frame(keys(input::kKey1 + 4), kExtent, kTick); // `5`: POOL
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kTick);
    const app::MapDoc one_pool = editor.doc();
    for (int i = 0; i < 20; ++i) {
        (void)editor.frame(input::InputFrame{}, kExtent, kTick);
    }
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kTick);
    EXPECT_EQ(editor.doc(), one_pool) << "a held placement places once";
}

// ---- G29: deleting the LAST pool leaves none, and the file says so ------------------------------

/// The tile the crosshair is on over the middle of the Proving Ground (pool tool not needed).
sim::Pool the_aimed_tile() {
    const ScratchMap probe{"protekt_g29_probe.map", proving_ground_text()};
    app::MapEditor editor{probe.load(), probe.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 4), kExtent, kFrameSeconds);
    const std::optional<app::EditAim> aim = editor.aim();
    const app::EditAim at = aim.value_or(app::EditAim{});
    return sim::Pool{at.tile_x, at.tile_y};
}

std::string with_one_pool(const sim::Pool& pool) {
    return proving_ground_text() + "\n[[pool]]\nx = " + std::to_string(pool.tile_x)
           + "\ny = " + std::to_string(pool.tile_y) + "\n";
}

TEST(MapEditor, DeletingTheLastPoolSavesAMapWithNoneAndItReloadsWithNone) {
    const sim::Pool only = the_aimed_tile();
    const ScratchMap scratch{"protekt_g29_last.map", with_one_pool(only)};
    {
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        ASSERT_EQ(editor.doc().pools, std::vector<sim::Pool>{only});
        editor.place_camera(over_the_middle());
        (void)editor.frame(keys(input::kKey1 + 4), kExtent, kFrameSeconds);
        (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
        EXPECT_TRUE(editor.doc().pools.empty());
        EXPECT_TRUE(editor.world().pools().empty())
            << "the mode shows what he made: no pool, not the seed's again (" << editor.message()
            << ")";
        const app::MapSave saved = editor.save();
        ASSERT_TRUE(saved.ok) << saved.error;
    }
    const app::MapParse back = scratch.load();
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_TRUE(back.map.pools.empty());
    const world::ScopedGround guard(app::map_ground(back.map));
    const sim::Scenario scenario
        = sim::skirmish(back.map.seed, app::map_scenario_data(back.map, sim::default_data()));
    EXPECT_TRUE(scenario.pools.empty()) << "the map plays with no pools";
    // And reopened in the mode: still none, nothing comes back.
    app::MapEditor again{back, scratch.path(), 0};
    EXPECT_TRUE(again.world().pools().empty());
    // Placing one on that map makes it a map with exactly that one: the seed's do not return.
    again.place_camera(over_the_middle());
    (void)again.frame(keys(input::kKey1 + 4), kExtent, kFrameSeconds);
    (void)again.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    EXPECT_EQ(again.doc().pools, std::vector<sim::Pool>{only}) << again.message();
    EXPECT_EQ(again.world().pools(), std::vector<sim::Pool>{only});
}

// ---- G44: THE GROUND-TYPE BRUSH IN THE MODE -----------------------------------------------------

TEST(MapEditor, TheTerrainToolPaintsTheChosenKindAndASaveReopensWithIt) {
    const ScratchMap scratch{"protekt_g44_paint.map", proving_ground_text()};
    const app::MapDoc before = scratch.load().map;
    {
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        editor.place_camera(over_the_middle());
        (void)editor.frame(keys(input::kKey1 + 5), kExtent, kFrameSeconds); // `6`: GROUND TYPE
        ASSERT_EQ(editor.tool(), app::EditTool::Terrain);
        EXPECT_EQ(editor.terrain_kind(), world::Terrain::Rough) << "the first brush is rough";
        (void)editor.frame(keys(input::kKey0), kExtent, kFrameSeconds); // `0`: CRATER
        EXPECT_EQ(editor.terrain_kind(), world::Terrain::Crater);
        EXPECT_EQ(editor.tool(), app::EditTool::Terrain);
        const app::EditAim aim = editor.aim().value_or(app::EditAim{});
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        app::MapDoc expected = before;
        (void)app::paint_terrain(expected, aim.tile_x, aim.tile_y, app::kBrushRadiusDefault,
                                 world::Terrain::Crater);
        EXPECT_EQ(editor.doc(), expected);
        EXPECT_EQ(editor.doc().terrain[editor.doc().index(aim.tile_x, aim.tile_y)],
                  world::Terrain::Crater);
        EXPECT_TRUE(editor.unsaved());
        // The heights were not touched by a paint.
        EXPECT_EQ(editor.doc().heights, before.heights);
        // Right click picks the kind up from the tile under the crosshair (FLAT somewhere flat).
        (void)editor.frame(keys(input::kKey1 + 6), kExtent, kFrameSeconds); // `7`: FLAT
        EXPECT_EQ(editor.terrain_kind(), world::Terrain::Flat);
        (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
        EXPECT_EQ(editor.terrain_kind(), world::Terrain::Crater) << "picked up the crater";
        ASSERT_TRUE(editor.save().ok);
    }
    const app::MapParse back = scratch.load();
    ASSERT_TRUE(back.ok) << back.error;
    int craters = 0;
    for (const world::Terrain t : back.map.terrain) {
        craters += t == world::Terrain::Crater ? 1 : 0;
    }
    int craters_before = 0;
    for (const world::Terrain t : before.terrain) {
        craters_before += t == world::Terrain::Crater ? 1 : 0;
    }
    EXPECT_GT(craters, craters_before);
}

TEST(MapEditor, HoldingThePaintBrushPaintsAlongTheDrag) {
    const ScratchMap scratch{"protekt_g44_drag.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 5), kExtent, kFrameSeconds);
    (void)editor.frame(keys(input::kKey1 + 8), kExtent, kFrameSeconds); // `9`: RIDGE
    ASSERT_EQ(editor.terrain_kind(), world::Terrain::Ridge);
    const app::MapDoc before = editor.doc();
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kFrameSeconds);
    const app::MapDoc after_press = editor.doc();
    // Held past the delay with the crosshair swept sideways: tiles far from the press get painted.
    for (int i = 0; i < 40; ++i) {
        input::InputFrame hands;
        hands.mouse_dx = 6.0F;
        (void)editor.frame(hands, kExtent, kFrameSeconds);
    }
    int ridge_after = 0;
    int ridge_press = 0;
    for (std::size_t i = 0; i < before.terrain.size(); ++i) {
        ridge_after += editor.doc().terrain[i] == world::Terrain::Ridge ? 1 : 0;
        ridge_press += after_press.terrain[i] == world::Terrain::Ridge ? 1 : 0;
    }
    EXPECT_GT(ridge_after, ridge_press) << "a held brush keeps going and paints";
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kFrameSeconds);
}

TEST(MapEditor, ThePreviewIsTintedByTheKindAndTheHudNamesIt) {
    EXPECT_NE(app::terrain_preview_colour(world::Terrain::Crater),
              app::terrain_preview_colour(world::Terrain::Rough));
    EXPECT_NE(app::terrain_preview_colour(world::Terrain::Ridge),
              app::terrain_preview_colour(world::Terrain::Flat));
    EXPECT_NE(app::terrain_preview_colour(world::Terrain::Flat),
              app::terrain_preview_colour(world::Terrain::Crater));
    EXPECT_EQ(app::terrain_name(world::Terrain::Crater), "CRATER");
    EXPECT_EQ(app::terrain_name(world::Terrain::Rough), "ROUGH");
    EXPECT_EQ(app::terrain_name(world::Terrain::Ridge), "RIDGE");
    EXPECT_EQ(app::terrain_name(world::Terrain::Flat), "FLAT");

    // The menu row of the tool in hand carries the kind's name, big and plain.
    const auto rows = app::edit_menu_rows(app::EditTool::Terrain, 2, 0, world::Terrain::Crater);
    bool named = false;
    for (const game::MenuRow& row : rows) {
        named = named || row.verb.find("CRATER") != std::string::npos;
    }
    EXPECT_TRUE(named);

    // And the scene differs between kinds under the same crosshair: the tint is drawn.
    const ScratchMap scratch{"protekt_g44_tint.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 5), kExtent, kFrameSeconds);
    (void)editor.frame(keys(input::kKey1 + 7), kExtent, kFrameSeconds); // `8`: ROUGH
    const game::Scene rough = editor.scene();
    (void)editor.frame(keys(input::kKey0), kExtent, kFrameSeconds); // `0`: CRATER
    const game::Scene crater = editor.scene();
    const auto drawn_in = [](const game::Scene& scene, const protekt::math::Vec3& colour) {
        return std::any_of(scene.vertices.begin(), scene.vertices.end(),
                           [&](const game::SceneVertex& v) { return v.colour == colour; });
    };
    const auto rough_tint = app::terrain_preview_colour(world::Terrain::Rough);
    const auto crater_tint = app::terrain_preview_colour(world::Terrain::Crater);
    EXPECT_TRUE(drawn_in(rough, rough_tint));
    EXPECT_FALSE(drawn_in(rough, crater_tint));
    EXPECT_TRUE(drawn_in(crater, crater_tint));
    EXPECT_FALSE(drawn_in(crater, rough_tint));
}

} // namespace

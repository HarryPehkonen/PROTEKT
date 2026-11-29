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

} // namespace

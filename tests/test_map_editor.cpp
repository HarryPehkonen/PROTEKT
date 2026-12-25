// G21: THE EDIT MODE. Harri (2026-11-22): "Of course no enemies would be present in edit mode."
// So: a still world with NO battle in it -- no unit of either side, no tick ever stepped -- and
// leaving it writes no battle into anything: not the file (which only ever gets the canonical
// writer's map), and not the world the next game reads (the ground it installed is taken down).
// And the mode's hands: the crosshair is the brush, the click edits the corner under it, and the
// save is the round trip's own, refusals and all.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>

#include "protekt/app/map_edit.hpp"
#include "protekt/app/map_editor.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/scenery.hpp"
#include "protekt/game/time_of_day.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/scenario.hpp"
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

// G73: the eye he brings in from the battle sits half a metre over the ground, lower than the
// editor's own flight floor; the first frame must not lift it ("do not snap").
TEST(MapEditor, AnEyeBroughtInFromTheBattleStaysWhereItWasOnTheFirstFrame) {
    const ScratchMap scratch{"protekt_g73_eye.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    game::Camera eye;
    eye.x = 30.0F * game::kMetresPerTile;
    eye.z = 34.0F * game::kMetresPerTile;
    eye.y
        = game::ground_metres(0, eye.x / game::kMetresPerTile, eye.z / game::kMetresPerTile) + 0.5F;
    eye.yaw = 1.25F;
    eye.pitch = -0.2F;
    editor.place_camera(eye);
    (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    EXPECT_FLOAT_EQ(editor.camera().x, eye.x);
    EXPECT_FLOAT_EQ(editor.camera().y, eye.y);
    EXPECT_FLOAT_EQ(editor.camera().z, eye.z);
    EXPECT_FLOAT_EQ(editor.camera().yaw, eye.yaw);
    EXPECT_FLOAT_EQ(editor.camera().pitch, eye.pitch);
}

// G77: the battle's eye gives the editor its PLACE and heading, never its height or pitch: the
// eye is a tank-height view looking forward, the editor's own start is high and looking down.
TEST(MapEditor, AStartFromTheBattleEyeKeepsThePlaceButTheEditorsHeightAndPitch) {
    const ScratchMap scratch{"protekt_g77_start.map", proving_ground_text()};
    app::MapEditor fresh{scratch.load(), scratch.path(), 0};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    game::Camera eye;
    eye.x = 30.0F * game::kMetresPerTile;
    eye.z = 34.0F * game::kMetresPerTile;
    eye.y
        = game::ground_metres(0, eye.x / game::kMetresPerTile, eye.z / game::kMetresPerTile) + 0.5F;
    eye.yaw = 1.25F;
    eye.pitch = -0.02F;
    eye.up = protekt::math::Vec3{0.3F, 0.9F, 0.1F};
    editor.start_over(eye);
    const game::Camera& got = editor.camera();
    EXPECT_FLOAT_EQ(got.x, eye.x);
    EXPECT_FLOAT_EQ(got.z, eye.z);
    EXPECT_FLOAT_EQ(got.yaw, eye.yaw);
    EXPECT_FLOAT_EQ(got.pitch, app::kEditStartPitch);
    // Never lower than the editor's own start, and so over every hill on the map.
    EXPECT_FLOAT_EQ(got.y, fresh.camera().y);
    EXPECT_GE(got.y,
              game::ground_metres(0, got.x / game::kMetresPerTile, got.z / game::kMetresPerTile)
                  + app::kEditStartAboveMetres);
    EXPECT_FLOAT_EQ(got.up[1], 1.0F);
    EXPECT_FLOAT_EQ(got.up[0], 0.0F);
    // The free camera still flies down and up: the first frame does not move it by itself.
    (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    EXPECT_FLOAT_EQ(editor.camera().y, fresh.camera().y);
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

// ---- G91: THE NUMBER HE READS IS THE NUMBER THE FILE HOLDS
// --------------------------------------- He reported: the editor said 148 167 and big.map said 147
// 166. The editor printed the lattice CORNER nearest the point (rounded) while a spawn, a pool and
// a plant are placed on the TILE (floored): a crosshair on a tile's middle reads one more in each
// axis. Whatever tool is in hand, the two numbers the status line shows must be the two the saved
// file holds for what it places.

/// The two integers after `word` in a status line, or nullopt when the word is not there.
std::optional<std::array<int, 2>> numbers_after(const std::string& line, const std::string& word) {
    const std::size_t at = line.find(word + " ");
    if (at == std::string::npos) {
        return std::nullopt;
    }
    std::istringstream in(line.substr(at + word.size()));
    std::array<int, 2> out{};
    if (!(in >> out[0] >> out[1])) {
        return std::nullopt;
    }
    return out;
}

/// An editor whose crosshair is on a tile's far half in both axes, so its nearest corner is NOT
/// the tile (the case the report was). Fails the test when no such aim is found.
void aim_past_the_middle(app::MapEditor& editor) {
    for (int dx = 0; dx < 10; ++dx) {
        for (int dz = 0; dz < 10; ++dz) {
            game::Camera camera = over_the_middle();
            camera.x += 0.1F * static_cast<float>(dx) * game::kMetresPerTile;
            camera.z += 0.1F * static_cast<float>(dz) * game::kMetresPerTile;
            editor.place_camera(camera);
            (void)editor.frame(input::InputFrame{}, kExtent,
                               0.0F); // the crosshair is set by a frame
            const std::optional<app::EditAim> at = editor.aim();
            if (at.has_value() && at->corner.x == at->tile_x + 1
                && at->corner.y == at->tile_y + 1) {
                return;
            }
        }
    }
    FAIL() << "no aim with the corner one past the tile";
}

TEST(MapEditorReadout, TheTileHeReadsIsTheTileTheSavedFileHoldsForSpawnsAndPool) {
    struct Case {
        std::int32_t key;
        const char* name;
    };
    for (const Case& which : {Case{input::kKey1 + 2, "player"}, Case{input::kKey1 + 3, "enemy"},
                              Case{input::kKey1 + 4, "pool"}}) {
        SCOPED_TRACE(which.name);
        const ScratchMap scratch{"protekt_g91_readout.map", proving_ground_text()};
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        aim_past_the_middle(editor);
        (void)editor.frame(keys(which.key), kExtent, kFrameSeconds);
        const app::EditAim at = editor.aim().value_or(app::EditAim{});
        ASSERT_TRUE(editor.aim().has_value());
        const std::string line = editor.status_line();
        const std::optional<std::array<int, 2>> read = numbers_after(line, "TILE").has_value()
                                                           ? numbers_after(line, "TILE")
                                                           : numbers_after(line, "CORNER");
        ASSERT_TRUE(read.has_value()) << line;
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        ASSERT_TRUE(editor.save().ok);
        const app::MapDoc saved = scratch.load().map;
        std::array<int, 2> held{-1, -1};
        if (std::string{which.name} == "pool") {
            ASSERT_FALSE(saved.pools.empty());
            const auto found = std::find(saved.pools.begin(), saved.pools.end(),
                                         sim::Pool{at.tile_x, at.tile_y});
            ASSERT_NE(found, saved.pools.end());
            held = {found->tile_x, found->tile_y};
        } else {
            const auto found = std::find_if(
                saved.spawns.begin(), saved.spawns.end(),
                [&](const app::MapSpawn& spawn) { return spawn.side == which.name; });
            ASSERT_NE(found, saved.spawns.end());
            held = {found->x, found->y};
        }
        EXPECT_EQ(read.value_or(std::array<int, 2>{-1, -1}), held) << "the HUD said: " << line;
        // And the game reads the same tile back: the scenario's base is the file's tile.
        if (std::string{which.name} != "pool") {
            const sim::ScenarioData data = app::map_scenario_data(saved, sim::ScenarioData{});
            const std::optional<sim::BaseTile> base
                = std::string{which.name} == "player" ? data.player_base : data.enemy_base;
            ASSERT_TRUE(base.has_value());
            EXPECT_EQ(base.value_or(sim::BaseTile{-1, -1}).x, held[0]);
            EXPECT_EQ(base.value_or(sim::BaseTile{-1, -1}).y, held[1]);
        }
    }
}

// ---- G93: ONE LINE, THREE NUMBERS ---------------------------------------------------------------
// The tile under the crosshair, as the file writes it, and as a script's relative points write it:
// tiles from the human base and tiles from the alien base. A side with no base shows nothing.

TEST(MapEditorReadout, TheTileLineAlsoSaysTheOffsetFromEachBase) {
    const ScratchMap scratch{"protekt_g93_offsets.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 2), kExtent, kFrameSeconds); // `3`: PLAYER SPAWN
    const std::string line = editor.status_line();
    const auto tile = numbers_after(line, "TILE");
    const auto human = numbers_after(line, "HUMAN");
    const auto alien = numbers_after(line, "ALIEN");
    ASSERT_TRUE(tile.has_value() && human.has_value() && alien.has_value()) << line;
    const auto bases = app::map_bases(editor.doc());
    ASSERT_TRUE(bases[0].has_value() && bases[1].has_value());
    const sim::BaseTile h = bases[0].value_or(sim::BaseTile{});
    const sim::BaseTile a = bases[1].value_or(sim::BaseTile{});
    EXPECT_EQ(human.value_or(std::array<int, 2>{}),
              (std::array<int, 2>{tile.value_or(std::array<int, 2>{})[0] - h.x,
                                  tile.value_or(std::array<int, 2>{})[1] - h.y}))
        << line;
    EXPECT_EQ(alien.value_or(std::array<int, 2>{}),
              (std::array<int, 2>{tile.value_or(std::array<int, 2>{})[0] - a.x,
                                  tile.value_or(std::array<int, 2>{})[1] - a.y}))
        << line;
    EXPECT_EQ(line.find("TILE", line.find("TILE") + 1), std::string::npos)
        << "one readout: " << line;
}

TEST(MapEditorReadout, AfterTheBaseIsMovedHereTheTileReadsZeroZeroFromThatBase) {
    const ScratchMap scratch{"protekt_g93_moved.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 2), kExtent, kFrameSeconds); // `3`: PLAYER SPAWN
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    const std::string line = editor.status_line();
    const auto human = numbers_after(line, "HUMAN");
    ASSERT_TRUE(human.has_value()) << line;
    EXPECT_EQ(human.value_or(std::array<int, 2>{9, 9}), (std::array<int, 2>{0, 0})) << line;
}

// His ruling, 2026-12-17: reading a HEIGHT is when he needs the offsets most ("I only see CORNER
// 140 160"), and the numbers must not slide when a value loses a digit. Both halves are pinned
// here: the height tools carry HUMAN and ALIEN, and those fields start on the same character as
// they do on a placement tool.
TEST(MapEditorReadout, TheHeightToolSaysTheOffsetFromEachBaseAndNothingSlides) {
    const ScratchMap scratch{"protekt_corner_offsets.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 1), kExtent,
                       kFrameSeconds); // `2`: FLATTEN, a corner tool
    const std::string corner_line = editor.status_line();
    const auto corner = numbers_after(corner_line, "CORNER");
    const auto human = numbers_after(corner_line, "HUMAN");
    const auto alien = numbers_after(corner_line, "ALIEN");
    ASSERT_TRUE(corner.has_value() && human.has_value() && alien.has_value()) << corner_line;
    const auto bases = app::map_bases(editor.doc());
    ASSERT_TRUE(bases[0].has_value() && bases[1].has_value());
    const sim::BaseTile h = bases[0].value_or(sim::BaseTile{});
    const sim::BaseTile a = bases[1].value_or(sim::BaseTile{});
    EXPECT_EQ(human.value_or(std::array<int, 2>{}),
              (std::array<int, 2>{corner.value_or(std::array<int, 2>{})[0] - h.x,
                                  corner.value_or(std::array<int, 2>{})[1] - h.y}))
        << corner_line;
    EXPECT_EQ(alien.value_or(std::array<int, 2>{}),
              (std::array<int, 2>{corner.value_or(std::array<int, 2>{})[0] - a.x,
                                  corner.value_or(std::array<int, 2>{})[1] - a.y}))
        << corner_line;
    // The same two fields, on a placement tool: the columns must not move between the two.
    (void)editor.frame(keys(input::kKey1 + 2), kExtent, kFrameSeconds); // `3`: PLAYER SPAWN
    const std::string tile_line = editor.status_line();
    EXPECT_EQ(tile_line.find("HUMAN"), corner_line.find("HUMAN"))
        << corner_line << "  ||  " << tile_line;
    EXPECT_EQ(tile_line.find("ALIEN"), corner_line.find("ALIEN"))
        << corner_line << "  ||  " << tile_line;
}

TEST(MapEditorReadout, ASideWithNoBaseShowsNothingForThatHalf) {
    app::MapDoc doc = app::parse_map(proving_ground_text()).map;
    doc.spawns.erase(std::remove_if(doc.spawns.begin(), doc.spawns.end(),
                                    [](const app::MapSpawn& s) { return s.side == "enemy"; }),
                     doc.spawns.end());
    const ScratchMap scratch{"protekt_g93_nobase.map", app::write_map(doc)};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKey1 + 2), kExtent, kFrameSeconds);
    const std::string line = editor.status_line();
    EXPECT_TRUE(numbers_after(line, "HUMAN").has_value()) << line;
    EXPECT_EQ(line.find("ALIEN"), std::string::npos) << line;
}

// ---- G74: THE SMOOTHING BRUSH IN THE MODE -------------------------------------------------------

/// The Proving Ground flattened to nothing with a pad of 64 under the aim of `over_the_middle`.
std::string padded_text(const app::Corner& pad) {
    app::MapDoc map = app::parse_map(proving_ground_text()).map;
    std::fill(map.heights.begin(), map.heights.end(), 0);
    (void)app::flatten_ground(map, pad.x, pad.y, 4, 64);
    return app::write_map(map);
}

TEST(MapEditorSmooth, MSelectsItAndAClickIsOnePassAtTheCornerUnderTheCrosshair) {
    // Where the crosshair lands on a flat plain, then the pad one tile beyond it.
    const ScratchMap probe{"protekt_g74_probe.map", padded_text({0, 0})};
    app::MapEditor where{probe.load(), probe.path(), 0};
    where.place_camera(over_the_middle());
    (void)where.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    const app::Corner aimed = where.aim().value_or(app::EditAim{}).corner;

    const ScratchMap scratch{"protekt_g74_click.map", padded_text({aimed.x - 4, aimed.y})};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKeyM), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.tool(), app::EditTool::Smooth);
    const auto rows
        = app::edit_menu_rows(editor.tool(), 2, 0, world::Terrain::Flat, game::SceneryKind::Tree);
    const auto lit = std::count_if(rows.begin(), rows.end(), [](const game::MenuRow& row) {
        return row.enabled && row.key == "M";
    });
    EXPECT_EQ(lit, 1) << "M is a row of the palette, lit while the brush is in hand";

    const app::MapDoc before = editor.doc();
    const app::Corner centre = editor.aim().value_or(app::EditAim{}).corner;
    (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.doc(), before) << "the right button does nothing";
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    app::MapDoc expected = before;
    (void)app::smooth_ground(expected, centre.x, centre.y, app::kBrushRadiusDefault);
    EXPECT_NE(expected, before);
    EXPECT_EQ(editor.doc(), expected);
    EXPECT_TRUE(editor.unsaved());
}

TEST(MapEditorSmooth, HeldItPassesOnTheClockNotPerFrame) {
    // The same 0.95 s of holding, at 20 frames a second and at 60: the same passes, so the same
    // heights -- a fast machine does not smooth more than a slow one.
    const ScratchMap probe{"protekt_g74_probe2.map", padded_text({0, 0})};
    app::MapEditor where{probe.load(), probe.path(), 0};
    where.place_camera(over_the_middle());
    (void)where.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    const app::Corner aimed = where.aim().value_or(app::EditAim{}).corner;
    const std::string text = padded_text({aimed.x - 3, aimed.y});

    const auto held_for = [&](float frame_seconds, int frames, const std::string& name) {
        const ScratchMap scratch{name, text};
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        editor.place_camera(over_the_middle());
        (void)editor.frame(keys(input::kKeyM), kExtent, frame_seconds);
        (void)editor.frame(press(input::MouseButton::Left), kExtent, frame_seconds);
        for (int i = 0; i < frames; ++i) {
            (void)editor.frame(input::InputFrame{}, kExtent, frame_seconds);
        }
        return editor.doc();
    };
    const app::MapDoc slow
        = held_for(0.05F, 19, "protekt_g74_slow.map"); // 0.95 s: clear of a repeat boundary
    const app::MapDoc fast = held_for(1.0F / 60.0F, 57, "protekt_g74_fast.map"); // 0.95 s
    EXPECT_NE(slow, app::parse_map(text).map);
    EXPECT_EQ(slow, fast);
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

// ---- G159: DISCARD THE EDITS AND GO BACK TO THE GAME --------------------------------------------
//
// Harri: "A fourth option is to discard and return to game, or just 'DISCARD'." And: "CTRL-Q quits
// everything. Q lowers the camera. Escape could be re-purposed to just discard and return."

/// An editor over the middle of `map` with one raise in it that nobody saved.
void raise_once(app::MapEditor& editor) {
    editor.place_camera(over_the_middle());
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    ASSERT_TRUE(editor.unsaved());
}

TEST(MapEditorDiscard, EscapeAsksFirstAndDiscardsSecondAndTheFileIsUntouched) {
    const std::string text = proving_ground_text();
    const ScratchMap scratch{"protekt_g159_discard.map", text};
    const auto written = std::filesystem::last_write_time(scratch.path());
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    raise_once(editor);
    const app::MapDoc edited = editor.doc();
    EXPECT_EQ(editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds),
              app::EditRequest::Stay);
    EXPECT_EQ(editor.doc(), edited) << "the first press changes nothing";
    EXPECT_TRUE(editor.unsaved());
    EXPECT_EQ(editor.message(), "unsaved edits: CTRL S saves them, ESC again discards them and "
                                "returns to the game");
    EXPECT_EQ(editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds),
              app::EditRequest::DiscardAndPlay);
    EXPECT_EQ(slurp(scratch.path()), text) << "discarding writes nothing";
    EXPECT_EQ(std::filesystem::last_write_time(scratch.path()), written);
}

TEST(MapEditorDiscard, TheWarningIsFirstOnTheLineWhereItIsOnTheScreen) {
    // The readout alone fills a 1280 px line, so a warning after it is off the right edge: he would
    // see nothing happen, press again, and lose the edits.
    const ScratchMap scratch{"protekt_g159_seen.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    raise_once(editor);
    for (const bool quit : {false, true}) {
        (void)editor.frame(quit ? keys(input::kKeyQ, true) : keys(input::kKeyEscape), kExtent,
                           kFrameSeconds);
        const std::string line = editor.status_line();
        EXPECT_EQ(line.find(quit ? app::kQuitWarning : app::kDiscardWarning), 0U) << line;
        EXPECT_NE(line.find("EDIT  GROUND"), std::string::npos) << line;
    }
    (void)editor.frame(keys(input::kKeyS, true), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.status_line().find("EDIT  GROUND"), 0U) << "the readout is back in its place";
}

TEST(MapEditorDiscard, WithNothingUnsavedOneEscapePlays) {
    const ScratchMap scratch{"protekt_g159_clean.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    EXPECT_EQ(editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds),
              app::EditRequest::DiscardAndPlay);
    raise_once(editor);
    (void)editor.frame(keys(input::kKeyS, true), kExtent, kFrameSeconds);
    ASSERT_FALSE(editor.unsaved()) << editor.message();
    EXPECT_EQ(editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds),
              app::EditRequest::DiscardAndPlay);
}

TEST(MapEditorDiscard, CtrlQStillQuitsAndItsWarningSaysSo) {
    const ScratchMap scratch{"protekt_g159_quit.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    raise_once(editor);
    EXPECT_EQ(editor.frame(keys(input::kKeyQ, true), kExtent, kFrameSeconds),
              app::EditRequest::Stay);
    EXPECT_EQ(editor.message(), "unsaved edits: CTRL S saves them, CTRL Q again discards them and "
                                "ends the program");
    EXPECT_EQ(editor.frame(keys(input::kKeyQ, true), kExtent, kFrameSeconds),
              app::EditRequest::Quit);
}

TEST(MapEditorDiscard, OneExitsWarningDoesNotArmTheOther) {
    const ScratchMap scratch{"protekt_g159_two.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    raise_once(editor);
    // Turn about: each press is the FIRST of its own exit, and says its own sentence.
    for (int turn = 0; turn < 2; ++turn) {
        EXPECT_EQ(editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds),
                  app::EditRequest::Stay);
        EXPECT_NE(editor.message().find("ESC again"), std::string::npos) << editor.message();
        EXPECT_EQ(editor.frame(keys(input::kKeyQ, true), kExtent, kFrameSeconds),
                  app::EditRequest::Stay);
        EXPECT_NE(editor.message().find("CTRL Q again"), std::string::npos) << editor.message();
    }
}

TEST(MapEditorDiscard, AWarningNoLongerOnTheScreenHasToBeSaidAgain) {
    // A comment after `[map]`: this file's saves are refused.
    const std::string text = proving_ground_text() + "\n# his note at the end\n";
    const ScratchMap scratch{"protekt_g159_stale.map", text};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    raise_once(editor);
    (void)editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds);
    (void)editor.frame(keys(input::kKeyS, true), kExtent, kFrameSeconds); // he tries to keep it
    ASSERT_NE(editor.message().find("not saved"), std::string::npos) << editor.message();
    EXPECT_EQ(editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds), app::EditRequest::Stay)
        << "the refusal took the warning's place";
    // Another edit is more to lose than the warning was about, and takes the sentence down.
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kFrameSeconds);
    (void)editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds);
    (void)editor.frame(input::InputFrame{}, kExtent, app::kEditRepeatDelaySeconds + 0.01F);
    EXPECT_EQ(editor.message(), "") << "the held brush went on";
    EXPECT_EQ(editor.frame(keys(input::kKeyEscape), kExtent, kFrameSeconds),
              app::EditRequest::Stay);
}

TEST(MapEditorDiscard, AKeyHeldDownIsOnePressHoweverLongItRepeats) {
    const ScratchMap scratch{"protekt_g159_held.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    raise_once(editor);
    for (const bool quit : {false, true}) {
        input::KeyEvent held{quit ? input::kKeyQ : input::kKeyEscape, true, false, quit};
        input::InputFrame down;
        down.keys.push_back(held);
        EXPECT_EQ(editor.frame(down, kExtent, kFrameSeconds), app::EditRequest::Stay);
        held.repeat = true;
        input::InputFrame again;
        again.keys.push_back(held);
        for (int i = 0; i < 30; ++i) {
            ASSERT_EQ(editor.frame(again, kExtent, kFrameSeconds), app::EditRequest::Stay)
                << "repeat " << i;
        }
    }
}

TEST(MapEditorDiscard, ABareQIsStillTheCamerasAndNeitherQuitsNorDiscards) {
    const ScratchMap scratch{"protekt_g159_camera.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    raise_once(editor);
    const auto hold = [&](std::int32_t scancode) {
        const float from = editor.camera().y;
        input::InputFrame down;
        down.keys.push_back(input::KeyEvent{scancode, true});
        for (int i = 0; i < 5; ++i) {
            EXPECT_EQ(editor.frame(down, kExtent, kFrameSeconds), app::EditRequest::Stay);
        }
        input::InputFrame up;
        up.keys.push_back(input::KeyEvent{scancode, false});
        EXPECT_EQ(editor.frame(up, kExtent, kFrameSeconds), app::EditRequest::Stay);
        return editor.camera().y - from;
    };
    EXPECT_LT(hold(input::kKeyQ), -1.0F) << "Q lowers it";
    EXPECT_GT(hold(input::kKeyE), 1.0F) << "E raises it";
    EXPECT_EQ(editor.message(), "") << "and neither is an exit, warned or not";
}

TEST(MapEditorDiscard, TheMenuNamesAllFourExitsInLettersTheHudCanDraw) {
    const auto rows = app::edit_menu_rows(app::EditTool::Ground, 2, 0, world::Terrain::Flat,
                                          game::SceneryKind::Tree);
    ASSERT_GE(rows.size(), 4U);
    const std::array<std::array<std::string, 2>, 4> exits{{{"CTRL S", "SAVE"},
                                                           {"F12", "SAVE AND PLAY"},
                                                           {"ESC", "DISCARD EDITS AND PLAY"},
                                                           {"CTRL Q", "QUIT"}}};
    for (std::size_t i = 0; i < exits.size(); ++i) {
        const game::MenuRow& row = rows.at(rows.size() - exits.size() + i);
        EXPECT_EQ(row.key, exits.at(i).at(0));
        EXPECT_EQ(row.verb, exits.at(i).at(1));
        for (const char c : exits.at(i).at(0) + exits.at(i).at(1)) {
            EXPECT_EQ(game::glyph_coverage(c, 5, 5).empty(), c == ' ') << "no glyph for " << c;
        }
    }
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
    const auto rows = app::edit_menu_rows(app::EditTool::Terrain, 2, 0, world::Terrain::Crater,
                                          game::SceneryKind::Tree);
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

// ---- G49b: THE PLANT BRUSH
// ------------------------------------------------------------------------

/// How many plants of `kind` the document holds, and where the first one is.
std::size_t plants_of(const app::MapDoc& map, game::SceneryKind kind) {
    return static_cast<std::size_t>(
        std::count_if(map.scenery.begin(), map.scenery.end(),
                      [&](const app::MapScenery& p) { return p.kind == kind; }));
}

/// The brush at radius 0 (one tile), by the key the editor already has.
void radius_zero(app::MapEditor& editor) {
    for (int i = 0; i < 9 && editor.radius() > 0; ++i) {
        (void)editor.frame(keys(input::kKeyLeftBracket), kExtent, kFrameSeconds);
    }
    ASSERT_EQ(editor.radius(), 0);
}

/// Where the plant cycle stands: 0 is NONE, 1.. are the six kinds in order.
int plant_slot(const app::MapEditor& editor) {
    return editor.plant_none() ? 0 : static_cast<int>(editor.plant_kind()) + 1;
}

/// Tabs until the cycle is on `slot`.
void plant_to_slot(app::MapEditor& editor, int slot) {
    for (int i = 0; i < 8 && plant_slot(editor) != slot; ++i) {
        (void)editor.frame(keys(input::kKeyTab), kExtent, kFrameSeconds);
    }
    ASSERT_EQ(plant_slot(editor), slot);
}

input::InputFrame shift_tab() {
    input::InputFrame frame;
    frame.keys.push_back(input::KeyEvent{input::kKeyTab, true, true, false});
    frame.keys.push_back(input::KeyEvent{input::kKeyTab, false, true, false});
    return frame;
}

TEST(MapEditorPlants, PTakesTheBrushAndTabChoosesTheKindBothWays) {
    const ScratchMap scratch{"protekt_g49b_kinds.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.tool(), app::EditTool::Scenery);
    const int first = plant_slot(editor);
    (void)editor.frame(keys(input::kKeyTab), kExtent, kFrameSeconds);
    EXPECT_EQ(plant_slot(editor), (first + 1) % 7); // G129: NONE and the six kinds
    (void)editor.frame(shift_tab(), kExtent, kFrameSeconds);
    EXPECT_EQ(plant_slot(editor), first);
    // All six kinds are reachable, bush and thicket among them, and the menu names the one in hand.
    std::set<std::string> seen;
    for (int i = 0; i < 7; ++i) {
        (void)editor.frame(keys(input::kKeyTab), kExtent, kFrameSeconds);
        if (!editor.plant_none()) {
            seen.insert(app::plant_name(editor.plant_kind()));
        }
    }
    EXPECT_EQ(seen, (std::set<std::string>{"TREE", "ROCK", "SHRUB", "GRASS", "BUSH", "THICKET"}));
    const auto rows = app::edit_menu_rows(app::EditTool::Scenery, 2, 0, world::Terrain::Rough,
                                          game::SceneryKind::Thicket);
    const auto named = std::any_of(rows.begin(), rows.end(), [](const game::MenuRow& r) {
        return r.verb == "PLANT THICKET" && r.enabled; // lit: it is the tool in hand
    });
    EXPECT_TRUE(named);
}

TEST(MapEditorPlants, ALeftClickStandsThePlantOnTheTileAndARightClickErasesIt) {
    const ScratchMap scratch{"protekt_g49b_click.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    radius_zero(editor);
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    while (editor.plant_kind() != game::SceneryKind::Thicket) {
        (void)editor.frame(keys(input::kKeyTab), kExtent, kFrameSeconds);
    }
    const app::MapDoc before = editor.doc();
    const app::EditAim aim = editor.aim().value_or(app::EditAim{});
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    ASSERT_EQ(editor.doc().scenery.size(), 1U);
    EXPECT_EQ(editor.doc().scenery[0].kind, game::SceneryKind::Thicket);
    EXPECT_EQ(editor.doc().scenery[0].x, aim.tile_x);
    EXPECT_EQ(editor.doc().scenery[0].y, aim.tile_y);
    EXPECT_TRUE(editor.unsaved());
    EXPECT_EQ(editor.doc().heights, before.heights) << "a plant moves no ground";
    EXPECT_EQ(editor.doc().terrain, before.terrain);
    EXPECT_EQ(editor.world().tick(), 0U);
    // The scene shows it, in the scenery lists and never among the vertices.
    const game::Scene scene = editor.scene();
    EXPECT_TRUE(std::any_of(scene.scenery.begin(), scene.scenery.end(),
                            [](const auto& b) { return b.instances.size() == 1U; }));
    // Right click takes every plant off the tile.
    (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
    EXPECT_TRUE(editor.doc().scenery.empty());
    EXPECT_EQ(editor.doc(), before);
}

TEST(MapEditorPlants, THePreviewIsThePlantExactlyWhereTheClickWillStandIt) {
    const ScratchMap scratch{"protekt_g49b_preview.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    radius_zero(editor);
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    ASSERT_TRUE(editor.doc().scenery.empty());
    const game::Scene before_click = editor.scene();
    ASSERT_EQ(before_click.scenery.size(), 1U) << "the plant is drawn BEFORE the click";
    ASSERT_EQ(before_click.scenery[0].instances.size(), 1U);
    EXPECT_TRUE(editor.doc().scenery.empty()) << "a preview is not an edit";
    const game::SceneryInstance preview = before_click.scenery[0].instances[0];
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    const game::Scene after_click = editor.scene();
    // The kind is already there now, so the click-time scene holds just the placed one, and it is
    // at the very place the preview was: x, y (the drawn ground), z, turn and size.
    ASSERT_EQ(after_click.scenery.size(), 1U);
    ASSERT_EQ(after_click.scenery[0].instances.size(), 1U);
    const game::SceneryInstance placed = after_click.scenery[0].instances[0];
    EXPECT_EQ(placed.x, preview.x);
    EXPECT_EQ(placed.y, preview.y);
    EXPECT_EQ(placed.z, preview.z);
    EXPECT_EQ(placed.yaw, preview.yaw);
    EXPECT_EQ(placed.scale, preview.scale);
    const game::SceneryPose pose = game::scenery_pose(
        {editor.plant_kind(), editor.doc().scenery[0].x, editor.doc().scenery[0].y, 0});
    EXPECT_NEAR(placed.x, pose.tile_x * game::kMetresPerTile, 1e-3F);
    EXPECT_NEAR(placed.z, pose.tile_y * game::kMetresPerTile, 1e-3F);
}

TEST(MapEditorPlants, AHeldBrushStandingStillLaysOnePlantNotOnePerFrame) {
    const ScratchMap scratch{"protekt_g49b_still.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    radius_zero(editor);
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kFrameSeconds);
    for (int i = 0; i < 90; ++i) { // three seconds, past the delay and a score of repeats
        (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    }
    EXPECT_EQ(editor.doc().scenery.size(), 1U) << "the same kind on the same tile is refused";
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kFrameSeconds);
}

TEST(MapEditorPlants, DraggingDripsAlongTheWayAtTheBrushsOwnPace) {
    const ScratchMap scratch{"protekt_g49b_drag.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    ASSERT_EQ(editor.radius(), app::kBrushRadiusDefault);
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kFrameSeconds);
    const app::EditAim start = editor.aim().value_or(app::EditAim{-1, -1, {}});
    ASSERT_GE(start.tile_x, 0) << "the crosshair is on the map";
    app::EditAim end = start;
    for (int i = 0; i < 40; ++i) {
        input::InputFrame hands;
        hands.mouse_dx = 6.0F;
        (void)editor.frame(hands, kExtent, kFrameSeconds);
        end = editor.aim().value_or(end);
    }
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kFrameSeconds);
    const int travelled
        = std::max(std::abs(end.tile_x - start.tile_x), std::abs(end.tile_y - start.tile_y));
    ASSERT_GE(travelled, 6) << "the drag must have gone somewhere for this to mean anything";
    // 1.33 s of holding: the press's own plant, then one each 0.25 s -- however far it went.
    EXPECT_EQ(editor.doc().scenery.size(), 6U) << "travelled " << travelled;
    // Along the way, not all where the button went down; and no two of them on one tile.
    const app::MapScenery last = editor.doc().scenery.back();
    EXPECT_GT(std::max(std::abs(last.x - start.tile_x), std::abs(last.y - start.tile_y)),
              app::kBrushRadiusDefault);
    std::set<std::pair<int, int>> tiles;
    for (const app::MapScenery& p : editor.doc().scenery) {
        EXPECT_TRUE(tiles.insert({p.x, p.y}).second);
    }
}

TEST(MapEditorPlants, EveryKindPlacedInTheEditorSurvivesASaveAndAReopen) {
    const ScratchMap scratch{"protekt_g49b_save.map", proving_ground_text()};
    std::vector<app::MapScenery> expected;
    {
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        editor.place_camera(over_the_middle());
        radius_zero(editor);
        (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
        for (std::size_t i = 0; i < game::kSceneryKindCount; ++i) {
            const app::EditAim aim = editor.aim().value_or(app::EditAim{});
            (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
            ASSERT_EQ(editor.doc().scenery.size(), expected.size() + 1U);
            expected.push_back(editor.doc().scenery.back());
            EXPECT_EQ(expected.back().x, aim.tile_x);
            // Another tile for the next kind: look a little sideways.
            input::InputFrame hands;
            hands.mouse_dx = 40.0F;
            (void)editor.frame(hands, kExtent, kFrameSeconds);
            plant_to_slot(editor, ((static_cast<int>(editor.plant_kind()) + 1) % 6) + 1);
        }
        ASSERT_TRUE(editor.save().ok);
    }
    const app::MapParse back = scratch.load();
    ASSERT_TRUE(back.ok) << back.error;
    ASSERT_EQ(back.map.scenery.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(back.map.scenery[i], expected[i]);
    }
    std::set<game::SceneryKind> kinds;
    for (const app::MapScenery& p : back.map.scenery) {
        kinds.insert(p.kind);
    }
    EXPECT_EQ(kinds.size(), game::kSceneryKindCount) << "all six kinds, bush and thicket too";
}

TEST(MapEditorPlants, TheDocumentOperationsRefuseWhatIsPointlessAndEraseWholeTiles) {
    app::MapDoc map = app::parse_map(proving_ground_text()).map;
    EXPECT_EQ(app::add_scenery(map, game::SceneryKind::Bush, 10, 10), "")
        << "the first is accepted";
    EXPECT_NE(app::add_scenery(map, game::SceneryKind::Bush, 10, 10), "") << "twice is refused";
    EXPECT_EQ(app::add_scenery(map, game::SceneryKind::Thicket, 10, 10), "")
        << "another kind may share the tile";
    EXPECT_NE(app::add_scenery(map, game::SceneryKind::Tree, -1, 3), "") << "off the map";
    EXPECT_NE(app::add_scenery(map, game::SceneryKind::Tree, 3, map.height), "");
    EXPECT_EQ(map.scenery.size(), 2U);
    EXPECT_EQ(app::remove_scenery(map, 11, 10), 0);
    EXPECT_EQ(app::remove_scenery(map, 10, 10), 2) << "everything on the tile goes";
    EXPECT_TRUE(map.scenery.empty());
    EXPECT_EQ(plants_of(map, game::SceneryKind::Bush), 0U);
}

game::Camera over_the_middle_east(float dx);

// ---- G129: NONE IN THE CYCLE, AND A BRUSH WIDER THAN ONE TILE ---------------------------------
// Harri: "How do I remove plants in the map editor? There should be another choice: None. Also, it
// would be nice if I could make the brush wider when planting plants."

using TileSet = std::set<std::pair<int, int>>;

/// The tiles (x, y) of every plant in the document, in file order.
std::vector<std::pair<int, int>> plant_tiles(const app::MapDoc& map) {
    std::vector<std::pair<int, int>> out;
    out.reserve(map.scenery.size());
    for (const app::MapScenery& p : map.scenery) {
        out.emplace_back(p.x, p.y);
    }
    return out;
}

/// The tiles brush_corners gives at (cx, cy), as pairs: THE disc the ground tools read.
TileSet disc_tiles(const app::MapDoc& map, int cx, int cy, int radius) {
    TileSet out;
    for (const app::Corner& c : app::brush_corners(map, cx, cy, radius)) {
        out.emplace(c.x, c.y);
    }
    return out;
}

/// G160: holds the plant brush down until its disc is full (or it plainly never will be), and lets
/// go: the clump one click used to lay.
void hold_until_full(app::MapEditor& editor) {
    const app::EditAim aim = editor.aim().value_or(app::EditAim{});
    const TileSet disc = disc_tiles(editor.doc(), aim.tile_x, aim.tile_y, editor.radius());
    const auto full = [&] {
        const std::vector<std::pair<int, int>> laid = plant_tiles(editor.doc());
        const TileSet planted(laid.begin(), laid.end());
        return std::all_of(disc.begin(), disc.end(),
                           [&](const auto& tile) { return planted.count(tile) != 0; });
    };
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kFrameSeconds);
    for (int i = 0; i < 1000 && !full(); ++i) {
        (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    }
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kFrameSeconds);
    ASSERT_TRUE(full());
}

TEST(MapEditorPlantBrush, NoneIsTheFirstStopAndTheStatusLineAndMenuSayPlantNone) {
    const ScratchMap scratch{"protekt_g129_none.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    // Tab from the first kind (Tree) back one, or from NONE on: NONE sits before TREE.
    plant_to_slot(editor, 1);
    ASSERT_EQ(editor.plant_kind(), game::SceneryKind::Tree);
    (void)editor.frame(shift_tab(), kExtent, kFrameSeconds);
    EXPECT_TRUE(editor.plant_none()) << "NONE is first in the list, one step before TREE";
    EXPECT_NE(editor.status_line().find("PLANT NONE"), std::string::npos) << editor.status_line();
    EXPECT_NE(editor.status_line().find("BRUSH"), std::string::npos);
    const auto rows
        = app::edit_menu_rows(app::EditTool::Scenery, 2, 0, world::Terrain::Rough, std::nullopt);
    EXPECT_TRUE(std::any_of(rows.begin(), rows.end(),
                            [](const game::MenuRow& r) { return r.verb == "PLANT NONE"; }));
    (void)editor.frame(keys(input::kKeyTab), kExtent, kFrameSeconds);
    EXPECT_FALSE(editor.plant_none());
    EXPECT_EQ(editor.plant_kind(), game::SceneryKind::Tree);
    EXPECT_NE(editor.status_line().find("PLANT TREE"), std::string::npos) << editor.status_line();
}

TEST(MapEditorPlantBrush, TheDocumentBrushPlantsExactlyTheDiscRowMajorAndNeverDoubles) {
    app::MapDoc map = app::parse_map(proving_ground_text()).map;
    map.scenery.clear();
    for (int radius = 0; radius <= 4; ++radius) {
        app::MapDoc doc = map;
        const TileSet disc = disc_tiles(doc, 30, 30, radius);
        EXPECT_EQ(app::add_scenery_brush(doc, game::SceneryKind::Rock, 30, 30, radius),
                  static_cast<int>(disc.size()));
        const std::vector<std::pair<int, int>> laid = plant_tiles(doc);
        EXPECT_EQ(TileSet(laid.begin(), laid.end()), disc)
            << "radius " << radius << ": exactly the tiles within it, and no others";
        EXPECT_TRUE(std::is_sorted(laid.begin(), laid.end(), [](const auto& a, const auto& b) {
            return a.second != b.second ? a.second < b.second : a.first < b.first;
        })) << "row-major";
        // Again: nothing is doubled, and nothing moves.
        const app::MapDoc once = doc;
        EXPECT_EQ(app::add_scenery_brush(doc, game::SceneryKind::Rock, 30, 30, radius), 0);
        EXPECT_EQ(doc, once);
        // ANOTHER kind on the same tiles is also refused: a tile that carries a plant keeps it.
        EXPECT_EQ(app::add_scenery_brush(doc, game::SceneryKind::Tree, 30, 30, radius), 0);
        EXPECT_EQ(doc, once);
    }
    EXPECT_EQ(app::add_scenery_brush(map, game::SceneryKind::Tree, 30, 30, 0), 1) << "radius 0";
}

TEST(MapEditorPlantBrush, TheDocumentBrushOverlapsTheEdgeAndAnExistingPlantIsLeftAsItIs) {
    app::MapDoc map = app::parse_map(proving_ground_text()).map;
    map.scenery.clear();
    // At the corner of the map the disc is cut by it, never wrapped or refused.
    const int cut = app::add_scenery_brush(map, game::SceneryKind::Bush, 0, 0, 3);
    EXPECT_EQ(cut, static_cast<int>(disc_tiles(map, 0, 0, 3).size()));
    for (const app::MapScenery& p : map.scenery) {
        EXPECT_GE(p.x, 0);
        EXPECT_GE(p.y, 0);
    }
    // A thicket already on one tile stays a thicket; the bush brush plants around it.
    app::MapDoc doc = app::parse_map(proving_ground_text()).map;
    doc.scenery.clear();
    ASSERT_EQ(app::add_scenery(doc, game::SceneryKind::Thicket, 30, 30), "");
    const int added = app::add_scenery_brush(doc, game::SceneryKind::Bush, 30, 30, 1);
    EXPECT_EQ(added, static_cast<int>(disc_tiles(doc, 30, 30, 1).size()) - 1);
    EXPECT_EQ(doc.scenery.front().kind, game::SceneryKind::Thicket);
    EXPECT_EQ(plants_of(doc, game::SceneryKind::Thicket), 1U);
}

TEST(MapEditorPlantBrush, TheDocumentBrushClearsExactlyTheDiscAndNothingBeyond) {
    app::MapDoc map = app::parse_map(proving_ground_text()).map;
    map.scenery.clear();
    // A grid of plants over a 21 x 21 patch, so the disc's rim has plants just outside it.
    for (int y = 20; y <= 40; ++y) {
        for (int x = 20; x <= 40; ++x) {
            ASSERT_EQ(app::add_scenery(map, game::SceneryKind::Grass, x, y), "");
        }
    }
    ASSERT_EQ(app::add_scenery(map, game::SceneryKind::Tree, 30, 30), ""); // a second on one tile
    for (int radius = 0; radius <= 4; ++radius) {
        app::MapDoc doc = map;
        const TileSet disc = disc_tiles(doc, 30, 30, radius);
        const int gone = app::remove_scenery_brush(doc, 30, 30, radius);
        EXPECT_EQ(gone, static_cast<int>(disc.size()) + 1)
            << "radius " << radius << " (+ the tree)";
        for (const app::MapScenery& p : doc.scenery) {
            EXPECT_EQ(disc.count({p.x, p.y}), 0U) << "a plant is left inside the radius";
        }
        EXPECT_EQ(doc.scenery.size(), map.scenery.size() - static_cast<std::size_t>(gone))
            << "nothing outside the radius was taken";
    }
}

TEST(MapEditorPlantBrush, ALeftClickWithNoneClearsTheWholeClumpAHeldBrushPlanted) {
    const ScratchMap scratch{"protekt_g129_click.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    ASSERT_EQ(editor.radius(), app::kBrushRadiusDefault);
    plant_to_slot(editor, 3); // a kind
    const app::EditAim aim = editor.aim().value_or(app::EditAim{-1, -1, {}});
    ASSERT_GE(aim.tile_x, 0);
    const TileSet disc = disc_tiles(editor.doc(), aim.tile_x, aim.tile_y, editor.radius());
    // Held with a kind in hand: a clump, the very disc, no more.
    hold_until_full(editor);
    const std::vector<std::pair<int, int>> laid = plant_tiles(editor.doc());
    EXPECT_EQ(TileSet(laid.begin(), laid.end()), disc);
    EXPECT_EQ(laid.size(), disc.size()) << "never two on a tile";
    EXPECT_TRUE(editor.unsaved());
    // Then NONE and ONE left click: those under the brush are gone.
    plant_to_slot(editor, 0);
    EXPECT_TRUE(editor.plant_none());
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    EXPECT_TRUE(editor.doc().scenery.empty()) << "NONE + left click clears the clump";
    EXPECT_EQ(editor.message(), "") << "a clear is not a refusal";
}

TEST(MapEditorPlantBrush, NoneLeavesPlantsOutsideTheBrushAndRightClickStillErases) {
    const ScratchMap scratch{"protekt_g129_keep.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    radius_zero(editor);
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    ASSERT_EQ(editor.doc().scenery.size(), 1U) << "radius 0 is the one tile it always was";
    const app::MapDoc planted = editor.doc();
    // NONE, the crosshair well away from it: nothing under the brush, nothing taken.
    plant_to_slot(editor, 0);
    editor.place_camera(over_the_middle_east(10.0F));
    (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.doc(), planted);
    // A right click erases whatever is chosen, NONE included: back over it.
    editor.place_camera(over_the_middle());
    (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    (void)editor.frame(click(input::MouseButton::Right), kExtent, kFrameSeconds);
    EXPECT_TRUE(editor.doc().scenery.empty());
}

TEST(MapEditorPlantBrush, TheStatusLineShowsTheWidthItWillApplyAndTheWheelNeverSetsIt) {
    const ScratchMap scratch{"protekt_g129_width.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    (void)editor.frame(keys(input::kKeyRightBracket), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.radius(), app::kBrushRadiusDefault + 1);
    const std::string line = editor.status_line();
    EXPECT_NE(line.find("BRUSH    " + std::to_string(app::kBrushRadiusDefault + 1)),
              std::string::npos)
        << line;
    // The very number the ground tools read.
    (void)editor.frame(keys(input::kKey1), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.radius(), app::kBrushRadiusDefault + 1);
    EXPECT_NE(editor.status_line().find("BRUSH    " + std::to_string(app::kBrushRadiusDefault + 1)),
              std::string::npos);
}

TEST(MapEditorPlantBrush, AClumpAndAClearSaveAndReopenAsPlanted) {
    const ScratchMap scratch{"protekt_g129_roundtrip.map", proving_ground_text()};
    std::vector<app::MapScenery> expected;
    {
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        editor.place_camera(over_the_middle());
        (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
        plant_to_slot(editor, 2);
        hold_until_full(editor);
        ASSERT_GT(editor.doc().scenery.size(), 1U);
        // Move off, plant another clump with another kind, then clear the middle of the first.
        editor.place_camera(over_the_middle_east(10.0F));
        (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
        plant_to_slot(editor, 5);
        hold_until_full(editor);
        editor.place_camera(over_the_middle());
        (void)editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
        radius_zero(editor);
        plant_to_slot(editor, 0);
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        expected = editor.doc().scenery;
        ASSERT_TRUE(editor.save().ok);
    }
    const app::MapParse back = scratch.load();
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map.scenery, expected) << "what he planted, where he planted it, in order";
    ASSERT_FALSE(expected.empty());
    app::MapEditor reopened{scratch.load(), scratch.path(), 0};
    EXPECT_EQ(reopened.doc().scenery, expected);
}

// ---- G160: THE PLANT BRUSH DRIPS ----------------------------------------------------------------
// Harri: "the drip sounds good. Let's just go with 0.25 in a 5x5, and more frequently in a bigger
// brush". Held, the plant brush stands one plant at a time, scattered over its disc; a tap stands
// one; NONE and the right button still clear the whole disc at once.

constexpr float kFine = 0.01F; // a frame short beside every interval but the widest brush's

/// The plant brush over the middle, `radius` wide, a bush in hand and nothing planted.
void take_plant_brush(app::MapEditor& editor, int radius) {
    editor.place_camera(over_the_middle());
    (void)editor.frame(keys(input::kKeyP), kExtent, kFine);
    for (int i = 0; i < 9 && editor.radius() != radius; ++i) {
        (void)editor.frame(
            keys(editor.radius() < radius ? input::kKeyRightBracket : input::kKeyLeftBracket),
            kExtent, kFine);
    }
    ASSERT_EQ(editor.radius(), radius);
    ASSERT_FALSE(editor.plant_none());
    ASSERT_TRUE(editor.doc().scenery.empty());
}

/// Frames with the hands still, `seconds` of them (whatever button is down stays down).
void wait(app::MapEditor& editor, float seconds) {
    const int frames = static_cast<int>(std::lround(seconds / kFine));
    for (int i = 0; i < frames; ++i) {
        (void)editor.frame(input::InputFrame{}, kExtent, kFine);
    }
}

void hold_down(app::MapEditor& editor) {
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kFine);
}

void let_go(app::MapEditor& editor) {
    (void)editor.frame(press(input::MouseButton::Left, false), kExtent, kFine);
}

TEST(MapEditorDrip, AFiveWideBrushDripsEveryQuarterSecondAndAWiderOneSooner) {
    EXPECT_FLOAT_EQ(app::plant_drip_seconds(2), 0.25F);
    EXPECT_NEAR(app::plant_drip_seconds(1), 0.417F, 0.001F);
    EXPECT_NEAR(app::plant_drip_seconds(4), 0.139F, 0.001F);
    EXPECT_NEAR(app::plant_drip_seconds(8), 0.0735F, 0.001F);
    for (int radius = app::kBrushRadiusMin; radius < app::kBrushRadiusMax; ++radius) {
        EXPECT_GT(app::plant_drip_seconds(radius), app::plant_drip_seconds(radius + 1))
            << "radius " << radius;
    }
}

TEST(MapEditorDrip, AHeldBrushStandsOnePlantAnIntervalAndNotMore) {
    for (const int radius : {1, 2, 4}) {
        const ScratchMap scratch{"protekt_g160_pace.map", proving_ground_text()};
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        take_plant_brush(editor, radius);
        const float interval = 0.25F * 5.0F / static_cast<float>((2 * radius) + 1);
        hold_down(editor);
        EXPECT_EQ(editor.doc().scenery.size(), 1U) << "the press itself plants, at once";
        std::size_t before = editor.doc().scenery.size();
        float held = 0.0F;
        for (int beat = 1; beat <= 6; ++beat) {
            for (; held < (static_cast<float>(beat) + 0.5F) * interval; held += kFine) {
                (void)editor.frame(input::InputFrame{}, kExtent, kFine);
                ASSERT_LE(editor.doc().scenery.size(), before + 1U) << "one at a time";
                before = editor.doc().scenery.size();
            }
            EXPECT_EQ(before, 1U + static_cast<std::size_t>(beat))
                << "radius " << radius << ", half an interval past beat " << beat;
        }
    }
}

TEST(MapEditorDrip, ATapStandsExactlyOnePlantAtOnce) {
    const ScratchMap scratch{"protekt_g160_tap.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFine); // down and up in one frame
    EXPECT_EQ(editor.doc().scenery.size(), 1U);
    wait(editor, 1.0F);
    EXPECT_EQ(editor.doc().scenery.size(), 1U) << "and nothing after it";
    EXPECT_TRUE(editor.unsaved());
    hold_down(editor); // a tenth of a second: a real finger's tap
    wait(editor, 0.1F);
    let_go(editor);
    wait(editor, 1.0F);
    EXPECT_EQ(editor.doc().scenery.size(), 2U);
}

TEST(MapEditorDrip, ItFillsTheDiscScatteredNeverTwiceOnATileAndStopsWhenItIsFull) {
    const ScratchMap scratch{"protekt_g160_full.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    const app::EditAim aim = editor.aim().value_or(app::EditAim{});
    const TileSet disc = disc_tiles(editor.doc(), aim.tile_x, aim.tile_y, 2);
    ASSERT_EQ(disc.size(), 21U);
    hold_down(editor);
    wait(editor, 4.9F);
    EXPECT_EQ(editor.doc().scenery.size(), 20U) << "a 5x5 is full after 5 s, and not before";
    wait(editor, 0.2F);
    const std::vector<std::pair<int, int>> laid = plant_tiles(editor.doc());
    EXPECT_EQ(laid.size(), 21U) << "never two on a tile";
    EXPECT_EQ(TileSet(laid.begin(), laid.end()), disc) << "the very disc, all of it";
    EXPECT_FALSE(std::is_sorted(laid.begin(), laid.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second < b.second : a.first < b.first;
    })) << "scattered, not row by row";
    const app::MapDoc full = editor.doc();
    wait(editor, 2.0F);
    EXPECT_EQ(editor.doc(), full) << "full: nothing more, however long it is held";
    // Still held, and taken to fresh ground: it goes on there.
    editor.place_camera(over_the_middle_east(10.0F));
    wait(editor, 0.3F);
    EXPECT_GT(editor.doc().scenery.size(), full.scenery.size());
    EXPECT_LE(editor.doc().scenery.size(), full.scenery.size() + 2U) << "no backlog is dumped";
}

TEST(MapEditorDrip, TheOrderIsTheWholeDiscOnceShuffledAnewEachGesture) {
    const app::MapDoc map = app::parse_map(proving_ground_text()).map;
    for (int radius = app::kBrushRadiusMin; radius <= app::kBrushRadiusMax; ++radius) {
        const app::PlantDrip drip = app::plant_drip(radius, 7);
        TileSet tiles;
        for (const app::Corner& off : drip.order) {
            EXPECT_TRUE(tiles.emplace(30 + off.x, 30 + off.y).second) << "twice";
        }
        EXPECT_EQ(tiles, disc_tiles(map, 30, 30, radius)) << "radius " << radius;
    }
    EXPECT_EQ(app::plant_drip(2, 7).order, app::plant_drip(2, 7).order);
    EXPECT_NE(app::plant_drip(2, 7).order, app::plant_drip(2, 8).order);

    // In the hand: two gestures on the same bare ground do not plant in the same order.
    const ScratchMap scratch{"protekt_g160_order.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    std::array<std::vector<std::pair<int, int>>, 2> orders;
    for (auto& order : orders) {
        hold_until_full(editor);
        order = plant_tiles(editor.doc());
        (void)editor.frame(click(input::MouseButton::Right), kExtent, kFine);
        ASSERT_TRUE(editor.doc().scenery.empty());
    }
    EXPECT_NE(orders[0], orders[1]);
}

TEST(MapEditorDrip, ATileThatAlreadyCarriesAnyPlantIsPassedOver) {
    app::MapDoc map = app::parse_map(proving_ground_text()).map;
    map.scenery.clear();
    ASSERT_EQ(app::add_scenery(map, game::SceneryKind::Thicket, 0, 0), "");
    app::PlantDrip drip = app::plant_drip(1, 3);
    int stood = 0;
    while (stood < 20 && app::drip_scenery(map, game::SceneryKind::Bush, drip, 0, 0)) {
        ++stood;
    }
    EXPECT_EQ(stood, 3) << "the map's corner cuts the 3 x 3 to four tiles, and one is taken";
    EXPECT_EQ(plants_of(map, game::SceneryKind::Thicket), 1U);
    EXPECT_EQ(plants_of(map, game::SceneryKind::Bush), 3U);
}

TEST(MapEditorDrip, ReleaseStopsItAndTheNextPressStartsItsOwnClock) {
    const ScratchMap scratch{"protekt_g160_release.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    hold_down(editor);
    wait(editor, 0.2F);
    let_go(editor);
    wait(editor, 1.0F);
    EXPECT_EQ(editor.doc().scenery.size(), 1U) << "letting go stops it";
    hold_down(editor);
    EXPECT_EQ(editor.doc().scenery.size(), 2U);
    wait(editor, 0.2F); // with the first press's 0.2 s that is past an interval
    EXPECT_EQ(editor.doc().scenery.size(), 2U) << "none of the last press's time is kept";
    wait(editor, 0.1F);
    EXPECT_EQ(editor.doc().scenery.size(), 3U);
}

TEST(MapEditorDrip, ChangingTheToolUnderTheButtonEndsItUntilTheNextPress) {
    const ScratchMap scratch{"protekt_g160_tool.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    const app::MapDoc bare = editor.doc();
    for (const std::int32_t tool : {input::kKey1, input::kKey1 + 1, input::kKeyM, input::kKey0}) {
        take_plant_brush(editor, 2);
        hold_down(editor);
        const app::MapDoc one = editor.doc();
        ASSERT_EQ(one.scenery.size(), 1U);
        (void)editor.frame(keys(tool), kExtent, kFine);
        wait(editor, 1.0F);
        EXPECT_EQ(editor.doc(), one)
            << "the plant drip does not become a held brush of tool key " << tool;
        (void)editor.frame(keys(input::kKeyP), kExtent, kFine);
        wait(editor, 1.0F);
        EXPECT_EQ(editor.doc(), one) << "nor does it take up again when the plant tool comes back";
        let_go(editor);
        (void)editor.frame(click(input::MouseButton::Right), kExtent, kFine);
        ASSERT_EQ(editor.doc(), bare);
    }
    // And the other way: a raise still held when he takes the plant brush plants nothing.
    (void)editor.frame(keys(input::kKey1), kExtent, kFine);
    hold_down(editor);
    wait(editor, 0.5F);
    (void)editor.frame(keys(input::kKeyP), kExtent, kFine);
    wait(editor, 1.0F);
    EXPECT_TRUE(editor.doc().scenery.empty());
}

TEST(MapEditorDrip, ChangingTheBrushUnderTheButtonStartsTheClockAgain) {
    const ScratchMap scratch{"protekt_g160_brush.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    hold_down(editor);
    wait(editor, 0.2F);
    // Wider: one each 0.179 s now, and 0.2 s have gone -- but not with THIS brush.
    (void)editor.frame(keys(input::kKeyRightBracket), kExtent, kFine);
    wait(editor, 0.15F);
    EXPECT_EQ(editor.doc().scenery.size(), 1U) << "a stale drip fired into the new brush";
    wait(editor, 0.05F);
    EXPECT_EQ(editor.doc().scenery.size(), 2U) << "and then it goes on at the new brush's pace";
    // Another kind: the same, and what comes is the new kind.
    wait(editor, 0.1F);
    (void)editor.frame(keys(input::kKeyTab), kExtent, kFine);
    wait(editor, 0.15F);
    EXPECT_EQ(editor.doc().scenery.size(), 2U);
    wait(editor, 0.05F);
    ASSERT_EQ(editor.doc().scenery.size(), 3U);
    EXPECT_EQ(editor.doc().scenery.back().kind, editor.plant_kind());
    EXPECT_NE(editor.doc().scenery.front().kind, editor.plant_kind());
}

TEST(MapEditorDrip, TurningToNoneUnderTheButtonErasesNothingAndBackPlantsNothing) {
    const ScratchMap scratch{"protekt_g160_none.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    plant_to_slot(editor, 1); // TREE, one notch above NONE
    hold_down(editor);
    wait(editor, 0.6F);
    const app::MapDoc three = editor.doc();
    ASSERT_EQ(three.scenery.size(), 3U);
    (void)editor.frame(shift_tab(), kExtent, kFine);
    ASSERT_TRUE(editor.plant_none());
    wait(editor, 1.0F);
    EXPECT_EQ(editor.doc(), three) << "the press was a planting one: it never turns to erasing";
    let_go(editor);
    // An erasing press does not turn to planting either.
    (void)editor.frame(press(input::MouseButton::Left), kExtent, kFine);
    ASSERT_TRUE(editor.doc().scenery.empty());
    (void)editor.frame(keys(input::kKeyTab), kExtent, kFine);
    ASSERT_FALSE(editor.plant_none());
    wait(editor, 1.0F);
    EXPECT_TRUE(editor.doc().scenery.empty());
}

TEST(MapEditorDrip, ErasingIsStillTheWholeBrushOnTheFrameOfTheClick) {
    const ScratchMap scratch{"protekt_g160_erase.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    hold_until_full(editor);
    ASSERT_EQ(editor.doc().scenery.size(), 21U);
    (void)editor.frame(click(input::MouseButton::Right), kExtent, kFine);
    EXPECT_TRUE(editor.doc().scenery.empty()) << "the right button";
    hold_until_full(editor);
    plant_to_slot(editor, 0);
    (void)editor.frame(click(input::MouseButton::Left), kExtent, kFine);
    EXPECT_TRUE(editor.doc().scenery.empty()) << "NONE and the left";
}

/// How many plants a frame draws.
std::size_t plants_drawn(const game::Scene& scene) {
    std::size_t drawn = 0;
    for (const game::SceneryBatch& batch : scene.scenery) {
        drawn += batch.instances.size();
    }
    return drawn;
}

// What a click leaves standing is ONE plant now, so that is what is drawn before it -- and while
// the brush drips, only what stands is: a disc drawn full would hide the trees appearing.
TEST(MapEditorDrip, ThePreviewIsTheOnePlantATapWillStandAndWhileHeldOnlyWhatStands) {
    const ScratchMap scratch{"protekt_g160_preview.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    take_plant_brush(editor, 2);
    for (std::size_t tap = 1; tap <= 5; ++tap) {
        const game::Scene shown = editor.scene();
        EXPECT_EQ(plants_drawn(shown), tap);
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFine);
        ASSERT_EQ(editor.doc().scenery.size(), tap);
        const game::SceneryPose pose = game::scenery_pose(
            {editor.plant_kind(), editor.doc().scenery.back().x, editor.doc().scenery.back().y, 0});
        const bool there = std::any_of(
            shown.scenery.begin(), shown.scenery.end(), [&](const game::SceneryBatch& batch) {
                return std::any_of(
                    batch.instances.begin(), batch.instances.end(),
                    [&](const game::SceneryInstance& i) {
                        return std::abs(i.x - (pose.tile_x * game::kMetresPerTile)) < 1e-3F
                               && std::abs(i.z - (pose.tile_y * game::kMetresPerTile)) < 1e-3F;
                    });
            });
        EXPECT_TRUE(there) << "tap " << tap << " stood its plant where none was shown";
    }
    hold_down(editor);
    EXPECT_EQ(plants_drawn(editor.scene()), 6U);
    wait(editor, 0.3F);
    EXPECT_EQ(plants_drawn(editor.scene()), 7U);
}

// ---- G75. THE EDITOR IS A WORKING VIEW: NO FOG, AND NOON ----------------------------------------
// Harri: "Maybe there should be no fog when I'm editing." "And maybe it should be noon." The map
// keeps its own time of day (that is how it plays, and how it is saved); only what the editor
// SHOWS is forced.

/// The Proving Ground, said to be a dusk map.
std::string dusk_map_text() {
    std::string text = proving_ground_text();
    const std::string marker = "climate = \"temperate\"\n";
    const std::size_t at = text.find(marker);
    EXPECT_NE(at, std::string::npos);
    text.insert(at + marker.size(), "time_of_day = \"dusk\"\n");
    return text;
}

/// The largest fog amount anywhere in the WORLD of a frame (the sky and the HUD never carry any).
float most_fog(const game::Scene& scene) {
    float most = 0.0F;
    for (const game::SceneVertex& v : scene.vertices) {
        most = std::max(most, v.fog);
    }
    for (const game::SceneryBatch& batch : scene.scenery) {
        for (const game::SceneryInstance& i : batch.instances) {
            most = std::max(most, i.fog);
        }
    }
    return most;
}

TEST(MapEditorLook, TheEditorsFrameHasNoFogWhereTheGamesOwnHasSome) {
    const ScratchMap scratch{"protekt_g75_fog.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
    const game::Scene edited = editor.scene();
    EXPECT_EQ(most_fog(edited), 0.0F) << "the editor's frame is built without fog";
    // The same view as a game builds it: the options' default, over the editor's own world.
    game::SceneOptions play;
    play.seed = 0;
    play.radius_tiles = app::kEditViewRadiusTiles;
    play.camera = editor.camera();
    play.extent = kExtent;
    const game::Scene played = game::build_scene(editor.world(), play);
    EXPECT_GT(most_fog(played), 0.9F) << "the game's frame is built with it, total at the rim";
}

TEST(MapEditorLook, TheEditorIsNoonWhateverTheMapSaysAndTheSaveKeepsTheMapsOwn) {
    const ScratchMap scratch{"protekt_g75_noon.map", dusk_map_text()};
    app::MapParse parsed = scratch.load();
    ASSERT_TRUE(parsed.ok) << "the dusk map parses";
    ASSERT_EQ(parsed.map.time_of_day, game::TimeOfDay::Dusk);
    {
        app::MapEditor editor{std::move(parsed), scratch.path(), 0};
        editor.frame(input::InputFrame{}, kExtent, kFrameSeconds);
        const game::Scene frame = editor.scene();
        const game::DayLook noon = game::day_look(game::preset_time(game::TimeOfDay::Noon));
        ASSERT_TRUE(frame.light.has_value());
        const game::SceneLight light = frame.light.value_or(game::SceneLight{});
        EXPECT_EQ(light.ambient, noon.ambient) << "lit as noon, though the map says dusk";
        EXPECT_EQ(light.exposure, noon.exposure);
        EXPECT_EQ(light.sun_direction[1], noon.sun_direction[1]);
        // Edit and save: the file must still say dusk.
        editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        editor.frame(keys(input::kKeyS, true), kExtent, kFrameSeconds);
    }
    const app::MapParse again = scratch.load();
    ASSERT_TRUE(again.ok);
    EXPECT_EQ(again.map.time_of_day, game::TimeOfDay::Dusk)
        << "the map still plays as dusk: the editor only looked at it as noon";
    EXPECT_NE(slurp(scratch.path()).find("time_of_day = \"dusk\""), std::string::npos);
}

} // namespace

// ---- G78: THE WHEEL PICKS WHAT YOU PAINT --------------------------------------------------------
// Harri: "I think it would work well if I could also use the mouse wheel to select the type of
// vegetation or rocks that are planted. Same with the type of ground."

namespace {

input::InputFrame wheel_by(int notches) {
    input::InputFrame frame;
    frame.wheel = notches;
    return frame;
}

/// The camera over a tile column `dx` tiles east of the middle, so a second click lands elsewhere.
game::Camera over_the_middle_east(float dx) {
    game::Camera camera = over_the_middle();
    camera.x += dx * game::kMetresPerTile;
    return camera;
}

} // namespace

TEST(MapEditorWheel, TheWheelCyclesTheGroundKindBothWaysAndWrapsAndLeavesTheHeightAlone) {
    const ScratchMap scratch{"protekt_g78_terrain.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    (void)editor.frame(keys(input::kKey0), kExtent, kFrameSeconds); // `0`: CRATER, paint brush
    ASSERT_EQ(editor.tool(), app::EditTool::Terrain);
    ASSERT_EQ(editor.terrain_kind(), world::Terrain::Crater);
    const int height = editor.flatten_height();
    // Up goes on (and wraps past the last back to the first); down goes back (and wraps the other
    // way).
    (void)editor.frame(wheel_by(1), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.terrain_kind(), world::Terrain::Flat) << "wheel up wraps crater -> flat";
    (void)editor.frame(wheel_by(1), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.terrain_kind(), world::Terrain::Rough);
    (void)editor.frame(wheel_by(-1), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.terrain_kind(), world::Terrain::Flat);
    (void)editor.frame(wheel_by(-1), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.terrain_kind(), world::Terrain::Crater) << "wheel down wraps flat -> crater";
    (void)editor.frame(wheel_by(3), kExtent, kFrameSeconds); // three notches in one frame
    EXPECT_EQ(editor.terrain_kind(), world::Terrain::Ridge);
    EXPECT_EQ(editor.flatten_height(), height) << "in this tool the wheel is not the height";
    // The kind survives a tool switch, and the menu names it.
    (void)editor.frame(keys(input::kKey1), kExtent, kFrameSeconds);
    EXPECT_EQ(editor.terrain_kind(), world::Terrain::Ridge);
}

TEST(MapEditorWheel, TheWheelCyclesThePlantKindBothWaysAndWraps) {
    const ScratchMap scratch{"protekt_g78_plant.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
    const int first = plant_slot(editor);
    const int height = editor.flatten_height();
    const int radius = editor.radius();
    (void)editor.frame(wheel_by(1), kExtent, kFrameSeconds);
    EXPECT_EQ(plant_slot(editor), (first + 1) % 7);
    (void)editor.frame(wheel_by(-1), kExtent, kFrameSeconds);
    EXPECT_EQ(plant_slot(editor), first);
    (void)editor.frame(wheel_by(-1), kExtent, kFrameSeconds);
    EXPECT_EQ(plant_slot(editor), (first + 6) % 7);
    std::set<int> seen;
    for (int i = 0; i < 7; ++i) {
        (void)editor.frame(wheel_by(1), kExtent, kFrameSeconds);
        seen.insert(plant_slot(editor));
    }
    EXPECT_EQ(seen.size(), 7U) << "seven notches reach NONE and all six kinds";
    EXPECT_EQ(plant_slot(editor), (first + 6) % 7) << "seven notches come round";
    EXPECT_EQ(editor.flatten_height(), height);
    EXPECT_EQ(editor.radius(), radius) << "the wheel never sets a brush width";
}

TEST(MapEditorWheel, EveryOtherToolKeepsTheWheelAsTheFlattenHeight) {
    const ScratchMap scratch{"protekt_g78_others.map", proving_ground_text()};
    app::MapEditor editor{scratch.load(), scratch.path(), 0};
    const world::Terrain kind = editor.terrain_kind();
    const game::SceneryKind plant = editor.plant_kind();
    const std::array<std::int32_t, 6> tools{input::kKey1,     input::kKey1 + 1, input::kKey1 + 2,
                                            input::kKey1 + 3, input::kKey1 + 4, input::kKeyM};
    for (const std::int32_t tool : tools) {
        (void)editor.frame(keys(tool), kExtent, kFrameSeconds);
        const int before = editor.flatten_height();
        (void)editor.frame(wheel_by(1), kExtent, kFrameSeconds);
        EXPECT_EQ(editor.flatten_height(), before + 8) << "tool key " << tool;
    }
    EXPECT_EQ(editor.terrain_kind(), kind);
    EXPECT_EQ(editor.plant_kind(), plant);
}

TEST(MapEditorWheel, TheBrushPaintsTheKindTheWheelChoseAndTheSaveReadsItBack) {
    const ScratchMap scratch{"protekt_g78_paint.map", proving_ground_text()};
    const app::MapDoc before = scratch.load().map;
    app::EditAim ridge_at;
    app::EditAim crater_at;
    app::EditAim tree_at;
    app::EditAim thicket_at;
    {
        app::MapEditor editor{scratch.load(), scratch.path(), 0};
        (void)editor.frame(keys(input::kKey1 + 5), kExtent, kFrameSeconds); // `6`: GROUND TYPE
        (void)editor.frame(keys(input::kKeyLeftBracket), kExtent, kFrameSeconds);
        (void)editor.frame(keys(input::kKeyLeftBracket), kExtent, kFrameSeconds);
        (void)editor.frame(keys(input::kKeyLeftBracket), kExtent, kFrameSeconds); // radius 0
        // Rough in hand; one notch up is Ridge.
        editor.place_camera(over_the_middle());
        (void)editor.frame(input::InputFrame{}, kExtent,
                           kFrameSeconds); // the crosshair is read per frame
        (void)editor.frame(wheel_by(1), kExtent, kFrameSeconds);
        ridge_at = editor.aim().value_or(app::EditAim{});
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        (void)editor.frame(wheel_by(1), kExtent, kFrameSeconds); // Crater
        editor.place_camera(over_the_middle_east(8.0F));
        (void)editor.frame(input::InputFrame{}, kExtent,
                           kFrameSeconds); // the crosshair is read per frame
        crater_at = editor.aim().value_or(app::EditAim{});
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        // The plant brush: two notches from Bush, two places.
        (void)editor.frame(keys(input::kKeyP), kExtent, kFrameSeconds);
        while (editor.plant_kind() != game::SceneryKind::Tree) {
            (void)editor.frame(keys(input::kKeyTab), kExtent, kFrameSeconds);
        }
        editor.place_camera(over_the_middle_east(-8.0F));
        (void)editor.frame(input::InputFrame{}, kExtent,
                           kFrameSeconds); // the crosshair is read per frame
        tree_at = editor.aim().value_or(app::EditAim{});
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        (void)editor.frame(wheel_by(-1), kExtent, kFrameSeconds); // Tree back one: NONE (G129)
        EXPECT_TRUE(editor.plant_none());
        (void)editor.frame(wheel_by(-1), kExtent, kFrameSeconds); // and one more: Thicket
        ASSERT_EQ(editor.plant_kind(), game::SceneryKind::Thicket);
        editor.place_camera(over_the_middle_east(-16.0F));
        (void)editor.frame(input::InputFrame{}, kExtent,
                           kFrameSeconds); // the crosshair is read per frame
        thicket_at = editor.aim().value_or(app::EditAim{});
        (void)editor.frame(click(input::MouseButton::Left), kExtent, kFrameSeconds);
        ASSERT_TRUE(editor.save().ok);
    }
    const app::MapParse back = scratch.load();
    ASSERT_TRUE(back.ok) << back.error;
    const auto at = [&](const app::EditAim& a) {
        return back.map.terrain[back.map.index(a.tile_x, a.tile_y)];
    };
    EXPECT_EQ(at(ridge_at), world::Terrain::Ridge);
    EXPECT_EQ(at(crater_at), world::Terrain::Crater);
    const auto plant_on = [&](const app::EditAim& a, game::SceneryKind kind) {
        return std::any_of(back.map.scenery.begin(), back.map.scenery.end(),
                           [&](const app::MapScenery& p) {
                               return p.x == a.tile_x && p.y == a.tile_y && p.kind == kind;
                           });
    };
    EXPECT_TRUE(plant_on(tree_at, game::SceneryKind::Tree));
    EXPECT_TRUE(plant_on(thicket_at, game::SceneryKind::Thicket));
    EXPECT_EQ(back.map.scenery.size(), before.scenery.size() + 2U);
}

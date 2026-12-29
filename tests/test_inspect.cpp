// G118: `--inspect` -- FREEZE TIME AND LOOK AROUND. The flag arms a key (Ctrl+I, G183); it freezes
// the battle and frees the camera (the edit mode's own `FlyCamera`), the picture is the observer's
// (every unit, whatever the knowledge model says), and leaving puts him back in the battle exactly
// where it stood: the same state hash, the same picture, the battle going on at the next tick.
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/game.hpp"
#include "protekt/app/inspect.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/fixed.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using namespace protekt;

struct Ran {
    int code{};
    std::string out;
    std::string err;
    std::string ppm; ///< the last frame's bytes
    std::string tick_and_hash() const {
        const std::size_t at = out.find(", tick ");
        return at == std::string::npos ? std::string{"-"} : out.substr(at, out.find(')', at) - at);
    }
};

fs::path scratch(const std::string& name) {
    static int counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir
        = fs::temp_directory_path()
          / ("protekt-g118-" + std::to_string(stamp) + "-" + std::to_string(++counter));
    fs::create_directories(dir);
    return dir / name;
}

/// A headless run of `frames` frames of a driven tank (`--autodrive`: it moves, so every tick
/// changes the hash), with `extra` flags, capturing the last frame.
Ran play(std::uint32_t frames, std::vector<std::string> extra) {
    const fs::path ppm = scratch("frame.ppm");
    std::vector<std::string> words{
        "--headless", "--no-sound", "--autodrive",          "--width",   "64",        "--height",
        "48",         "--frames",   std::to_string(frames), "--capture", ppm.string()};
    for (std::string& word : extra) {
        words.push_back(std::move(word));
    }
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    Ran ran;
    ran.code = app::run_game_cli(args, out, err);
    ran.out = out.str();
    ran.err = err.str();
    std::ifstream in(ppm, std::ios::binary);
    ran.ppm.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return ran;
}

// ------------------------------------------------------------------------- the key and the flag

TEST(Inspect, WithoutTheFlagTheKeyDoesNothingAtAll) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran plain = play(8, {});
    const Ran pressed = play(8, {"--key", "3", "ctrl+i"});
    ASSERT_EQ(plain.code, 0) << plain.err;
    ASSERT_EQ(pressed.code, 0) << pressed.err;
    EXPECT_EQ(pressed.tick_and_hash(), plain.tick_and_hash());
    EXPECT_TRUE(pressed.ppm == plain.ppm) << "an unarmed key must not change a pixel";
}

TEST(Inspect, ArmedButNeverPressedIsTheSameBattle) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran plain = play(8, {});
    const Ran armed = play(8, {"--inspect"});
    ASSERT_EQ(armed.code, 0) << armed.err;
    EXPECT_EQ(armed.tick_and_hash(), plain.tick_and_hash());
    // Harri, 2026-12-28: 'Can you take the "I INSPECTS" away from the screen, please?'
    EXPECT_TRUE(armed.ppm == plain.ppm) << "an armed game puts nothing on the screen";
}

// ----------------------------------------------------------------------------------- the freeze

TEST(Inspect, ToggledOnTheClockStopsAndTheHashIsTheOneOfTheLastTickRun) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // Frames 1 and 2 step; frame 3 presses Ctrl+I and is frozen, and so is every frame after it.
    const Ran frozen = play(10, {"--inspect", "--key", "3", "ctrl+i"});
    const Ran two = play(2, {});
    ASSERT_EQ(frozen.code, 0) << frozen.err;
    EXPECT_EQ(frozen.tick_and_hash(), two.tick_and_hash());
    EXPECT_NE(frozen.tick_and_hash().find("tick 2,"), std::string::npos) << frozen.out;
}

TEST(Inspect, NoOrderIsIssuedAndNothingIsSpentWhileFrozen) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran two = play(2, {});
    // The trigger, a selection, a menu key and a click, all on frozen frames.
    const Ran poked
        = play(9, {"--inspect", "--key", "3", "ctrl+i", "--fire", "4", "--key", "5", "f1",
                   "--digit", "6", "1", "--targets", "7", "--click", "8", "left"});
    ASSERT_EQ(poked.code, 0) << poked.err;
    EXPECT_EQ(poked.tick_and_hash(), two.tick_and_hash())
        << "an order reached the sim (or the clock ran) while frozen";
}

TEST(Inspect, TheCameraMovesWhileFrozenButTheBattleDoesNot) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran still = play(6, {"--inspect", "--key", "3", "ctrl+i"});
    const Ran turned = play(6, {"--inspect", "--key", "3", "ctrl+i", "--look", "5", "300", "0"});
    ASSERT_EQ(turned.code, 0) << turned.err;
    EXPECT_EQ(turned.tick_and_hash(), still.tick_and_hash());
    EXPECT_TRUE(turned.ppm != still.ppm) << "the mouse turned nothing: the eye did not move";
}

// ------------------------------------------------------------------------------ coming back

TEST(Inspect, LeavingPutsHimBackExactlyWhereTheBattleStood) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // Ctrl+I on frame 3, and again on frame 6: frames 3, 4 and 5 are frozen, so ten frames are
    // seven ticks of battle -- the same battle, and the same picture, as seven frames with no
    // pause. The mouse looks around on frame 4, and it must not have turned the turret.
    const Ran paused = play(10, {"--inspect", "--key", "3", "ctrl+i", "--look", "4", "400", "-120",
                                 "--key", "6", "ctrl+i"});
    // (The control is an UNARMED game: armed and not frozen, the HUD says nothing about it.)
    const Ran plain = play(7, {});
    ASSERT_EQ(paused.code, 0) << paused.err;
    EXPECT_EQ(paused.tick_and_hash(), plain.tick_and_hash())
        << "a pause must leave no trace but the ticks that were not stepped";
    EXPECT_TRUE(paused.ppm == plain.ppm) << "the camera he had was not the camera he got back";
}

TEST(Inspect, TheBattleGoesOnFromTheNextTickAfterLeaving) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran paused = play(8, {"--inspect", "--key", "3", "ctrl+i", "--key", "5", "ctrl+i"});
    const Ran frozen_only = play(8, {"--inspect", "--key", "3", "ctrl+i"});
    EXPECT_NE(paused.tick_and_hash(), frozen_only.tick_and_hash());
    EXPECT_NE(paused.tick_and_hash().find("tick 6,"), std::string::npos) << paused.out;
}

TEST(Inspect, ADumpOfAPausedBattleReplaysTheSameAsThatOfAnUnpausedOne) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const auto dumped = [](std::uint32_t frames, std::vector<std::string> extra) {
        const fs::path dir = scratch("x").parent_path();
        extra.insert(extra.end(),
                     {"--key", std::to_string(frames), "p", "--dump-dir", dir.string()});
        Ran ran = play(frames, std::move(extra));
        std::string text;
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.path().extension() == ".txt") {
                std::ifstream in(entry.path(), std::ios::binary);
                text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
        }
        return std::pair{std::move(ran), text};
    };
    const auto [paused_run, paused_dump]
        = dumped(10, {"--inspect", "--key", "3", "ctrl+i", "--look", "4", "400", "0", "--key", "6",
                      "ctrl+i"});
    const auto [plain_run, plain_dump] = dumped(7, {});
    ASSERT_EQ(paused_run.code, 0) << paused_run.err;
    ASSERT_FALSE(paused_dump.empty());
    ASSERT_FALSE(plain_dump.empty());
    // The battle in it -- what a replay reads -- is the same: the hash line and the tick.
    const auto line_of = [](const std::string& text, std::string_view key) {
        const std::size_t at = text.find(std::string("\n") + std::string(key));
        return at == std::string::npos ? std::string{"-"}
                                       : text.substr(at + 1, text.find('\n', at + 1) - at - 1);
    };
    for (const std::string_view key : {"tick", "hash", "state_hash", "commands"}) {
        EXPECT_EQ(line_of(paused_dump, key), line_of(plain_dump, key)) << key;
    }
}

// ------------------------------------------------------------------------------ the command line

TEST(Inspect, AWatchRefusesItByNameBecauseItAlreadySeesEverything) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const fs::path file = scratch("both.toml");
    std::ofstream(file) << R"([[group]]
kind = "tank"
count = 1
dx = 6
dy = 0

[[group]]
kind = "recycler"
count = 1
dx = 0
dy = 0

[script.alien]
[[script.alien.waves]]
name  = "scout"
to    = "human"
units = ["tank"]
at    = 30

[script.human]
[script.human.points.of.alien]
yard = [0, 0]
[[script.human.waves]]
name  = "assault"
to    = "yard"
units = ["tank"]
at    = 30
)";
    const Ran refused = play(2, {"--watch", "--scenario", file.string(), "--inspect"});
    EXPECT_EQ(refused.code, 2);
    EXPECT_NE(refused.err.find("--watch takes no --inspect"), std::string::npos) << refused.err;
    // The control: the same two-script file without the flag is a watch.
    EXPECT_EQ(play(2, {"--watch", "--scenario", file.string()}).code, 0);
}

// ----------------------------------------------------------------------------- the Inspector

game::Camera some_eye() {
    game::Camera eye{};
    eye.x = 120.0F;
    eye.y = 60.0F;
    eye.z = 200.0F;
    eye.yaw = 0.5F;
    eye.pitch = -0.4F;
    return eye;
}

input::InputFrame pressing(std::int32_t scancode, bool ctrl = false) {
    input::InputFrame hands{};
    hands.keys.push_back(input::KeyEvent{scancode, true, false, ctrl});
    return hands;
}

/// The key since G183: Ctrl+I. Plain I is the info panel's (tests/test_info_panel.cpp).
input::InputFrame pressing_ctrl_i() { return pressing(input::kKeyI, true); }

TEST(Inspector, UnarmedTheKeyStaysInTheFrameAndNothingChanges) {
    app::Inspector inspector{false};
    input::InputFrame hands = pressing_ctrl_i();
    EXPECT_FALSE(inspector.take_key(hands, some_eye()));
    EXPECT_FALSE(inspector.active());
    EXPECT_EQ(hands.keys.size(), 1U)
        << "an unarmed inspector must leave the key to whoever reads it";
    EXPECT_TRUE(inspector.notice(0).empty()) << "an unarmed game grows no HUD line";
}

TEST(Inspector, ArmedTheKeyToggles_IsTakenOutOfTheFrame_AndEntersAtTheEyeHeHas) {
    app::Inspector inspector{true};
    EXPECT_FALSE(inspector.active());
    EXPECT_TRUE(inspector.notice(0).empty()) << "armed and not frozen: no hint that the key exists";
    input::InputFrame hands = pressing_ctrl_i();
    EXPECT_TRUE(inspector.take_key(hands, some_eye()));
    EXPECT_TRUE(hands.keys.empty());
    EXPECT_TRUE(inspector.active());
    EXPECT_EQ(inspector.notice(7), "INSPECT  TICK 7  FROZEN  CTRL I RETURNS") << "the banner stays";
    EXPECT_EQ(inspector.camera().x, some_eye().x);
    EXPECT_EQ(inspector.camera().yaw, some_eye().yaw);
    input::InputFrame again = pressing_ctrl_i();
    EXPECT_TRUE(inspector.take_key(again, some_eye()));
    EXPECT_FALSE(inspector.active());
    EXPECT_TRUE(inspector.notice(8).empty());
    // Plain I is not the key (G183): it is the info panel's.
    input::InputFrame plain = pressing(input::kKeyI);
    EXPECT_FALSE(inspector.take_key(plain, some_eye()));
    EXPECT_EQ(plain.keys.size(), 1U);
}

/// An eye riding a hull on a hillside: the hull's up leans off world up.
game::Camera eye_on_a_slope() {
    game::Camera eye = some_eye();
    eye.up = math::Vec3{0.3F, 0.9539392F, 0.0F}; // unit length, leaning toward +x
    return eye;
}

TEST(Inspector, EnteringFromASlopeIsLevel_WithTheSamePlaceAndHeading) {
    app::Inspector inspector{true};
    input::InputFrame hands = pressing_ctrl_i();
    ASSERT_TRUE(inspector.take_key(hands, eye_on_a_slope()));
    const game::Camera& cam = inspector.camera();
    EXPECT_EQ(cam.up, (math::Vec3{0.0F, 1.0F, 0.0F})) << "the world is level: no roll";
    const game::Camera hull = eye_on_a_slope();
    EXPECT_EQ(cam.x, hull.x);
    EXPECT_EQ(cam.y, hull.y);
    EXPECT_EQ(cam.z, hull.z);
    EXPECT_EQ(cam.yaw, hull.yaw);
    EXPECT_EQ(cam.pitch, hull.pitch) << "he looks where he looked; only the roll goes";
}

TEST(Inspector, LeavingGivesTheSeatBackItsOwnFrameAndAngles) {
    // The seat's camera is derived afresh from the sim every frame and is never handed to the
    // inspector, so the inspector's level eye must not leak into it: the eye passed on the next
    // entry is the hull's again, and a flat-ground entry is unchanged.
    app::Inspector inspector{true};
    const game::Camera seat = eye_on_a_slope();
    input::InputFrame on = pressing_ctrl_i();
    ASSERT_TRUE(inspector.take_key(on, seat));
    input::InputFrame off = pressing_ctrl_i();
    ASSERT_TRUE(inspector.take_key(off, seat));
    EXPECT_FALSE(inspector.active());
    EXPECT_EQ(seat.up, eye_on_a_slope().up);
    EXPECT_EQ(seat.yaw, eye_on_a_slope().yaw);
    EXPECT_EQ(seat.pitch, eye_on_a_slope().pitch);
    input::InputFrame flat = pressing_ctrl_i();
    ASSERT_TRUE(inspector.take_key(flat, some_eye()));
    EXPECT_EQ(inspector.camera().up, some_eye().up) << "flat ground enters as it always did";
}

TEST(Inspector, TheEditModesFlyerMovesIt_AndNothingMovesWhileInactive) {
    app::Inspector inspector{true};
    input::InputFrame fly{};
    fly.keys.push_back(input::KeyEvent{input::kKeyW, true, false});
    fly.mouse_dx = 20.0F;
    inspector.fly(fly, 0.5F, 42, 256, 256, 64);
    EXPECT_EQ(inspector.camera().x, 0.0F) << "an inactive inspector flies nothing";
    input::InputFrame on = pressing_ctrl_i();
    (void)inspector.take_key(on, some_eye());
    inspector.fly(fly, 0.5F, 42, 256, 256, 64);
    EXPECT_NE(inspector.camera().x, some_eye().x);
    EXPECT_NE(inspector.camera().yaw, some_eye().yaw);
    // Leave and enter again: it starts from the eye he has THEN, with no key held over.
    input::InputFrame off = pressing_ctrl_i();
    (void)inspector.take_key(off, some_eye());
    input::InputFrame back = pressing_ctrl_i();
    (void)inspector.take_key(back, some_eye());
    EXPECT_EQ(inspector.camera().x, some_eye().x);
    inspector.fly(input::InputFrame{}, 0.5F, 42, 256, 256, 64);
    EXPECT_EQ(inspector.camera().x, some_eye().x) << "W was held over from the last visit";
}

TEST(Inspector, ItSeesAnEnemyTheKnowledgeModelHidesAndOnlyWhileInspecting) {
    sim::ScenarioData data = sim::default_data();
    data.sight = true; // the knowledge model on
    const sim::Sim sim = sim::Sim::create(sim::skirmish(42, data));
    const sim::Unit* enemy = nullptr;
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side == sim::Side::Enemy && unit.alive) {
            enemy = &unit;
            break;
        }
    }
    ASSERT_NE(enemy, nullptr);
    // The camera over the enemy's own ground, looking down on it.
    game::Camera over{};
    over.x = static_cast<float>(enemy->x.raw) / static_cast<float>(sim::Fixed::kOne)
             * game::kMetresPerTile;
    over.z = static_cast<float>(enemy->y.raw) / static_cast<float>(sim::Fixed::kOne)
             * game::kMetresPerTile;
    over.y = 40.0F;
    over.pitch = -1.5F;
    game::SceneOptions as_played;
    as_played.seed = 42;
    as_played.camera = over;
    as_played.radius_tiles = 32;
    as_played.viewer_side = sim::Side::Player;
    const std::size_t hidden = game::build_scene(sim, as_played, {}).vertices.size();
    app::Inspector inspector{true};
    input::InputFrame on = pressing_ctrl_i();
    (void)inspector.take_key(on, over);
    game::SceneOptions inspecting = as_played;
    inspector.look(inspecting);
    const std::size_t shown = game::build_scene(sim, inspecting, {}).vertices.size();
    EXPECT_LT(hidden, shown) << "the fog hid nothing from this eye, so this proves nothing";
    // Back in the game the options are the ones he played with: hidden again.
    input::InputFrame off = pressing_ctrl_i();
    (void)inspector.take_key(off, over);
    EXPECT_FALSE(inspector.active());
    EXPECT_EQ(game::build_scene(sim, as_played, {}).vertices.size(), hidden);
}

TEST(Inspector, ItsMapShowsTheEnemyAndThePlayersOwnDoesNot) {
    // G157: a seat whose radars reach nobody. The hostiles stand still and the tick is between two
    // sweeps, so a side's radar would show none of them even in reach.
    sim::Scenario scenario{42,
                           {{sim::UnitKind::Tank, sim::Side::Player, 50, 50},
                            {sim::UnitKind::Tank, sim::Side::Player, 54, 50},
                            {sim::UnitKind::Tank, sim::Side::Enemy, 200, 200},
                            {sim::UnitKind::Turret, sim::Side::Enemy, 204, 200},
                            {sim::UnitKind::Recycler, sim::Side::Enemy, 200, 210}}};
    scenario.sight = true;
    sim::Sim sim = sim::Sim::create(scenario);
    while (sim.tick() < 200) {
        sim.step();
    }
    const auto red_dots = [&](const game::SceneOptions& options) {
        constexpr std::array<float, 3> kRed{1.0F, 0.30F, 0.25F}; // the radar's Hostile
        std::size_t count = 0;
        for (const game::SceneVertex& vertex : game::build_scene(sim, options, {}).vertices) {
            count += vertex.colour == kRed ? 1U : 0U;
        }
        return count / 6U;
    };
    app::Inspector inspector{true};
    input::InputFrame on = pressing_ctrl_i();
    (void)inspector.take_key(on, some_eye());

    game::SceneOptions map;
    map.seed = 42;
    map.camera = some_eye();
    map.viewer_side = sim::Side::Player;
    map.show_world_map = true;
    EXPECT_EQ(red_dots(map), 0U) << "a played side's map shows a hostile no radar of its reaches";
    inspector.look(map);
    EXPECT_EQ(red_dots(map), 3U) << "the inspector's map hides hostiles";
}

} // namespace

// G183: POINT AT IT, PRESS i. Harri, 2026-12-28: "in BZ2, I can point at something, hit the i key,
// and get information on it! Can we put it there today? It would disappear when I either hit i
// again, hit any other key, or if I stop pointing at it and about five seconds pass." The panel is
// a view: it is opened for the unit under the crosshair (the readout's own pick), says what the
// sim's tables say of it, closes in his three ways and no other, and the battle never hears of it.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protekt/app/game.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/info_panel.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/sim.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using namespace protekt;
using game::InfoPanel;
using input::InputFrame;
using input::KeyEvent;
using sim::Side;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr float kPi = 3.14159265358979F;

// ------------------------------------------------------------------------------- the panel alone

/// A driven tank with an assault tank, a factory and a hostile turret round it, all in reach.
struct Field {
    sim::Sim sim;
    game::SceneOptions options;
    UnitId driven;
    UnitId assault;
    UnitId factory;
    UnitId turret;
};

Field make_field() {
    Field f{};
    sim::Scenario scenario{kSeed,
                           {{UnitKind::Tank, Side::Player, 40, 50},
                            {UnitKind::AssaultTank, Side::Player, 40, 60},
                            {UnitKind::Factory, Side::Player, 52, 50},
                            {UnitKind::Turret, Side::Enemy, 28, 50}}};
    scenario.sight = false;
    f.sim = sim::Sim::create(scenario);
    f.driven = f.sim.units()[0].id;
    f.assault = f.sim.units()[1].id;
    f.factory = f.sim.units()[2].id;
    f.turret = f.sim.units()[3].id;
    f.options.seed = kSeed;
    f.options.extent = game::Extent{1280, 720};
    f.options.viewer_unit = f.driven;
    f.options.viewer_side = Side::Player;
    f.options.driven_unit = f.driven;
    f.options.radius_tiles = 60;
    f.options.camera.x = 40.0F * game::kMetresPerTile;
    f.options.camera.z = 50.0F * game::kMetresPerTile;
    f.options.aim = game::Aim{640.0F, 360.0F};
    return f;
}

/// The crosshair on the middle of `id`.
void look_at(Field& f, UnitId id) {
    const sim::Unit* unit = f.sim.find(id);
    ASSERT_NE(unit, nullptr);
    const float one = static_cast<float>(sim::Fixed::kOne);
    const float x = static_cast<float>(unit->x.raw) / one * game::kMetresPerTile;
    const float z = static_cast<float>(unit->y.raw) / one * game::kMetresPerTile;
    f.options.camera.y = game::ground_metres(kSeed, unit->x, unit->y)
                         + (game::unit_box_height_metres(unit->kind) * 0.5F);
    f.options.camera.pitch = 0.0F;
    f.options.camera.yaw = std::atan2(x - f.options.camera.x, z - f.options.camera.z);
}

/// The crosshair on the sky behind him: no unit.
void look_away(Field& f) {
    f.options.camera.yaw = kPi;
    f.options.camera.pitch = 1.0F;
}

void step(Field& f, sim::Tick ticks) {
    for (sim::Tick i = 0; i < ticks; ++i) {
        f.sim.step();
    }
}

InputFrame pressing(std::int32_t scancode, bool ctrl = false) {
    InputFrame hands{};
    hands.keys.push_back(KeyEvent{scancode, true, false, ctrl});
    return hands;
}

/// One frame of the game's own order: the keys, the pick, the drawn frame.
void frame(InfoPanel& panel, const Field& f, InputFrame hands = {}) {
    panel.hear(hands);
    (void)panel.answer(f.sim, f.options);
    panel.look(f.sim, f.options);
}

/// A panel opened on the assault tank.
InfoPanel opened(Field& f) {
    InfoPanel panel;
    look_at(f, f.assault);
    frame(panel, f, pressing(input::kKeyI));
    return panel;
}

std::vector<std::string> lines_of(const InfoPanel& panel) {
    return {panel.lines().begin(), panel.lines().end()};
}

TEST(InfoPanel, OpensOnTheUnitUnderTheCrosshairAndNamesIt) {
    Field f = make_field();
    const InfoPanel panel = opened(f);
    ASSERT_TRUE(panel.open());
    EXPECT_EQ(panel.unit(), f.assault);
    ASSERT_FALSE(panel.lines().empty());
    EXPECT_EQ(panel.lines().front(), "ASSAULT TANK");
}

TEST(InfoPanel, WithNothingUnderTheCrosshairTheKeyDoesNothing) {
    Field f = make_field();
    look_away(f);
    InfoPanel panel;
    InputFrame hands = pressing(input::kKeyI);
    panel.hear(hands);
    EXPECT_TRUE(hands.keys.empty()) << "a reader after it would take it for `any other key`";
    EXPECT_FALSE(panel.answer(f.sim, f.options));
    panel.look(f.sim, f.options);
    EXPECT_FALSE(panel.open());
    // And the press is spent: a unit coming under the crosshair later opens nothing.
    look_at(f, f.assault);
    frame(panel, f);
    EXPECT_FALSE(panel.open());
}

TEST(InfoPanel, TheSameKeyAgainClosesItAndAThirdPressOpensItAgain) {
    Field f = make_field();
    InfoPanel panel = opened(f);
    ASSERT_TRUE(panel.open());
    frame(panel, f, pressing(input::kKeyI));
    EXPECT_FALSE(panel.open());
    EXPECT_TRUE(panel.lines().empty());
    frame(panel, f, pressing(input::kKeyI));
    EXPECT_TRUE(panel.open());
}

/// Every key the input layer names (input.hpp, bindings.hpp) but I itself.
constexpr std::array kEveryOtherKey{
    input::kKey1,      input::kKey1 + 1,  input::kKey1 + 2,       input::kKey1 + 3,
    input::kKey1 + 4,  input::kKey1 + 5,  input::kKey1 + 6,       input::kKey1 + 7,
    input::kKey1 + 8,  input::kKey0,      input::kKeyA,           input::kKeyC,
    input::kKeyD,      input::kKeyE,      input::kKeyF,           input::kKeyG,
    input::kKeyL,      input::kKeyM,      input::kKeyN,           input::kKeyP,
    input::kKeyQ,      input::kKeyR,      input::kKeyS,           input::kKeyT,
    input::kKeyV,      input::kKeyW,      input::kKeyX,           input::kKeyEscape,
    input::kKeyTab,    input::kKeySpace,  input::kKeyGrave,       input::kKeyEnter,
    input::kKeyF1,     input::kKeyF1 + 1, input::kKeyF1 + 2,      input::kKeyF1 + 3,
    input::kKeyF1 + 4, input::kKeyF1 + 5, input::kKeyF1 + 6,      input::kKeyF1 + 7,
    input::kKeyF1 + 8, input::kKeyF1 + 9, input::kKeyF11,         input::kKeyF12,
    input::kKeyLShift, input::kKeyRShift, input::kKeyLCtrl,       input::kKeyRCtrl,
    input::kKeyMinus,  input::kKeyEquals, input::kKeyLeftBracket, input::kKeyRightBracket};

TEST(InfoPanel, EveryOtherKeyClosesItAndIsLeftForWhoeverReadsItNext) {
    Field f = make_field();
    for (const std::int32_t key : kEveryOtherKey) {
        InfoPanel panel = opened(f);
        ASSERT_TRUE(panel.open());
        InputFrame hands = pressing(key);
        panel.hear(hands);
        EXPECT_FALSE(panel.open()) << "scancode " << key;
        EXPECT_EQ(hands.keys.size(), 1U) << "the panel is no modal: scancode " << key;
    }
    InfoPanel panel = opened(f);
    ASSERT_TRUE(panel.open());
    InputFrame inspect = pressing(input::kKeyI, true);
    panel.hear(inspect);
    EXPECT_FALSE(panel.open()) << "Ctrl+I is another key";
    EXPECT_EQ(inspect.keys.size(), 1U) << "and the inspector's";
}

TEST(InfoPanel, NeitherAKeyLetGoNorTheKeyboardsRepeatNorAMouseButtonClosesIt) {
    // He drives with W down, presses i, and lets W go; and a finger that rests on i for a second
    // is sent as a stream of repeats, which must not flicker it.
    Field f = make_field();
    InfoPanel panel = opened(f);
    ASSERT_TRUE(panel.open());
    InputFrame hands{};
    hands.keys.push_back(KeyEvent{input::kKeyW, false});
    hands.keys.push_back(KeyEvent{input::kKeyI, false});
    KeyEvent held{input::kKeyI, true};
    held.repeat = true;
    hands.keys.push_back(held);
    held.scancode = input::kKeyW;
    hands.keys.push_back(held);
    hands.clicks.push_back(input::Click{0, 0, input::MouseButton::Left, true});
    frame(panel, f, hands);
    EXPECT_TRUE(panel.open());
}

TEST(InfoPanel, WithTheCrosshairAwayItLasts149TicksAndClosesAt150) {
    static_assert(game::kInfoLingerTicks == 150);
    Field f = make_field();
    InfoPanel panel = opened(f);
    ASSERT_TRUE(panel.open());
    look_away(f);
    for (int tick = 1; tick <= 149; ++tick) {
        step(f, 1);
        frame(panel, f);
        ASSERT_TRUE(panel.open()) << "tick " << tick;
    }
    frame(panel, f); // more frames on one tick cost it nothing: the clock is the sim's
    ASSERT_TRUE(panel.open());
    step(f, 1);
    frame(panel, f);
    EXPECT_FALSE(panel.open());
}

TEST(InfoPanel, WhileHePointsAtItItNeverCloses) {
    Field f = make_field();
    InfoPanel panel = opened(f);
    for (int tick = 0; tick < 400; ++tick) {
        step(f, 1);
        look_at(f, f.assault);
        frame(panel, f);
        ASSERT_TRUE(panel.open()) << "tick " << tick;
    }
}

TEST(InfoPanel, PointingBackInsideTheFiveSecondsKeepsItAndRearmsTheClock) {
    Field f = make_field();
    InfoPanel panel = opened(f);
    look_away(f);
    step(f, 149);
    frame(panel, f);
    ASSERT_TRUE(panel.open());
    look_at(f, f.assault);
    frame(panel, f);
    ASSERT_TRUE(panel.open());
    look_away(f);
    step(f, 149);
    frame(panel, f);
    EXPECT_TRUE(panel.open()) << "the five seconds start again";
    step(f, 1);
    frame(panel, f);
    EXPECT_FALSE(panel.open());
}

TEST(InfoPanel, PointingAtAnotherUnitDoesNotRetargetItNorKeepItOpen) {
    Field f = make_field();
    InfoPanel panel = opened(f);
    look_at(f, f.factory);
    step(f, 100);
    frame(panel, f);
    ASSERT_TRUE(panel.open());
    EXPECT_EQ(panel.unit(), f.assault);
    EXPECT_EQ(panel.lines().front(), "ASSAULT TANK");
    step(f, 50);
    frame(panel, f);
    EXPECT_FALSE(panel.open()) << "another unit under the crosshair is not this one";
}

TEST(InfoPanel, WhatTheFogHidesIsNotRefreshed) {
    Field f = make_field();
    InfoPanel panel;
    look_at(f, f.turret);
    frame(panel, f, pressing(input::kKeyI));
    ASSERT_EQ(panel.unit(), f.turret);
    const std::vector<std::string> seen = lines_of(panel);
    ASSERT_FALSE(seen.empty());
    // The drawn window drawn in to nothing: the unit is not available to the viewer any more, and
    // meanwhile he hurts it.
    look_away(f);
    f.options.radius_tiles = 0;
    ASSERT_FALSE(game::available_to_viewer(f.sim, f.options, *f.sim.find(f.turret)));
    step(f, 60);
    ASSERT_LT(f.sim.find(f.turret)->hp, sim::spec_of(UnitKind::Turret).hp)
        << "the tanks beside it shot nothing, so this proves nothing";
    frame(panel, f);
    EXPECT_TRUE(panel.open());
    EXPECT_EQ(lines_of(panel), seen);
}

// ------------------------------------------------------------------------------------- the facts

sim::Unit unit_of(UnitKind kind, std::uint16_t hp) {
    sim::Unit unit{};
    unit.kind = kind;
    unit.hp = hp;
    unit.alive = true;
    return unit;
}

using Lines = std::vector<std::string>;

TEST(InfoPanelFacts, AnAssaultTankSaysItsHullItsGunItsSpeedAndItsPrice) {
    EXPECT_EQ(game::unit_facts(unit_of(UnitKind::AssaultTank, 93), game::Faction::Human, true),
              (Lines{"ASSAULT TANK", "YOURS", "HULL 93/150", "WEAPON TANKGUN", "DAMAGE 12",
                     "RELOAD 15 TICKS  0.5 S", "TOP SPEED 12 M/S", "COST 70 SCRAP"}));
}

TEST(InfoPanelFacts, AFactorySaysItsPriceAndBuildTimeAndNoGunOrSpeed) {
    EXPECT_EQ(game::unit_facts(unit_of(UnitKind::Factory, 400), game::Faction::Human, false),
              (Lines{"FACTORY", "THEIRS", "HULL 400/400", "COST 55 SCRAP",
                     "BUILD TIME 1100 TICKS  36.67 S"}));
}

TEST(InfoPanelFacts, AFixedGunSaysHowFarItReaches) {
    const Lines turret
        = game::unit_facts(unit_of(UnitKind::DeployedTurret, 1), game::Faction::Human, true);
    EXPECT_NE(std::find(turret.begin(), turret.end(), "REACH 32 M"), turret.end());
    const Lines tower
        = game::unit_facts(unit_of(UnitKind::GunTower, 1), game::Faction::Human, true);
    EXPECT_NE(std::find(tower.begin(), tower.end(), "REACH 36 M"), tower.end());
}

TEST(InfoPanelFacts, EveryKindFitsTheFontAndTheTablesAndSaysNoZero) {
    for (int index = 0; index < sim::kUnitKindCount; ++index) {
        const auto kind = static_cast<UnitKind>(index);
        const sim::UnitSpec& spec = sim::spec_of(kind);
        for (const game::Faction faction : {game::Faction::Human, game::Faction::Alien}) {
            const Lines lines = game::unit_facts(unit_of(kind, spec.hp), faction, true);
            ASSERT_GE(lines.size(), 3U) << spec.name;
            EXPECT_EQ(lines.at(0), game::kind_label(kind, faction));
            const std::string hp = std::to_string(spec.hp);
            EXPECT_EQ(lines.at(2), std::string("HULL ").append(hp).append("/").append(hp));
            const auto says = [&lines](std::string_view word) {
                return std::any_of(lines.begin(), lines.end(), [word](const std::string& line) {
                    return line.starts_with(word);
                });
            };
            const bool armed = spec.weapon != sim::WeaponId::None;
            EXPECT_EQ(says("WEAPON "), armed) << spec.name;
            EXPECT_EQ(says("DAMAGE "), armed) << spec.name;
            EXPECT_EQ(says("RELOAD "), armed) << spec.name;
            EXPECT_EQ(says("TOP SPEED "), spec.max_speed.raw > 0) << spec.name;
            EXPECT_EQ(says("COST "), spec.cost() > 0) << spec.name;
            for (const std::string& line : lines) {
                EXPECT_EQ(line.find(" 0 "), std::string::npos) << spec.name << ": " << line;
                for (const char c : line) {
                    EXPECT_EQ(game::glyph_coverage(c, 5, 5).empty(), c == ' ')
                        << "no glyph for '" << c << "' in " << line;
                }
            }
        }
    }
}

// ----------------------------------------------------------------------------------- the picture

TEST(InfoPanelScene, OnlyAnOpenPanelAddsVerticesAndAClosedOneLeavesTheFrameAsItWas) {
    Field f = make_field();
    look_at(f, f.assault);
    const auto drawn = [&f](const InfoPanel& panel) {
        game::SceneOptions options = f.options;
        options.info_lines = panel.lines();
        options.info_own = panel.own();
        return game::build_scene(f.sim, options, {});
    };
    const game::Scene never = game::build_scene(f.sim, f.options, {});
    InfoPanel panel = opened(f);
    ASSERT_TRUE(panel.open());
    const game::Scene shown = drawn(panel);
    EXPECT_GT(shown.vertices.size(), never.vertices.size());
    EXPECT_EQ(shown.world_vertex_count, never.world_vertex_count) << "a HUD layer, not the world's";
    // At the right of the frame, clear of the crosshair, the command row and the ship gauge.
    float left = 1e9F;
    float right = -1e9F;
    float top = 1e9F;
    float bottom = -1e9F;
    std::size_t first = never.world_vertex_count;
    while (first < never.vertices.size()
           && never.vertices.at(first).position == shown.vertices.at(first).position) {
        ++first;
    }
    for (std::size_t i = first; i < first + shown.vertices.size() - never.vertices.size(); ++i) {
        const std::array<float, 3>& at = shown.vertices.at(i).position;
        const game::Projected p
            = game::project(f.options.camera, f.options.extent, at.at(0), at.at(1), at.at(2));
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
    EXPECT_GT(left, 700.0F);
    EXPECT_LT(right, 1280.0F);
    EXPECT_GT(top, 130.0F);
    EXPECT_LT(bottom, 580.0F);

    frame(panel, f, pressing(input::kKeyI));
    ASSERT_FALSE(panel.open());
    EXPECT_EQ(drawn(panel).vertices.size(), never.vertices.size());
}

// --------------------------------------------------------------------------- the game's own loop

fs::path scratch(const std::string& name) {
    static int counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir
        = fs::temp_directory_path()
          / ("protekt-g183-" + std::to_string(stamp) + "-" + std::to_string(++counter));
    fs::create_directories(dir);
    return dir / name;
}

struct Ran {
    int code{};
    std::string out;
    std::string err;
    std::string ppm; ///< the last frame's bytes
    [[nodiscard]] std::string tick_and_hash() const {
        const std::size_t at = out.find(", tick ");
        return at == std::string::npos ? std::string{"-"} : out.substr(at, out.find(')', at) - at);
    }
    [[nodiscard]] bool says(std::string_view text) const {
        return out.find(text) != std::string::npos;
    }
};

/// He sits in a tank with an assault tank up the hill ahead of him to the right and a factory to
/// the left; the mouse on frame 1 (`kAtAssault`, `kAtFactory`) brings the crosshair onto either.
Ran play(std::uint32_t frames, std::vector<std::string> extra, int height = 90) {
    static const std::string scenario = [] {
        const fs::path file = scratch("field.toml");
        std::ofstream(file) << "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 8\ndy = 8\n"
                               "player = true\n\n"
                               "[[group]]\nkind = \"assault_tank\"\ncount = 1\ndx = 12\ndy = 14\n\n"
                               "[[group]]\nkind = \"factory\"\ncount = 1\ndx = 2\ndy = 16\n";
        return file.string();
    }();
    const fs::path ppm = scratch("frame.ppm");
    std::vector<std::string> words{"--headless",      "--no-sound",
                                   "--scenario",      scenario,
                                   "--width",         std::to_string(height * 16 / 9),
                                   "--height",        std::to_string(height),
                                   "--frames",        std::to_string(frames),
                                   "--capture",       ppm.string(),
                                   "--slow-frame-ms", "0"};
    words.insert(words.end(), extra.begin(), extra.end());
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

/// `flags` after the look that puts the crosshair on the assault tank, or on the factory.
std::vector<std::string> at_assault(std::vector<std::string> flags) {
    flags.insert(flags.begin(), {"--look", "1", "235", "-70"});
    return flags;
}
std::vector<std::string> at_factory(std::vector<std::string> flags) {
    flags.insert(flags.begin(), {"--look", "1", "-66", "-70"});
    return flags;
}

constexpr std::string_view kOpened = "protekt-game: info: ";
constexpr std::string_view kClosed = "protekt-game: info closed";

TEST(InfoPanelGame, HePointsAtAnAssaultTankReadsItAndPressesTheKeyAgain) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran plain = play(6, at_assault({}), 360);
    const Ran shown = play(6, at_assault({"--key", "4", "i"}), 360);
    const Ran closed = play(6, at_assault({"--key", "4", "i", "--key", "6", "i"}), 360);
    ASSERT_EQ(shown.code, 0) << shown.err;
    EXPECT_TRUE(shown.says(std::string(kOpened)
                           + "ASSAULT TANK, YOURS, HULL 150/150, WEAPON TANKGUN, DAMAGE 12"))
        << shown.out;
    EXPECT_FALSE(shown.says(kClosed)) << shown.out;
    EXPECT_TRUE(shown.ppm != plain.ppm) << "nothing was drawn";
    EXPECT_TRUE(closed.says(kClosed)) << closed.out;
    EXPECT_TRUE(closed.ppm == plain.ppm) << "a closed panel left something on the screen";
    EXPECT_EQ(shown.tick_and_hash(), plain.tick_and_hash());
    EXPECT_EQ(closed.tick_and_hash(), plain.tick_and_hash());
}

TEST(InfoPanelGame, HeOpensItOnAFactoryTurnsAwayAndItIsGoneFiveSecondsLater) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // Ten ticks a frame: opened on frame 2 and last pointed at when that frame is drawn, at tick
    // 20; he turns away on frame 3, so tick 160 (frame 16) still has it and 170 (17) has not.
    const std::vector<std::string> flags
        = at_factory({"--ticks-per-frame", "10", "--key", "2", "i", "--look", "3", "800", "0"});
    const Ran before = play(16, flags);
    const Ran after = play(17, flags);
    ASSERT_EQ(before.code, 0) << before.err;
    EXPECT_TRUE(before.says(std::string(kOpened) + "FACTORY, YOURS, HULL 400/400, COST 55 SCRAP"))
        << before.out;
    EXPECT_FALSE(before.says(kClosed)) << before.out;
    EXPECT_TRUE(after.says(std::string(kClosed) + " at tick 170")) << after.out;
}

TEST(InfoPanelGame, HePressesWAndItIsGoneWhileHeDrives) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // `--autodrive` holds W by pressing it afresh on every frame, so the panel opened on frame 4
    // lasts that frame, and he is where he would have been with no panel.
    const Ran drove = play(8, at_assault({"--autodrive"}));
    const Ran read = play(8, at_assault({"--autodrive", "--key", "4", "i"}));
    ASSERT_EQ(read.code, 0) << read.err;
    EXPECT_TRUE(read.says(std::string(kOpened) + "ASSAULT TANK")) << read.out;
    EXPECT_TRUE(read.says(kClosed)) << read.out;
    EXPECT_EQ(read.tick_and_hash(), drove.tick_and_hash()) << "W did not do its own job";
    EXPECT_NE(read.tick_and_hash(), play(8, at_assault({})).tick_and_hash()) << "W drove nobody";
    EXPECT_TRUE(read.ppm == drove.ppm);
}

TEST(InfoPanelGame, TheBattleAndItsDumpNeverHearOfIt) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const auto dumped = [](std::vector<std::string> extra) {
        const fs::path dir = scratch("x").parent_path();
        extra.insert(extra.end(), {"--key", "40", "p", "--dump-dir", dir.string()});
        const Ran ran = play(40, at_assault(std::move(extra)));
        std::string text;
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.path().extension() == ".txt") {
                std::ifstream in(entry.path(), std::ios::binary);
                text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
        }
        return std::pair{ran, text};
    };
    // Orders are given in both: the group on F1 is selected and sent, he fires, he looks about.
    const std::vector<std::string> battle{"--key",  "6",      "f1",  "--key", "9",
                                          "space",  "--fire", "12",  "--go",  "15",
                                          "--look", "20",     "300", "0",     "--ticks-per-frame",
                                          "5"};
    std::vector<std::string> reading = battle;
    reading.insert(reading.end(), {"--key", "3", "i", "--key", "4", "i", "--key", "5", "i", "--key",
                                   "10", "i", "--key", "17", "i", "--key", "30", "i"});
    const auto [plain, plain_dump] = dumped(battle);
    const auto [read, read_dump] = dumped(reading);
    ASSERT_EQ(read.code, 0) << read.err;
    EXPECT_TRUE(read.says(kOpened)) << read.out;
    EXPECT_TRUE(read.says(kClosed)) << read.out;
    EXPECT_EQ(read.tick_and_hash(), plain.tick_and_hash());
    ASSERT_FALSE(plain_dump.empty());
    EXPECT_TRUE(read_dump == plain_dump) << "the dump says he read a panel";
}

TEST(InfoPanelGame, OverNothingWithInspectArmedThePlainKeyDoesNothing) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // He looks at the sky behind him.
    const std::vector<std::string> sky{"--look", "1", "900", "-300", "--inspect"};
    std::vector<std::string> keyed = sky;
    keyed.insert(keyed.end(), {"--key", "4", "i"});
    const Ran plain = play(8, sky);
    const Ran pressed = play(8, keyed);
    ASSERT_EQ(pressed.code, 0) << pressed.err;
    EXPECT_EQ(pressed.tick_and_hash(), plain.tick_and_hash()) << "the battle froze";
    EXPECT_TRUE(pressed.ppm == plain.ppm);
    EXPECT_FALSE(pressed.says("info")) << pressed.out;
    EXPECT_FALSE(pressed.says("inspect:")) << pressed.out;
}

TEST(InfoPanelGame, CtrlIFreezesTheBattleClosesThePanelAndTheFrozenEyeOpensNone) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran ran = play(9, at_assault({"--inspect", "--key", "3", "i", "--key", "5", "ctrl+i",
                                        "--key", "6", "i", "--key", "8", "ctrl+i"}));
    ASSERT_EQ(ran.code, 0) << ran.err;
    EXPECT_TRUE(ran.says("inspect: the battle is frozen at tick 4")) << ran.out;
    EXPECT_TRUE(ran.says("inspect: back in the battle at tick 4")) << ran.out;
    EXPECT_NE(ran.tick_and_hash().find("tick 6,"), std::string::npos) << ran.out;
    const std::size_t first = ran.out.find(kOpened);
    ASSERT_NE(first, std::string::npos) << ran.out;
    EXPECT_EQ(ran.out.find(kOpened, first + 1), std::string::npos) << "a frozen eye picks nothing";
    EXPECT_TRUE(ran.says(kClosed)) << ran.out;
}

// ---------------------------------------------------------------------------------- the teaching

TEST(InfoPanelTeaching, TheHelpAndTheTemplateNameBothKeysInOnePlace) {
    std::ostringstream out;
    std::ostringstream err;
    const std::array<std::string_view, 1> args{"--help"};
    ASSERT_EQ(app::run_game_cli(args, out, err), 0);
    for (const std::string& text : {out.str(), app::scenario_template()}) {
        const std::size_t info = text.find("  i       info");
        const std::size_t inspect = text.find("  ctrl-i  inspect");
        ASSERT_NE(info, std::string::npos) << text.substr(0, 400);
        ASSERT_NE(inspect, std::string::npos);
        EXPECT_EQ(std::count(text.begin() + static_cast<std::ptrdiff_t>(info),
                             text.begin() + static_cast<std::ptrdiff_t>(inspect), '\n'),
                  1)
            << "one line each, side by side";
    }
}

} // namespace

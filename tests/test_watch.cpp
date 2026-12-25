// G98: WATCH THEM FIGHT. `--watch` plays `[script.alien]` and `[script.human]` against each other,
// nobody commands, the hands only fly a camera, and the watcher is hidden from nothing.
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/game.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/watch.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"

namespace {

using namespace protekt;
using app::load_scenario_data;

// Six tanks and a recycler a side. The alien side sends one scout-tank at the nearest human; the
// human side sends all six at the alien base itself. A one-sided fight, so it is DECIDED: this
// proves the watch reaches a conclusion on its own, not that the scripts are balanced.
const std::string kRoster = R"([[group]]
kind = "tank"
count = 6
dx = 6
dy = 0

[[group]]
kind = "recycler"
count = 1
dx = 0
dy = 0

)";

const std::string kAlien = R"([script.alien]
[[script.alien.waves]]
name  = "scout"
to    = "human"
units = ["tank"]
at    = 30

)";

const std::string kHuman = R"([script.human]
[script.human.points.of.alien]
yard = [0, 0]
[[script.human.waves]]
name  = "assault"
to    = "yard"
units = ["tank", "tank", "tank", "tank", "tank", "tank"]
at    = 30

)";

constexpr std::uint64_t kSeed = 42;

sim::ScenarioData both_data() {
    auto parse = load_scenario_data(kRoster + kAlien + kHuman);
    EXPECT_TRUE(parse.ok) << parse.error;
    return parse.data;
}

/// What `run_game_cli` does to the data on its way to a battle, minus the window.
app::Watcher make_watcher(sim::ScenarioData data = both_data()) {
    sim::choose_watch_scripts(data);
    const sim::Bases bases = sim::base_tiles(kSeed, data);
    EXPECT_TRUE(sim::resolve_points(data.script, bases, sim::kMapTiles, sim::kMapTiles).empty());
    EXPECT_TRUE(
        sim::resolve_points(data.player_script, bases, sim::kMapTiles, sim::kMapTiles).empty());
    app::WatchSetup setup;
    setup.seed = kSeed;
    setup.bases = bases;
    return app::Watcher{sim::Sim::create(sim::skirmish(kSeed, data)), data.player_script,
                        data.script, setup};
}

constexpr std::uint32_t kTicksCap = 20000;

TEST(Watch, BothScriptsRunWithNoInputAndTheBattleReachesAConclusion) {
    app::Watcher watcher = make_watcher();
    while (!watcher.over() && watcher.tick() < kTicksCap) {
        (void)watcher.advance(30);
    }
    ASSERT_TRUE(watcher.over()) << "no conclusion by tick " << watcher.tick() << ": "
                                << watcher.status_line();
    EXPECT_FALSE(watcher.conclusion().empty());
    // Both commanders gave orders: the log holds commands for units of BOTH sides, and not one
    // came from a hand (there was no hand).
    bool player_ordered = false;
    bool enemy_ordered = false;
    for (const sim::Command& command : watcher.world().command_log()) {
        const sim::Unit* unit = watcher.world().find(command.order.unit);
        ASSERT_NE(unit, nullptr);
        (unit->side == sim::Side::Player ? player_ordered : enemy_ordered) = true;
    }
    EXPECT_TRUE(player_ordered) << "the [script.human] side never gave an order";
    EXPECT_TRUE(enemy_ordered) << "the [script.alien] side never gave an order";
    // And it is frozen once over.
    const sim::Tick at = watcher.tick();
    EXPECT_EQ(watcher.advance(100), 0U);
    EXPECT_EQ(watcher.tick(), at);
}

TEST(Watch, ADrawnBattleIsTheBattlePlayedWhateverTheFramePace) {
    // The same two scripts, stepped one tick a frame, seven a frame, and by hand with no Watcher at
    // all: one hash. What is stepped is per TICK, never per frame.
    constexpr sim::Tick kTicks = 450;
    app::Watcher slow = make_watcher();
    slow.run_to(kTicks);
    while (slow.tick() < kTicks) {
        (void)slow.advance(1);
    }
    app::Watcher quick = make_watcher();
    quick.run_to(kTicks);
    while (quick.tick() < kTicks) {
        (void)quick.advance(8);
    }
    ASSERT_EQ(slow.tick(), kTicks);
    ASSERT_EQ(quick.tick(), kTicks);
    EXPECT_EQ(slow.state_hash(), quick.state_hash());

    sim::ScenarioData data = both_data();
    sim::choose_watch_scripts(data);
    const sim::Bases bases = sim::base_tiles(kSeed, data);
    (void)sim::resolve_points(data.script, bases, sim::kMapTiles, sim::kMapTiles);
    (void)sim::resolve_points(data.player_script, bases, sim::kMapTiles, sim::kMapTiles);
    sim::Sim bare = sim::Sim::create(sim::skirmish(kSeed, data));
    ai::ScriptedCommander player;
    ai::ScriptedCommander enemy;
    player.set_script(data.player_script, sim::observe(bare, sim::Side::Player));
    enemy.set_script(data.script, sim::observe(bare, sim::Side::Enemy));
    std::vector<sim::Order> orders;
    while (bare.tick() < kTicks) {
        orders.clear();
        player.think(sim::observe(bare, sim::Side::Player), orders);
        enemy.think(sim::observe(bare, sim::Side::Enemy), orders);
        for (const sim::Order& order : orders) {
            bare.enqueue(order);
        }
        bare.step();
    }
    EXPECT_EQ(bare.state_hash(), slow.state_hash());
}

TEST(Watch, TheHandsFlyTheCameraAndReachNothingElse) {
    constexpr sim::Tick kTicks = 450;
    app::Watcher still = make_watcher();
    app::Watcher flown = make_watcher();
    const game::Camera start = flown.camera();
    while (still.tick() < kTicks) {
        (void)still.advance(10);
        input::InputFrame hands{};
        hands.keys.push_back(input::KeyEvent{input::kKeyW, true, false});
        hands.keys.push_back(input::KeyEvent{input::kKey1, true, false});
        hands.keys.push_back(input::KeyEvent{input::kKeyG, true, false});
        hands.clicks.push_back(input::Click{100, 100, input::MouseButton::Left, true});
        hands.mouse_dx = 5.0F;
        EXPECT_TRUE(flown.frame(hands, game::Extent{64, 36}, 0.1F));
        (void)flown.advance(10);
    }
    EXPECT_EQ(flown.state_hash(), still.state_hash());
    EXPECT_TRUE(flown.world().command_log().size() == still.world().command_log().size());
    EXPECT_NE(flown.camera().x, start.x) << "W flew nothing";
    EXPECT_NE(flown.camera().yaw, start.yaw);
}

TEST(Watch, EscapeAndCtrlQLeaveAndNothingElseDoes) {
    app::Watcher watcher = make_watcher();
    input::InputFrame stay{};
    stay.keys.push_back(input::KeyEvent{input::kKeyQ, true, false});
    stay.keys.push_back(input::KeyEvent{input::kKeyF12, true, false});
    EXPECT_TRUE(watcher.frame(stay, game::Extent{64, 36}, 0.01F));
    input::InputFrame escape{};
    escape.keys.push_back(input::KeyEvent{input::kKeyEscape, true, false});
    EXPECT_FALSE(watcher.frame(escape, game::Extent{64, 36}, 0.01F));
    input::InputFrame ctrl_q{};
    ctrl_q.keys.push_back(input::KeyEvent{input::kKeyQ, true, false, true});
    EXPECT_FALSE(watcher.frame(ctrl_q, game::Extent{64, 36}, 0.01F));
}

TEST(Watch, TheWatcherHasNoFogWhileEachSideKeepsItsOwn) {
    // The knowledge model ON: at tick 0 neither commander sees the other's units. The picture is
    // the same one with the model off, vertex for vertex: nothing the model hides is hidden from
    // the watcher.
    sim::ScenarioData fogged = both_data();
    fogged.sight = true;
    app::Watcher with = make_watcher(fogged);
    app::Watcher without = make_watcher();
    const sim::Observation player = sim::observe(with.world(), sim::Side::Player);
    ASSERT_TRUE(player.fog);
    ASSERT_FALSE(player.sightings.empty());
    for (const sim::Sighting& sighting : player.sightings) {
        EXPECT_EQ(sighting.sight, sim::Sight::Unseen);
    }
    EXPECT_TRUE(sim::known_enemies(player).empty()) << "the commander must not know them";
    const game::Scene b = without.scene();
    const game::Scene a = with.scene();
    const game::Scene c = without.scene();
    EXPECT_EQ(with.world().units().size(), without.world().units().size());
    EXPECT_EQ(with.world().state_hash(), without.world().state_hash());
    EXPECT_EQ(with.world().scraps().size(), without.world().scraps().size());
    EXPECT_EQ(b.vertices.size(), c.vertices.size()) << "a scene must not depend on its history";
    EXPECT_EQ(a.vertices.size(), b.vertices.size());
    // THE CONTROL: the same world drawn the way a player's side sees it (no `see_all`) really does
    // lose units to the fog -- so the equality above is the observer's doing, not a quiet scene.
    game::SceneOptions as_a_player;
    as_a_player.seed = kSeed;
    as_a_player.camera = with.camera();
    as_a_player.radius_tiles = 64;
    as_a_player.viewer_side = sim::Side::Player;
    const std::size_t hidden = game::build_scene(with.world(), as_a_player, {}).vertices.size();
    as_a_player.see_all = true;
    const std::size_t shown = game::build_scene(with.world(), as_a_player, {}).vertices.size();
    EXPECT_LT(hidden, shown) << "fog hid nothing, so this test proves nothing";
    // Seen from over the line between the bases, with both sides in view: both are drawn.
    EXPECT_GT(with.alive(sim::Side::Enemy), 0U);
    EXPECT_GT(with.alive(sim::Side::Player), 0U);
}

// G157: THE WATCHER'S MAP. The quads of one side's dots, counted by the ink the map draws them in:
// green for the Player side's assets, the radar's red for the Enemy side's.
struct Dots {
    std::size_t own{};
    std::size_t hostile{};
};

Dots dots_of(const game::Scene& scene) {
    constexpr std::array<float, 3> kGreen{0.30F, 0.85F, 0.35F}; // `append_world_map`'s kOwn
    constexpr std::array<float, 3> kRed{1.0F, 0.30F, 0.25F};    // the radar's Hostile
    Dots dots;
    for (const game::SceneVertex& vertex : scene.vertices) {
        dots.own += vertex.colour == kGreen ? 1U : 0U;
        dots.hostile += vertex.colour == kRed ? 1U : 0U;
    }
    constexpr std::size_t kVerticesPerDot = 6;
    return Dots{dots.own / kVerticesPerDot, dots.hostile / kVerticesPerDot};
}

TEST(Watch, TheMapShowsEveryLivingUnitOfBothSidesInItsOwnColour) {
    for (const bool sight : {true, false}) {
        sim::ScenarioData data = both_data();
        data.sight = sight;
        app::Watcher watcher = make_watcher(data);
        // Tick 20: nobody has marched yet (the waves go at 30), so nobody has a velocity. Tick 200:
        // between two sweeps, when the radar shows no still hostile at all. An observer has no
        // radar, so neither the knowledge nor the sweep may take a unit off his map.
        for (const std::uint32_t tick : {20U, 200U}) {
            (void)watcher.advance(tick - static_cast<std::uint32_t>(watcher.tick()));
            ASSERT_GT(watcher.alive(sim::Side::Player), 0U);
            ASSERT_GT(watcher.alive(sim::Side::Enemy), 0U);
            const Dots dots = dots_of(watcher.scene());
            EXPECT_EQ(dots.own, watcher.alive(sim::Side::Player)) << "fog " << sight << " " << tick;
            EXPECT_EQ(dots.hostile, watcher.alive(sim::Side::Enemy))
                << "fog " << sight << " " << tick;
        }
        // THE CONTROL: the same map drawn for the Player SIDE has its own dots and not one of the
        // enemy's -- each side still sees only its own data.
        game::SceneOptions played;
        played.seed = kSeed;
        played.camera = watcher.camera();
        played.show_world_map = true;
        played.show_ship_gauge = false; // it draws a full hull in the same green
        played.viewer_side = sim::Side::Player;
        const Dots side = dots_of(game::build_scene(watcher.world(), played, {}));
        EXPECT_EQ(side.own, watcher.alive(sim::Side::Player)) << "fog " << sight;
        EXPECT_EQ(side.hostile, 0U) << "a side's map gave away a unit its radars do not reach";
    }
}

TEST(Watch, AFileThatCannotBeWatchedIsRefusedNamingTheMissingSection) {
    const auto refusal = [](const std::string& text) {
        const auto parse = load_scenario_data(text);
        EXPECT_TRUE(parse.ok) << parse.error;
        return sim::watch_refusal(parse.data);
    };
    EXPECT_EQ(refusal(kRoster + kAlien + kHuman), "");
    const std::string no_human = refusal(kRoster + kAlien);
    EXPECT_NE(no_human.find("[script.human]"), std::string::npos) << no_human;
    EXPECT_EQ(no_human.find("[script.alien]"), std::string::npos) << no_human;
    const std::string no_alien = refusal(kRoster + kHuman);
    EXPECT_NE(no_alien.find("[script.alien]"), std::string::npos) << no_alien;
    EXPECT_EQ(no_alien.find("[script.human]"), std::string::npos) << no_alien;
    const std::string neither = refusal(kRoster);
    EXPECT_NE(neither.find("[script.alien]"), std::string::npos) << neither;
    EXPECT_NE(neither.find("[script.human]"), std::string::npos) << neither;
    const std::string plain = refusal(kRoster
                                      + "[script]\n\n[[script.waves]]\nname = \"a\"\nto = "
                                        "\"human\"\nunits = [\"tank\"]\nat = 30\n");
    EXPECT_NE(plain.find("[script]"), std::string::npos) << plain;
    EXPECT_NE(plain.find("[script.alien]"), std::string::npos) << plain;
}

class WatchCli : public ::testing::Test {
protected:
    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    std::string write(const std::string& text) {
        path_ = (std::filesystem::temp_directory_path() / "protekt_watch_g98.toml").string();
        std::ofstream(path_) << text;
        return path_;
    }
    int run(std::vector<std::string> args, std::string& out, std::string& err) {
        std::vector<std::string_view> views(args.begin(), args.end());
        std::ostringstream o;
        std::ostringstream e;
        const int code = app::run_game_cli(views, o, e);
        out = o.str();
        err = e.str();
        return code;
    }
    std::string path_;
};

TEST_F(WatchCli, WithoutBothScriptsItIsAnErrorNamingWhichIsMissing) {
    std::string out;
    std::string err;
    const std::string only_alien = write(kRoster + kAlien);
    EXPECT_EQ(run({"--headless", "--frames", "1", "--watch", "--scenario", only_alien}, out, err),
              2);
    EXPECT_NE(err.find("[script.human]"), std::string::npos) << err;
    EXPECT_EQ(err.find("[script.alien] "), std::string::npos) << err;
    EXPECT_EQ(run({"--headless", "--frames", "1", "--watch"}, out, err), 2);
    EXPECT_NE(err.find("--scenario"), std::string::npos) << err;
}

#if !defined(__SANITIZE_THREAD__)
TEST_F(WatchCli, BothScriptsRunHeadlessToAConclusionWithNobodyAtTheKeys) {
    std::string out;
    std::string err;
    const std::string both = write(kRoster + kAlien + kHuman);
    EXPECT_EQ(
        run({"--headless", "--no-sound", "--seed", "42", "--frames", "2000", "--ticks-per-frame",
             "30", "--width", "64", "--height", "36", "--watch", "--scenario", both},
            out, err),
        0)
        << err;
    EXPECT_NE(out.find("protekt-game: watch: the "), std::string::npos) << out;
    EXPECT_NE(out.find(" side wins at tick "), std::string::npos) << out;
}
#endif

} // namespace

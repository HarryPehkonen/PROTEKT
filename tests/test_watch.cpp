// G98: WATCH THEM FIGHT. `--watch` plays `[script.alien]` and `[script.human]` against each other,
// nobody commands, the hands only fly a camera, and the watcher is hidden from nothing.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "protekt/app/game.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/script_reload.hpp"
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
/// A seed on which the two scripts below fight to a finish: the humans win at tick 1316. Most seeds
/// end in a standoff (five of eight tried), each script having the one wave. It was 42 until G185:
/// there the human wave now falls to an alien recycler left with 12 hit points.
constexpr std::uint64_t kDecidedSeed = 2;

sim::ScenarioData both_data() {
    auto parse = load_scenario_data(kRoster + kAlien + kHuman);
    EXPECT_TRUE(parse.ok) << parse.error;
    return parse.data;
}

/// What `run_game_cli` does to the data on its way to a battle, minus the window.
app::Watcher make_watcher(sim::ScenarioData data = both_data(), std::uint64_t seed = kSeed) {
    sim::choose_watch_scripts(data);
    const sim::Bases bases = sim::base_tiles(seed, data);
    EXPECT_TRUE(sim::resolve_points(data.script, bases, sim::kMapTiles, sim::kMapTiles).empty());
    EXPECT_TRUE(
        sim::resolve_points(data.player_script, bases, sim::kMapTiles, sim::kMapTiles).empty());
    app::WatchSetup setup;
    setup.seed = seed;
    setup.bases = bases;
    return app::Watcher{sim::Sim::create(sim::skirmish(seed, data)), data.player_script,
                        data.script, setup};
}

constexpr std::uint32_t kTicksCap = 20000;

TEST(Watch, BothScriptsRunWithNoInputAndTheBattleReachesAConclusion) {
    app::Watcher watcher = make_watcher(both_data(), kDecidedSeed);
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

// G158: EDIT THE PLAN WHILE WATCHING. One file, two commanders: a save re-arms both, or neither.

/// Both sides wait: their one wave each is a long way off, so nothing moves until a new plan does.
const std::string kWaiting = kRoster + R"([script.human]
[script.human.points.of.alien]
yard = [0, 0]
[[script.human.waves]]
name  = "later"
to    = "yard"
units = ["tank", "tank"]
at    = 90000

[script.alien]
[script.alien.points.of.human]
yard = [0, 0]
[[script.alien.waves]]
name  = "later"
to    = "yard"
units = ["tank", "tank"]
at    = 90000

)";

/// One side's new plan: a wave at once, a hold, and an economy that deploys the recycler. (The
/// wave wants one tank: the other the old plan held back is free to go to the hold.)
std::string new_plan(const std::string& side) {
    const std::string s = "script." + side;
    const std::string other = side == "human" ? "alien" : "human";
    return "[" + s + ".points.of." + side + "]\npost = [0, 0]\ndock = [-8, 4]\n\n[" + s
           + ".points.of." + other + "]\nyard = [0, 0]\n\n[" + s
           + ".economy]\ndeploy = \"dock\"\n\n[[" + s
           + ".holds]]\nat = \"post\"\nunits = [\"tank\"]\n\n[[" + s
           + ".waves]]\nname = \"now\"\nto = \"yard\"\nunits = [\"tank\"]\nat = 0\n\n";
}

/// What one side's commander has ordered so far.
struct Given {
    std::size_t deploys{}; ///< the economy: to its own dock
    std::size_t to_yard{}; ///< the wave: a GuardAt on the other side's base
    std::size_t at_post{}; ///< the hold: a GuardAt round its own
    std::size_t all{};
};

class WatchReload : public ::testing::Test {
protected:
    static constexpr sim::Tick kSaved = 100; ///< mid-battle, and not on a poll
    static constexpr sim::Tick kLater = 240;

    void SetUp() override {
        dir_ = std::filesystem::path(::testing::TempDir())
               / (std::string("protekt_g158_")
                  + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(dir_);
        std::filesystem::create_directories(dir_);
        file_ = dir_ / "plan.toml";
        save(kWaiting);
    }
    void TearDown() override { std::filesystem::remove_all(dir_); }

    void save(const std::string& text) {
        std::ofstream(file_, std::ios::binary | std::ios::trunc) << text;
        // A stamp of its own whatever the file system's clock can tell apart.
        std::filesystem::last_write_time(file_, std::filesystem::file_time_type::clock::now()
                                                    + std::chrono::seconds(++saves_));
    }
    static app::Watcher opened(const std::string& opening = kWaiting) {
        const auto parse = load_scenario_data(opening);
        EXPECT_TRUE(parse.ok) << parse.error;
        return make_watcher(parse.data);
    }
    void arm(app::Watcher& watcher, const std::string& opening = kWaiting) {
        save(opening);
        watcher.watch_script(file_.string(), opening, "", out_, err_);
    }
    static void run_until(app::Watcher& watcher, sim::Tick tick) {
        (void)watcher.advance(static_cast<std::uint32_t>(tick - watcher.tick()));
    }
    static Given given(const app::Watcher& watcher, sim::Side side) {
        const auto parse = load_scenario_data(kWaiting);
        const sim::Bases bases = sim::base_tiles(kSeed, parse.data); // humans first
        const auto& own = bases.at(side == sim::Side::Player ? 0 : 1);
        const auto& other = bases.at(side == sim::Side::Player ? 1 : 0);
        Given count;
        for (const sim::Command& command : watcher.world().command_log()) {
            if (watcher.world().find(command.order.unit)->side != side) {
                continue;
            }
            ++count.all;
            if (const auto* site = std::get_if<sim::orders::Deploy>(&command.order.payload)) {
                // At ITS OWN base's dock: the two plans mirror each other, so the other side's
                // script on this side would send as many orders of each kind.
                count.deploys += site->tile_x == own.x - 8 && site->tile_y == own.y + 4 ? 1U : 0U;
            }
            if (const auto* guard = std::get_if<sim::orders::GuardAt>(&command.order.payload)) {
                const auto on = [&](const auto& base) {
                    return guard->x == sim::Fixed::from_int(base.x)
                           && guard->y == sim::Fixed::from_int(base.y);
                };
                count.to_yard += on(other) ? 1U : 0U;
                count.at_post += on(own) ? 1U : 0U;
            }
        }
        return count;
    }
    /// The battle nobody edits, to compare with: hash at `kLater`.
    static std::uint64_t untouched_hash() {
        app::Watcher still = opened();
        run_until(still, kLater);
        return still.state_hash();
    }
    /// Saves `text` at `kSaved` and proves the battle goes on as if nobody had, saying `why`.
    void refused(const std::string& text, const std::string& why) {
        app::Watcher watcher = opened();
        arm(watcher);
        run_until(watcher, kSaved);
        save(text);
        run_until(watcher, kLater);
        EXPECT_EQ(watcher.reloads(), 0U);
        EXPECT_EQ(watcher.state_hash(), untouched_hash()) << "a commander was changed";
        EXPECT_NE(err_.str().find(why), std::string::npos) << err_.str();
        EXPECT_NE(err_.str().find("stays live"), std::string::npos) << err_.str();
        EXPECT_EQ(err_.str().find("refused"), err_.str().rfind("refused")) << "said once";
    }

    std::filesystem::path dir_;
    std::filesystem::path file_;
    std::ostringstream out_;
    std::ostringstream err_;
    int saves_{0};
};

TEST_F(WatchReload, AChangedFileGivesBothCommandersTheirNewPlan) {
    app::Watcher watcher = opened();
    arm(watcher);
    run_until(watcher, kSaved);
    for (const sim::Side side : {sim::Side::Player, sim::Side::Enemy}) {
        const Given before = given(watcher, side);
        ASSERT_EQ(before.deploys + before.to_yard + before.at_post, 0U);
    }
    save(kRoster + new_plan("human") + new_plan("alien"));
    run_until(watcher, kLater);
    EXPECT_EQ(watcher.reloads(), 1U) << err_.str();
    EXPECT_EQ(err_.str(), "");
    EXPECT_NE(out_.str().find("is version 2 from tick 120"), std::string::npos) << out_.str();
    for (const sim::Side side : {sim::Side::Player, sim::Side::Enemy}) {
        const Given after = given(watcher, side);
        const std::string whose = side == sim::Side::Player ? "human" : "alien";
        EXPECT_GE(after.deploys, 1U) << whose << ": economy";
        EXPECT_EQ(after.to_yard, 1U) << whose << ": wave";
        EXPECT_EQ(after.at_post, 1U) << whose << ": hold";
    }
}

TEST_F(WatchReload, AFileThatDoesNotParseChangesNeitherSideAndSaysWhyOnTheNoticeLine) {
    // The humans' half is a good new plan; the aliens' has a key no wave has. Nothing is taken.
    const std::string broken = kRoster + new_plan("human") + new_plan("alien") + "sped = 3\n";
    const std::string message = load_scenario_data(broken).error;
    ASSERT_NE(message.find("line "), std::string::npos);
    refused(broken, message);

    app::Watcher watcher = opened();
    arm(watcher);
    run_until(watcher, kSaved);
    EXPECT_EQ(watcher.notice(), watcher.status_line());
    save(broken);
    run_until(watcher, 130);
    std::string shown = watcher.notice();
    std::replace(shown.begin(), shown.end(), '\n', ' '); // however many rows it took
    std::string capitals = message;
    std::transform(capitals.begin(), capitals.end(), capitals.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    EXPECT_NE(shown.find(capitals), std::string::npos) << shown;
    EXPECT_NE(shown.find(watcher.status_line()), std::string::npos) << shown;
    // And it is on the screen, not only in the string: the notice's yellow is worn by
    // nothing else in a watch.
    constexpr std::array<float, 3> kNoticeInk{1.0F, 0.85F, 0.10F};
    const auto yellow = [&](const game::Scene& scene) {
        return std::count_if(scene.vertices.begin(), scene.vertices.end(),
                             [&](const game::SceneVertex& v) { return v.colour == kNoticeInk; });
    };
    const auto refusal_ink = yellow(watcher.scene());
    const auto status_ink = yellow(opened().scene());
    EXPECT_GT(status_ink, 0) << "the status line is drawn";
    EXPECT_GT(refusal_ink, status_ink * 2) << "and the refusal under it";
    // It leaves the line in time, and a mended file is taken as if the broken one never was.
    save(kRoster + new_plan("human") + new_plan("alien"));
    run_until(watcher, 151); // the look at tick 150
    EXPECT_EQ(watcher.reloads(), 1U) << err_.str();
    run_until(watcher, 900);
    EXPECT_EQ(watcher.notice(), watcher.status_line());
}

/// A point of `side`'s on a tile nothing may enter, and the refusal it earns.
struct BadPoint {
    std::string table{};
    std::string why{};
};
BadPoint bad_point(const std::string& side) {
    int x = 0;
    while (x < sim::kMapTiles && sim::tile_passable(kSeed, x, 100)) {
        ++x;
    }
    const std::string at = std::to_string(x) + ", 100";
    return BadPoint{"[script." + side + ".points]\nnowhere = [" + at + "]\n",
                    "script point 'nowhere' (" + at + ") is on ground no unit may enter"};
}

TEST_F(WatchReload, APointOffTheGroundOnEitherSideChangesNeither) {
    for (const std::string side : {"alien", "human"}) {
        err_.str("");
        const BadPoint bad = bad_point(side);
        refused(kRoster + new_plan("human") + new_plan("alien") + bad.table,
                side + " side: " + bad.why);
    }
}

TEST_F(WatchReload, AFileWithOneSidesPlanGoneChangesNeither) {
    refused(kRoster + new_plan("human"), "missing [script.alien]");
    err_.str("");
    refused(kRoster + new_plan("alien"), "missing [script.human]");
}

TEST_F(WatchReload, EachSideMayFollowItsOwnSentWaveAndNotTheOthers) {
    // The humans have sent "scouts" and the aliens "raiders" by the time he saves.
    const auto opening = [](const std::string& side, const std::string& wave) {
        const std::string s = "script." + side;
        return "[" + s + ".points.of." + side + "]\nout = [0, 0]\n[[" + s + ".waves]]\nname = \""
               + wave + "\"\nto = \"out\"\nunits = [\"tank\"]\nat = 0\n\n[[" + s
               + ".waves]]\nname = \"spare\"\nto = \"out\"\nunits = [\"tank\"]\nat = 90000\n\n";
    };
    const auto next = [](const std::string& side, const std::string& after) {
        const std::string s = "script." + side;
        return "[" + s + ".points.of." + side + "]\nout = [0, 0]\n[[" + s
               + ".waves]]\nname = \"second\"\nto = \"out\"\nunits = [\"tank\"]\nafter = \"" + after
               + "\"\ndelay = 30\n\n";
    };
    const std::string first = kRoster + opening("human", "scouts") + opening("alien", "raiders");
    {
        app::Watcher watcher = opened(first);
        arm(watcher, first);
        run_until(watcher, kSaved);
        save(kRoster + next("human", "scouts") + next("alien", "raiders"));
        run_until(watcher, kLater);
        EXPECT_EQ(watcher.reloads(), 1U) << err_.str();
    }
    for (const bool human_wrong : {true, false}) {
        err_.str("");
        app::Watcher watcher = opened(first);
        arm(watcher, first);
        run_until(watcher, kSaved);
        save(kRoster + next("human", human_wrong ? "raiders" : "scouts")
             + next("alien", human_wrong ? "raiders" : "scouts"));
        run_until(watcher, kLater);
        EXPECT_EQ(watcher.reloads(), 0U);
        EXPECT_NE(err_.str().find("comes 'after'"), std::string::npos) << err_.str();
    }
}

TEST_F(WatchReload, AReloadDoesNotMoveTheSun) {
    const sim::ScenarioData data = load_scenario_data(kWaiting).data;
    app::WatchSetup setup;
    setup.seed = kSeed;
    setup.time_of_day = game::TimeOfDay::Dusk; // `--time-of-day`, or the map's
    setup.climate = game::Climate::Sand;
    setup.bases = sim::base_tiles(kSeed, data);
    sim::ScenarioData live = data;
    sim::choose_watch_scripts(live);
    for (sim::Script* script : {&live.script, &live.player_script}) {
        ASSERT_EQ(sim::resolve_points(*script, setup.bases, sim::kMapTiles, sim::kMapTiles), "");
    }
    app::Watcher watcher{sim::Sim::create(sim::skirmish(kSeed, live)), live.player_script,
                         live.script, setup};
    watcher.watch_script(file_.string(), kWaiting, "", out_, err_);
    run_until(watcher, kSaved);
    const std::optional<game::SceneLight> before = watcher.scene().light;
    save(kRoster + new_plan("human") + new_plan("alien"));
    run_until(watcher, kLater);
    ASSERT_EQ(watcher.reloads(), 1U) << err_.str();
    const std::optional<game::SceneLight> after = watcher.scene().light;
    if (!before.has_value() || !after.has_value()) {
        FAIL() << "a watch's scene has a light";
    }
    EXPECT_EQ(after->sun_direction, before->sun_direction);
    EXPECT_EQ(after->sun_colour, before->sun_colour);
    EXPECT_EQ(after->ambient, before->ambient);
    app::WatchSetup noon = setup;
    noon.time_of_day = game::TimeOfDay::Noon;
    app::Watcher other{sim::Sim::create(sim::skirmish(kSeed, live)), live.player_script,
                       live.script, noon};
    const std::optional<game::SceneLight> other_light = other.scene().light;
    if (!other_light.has_value()) {
        FAIL() << "a watch's scene has a light";
    }
    EXPECT_NE(other_light->sun_direction, before->sun_direction) << "the control";
}

TEST_F(WatchReload, TheChairsOwnReloadStillReadsOnlyTheSideItPlaysAgainst) {
    // G97: playing human, `[script.human]` is not his plan to run, so a point of it that is off the
    // ground is nobody's trouble: the enemy still takes `[script.alien]`. A watch would refuse it.
    sim::ScenarioData data = load_scenario_data(kWaiting).data;
    ASSERT_EQ(sim::choose_script(data, false), "");
    const sim::Bases bases = sim::base_tiles(kSeed, data);
    ASSERT_EQ(sim::resolve_points(data.script, bases, sim::kMapTiles, sim::kMapTiles), "");
    const sim::Sim sim = sim::Sim::create(sim::skirmish(kSeed, data));
    const sim::Observation view = sim::observe(sim, sim::Side::Enemy);
    ai::ScriptedCommander enemy;
    enemy.set_script(data.script, view);
    app::ScriptWatch watch(file_.string(), kWaiting);
    watch.set_bases(bases);
    save(kRoster + new_plan("human") + new_plan("alien") + bad_point("human").table);
    EXPECT_TRUE(watch.poll(view, enemy, kSeed, sim::kMapTiles, sim::kMapTiles, out_, err_))
        << err_.str();
    const auto plan = enemy.plan(view);
    ASSERT_EQ(plan.waves.size(), 1U);
    EXPECT_EQ(plan.waves.front().name, "now");
    EXPECT_EQ(plan.holds.size(), 1U);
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
    EXPECT_EQ(run({"--headless", "--no-sound", "--seed", std::to_string(kDecidedSeed), "--frames",
                   "2000", "--ticks-per-frame", "30", "--width", "64", "--height", "36", "--watch",
                   "--scenario", both},
                  out, err),
              0)
        << err;
    EXPECT_NE(out.find("protekt-game: watch: the "), std::string::npos) << out;
    EXPECT_NE(out.find(" side wins at tick "), std::string::npos) << out;
}

TEST_F(WatchCli, WatchScriptIsTakenBesideWatchAndAFileNobodyEditsIsTheSameBattle) {
    std::string out;
    std::string err;
    const std::string both = write(kRoster + kAlien + kHuman);
    std::vector<std::string> args{"--headless", "--no-sound",
                                  "--seed",     "42",
                                  "--frames",   "10",
                                  "--width",    "64",
                                  "--height",   "36",
                                  "--watch",    "--scenario",
                                  both,         "--ticks-per-frame",
                                  "30",         "--capture",
                                  both + ".ppm"};
    ASSERT_EQ(run(args, out, err), 0) << err;
    const std::string plain = out.substr(out.find(", tick "));
    args.emplace_back("--watch-script");
    ASSERT_EQ(run(args, out, err), 0) << err;
    EXPECT_EQ(out.substr(out.find(", tick ")), plain);
    std::filesystem::remove(both + ".ppm");
}
#endif

} // namespace

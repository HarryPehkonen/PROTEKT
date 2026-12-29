// G149: `protekt-game --load FILE` -- a dump is loaded IN THE GAME: its command log is replayed to
// its own tick by the same replay `protekt-sim --dump` runs, and play goes on from there. A save by
// another build, or one whose hash this build does not reach, WARNS and plays; the simulator and
// `replay_dump` are as strict as they were.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protekt/app/cli.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/load.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/version.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using namespace protekt;

constexpr std::string_view kNotTheBattle
    = "this save was written by another build; the battle you get is not the battle that was saved";

struct Ran {
    int code{};
    std::string out;
    std::string err;
    [[nodiscard]] bool said(std::string_view text) const {
        return out.find(text) != std::string::npos;
    }
    [[nodiscard]] bool warned(std::string_view text) const {
        return err.find(text) != std::string::npos;
    }
};

fs::path fresh_dir() {
    static int counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path()
                   / ("protekt-g149-" + std::to_string(stamp) + "-" + std::to_string(++counter));
    fs::create_directories(dir);
    return dir;
}

std::string slurp(const fs::path& path) {
    std::string text;
    EXPECT_TRUE(app::read_file(path, text)) << path;
    return text;
}

Ran game(std::uint32_t frames, const std::vector<std::string>& extra) {
    std::vector<std::string> words{"--headless", "--no-sound", "--width",  "32",
                                   "--height",   "24",         "--frames", std::to_string(frames)};
    words.insert(words.end(), extra.begin(), extra.end());
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    Ran ran;
    ran.code = app::run_game_cli(args, out, err);
    ran.out = out.str();
    ran.err = err.str();
    return ran;
}

/// The one dump a run wrote into `dir`.
fs::path dump_in(const fs::path& dir) {
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.path().extension() == ".txt") {
            return entry.path();
        }
    }
    ADD_FAILURE() << "no dump in " << dir;
    return {};
}

app::Dump parsed(const std::string& text) {
    std::string error;
    std::optional<app::Dump> dump = app::parse_dump(text, &error);
    EXPECT_TRUE(dump.has_value()) << error;
    return dump.value_or(app::Dump{});
}

/// A battle on a COPY of the Proving Ground, driven for `ticks` ticks and dumped -- and then the
/// map file DELETED, so every load below proves the dump needs no other file.
std::string saved_battle(std::uint32_t ticks, const std::vector<std::string>& extra = {}) {
    const fs::path dir = fresh_dir();
    const fs::path map = dir / "here.map";
    fs::copy_file(fs::path(PROTEKT_SOURCE_DIR) / "assets" / "maps" / "proving_ground.map", map);
    std::vector<std::string> words{
        "--mapfile", map.string(), "--autodrive", "--key", std::to_string(ticks + 1),
        "p",         "--dump-dir", dir.string()};
    words.insert(words.end(), extra.begin(), extra.end());
    const Ran ran = game(ticks + 1, words);
    EXPECT_EQ(ran.code, 0) << ran.err;
    std::string text = slurp(dump_in(dir));
    fs::remove_all(dir);
    return text;
}

/// `text` with the header line `key ...` replaced by `key value`.
std::string with_header(std::string text, const std::string& key, const std::string& value) {
    const std::size_t at = text.find("\n" + key + " ");
    EXPECT_NE(at, std::string::npos) << key;
    const std::size_t end = text.find('\n', at + 1);
    return text.replace(at + 1, end - at - 1, key + " " + value);
}

fs::path written(const std::string& text) {
    fs::path path = fresh_dir() / "save.txt";
    std::ofstream(path, std::ios::binary) << text;
    return path;
}

int simulator(const fs::path& dump, std::string* said = nullptr) {
    const std::string path = dump.string();
    const std::vector<std::string_view> args{"--dump", path};
    std::ostringstream out;
    std::ostringstream err;
    const int code = app::run_cli(args, out, err);
    if (said != nullptr) {
        *said = err.str();
    }
    return code;
}

/// Loads `save`, and presses P on the FIRST frame: the dump of the battle as the load left it.
app::Dump reloaded(const fs::path& save, Ran& ran) {
    const fs::path dir = fresh_dir();
    ran = game(1, {"--load", save.string(), "--key", "1", "p", "--dump-dir", dir.string()});
    EXPECT_EQ(ran.code, 0) << ran.err;
    return ran.code == 0 ? parsed(slurp(dump_in(dir))) : app::Dump{};
}

// ------------------------------------------------------------------------- the same build

TEST(LoadDump, ASaveByThisBuildReachesItsTickItsHashAndItsSeatWithNoWarning) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const std::string text = saved_battle(90);
    const app::Dump saved = parsed(text);
    ASSERT_EQ(saved.tick, 90U);
    Ran ran;
    const app::Dump back = reloaded(written(text), ran);
    EXPECT_EQ(back.tick, 90U);
    EXPECT_EQ(back.hash, saved.hash);
    EXPECT_EQ(back.state, saved.state) << app::first_difference(saved.state, back.state);
    EXPECT_EQ(back.driven, saved.driven) << "he starts in the unit the dump was driving";
    EXPECT_EQ(back.map.text, saved.map.text);
    EXPECT_EQ(back.map.path, saved.map.path);
    EXPECT_FALSE(ran.warned("WARNING")) << ran.err;
    EXPECT_TRUE(ran.said("replaying")) << ran.out;
    EXPECT_TRUE(ran.said("tick 90 of 90")) << ran.out;
    EXPECT_TRUE(ran.said("matches the save")) << ran.out;
}

// ------------------------------------------------------------------------- the warnings

TEST(LoadDump, ASaveByAnotherBuildWarnsNamingBothAndPlaysOn) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const fs::path save = written(with_header(saved_battle(30), "build", "0ldbu1d, clean"));
    Ran ran;
    const app::Dump back = reloaded(save, ran);
    EXPECT_EQ(back.tick, 30U);
    EXPECT_TRUE(ran.warned("WARNING")) << ran.err;
    EXPECT_TRUE(ran.warned("written by 0ldbu1d, clean, read by " + build_stamp())) << ran.err;
    EXPECT_TRUE(ran.warned(kNotTheBattle)) << ran.err;
}

TEST(LoadDump, ASaveOlderThanTheStampWarnsToo) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    std::string text = saved_battle(10);
    const std::size_t at = text.find("\nbuild ");
    ASSERT_NE(at, std::string::npos);
    text.erase(at, text.find('\n', at + 1) - at);
    const Ran ran = game(1, {"--load", written(text).string()});
    EXPECT_EQ(ran.code, 0) << ran.err;
    EXPECT_TRUE(ran.warned("written by an unstamped build, read by ")) << ran.err;
}

TEST(LoadDump, AHashThisBuildDoesNotReachWarnsWithBothAndPlaysOnWhileTheSimulatorStillExitsOne) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const std::string text = saved_battle(30);
    const std::uint64_t reached = parsed(text).hash;
    const fs::path save = written(with_header(text, "hash", "12345"));
    Ran ran;
    const app::Dump back = reloaded(save, ran);
    EXPECT_EQ(back.tick, 30U);
    EXPECT_EQ(back.hash, reached);
    EXPECT_TRUE(ran.warned("WARNING")) << ran.err;
    EXPECT_TRUE(ran.warned("hash " + std::to_string(reached))) << ran.err;
    EXPECT_TRUE(ran.warned("12345")) << ran.err;
    EXPECT_TRUE(ran.warned("is not the battle that was saved")) << ran.err;

    // THE STRICT SIDE: the same file is a hard failure for the simulator, as it always was.
    std::string said;
    EXPECT_EQ(simulator(save, &said), 1);
    EXPECT_NE(said.find("does NOT match"), std::string::npos) << said;
    EXPECT_EQ(simulator(written(text)), 0);
}

/// One of HIS dumps, from a build that could not stamp it: the case the flag is for.
TEST(LoadDump, HisOwnDumpFromAnEarlierBuildLoadsAndPlays) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const fs::path his = fs::path(PROTEKT_SOURCE_DIR) / "tests" / "data" / "g30"
                         / "protekt-dump-seed42-tick543.txt";
    EXPECT_EQ(simulator(his), 1) << "it replays exactly now: pick another dump for this test";
    const Ran ran = game(2, {"--load", his.string()});
    EXPECT_EQ(ran.code, 0) << ran.err;
    EXPECT_TRUE(ran.warned(kNotTheBattle)) << ran.err;
    EXPECT_TRUE(ran.warned("does not match the save's 10408791295697276027")) << ran.err;
    EXPECT_TRUE(ran.said("loaded at tick 543, driving unit 1 (tank)")) << ran.out;
}

// ------------------------------------------------------------------------- the seat

TEST(LoadDump, ADeadOrForeignSeatIsSwappedForOneThatCanBeDriven) {
    const sim::Sim battle = sim::Sim::create(sim::skirmish(42));
    const sim::UnitId seat = sim::seat_unit(battle, sim::Side::Player);
    sim::UnitId other{};
    sim::UnitId enemy{};
    for (const sim::Unit& unit : battle.units()) {
        if (unit.kind == sim::UnitKind::Tank && unit.id != seat) {
            (unit.side == sim::Side::Player ? other : enemy) = unit.id;
        }
    }
    ASSERT_TRUE(other.valid() && enemy.valid());
    EXPECT_EQ(app::load_seat(battle, other), other);
    EXPECT_EQ(app::load_seat(battle, enemy), seat);
    EXPECT_EQ(app::load_seat(battle, sim::UnitId{9999}), seat);
}

TEST(LoadDump, HeFacesAndLooksWhereTheDumpsLastInputLineSaysAndOnlyForThatUnit) {
    app::Dump dump;
    dump.input = "input tick 0 frame 1 driven 1 keys W - weapon 0 heading_mrad 5 view_yaw_mrad 6 "
                 "view_pitch_mrad 7\n"
                 "input tick 9 frame 9 driven 3 keys none - weapon 0 heading_mrad -1500 "
                 "view_yaw_mrad 250 view_pitch_mrad -120\n";
    const std::optional<app::LoadedLook> said = app::load_look(dump, sim::UnitId{3});
    ASSERT_TRUE(said.has_value());
    const app::LoadedLook look = said.value_or(app::LoadedLook{});
    EXPECT_FLOAT_EQ(look.heading, -1.5F);
    EXPECT_FLOAT_EQ(look.view_yaw, 0.25F);
    EXPECT_FLOAT_EQ(look.view_pitch, -0.12F);
    EXPECT_FALSE(app::load_look(dump, sim::UnitId{1}).has_value());
    EXPECT_FALSE(app::load_look(app::Dump{}, sim::UnitId{3}).has_value());
}

// ------------------------------------------------------------------------- playing on

TEST(LoadDump, AnOrderGivenAfterTheLoadTakesEffect) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // (He looked to the right while he drove, so the turret is off the hull's line.)
    const std::string text = saved_battle(30, {"--look", "3", "400", "60"});
    const fs::path save = written(text);
    const auto play_on = [&](const std::vector<std::string>& hands) {
        const fs::path dir = fresh_dir();
        std::vector<std::string> words{"--load", save.string(), "--key",     "41",
                                       "p",      "--dump-dir",  dir.string()};
        words.insert(words.end(), hands.begin(), hands.end());
        const Ran ran = game(41, words);
        EXPECT_EQ(ran.code, 0) << ran.err;
        return parsed(slurp(dump_in(dir)));
    };
    const app::Dump still = play_on({});
    const app::Dump driven = play_on({"--autodrive", "--fire", "5"});
    EXPECT_EQ(still.tick, 70U);
    EXPECT_EQ(driven.tick, 70U);
    EXPECT_NE(driven.hash, still.hash) << "the hands reached nothing";
    // Nobody touched the mouse in `still`: he faces and looks as he did when he pressed P.
    const std::optional<app::LoadedLook> before = app::load_look(parsed(text), still.driven);
    const std::optional<app::LoadedLook> after = app::load_look(still, still.driven);
    ASSERT_TRUE(before.has_value() && after.has_value());
    const app::LoadedLook was = before.value_or(app::LoadedLook{});
    const app::LoadedLook now = after.value_or(app::LoadedLook{});
    EXPECT_NEAR(was.view_yaw - was.heading, 1.0F, 0.01F) << "the rig must look aside";
    EXPECT_NEAR(now.heading, was.heading, 0.002F);
    EXPECT_NEAR(now.view_yaw, was.view_yaw, 0.002F);
    EXPECT_NEAR(now.view_pitch, was.view_pitch, 0.002F);
    // What was played after a load is a battle like any other: its own dump replays exactly.
    const app::DumpReplay replay = app::replay_dump(driven);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, driven.hash);
}

/// G186: A SAVE HAS NO FUNCTION KEYS IN IT, so a loaded battle has none, and says so once. (It used
/// to deal every living unit a key by kind, as a battle's opening force is.)
TEST(LoadDump, TheFunctionKeysAreEmptyAndTheTerminalSaysSoOnce) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    constexpr std::string_view kNoGroup = "You have no group F1.";
    constexpr std::string_view kEmptyKeys = "the function keys are empty in a loaded battle";
    const fs::path save = written(saved_battle(30));
    // On the first frame, and after frames in which the row was brought up to date.
    for (const std::string frame : {"1", "9"}) {
        const Ran ran = game(10, {"--load", save.string(), "--key", frame, "f1"});
        EXPECT_EQ(ran.code, 0) << ran.err;
        EXPECT_TRUE(ran.said(kNoGroup)) << "frame " << frame << ": " << ran.out;
        const std::size_t at = ran.out.find(kEmptyKeys);
        ASSERT_NE(at, std::string::npos) << ran.out;
        EXPECT_EQ(ran.out.find(kEmptyKeys, at + 1), std::string::npos) << ran.out;
    }
    const Ran fresh = game(10, {"--key", "9", "f1"});
    EXPECT_FALSE(fresh.said(kNoGroup)) << "a fresh battle still seeds by kind: " << fresh.out;
    EXPECT_FALSE(fresh.said(kEmptyKeys)) << fresh.out;
}

/// The enemy's plan is not in a dump. The commander THINKS ALONG with the replay, so its waves,
/// posts and build list are where the battle left them; one bound afresh would start its script
/// again. So a battle saved and loaded goes on as the one never saved did.
TEST(LoadDump, TheEnemyGoesOnWithItsPlanWhereTheBattleLeftIt) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // `waves.toml` with its clock run fast: waves at ticks 30, 60 and 90.
    std::string script
        = slurp(fs::path(PROTEKT_SOURCE_DIR) / "assets" / "scenarios" / "waves.toml");
    for (const auto& [from, to] :
         std::vector<std::pair<std::string, std::string>>{{"at    = 1800", "at = 30"},
                                                          {"at    = 5400", "at = 60"},
                                                          {"delay = 1800", "delay = 30"}}) {
        const std::size_t at = script.find(from);
        ASSERT_NE(at, std::string::npos) << from;
        script.replace(at, from.size(), to);
    }
    const fs::path scenario = written(script);
    const std::string map
        = (fs::path(PROTEKT_SOURCE_DIR) / "assets" / "maps" / "proving_ground.map").string();
    const auto run = [&](std::uint32_t dump_at, const std::vector<std::string>& start) {
        const fs::path dir = fresh_dir();
        std::vector<std::string> words = start;
        words.insert(words.end(),
                     {"--key", std::to_string(dump_at), "p", "--dump-dir", dir.string()});
        const Ran ran = game(dump_at, words);
        EXPECT_EQ(ran.code, 0) << ran.err;
        return ran.code == 0 ? slurp(dump_in(dir)) : std::string{};
    };
    const std::vector<std::string> fresh{"--mapfile", map, "--scenario", scenario.string()};
    const std::string saved = run(41, fresh); // tick 40: the first wave is out, two are held
    const std::string whole = run(96, fresh); // tick 95, never saved
    fs::remove(scenario);
    const std::string resumed = run(56, {"--load", written(saved).string()});
    ASSERT_FALSE(resumed.empty());
    const auto enemy_orders = [](const app::Dump& dump) {
        std::vector<std::string> lines;
        std::istringstream log(sim::to_text(dump.commands));
        for (std::string line; std::getline(log, line);) {
            if (line.find(" guard ") != std::string::npos
                || line.find(" attack ") != std::string::npos) {
                lines.push_back(line);
            }
        }
        return lines;
    };
    const app::Dump a = parsed(whole);
    const app::Dump b = parsed(resumed);
    EXPECT_EQ(b.tick, 95U);
    ASSERT_FALSE(enemy_orders(a).empty());
    EXPECT_EQ(enemy_orders(b), enemy_orders(a));
    EXPECT_EQ(b.hash, a.hash) << app::first_difference(a.state, b.state);
}

// ------------------------------------------------------------------------- the refusals

TEST(LoadDump, AMissingOrMalformedDumpIsRefusedWithAMessage) {
    const Ran missing = game(1, {"--load", "/nonexistent/x.txt"});
    EXPECT_EQ(missing.code, 2);
    EXPECT_TRUE(missing.warned("--load /nonexistent/x.txt: cannot read")) << missing.err;

    const Ran garbage = game(1, {"--load", written("not a dump\n").string()});
    EXPECT_EQ(garbage.code, 2);
    EXPECT_TRUE(garbage.warned("not a dump: line 1")) << garbage.err;

    const Ran bare = game(1, {"--load"});
    EXPECT_EQ(bare.code, 2);
    EXPECT_TRUE(bare.warned("--load needs a value")) << bare.err;
}

TEST(LoadDump, WhatTheDumpCarriesIsNotAlsoTakenFromTheCommandLine) {
    for (const std::vector<std::string>& extra :
         std::vector<std::vector<std::string>>{{"--seed", "7"},
                                               {"--mapfile", "x.map"},
                                               {"--scenario", "x.toml"},
                                               {"--layout", "x"},
                                               {"--alien"},
                                               {"--fog"},
                                               {"--no-fog"},
                                               {"--edit"},
                                               {"--watch"},
                                               {"--watch-script"}}) {
        std::vector<std::string> words{"--load", "/nonexistent/x.txt"};
        words.insert(words.end(), extra.begin(), extra.end());
        const Ran ran = game(1, words);
        EXPECT_EQ(ran.code, 2) << extra.front();
        EXPECT_TRUE(ran.warned("--load takes no " + extra.front())) << ran.err;
    }
}

TEST(LoadDump, F12InALoadedBattleEditsNoFile) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran ran = game(3, {"--load", written(saved_battle(10)).string(), "--key", "2", "f12"});
    EXPECT_EQ(ran.code, 0) << ran.err;
    EXPECT_TRUE(ran.said("this battle was loaded from a dump")) << ran.out;
}

} // namespace

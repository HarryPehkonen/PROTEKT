// The game loop, headless.
//
// The loop does not know whether it is presenting to a window or to a buffer, so everything except
// the window itself is testable here -- on a machine with no display and no GPU.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "protekt/app/game.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/game/faction.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/world.hpp"

namespace {

using protekt::app::run_game_cli;

/// llvmpipe -- the only device on the gate box -- spawns worker threads and races inside itself.
/// The driver is not built with ThreadSanitizer and cannot be instrumented, so its internal races
/// are noise this project cannot fix (docs/PLAN.md states the resulting gap). The tests below that
/// actually RASTERISE therefore skip under TSan; the ones that only parse or refuse an argument
/// still run, because they do not touch the driver.
#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

constexpr const char* kTsanReason
    = "skipped under ThreadSanitizer: the Vulkan driver (lavapipe) races inside itself and cannot "
      "be instrumented; see docs/PLAN.md";

class GameCliTest : public ::testing::Test {
protected:
    void TearDown() override {
        std::error_code ignored;
        for (const auto& path : written_) {
            std::filesystem::remove(path, ignored);
        }
    }

    /// The built-in composition written out, which is what a file that says what the default says
    /// must play. A hauler FETCHES from its first tick and the map now opens with a field (C0), so
    /// `with_movers = false` is the built-in battle with nothing moving near the base -- the
    /// frame a stationary player sees is then a frame that should not change.
    static void write_builtin_roster(const std::string& path, bool with_movers) {
        struct Row {
            const char* kind;
            int dx;
            int dy;
        };
        const std::array<Row, 11> rows{{{"tank", 8, 2},
                                        {"tank", 8, 8},
                                        {"tank", 2, 8},
                                        {"hover_tank", 5, 5},
                                        {"factory", 0, 0},
                                        {"turret", 5, -3},
                                        {"turret", -3, 5},
                                        {"mortar_bike", -4, -1},
                                        {"rocket_tank", -1, -4},
                                        {"scavenger", 1, -3},
                                        {"recycler", -3, -3}}};
        std::ofstream file(path);
        for (const Row& row : rows) {
            const bool on_a_slope = row.dx == 8 && row.dy == 8; // seed 42: it slides, idle
            if (!with_movers && (on_a_slope || std::string_view(row.kind) == "scavenger")) {
                continue;
            }
            file << "[[group]]\nkind = \"" << row.kind << "\"\ncount = 1\ndx = " << row.dx
                 << "\ndy = " << row.dy << "\n\n";
        }
    }

    [[nodiscard]] std::string temp_path(const std::string& stem) {
        static int counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path = std::filesystem::temp_directory_path()
                          / ("protekt-game-" + std::to_string(stamp) + "-"
                             + std::to_string(++counter) + "-" + stem);
        written_.push_back(path);
        return path.string();
    }

    [[nodiscard]] static std::string slurp(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream buffer;
        buffer << in.rdbuf();
        return buffer.str();
    }

    /// Runs the loop headlessly; returns the exit code and fills both streams.
    static int run(std::vector<std::string_view> args, std::string& err,
                   std::string* out = nullptr) {
        std::ostringstream out_stream;
        std::ostringstream err_stream;
        const int code = run_game_cli(args, out_stream, err_stream);
        err = err_stream.str();
        if (out != nullptr) {
            *out = out_stream.str();
        }
        return code;
    }

    [[nodiscard]] static bool display_available() {
        const char* display = std::getenv("DISPLAY");
        const char* wayland = std::getenv("WAYLAND_DISPLAY");
        return (display != nullptr && *display != '\0') || (wayland != nullptr && *wayland != '\0');
    }

    std::vector<std::filesystem::path> written_;
};

TEST_F(GameCliTest, HeadlessWritesAPpmOfExactlyTheRequestedSize) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string path = temp_path("frame.ppm");
    std::string err;
    const std::vector<std::string_view> args{"--headless", "--frames", "3",         "--width", "96",
                                             "--height",   "64",       "--capture", path};
    ASSERT_EQ(run(args, err), 0) << err;
    const std::string bytes = slurp(path);
    const std::string header = "P6\n96 64\n255\n";
    ASSERT_GE(bytes.size(), header.size());
    EXPECT_EQ(bytes.compare(0, header.size(), header), 0) << "header: " << bytes.substr(0, 20);
    EXPECT_EQ(bytes.size(), header.size() + static_cast<std::size_t>(96U * 64U * 3U));
}

TEST_F(GameCliTest, TheSameSeedAndTheSameInputWriteTheSameBytes) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string first = temp_path("a.ppm");
    const std::string second = temp_path("b.ppm");
    std::string err;
    ASSERT_EQ(run({"--headless", "--seed", "1234", "--frames", "20", "--width", "64", "--height",
                   "48", "--capture", first},
                  err),
              0)
        << err;
    ASSERT_EQ(run({"--headless", "--seed", "1234", "--frames", "20", "--width", "64", "--height",
                   "48", "--capture", second},
                  err),
              0)
        << err;
    EXPECT_EQ(slurp(first), slurp(second))
        << "a game that renders the same frames differently each run is not deterministic";
}

TEST_F(GameCliTest, TheWorldMovesBetweenFrames) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // The IMAGE is the wrong witness here: at seed 42 the enemy starts a hundred tiles away and
    // the camera follows the player, so a stationary player sees an unchanged frame for hundreds
    // of ticks even though the simulation is running. The world's state hash is the honest
    // evidence -- and that the two frames are byte-identical is asserted deliberately, because it
    // is true and it documents the reason a screenshot cannot be the oracle.
    const std::string early = temp_path("early.ppm");
    const std::string later = temp_path("later.ppm");
    // No hauler in this roster: the starting field is STATIC ground, so the only thing that could
    // move a pixel here is drift. With one, the pixels move for a good reason and this stops being
    // evidence of anything. Nor the tank at (8, 8), which stands on a slope and slides 1.7 tiles in
    // these 150 ticks: its radar dot moves, and only the factory's big square, which was drawn
    // around it at this size, kept that out of the picture until the square went (G181).
    const std::string roster = temp_path("still.toml");
    write_builtin_roster(roster, false);
    std::string early_err;
    std::string later_err;
    std::string early_out;
    std::string later_out;
    ASSERT_EQ(run({"--headless", "--seed", "42", "--scenario", roster, "--frames", "1", "--width",
                   "96", "--height", "64", "--capture", early},
                  early_err, &early_out),
              0)
        << early_err;
    // 151 frames, not 400: a biometal pool in view vents a plume that is a function of the tick and
    // repeats every `kPoolPlumeTicks` (150), so the picture moves by design -- and a frame exactly
    // one plume cycle later is the one that must still match if nothing else drifts.
    ASSERT_EQ(run({"--headless", "--seed", "42", "--scenario", roster, "--frames", "151", "--width",
                   "96", "--height", "64", "--capture", later},
                  later_err, &later_out),
              0)
        << later_err;
    ASSERT_NE(early_out.find("hash"), std::string::npos) << early_out;
    ASSERT_NE(later_out.find("hash"), std::string::npos) << later_out;
    EXPECT_NE(early_out.substr(early_out.find("hash")), later_out.substr(later_out.find("hash")))
        << "150 ticks left the world in the same state as one: nothing is being simulated";
    EXPECT_EQ(slurp(early), slurp(later))
        << "if the picture DID change with no input, the camera or the scene is drifting";
}

// --- --alien: the story-mission swap ------------------------------------------------------------

TEST_F(GameCliTest, AlienIsAFlagRatherThanAnUnknownOption) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    std::string err;
    EXPECT_EQ(run({"--headless", "--no-sound", "--frames", "1", "--alien"}, err), 0) << err;
}

TEST(GameFactions, AlienSwapsThePairAndTheHumansAreTheDefault) {
    const protekt::game::Factions plain = protekt::game::factions_for(false);
    EXPECT_EQ(plain.player, protekt::game::Faction::Human);
    EXPECT_EQ(plain.enemy, protekt::game::Faction::Alien);
    const protekt::game::Factions swapped = protekt::game::factions_for(true);
    EXPECT_EQ(swapped.player, protekt::game::Faction::Alien);
    EXPECT_EQ(swapped.enemy, protekt::game::Faction::Human);
}

/// The flag has to REACH THE FRAME, not merely parse: with the players swapped, a machine that has
/// an alien twin (a scavenger, a turret or a tug) draws as the other animal, so the same seed's
/// capture cannot come out identical.
/// The flag has to REACH THE DRAWING, not merely parse.  The built-in battle is no use for this:
/// at seed 42 the machines in view are tanks and a hover tank, which have no alien twin, so the
/// default frame is byte-identical with and without the flag.  This scenario puts the three kinds
/// that DO have one -- a scavenger, a turret and a tug -- beside the driven tank, so the swap
/// shows.
TEST_F(GameCliTest, TheAlienFlagReachesTheFrame) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    std::string err;
    const std::string scenario = temp_path("twins.toml");
    {
        std::ofstream file(scenario);
        file << "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 8\ndy = 2\n\n"
             << "[[group]]\nkind = \"scavenger\"\ncount = 1\ndx = 7\ndy = 2\n\n"
             << "[[group]]\nkind = \"turret\"\ncount = 1\ndx = 9\ndy = 2\n\n"
             << "[[group]]\nkind = \"tug\"\ncount = 1\ndx = 8\ndy = 3\n";
    }
    const std::string human = temp_path("human.ppm");
    const std::string alien = temp_path("alien.ppm");
    const auto capture_args = [&](const std::string& out_path, bool alien) {
        std::vector<std::string_view> args{"--headless", "--no-sound", "--frames",   "2",
                                           "--seed",     "42",         "--scenario", scenario};
        if (alien) {
            args.push_back("--alien");
        }
        args.push_back("--capture");
        args.push_back(out_path);
        return args;
    };
    ASSERT_EQ(run(capture_args(human, false), err), 0) << err;
    ASSERT_EQ(run(capture_args(alien, true), err), 0) << err;
    EXPECT_NE(slurp(human), slurp(alien))
        << "the alien kit has to be visible in the frame, not just parsed";
}

TEST_F(GameCliTest, RejectsAnUnknownFlag) {
    std::string err;
    const std::vector<std::string_view> args{"--headless", "--wat"};
    EXPECT_EQ(run(args, err), 2);
    EXPECT_NE(err.find("--wat"), std::string::npos) << err;
}

// --- --scenario: the composition from a file ----------------------------------------------------

TEST_F(GameCliTest, AScenarioFileThatCannotBeReadRefusesToStart) {
    std::string err;
    const std::string path = temp_path("missing.toml");
    EXPECT_EQ(run({"--headless", "--frames", "1", "--scenario", path}, err), 2);
    EXPECT_NE(err.find(path), std::string::npos) << err;
}

TEST_F(GameCliTest, ABadScenarioFileRefusesToStartAndNamesTheLine) {
    const std::string path = temp_path("bad.toml");
    {
        std::ofstream file(path);
        file << "[[group]]\nkind = \"tank\"\ncount = 0\ndx = 0\ndy = 0\n";
    }
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "1", "--scenario", path}, err, &out), 2);
    EXPECT_NE(err.find("--scenario " + path), std::string::npos) << err;
    EXPECT_NE(err.find("line 3"), std::string::npos) << err;
    EXPECT_TRUE(out.empty()) << "no game was played: " << out;
}

TEST_F(GameCliTest, AScenarioFileChangesTheBattleAndNoFlagPlaysTheBuiltInOne) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string path = temp_path("two_tanks.toml");
    {
        std::ofstream file(path);
        file << "[[group]]\nkind = \"tank\"\ncount = 2\ndx = 8\ndy = 2\n\n"
                "[[group]]\nkind = \"factory\"\ncount = 1\ndx = 0\ndy = 0\n";
    }
    const std::string builtin = temp_path("builtin.toml");
    write_builtin_roster(builtin, true);
    const std::string frame = temp_path("frame.ppm");
    const auto hash_of = [&](std::vector<std::string_view> args) {
        args.insert(args.begin(), {"--headless", "--frames", "40", "--width", "64", "--height",
                                   "48", "--capture", frame});
        std::string err;
        std::string out;
        EXPECT_EQ(run(args, err, &out), 0) << err;
        EXPECT_NE(out.find("hash"), std::string::npos) << out;
        return out.substr(out.find("hash"));
    };
    const std::string plain = hash_of({});
    EXPECT_EQ(hash_of({"--scenario", builtin}), plain)
        << "the default, spelled out, is the default";
    EXPECT_NE(hash_of({"--scenario", path}), plain)
        << "a different composition is a different battle";
}

// --- --mapfile: the map you can drive on ------------------------------------------------------

namespace {

[[nodiscard]] std::string proving_ground_path() {
    return std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map";
}

/// The value after `key` in a "tile X Y height H terrain T solid S" line of the --log-tile output.
[[nodiscard]] std::string tile_line(const std::string& out, int x, int y) {
    const std::string head = "tick 0 tile " + std::to_string(x) + " " + std::to_string(y) + " ";
    const std::size_t at = out.find(head);
    if (at == std::string::npos) {
        return {};
    }
    return out.substr(at, out.find('\n', at) - at);
}

} // namespace

TEST_F(GameCliTest, AMapFileThatIsMissingRefusesToStartAsCannotRead) {
    // A missing file is its own refusal ("cannot read"), distinct from a malformed one, which names
    // a line: there is no line to name in a file that is not there.
    std::string err;
    std::string out;
    const std::string path = temp_path("missing.map");
    EXPECT_EQ(run({"--headless", "--frames", "1", "--mapfile", path}, err, &out), 2);
    EXPECT_NE(err.find("--mapfile " + path), std::string::npos) << err;
    EXPECT_NE(err.find("cannot read"), std::string::npos) << err;
    EXPECT_EQ(err.find("line "), std::string::npos) << err;
    EXPECT_TRUE(out.empty()) << "no game was played: " << out;
}

TEST_F(GameCliTest, ABadMapFileRefusesToStartAndNamesTheFileAndTheLine) {
    std::string text = slurp(proving_ground_path());
    const std::size_t at = text.find("side = \"player\"");
    ASSERT_NE(at, std::string::npos);
    text.replace(at, std::string_view{"side = \"player\""}.size(), "side = \"nobody\"");
    const int bad_line = 1
                         + static_cast<int>(std::count(
                             text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n'));
    const std::string path = temp_path("bad.map");
    {
        std::ofstream file(path);
        file << text;
    }
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "1", "--mapfile", path}, err, &out), 2);
    EXPECT_NE(err.find("--mapfile " + path), std::string::npos) << err;
    EXPECT_NE(err.find("line " + std::to_string(bad_line)), std::string::npos) << err;
    EXPECT_TRUE(out.empty()) << "no game was played: " << out;
}

TEST_F(GameCliTest, AnUnknownClimateRefusesToStartAndNamesTheFileTheLineAndTheValue) {
    // "A bad data file must never quietly play a different game": a map whose climate is not one
    // of ours is not played as temperate.
    std::string text = slurp(proving_ground_path());
    const std::string_view good = "climate = \"temperate\"";
    const std::size_t at = text.find(good);
    ASSERT_NE(at, std::string::npos) << "the shipped map says its climate";
    text.replace(at, good.size(), "climate = \"swamp\"");
    const int bad_line = 1
                         + static_cast<int>(std::count(
                             text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n'));
    const std::string path = temp_path("swamp.map");
    {
        std::ofstream file(path);
        file << text;
    }
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "1", "--mapfile", path}, err, &out), 2);
    EXPECT_NE(err.find("--mapfile " + path), std::string::npos) << err;
    EXPECT_NE(err.find("line " + std::to_string(bad_line) + ":"), std::string::npos) << err;
    EXPECT_NE(err.find("unknown climate \"swamp\""), std::string::npos) << err;
    EXPECT_TRUE(out.empty()) << "no game was played: " << out;
}

TEST_F(GameCliTest, TheSameBattleUnderEveryClimateIsTheSameStateHash) {
    // A look must move nothing: the proving ground played under each climate is one battle.
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string original = slurp(proving_ground_path());
    const std::string_view good = "climate = \"temperate\"";
    const std::size_t at = original.find(good);
    ASSERT_NE(at, std::string::npos);
    std::string first;
    for (const char* climate : {"temperate", "sand", "ice", "regolith"}) {
        std::string text = original;
        text.replace(at, good.size(), std::string{"climate = \""} + climate + "\"");
        const std::string path = temp_path(std::string{climate} + ".map");
        {
            std::ofstream file(path);
            file << text;
        }
        std::string err;
        std::string out;
        EXPECT_EQ(run({"--headless", "--frames", "60", "--width", "64", "--height", "48",
                       "--mapfile", path, "--capture", temp_path("climate.ppm")},
                      err, &out),
                  0)
            << climate << ": " << err;
        ASSERT_NE(out.find("hash"), std::string::npos) << out;
        const std::string hash = out.substr(out.find("hash"));
        if (first.empty()) {
            first = hash;
        }
        EXPECT_EQ(hash, first) << climate << " moved the battle";
    }
}

TEST_F(GameCliTest, WithNoMapFileTheDefaultBattleIsExactlyWhatItWas) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // The pin: recorded on the tree BEFORE --mapfile existed. If this moves, the default world
    // moved, and every recorded battle with it.
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "40", "--width", "64", "--height", "48", "--capture",
                   temp_path("default.ppm")},
                  err, &out),
              0)
        << err;
    // RE-RECORDED, G1 (go around): old value 2828505387808593326 is the code at 20ec749. NO
    // BEHAVIOUR MOVED in these 40 ticks: the captured frame is byte-identical between that commit
    // and this one (md5 0a5225fcb73405298a523c5821ded672, 64x48, tick 40; the 160x120 frame at tick
    // 120 is identical too). The hash moved because a unit's route now carries a failure, a stall
    // count and a goal kind, and because a route's age no longer sits at its order marker once the
    // order has been seen -- state, not motion.
    // RE-RECORDED, G5 (one climb limit, 38, derived from the slide physics -- was a free 40 -- and
    // decided by height at every angle): old value 13763616923485613601 is the code at 9d6da50, and
    // it held with G5's slide change and the limit still at 40, so the limit is what moved it: an
    // edge of 39 or 40 is a cliff now, to the mover and the planner alike. Two runs of the new
    // value print the same hash and byte-identical frames.
    // RE-MEASURED, G6 (the press): old value 9848745837594298993 is the code at 896f2e5, measured
    // again on a build of that tree. A HILL-TRAVEL scenario: in these 40 ticks the scripted enemy
    // drives its columns west out of its base and up a hill. Running skirmish(42) on the sim with
    // the same enemy commander, enemy unit 12 climbs from height 26 and covers 5.4 tiles under the
    // press against 7.1 before, and every moving enemy unit ends somewhere else. The captured
    // 64x48 frame is byte-identical between the two trees (md5 8183a93f96225b3cfd311095ef0ee8af)
    // even though the battle moved: this frame does not show the enemy's base, so an identical
    // frame is no proof that nothing moved. Two runs of the new value print the same hash.
    // RE-MEASURED, G7 (gravity and friction; the drawn triangles): old value 15984221460153946537
    // is the code at 44bcc4a, restored exactly by
    // compiling G6's quad-mean ground and G6's parked drift back in (temporary toggles, removed),
    // which brought every one of this slice's six moved recordings back to its old value. BOTH move
    // it: the triangles alone give 9795914068661408494 (the enemy's columns climb the drawn
    // triangles out of their base); the roll takes it to the value below. Two runs print the same
    // hash.
    // RE-RECORDED, G24 (THE KNIFE EDGE, `route_detail::drivable_cone`): old value
    // 16412951590588563509 is the code at 93efa19, restored exactly with both of G24's parts
    // compiled out (temporary toggles, removed). The cone alone moves it: in these 40 ticks the
    // enemy's columns plan their way out of a base in hill country, and routes are hashed; the
    // detour budget's tiers alone leave it at the old value. Three runs, in three processes, print
    // the same hash.
    // RE-RECORDED, G26: old value 8611176487991887859 is the code at 80ab5a9, restored exactly
    // with G26's three parts compiled out (temporary toggles, removed). The recyclers' SPAWN alone
    // gives the new value; the BODY alone gives 11269283182889408860 (once the spawn has moved,
    // the body changes nothing in these 40 ticks); the HEIGHT alone leaves the old value.
    // RE-RECORDED, G31 (THE PRESS PRICES THE PLAN, `route_detail::press_cost_of`): old value
    // 11223997760526576317 is the code at 0051631, restored exactly with the cost compiled out (a
    // temporary toggle, removed). In these 40 ticks the columns plan their way out of a base in
    // hill country, and a route over the gentler ground is a different route; routes are hashed.
    // Two runs agree.
    // RE-RECORDED, G104 (the scavenger's armour doubles, 100 -> 200 hp; hp is hashed): old value
    // 10545630521772570257 is the code at 1288a35, restored exactly by setting `kScavengerHp` back
    // to `kTankHp`.
    // RE-RECORDED, G116 (FOG IS ON BY DEFAULT): old value 1984134143783957761 is the same code with
    // the knowledge model off -- `--no-fog` below still prints it, byte for byte, so the default
    // is the only thing that moved. With it on the scripted enemy sees less and the picture
    // shows less. (Per toggle: `--no-fog` -> old value, no flag -> the value below.)
    // RE-RECORDED, G119 (A FRIEND ON THE GOAL IS SHOVED): old value 10908062780726912826 is the
    // same code with the goal shove compiled out (a temporary toggle, removed; with the follower's
    // keep-off compiled out alone the old value is NOT restored: it moved nothing here). At tick
    // 27 a scavenger fetching a pile finds a friend standing on it and moves it off, which is the
    // whole of the difference. `--no-fog` below still prints 1984134143783957761 byte for byte
    // (there no friend is on a pile in these 40 ticks).
    EXPECT_NE(out.find("tick 40, hash 5013945609242384140"), std::string::npos) << out;
    std::string nofog_out;
    EXPECT_EQ(run({"--headless", "--frames", "40", "--width", "64", "--height", "48", "--no-fog",
                   "--capture", temp_path("default-nofog.ppm")},
                  err, &nofog_out),
              0)
        << err;
    EXPECT_NE(nofog_out.find("tick 40, hash 1984134143783957761"), std::string::npos) << nofog_out;
    EXPECT_EQ(
        run({"--headless", "--frames", "1", "--width", "32", "--height", "24", "--log-spawns"}, err,
            &out),
        0)
        << err;
    EXPECT_NE(out.find("tick 0 status unit 1 tank side player pos 32.0 46.0 hp 100"),
              std::string::npos)
        << out;
}

TEST_F(GameCliTest, TheMapsHeightsAreTheWorldTheSimReads) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // Read tiles back out of the RUNNING game and compare each to its cell in the file. The seed
    // world's value at the same tiles is not the file's (asserted below), so this cannot pass by
    // the seed happening to agree.
    const protekt::app::MapParse parsed = protekt::app::load_map_file(proving_ground_path());
    ASSERT_TRUE(parsed.ok) << parsed.error;
    const protekt::app::MapDoc& map = parsed.map;
    const std::vector<std::pair<int, int>> tiles{{0, 0}, {10, 13}, {30, 30}, {63, 63}, {22, 35}};
    std::vector<std::string_view> args{"--headless", "--frames", "1",  "--width",
                                       "32",         "--height", "24", "--mapfile"};
    const std::string path = proving_ground_path();
    args.emplace_back(path);
    std::vector<std::string> flags;
    for (const auto& [x, y] : tiles) {
        flags.push_back(std::to_string(x));
        flags.push_back(std::to_string(y));
    }
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        args.emplace_back("--log-tile");
        args.emplace_back(flags[2 * i]);
        args.emplace_back(flags[2 * i + 1]);
    }
    std::string err;
    std::string out;
    ASSERT_EQ(run(args, err, &out), 0) << err;
    int differs_from_seed_world = 0;
    for (const auto& [x, y] : tiles) {
        const int height = map.heights[map.index(x, y)];
        const std::string want = "tick 0 tile " + std::to_string(x) + " " + std::to_string(y)
                                 + " height " + std::to_string(height) + " terrain ";
        EXPECT_NE(tile_line(out, x, y).find(want), std::string::npos)
            << "tile " << x << "," << y << " wanted '" << want << "' in '" << tile_line(out, x, y)
            << "'";
        if (protekt::world::sample(map.seed, x, y).height != height) {
            ++differs_from_seed_world;
        }
    }
    EXPECT_GT(differs_from_seed_world, 0) << "the test would pass for the seed world too";
}

TEST_F(GameCliTest, TheMapsSolidMaskStopsAUnitWhereTheTerrainWouldNot) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    protekt::app::MapDoc map = protekt::app::generate_map(5, 16);
    for (auto& t : map.terrain) {
        t = protekt::world::Terrain::Flat;
    }
    map.solid[map.index(4, 4)] = 1;
    const std::string path = temp_path("solid.map");
    {
        std::ofstream file(path);
        file << protekt::app::write_map(map);
    }
    std::string err;
    std::string out;
    ASSERT_EQ(run({"--headless", "--frames", "1", "--width", "32", "--height", "24", "--mapfile",
                   path, "--log-tile", "4", "4", "--log-tile", "5", "5"},
                  err, &out),
              0)
        << err;
    EXPECT_NE(tile_line(out, 4, 4).find("terrain flat passable 0"), std::string::npos) << out;
    EXPECT_NE(tile_line(out, 5, 5).find("terrain flat passable 1"), std::string::npos) << out;
}

TEST_F(GameCliTest, TheSpawnsAreWhereTheFileSaysAndTheSeedDoesNotMoveThem) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // The file's spawns are (6,6) and (57,57). The first tank is wished at offset (8, 2) from the
    // player's base, and at the mirrored (-8, -2) from the enemy's: a tank has no footprint to
    // nudge, so it stands exactly there. (A factory would not: it is 8x8 and the placement rule
    // moves it to where all of it fits.)
    const std::string path = proving_ground_path();
    for (const std::string_view seed : {"1", "999"}) {
        std::string err;
        std::string out;
        ASSERT_EQ(run({"--headless", "--frames", "1", "--width", "32", "--height", "24",
                       "--mapfile", path, "--seed", seed, "--log-spawns"},
                      err, &out),
                  0)
            << err;
        EXPECT_NE(out.find("tank side player pos 14.0 8.0"), std::string::npos) << out;
        EXPECT_NE(out.find("tank side enemy pos 49.0 55.0"), std::string::npos) << out;
    }
}

TEST_F(GameCliTest, ASeedAndAMapCoexistTheFileOwnsTheGroundAndTheSeedOwnsTheRest) {
    // The map's heights win whatever `--seed` says; the seed still owns what the file does not
    // say (pools, litter, the sim's own streams), so a different seed is a different battle on the
    // SAME ground, and no seed at all plays the map's own recorded seed.
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string path = proving_ground_path();
    const auto play = [&](std::vector<std::string_view> extra) {
        std::vector<std::string_view> args{
            "--headless", "--frames", "20",         "--width", "64", "--height",  "48",
            "--mapfile",  path,       "--log-tile", "10",      "13", "--capture", ""};
        const std::string frame = temp_path("frame.ppm");
        args.back() = frame;
        args.insert(args.end(), extra.begin(), extra.end());
        std::string err;
        std::string out;
        EXPECT_EQ(run(args, err, &out), 0) << err;
        return out;
    };
    const std::string own = play({});
    const std::string seven = play({"--seed", "7"});
    EXPECT_EQ(tile_line(own, 10, 13), tile_line(seven, 10, 13)) << "the file's ground is the same";
    EXPECT_NE(own.substr(own.find("hash")), seven.substr(seven.find("hash")))
        << "but the seed still owns the rest";
    const protekt::app::MapParse parsed = protekt::app::load_map_file(path);
    ASSERT_TRUE(parsed.ok);
    EXPECT_EQ(own.substr(own.find("hash")),
              play({"--seed", std::to_string(parsed.map.seed)}).substr(own.find("hash")))
        << "no --seed is the map's own recorded seed";
}

TEST_F(GameCliTest, TheSameMapPlayedTwiceIsTheSameBattleAndIsNotTheDefaultOne) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string path = proving_ground_path();
    const auto hash_of = [&](std::vector<std::string_view> args) {
        const std::string frame = temp_path("frame.ppm");
        args.insert(args.begin(), {"--headless", "--frames", "60", "--width", "64", "--height",
                                   "48", "--capture", frame});
        std::string err;
        std::string out;
        EXPECT_EQ(run(args, err, &out), 0) << err;
        EXPECT_NE(out.find("hash"), std::string::npos) << out;
        return out.substr(out.find("hash"));
    };
    const std::string first = hash_of({"--mapfile", path});
    EXPECT_EQ(first, hash_of({"--mapfile", path})) << "no input, same map, same state hash";
    EXPECT_NE(first, hash_of({})) << "the map is a different world from the default";
    // And playing a map leaves nothing behind: the default is the default again afterwards.
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "40", "--width", "64", "--height", "48", "--capture",
                   temp_path("after.ppm")},
                  err, &out),
              0)
        << err;
    // RE-RECORDED, G1 (go around): old value 2828505387808593326 is the code at 20ec749. NO
    // BEHAVIOUR MOVED in these 40 ticks: the captured frame is byte-identical between that commit
    // and this one (md5 0a5225fcb73405298a523c5821ded672, 64x48, tick 40; the 160x120 frame at tick
    // 120 is identical too). The hash moved because a unit's route now carries a failure, a stall
    // count and a goal kind, and because a route's age no longer sits at its order marker once the
    // order has been seen -- state, not motion.
    // RE-RECORDED, G5 (one climb limit, 38, derived from the slide physics -- was a free 40 -- and
    // decided by height at every angle): old value 13763616923485613601 is the code at 9d6da50, and
    // it held with G5's slide change and the limit still at 40, so the limit is what moved it: an
    // edge of 39 or 40 is a cliff now, to the mover and the planner alike. Two runs of the new
    // value print the same hash and byte-identical frames.
    // RE-MEASURED, G6 (the press): old value 9848745837594298993 is the code at 896f2e5, measured
    // again on a build of that tree. A HILL-TRAVEL scenario: in these 40 ticks the scripted enemy
    // drives its columns west out of its base and up a hill. Running skirmish(42) on the sim with
    // the same enemy commander, enemy unit 12 climbs from height 26 and covers 5.4 tiles under the
    // press against 7.1 before, and every moving enemy unit ends somewhere else. The captured
    // 64x48 frame is byte-identical between the two trees (md5 8183a93f96225b3cfd311095ef0ee8af)
    // even though the battle moved: this frame does not show the enemy's base, so an identical
    // frame is no proof that nothing moved. Two runs of the new value print the same hash.
    // RE-MEASURED, G7 (gravity and friction; the drawn triangles): old value 15984221460153946537
    // is the code at 44bcc4a, restored exactly by
    // compiling G6's quad-mean ground and G6's parked drift back in (temporary toggles, removed),
    // which brought every one of this slice's six moved recordings back to its old value. BOTH move
    // it: the triangles alone give 9795914068661408494 (the enemy's columns climb the drawn
    // triangles out of their base); the roll takes it to the value below. Two runs print the same
    // hash.
    // RE-RECORDED, G24 (THE KNIFE EDGE, `route_detail::drivable_cone`): old value
    // 16412951590588563509 is the code at 93efa19, restored exactly with both of G24's parts
    // compiled out (temporary toggles, removed). The cone alone moves it: in these 40 ticks the
    // enemy's columns plan their way out of a base in hill country, and routes are hashed; the
    // detour budget's tiers alone leave it at the old value. Three runs, in three processes, print
    // the same hash.
    // RE-RECORDED, G26: old value 8611176487991887859 is the code at 80ab5a9, restored exactly
    // with G26's three parts compiled out (temporary toggles, removed). The recyclers' SPAWN alone
    // gives the new value; the BODY alone gives 11269283182889408860 (once the spawn has moved,
    // the body changes nothing in these 40 ticks); the HEIGHT alone leaves the old value.
    // RE-RECORDED, G31 (THE PRESS PRICES THE PLAN, `route_detail::press_cost_of`): old value
    // 11223997760526576317 is the code at 0051631, restored exactly with the cost compiled out (a
    // temporary toggle, removed). In these 40 ticks the columns plan their way out of a base in
    // hill country, and a route over the gentler ground is a different route; routes are hashed.
    // Two runs agree.
    // RE-RECORDED, G104 (the scavenger's armour doubles, 100 -> 200 hp; hp is hashed): old value
    // 10545630521772570257 is the code at 1288a35, restored exactly by setting `kScavengerHp` back
    // to `kTankHp`.
    // RE-RECORDED, G116 (FOG IS ON BY DEFAULT): old value 1984134143783957761 is the same code with
    // the knowledge model off -- `--no-fog` below still prints it, byte for byte, so the default
    // is the only thing that moved. With it on the scripted enemy sees less and the picture
    // shows less. (Per toggle: `--no-fog` -> old value, no flag -> the value below.)
    // RE-RECORDED, G119 (A FRIEND ON THE GOAL IS SHOVED): old value 10908062780726912826 is the
    // same code with the goal shove compiled out (a temporary toggle, removed; with the follower's
    // keep-off compiled out alone the old value is NOT restored: it moved nothing here). At tick
    // 27 a scavenger fetching a pile finds a friend standing on it and moves it off, which is the
    // whole of the difference. `--no-fog` below still prints 1984134143783957761 byte for byte
    // (there no friend is on a pile in these 40 ticks).
    EXPECT_NE(out.find("tick 40, hash 5013945609242384140"), std::string::npos) << out;
}

// --- --log-spawns: the composition, read back ------------------------------------------------

TEST_F(GameCliTest, LogSpawnsPrintsTheCompositionInTheBattleLogGrammar) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string path = temp_path("log_two_tanks.toml");
    {
        std::ofstream file(path);
        file << "[[group]]\nkind = \"tank\"\ncount = 2\ndx = 8\ndy = 2\n\n"
                "[[group]]\nkind = \"factory\"\ncount = 1\ndx = 0\ndy = 0\n";
    }
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "1", "--width", "32", "--height", "24", "--scenario",
                   path, "--log-spawns"},
                  err, &out),
              0)
        << err;

    // One frozen line per spawned unit: "tick 0 status unit <id> <kind> side <side> pos <x> <y>
    // hp <hp> stance <stance>". The file names two tanks and one factory per side, so six units.
    std::vector<std::string> spawns;
    std::istringstream lines(out);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.rfind("tick 0 status unit ", 0) == 0) {
            spawns.push_back(line);
        }
    }
    EXPECT_EQ(spawns.size(), 6U) << "one line per spawned unit: " << out;
    for (const std::string& spawn : spawns) {
        EXPECT_NE(spawn.find(" side "), std::string::npos) << spawn;
        EXPECT_NE(spawn.find(" pos "), std::string::npos) << spawn;
        EXPECT_NE(spawn.find(" hp "), std::string::npos) << spawn;
        EXPECT_NE(spawn.find(" stance "), std::string::npos) << spawn;
        // A position prints as tiles with one decimal digit, e.g. "24.0" -- never a raw Q16.16.
        const std::size_t pos = spawn.find(" pos ");
        const std::size_t hp = spawn.find(" hp ", pos);
        ASSERT_NE(pos, std::string::npos);
        ASSERT_NE(hp, std::string::npos);
        const std::string position = spawn.substr(pos + 5, hp - (pos + 5));
        const std::size_t space = position.find(' ');
        ASSERT_NE(space, std::string::npos) << position;
        for (const std::string_view value : {std::string_view(position).substr(0, space),
                                             std::string_view(position).substr(space + 1)}) {
            const std::size_t dot = value.find('.');
            ASSERT_NE(dot, std::string::npos) << value;
            EXPECT_EQ(value.size() - dot, 2U) << "one decimal digit: " << value;
        }
    }
    EXPECT_NE(out.find("tank"), std::string::npos) << out;
    EXPECT_NE(out.find("factory"), std::string::npos) << out;
    EXPECT_NE(out.find("player"), std::string::npos) << out;
    EXPECT_NE(out.find("enemy"), std::string::npos) << out;
}

TEST_F(GameCliTest, WithoutTheFlagNoSpawnLinesArePrinted) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "1", "--width", "32", "--height", "24"}, err, &out), 0)
        << err;
    EXPECT_EQ(out.find("tick 0 status unit "), std::string::npos) << out;
}

TEST_F(GameCliTest, LogSpawnsPrintsTheSameCompositionTwiceForTheSameSeed) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    std::string err;
    std::string first;
    std::string second;
    const std::vector<std::string_view> args{"--headless", "--frames", "1",  "--width",
                                             "32",         "--height", "24", "--log-spawns"};
    EXPECT_EQ(run(args, err, &first), 0) << err;
    EXPECT_EQ(run(args, err, &second), 0) << err;
    EXPECT_EQ(first, second) << "the spawn log is a pure function of the seed and the scenario";
}

TEST_F(GameCliTest, ADayLengthIsWholeMinutesOfADayAndNonsenseIsRefusedNotClamped) {
    // G66: `--day-length` is real minutes for midnight to midnight. Zero, negative, fractional,
    // non-numeric, too long and a missing value are each a message and exit 2, before any frame.
    for (const char* bad : {"0", "-5", "2.5", "ten", "", "1441", "99999999999"}) {
        std::string err;
        EXPECT_EQ(run({"--headless", "--frames", "1", "--day-length", bad}, err), 2)
            << "'" << bad << "' " << err;
        EXPECT_NE(err.find("--day-length wants whole minutes from 1 to 1440"), std::string::npos)
            << "'" << bad << "' " << err;
    }
    std::string err;
    EXPECT_EQ(run({"--headless", "--day-length"}, err), 2);
    EXPECT_NE(err.find("--day-length needs a value"), std::string::npos) << err;
}

TEST_F(GameCliTest, ADayLengthThatIsSensibleIsAccepted) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    for (const char* good : {"1", "20", "1440"}) {
        std::string err;
        EXPECT_EQ(run({"--headless", "--frames", "1", "--day-length", good}, err), 0)
            << good << ": " << err;
    }
}

TEST_F(GameCliTest, TheFullScreenAndHeadlessRefusalDoesNotDependOnArgumentOrder) {
    // `--fullscreen` used to be refused only when `--headless` had ALREADY been parsed, so the same
    // two flags were legal in one order and refused in the other. Neither order can have a window,
    // so the refusal belongs after the parse, not in one branch of it.
    const std::vector<std::vector<std::string_view>> orders{
        {"--headless", "--fullscreen", "--frames", "1"},
        {"--fullscreen", "--headless", "--frames", "1"}};
    for (const std::vector<std::string_view>& args : orders) {
        std::string err;
        EXPECT_EQ(run(args, err), 2) << err;
        EXPECT_NE(err.find("--fullscreen needs a window; --headless has none"), std::string::npos)
            << err;
    }
}

TEST_F(GameCliTest, TIsANamedKeyForCapturesSoTheAssistCanBePressed) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    std::string err;
    EXPECT_EQ(run({"--headless", "--seed", "42", "--frames", "3", "--key", "2", "t"}, err), 0)
        << err;
}

TEST_F(GameCliTest, ARefusedKeyNameNamesTheAcceptedOnes) {
    // `--key` takes space, tab, tilde, t, v, escape and f1-f10, in lower case: anything else is a
    // refusal that says so.
    for (const std::string_view bad : {"f11", "f0", "f01", "F3", "enter", "3", "~", "grave"}) {
        std::string err;
        EXPECT_EQ(run({"--headless", "--key", "1", bad}, err), 2) << bad;
        EXPECT_NE(err.find("space, tab, tilde, f1"), std::string::npos) << bad << ": " << err;
    }
    std::string err;
    EXPECT_EQ(run({"--headless", "--key", "0", "f3"}, err), 2) << "frames are 1-based";
    EXPECT_EQ(run({"--headless", "--key", "1"}, err), 2) << "a key with no name";
    EXPECT_EQ(run({"--headless", "--key"}, err), 2) << "a key with nothing at all";
}

TEST_F(GameCliTest, NoFxaaChangesThePixelsAndLeavesTheSimAlone) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // The edge pass is a function of the frame, so switching it off must not move the sim, must
    // change what is drawn, and must itself be repeatable.
    const std::string on = temp_path("on.ppm");
    const std::string off = temp_path("off.ppm");
    const std::string off_again = temp_path("off-again.ppm");
    std::string err;
    std::string on_out;
    std::string off_out;
    const std::vector<std::string_view> common{"--headless", "--seed", "42",       "--frames", "4",
                                               "--width",    "160",    "--height", "96"};
    const auto go = [&](bool fxaa, const std::string& path, std::string& out) {
        std::vector<std::string_view> args = common;
        if (!fxaa) {
            args.emplace_back("--no-fxaa");
        }
        args.emplace_back("--capture");
        args.emplace_back(path);
        return run(args, err, &out);
    };
    std::string again_out;
    ASSERT_EQ(go(true, on, on_out), 0) << err;
    ASSERT_EQ(go(false, off, off_out), 0) << err;
    ASSERT_EQ(go(false, off_again, again_out), 0) << err;
    ASSERT_NE(on_out.find("hash"), std::string::npos) << on_out;
    EXPECT_EQ(on_out.substr(on_out.find("hash")), off_out.substr(off_out.find("hash")))
        << "the edge pass is drawing: it must not move the sim";
    EXPECT_NE(slurp(on), slurp(off)) << "--no-fxaa emitted nothing the frame could show";
    // ...and the right way round: blending between two colours makes new ones, so the smoothed
    // frame has strictly more distinct colours than the unfiltered one. Differing alone would
    // pass a flag that did the opposite of its name.
    const auto distinct_colours = [](const std::string& ppm) {
        std::set<std::string> colours;
        std::size_t at = 0;
        for (int newlines = 0; newlines < 3; ++at) {
            newlines += ppm.at(at) == '\n' ? 1 : 0;
        }
        for (; at + 3 <= ppm.size(); at += 3) {
            colours.insert(ppm.substr(at, 3));
        }
        return colours.size();
    };
    EXPECT_GT(distinct_colours(slurp(on)), distinct_colours(slurp(off)))
        << "--no-fxaa must be the frame WITHOUT the smoothing";
    EXPECT_EQ(slurp(off), slurp(off_again));
}

TEST_F(GameCliTest, AScriptedKeyReachesTheFrameAndLeavesTheSimAlone) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // F3 selects the third vehicle: the command row lights its key and, for a unit with a menu, the
    // command menu opens. Both are drawing, so the picture must change while the state hash does
    // not move.
    const std::string before = temp_path("before.ppm");
    const std::string after = temp_path("after.ppm");
    std::string before_err;
    std::string after_err;
    std::string before_out;
    std::string after_out;
    ASSERT_EQ(run({"--headless", "--seed", "42", "--frames", "6", "--capture", before}, before_err,
                  &before_out),
              0)
        << before_err;
    ASSERT_EQ(
        run({"--headless", "--seed", "42", "--frames", "6", "--key", "1", "f3", "--capture", after},
            after_err, &after_out),
        0)
        << after_err;
    ASSERT_NE(before_out.find("hash"), std::string::npos) << before_out;
    EXPECT_EQ(before_out.substr(before_out.find("hash")), after_out.substr(after_out.find("hash")))
        << "selecting is drawing: it must not move the sim";
    EXPECT_NE(slurp(before), slurp(after)) << "--key emitted nothing the frame could show";
}

TEST_F(GameCliTest, TheNavChainPlacesAndHighlightsAndLeavesTheSimAlone) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // MENU-NAV end to end: `n` arms, SPACE places on the ground under the reticle, `~` opens the
    // nav menu and `1` toggles the first slot's highlight. The marks are the app's, never the
    // sim's, so the state hash is the one a run with no keys at all ends on.
    const std::string plain = temp_path("plain.ppm");
    const std::string navs = temp_path("navs.ppm");
    std::string err;
    std::string plain_out;
    std::string navs_out;
    ASSERT_EQ(
        run({"--headless", "--seed", "42", "--frames", "5", "--capture", plain}, err, &plain_out),
        0)
        << err;
    ASSERT_EQ(run({"--headless", "--seed", "42", "--frames", "5", "--nav", "1", "--key", "2",
                   "space", "--key", "3", "tilde", "--digit", "4", "1", "--capture", navs},
                  err, &navs_out),
              0)
        << err;
    EXPECT_NE(navs_out.find("Nav 1 placed."), std::string::npos) << navs_out;
    EXPECT_NE(navs_out.find("Nav 1 highlighted."), std::string::npos) << navs_out;
    ASSERT_NE(plain_out.find("hash"), std::string::npos) << plain_out;
    EXPECT_EQ(plain_out.substr(plain_out.find("hash")), navs_out.substr(navs_out.find("hash")))
        << "a nav mark must not move the sim";
    EXPECT_NE(slurp(plain), slurp(navs));
}

TEST_F(GameCliTest, LookYawTurnsTheCameraAndLeavesTheSimAlone) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // The sky's counterpart to --look-up: the view, and only the view, turned to a bearing. The
    // hull's heading feeds the tank's orders, so a yaw that went through the mouse would move the
    // hash; this one must not.
    const std::string plain = temp_path("plain.ppm");
    const std::string yawed = temp_path("yawed.ppm");
    const std::string negative = temp_path("negative.ppm");
    std::string err;
    std::string plain_out;
    std::string yawed_out;
    std::string negative_out;
    ASSERT_EQ(
        run({"--headless", "--seed", "42", "--frames", "6", "--capture", plain}, err, &plain_out),
        0)
        << err;
    ASSERT_EQ(run({"--headless", "--seed", "42", "--frames", "6", "--look-yaw", "122", "--capture",
                   yawed},
                  err, &yawed_out),
              0)
        << err;
    ASSERT_EQ(run({"--headless", "--seed", "42", "--frames", "6", "--look-yaw", "-243", "--capture",
                   negative},
                  err, &negative_out),
              0)
        << "a negative bearing must be accepted: " << err;
    ASSERT_NE(plain_out.find("hash"), std::string::npos) << plain_out;
    EXPECT_EQ(plain_out.substr(plain_out.find("hash")), yawed_out.substr(yawed_out.find("hash")))
        << "looking round must not move the sim";
    EXPECT_EQ(plain_out.substr(plain_out.find("hash")),
              negative_out.substr(negative_out.find("hash")));
    EXPECT_NE(slurp(plain), slurp(yawed)) << "--look-yaw turned nothing the frame could show";
    EXPECT_NE(slurp(yawed), slurp(negative));
}

TEST_F(GameCliTest, LookYawWithoutANumberIsRefused) {
    std::string err;
    EXPECT_EQ(run({"--headless", "--look-yaw"}, err), 2);
    EXPECT_NE(err.find("--look-yaw"), std::string::npos) << err;
    EXPECT_EQ(run({"--headless", "--look-yaw", "left"}, err), 2);
    EXPECT_NE(err.find("--look-yaw wants hundredths of a radian"), std::string::npos) << err;
}

/// The PPM the harness writes: "P6", the size, 255, then three bytes a pixel.
struct Frame {
    int width{};
    int height{};
    std::vector<unsigned char> rgb{};
};

[[nodiscard]] Frame read_ppm(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const std::string bytes = buffer.str();
    std::size_t at = 0;
    const auto token = [&]() {
        while (at < bytes.size() && std::isspace(static_cast<unsigned char>(bytes.at(at))) != 0) {
            ++at;
        }
        const std::size_t start = at;
        while (at < bytes.size() && std::isspace(static_cast<unsigned char>(bytes.at(at))) == 0) {
            ++at;
        }
        return bytes.substr(start, at - start);
    };
    Frame frame;
    EXPECT_EQ(token(), "P6");
    frame.width = std::stoi(token());
    frame.height = std::stoi(token());
    EXPECT_EQ(token(), "255");
    ++at; // the one whitespace byte after the maximum, then the pixels
    frame.rgb.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end());
    EXPECT_EQ(frame.rgb.size(),
              static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 3U);
    return frame;
}

/// How many ROWS of text a frame draws down its left side, and how many of them are the dim ink.
///
/// A row is a run of inked scanlines: one row of text is eight-odd lines of ink and the gap to the
/// next row is blank. Only the left 40% of the frame is searched -- that is where the command menu
/// lives -- and a pixel counts as ink if it is the LIVE ink (all three channels at 235 or above) or
/// the DIM ink: one grey, the channels equal within a step of each other and around 171 (MENU-READ
/// raised it from 102, which vanished into the unlit row's dark bar). The dim ink is what RB0.5
/// draws an unaffordable or inapplicable row in, so it has to be counted here or a menu of dimmed
/// build rows reads as no menu at all. A row is LIVE if any of its pixels is the live ink and DIM
/// if its ink is only ever the dim grey: since MENU-FONT antialiases the menu's glyphs, a live
/// glyph's edge blends white over its black outline through that very grey, so a pixel of it alone
/// no longer says which row it is in.
struct MenuRows {
    int live{};
    int dim{};
    [[nodiscard]] int total() const { return live + dim; }
};

[[nodiscard]] MenuRows menu_rows_in_band(const Frame& frame, double top_fraction,
                                         double bottom_fraction, double width_fraction = 0.4) {
    const int top = static_cast<int>(top_fraction * static_cast<double>(frame.height));
    const int bottom = static_cast<int>(bottom_fraction * static_cast<double>(frame.height));
    const int limit = static_cast<int>(width_fraction * static_cast<double>(frame.width));
    MenuRows rows;
    bool in_row = false;
    bool row_live = false;
    const auto close_row = [&] {
        if (in_row) {
            ++(row_live ? rows.live : rows.dim);
        }
        in_row = false;
        row_live = false;
    };
    // G126: a row's glyphs can leave ONE scanline with no full-ink pixel in it (`8 Stance` does:
    // the 8's waist and the S's spine meet on an anti-aliased line), which split one row into
    // two. A row is closed only by a gap wider than that; rows are ~31 px apart at 720.
    constexpr int kRowGapPixels = 2;
    int blank = 0;
    for (int y = top; y < bottom; ++y) {
        bool live_here = false;
        bool dim_here = false;
        for (int x = 0; x < limit; ++x) {
            const std::size_t at
                = (static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.width)
                   + static_cast<std::size_t>(x))
                  * 3U;
            const int r = frame.rgb.at(at);
            const int g = frame.rgb.at(at + 1U);
            const int b = frame.rgb.at(at + 2U);
            if (r >= 235 && g >= 235 && b >= 235) {
                live_here = true;
            } else if (std::abs(r - g) <= 2 && std::abs(g - b) <= 2 && r >= 164 && r <= 178) {
                dim_here = true;
            }
        }
        if (!live_here && !dim_here) {
            if (++blank > kRowGapPixels) {
                close_row();
            }
            continue;
        }
        blank = 0;
        in_row = true;
        row_live = row_live || live_here;
    }
    close_row();
    return rows;
}

TEST_F(GameCliTest, TheMenuIsOnScreenWhenTheRowSelectsTheRecycler) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // F7 selects the recycler (the starting force sits one key per kind: tanks F1, hover tank F2,
    // turrets F3, mortar bike F4, rocket tank F5, scavenger F6, recycler F7; the factory takes no
    // F key, and neither does the tank you sit in), and that selection's command menu is drawn
    // down the left of the frame: seven rows: six live (SPACE, TAB, 1 FOLLOW ME, 2 GO TO NAV,
    // 3 DEPLOY, and G126's 8 STANCE) and `~ ROTATE BUILDINGS` dim, because a recycler that has not
    // deployed has nothing to rotate -- and not one row before the key is pressed.
    const std::string before = temp_path("menu-before.ppm");
    const std::string after = temp_path("menu-after.ppm");
    std::string err;
    ASSERT_EQ(run({"--headless", "--seed", "42", "--frames", "6", "--capture", before}, err), 0)
        << err;
    ASSERT_EQ(
        run({"--headless", "--seed", "42", "--frames", "6", "--key", "1", "f7", "--capture", after},
            err),
        0)
        << err;

    // The band the menu lives in: below the roster strip and the notice, above the SCRAP label and
    // the radar. Both frames are measured the same way, which is what makes the pair a proof.
    constexpr double kTopFraction = 45.0 / 720.0;
    constexpr double kBottomFraction = 560.0 / 720.0;
    // Only the menu's own text column (the left 15%, where the glyphs are), not the left 40%: with
    // the crosshair on bare ground the state row reads `SPACE Go Here` and a one-pixel WHITE line
    // runs from its bar down and across the frame to the spot (round 10, 2026-11-05), and a white
    // line is the live ink's colour, so across the wider band it joined the rows into one.
    constexpr double kMenuColumn = 0.15;
    const MenuRows empty
        = menu_rows_in_band(read_ppm(before), kTopFraction, kBottomFraction, kMenuColumn);
    const MenuRows menu
        = menu_rows_in_band(read_ppm(after), kTopFraction, kBottomFraction, kMenuColumn);
    EXPECT_EQ(empty.total(), 0) << "a frame with no menu must draw no rows in that band";
    EXPECT_EQ(menu.live, 6)
        << "SPACE, TAB, 1 FOLLOW ME, 2 GO TO NAV, 3 DEPLOY and 8 STANCE are the live rows";
    EXPECT_EQ(menu.dim, 1) << "`~` is dim: an undeployed recycler has nothing to rotate";
}

TEST_F(GameCliTest, TheGoHereLineIsDrawnInTheRealFrameWhenTheTanksAreSelectedOverGround) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    // Round 10 (2026-11-05): F1 selects the tanks, the crosshair is on bare ground, the state row
    // reads `SPACE Go Here` and a one-pixel white line runs from it to the spot. This is the wiring
    // from the app to the scene (`go_here_spot`), which no unit test reaches. Counted in the band
    // beyond the menu's glyphs (x from 25% to 40% of the width, where no text is), pure white only.
    const std::string before = temp_path("go-before.ppm");
    const std::string after = temp_path("go-after.ppm");
    std::string err;
    ASSERT_EQ(run({"--headless", "--seed", "42", "--frames", "6", "--capture", before}, err), 0)
        << err;
    ASSERT_EQ(
        run({"--headless", "--seed", "42", "--frames", "6", "--key", "1", "f1", "--capture", after},
            err),
        0)
        << err;
    const auto white_beyond_the_text = [](const Frame& frame) {
        int white = 0;
        const int top = static_cast<int>(45.0 / 720.0 * static_cast<double>(frame.height));
        const int bottom = static_cast<int>(560.0 / 720.0 * static_cast<double>(frame.height));
        const int left = static_cast<int>(0.25 * static_cast<double>(frame.width));
        const int right = static_cast<int>(0.4 * static_cast<double>(frame.width));
        for (int y = top; y < bottom; ++y) {
            for (int x = left; x < right; ++x) {
                const std::size_t at
                    = ((static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.width))
                       + static_cast<std::size_t>(x))
                      * 3U;
                white += (frame.rgb.at(at) == 255 && frame.rgb.at(at + 1U) == 255
                          && frame.rgb.at(at + 2U) == 255)
                             ? 1
                             : 0;
            }
        }
        return white;
    };
    EXPECT_EQ(white_beyond_the_text(read_ppm(before)), 0) << "nothing selected, no line";
    EXPECT_GT(white_beyond_the_text(read_ppm(after)), 100) << "the white line, a pixel wide";
}

TEST_F(GameCliTest, FailsWithAReasonWhenTheNamedGpuDoesNotExist) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    std::string err;
    const std::vector<std::string_view> args{"--headless", "--gpu", "not-a-real-gpu"};
    EXPECT_EQ(run(args, err), 4) << err;
    EXPECT_NE(err.find("not-a-real-gpu"), std::string::npos) << err;
}

TEST_F(GameCliTest, WithoutAHeadlessFlagAndWithNoDisplayItRefusesCleanly) {
    if (display_available()) {
        GTEST_SKIP() << "this machine has a display, so the no-display path cannot be exercised";
    }
    std::string err;
    const std::vector<std::string_view> args{"--frames", "1"};
    EXPECT_EQ(run(args, err), 4) << "a window that cannot be opened must be a clean refusal, not a "
                                    "crash and not a hang";
    EXPECT_FALSE(err.empty()) << "the refusal must say why";
}

/// THE MESH REACHES THE RADAR. The scene options are built inside the game loop, so a test cannot
/// capture them; what it can reach is the number the loop is built from, `kWorldViewRadiusTiles`.
/// A rig that set its own radius here would pin the rig, not the game.
TEST(WorldViewRadius, TheDrawnRadiusIsTheRadarReachSoAHostileAt39IsDrawnAndAt41IsNot) {
    using namespace protekt;
    EXPECT_EQ(app::kWorldViewRadiusTiles, game::kRadarRadiusTiles);

    constexpr std::uint64_t kSeed = 3;
    const auto available = [&](int hostile_offset) {
        sim::Sim world = sim::Sim::create(
            sim::Scenario{kSeed,
                          {{sim::UnitKind::Tank, sim::Side::Player, 100, 100},
                           {sim::UnitKind::Tank, sim::Side::Enemy, 100 + hostile_offset, 100}}});
        game::SceneOptions options;
        options.seed = kSeed;
        options.radius_tiles = app::kWorldViewRadiusTiles;
        options.viewer_unit = world.units().at(0).id;
        options.camera.x = 100.5F * game::kMetresPerTile; // over the viewer's tile
        options.camera.z = 100.5F * game::kMetresPerTile;
        const sim::Unit& hostile = world.units().at(1);
        return std::pair{!game::outside_drawn_radius(options, hostile),
                         game::available_to_viewer(world, options, hostile)};
    };
    EXPECT_EQ(available(39), (std::pair{true, true})) << "39 tiles out: drawn and in reach";
    EXPECT_EQ(available(41), (std::pair{false, false}))
        << "41 tiles out: neither drawn nor reached";
}

} // namespace

// ---- G21: THE EDIT MODE, through the game's own entry point ------------------------------------

namespace {

std::string proving_ground_text() {
    std::ifstream in(std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map",
                     std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// How many `--log-spawns` lines (one per unit of a battle that was built) `out` holds.
std::size_t spawn_lines(const std::string& out) {
    std::size_t count = 0;
    for (std::size_t at = out.find("tick 0 status unit"); at != std::string::npos;
         at = out.find("tick 0 status unit", at + 1)) {
        ++count;
    }
    return count;
}

} // namespace

TEST_F(GameCliTest, TheEditModeNeedsAMapFileToEditAndSaveTo) {
    std::string err;
    std::string out;
    EXPECT_EQ(run({"--headless", "--frames", "1", "--edit"}, err, &out), 2);
    EXPECT_NE(err.find("--edit needs --mapfile FILE"), std::string::npos) << err;
    EXPECT_TRUE(out.empty()) << out;
}

TEST_F(GameCliTest, TheScriptedClickAndLookRefuseWhatTheyCannotRead) {
    for (const std::vector<std::string_view>& bad :
         {std::vector<std::string_view>{"--click", "0", "left"},
          std::vector<std::string_view>{"--click", "3", "middle"},
          std::vector<std::string_view>{"--click", "3"},
          std::vector<std::string_view>{"--look", "2", "x", "0"},
          std::vector<std::string_view>{"--look", "0", "10", "0"}}) {
        std::string err;
        std::vector<std::string_view> args{"--headless", "--frames", "1"};
        args.insert(args.end(), bad.begin(), bad.end());
        EXPECT_EQ(run(args, err), 2) << bad.front();
        EXPECT_NE(err.find(std::string{bad.front()} + " wants"), std::string::npos) << err;
    }
}

TEST_F(GameCliTest, TheEditModeBuildsNoBattleAndWritesNothingUnasked) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string text = proving_ground_text();
    const std::string path = temp_path("still.map");
    {
        std::ofstream file(path, std::ios::binary);
        file << text;
    }
    const std::string capture = temp_path("still.ppm");
    std::string err;
    std::string out;
    // Raise twice under the crosshair, and leave without saving: the frames run out.
    ASSERT_EQ(run({"--headless", "--no-sound", "--edit",  "--mapfile", path,   "--frames",
                   "4",          "--width",    "64",      "--height",  "48",   "--click",
                   "2",          "left",       "--click", "3",         "left", "--log-spawns",
                   "--capture",  capture},
                  err, &out),
              0)
        << err;
    EXPECT_NE(out.find("edit mode on " + path), std::string::npos) << out;
    EXPECT_EQ(spawn_lines(out), 0U) << "a battle was built: " << out;
    EXPECT_NE(out.find("edit mode)"), std::string::npos) << out; // the capture's own line
    EXPECT_EQ(slurp(path), text); // an edit he did not save is not written
}

TEST_F(GameCliTest, F12InABattleOnNoMapFileSaysSoAndTheBattleGoesOn) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    std::string err;
    std::string out;
    ASSERT_EQ(run({"--headless", "--no-sound", "--frames", "3", "--width", "32", "--height", "24",
                   "--key", "2", "f12"},
                  err, &out),
              0)
        << err;
    EXPECT_NE(out.find("F12 edits a map file"), std::string::npos) << out;
    EXPECT_EQ(out.find("edit mode on"), std::string::npos) << out;
}

/// The text after `label` to the end of its line, or "" when the label is not in `out`.
std::string line_after(const std::string& out, const std::string& label) {
    const std::size_t at = out.find(label);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t from = at + label.size();
    return out.substr(from, out.find('\n', from) - from);
}

TEST_F(GameCliTest, TheEditModeStartsWhereTheBattleEyeWasWhenF12WasPressed) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string path = temp_path("where.map");
    {
        std::ofstream file(path, std::ios::binary);
        file << proving_ground_text();
    }
    std::string err;
    std::string out;
    // Drive and turn for a few frames so the eye is not the spawn's; F12 at frame 6.
    ASSERT_EQ(run({"--headless", "--no-sound", "--mapfile", path, "--frames", "8", "--width", "64",
                   "--height", "48", "--look", "2", "40", "0", "--key", "6", "f12"},
                  err, &out),
              0)
        << err;
    const std::string left = line_after(out, "the eye leaves the battle at ");
    const std::string began = line_after(out, "edit mode starts at ");
    ASSERT_FALSE(left.empty()) << out;
    // G77: the PLACE and heading are the battle's; the height and pitch are the editor's own.
    const auto field = [](const std::string& line, const std::string& key) {
        std::istringstream words(line);
        std::string word;
        while (words >> word) {
            if (word == key) {
                double value = 0;
                words >> value;
                return value;
            }
        }
        return 1.0e9;
    };
    for (const char* key : {"x", "z", "yaw"}) {
        EXPECT_EQ(field(began, key), field(left, key)) << key << ": " << out;
    }
    EXPECT_NEAR(field(began, "pitch"), -0.75, 1.0e-3) << out;
    EXPECT_GT(field(began, "y"), field(left, "y") + 20.0) << out;
}

TEST_F(GameCliTest, F12IsTheDoorFromTheBattleIntoTheEditModeAndBackOntoTheSavedFile) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string text = proving_ground_text();
    const std::string path = temp_path("door.map");
    {
        std::ofstream file(path, std::ios::binary);
        file << text;
    }
    std::string err;
    std::string out;
    // Frame 2: F12 out of the battle. Frames 4-5: two raises in the edit mode. Frame 7: F12 again,
    // which saves and plays. Frame 9: the frames run out in the second battle.
    ASSERT_EQ(run({"--headless", "--no-sound", "--mapfile", path,   "--frames",    "9",
                   "--width",    "64",         "--height",  "48",   "--key",       "2",
                   "f12",        "--click",    "4",         "left", "--click",     "5",
                   "left",       "--key",      "7",         "f12",  "--log-spawns"},
                  err, &out),
              0)
        << err;
    const std::size_t left_battle = out.find("leaving the battle for the edit mode");
    const std::size_t editing = out.find("edit mode on " + path);
    const std::size_t playing = out.find("F12, so playing " + path + " as saved");
    ASSERT_NE(left_battle, std::string::npos) << out;
    ASSERT_NE(editing, std::string::npos) << out;
    ASSERT_NE(playing, std::string::npos) << out;
    EXPECT_LT(left_battle, editing);
    EXPECT_LT(editing, playing);
    // Two battles were built -- before the door and after it -- and the same units both times:
    // the edit changed the ground, not who plays on it.
    EXPECT_EQ(spawn_lines(out) % 2, 0U) << out;
    EXPECT_GT(spawn_lines(out), 0U) << out;
    // The file is the edit, saved through the round trip's writer.
    const protekt::app::MapParse saved = protekt::app::load_map_file(path);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_NE(slurp(path), text);
    EXPECT_EQ(slurp(path), protekt::app::write_map(saved.map));
}

/// Every line of `out` that holds `needle`, in order.
std::vector<std::string> lines_with(const std::string& out, const std::string& needle) {
    std::vector<std::string> found;
    std::istringstream text(out);
    for (std::string line; std::getline(text, line);) {
        if (line.find(needle) != std::string::npos) {
            found.push_back(line);
        }
    }
    return found;
}

// G159, his acceptance: into the editor from a battle, change the ground, ESC twice, and he is back
// in a battle on the map as it was saved, with the file on disk untouched. F12 beside it is the
// control: the same edit, SAVED, is a different ground under the second battle.
TEST_F(GameCliTest, EscapeTwiceInTheEditModeDiscardsAndPlaysTheFileAsItWas) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string text = proving_ground_text();
    for (const bool discard : {true, false}) {
        const std::string path = temp_path(discard ? "discard.map" : "keep.map");
        {
            std::ofstream file(path, std::ios::binary);
            file << text;
        }
        std::string err;
        std::string out;
        // Frame 2: F12 out of the battle. Frame 4: a raise. Frames 6 and 7: the way out. The edit
        // mode begins looking down on the ground north of the seat, and the whole map is logged.
        std::vector<std::string> words{"--headless",
                                       "--no-sound",
                                       "--mapfile",
                                       path,
                                       "--frames",
                                       "9",
                                       "--width",
                                       "64",
                                       "--height",
                                       "48",
                                       "--key",
                                       "2",
                                       "f12",
                                       "--click",
                                       "4",
                                       "left",
                                       "--key",
                                       "6",
                                       discard ? "escape" : "f12"};
        if (discard) {
            words.insert(words.end(), {"--key", "7", "escape"});
        }
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                words.insert(words.end(), {"--log-tile", std::to_string(x), std::to_string(y)});
            }
        }
        const std::vector<std::string_view> args(words.begin(), words.end());
        ASSERT_EQ(run(args, err, &out), 0) << err;
        const std::vector<std::string> ground = lines_with(out, "tick 0 tile ");
        ASSERT_EQ(ground.size(), 2U * 64U * 64U) << "two battles were built";
        const auto half = ground.begin() + std::ssize(ground) / 2;
        const bool same = std::equal(ground.begin(), half, half);
        EXPECT_EQ(same, discard) << "the second battle's ground";
        EXPECT_EQ(slurp(path) == text, discard);
        EXPECT_EQ(lines_with(out, "ESC again discards them").size(), discard ? 1U : 0U);
        EXPECT_EQ(lines_with(out, "Escape, so the edits are discarded, playing " + path).size(),
                  discard ? 1U : 0U);
        EXPECT_TRUE(lines_with(out, "quitting").empty());
    }
}

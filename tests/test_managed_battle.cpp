// G176: THE MANAGER TAKES COMMAND. A mission whose `mission.toml` has a `[doctrine.SIDE]` runs a
// manager for each scripted side that has one -- in the game, in a watch, in a dump and after a
// load -- and the same mission is the same battle every time.
#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/cli.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/watch.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

int protekt_fuzz_dump(const std::uint8_t* data, std::size_t size);

namespace {

namespace fs = std::filesystem;
using namespace protekt;

constexpr const char* kTsanReason
    = "the Vulkan driver races inside itself under ThreadSanitizer; see docs/PLAN.md";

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

std::size_t count_of(const std::string& text, std::string_view part) {
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}

std::string slurp(const fs::path& path) {
    std::string text;
    EXPECT_TRUE(app::read_file(path, text)) << path;
    return text;
}

using Files = std::map<std::string, std::string>;

const std::string kUnits = R"([[human.group]]
kind = "tank"
player = true
dx = 8
dy = 2

[[human.group]]
kind = "tank"
count = 3
dx = 8
dy = 6

[[human.group]]
kind = "recycler"
count = 1
dx = -3
dy = -3

[[human.group]]
kind = "scavenger"
count = 1
dx = 1
dy = -3

[[alien.group]]
kind = "tank"
count = 4
dx = 8
dy = 2

[[alien.group]]
kind = "recycler"
count = 1
dx = -3
dy = -3

[[alien.group]]
kind = "scavenger"
count = 1
dx = 1
dy = -3

)";

/// The plan it opens with: neither side goes anywhere by itself.
const std::string kOpening = kUnits + R"([script.human]
[[script.human.waves]]
name = "later"
at = 90000
to = "enemy"
units = ["scout"]

[script.alien]
[[script.alien.waves]]
name = "later"
at = 90000
to = "enemy"
units = ["scout"]
)";

/// A plan that sends two tanks at the enemy `delay` ticks after it goes live.
std::string push(int delay) {
    return "[script.economy]\nmine = true\n[script.groups.strike]\nunits = [\"tank\", \"tank\"]\n"
           "[[script.waves]]\nname = \"push\"\ndelay = "
           + std::to_string(delay) + "\nwho = \"strike\"\nto = \"enemy\"\n";
}

std::string doctrine(const std::string& side, const std::string& when, int dwell = 600) {
    return "[doctrine." + side + "]\nstart = \"10_open\"\ndefault = \"20_home\"\ndwell = "
           + std::to_string(dwell) + "\nwhen = [" + when + "]\n";
}

const std::string kRules = "\"attacked -> 20_home\", \"wave_sent -> 30_push\", "
                           "\"plan_done -> 20_home\", \"alien_seen -> 30_push\"";
const std::string kSmallArmy = "[thresholds.human]\narmy = 2\n[thresholds.alien]\narmy = 2\n";

Files managed(const std::string& mission_toml) {
    // The ground of `missions/easy` with the alien base moved from (147,166) to fifty tiles from
    // the human's (25,45): they meet in seconds, and planning long roads is what a battle costs.
    std::string map = slurp(fs::path(PROTEKT_SOURCE_DIR) / "missions" / "easy" / "map.map");
    const std::string far = "x = 147\ny = 166\n";
    EXPECT_NE(map.find(far), std::string::npos);
    map.replace(map.find(far), far.size(), "x = 75\ny = 60\n");
    return {{"map.map", map},
            {"mission.toml", mission_toml},
            {"active.toml", kOpening},
            {"states/10_open.toml", push(300)},
            {"states/20_home.toml", push(700)},
            {"states/30_push.toml", push(0)}};
}
Files both_managed() {
    return managed(doctrine("human", kRules, 900) + doctrine("alien", kRules) + kSmallArmy);
}

/// Ticks a frame: not a multiple of the thirty between two thinks, so no dump below is taken on
/// one, and drawing (what a headless run costs) is rare.
constexpr std::uint32_t kPace = 250;

class ManagedBattle : public ::testing::Test {
protected:
    void SetUp() override {
        if (kUnderThreadSanitizer) {
            GTEST_SKIP() << kTsanReason;
        }
        static int counter = 0;
        root_ = fs::temp_directory_path()
                / ("protekt-g176-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
        fs::create_directories(root_);
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }

    /// THE ASSET NOTICE IS NOT THIS TEST'S SUBJECT.  The game says on stderr when it falls back to
    /// the embedded atlas, and which directory it searched depends on where ctest runs.  Every
    /// stderr assertion below is about the PLAN, so those lines are dropped here, once.
    static std::string without_asset_notices(const std::string& text) {
        std::string kept;
        std::istringstream lines{text};
        std::string line;
        while (std::getline(lines, line)) {
            if (line.rfind("protekt: no usable assets/", 0) == 0) {
                continue;
            }
            kept += line;
            kept += '\n';
        }
        return kept;
    }

    static Ran game(std::uint32_t frames, const std::vector<std::string>& extra,
                    std::uint32_t pace = kPace) {
        std::vector<std::string> words{"--headless",        "--no-sound",
                                       "--width",           "32",
                                       "--height",          "24",
                                       "--slow-frame-ms",   "0",
                                       "--frames",          std::to_string(frames),
                                       "--ticks-per-frame", std::to_string(pace)};
        words.insert(words.end(), extra.begin(), extra.end());
        const std::vector<std::string_view> args(words.begin(), words.end());
        std::ostringstream out;
        std::ostringstream err;
        const int code = app::run_game_cli(args, out, err);
        return {code, out.str(), without_asset_notices(err.str())};
    }

    /// `files` as the mission directory `name`; its path.
    [[nodiscard]] std::string mission(const Files& files, const std::string& name = "m") const {
        const fs::path dir = root_ / name;
        for (const auto& [file, text] : files) {
            fs::create_directories((dir / file).parent_path());
            std::ofstream(dir / file, std::ios::binary) << text;
        }
        return dir.string();
    }

    /// Plays `frames` frames; "tick T, hash H" as the last line says it.
    std::string end_of(std::uint32_t frames, std::vector<std::string> words, Ran* ran = nullptr,
                       std::uint32_t pace = kPace) {
        words.insert(words.end(), {"--capture", (root_ / "last.ppm").string()});
        const Ran played = game(frames, words, pace);
        EXPECT_EQ(played.code, 0) << played.err;
        if (ran != nullptr) {
            *ran = played;
        }
        const std::size_t at = played.out.rfind("tick ");
        return at == std::string::npos ? std::string{} : played.out.substr(at);
    }

    /// The dump taken at `tick` into `dir`.
    static fs::path dump_at(const fs::path& dir, sim::Tick tick) {
        const std::string wanted = "-tick" + std::to_string(tick) + ".txt";
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.path().string().ends_with(wanted)) {
                return entry.path();
            }
        }
        ADD_FAILURE() << "no dump at tick " << tick << " in " << dir;
        return {};
    }
    [[nodiscard]] fs::path fresh(const std::string& name) const {
        fs::create_directories(root_ / name);
        return root_ / name;
    }

    fs::path root_;
};

app::Dump parsed(const std::string& text) {
    std::string error;
    std::optional<app::Dump> dump = app::parse_dump(text, &error);
    EXPECT_TRUE(dump.has_value()) << error;
    return dump.value_or(app::Dump{});
}

// ------------------------------------------------------------------------- the battle

/// HIS ACCEPTANCE: two managed sides, each changes its mind and says why; the dump key; the load;
/// and the battle goes on the way it would have, 5000 ticks more. Once from the middle of the
/// battle and once from inside a dwell with something remembered.
TEST_F(ManagedBattle, AWatchedOneIsOneBattleAndALoadedDumpGoesOnAsItWouldHave) {
    const std::string dir = mission(both_managed());
    const fs::path dumps = fresh("dumps");
    const std::vector<std::string> watch{"--watch", "--scenario", dir};
    std::vector<std::string> saving = watch;
    // At 1750 the humans are inside a dwell with a `wave_sent` remembered, and act on it at 1800.
    saving.insert(saving.end(), {"--key", "6", "p", "--key", "8", "p", "--key", "10", "p",
                                 "--dump-dir", dumps.string()});
    Ran whole;
    const std::string end = end_of(29, saving, &whole);
    ASSERT_NE(end.find("tick 7250, hash "), std::string::npos) << whole.out;
    EXPECT_EQ(end_of(29, watch), end) << "two runs of one mission";
    for (const char* side : {"HUMAN", "ALIEN"}) {
        EXPECT_GE(count_of(whole.out, std::string(side) + " goes to "), 3U) << whole.out;
        EXPECT_TRUE(whole.said(std::string(side) + " goes to 10_open (start)")) << whole.out;
    }
    EXPECT_TRUE(whole.said("tick 1800: HUMAN goes to 30_push (wave_sent)")) << whole.out;
    EXPECT_TRUE(whole.said("tick 2700: HUMAN goes to 20_home (attacked)")) << whole.out;

    for (const sim::Tick tick : {1250U, 1750U, 2250U}) {
        SCOPED_TRACE(tick);
        const auto rest = static_cast<std::uint32_t>((7250 - tick) / kPace);
        Ran loaded;
        EXPECT_EQ(end_of(rest, {"--load", dump_at(dumps, tick).string()}, &loaded), end);
        EXPECT_EQ(loaded.err, "");
    }
}

/// The same from the chair, where a frame may hold many ticks or none: the manager and its
/// commander are asked once a tick whatever the frame pace.
TEST_F(ManagedBattle, APlayedOneIsOneBattleAtAnyPaceAndSurvivesALoad) {
    const std::string dir = mission(both_managed());
    const fs::path dumps = fresh("dumps");
    Ran whole;
    const std::string end
        = end_of(24, {"--scenario", dir, "--key", "5", "p", "--dump-dir", dumps.string()}, &whole);
    ASSERT_NE(end.find("tick 6000, hash "), std::string::npos) << whole.out;
    // (Before they meet: his own tank is told to stay where it is once a FRAME, and that is his
    // input.) The enemy's wave goes at tick 300, which only one of the two paces draws.
    EXPECT_EQ(end_of(6, {"--scenario", dir}, nullptr, 75),
              end_of(2, {"--scenario", dir}, nullptr, 225))
        << "seventy-five ticks a frame";
    Ran loaded;
    EXPECT_EQ(end_of(20, {"--load", dump_at(dumps, 1000).string()}, &loaded), end);
    EXPECT_EQ(loaded.err, "");
    // The enemy's mind is not told to the one who fights it; the trace, asked for, has it.
    for (const Ran& ran : {whole, loaded}) {
        for (const char* secret : {"10_open", "20_home", "30_push", "goes to"}) {
            EXPECT_FALSE(ran.said(secret)) << ran.out;
        }
    }
    const fs::path trace = root_ / "trace.txt";
    (void)end_of(8, {"--scenario", dir, "--script-trace", trace.string()});
    const std::string lines = slurp(trace);
    EXPECT_NE(lines.find("[0] manager: 10_open (start)\n"), std::string::npos) << lines;
    EXPECT_NE(lines.find("manager: 10_open -> 20_home (attacked), after "), std::string::npos)
        << lines;
}

TEST_F(ManagedBattle, TheSimulatorReplaysAWatchedDumpAndBothSidesAreDerivedAgain) {
    const fs::path dumps = fresh("dumps");
    const Ran ran = game(9, {"--watch", "--scenario", mission(both_managed()), "--key", "9", "p",
                             "--dump-dir", dumps.string()});
    ASSERT_EQ(ran.code, 0) << ran.err;
    const std::string path = dump_at(dumps, 2000).string();
    const std::vector<std::string_view> args{"--dump", path};
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(app::run_cli(args, out, err), 0) << err.str();
    const app::Dump dump = parsed(slurp(path));
    ASSERT_GE(dump.script_versions.size(), 4U);
    const app::DumpReplay again = app::rederive_dump(dump);
    EXPECT_TRUE(again.ok) << again.error;
    EXPECT_EQ(again.hash, dump.hash);
}

TEST_F(ManagedBattle, TheDrivenSideHasNoManagerFromEitherChair) {
    const auto end = [&](const std::string& settings, const std::string& name, bool alien) {
        const fs::path dumps = fresh("dumps-" + name);
        std::vector<std::string> words{
            "--scenario",  mission(managed(settings), name), "--key", "8", "p", "--dump-dir",
            dumps.string()};
        if (alien) {
            words.emplace_back("--alien");
        }
        const std::string hash = end_of(10, words);
        const bool block
            = slurp(dump_at(dumps, 1750)).find("\nbegin managers ") != std::string::npos;
        return hash + (block ? "managed" : "plain");
    };
    const std::string human = doctrine("human", kRules);
    const std::string alien = doctrine("alien", kRules);
    const std::string from_human = end("", "none-h", false);
    const std::string from_alien = end("", "none-a", true);
    EXPECT_NE(from_human.find("plain"), std::string::npos);
    EXPECT_EQ(end(human, "own-h", false), from_human) << "he drives the humans himself";
    EXPECT_EQ(end(alien, "own-a", true), from_alien) << "he drives the aliens himself";
    EXPECT_NE(end(alien, "other-h", false).find("managed"), std::string::npos);
    EXPECT_NE(end(human, "other-a", true).find("managed"), std::string::npos);
}

/// The ground can refuse a state only when it is swapped in: this one's point is in the water.
TEST_F(ManagedBattle, AStateThatWillNotApplyLeavesThePlanLiveAndIsSaidOnce) {
    const std::string bad = "[script.points]\nlake = [96, 140]\n[[script.holds]]\nat = \"lake\"\n"
                            "units = [\"tank\"]\n";
    Files files = managed(doctrine("alien", "\"wave_sent -> 40_bad\""));
    files["states/40_bad.toml"] = bad;
    Files without = managed(doctrine("alien", ""));
    const fs::path dumps = fresh("dumps");
    Ran ran;
    const std::string end = end_of(20,
                                   {"--watch", "--scenario", mission(files, "bad"), "--key", "10",
                                    "p", "--dump-dir", dumps.string()},
                                   &ran);
    EXPECT_EQ(end, end_of(20, {"--watch", "--scenario", mission(without, "without")}))
        << "the refused state must leave nothing behind";
    EXPECT_EQ(count_of(ran.err, "40_bad"), 1U) << ran.err;
    EXPECT_TRUE(ran.warned("lake")) << ran.err;
    EXPECT_TRUE(ran.warned("10_open")) << "it says what stays: " << ran.err;
    // And a load refuses it again without a word: the save's battle did the same.
    Ran loaded;
    EXPECT_EQ(end_of(11, {"--load", dump_at(dumps, 2250).string()}, &loaded), end);
    EXPECT_EQ(loaded.err, "");
}

TEST_F(ManagedBattle, AMissionWithNoDoctrineIsTheTwoFilesToTheByte) {
    Files files = managed(kSmallArmy);
    const std::string dir = mission(files);
    const auto dump = [&](const std::string& name, std::vector<std::string> words) {
        const fs::path dumps = fresh(name);
        words.insert(words.end(), {"--key", "4", "p", "--dump-dir", dumps.string()});
        EXPECT_EQ(game(4, words).code, 0);
        return slurp(dump_at(dumps, 750));
    };
    const std::string by_dir = dump("dir", {"--scenario", dir});
    EXPECT_TRUE(
        by_dir
        == dump("pair", {"--mapfile", dir + "/map.map", "--scenario", dir + "/active.toml"}));
    for (const char* added : {"\nwatch ", "\nbegin managers", "\nbegin script-versions"}) {
        EXPECT_EQ(by_dir.find(added), std::string::npos) << added;
    }
}

TEST_F(ManagedBattle, WatchScriptBesideADoctrineIsRefusedByName) {
    const std::string dir = mission(both_managed());
    for (const std::vector<std::string>& words :
         std::vector<std::vector<std::string>>{{"--scenario", dir, "--watch-script"},
                                               {"--watch", "--watch-script", "--scenario", dir}}) {
        const Ran ran = game(1, words);
        EXPECT_EQ(ran.code, 2);
        EXPECT_EQ(ran.out, "");
        EXPECT_TRUE(ran.warned("--watch-script")) << ran.err;
        EXPECT_TRUE(ran.warned("[doctrine.")) << ran.err;
        EXPECT_TRUE(ran.warned("two hands on one plan")) << ran.err;
    }
}

// ------------------------------------------------------------------------- beside a record

/// A save whose record is not what this build's manager would do: it is held to the record, and
/// whoever loads it is told, once a side. The strict reader refuses it, naming the tick.
TEST_F(ManagedBattle, AManagerThatChoosesOtherwiseThanTheRecordWarns) {
    const fs::path dumps = fresh("dumps");
    const Ran ran = game(9, {"--watch", "--scenario", mission(both_managed()), "--key", "9", "p",
                             "--dump-dir", dumps.string()});
    ASSERT_EQ(ran.code, 0) << ran.err;
    const std::string text = slurp(dump_at(dumps, 2000));
    const auto changed = [&](const std::string& from, const std::string& to) {
        std::string other = text;
        EXPECT_EQ(count_of(other, from), 1U) << from;
        other.replace(other.find(from), from.size(), to);
        const fs::path path = root_ / "changed.txt";
        std::ofstream(path, std::ios::binary) << other;
        return path.string();
    };
    // The humans' dwell of 900 made 990 (the same number of bytes): they would change later.
    const std::string later = changed("dwell = 900", "dwell = 990");
    const Ran loaded = game(1, {"--load", later});
    EXPECT_EQ(loaded.code, 0) << loaded.err;
    EXPECT_EQ(count_of(loaded.err, "WARNING"), 1U) << loaded.err;
    EXPECT_TRUE(loaded.warned("at tick 900 the human side's manager stays in 10_open (start), and "
                              "in the record it goes to 20_home"))
        << loaded.err;
    EXPECT_TRUE(loaded.said("matches the save")) << "the orders are the record's: " << loaded.out;
    const app::DumpReplay strict = app::rederive_dump(parsed(slurp(later)));
    EXPECT_FALSE(strict.ok);
    EXPECT_NE(strict.error.find("tick 900"), std::string::npos) << strict.error;
    // And one that would change sooner than the record says.
    const Ran sooner = game(1, {"--load", changed("dwell = 600", "dwell = 540")});
    EXPECT_TRUE(sooner.warned("at tick 540 the alien side's manager goes to 20_home (attacked), "
                              "and in the record it stays in 10_open (start)"))
        << sooner.err;
}

// ------------------------------------------------------------------------- what he sees

/// The rows under the status line, in the letters the HUD's font has.
TEST(ManagedWatch, TheNoticeSaysEachManagedSidesStateAndTheRuleThatChoseIt) {
    app::ManagedMission mission;
    mission.settings = doctrine("alien", kRules);
    for (const auto& [name, plan] : both_managed()) {
        if (name.starts_with("states/")) {
            mission.states.push_back(app::StatePlan{name.substr(7, name.size() - 12), plan});
        }
    }
    ASSERT_EQ(app::read_managed(mission), "");
    sim::ScenarioData data = app::load_scenario_data(kOpening).data;
    sim::choose_watch_scripts(data);
    app::WatchSetup setup;
    setup.seed = 42;
    setup.bases = sim::base_tiles(42, data);
    app::Watcher watcher(sim::Sim::create(sim::skirmish(42, data)), data.player_script, data.script,
                         setup);
    std::ostringstream out;
    std::ostringstream err;
    watcher.manage(mission, "", out, err);
    (void)watcher.advance(1);
    EXPECT_EQ(watcher.notice(), watcher.status_line() + "\nALIEN 10 OPEN - START");
    (void)watcher.advance(600);
    EXPECT_EQ(watcher.notice().rfind(watcher.status_line() + "\nALIEN 30 PUSH - WAVE SENT", 0), 0U)
        << watcher.notice() << out.str();
    EXPECT_EQ(err.str(), "");
}

// ------------------------------------------------------------------------- the dump's own text

/// One small managed dump, with a change of each side in it.
class ManagedDump : public ManagedBattle {
protected:
    void SetUp() override {
        ManagedBattle::SetUp();
        if (IsSkipped()) {
            return;
        }
        const fs::path dumps = fresh("dumps");
        const Ran ran = game(7, {"--watch", "--scenario", mission(both_managed()), "--key", "7",
                                 "p", "--dump-dir", dumps.string()});
        ASSERT_EQ(ran.code, 0) << ran.err;
        text_ = slurp(dump_at(dumps, 1500));
    }

    /// `text_` with `from` made `to` inside the block `name`, whose byte count follows.
    [[nodiscard]] std::string with(const std::string& name, const std::string& from,
                                   const std::string& to) const {
        const std::size_t head = text_.find("\nbegin " + name + " ");
        EXPECT_NE(head, std::string::npos) << name;
        if (head == std::string::npos) {
            return text_;
        }
        const std::size_t body = text_.find('\n', head + 1) + 1;
        const std::size_t close = text_.find("\nend " + name + "\n", body);
        std::string inside = text_.substr(body, close - body);
        const std::size_t at = inside.find(from);
        EXPECT_NE(at, std::string::npos) << from << " is not in " << name;
        if (at != std::string::npos) {
            inside.replace(at, from.size(), to);
        }
        return text_.substr(0, head) + "\nbegin " + name + " " + std::to_string(inside.size())
               + "\n" + inside + text_.substr(close);
    }
    static int feed(const std::string& text) {
        const std::vector<std::uint8_t> bytes(text.begin(), text.end());
        return protekt_fuzz_dump(bytes.data(), bytes.size());
    }

    std::string text_;
};

TEST_F(ManagedDump, SaysEachVersionsSideAndState) {
    EXPECT_NE(text_.find("\nwatch 1\n"), std::string::npos);
    const app::Dump dump = parsed(text_);
    ASSERT_GE(dump.script_versions.size(), 4U);
    EXPECT_NE(text_.find("version 0 " + std::to_string(push(300).size()) + " human 10_open\n"),
              std::string::npos);
    EXPECT_NE(text_.find("version 0 " + std::to_string(push(300).size()) + " alien 10_open\n"),
              std::string::npos);
}

TEST_F(ManagedDump, HostileBlocksAreRefusedByName) {
    const std::string size = std::to_string(push(300).size());
    struct Hostile {
        std::string block;
        std::string from;
        std::string to;
        std::string why;
    };
    const std::vector<Hostile> hostile{
        {"script-versions", " human 10_open", " martian 10_open", "martian"},
        {"script-versions", " human 10_open", " human", "version"},
        {"script-versions", " human 10_open", " human 10_open x", "version"},
        {"script-versions", " human 10_open", " human ../10_open", "../10_open"},
        {"script-versions", " human 10_open", " human 99_none", "99_none"},
        {"script-versions", " human 10_open", "", "side"},
        {"script-versions", "version 0 " + size, "version 0 99999999", "bytes"},
        {"managers", "mission ", "misson ", "misson"},
        {"managers", "mission ", "mission 9", "mission"},
        {"managers", "mission ", "mission -", "mission"},
        {"managers", "state 10_open ", "state 10.open ", "10.open"},
        {"managers", "state 10_open ", "state 20_home ", "20_home"},
        {"managers", "state 10_open ", "state 11_open ", "10_open"},
        {"managers", "state 10_open " + size, "state 10_open 18446744073709551615", "10_open"},
        {"managers", "state 10_open " + size, "state 10_open 1", "10_open"},
        {"managers", "start = \"10_open\"", "start = \"10_shut\"", "10_shut"},
        {"managers", "wave_sent ->", "wave_sunk ->", "wave_sunk"},
        {"managers", "army = 2", "army = 0", "army"},
    };
    for (const Hostile& bad : hostile) {
        SCOPED_TRACE(bad.from + " => " + bad.to);
        const std::string text = with(bad.block, bad.from, bad.to);
        std::string error;
        EXPECT_FALSE(app::parse_dump(text, &error).has_value());
        EXPECT_NE(error.find(bad.why), std::string::npos) << error;
        EXPECT_EQ(feed(text), 0);
    }
    // The two blocks need each other, and one of each is all there is.
    const auto cut = [this](const std::string& name) {
        const std::size_t head = text_.find("\nbegin " + name + " ");
        const std::string close = "\nend " + name + "\n";
        const std::size_t end = text_.find(close, head) + close.size() - 1;
        return std::pair{text_.substr(0, head) + text_.substr(end), text_.substr(head, end - head)};
    };
    const auto [without, block] = cut("managers");
    std::string error;
    EXPECT_FALSE(app::parse_dump(without, &error).has_value()) << "versions of a side, no manager";
    EXPECT_NE(error.find("managers"), std::string::npos) << error;
    std::string twice = text_;
    twice.insert(twice.find("\nbegin managers "), block);
    EXPECT_FALSE(app::parse_dump(twice, &error).has_value());
    std::string played = text_;
    played.erase(played.find("\nwatch 1"), 8);
    EXPECT_FALSE(app::parse_dump(played, &error).has_value())
        << "a dump of a chair whose driven side has a manager";
}

TEST_F(ManagedDump, EveryTruncationAndFlippedBytesAreSurvived) {
    // The map is most of the bytes and nothing new: what is cut and flipped is the rest.
    const std::size_t map = text_.find("\nbegin map-text ");
    const std::size_t after = text_.find("\nend map-text\n");
    ASSERT_NE(after, std::string::npos);
    std::string small = text_.substr(0, map) + text_.substr(after + 13);
    small.replace(small.find("\nmap /"),
                  small.find('\n', small.find("\nmap /") + 1) - small.find("\nmap /"),
                  "\nmap none");
    ASSERT_EQ(feed(small), 0);
    std::string error;
    ASSERT_TRUE(app::parse_dump(small, &error).has_value()) << error;
    const std::size_t from = small.find("\nbegin script-versions ");
    ASSERT_NE(from, std::string::npos);
    const std::size_t to = small.find("\nbegin commands ");
    for (std::size_t n = from; n <= to; n += 7) {
        ASSERT_EQ(feed(small.substr(0, n)), 0) << "truncation at " << n;
    }
    std::uint64_t state = 0x6176ULL;
    const auto next = [&state] {
        state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
        return state >> 33U;
    };
    for (int i = 0; i < 400; ++i) {
        std::string text = small;
        for (int flips = 0; flips < 3; ++flips) {
            text.at(from + (next() % (to - from))) = static_cast<char>(next() & 0xFFU);
        }
        ASSERT_EQ(feed(text), 0) << "mutation " << i;
    }
}

} // namespace

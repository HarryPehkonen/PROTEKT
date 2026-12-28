// G161: `protekt-game --scenario DIR` -- a mission DIRECTORY is a way of finding files, not a new
// set of rules: it plays the battle its `map.map` and its plan play as `--mapfile` + `--scenario`,
// and a directory missing a piece is refused with the file it looked for.
#include <gtest/gtest.h>

#include <unistd.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/cli.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using namespace protekt;

constexpr const char* kTsanReason
    = "the Vulkan driver races inside itself under ThreadSanitizer; see docs/PLAN.md";

struct Ran {
    int code{};
    std::string out;
    std::string err;
};

class MissionDir : public ::testing::Test {
protected:
    void SetUp() override {
        static int counter = 0;
        root_ = fs::temp_directory_path()
                / ("protekt-g161-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
        fs::create_directories(root_);
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }

    static Ran game(std::uint32_t frames, const std::vector<std::string>& extra) {
        std::vector<std::string> words{
            "--headless", "--no-sound", "--width",  "32",
            "--height",   "24",         "--frames", std::to_string(frames)};
        words.insert(words.end(), extra.begin(), extra.end());
        const std::vector<std::string_view> args(words.begin(), words.end());
        std::ostringstream out;
        std::ostringstream err;
        const int code = app::run_game_cli(args, out, err);
        return {code, out.str(), err.str()};
    }

    /// A mission directory holding these files, each with these bytes.
    struct File {
        std::string name;
        std::string text;
    };
    [[nodiscard]] fs::path mission(std::initializer_list<File> files) const {
        const fs::path dir = root_ / "m";
        fs::remove_all(dir);
        fs::create_directories(dir);
        for (const File& file : files) {
            const fs::path path = dir / file.name;
            fs::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << file.text;
        }
        return dir;
    }

    static std::string slurp(const fs::path& path) {
        std::string text;
        EXPECT_TRUE(app::read_file(path, text)) << path;
        return text;
    }

    /// The tick and hash the capture line says the battle stands at after `frames` frames of 30
    /// ticks: drawing is what costs, so few frames and a battle of ten seconds.
    [[nodiscard]] std::string hash_after(std::uint32_t frames,
                                         std::vector<std::string> words) const {
        words.insert(words.end(),
                     {"--ticks-per-frame", "30", "--capture", (root_ / "last.ppm").string()});
        const Ran ran = game(frames, words);
        EXPECT_EQ(ran.code, 0) << ran.err;
        const std::size_t at = ran.out.rfind("tick ");
        EXPECT_NE(at, std::string::npos) << ran.out;
        return at == std::string::npos ? std::string{} : ran.out.substr(at);
    }

    /// Refused before anything ran, by a sentence holding every one of `parts`.
    static void refused(const std::vector<std::string>& words,
                        const std::vector<std::string>& parts) {
        const Ran ran = game(1, words);
        EXPECT_EQ(ran.code, 2) << ran.err;
        EXPECT_TRUE(ran.out.empty()) << "no game was played: " << ran.out;
        for (const std::string& part : parts) {
            EXPECT_NE(ran.err.find(part), std::string::npos)
                << "wanted '" << part << "' in: " << ran.err;
        }
    }

    fs::path root_;
};

const fs::path kEasy = fs::path(PROTEKT_SOURCE_DIR) / "missions" / "easy";
const std::string kEasyMap = (kEasy / "map.map").string();
const std::string kEasyPlan = (kEasy / "scenarios" / "1_start.toml").string();

/// A plan of its own, unlike `missions/easy`'s, so the two cannot be mistaken for each other.
constexpr const char* kOtherPlan = "[[group]]\nkind = \"tank\"\ncount = 2\ndx = 8\ndy = 2\n";

TEST_F(MissionDir, PlaysTheSameBattleAsItsTwoFiles) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string pair = hash_after(10, {"--mapfile", kEasyMap, "--scenario", kEasyPlan});
    EXPECT_EQ(hash_after(10, {"--scenario", kEasy.string()}), pair);
    EXPECT_EQ(hash_after(10, {"--scenario", kEasy.string() + "/"}), pair) << "a trailing slash";
    EXPECT_NE(hash_after(10, {"--scenario", kEasyPlan}), pair)
        << "the file form takes no map from the directory it stands in";
}

TEST_F(MissionDir, WatchesTheSameBattleAsItsTwoFiles) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    EXPECT_EQ(hash_after(10, {"--watch", "--scenario", kEasy.string()}),
              hash_after(10, {"--watch", "--mapfile", kEasyMap, "--scenario", kEasyPlan}));
}

TEST_F(MissionDir, ItsDumpIsTheTwoFilesDumpAndReplays) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const auto dump_of = [&](const std::string& name, std::vector<std::string> words) {
        const fs::path dir = root_ / name;
        fs::create_directories(dir);
        words.insert(words.end(), {"--key", "41", "p", "--dump-dir", dir.string()});
        const Ran ran = game(41, words);
        EXPECT_EQ(ran.code, 0) << ran.err;
        const fs::directory_iterator found(dir);
        EXPECT_NE(found, fs::directory_iterator{}) << "no dump: " << ran.out;
        return found == fs::directory_iterator{} ? fs::path{} : found->path();
    };
    const fs::path by_dir = dump_of("dir", {"--scenario", kEasy.string()});
    const fs::path by_pair = dump_of("pair", {"--mapfile", kEasyMap, "--scenario", kEasyPlan});
    ASSERT_FALSE(by_dir.empty());
    ASSERT_FALSE(by_pair.empty());
    EXPECT_TRUE(slurp(by_dir) == slurp(by_pair)) << "the two dumps are not the same bytes";
    const std::string path = by_dir.string();
    const std::vector<std::string_view> args{"--dump", path};
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(app::run_cli(args, out, err), 0) << err.str();
}

TEST_F(MissionDir, ActiveTomlIsThePlanWhenItIsThere) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string map = slurp(kEasyMap);
    const fs::path dir = mission({{"map.map", map},
                                  {"active.toml", kOtherPlan},
                                  {"scenarios/1_start.toml", slurp(kEasyPlan)},
                                  {"scenarios/2_next.toml", slurp(kEasyPlan)}});
    EXPECT_EQ(hash_after(2, {"--scenario", dir.string()}),
              hash_after(2, {"--mapfile", kEasyMap, "--scenario", (dir / "active.toml").string()}));
}

TEST_F(MissionDir, AMapfileBesideItIsRefused) {
    refused({"--scenario", kEasy.string(), "--mapfile", kEasyMap},
            {"--scenario " + kEasy.string() + " takes no --mapfile", "map.map"});
    refused({"--mapfile", kEasyMap, "--scenario", kEasy.string()}, {"takes no --mapfile"});
}

TEST_F(MissionDir, NoMapIsRefusedNamingTheFile) {
    const fs::path dir = mission({{"scenarios/1_start.toml", kOtherPlan}});
    refused({"--scenario", dir.string()},
            {"--scenario " + dir.string(), (dir / "map.map").string()});
}

TEST_F(MissionDir, NoPlanIsRefusedNamingBothPlacesItLooked) {
    const fs::path bare = mission({{"map.map", "x"}});
    const std::vector<std::string> looked{"no plan", (bare / "active.toml").string(),
                                          (bare / "scenarios").string()};
    refused({"--scenario", bare.string()}, looked);
    // A folder of things that are not plans is a folder with no plan.
    const fs::path notes = mission(
        {{"map.map", "x"}, {"scenarios/notes.txt", "x"}, {"scenarios/.#1_start.toml", "x"}});
    refused({"--scenario", notes.string()}, looked);
}

TEST_F(MissionDir, TwoPlansAndNoActiveAreRefusedNamingThem) {
    const fs::path dir = mission({{"map.map", "x"},
                                  {"scenarios/2_next.toml", kOtherPlan},
                                  {"scenarios/1_start.toml", kOtherPlan}});
    refused({"--scenario", dir.string()},
            {"2 plans", "1_start.toml, 2_next.toml", (dir / "active.toml").string()});
}

TEST_F(MissionDir, AMissionTomlThatDoesNotParseIsRefusedWithItsLine) {
    struct Bad {
        std::string text;
        std::string line;
    };
    for (const Bad& bad :
         std::vector<Bad>{{"[mission\n", "line 1"},
                          {"[mission]\nabout = \"open\nx = 1\n", "line 2"},
                          {"about = \"no table\"\n", "line 1"},
                          {"[look]\ntime_of_day morning\n", "line 2"},
                          {"[look]\ntime_of_day = morning\n", "line 2"},
                          {"[look]\na = 1\na = 2\n", "line 3"},
                          {"[look]\n\n[look]\n", "line 3"},
                          {"[director]\nbrief = \"\"\"\nnever closed\n", "line 2"}}) {
        const fs::path dir = mission(
            {{"map.map", "x"}, {"mission.toml", bad.text}, {"scenarios/1_start.toml", kOtherPlan}});
        refused({"--scenario", dir.string()}, {(dir / "mission.toml").string() + ": " + bad.line});
    }
}

// G172: `[thresholds.SIDE]` is by PEOPLE, whichever chair he sits in. The bank is empty at tick 0,
// so a side is short of scrap unless its own table says it keeps none.
TEST_F(MissionDir, EachSidesThresholdsReachItsOwnReport) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const fs::path dir = mission({{"map.map", slurp(kEasyMap)},
                                  {"mission.toml", "[thresholds.alien]\nkeep_scrap = 0\n"},
                                  {"scenarios/1_start.toml", slurp(kEasyPlan)}});
    const std::string report = (root_ / "report").string();
    const auto short_of_scrap = [&](std::vector<std::string> words, const std::string& file) {
        words.insert(words.end(), {"--scenario", dir.string(), "--situation-report", report});
        const Ran ran = game(1, words);
        EXPECT_EQ(ran.code, 0) << ran.err;
        const std::string text = slurp(file);
        EXPECT_NE(text.find("\nscrap 0 "), std::string::npos) << text;
        return text.find("\nsituation scrap_short 1\n") != std::string::npos;
    };
    EXPECT_FALSE(short_of_scrap({"--watch"}, report + ".alien"));
    EXPECT_TRUE(short_of_scrap({"--watch"}, report + ".human"));
    EXPECT_FALSE(short_of_scrap({}, report)) << "the enemy is the aliens";
    EXPECT_TRUE(short_of_scrap({"--alien"}, report)) << "the enemy is the humans";
    refused({"--scenario", mission({{"map.map", "x"},
                                    {"mission.toml", "[thresholds.alien]\narmmy = 6\n"},
                                    {"scenarios/1_start.toml", kOtherPlan}})
                               .string()},
            {"mission.toml: line 2: 'armmy' is no threshold"});
}

TEST_F(MissionDir, ABadMapOrPlanInItIsRefusedNamingThatFile) {
    const fs::path map = mission({{"map.map", "x\n"}, {"scenarios/1.toml", kOtherPlan}});
    refused({"--scenario", map.string()},
            {"--scenario " + map.string(), (map / "map.map").string() + ": line 1"});
    const fs::path plan = mission({{"map.map", "x\n"}, {"active.toml", "[[group]]\nwat = 1\n"}});
    refused({"--scenario", plan.string()}, {(plan / "active.toml").string() + ": line 2"});
}

} // namespace

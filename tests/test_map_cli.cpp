// protekt-map is run as a built binary, because its whole point is a separate process. A refusal is
// only a refusal if the exit code is 2, stderr says what was wanted, and no world is printed.
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct MapRun {
    int code{};
    std::string out{};
    std::string err{};
};

std::string slurp(const fs::path& path) {
    std::ifstream in(path);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// Runs protekt-map with `args` (each one single-quoted for the shell) and captures both streams.
MapRun run_map(const std::vector<std::string>& args) {
    static int counter = 0;
    const fs::path stem
        = fs::path(::testing::TempDir())
          / ("protekt-map-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
    const fs::path out_file = stem.string() + ".out";
    const fs::path err_file = stem.string() + ".err";
    std::string command = std::string{PROTEKT_MAP};
    for (const std::string& arg : args) {
        command += " '" + arg + "'";
    }
    command += " >" + out_file.string() + " 2>" + err_file.string();
    const int status = std::system(command.c_str());
    MapRun run{WIFEXITED(status) ? WEXITSTATUS(status) : -1, slurp(out_file), slurp(err_file)};
    std::error_code ignored;
    fs::remove(out_file, ignored);
    fs::remove(err_file, ignored);
    return run;
}

void expect_refused(const std::vector<std::string>& args, const std::string& message) {
    const MapRun r = run_map(args);
    EXPECT_EQ(r.code, 2) << "args: " << (args.empty() ? "" : args[0]) << "\nstderr: " << r.err;
    EXPECT_EQ(r.err, message);
    EXPECT_TRUE(r.out.empty()) << "a refused command line must not print a world:\n" << r.out;
}

TEST(MapCli, ANonNumericSeedIsRefusedNotReadAsOne) {
    expect_refused({"--seed", "abc"}, "protekt-map: --seed wants an unsigned integer, got 'abc'\n");
    expect_refused({"--seed", "42x"}, "protekt-map: --seed wants an unsigned integer, got '42x'\n");
}

TEST(MapCli, AnUnknownOptionIsRefused) {
    expect_refused({"--nonsense"}, "protekt-map: unknown option '--nonsense'\n");
    expect_refused({"--size", "4", "-x"}, "protekt-map: unknown option '-x'\n");
}

TEST(MapCli, EveryOptionMissingItsValueIsRefused) {
    expect_refused({"--seed"}, "protekt-map: --seed needs a value\n");
    expect_refused({"--size"}, "protekt-map: --size needs a value\n");
    expect_refused({"--chunk"}, "protekt-map: --chunk needs a value\n");
    expect_refused({"--chunk", "1"}, "protekt-map: --chunk needs a value\n");
}

TEST(MapCli, ABadSizeOrChunkIsRefused) {
    expect_refused({"--size", "abc"}, "protekt-map: --size wants an integer, got 'abc'\n");
    expect_refused({"--size", "99999999999"},
                   "protekt-map: --size wants an integer, got '99999999999'\n");
    expect_refused({"--chunk", "a", "b"}, "protekt-map: --chunk wants two integers, got 'a' 'b'\n");
    expect_refused({"--chunk", "1", "2.5"},
                   "protekt-map: --chunk wants two integers, got '1' '2.5'\n");
}

TEST(MapCli, AValidCommandLineStillPrintsAWorldAndExitsZero) {
    const MapRun r = run_map({"--seed", "42", "--size", "8"});
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_TRUE(r.err.empty()) << r.err;
    EXPECT_EQ(r.out.rfind("seed 0x000000000000002A  chunk (0,0)  8x8\n", 0), 0U) << r.out;
    EXPECT_NE(r.out.find("\nhash 0x"), std::string::npos) << r.out;
    int rows = 0;
    std::istringstream lines{r.out};
    for (std::string line; std::getline(lines, line);) {
        rows += line.size() == 8 && line.find_first_not_of("~-.+^") == std::string::npos;
    }
    EXPECT_EQ(rows, 8);
}

TEST(MapCli, TheDocumentedClampOfSizeIsStillThere) {
    // The 2..64 clamp is policy, not a refusal: a number that parses is clamped, as documented.
    EXPECT_EQ(run_map({"--size", "1"}).out.rfind("seed 0x0000000000000001  chunk (0,0)  2x2\n", 0),
              0U);
    EXPECT_EQ(
        run_map({"--size", "9999"}).out.rfind("seed 0x0000000000000001  chunk (0,0)  64x64\n", 0),
        0U);
}

TEST(MapCli, AChunkAtTheEdgeOfIntIsPrintedNotUndefined) {
    // chunk+1 is the region the hash covers; at INT_MAX it must not overflow. A negative
    // other coordinate keeps the hashed region empty, so the run stays instant.
    const MapRun hi = run_map({"--seed", "42", "--size", "8", "--chunk", "2147483647", "-1"});
    EXPECT_EQ(hi.code, 0) << hi.err;
    EXPECT_EQ(hi.out.rfind("seed 0x000000000000002A  chunk (2147483647,-1)  8x8\n", 0), 0U)
        << hi.out;
    const MapRun lo = run_map({"--seed", "42", "--size", "8", "--chunk", "-2147483648", "0"});
    EXPECT_EQ(lo.code, 0) << lo.err;
    EXPECT_EQ(lo.out.rfind("seed 0x000000000000002A  chunk (-2147483648,0)  8x8\n", 0), 0U)
        << lo.out;
}

TEST(MapCli, GenWritesTheSameBytesInTwoProcessesAndRecordsTheSeed) {
    const fs::path a
        = fs::path(::testing::TempDir()) / ("gen-a-" + std::to_string(::getpid()) + ".map");
    const fs::path b
        = fs::path(::testing::TempDir()) / ("gen-b-" + std::to_string(::getpid()) + ".map");
    EXPECT_EQ(run_map({"gen", "--seed", "42", "--size", "24", "--out", a.string()}).code, 0);
    EXPECT_EQ(run_map({"gen", "--seed", "42", "--size", "24", "--out", b.string()}).code, 0);
    const std::string text = slurp(a);
    EXPECT_FALSE(text.empty());
    EXPECT_EQ(text, slurp(b));
    EXPECT_NE(text.find("seed = 42\n"), std::string::npos) << text;
    std::error_code ignored;
    fs::remove(a, ignored);
    fs::remove(b, ignored);
}

TEST(MapCli, DrawTurnsAMapFileIntoAnImageAndRefusesWhatItCannotRead) {
    const fs::path map
        = fs::path(::testing::TempDir()) / ("draw-" + std::to_string(::getpid()) + ".map");
    const fs::path png
        = fs::path(::testing::TempDir()) / ("draw-" + std::to_string(::getpid()) + ".png");
    ASSERT_EQ(run_map({"gen", "--seed", "9", "--size", "16", "--out", map.string()}).code, 0);
    const MapRun drawn = run_map({"draw", map.string(), "--out", png.string()});
    EXPECT_EQ(drawn.code, 0) << drawn.err;
    EXPECT_TRUE(fs::exists(png));
    EXPECT_GT(fs::file_size(png), 100U);
    const MapRun missing = run_map({"draw", "/nonexistent/x.map", "--out", png.string()});
    EXPECT_EQ(missing.code, 2);
    EXPECT_NE(missing.err.find("protekt-map: "), std::string::npos);
    std::error_code ignored;
    fs::remove(map, ignored);
    fs::remove(png, ignored);
}

/// G20: `save` writes back what it loaded. The Proving Ground, unedited, is the very same bytes; a
/// file with a comment a save would drop is refused with its line, and nothing is written.
TEST(MapCli, SaveWritesBackTheBytesItLoadedAndRefusesToDropAComment) {
    const std::string shipped = std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map";
    const fs::path out
        = fs::path(::testing::TempDir()) / ("save-" + std::to_string(::getpid()) + ".map");
    std::error_code ignored;
    fs::remove(out, ignored);
    const MapRun saved = run_map({"save", shipped, "--out", out.string()});
    EXPECT_EQ(saved.code, 0) << saved.err;
    EXPECT_EQ(saved.out, "protekt-map: saved " + out.string() + " (unchanged)\n");
    EXPECT_EQ(slurp(out), slurp(shipped)) << "byte for byte";

    const fs::path commented
        = fs::path(::testing::TempDir()) / ("commented-" + std::to_string(::getpid()) + ".map");
    {
        std::ofstream file(commented, std::ios::binary);
        file << slurp(shipped) << "\n# a note\n[[pool]]\nx = 10\ny = 10\n";
    }
    fs::remove(out, ignored);
    const MapRun refused = run_map({"save", commented.string(), "--out", out.string()});
    EXPECT_EQ(refused.code, 2);
    EXPECT_NE(refused.err.find(": line 294: a comment after [map] would be lost by a save"),
              std::string::npos)
        << refused.err;
    EXPECT_TRUE(refused.out.empty()) << refused.out;
    EXPECT_FALSE(fs::exists(out)) << "a refused save writes nothing";

    // And `check` counts the pools a map names.
    {
        std::ofstream file(commented, std::ios::binary | std::ios::trunc);
        file << slurp(shipped) << "\n[[pool]]\nx = 10\ny = 10\n";
    }
    const MapRun checked = run_map({"check", commented.string()});
    EXPECT_EQ(checked.code, 0) << checked.err;
    EXPECT_NE(checked.out.find(", 1 volumes, 1 pools\n"), std::string::npos) << checked.out;
    fs::remove(commented, ignored);
    fs::remove(out, ignored);
}

/// A save that changed the spelling but not the meaning says so, and where.
TEST(MapCli, SaveOfAFileNotInCanonicalFormNamesTheFirstLineItRewrote) {
    const fs::path in
        = fs::path(::testing::TempDir()) / ("loose-" + std::to_string(::getpid()) + ".map");
    {
        std::ofstream file(in, std::ios::binary);
        file << "# a tiny map\n\n[map]\nname = \"tiny\"\nseed = 5\nwidth = 3\nheight = 2\n"
                "[terrain]\nrows = \"\"\"\nfff\nfrf\n\"\"\"\n";
        file << "\n[height]\nrows = \"\"\"\n   0    1    2\n   3    4    5\n\"\"\"\n";
    }
    const MapRun saved = run_map({"save", in.string()});
    EXPECT_EQ(saved.code, 0) << saved.err;
    EXPECT_EQ(saved.out,
              "protekt-map: saved " + in.string() + " (rewritten in canonical form from line 8)\n");
    const MapRun again = run_map({"save", in.string()});
    EXPECT_EQ(again.out, "protekt-map: saved " + in.string() + " (unchanged)\n")
        << "the canonical form is a fixed point";
    std::error_code ignored;
    fs::remove(in, ignored);
}

// G102: with no verb, --size is the CHUNK's side. A request past the chunk says so on stderr (the
// chunk on stdout stays what a script parses) and names the verb that writes a map document.
TEST(MapCli, AClampedNoVerbSizeSaysWhyAndWhatToTypeInstead) {
    const MapRun r = run_map({"--seed", "42", "--size", "256"});
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(r.err.find("a chunk is 64 tiles"), std::string::npos) << r.err;
    EXPECT_NE(r.err.find("protekt-map gen --seed 42 --size 256 --out FILE"), std::string::npos)
        << r.err;
    EXPECT_EQ(r.out.rfind("seed 0x000000000000002A  chunk (0,0)  64x64\n", 0), 0U) << r.out;
    EXPECT_EQ(std::count(r.err.begin(), r.err.end(), '\n'), 1) << "one line";
}

TEST(MapCli, AnOrdinaryChunkPrintSaysNothingOnStderr) {
    for (const char* size : {"8", "64"}) {
        const MapRun r = run_map({"--seed", "42", "--size", size});
        EXPECT_EQ(r.code, 0);
        EXPECT_TRUE(r.err.empty()) << "--size " << size << ": " << r.err;
    }
}

TEST(MapCli, TheEightWideChunkIsTheSameBytesAsEver) {
    const MapRun r = run_map({"--seed", "42", "--size", "8"});
    ASSERT_EQ(r.code, 0);
    // Header + 8 rows of 8 glyphs + hash line; the rows are the first 8x8 of the 64x64 print.
    const MapRun wide = run_map({"--seed", "42", "--size", "64"});
    std::istringstream small_in(r.out);
    std::istringstream wide_in(wide.out);
    std::string small_line;
    std::string wide_line;
    std::getline(small_in, small_line);
    EXPECT_EQ(small_line, "seed 0x000000000000002A  chunk (0,0)  8x8");
    std::getline(wide_in, wide_line);
    for (int row = 0; row < 8; ++row) {
        std::getline(small_in, small_line);
        std::getline(wide_in, wide_line);
        EXPECT_EQ(small_line, wide_line.substr(0, 8)) << "row " << row;
    }
    std::getline(small_in, small_line);
    EXPECT_EQ(small_line.rfind("hash 0x", 0), 0U);
}

/// `missions/easy`'s ground and plan, with this `mission.toml` and a state file for each name.
class MapCheckDir : public ::testing::Test {
protected:
    void SetUp() override {
        static int counter = 0;
        dir_ = fs::path(::testing::TempDir())
               / ("protekt-g175-map-" + std::to_string(::getpid()) + "-"
                  + std::to_string(++counter));
        const fs::path easy = fs::path(PROTEKT_SOURCE_DIR) / "missions" / "easy";
        fs::create_directories(dir_ / "states");
        fs::copy_file(easy / "map.map", dir_ / "map.map");
        fs::copy_file(easy / "scenarios" / "1_start.toml", dir_ / "active.toml");
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(dir_, ignored);
    }
    [[nodiscard]] MapRun check(const std::string& settings,
                               const std::vector<std::string>& states) const {
        std::ofstream(dir_ / "mission.toml") << settings;
        for (const std::string& state : states) {
            std::ofstream(dir_ / "states" / (state + ".toml")) << "[script.economy]\nmine = true\n";
        }
        return run_map({"check", dir_.string()});
    }
    static bool has(const MapRun& run, const std::string& text) {
        return run.out.find(text) != std::string::npos;
    }
    fs::path dir_;
};

const std::vector<std::string> kFiveStates{"10_open", "20_fortify", "30_defend", "40_assault",
                                           "50_last_stand"};

TEST_F(MapCheckDir, HisAcceptanceItSaysWhatTheCommanderWillDoAndWhy) {
    const MapRun run = check(R"([doctrine.alien]
start   = "10_open"
default = "20_fortify"
dwell   = 900
when = [
  "base_hit -> 50_last_stand",
  "attacked -> 30_defend",
  "economy_ready -> 20_fortify",
  "army_ready -> 40_assault",
  "plan_done -> 20_fortify",
]
)",
                             kFiveStates);
    EXPECT_EQ(run.code, 0) << run.err;
    EXPECT_EQ(run.err, "");
    EXPECT_TRUE(has(run, "map.map: ")) << run.out;
    const std::string wanted
        = R"([doctrine.alien]: starts in 10_open, and stays at least 900 ticks (30.0 s) in a state
  then the first of these that has happened since the state was entered decides:
    1. base_hit -> 50_last_stand   (one of this side's buildings is hit)
    2. attacked -> 30_defend   (one of this side's units is hit)
    3. economy_ready -> 20_fortify   (the recycler is deployed and enough scavengers are deployed on pools)
    4. army_ready -> 40_assault   (enough armed vehicles are in the reserve or in a task group that is not out)
    5. plan_done -> 20_fortify   (every wave is sent, every hold stands and nothing sent is still moving)
  states:
    10_open: the start; no rule leads to it
    20_fortify: the default (a situation already true on arrival counts); from economy_ready, plan_done
    30_defend: from attacked
    40_assault: from army_ready
    50_last_stand: from base_hit
)";
    const std::size_t at = run.out.find("[doctrine.alien]");
    ASSERT_NE(at, std::string::npos) << run.out;
    EXPECT_EQ(run.out.substr(at), wanted) << "and it warns of nothing";
}

TEST_F(MapCheckDir, ItNamesAStateNoRuleLeadsToAndOneNoRuleLeadsOutOf) {
    const MapRun run = check("[doctrine.human]\nstart = \"a\"\ndefault = \"home\"\n"
                             "when = [\"attacked -> b\"]\n",
                             {"a", "b", "home", "spare"});
    EXPECT_EQ(run.code, 0) << run.err;
    EXPECT_TRUE(has(run, "    a: the start; no rule leads to it\n")) << run.out;
    EXPECT_TRUE(has(run, "    b: from attacked; no rule leads out of it\n")) << run.out;
    EXPECT_TRUE(has(run, "; no rule leads to it, so it is never entered\n")) << run.out;
    EXPECT_TRUE(has(run, "    spare: no rule leads to it, so it is never entered\n")) << run.out;

    const MapRun none = check("[doctrine.human]\nstart = \"a\"\ndefault = \"a\"\n", {});
    EXPECT_TRUE(has(none, "no rule leads to it; no rule leads out of it\n")) << none.out;
}

TEST_F(MapCheckDir, ItWarnsWhenAttackedIsWrittenAboveBaseHit) {
    const std::string top = "[doctrine.alien]\nstart = \"a\"\ndefault = \"a\"\nwhen = [";
    const MapRun run = check(top + R"("attacked -> b", "base_hit -> c"])" + "\n", {"a", "b", "c"});
    EXPECT_EQ(run.code, 0) << "a warning is no refusal: " << run.err;
    EXPECT_TRUE(has(run,
                    "  WARNING: attacked is written above base_hit, and a hit on a building is "
                    "both: base_hit -> c can win only in b, where attacked is passed over. "
                    "Write base_hit first.\n"))
        << run.out;
    const MapRun same = check(top + R"("attacked -> b", "base_hit -> b"])" + "\n", {});
    EXPECT_TRUE(has(same, "base_hit -> b never wins")) << same.out;
    const MapRun right = check(top + R"("base_hit -> c", "attacked -> b"])" + "\n", {});
    EXPECT_FALSE(has(right, "WARNING")) << right.out;
}

TEST_F(MapCheckDir, AMissionWithNoDoctrineSaysSoAndABadOneIsRefused) {
    const MapRun none = check("[mission]\nabout = \"x\"\n", {});
    EXPECT_EQ(none.code, 0) << none.err;
    EXPECT_TRUE(has(none, "no doctrine: ")) << none.out;

    const MapRun bad = check("[doctrine.alien]\nstart = \"a\"\ndefault = \"zz\"\n", {"a"});
    EXPECT_EQ(bad.code, 2);
    EXPECT_EQ(bad.out, "");
    EXPECT_NE(bad.err.find("'zz'"), std::string::npos) << bad.err;

    std::ofstream(dir_ / "active.toml") << "nonsense\n";
    const MapRun plan = check("", {});
    EXPECT_EQ(plan.code, 2);
    EXPECT_NE(plan.err.find("active.toml: line 1"), std::string::npos) << plan.err;
}

TEST_F(MapCheckDir, ItSaysWhatWinningMeansToEachSide) {
    const MapRun run = check("[objectives.human]\nhold = { at = \"yard\", for = 180 }\n"
                             "destroy = { kind = \"factory\" }\n",
                             {});
    EXPECT_EQ(run.code, 0) << run.err;
    EXPECT_TRUE(has(run,
                    "[objectives.human]: the human side wins by the first of these:\n"
                    "  - holding yard for 180 s on end: a gun of its own within 8 tiles of it, "
                    "and no hostile gun; a tick it is not held starts the count again\n"
                    "  - destroying every factory the alien side has had (one it never had "
                    "does not count)\n"))
        << run.out;
    EXPECT_TRUE(has(run, "[objectives.alien]: none of its own\n")) << run.out;
    EXPECT_TRUE(
        has(run, "and after these, for both: a side whose recycler is destroyed has lost\n"))
        << run.out;

    const MapRun lasts = check("[objectives.alien]\nsurvive = { for = 600 }\n", {});
    EXPECT_TRUE(has(lasts, "  - surviving: its recycler is alive 600 s into the battle\n"))
        << lasts.out;
    const MapRun none = check("", {});
    EXPECT_TRUE(has(none, "no objectives: a side whose recycler is destroyed has lost\n"))
        << none.out;

    const MapRun lost = check("[objectives.alien]\nhold = { at = \"gap\", for = 9 }\n", {});
    EXPECT_EQ(lost.code, 2);
    EXPECT_NE(lost.err.find("mission.toml: line 2"), std::string::npos) << lost.err;
    EXPECT_NE(lost.err.find("'gap'"), std::string::npos) << lost.err;
}

} // namespace

// G28: every binary answers `--help`, and an option it does not know is an ERROR.
//
// Each tool is run as a built binary, because the contract is what a person typing at a shell (or
// a script reading `$?`) sees. The completeness test reads the parser's own SOURCE for every
// `"--option"` literal and requires the help to name it, so an option added to a parser and
// forgotten in the help fails here rather than rotting.
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/version.hpp"

namespace {

namespace fs = std::filesystem;

struct Tool {
    std::string name;
    std::string binary;
    std::vector<std::string> sources; ///< under PROTEKT_SOURCE_DIR: where its parser lives
    std::vector<std::string> extra;   ///< words the parser matches that are not `--options`
};

std::vector<Tool> tools() {
    std::vector<Tool> all{
        {"protekt-map",
         PROTEKT_MAP,
         {"src/app/map_cli.cpp"},
         {"gen", "draw", "check", "missions", "save", "scenario"}},
        {"protekt-sim", PROTEKT_SIM, {"src/app/cli.cpp"}, {}},
        {"protekt-game", PROTEKT_GAME, {"src/app/game.cpp"}, {}},
        {"protekt-framecost",
         PROTEKT_FRAMECOST,
         {"tools/framecost.cpp"},
         {"bases", "battle", "floor", "drift"}},
        {"protekt-measure", PROTEKT_MEASURE, {"tools/measure_commanders.cpp"}, {}},
        {"protekt-meshcost", PROTEKT_MESHCOST, {"tools/meshcost.cpp"}, {}},
        {"protekt-atlas-gen", PROTEKT_ATLAS_GEN, {"tools/atlas_gen.cpp"}, {}},
    };
#ifdef PROTEKT_LAUNCHER
    all.push_back({"protekt-launcher", PROTEKT_LAUNCHER, {"src/launcher/main.cpp"}, {}});
#endif
#ifdef PROTEKT_RENDER_BIN
    all.push_back({"protekt-render", PROTEKT_RENDER_BIN, {"src/app/render.cpp"}, {}});
#endif
    return all;
}

struct ToolRun {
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

ToolRun run_tool(const std::string& binary, const std::vector<std::string>& args) {
    static int counter = 0;
    const fs::path stem
        = fs::path(::testing::TempDir())
          / ("protekt-help-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
    const fs::path out_file = stem.string() + ".out";
    const fs::path err_file = stem.string() + ".err";
    std::string command = "timeout 20 " + binary;
    for (const std::string& arg : args) {
        command += " '" + arg + "'";
    }
    command += " </dev/null >" + out_file.string() + " 2>" + err_file.string();
    const int status = std::system(command.c_str());
    ToolRun run{WIFEXITED(status) ? WEXITSTATUS(status) : -1, slurp(out_file), slurp(err_file)};
    std::error_code ignored;
    fs::remove(out_file, ignored);
    fs::remove(err_file, ignored);
    return run;
}

TEST(Help, EveryBinaryPrintsAListToStdoutAndExitsZero) {
    for (const Tool& tool : tools()) {
        for (const char* flag : {"--help", "-h"}) {
            const ToolRun r = run_tool(tool.binary, {flag});
            EXPECT_EQ(r.code, 0) << tool.name << ' ' << flag << "\nstderr: " << r.err;
            EXPECT_NE(r.out.find("Usage: " + tool.name), std::string::npos)
                << tool.name << ' ' << flag << " printed:\n"
                << r.out;
            EXPECT_TRUE(r.err.empty()) << tool.name << ' ' << flag << " wrote to stderr: " << r.err;
        }
    }
}

// G40: every binary names the build it is. The NUMBER is compared and the commit is looked for; the
// whole line is not equal to anything, because the stamp is provenance, not a cache key (one commit
// built clean and built with edits reads differently, legitimately).
TEST(Help, EveryBinaryAnswersVersionWithTheNumberAndTheCommit) {
    for (const Tool& tool : tools()) {
        const ToolRun r = run_tool(tool.binary, {"--version"});
        EXPECT_EQ(r.code, 0) << tool.name << "\nstderr: " << r.err;
        EXPECT_NE(r.out.find(std::string(protekt::version())), std::string::npos)
            << tool.name << " printed: " << r.out;
        EXPECT_NE(r.out.find(std::string(protekt::commit())), std::string::npos)
            << tool.name << " printed: " << r.out;
        EXPECT_TRUE(r.err.empty()) << tool.name << " wrote to stderr: " << r.err;
        // And the help page lists it, like every other word.
        EXPECT_NE(run_tool(tool.binary, {"--help"}).out.find("--version"), std::string::npos)
            << tool.name;
    }
}

TEST(Help, AnUnknownOptionIsAnErrorNotASuccess) {
    for (const Tool& tool : tools()) {
        const ToolRun r = run_tool(tool.binary, {"--no-such-option"});
        EXPECT_NE(r.code, 0) << tool.name << " exited 0 on an option it does not know";
        EXPECT_NE(r.err.find("--no-such-option"), std::string::npos)
            << tool.name << " must name what it refused; stderr was: " << r.err;
        // A refusal must not go on to do the work (framecost used to run its benchmark).
        EXPECT_EQ(r.out.find("build type"), std::string::npos) << tool.name << " ran regardless:\n"
                                                               << r.out;
    }
}

/// The words the help LISTS: the first word of every entry line. A bare substring search would let
/// `--replay` pass on the strength of `--replay-out`, or on a mention in the summary.
std::set<std::string> listed(const std::string& help) {
    std::set<std::string> names;
    std::istringstream lines{help};
    std::string line;
    while (std::getline(lines, line)) {
        if (line.starts_with("  ")) {
            std::istringstream words{line};
            std::string first;
            words >> first;
            names.insert(first);
        }
    }
    return names;
}

TEST(Help, TheHelpNamesEveryOptionTheParserAccepts) {
    const std::regex literal{R"re("(--[a-z][a-z0-9-]*)")re"};
    for (const Tool& tool : tools()) {
        const std::set<std::string> names = listed(run_tool(tool.binary, {"--help"}).out);
        std::set<std::string> vocabulary(tool.extra.begin(), tool.extra.end());
        for (const std::string& source : tool.sources) {
            const std::string text = slurp(fs::path(PROTEKT_SOURCE_DIR) / source);
            ASSERT_FALSE(text.empty()) << "cannot read " << source;
            for (std::sregex_iterator it(text.begin(), text.end(), literal), end; it != end; ++it) {
                vocabulary.insert((*it)[1].str());
            }
        }
        vocabulary.erase("--help");
        if (tool.name == "protekt-launcher") {
            vocabulary.erase("--list-times"); // it says this to protekt-game (G192)
        }
        for (const std::string& option : vocabulary) {
            EXPECT_TRUE(names.contains(option))
                << tool.name << "'s parser accepts '" << option << "' but --help does not name it";
        }
    }
}

// G102: the --scenario row names where a scenario file comes from. The help wraps rows, so the
// phrase is looked for with its whitespace collapsed.
TEST(Help, TheGameHelpNamesTheScenarioGenerator) {
    const std::string out = run_tool(PROTEKT_GAME, {"--help"}).out;
    std::string flat;
    bool space = false;
    for (const char c : out) {
        if (c == ' ' || c == '\n') {
            space = true;
        } else {
            if (space && !flat.empty()) {
                flat += ' ';
            }
            space = false;
            flat += c;
        }
    }
    EXPECT_NE(flat.find("protekt-map scenario --out FILE"), std::string::npos) << out;
}

} // namespace

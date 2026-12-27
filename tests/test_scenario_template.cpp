// G89: the scenario template is written from the table the parser reads. These tests pin the three
// things that make it worth having: it PARSES, it holds every key the parser accepts, and it holds
// nothing the parser refuses -- and the same bytes come out every time.
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

#include "protekt/app/scenario_toml.hpp"

namespace {

namespace fs = std::filesystem;
using protekt::app::load_scenario_data;
using protekt::app::load_scenario_file;
using protekt::app::scenario_tables;
using protekt::app::scenario_template;

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// True when some line of `text` starts with `key` followed by blanks and `=`.
bool has_key_line(const std::string& text, std::string_view key) {
    const std::regex line("(^|\n)" + std::string(key) + " *=");
    return std::regex_search(text, line);
}

/// G97: the template spells every script table for the alien section: `[script.points]` is
/// written `[script.alien.points]`.
std::string alien_spelling(std::string header) {
    const std::size_t at = header.find("script");
    if (at != std::string::npos) {
        header.insert(at + 6, ".alien");
    }
    return header;
}

TEST(ScenarioTemplate, ParsesWithoutRefusal) {
    const auto parse = load_scenario_data(scenario_template());
    EXPECT_TRUE(parse.ok) << parse.error;
    EXPECT_FALSE(parse.data.groups.empty());
    EXPECT_FALSE(parse.data.script_alien.waves.empty()); // G97: the template spells [script.alien]
}

TEST(ScenarioTemplate, ParsesThroughTheFileLoadTheGameUses) {
    const fs::path path
        = fs::path(::testing::TempDir()) / ("template-" + std::to_string(::getpid()) + ".toml");
    {
        std::ofstream out(path, std::ios::binary);
        out << scenario_template();
    }
    const auto parse = load_scenario_file(path.string());
    fs::remove(path);
    EXPECT_TRUE(parse.ok) << parse.error;
}

TEST(ScenarioTemplate, EveryTableAndEveryKeyTheParserAcceptsIsInIt) {
    const std::string text = scenario_template();
    for (const auto& table : scenario_tables()) {
        std::string header(table.header); // a layout or a task group: its NAME is the template's
        header = header.substr(0, header.find("NAME]"));
        header = alien_spelling(header);
        // G99: a commented table is written behind `# `, and a key no instance says is one
        // commented line; both are still IN the template, and the tests of the G99 file load them.
        const std::string lead = table.commented ? "# " : "";
        std::string written = "\n";
        written += lead;
        written += header;
        EXPECT_NE(text.find(written), std::string::npos) << header << " is not written";
        for (const auto& key : table.keys) {
            const bool says = std::any_of(key.examples.begin(), key.examples.end(),
                                          [](std::string_view e) { return !e.empty(); });
            EXPECT_TRUE(has_key_line(text, std::string(says ? lead : "# ") + std::string(key.key)))
                << "'" << key.key << "' of " << table.header << " has no line";
        }
    }
    EXPECT_TRUE(has_key_line(text, "base")) << "a point is written";
}

TEST(ScenarioTemplate, EveryKindAndForceTheParserNamesIsListed) {
    const std::string text = scenario_template();
    for (const char* name :
         {"tank", "turret", "factory", "hover_tank", "mortar_bike", "rocket_tank", "scavenger",
          "recycler", "deployed_recycler", "scout", "jammer"}) {
        EXPECT_NE(text.find(name), std::string::npos) << name;
    }
    for (const char* name : {"none", "light", "heavy", "\"human\"", "\"built\"", "\"start\""}) {
        EXPECT_NE(text.find(name), std::string::npos) << name;
    }
    EXPECT_EQ(text.find(", ,"), std::string::npos) << "a kind with no name is listed";
}

TEST(ScenarioTemplate, EveryKeyIsRefusedByNameInItsOwnTableWhenItIsNotThere) {
    // The reverse: a key the tables do not hold is refused, by name, in every table that has keys.
    const std::string text = scenario_template();
    for (const auto& table : scenario_tables()) {
        if (table.keys.empty() || table.commented) { // a commented table has no live line to edit
            continue;
        }
        std::string header(table.header);
        if (const std::size_t name = header.find("NAME]"); name != std::string::npos) {
            header.replace(name, 4,
                           header.find("layouts") != std::string::npos ? "yard" : "strike");
        }
        header = alien_spelling(header);
        const std::size_t at = text.find("\n" + header + "\n");
        ASSERT_NE(at, std::string::npos) << header;
        std::string bad = text;
        bad.insert(at + 1 + header.size() + 1, "not_a_key = 1\n");
        const auto parse = load_scenario_data(bad);
        EXPECT_FALSE(parse.ok) << header;
        EXPECT_NE(parse.error.find("not_a_key"), std::string::npos) << parse.error;
    }
}

TEST(ScenarioTemplate, NothingTheParserReadsByLiteralIsMissingFromTheTables) {
    // Every `key == "x"` the parser's source compares a key against must be a key of some table
    // (or one of the two it refuses with a reason). A literal the tables lack is a key the parser
    // knows and the template cannot show.
    const std::string source = slurp(fs::path(PROTEKT_SOURCE_DIR) / "src/app/scenario_toml.cpp");
    ASSERT_FALSE(source.empty());
    std::set<std::string> known{"weapon", "key"};
    for (const auto& table : scenario_tables()) {
        for (const auto& key : table.keys) {
            known.insert(std::string(key.key));
        }
    }
    const std::regex literal(R"re(key (?:==|!=) "([a-z_]+)")re");
    int seen = 0;
    for (std::sregex_iterator it(source.begin(), source.end(), literal), end; it != end; ++it) {
        ++seen;
        EXPECT_TRUE(known.contains((*it)[1].str()))
            << "the parser compares a key to '" << (*it)[1].str() << "', which no table holds";
    }
    EXPECT_GT(seen, 0) << "the scrape found nothing; the test is blind";
}

TEST(ScenarioTemplate, HoldsNothingTheParserDoesNotBuild) {
    const std::string text = scenario_template();
    for (const char* wish : {"@threat", "@enemy_base", "attack_move", "zone", "trace"}) {
        EXPECT_EQ(text.find(wish), std::string::npos) << wish << " is designed, not built";
    }
}

TEST(ScenarioTemplate, ABlankKindNameIsNotAKind) {
    // The kind table once had blank entries (kinds with no scenario name); "" matched them.
    for (const char* text : {"[[group]]\nkind = \"\"\ncount = 1\ndx = 0\ndy = 0\n"}) {
        const auto parse = load_scenario_data(text);
        EXPECT_FALSE(parse.ok) << "an empty kind parsed as a kind";
    }
    const auto parse
        = load_scenario_data("[[group]]\nkind = \"nope\"\ncount = 1\ndx = 0\ndy = 0\n");
    ASSERT_FALSE(parse.ok);
    EXPECT_EQ(parse.error.find(", ,"), std::string::npos) << parse.error;
    EXPECT_EQ(parse.error.back(), 'r') << "the list of kinds ends on a name: " << parse.error;
}

struct MapRun {
    int code{};
    std::string out{};
};

MapRun run_map(const std::string& args) {
    const fs::path out_file
        = fs::path(::testing::TempDir()) / ("tpl-out-" + std::to_string(::getpid()));
    const std::string command
        = std::string{PROTEKT_MAP} + " " + args + " >" + out_file.string() + " 2>&1";
    const int status = std::system(command.c_str());
    MapRun run{WIFEXITED(status) ? WEXITSTATUS(status) : -1, slurp(out_file)};
    fs::remove(out_file);
    return run;
}

TEST(ScenarioTemplate, TheMapToolWritesItToStdoutAndToAFileAndTheBytesAreTheSame) {
    const MapRun first = run_map("scenario");
    const MapRun second = run_map("scenario");
    EXPECT_EQ(first.code, 0);
    EXPECT_EQ(first.out, scenario_template());
    EXPECT_EQ(first.out, second.out) << "generating twice must give the same bytes";

    const fs::path path
        = fs::path(::testing::TempDir()) / ("tpl-file-" + std::to_string(::getpid()) + ".toml");
    const MapRun wrote = run_map("scenario --out '" + path.string() + "'");
    EXPECT_EQ(wrote.code, 0);
    EXPECT_EQ(slurp(path), scenario_template());
    EXPECT_TRUE(load_scenario_file(path.string()).ok);
    EXPECT_EQ(wrote.out.find(::testing::TempDir()), wrote.out.find(path.string()))
        << "the report names the path it wrote";
    fs::remove(path);
}

TEST(ScenarioTemplate, TheTextCarriesNoPathNoTimeAndNoVersion) {
    const std::string text = scenario_template();
    EXPECT_EQ(text.find("/home"), std::string::npos);
    EXPECT_EQ(text.find("/tmp"), std::string::npos);
    EXPECT_FALSE(std::regex_search(text, std::regex("20[0-9][0-9]-[0-9][0-9]")));
    EXPECT_EQ(scenario_template(), scenario_template());
}

TEST(ScenarioTemplate, AnUnknownOptionToTheScenarioVerbIsRefusedAndItTakesNoFile) {
    EXPECT_EQ(run_map("scenario --nonsense").code, 2);
    EXPECT_EQ(run_map("scenario some.toml").code, 2);
}

} // namespace

// G92: the template teaches the side names, and the shipped files use them.
namespace {

/// True when `text` has `word` as a whole word (letters on neither side), any case.
bool has_word(const std::string& text, const std::string& word) {
    const std::regex re("(^|[^A-Za-z_])" + word + "($|[^A-Za-z_])", std::regex::icase);
    return std::regex_search(text, re);
}

} // namespace

TEST(ScenarioTemplate, TeachesAlienAndHumanAndNeverEnemyOrPlayer) {
    const std::string text = scenario_template();
    EXPECT_NE(text.find("[alien]"), std::string::npos);
    EXPECT_NE(text.find("[human]"), std::string::npos);
    EXPECT_NE(text.find("to = \"human\""), std::string::npos);
    // G121: `enemy` is back as a wave's RELATIVE `to` -- and only there: no `[enemy]` table.
    EXPECT_NE(text.find("to = \"enemy\""), std::string::npos);
    EXPECT_EQ(text.find("[enemy]"), std::string::npos) << "the template teaches the old table";
    // G99: `player` is a KEY (the seat), not a side's name: `player = true`, the one place it is
    // said.
    const std::string keyless = std::regex_replace(text, std::regex("player = true"), "");
    EXPECT_FALSE(has_word(keyless, "player")) << "the template still says player";
}

TEST(ScenarioTemplate, TheShippedScenariosSpeakOfAlienAndHuman) {
    const fs::path dir = fs::path(PROTEKT_SOURCE_DIR) / "assets" / "scenarios";
    int seen = 0;
    for (const auto& entry : fs::directory_iterator(dir)) {
        const std::string text = slurp(entry.path());
        const auto parse = load_scenario_data(text);
        EXPECT_TRUE(parse.ok) << entry.path() << ": " << parse.error;
        EXPECT_EQ(text.find("[enemy]"), std::string::npos) << entry.path();
        EXPECT_EQ(text.find("[player]"), std::string::npos) << entry.path();
        EXPECT_EQ(text.find("\"enemy\""), std::string::npos) << entry.path();
        EXPECT_FALSE(has_word(entry.path().filename().string(), "enemy")) << entry.path();
        ++seen;
    }
    EXPECT_GE(seen, 4);
}

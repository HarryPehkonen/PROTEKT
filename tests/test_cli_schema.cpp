// G197: THE TABLE of the flags that more than one program knows about (cli_schema.hpp), held to the
// programs: what the launcher offers is in it, what is in it the game takes, and a refusal of two
// flags together is the table's sentence, whoever says it.
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/cli_schema.hpp"
#include "protekt/app/game.hpp"

namespace {

namespace fs = std::filesystem;
namespace cli = protekt::app::cli;
using cli::Kind;
using Words = std::vector<std::string>;

struct Ran {
    int code{};
    std::string out{};
    std::string err{};
};

/// The game's own command line, in this process: what is asked of it here ends before any window.
Ran game(const Words& words) {
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    const int code = protekt::app::run_game_cli(args, out, err);
    return {code, out.str(), err.str()};
}

std::string source(const char* path) { return (fs::path(PROTEKT_SOURCE_DIR) / path).string(); }

std::string slurp(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

// ================================ the rules ================================

constexpr cli::Row row(std::string_view name, std::string_view group) {
    return {.name = name,
            .operand = "",
            .values = "x",
            .values_from = "",
            .group = group,
            .fallback = "",
            .text = "",
            .example = ""};
}
constexpr std::array<cli::Row, 3> kSeats{
    {row("--alien", "seat"), row("--watch", "seat"), row("--pilot", "seat")}};
constexpr std::array<std::string_view, 2> kApart{"--hull", "--edit"};
constexpr std::array<std::string_view, 2> kNeeds{"--hull", "--pilot"};
constexpr std::array<cli::Rule, 3> kSeatRules{
    {{Kind::AtMostOne, "seat", {}, cli::kOneChoice, ""},
     {Kind::Excludes, "hull", kApart, "--hull takes no {}", "it is not a tool"},
     {Kind::Requires, "hull", kNeeds, "--hull means nothing without {}", ""}}};

std::string conflict(std::string_view group, const std::vector<std::string_view>& given) {
    return cli::group_conflict(group, given, true, kSeats, kSeatRules);
}

/// G203 needs the last two kinds; a flag that joins a group is in its rule from then on.
TEST(CliSchema, EachKindOfRuleRefusesWhatItSaysAndNothingElse) {
    EXPECT_EQ(conflict("seat", {}), "");
    EXPECT_EQ(conflict("seat", {"--pilot", "--seed"}), "");
    EXPECT_EQ(conflict("seat", {"--pilot", "--alien"}),
              "--alien and --pilot are one choice, and may be given once");
    EXPECT_EQ(conflict("seat", {"--pilot", "--watch", "--alien"}),
              "--alien, --watch and --pilot are one choice, and may be given once");
    EXPECT_EQ(conflict("hull", {"--edit"}), "");
    EXPECT_EQ(conflict("hull", {"--hull", "--pilot"}), "");
    EXPECT_EQ(conflict("hull", {"--hull"}), "--hull means nothing without --pilot");
    EXPECT_EQ(conflict("hull", {"--edit", "--pilot", "--hull"}),
              "--hull takes no --edit: it is not a tool");
}

TEST(CliSchema, ATableThatIsWrongIsRefused) {
    EXPECT_EQ(cli::table_fault(kSeats, kSeatRules), "");
    std::array<cli::Rule, 3> rules = kSeatRules;
    rules[1].kind = static_cast<Kind>(4); // NOLINT: no such kind, which is the point
    EXPECT_EQ(cli::table_fault(kSeats, rules), "a rule is of no kind there is");
    EXPECT_NE(cli::table_fault(kSeats, {}), "") << "a group with no rule";
    std::array<cli::Row, 3> rows = kSeats;
    rows[1].group = "";
    EXPECT_NE(cli::table_fault(rows, kSeatRules), "") << "a group that is not together";
    EXPECT_FALSE(cli::kind_named("whichever").has_value());
    for (const Kind kind : {Kind::ExactlyOne, Kind::AtMostOne, Kind::Excludes, Kind::Requires}) {
        EXPECT_EQ(cli::kind_named(cli::kind_name(kind)), kind);
    }
}

// ================================ --options ================================

TEST(CliSchema, OptionsPrintsTheTableTheSameEveryTime) {
    const Ran r = game({"--options"});
    EXPECT_EQ(r.code, 0);
    EXPECT_EQ(r.err, "");
    std::string wanted;
    for (const auto& [fields, name] : std::vector<std::pair<std::string, std::string>>{
             {"--scenario\tyes\tfrom protekt-map missions\t-\tthe built-in battle", "--scenario"},
             {"--alien\tno\talien\tmode\thuman", "--alien"},
             {"--watch\tno\twatch\tmode\thuman", "--watch"},
             {"--fog\tno\ton\tfog\tthe mission's", "--fog"},
             {"--no-fog\tno\toff\tfog\tthe mission's", "--no-fog"},
             {"--gpu\tyes\tfrom --gpu list\t-\tthe game's own pick", "--gpu"},
             {"--time-of-day\tyes\tfrom --list-times\t-\tthe map's", "--time-of-day"},
             {"--day-length\tyes\tfrom --list-times\t-\tthe map's", "--day-length"},
             {"--fullscreen\tno\ton\t-\toff", "--fullscreen"}}) {
        const cli::Row* found = cli::find_row(name);
        ASSERT_NE(found, nullptr) << name;
        wanted += fields + "\t" + std::string(found->text) + "\n";
    }
    const std::string watch = ": a watch has no one to drive and two commanders to report on\n";
    wanted
        += "\nexcludes\tmode\t--watch,--edit\t--watch takes no --edit" + watch
           + "excludes\tmode\t--watch,--afterlife\t--watch takes no --afterlife (nobody is "
             "driven in a watch, so no seat can die)"
           + watch
           + "excludes\tmode\t--watch,--inspect\t--watch takes no --inspect (a watch already "
             "sees every unit, with no fog for you)"
           + watch
           + "excludes\tmode\t--watch,--alien\t--watch takes no --alien (nobody is driven in a "
             "watch: [script.human] is the player side's, [script.alien] the enemy's)"
           + watch + "excludes\tmode\t--watch,--script-trace\t--watch takes no --script-trace"
           + watch
           + "exactly_one\tmode\t--alien,--watch\t--alien and --watch are one choice, and may be "
             "given once\n"
             "at_most_one\tfog\t--fog,--no-fog\t--fog and --no-fog contradict each other: give "
             "one\n"
             "excludes\tload\t--load,--seed,--mapfile,--scenario,--layout,--alien,--fog,"
             "--no-fog,--edit,--watch,--watch-script\t--load takes no {}: the dump carries its "
             "own map, scenario, seed, side and fog\n"
             "excludes\twindow\t--headless,--fullscreen\t--fullscreen needs a window; "
             "--headless has none\n";
    EXPECT_EQ(r.out, wanted);
    for (const std::string& line : lines_of(r.out)) {
        EXPECT_EQ(line.find_first_not_of("\t !\"#$%&'()*+,-./0123456789:;<=>?@"
                                         "ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
                                         "abcdefghijklmnopqrstuvwxyz{|}~"),
                  std::string::npos)
            << line;
    }
}

// ================================ the table and the parsers ================================

TEST(CliSchema, EveryFlagTheLauncherOffersIsInTheTable) {
    // Its selections are the flags that go with --print; --x11 is an environment variable's.
    const std::string text = slurp(source("src/launcher/main.cpp"));
    const std::regex selection{R"re(\{"(--[a-z0-9-]+)", "[A-Z]*",\s*"with --print: )re"};
    std::set<std::string> offered;
    for (std::sregex_iterator it(text.begin(), text.end(), selection), end; it != end; ++it) {
        offered.insert((*it)[1].str());
    }
    EXPECT_EQ(offered.erase("--x11"), 1U);
    std::set<std::string> rows;
    for (const cli::Row& one : cli::kRows) {
        rows.emplace(one.name);
    }
    EXPECT_EQ(offered, rows);
}

TEST(CliSchema, TheGameTakesEveryRowAsItsExampleGivesIt) {
    for (const cli::Row& one : cli::kRows) {
        Words words;
        std::istringstream in{std::string(one.example)};
        for (std::string word; in >> word;) {
            words.push_back(word);
        }
        EXPECT_NE(std::ranges::find(words, one.name), words.end()) << one.example;
        words.emplace_back("--options"); // answered when every word has been read, and no sooner
        const Ran r = game(words);
        EXPECT_EQ(r.code, 0) << one.example << ": " << r.err;
    }
}

/// A flag of the game with words that it takes, from its entry in `--help`.
Words with_operands(const std::string& head) {
    std::istringstream in(head);
    Words words;
    std::string flag;
    in >> flag;
    words.push_back(flag);
    for (std::string operand; in >> operand;) {
        const std::string first = operand.substr(0, operand.find('|'));
        if (first.starts_with("[")) {
            break;
        }
        static const std::map<std::string, std::string> kSome{{"FILE", "/nonexistent/file"},
                                                              {"DIR", "/nonexistent"},
                                                              {"N", "1"},
                                                              {"FRAME", "1"},
                                                              {"X", "1"},
                                                              {"Y", "1"},
                                                              {"DX", "1"},
                                                              {"DY", "1"},
                                                              {"MINUTES", "5"},
                                                              {"PERCENT", "5"}};
        if (first == "NAME") {
            words.emplace_back(flag == "--time-of-day" ? "dusk" : flag == "--key" ? "space" : "x");
        } else {
            const auto some = kSome.find(first);
            words.push_back(some == kSome.end() ? first : some->second);
        }
    }
    return words;
}

/// Every flag of the game beside every other, on a battle that stops at a map that is not there.
/// What only the two together are refused for has to be a rule of the table: a check written by
/// hand in the parser is found here. (One that comes after the map is read is not.)
TEST(CliSchema, NoTwoFlagsAreRefusedTogetherButByARuleOfTheTable) {
    std::vector<Words> flags;
    const std::regex entry{R"re(^  (--[a-z0-9-]+(?: [^ ]+)*)(?:  .*)?$)re"};
    for (const std::string& line : lines_of(game({"--help"}).out)) {
        if (std::smatch match; std::regex_match(line, match, entry) && match[1] != "--version") {
            flags.push_back(with_operands(match[1].str()));
        }
    }
    ASSERT_GT(flags.size(), 50U);
    const auto refusal = [](const Words& one, const Words& other) {
        Words words{"--scenario", source("missions/easy/scenarios/1_start.toml"), "--mapfile",
                    "/nonexistent/ground.map"};
        words.insert(words.end(), one.begin(), one.end());
        words.insert(words.end(), other.begin(), other.end());
        return game(words).err;
    };
    std::set<std::string_view> groups;
    for (const cli::Rule& rule : cli::kRules) {
        groups.insert(rule.group);
    }
    std::map<std::string, std::string> alone;
    for (const Words& flag : flags) {
        alone[flag.front()] = refusal(flag, {});
        EXPECT_EQ(alone[flag.front()].find(flag.front() + " wants"), std::string::npos)
            << "give it a word it takes: " << alone[flag.front()];
    }
    int refused = 0;
    for (std::size_t i = 0; i < flags.size(); ++i) {
        for (std::size_t j = i + 1; j < flags.size(); ++j) {
            const std::string& a = flags[i].front();
            const std::string& b = flags[j].front();
            const std::string said = refusal(flags[i], flags[j]);
            if (said == alone[a] || said == alone[b] || said.empty()) {
                continue;
            }
            const std::array<std::string_view, 2> given{a, b};
            EXPECT_TRUE(std::ranges::any_of(groups,
                                            [&](std::string_view group) {
                                                const std::string rule
                                                    = cli::group_conflict(group, given);
                                                return !rule.empty()
                                                       && said == "protekt-game: " + rule + "\n";
                                            }))
                << a << " with " << b
                << " is refused, and no rule of cli_schema.hpp says so: " << said;
            ++refused;
        }
    }
    EXPECT_GE(refused, 7) << "the probe reaches the rules";
}

/// The built game, for every pair that every rule is about.
TEST(CliSchema, TheBinarySaysTheSentenceOfTheRule) {
    const std::map<std::string_view, std::string> with{
        {"--load", " /nonexistent"}, {"--seed", " 1"},   {"--mapfile", " x"},
        {"--scenario", " x"},        {"--layout", " x"}, {"--script-trace", " x"}};
    const auto typed = [&with](std::string_view flag) {
        const auto value = with.find(flag);
        return " " + std::string(flag) + (value == with.end() ? "" : value->second);
    };
    int asked = 0;
    for (const cli::Rule& rule : cli::kRules) {
        const std::vector<std::string_view> rows = cli::members(rule.group);
        const std::span<const std::string_view> flags
            = cli::is_group(rule.kind) ? rows : rule.flags;
        const std::size_t firsts = cli::is_group(rule.kind) ? flags.size() : 1;
        for (std::size_t i = 0; i < firsts; ++i) {
            for (std::size_t j = i + 1; j < flags.size(); ++j) {
                const std::array<std::string_view, 2> given{flags[i], flags[j]};
                const fs::path err = fs::path(::testing::TempDir())
                                     / ("protekt-g197-" + std::to_string(::getpid()) + ".err");
                // --watch is about a mission, and says so first.
                const std::string line
                    = "cd '" PROTEKT_SOURCE_DIR "' && timeout 60 '" PROTEKT_GAME "' --no-sound"
                      + std::string(rule.group == "mode" ? " --scenario missions/contest" : "")
                      + typed(given[0]) + typed(given[1]);
                const int status = std::system( // NOLINT(cert-env33-c): the shell is the test
                    (line + " </dev/null >/dev/null 2>'" + err.string() + "'").c_str());
                const std::string said = slurp(err.string());
                fs::remove(err);
                const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
                if (code == 4 && rule.group == "window") {
                    continue; // asked after the device, and there is none here
                }
                EXPECT_EQ(code, 2) << line;
                EXPECT_EQ(said, "protekt-game: " + cli::group_conflict(rule.group, given) + "\n")
                    << line;
                ++asked;
            }
        }
    }
    EXPECT_GE(asked, 17);
}

} // namespace

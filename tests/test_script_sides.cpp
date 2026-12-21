// G97: TWO SCRIPTS IN ONE FILE. `[script.alien]` and `[script.human]` are two sections of one file,
// each taking everything `[script]` takes; the section of the side the player is DRIVING is
// ignored (`choose_script`, the one place that decides) and the other one runs. `[script]` alone
// is the file it always was.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"

namespace {

using namespace protekt::sim;
using protekt::app::load_scenario_data;

const std::string kGroup = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 4\ndy = 0\n\n";

// The alien section sends three tanks; the human one sends five scouts: the two cannot be
// mistaken for each other by counting what spawns on the scripted side.
const std::string kBoth = kGroup + R"([script.alien]

[script.alien.points]
ridge = [20, 20]

[[script.alien.waves]]
name  = "alien probe"
to    = "ridge"
units = ["tank", "tank", "tank"]
at    = 600

[script.human]

[script.human.points]
ridge = [30, 30]

[[script.human.waves]]
name  = "human probe"
to    = "ridge"
units = ["scout", "scout", "scout", "scout", "scout"]
at    = 600
)";

int enemy_kind_count(const ScenarioData& data, UnitKind kind) {
    const Scenario scenario = skirmish(7, data);
    return static_cast<int>(
        std::count_if(scenario.spawns.begin(), scenario.spawns.end(),
                      [&](const Spawn& s) { return s.side == Side::Enemy && s.kind == kind; }));
}

TEST(ScriptSides, BothSectionsAreReadAndLegacyScriptStaysEmpty) {
    const auto parse = load_scenario_data(kBoth);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_TRUE(parse.data.script_sided);
    EXPECT_TRUE(parse.data.script.empty());
    ASSERT_EQ(parse.data.script_alien.waves.size(), 1U);
    ASSERT_EQ(parse.data.script_human.waves.size(), 1U);
    EXPECT_EQ(parse.data.script_alien.waves.at(0).name, "alien probe");
    EXPECT_EQ(parse.data.script_human.waves.at(0).name, "human probe");
    // The same point name in each section is two points, not a clash.
    EXPECT_EQ(parse.data.script_alien.points.at(0).x, 20);
    EXPECT_EQ(parse.data.script_human.points.at(0).x, 30);
}

TEST(ScriptSides, PlayingHumanTheAlienSectionRunsAndTheHumanOneDoesNothing) {
    auto parse = load_scenario_data(kBoth);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(choose_script(parse.data, /*playing_alien=*/false), std::string{});
    ASSERT_EQ(parse.data.script.waves.size(), 1U);
    EXPECT_EQ(parse.data.script.waves.at(0).name, "alien probe");
    // What the sim builds: the wave's units stand at the scripted base; the ignored one's do not.
    EXPECT_EQ(enemy_kind_count(parse.data, UnitKind::Tank), 1 + 3);
    EXPECT_EQ(enemy_kind_count(parse.data, UnitKind::Scout), 0);
}

TEST(ScriptSides, PlayingAlienTheHumanSectionRunsAndTheAlienOneGoesQuiet) {
    auto parse = load_scenario_data(kBoth);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(choose_script(parse.data, /*playing_alien=*/true), std::string{});
    ASSERT_EQ(parse.data.script.waves.size(), 1U);
    EXPECT_EQ(parse.data.script.waves.at(0).name, "human probe");
    EXPECT_EQ(enemy_kind_count(parse.data, UnitKind::Scout), 5);
    EXPECT_EQ(enemy_kind_count(parse.data, UnitKind::Tank), 1);
}

TEST(ScriptSides, ChoosingTwiceIsChoosingOnce) {
    auto parse = load_scenario_data(kBoth);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(choose_script(parse.data, true), std::string{});
    EXPECT_EQ(choose_script(parse.data, false), std::string{});
    EXPECT_EQ(parse.data.script.waves.at(0).name, "alien probe");
}

TEST(ScriptSides, AFileUsingOnlyScriptIsLeftExactlyAsItWas) {
    const std::string legacy = kGroup + R"([script]

[script.points]
ridge = [20, 20]

[[script.waves]]
name  = "probe"
to    = "ridge"
units = ["tank", "tank"]
at    = 600
)";
    auto parse = load_scenario_data(legacy);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_FALSE(parse.data.script_sided);
    const Script before = parse.data.script;
    EXPECT_EQ(choose_script(parse.data, false), std::string{});
    EXPECT_EQ(parse.data.script.waves.size(), before.waves.size());
    EXPECT_EQ(choose_script(parse.data, true),
              std::string{}); // [script] scripts the side NOT driven, whichever that is
    ASSERT_EQ(parse.data.script.waves.size(), 1U);
    EXPECT_EQ(parse.data.script.waves.at(0).name, "probe");
    EXPECT_TRUE(parse.data.script_alien.empty());
    EXPECT_TRUE(parse.data.script_human.empty());
}

TEST(ScriptSides, AFileUsingBothSpellingsIsRefusedNamingBothLines) {
    const std::string mixed = kGroup + "[script]\n\n[script.alien.points]\nridge = [20, 20]\n";
    const auto parse = load_scenario_data(mixed);
    ASSERT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("'[script.alien.points]'"), std::string::npos) << parse.error;
    EXPECT_NE(parse.error.find("'[script]' (line 7)"), std::string::npos) << parse.error;
    // The other order is refused too, at the later line.
    const std::string reversed = kGroup + "[script.human]\n\n[script.points]\nridge = [20, 20]\n";
    const auto back = load_scenario_data(reversed);
    ASSERT_FALSE(back.ok);
    EXPECT_NE(back.error.find("'[script.points]'"), std::string::npos) << back.error;
    EXPECT_NE(back.error.find("'[script.human]'"), std::string::npos) << back.error;
}

TEST(ScriptSides, ASectionOpenedTwiceIsRefusedButTheTwoSectionsMayEachOpenOnce) {
    const auto twice = load_scenario_data(kGroup + "[script.alien]\n[script.alien]\n");
    ASSERT_FALSE(twice.ok);
    EXPECT_NE(twice.error.find("'[script.alien]' is given twice"), std::string::npos)
        << twice.error;
    EXPECT_TRUE(load_scenario_data(kGroup + "[script.alien]\n[script.human]\n").ok);
}

TEST(ScriptSides, ANameIsLookedForInItsOwnSectionOnly) {
    // `after` names a wave of the SAME section; the other section's wave of that name is not it.
    const std::string crossed = kGroup + R"([script.alien]
[script.alien.points]
ridge = [20, 20]
[[script.alien.waves]]
name = "first"
to = "ridge"
units = ["tank"]
at = 100

[script.human]
[script.human.points]
ridge = [30, 30]
[[script.human.waves]]
name = "second"
to = "ridge"
units = ["tank"]
after = "first"
)";
    const auto parse = load_scenario_data(crossed);
    ASSERT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("first"), std::string::npos) << parse.error;
}

TEST(ScriptSides, EverythingScriptTakesASectionTakes) {
    const std::string full = kGroup + R"([script.human]
[script.human.points]
yard = [20, 20]
[script.human.points.of.human]
gate = [3, -2]
[script.human.economy]
deploy = "yard"
mine = true
build = ["tank"]
[[script.human.waves]]
name = "w"
to = "gate"
units = ["tank"]
at = 100
[[script.human.holds]]
at = "gate"
units = ["turret"]
[script.human.layouts.one]
recycler = "yard"
)";
    const auto parse = load_scenario_data(full);
    ASSERT_TRUE(parse.ok) << parse.error;
    const Script& s = parse.data.script_human;
    EXPECT_EQ(s.points.size(), 2U);
    EXPECT_EQ(s.economy.deploy, "yard");
    EXPECT_EQ(s.waves.size(), 1U);
    EXPECT_EQ(s.holds.size(), 1U);
    EXPECT_EQ(s.layouts.size(), 1U);
}

TEST(ScriptSides, TheTraceLineNamesTheLiveScriptInAllFourCases) {
    const auto both = load_scenario_data(kBoth);
    ASSERT_TRUE(both.ok) << both.error;
    EXPECT_EQ(script_live_line(both.data, false),
              "script: alien side scripted, human side ignored (you are playing human)");
    EXPECT_EQ(script_live_line(both.data, true),
              "script: human side scripted, alien side ignored (you are playing alien)");
    const auto only = load_scenario_data(kGroup
                                         + "[script.alien]\n[[script.alien.waves]]\nname = "
                                           "\"a\"\nto = \"human\"\nunits = [\"tank\"]\nat = 5\n");
    ASSERT_TRUE(only.ok) << only.error;
    EXPECT_EQ(script_live_line(only.data, true),
              "script: human side has no script, alien side ignored (you are playing alien)");
    const auto legacy = load_scenario_data(kGroup + "[script.points]\nr = [1, 1]\n");
    ASSERT_TRUE(legacy.ok) << legacy.error;
    EXPECT_EQ(script_live_line(legacy.data, false),
              "script: [script] scripts the alien side (you are playing human)");
}

TEST(ScriptSides, TheTemplateTeachesBothSectionsAndParses) {
    const std::string text = protekt::app::scenario_template();
    EXPECT_NE(text.find("\n[script.alien]\n"), std::string::npos);
    EXPECT_NE(text.find("\n[script.human]\n"), std::string::npos);
    const auto parse = load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_FALSE(parse.data.script_alien.waves.empty());
    EXPECT_FALSE(parse.data.script_human.waves.empty());
}

} // namespace

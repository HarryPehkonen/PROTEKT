// G93: RELATIVE ADDRESSES. `[script.points]` is absolute; `[script.points.of.alien]` and
// `[script.points.of.human]` are offsets in tiles from that side's base. THE TABLE DECLARES THE
// FRAME -- a value never does -- so `[0, 0]` is the base's own tile in a relative table and the
// map's origin tile in the absolute one. A relative point becomes an absolute tile once, at load
// (`resolve_points`), and nothing downstream knows the difference.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>

#include "protekt/app/map_edit.hpp"
#include "protekt/app/map_file.hpp"

#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"

namespace {

using namespace protekt::sim;

const std::string kGroup = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 4\ndy = 0\n\n";

const std::string kFramed = kGroup + R"([script]

[script.points]
ridge = [10, 20]
origin = [0, 0]

[script.points.of.alien]
yard = [0, 0]
gate = [3, -2]

[script.points.of.human]
camp = [5, 6]
)";

const ScriptPoint* find(const Script& script, const std::string& name) {
    for (const ScriptPoint& point : script.points) {
        if (point.name == name) {
            return &point;
        }
    }
    return nullptr;
}

TEST(ScriptFrames, TheRelativeTablesAreReadAndTheAbsoluteOneIsStillAbsolute) {
    const auto parse = protekt::app::load_scenario_data(kFramed);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(parse.data.script.points.size(), 5U);
}

TEST(ScriptFrames, ANameWrittenInTwoFramesIsRefusedNamingBoth) {
    const std::string twice = kGroup + R"([script]

[script.points]
gate = [10, 20]

[script.points.of.alien]
gate = [3, -2]
)";
    const auto parse = protekt::app::load_scenario_data(twice);
    ASSERT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("gate"), std::string::npos) << parse.error;
    EXPECT_NE(parse.error.find("[script.points]"), std::string::npos) << parse.error;
    EXPECT_NE(parse.error.find("[script.points.of.alien]"), std::string::npos) << parse.error;
}

TEST(ScriptFrames, ANameWrittenInBothRelativeFramesIsRefusedToo) {
    const std::string twice = kGroup + R"([script]

[script.points.of.human]
gate = [1, 1]

[script.points.of.alien]
gate = [3, -2]
)";
    const auto parse = protekt::app::load_scenario_data(twice);
    ASSERT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("[script.points.of.human]"), std::string::npos) << parse.error;
    EXPECT_NE(parse.error.find("[script.points.of.alien]"), std::string::npos) << parse.error;
}

TEST(ScriptFrames, ARelativeTableOpenedTwiceIsRefused) {
    const std::string twice = kGroup + R"([script]

[script.points.of.alien]
a = [1, 1]

[script.points.of.alien]
b = [2, 2]
)";
    const auto parse = protekt::app::load_scenario_data(twice);
    ASSERT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("given twice"), std::string::npos) << parse.error;
}

constexpr Bases kBases{{{30, 40}, {200, 190}}}; // human, alien

Script framed() {
    const auto parse = protekt::app::load_scenario_data(kFramed);
    EXPECT_TRUE(parse.ok) << parse.error;
    return parse.data.script;
}

TEST(ScriptFrames, APointOfAlienResolvesToTheAlienBasePlusItsOffset) {
    Script script = framed();
    ASSERT_EQ(resolve_points(script, kBases, kMapTiles, kMapTiles), "");
    ASSERT_NE(find(script, "gate"), nullptr);
    EXPECT_EQ(find(script, "gate")->x, 200 + 3);
    EXPECT_EQ(find(script, "gate")->y, 190 - 2);
    ASSERT_NE(find(script, "camp"), nullptr);
    EXPECT_EQ(find(script, "camp")->x, 30 + 5) << "of.human is measured from the HUMAN base";
    EXPECT_EQ(find(script, "camp")->y, 40 + 6);
}

TEST(ScriptFrames, ZeroZeroIsTheBaseInARelativeTableAndTheOriginInTheAbsoluteOne) {
    Script script = framed();
    ASSERT_EQ(resolve_points(script, kBases, kMapTiles, kMapTiles), "");
    EXPECT_EQ(find(script, "yard")->x, 200);
    EXPECT_EQ(find(script, "yard")->y, 190);
    EXPECT_EQ(find(script, "origin")->x, 0);
    EXPECT_EQ(find(script, "origin")->y, 0);
}

TEST(ScriptFrames, AbsolutePointsAreBitIdenticalAndAResolvedScriptResolvesToItself) {
    const auto parse = protekt::app::load_scenario_data(kFramed);
    ASSERT_TRUE(parse.ok);
    Script script = parse.data.script;
    ASSERT_EQ(resolve_points(script, kBases, kMapTiles, kMapTiles), "");
    EXPECT_EQ(find(script, "ridge")->x, 10);
    EXPECT_EQ(find(script, "ridge")->y, 20);
    Script again = script;
    ASSERT_EQ(resolve_points(again, Bases{{{1, 1}, {2, 2}}}, kMapTiles, kMapTiles), "");
    for (std::size_t i = 0; i < script.points.size(); ++i) {
        EXPECT_EQ(again.points[i].x, script.points[i].x);
        EXPECT_EQ(again.points[i].y, script.points[i].y);
    }
}

TEST(ScriptFrames, AResultOffTheMapIsRefusedByNameAndTheScriptIsLeftAsItWas) {
    Script script = framed();
    const std::string refusal = resolve_points(script, Bases{{{30, 40}, {200, 190}}}, 202, 205);
    EXPECT_NE(refusal.find("'gate'"), std::string::npos) << refusal;
    EXPECT_NE(refusal.find("alien"), std::string::npos) << refusal;
    EXPECT_NE(refusal.find("(203, 188)"), std::string::npos) << refusal; // where it landed
    EXPECT_NE(refusal.find("off the 202x205 map"), std::string::npos) << refusal;
    EXPECT_EQ(find(script, "gate")->frame, PointFrame::Alien) << "untouched on a refusal";
    EXPECT_EQ(find(script, "gate")->x, 3);
    // North of the map is refused the same way: gate is [3, -2] from an alien base on row 1.
    Script north = framed();
    const std::string refused
        = resolve_points(north, Bases{{{30, 40}, {200, 1}}}, kMapTiles, kMapTiles);
    EXPECT_NE(refused.find("'gate'"), std::string::npos) << refused;
    EXPECT_NE(refused.find("(203, -1)"), std::string::npos) << refused;
}

TEST(ScriptFrames, AnUnresolvedPointIsRefusedByTheGroundCheckRatherThanReadAsATile) {
    const Script script = framed();
    const std::string refusal = check_script(script, 1, kMapTiles, kMapTiles);
    EXPECT_NE(refusal.find("never resolved"), std::string::npos) << refusal;
}

TEST(ScriptFrames, MovingABaseInTheMapMovesEveryPointOfThatBaseAndNothingElse) {
    std::ifstream in(std::string(PROTEKT_SOURCE_DIR) + "/assets/maps/proving_ground.map");
    std::stringstream text;
    text << in.rdbuf();
    protekt::app::MapDoc map = protekt::app::parse_map(text.str()).map;
    const auto resolved = [&](const protekt::app::MapDoc& doc) {
        const auto bases = protekt::app::map_bases(doc);
        EXPECT_TRUE(bases[0].has_value() && bases[1].has_value());
        Script script = framed();
        EXPECT_EQ(resolve_points(script, Bases{*bases[0], *bases[1]}, doc.width, doc.height), "");
        return script;
    };
    const Script before = resolved(map);
    ASSERT_EQ(protekt::app::place_spawn(map, "enemy", 50, 52),
              ""); // the alien base moves by (-7, -5)
    const Script after = resolved(map);
    ASSERT_EQ(before.points.size(), after.points.size());
    for (std::size_t i = 0; i < before.points.size(); ++i) {
        const bool follows = before.points[i].name == "gate" || before.points[i].name == "yard";
        EXPECT_EQ(after.points[i].x - before.points[i].x, follows ? -7 : 0)
            << before.points[i].name;
        EXPECT_EQ(after.points[i].y - before.points[i].y, follows ? -5 : 0)
            << before.points[i].name;
    }
}

TEST(ScriptFrames, AnOffsetNoBaseCouldBringOntoTheMapIsRefusedWhileReading) {
    const std::string far = kGroup + "[script]\n\n[script.points.of.alien]\nfar = [999, 0]\n";
    const auto parse = protekt::app::load_scenario_data(far);
    ASSERT_FALSE(parse.ok);
    EXPECT_NE(parse.error.find("'far'"), std::string::npos) << parse.error;
}

TEST(ScriptFrames, TheTemplateTeachesAllThreeTablesAndSaysWhichIsWhich) {
    const std::string text = protekt::app::scenario_template();
    for (const char* header : {"\n[script.alien.points]\n", "\n[script.alien.points.of.alien]\n",
                               "\n[script.alien.points.of.human]\n"}) {
        EXPECT_NE(text.find(header), std::string::npos) << header;
    }
    EXPECT_NE(text.find("ABSOLUTE"), std::string::npos);
    EXPECT_NE(text.find("FROM THE ALIEN BASE"), std::string::npos);
    EXPECT_NE(text.find("FROM THE HUMAN BASE"), std::string::npos);
    const auto parse = protekt::app::load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    int relative = 0;
    for (const ScriptPoint& point : parse.data.script_alien.points) {
        relative += point.frame == PointFrame::Absolute ? 0 : 1;
    }
    EXPECT_EQ(relative, 4);
}

} // namespace

// G121: "ENEMY" IS RELATIVE. `to = "enemy"` is the side the script's own section is NOT, so it is
// decidable wherever it is written: `[script.alien]`'s is human, `[script.human]`'s is alien, and
// `[script]`'s once `choose_script` says whose script it is. A wave that names its OWN side is
// refused (a plan cannot attack itself), at load for a sided section and at go-live for `[script]`.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::app::load_scenario_data;
using protekt::app::scenario_template;

const std::string kGroup = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 4\ndy = 0\n\n";

std::string wave(const std::string& header, const std::string& to) {
    return "[[" + header + "]]\nname = \"w\"\nto = \"" + to + "\"\nunits = [\"tank\"]\nat = 600\n";
}

std::string sided(const std::string& side, const std::string& to) {
    return kGroup + "[script." + side + "]\n" + wave("script." + side + ".waves", to);
}

std::string plain(const std::string& to) {
    return kGroup + "[script]\n" + wave("script.waves", to);
}

bool names(const std::string& text, std::initializer_list<const char*> all) {
    return std::all_of(all.begin(), all.end(),
                       [&](const char* s) { return text.find(s) != std::string::npos; });
}

} // namespace

TEST(EnemyRelative, InAnAlienSectionEnemyIsHuman) {
    const auto parse = load_scenario_data(sided("alien", "enemy"));
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(parse.data.script_alien.waves.at(0).to, "human");
}

TEST(EnemyRelative, InAHumanSectionEnemyIsAlien) {
    const auto parse = load_scenario_data(sided("human", "enemy"));
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(parse.data.script_human.waves.at(0).to, "alien");
}

TEST(EnemyRelative, InScriptEnemyIsDecidedWhenTheDrivenSideIs) {
    auto parse = load_scenario_data(plain("enemy"));
    ASSERT_TRUE(parse.ok) << parse.error; // load cannot know whose it is
    auto human_plays = parse;
    ASSERT_EQ(choose_script(human_plays.data, /*playing_alien=*/false), "");
    EXPECT_EQ(human_plays.data.script.waves.at(0).to, "human"); // alien scripted: enemy is human
    auto alien_plays = parse;
    ASSERT_EQ(choose_script(alien_plays.data, /*playing_alien=*/true), "");
    EXPECT_EQ(alien_plays.data.script.waves.at(0).to, "alien"); // human scripted: enemy is alien
}

TEST(EnemyRelative, AlienIsALegalToInAHumanSection) {
    const auto parse = load_scenario_data(sided("human", "alien"));
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(parse.data.script_human.waves.at(0).to, "alien");
}

TEST(EnemyRelative, ASidedPlanThatNamesItsOwnSideIsRefusedAtLoadWithItsLine) {
    for (const auto& [side, own] : {std::pair{"human", "human"}, std::pair{"alien", "alien"}}) {
        const auto parse = load_scenario_data(sided(side, own));
        ASSERT_FALSE(parse.ok) << side;
        EXPECT_TRUE(names(parse.error, {"line 8", "wave \"w\"", "cannot attack itself",
                                        "to = \"enemy\"", "other side's section"}))
            << parse.error;
    }
}

TEST(EnemyRelative, AScriptThatNamesTheScriptedSideIsRefusedWhenItGoesLive) {
    // `[script]` is the side NOT driven: playing human it is the alien's, so `to = "alien"` is
    // its own side; with --alien it is the human's, so `to = "human"` is.
    auto to_alien = load_scenario_data(plain("alien"));
    ASSERT_TRUE(to_alien.ok) << to_alien.error;
    EXPECT_EQ(choose_script(to_alien.data, true), "");
    const std::string a = choose_script(to_alien.data, false);
    EXPECT_TRUE(names(a, {"line 8", "wave \"w\"", "cannot attack itself", "to = \"enemy\""})) << a;
    auto to_human = load_scenario_data(plain("human"));
    ASSERT_TRUE(to_human.ok) << to_human.error;
    EXPECT_EQ(choose_script(to_human.data, false), "");
    const std::string h = choose_script(to_human.data, true);
    EXPECT_TRUE(names(h, {"line 8", "wave \"w\"", "cannot attack itself", "to = \"enemy\""})) << h;
}

TEST(EnemyRelative, ANamedPointStillWinsTheWord) {
    const std::string text = kGroup + "[script.alien]\n[script.alien.points]\nenemy = [10, 10]\n"
                             + wave("script.alien.waves", "enemy");
    const auto parse = load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(parse.data.script_alien.waves.at(0).to, "enemy"); // the point, as it always was
}

TEST(EnemyRelative, AWaveToEnemyIssuesWhatAWaveToHumanIssued) {
    const auto run = [](const std::string& to) {
        auto parse = load_scenario_data(sided("alien", to));
        EXPECT_TRUE(parse.ok) << parse.error;
        EXPECT_EQ(choose_script(parse.data, false), std::string{});
        Sim sim = Sim::create(skirmish(42, parse.data));
        protekt::ai::ScriptedCommander commander;
        commander.set_script(parse.data.script, observe(sim, Side::Enemy));
        std::size_t orders_issued = 0;
        std::vector<Order> orders;
        for (Tick t = 0; t < 700; ++t) {
            commander.think(observe(sim, Side::Enemy), orders);
            sim.step();
        }
        orders_issued = orders.size();
        return std::pair{orders_issued, sim.state_hash()};
    };
    EXPECT_EQ(run("enemy"), run("human"));
}

TEST(EnemyRelative, TheTemplateParsesAndSaysEnemy) {
    const std::string text = scenario_template();
    EXPECT_NE(text.find("to = \"enemy\""), std::string::npos);
    std::string flat; // the comment wraps its lines: read the prose as one
    for (const char c : text) {
        flat += c == '\n' ? ' ' : c;
    }
    while (flat.find("  ") != std::string::npos) {
        flat.replace(flat.find("  "), 2, " ");
    }
    while (flat.find("# ") != std::string::npos) {
        flat.erase(flat.find("# "), 2);
    }
    EXPECT_NE(flat.find("[script] is the side you are NOT driving"), std::string::npos) << flat;
    const auto parse = load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
}

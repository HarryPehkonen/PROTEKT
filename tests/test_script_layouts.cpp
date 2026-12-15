// G85: A BASE THAT MAKES SENSE. `[script.layouts.NAME]` names points for the recycler, the turrets
// and the tanks; the seed picks ONE layout, and the waves, holds and economy (which refer to points
// by name) are untouched. Without layouts the script is exactly what it was.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt::sim;
using protekt::ai::ScriptedCommander;

std::string read_scenario(const std::string& name) {
    std::ifstream in(std::string(PROTEKT_SOURCE_DIR) + "/assets/scenarios/" + name);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// A script with two layouts over four points.
const std::string kTwo = R"([[group]]
kind = "tank"
count = 2
dx = 8
dy = 2

[[group]]
kind = "turret"
count = 2
dx = 5
dy = -3

[script]

[script.points]
a_yard   = [48, 40]
a_gate   = [48, 34]
b_yard   = [40, 48]
b_gate   = [34, 48]

[script.economy]
deploy = "a_yard"

[script.layouts.alpha]
recycler = "a_yard"
turrets  = ["a_gate"]
tanks    = ["a_gate"]

[script.layouts.beta]
recycler = "b_yard"
turrets  = ["b_gate", "a_gate"]
)";

Script parse_script(const std::string& text) {
    const auto parse = protekt::app::load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    return parse.data.script;
}

TEST(ScriptLayouts, TheSameSeedPicksTheSameLayoutAndADifferentSeedCanPickAnother) {
    for (std::uint64_t seed = 0; seed < 64; ++seed) {
        EXPECT_EQ(layout_index(seed, 2), layout_index(seed, 2));
        EXPECT_EQ(layout_index(seed, 1), 0U); // the only layout is always the one
        EXPECT_LT(layout_index(seed, 3), 3U);
    }
    std::set<std::size_t> seen;
    int agrees_with_plain_modulo = 0;
    for (std::uint64_t seed = 0; seed < 64; ++seed) {
        seen.insert(layout_index(seed, 2));
        agrees_with_plain_modulo += layout_index(seed, 2) == seed % 2 ? 1 : 0;
    }
    EXPECT_EQ(seen.size(), 2U);
    // DERIVED, NOT SHARED: the layout is not the map seed's own parity.
    EXPECT_GT(agrees_with_plain_modulo, 0);
    EXPECT_LT(agrees_with_plain_modulo, 64);

    const Script script = parse_script(kTwo);
    std::set<std::string> chosen;
    for (std::uint64_t seed = 0; seed < 64; ++seed) {
        const ResolvedScript once = resolve_layout(script, seed);
        const ResolvedScript twice = resolve_layout(script, seed);
        ASSERT_TRUE(once.error.empty()) << once.error;
        EXPECT_EQ(once.script.layout, twice.script.layout);
        chosen.insert(once.script.layout);
    }
    EXPECT_EQ(chosen, (std::set<std::string>{"alpha", "beta"}));
}

TEST(ScriptLayouts, AScriptWithoutLayoutsIsNotTouched) {
    for (const char* file : {"waves.toml", "alien_economy.toml", "alien_choke.toml"}) {
        const Script script = parse_script(read_scenario(file));
        ASSERT_TRUE(script.layouts.empty()) << file;
        for (const std::uint64_t seed : {0ULL, 1ULL, 42ULL, 20261023ULL}) {
            const ResolvedScript resolved = resolve_layout(script, seed);
            EXPECT_TRUE(resolved.error.empty());
            EXPECT_TRUE(resolved.script.layout.empty());
            EXPECT_EQ(resolved.script.points.size(), script.points.size());
            EXPECT_EQ(resolved.script.waves.size(), script.waves.size());
            EXPECT_EQ(resolved.script.holds.size(), script.holds.size());
            EXPECT_EQ(resolved.script.economy.deploy, script.economy.deploy);
            EXPECT_EQ(resolved.script.economy.mine, script.economy.mine);
            EXPECT_EQ(resolved.script.economy.build, script.economy.build);
        }
    }
    // Forcing a layout on a script that has none says so, rather than playing silently.
    EXPECT_FALSE(
        resolve_layout(parse_script(read_scenario("waves.toml")), 1, "north").error.empty());
}

TEST(ScriptLayouts, AChosenLayoutIsFoldedIntoTheScript) {
    const Script script = parse_script(kTwo);
    ASSERT_EQ(script.layouts.size(), 2U);
    const ResolvedScript beta = resolve_layout(script, 1, "beta");
    ASSERT_TRUE(beta.error.empty()) << beta.error;
    EXPECT_EQ(beta.script.layout, "beta");
    EXPECT_TRUE(beta.script.layouts.empty());
    EXPECT_EQ(beta.script.economy.deploy, "b_yard"); // the layout's recycler replaces the script's
    ASSERT_EQ(beta.script.holds.size(), 2U);         // one hold per turret point
    EXPECT_EQ(beta.script.holds[0].at, "b_gate");
    EXPECT_EQ(beta.script.holds[0].units, std::vector<UnitKind>{UnitKind::Turret});
    EXPECT_EQ(beta.script.holds[1].at, "a_gate");
    const ResolvedScript alpha = resolve_layout(script, 1, "alpha");
    EXPECT_EQ(alpha.script.holds.size(), 2U); // a turret and a tank
    EXPECT_EQ(alpha.script.holds[1].units, std::vector<UnitKind>{UnitKind::Tank});
    const ResolvedScript nope = resolve_layout(script, 1, "gamma");
    EXPECT_NE(nope.error.find("gamma"), std::string::npos) << nope.error;
    EXPECT_NE(nope.error.find("alpha"), std::string::npos) << nope.error;
}

TEST(ScriptLayouts, ATypoNamesTheLayoutAndThePoint) {
    const auto bad = [&](const std::string& layouts) {
        return protekt::app::load_scenario_data(
            std::string("[[group]]\nkind = \"tank\"\ncount = 1\ndx = 1\ndy = "
                        "1\n[script]\n[script.points]\nyard = [48, 40]\n")
            + layouts);
    };
    const auto typo = bad("[script.layouts.north]\nrecycler = \"yrad\"\n");
    EXPECT_FALSE(typo.ok);
    EXPECT_NE(typo.error.find("north"), std::string::npos) << typo.error;
    EXPECT_NE(typo.error.find("yrad"), std::string::npos) << typo.error;
    const auto turret = bad("[script.layouts.north]\nturrets = [\"yard\", \"gaet\"]\n");
    EXPECT_FALSE(turret.ok);
    EXPECT_NE(turret.error.find("gaet"), std::string::npos) << turret.error;
    EXPECT_FALSE(bad("[script.layouts.north]\n").ok); // places nothing
    EXPECT_FALSE(bad("[script.layouts.n]\nrecycler = \"yard\"\n[script.layouts.n]\n").ok);
    EXPECT_FALSE(bad("[script.layouts.n]\nrecycler = [48, 40]\n").ok); // never raw tiles
    EXPECT_FALSE(bad("[script.layouts.n]\nrecycler = \"yard\"\nrecycler = \"yard\"\n").ok);
    EXPECT_FALSE(bad("[script.layouts.n]\nspares = [\"yard\"]\n").ok);
    EXPECT_TRUE(bad("[script.layouts.n]\nrecycler = \"yard\"\n").ok);
    // Built in code, the same refusal comes from the resolver.
    Script script;
    script.points.push_back(ScriptPoint{"yard", 48, 40});
    script.layouts.push_back(ScriptLayout{"east", "yard", {"nowhere"}, {}});
    const ResolvedScript resolved = resolve_layout(script, 0);
    EXPECT_NE(resolved.error.find("east"), std::string::npos);
    EXPECT_NE(resolved.error.find("nowhere"), std::string::npos);
}

struct Battle {
    protekt::world::MapGround ground;
    std::optional<protekt::world::ScopedGround> guard;
    ScenarioData data;
    std::uint64_t seed{};
    std::unique_ptr<Sim> sim;
    ScriptedCommander enemy;

    explicit Battle(const std::string& text, const std::string& layout) {
        const auto map = protekt::app::load_map_file(std::string(PROTEKT_SOURCE_DIR)
                                                     + "/assets/maps/proving_ground.map");
        EXPECT_TRUE(map.ok) << map.error;
        ground = protekt::app::map_ground(map.map);
        guard.emplace(ground);
        const auto parse = protekt::app::load_scenario_data(text);
        EXPECT_TRUE(parse.ok) << parse.error;
        data = protekt::app::map_scenario_data(map.map, parse.data);
        seed = map.map.seed;
        sim = std::make_unique<Sim>(Sim::create(skirmish(seed, data)));
        ResolvedScript resolved = resolve_layout(data.script, seed, layout);
        EXPECT_TRUE(resolved.error.empty()) << resolved.error;
        EXPECT_TRUE(check_layouts(data.script, seed, sim->units(), sim->volumes()).empty())
            << check_layouts(data.script, seed, sim->units(), sim->volumes());
        data.script = std::move(resolved.script);
        enemy.set_script(data.script, observe(*sim, Side::Enemy));
    }
    void run(Tick ticks) {
        for (Tick t = 0; t < ticks; ++t) {
            std::vector<Order> orders;
            enemy.think(observe(*sim, Side::Enemy), orders);
            for (const Order& order : orders) {
                sim->enqueue(order);
            }
            sim->step();
        }
    }
};

std::int64_t tiles_apart(const Unit& u, int x, int y) {
    const std::int64_t dx = u.x.floor_int() - x;
    const std::int64_t dy = u.y.floor_int() - y;
    return dx * dx + dy * dy;
}

// HIS ACCEPTANCE: in each base, the turrets are near the recycler they belong to.
TEST(ScriptLayouts, InEveryLayoutTheTurretsStandNearTheirRecycler) {
    const std::string text = read_scenario("alien_layouts.toml");
    const Script script = parse_script(text);
    ASSERT_GE(script.layouts.size(), 2U);
    for (const ScriptLayout& layout : script.layouts) {
        Battle battle(text, layout.name);
        const auto point = [&](const std::string& name) {
            for (const ScriptPoint& p : battle.data.script.points) {
                if (p.name == name) {
                    return p;
                }
            }
            return ScriptPoint{};
        };
        const ScriptPoint site = point(layout.recycler);
        battle.run(8 * 60 * 30);
        int turrets_up = 0;
        bool recycler_down = false;
        for (const Unit& u : battle.sim->units()) {
            if (!u.alive || u.side != Side::Enemy) {
                continue;
            }
            if (u.kind == UnitKind::DeployedTurret) {
                ++turrets_up;
                EXPECT_LE(tiles_apart(u, site.x, site.y), 14 * 14)
                    << "layout " << layout.name << ": a turret is far from the recycler";
            }
            recycler_down = recycler_down || u.kind == UnitKind::DeployedRecycler;
        }
        EXPECT_EQ(turrets_up, static_cast<int>(layout.turrets.size())) << layout.name;
        EXPECT_TRUE(recycler_down) << layout.name;
    }
}

TEST(ScriptLayouts, ALayoutThatCannotBeStoodOnIsRefusedByLayoutAndPoint) {
    // The brief's own example puts a turret on the recycler's footprint: refused, by name.
    const std::string text = std::string(R"([[group]]
kind = "turret"
count = 1
dx = 1
dy = 1
[[group]]
kind = "recycler"
count = 1
dx = 2
dy = 2
[script]
[script.points]
shelf = [48, 40]
[script.layouts.north]
recycler = "shelf"
turrets  = ["shelf"]
)");
    Battle battle(read_scenario("alien_layouts.toml"), "");
    const auto parse = protekt::app::load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    const std::string refusal
        = check_layouts(parse.data.script, battle.seed, battle.sim->units(), battle.sim->volumes());
    EXPECT_NE(refusal.find("layout 'north'"), std::string::npos) << refusal;
    EXPECT_NE(refusal.find("shelf"), std::string::npos) << refusal;
}

// A battle played with `--layout` forced replays on the same layout; one that forced none writes
// the header it always wrote.
TEST(ScriptLayouts, AForcedLayoutRidesTheDumpAndNoneLeavesItAlone) {
    const Sim sim = Sim::create(skirmish(42));
    protekt::app::DumpContext plain;
    EXPECT_EQ(protekt::app::write_dump(sim, plain).find("\nlayout "), std::string::npos);
    protekt::app::DumpContext forced;
    forced.layout = "north";
    const std::string text = protekt::app::write_dump(sim, forced);
    EXPECT_NE(text.find("\nlayout north\n"), std::string::npos);
    std::string error;
    protekt::app::Dump unread;
    unread.layout = "unread";
    const protekt::app::Dump back = protekt::app::parse_dump(text, &error).value_or(unread);
    EXPECT_EQ(back.layout, "north") << error;
    const protekt::app::Dump none
        = protekt::app::parse_dump(protekt::app::write_dump(sim, plain), &error).value_or(unread);
    EXPECT_TRUE(none.layout.empty()) << error;
}

} // namespace

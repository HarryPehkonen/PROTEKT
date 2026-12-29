// G177: missions/contest, A MISSION WHOSE ENEMY CHANGES ITS MIND. It is content, so what is held
// here is what he was promised of it: it checks clean, every state fits its side's ground, both
// sides attack and come again, neither breeds scavengers, and it plays from every chair.
#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protekt/ai/manager.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/watch.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/world.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using namespace protekt;

const fs::path kContest = fs::path(PROTEKT_SOURCE_DIR) / "missions" / "contest";
constexpr std::array<const char*, 2> kPeople{"human", "alien"};
constexpr std::array<sim::Side, 2> kSides{sim::Side::Player, sim::Side::Enemy};

std::string slurp(const fs::path& path) {
    std::string text;
    EXPECT_TRUE(app::read_file(path, text)) << path;
    return text;
}

/// The mission as a watch opens it, its ground installed for as long as this lives.
struct Opened {
    app::Mission mission = app::find_mission(kContest);
    app::MapParse map = app::parse_map(slurp(mission.map));
    world::ScopedGround ground{app::map_ground(map.map)};
    sim::ScenarioData data
        = app::map_scenario_data(map.map, app::load_scenario_data(slurp(mission.plan)).data);
    sim::Bases bases{};
    std::vector<std::string> refusals{};

    Opened() {
        sim::choose_watch_scripts(data);
        bases = sim::base_tiles(map.map.seed, data);
        for (sim::Script* script : {&data.player_script, &data.script}) {
            refusals.push_back(settle(*script));
        }
    }
    /// The points of `script` made tiles. Why it cannot be played here, or empty.
    std::string settle(sim::Script& script) const {
        std::string refusal = sim::resolve_points(script, bases, map.map.width, map.map.height);
        return refusal.empty()
                   ? sim::check_script(script, map.map.seed, map.map.width, map.map.height)
                   : refusal;
    }
};

/// What one watched battle on the map's own seed showed.
struct Battle {
    std::string said;       ///< every change of state, as a watch prints it
    std::string complaints; ///< every state that would not apply
    std::array<std::ptrdiff_t, 2> most_scavengers{}; ///< humans first, in either form
    std::array<int, 2> raids{};
};

/// A RAID is three tanks or more within thirty tiles of the other side's base, and it is over when
/// there has been none for fifty seconds. Not "40_assault went live": an army whose march order is
/// refused is in that state too, and never leaves home.
constexpr int kRaidTiles = 30;
constexpr std::size_t kRaidTanks = 3;
constexpr sim::Tick kRaidQuiet = 1500;

/// Both sides have raided, and one has come again, by here. A tick is about 3 ms in Debug.
/// (G185: was 19800. The aliens came again at 19740 then; since a unit no longer rolls into another
/// the fights go otherwise, it is the humans who come again, at 23730, and they win at 24231.)
constexpr sim::Tick kLongEnough = 24000;

/// The raids of one side, told every second who of it is alive.
class Raids {
public:
    void look(sim::Tick now, const sim::Sim& sim, sim::Side side, const sim::BaseTile& target) {
        for (const sim::Unit& unit : sim.units()) {
            const int dx = unit.x.floor_int() - target.x;
            const int dy = unit.y.floor_int() - target.y;
            if (!unit.alive || unit.side != side || unit.kind != sim::UnitKind::Tank
                || dx * dx + dy * dy > kRaidTiles * kRaidTiles) {
                continue;
            }
            if (now - last_ > kRaidQuiet) {
                there_.clear();
            }
            last_ = now;
            if (there_.insert(unit.id.value).second && there_.size() == kRaidTanks) {
                ++count_;
            }
        }
    }
    [[nodiscard]] int count() const { return count_; }

private:
    std::set<std::uint32_t> there_;
    sim::Tick last_{};
    int count_{};
};

Battle battle() {
    Battle seen;
    Opened open;
    app::WatchSetup setup;
    setup.seed = open.map.map.seed;
    setup.bases = open.bases;
    setup.thresholds = open.mission.thresholds;
    app::Watcher watcher(sim::Sim::create(sim::skirmish(setup.seed, open.data)),
                         open.data.player_script, open.data.script, setup);
    std::ostringstream out;
    std::ostringstream err;
    watcher.manage(open.mission.managed, "", out, err);
    std::array<Raids, 2> raids;
    while (watcher.tick() < kLongEnough && watcher.advance(30) != 0) {
        for (std::size_t side = 0; side < kSides.size(); ++side) {
            raids.at(side).look(watcher.tick(), watcher.world(), kSides.at(side),
                                open.bases.at(1 - side));
            const auto count = std::count_if(
                watcher.world().units().begin(), watcher.world().units().end(),
                [side](const sim::Unit& unit) {
                    return unit.alive && unit.side == kSides.at(side)
                           && sim::asset_kind(unit.kind) == sim::UnitKind::Scavenger;
                });
            seen.most_scavengers.at(side) = std::max(seen.most_scavengers.at(side), count);
        }
    }
    seen.said = out.str();
    seen.complaints = err.str();
    seen.raids = {raids.at(0).count(), raids.at(1).count()};
    return seen;
}

class ContestMission : public ::testing::Test {
protected:
    void SetUp() override {
        const app::Mission mission = app::find_mission(kContest);
        ASSERT_EQ(mission.error, "");
        ASSERT_TRUE(mission.doctrines.at(0).has_value());
        ASSERT_TRUE(mission.doctrines.at(1).has_value());
    }
};

TEST_F(ContestMission, TheCheckerReadsItAndWarnsOfNothing) {
    const fs::path stem
        = fs::temp_directory_path() / ("protekt-g177-check-" + std::to_string(::getpid()));
    const std::string command = std::string(PROTEKT_MAP) + " check '" + kContest.string() + "' >'"
                                + stem.string() + ".out' 2>'" + stem.string() + ".err'";
    EXPECT_EQ(std::system(command.c_str()), 0);
    const std::string out = slurp(stem.string() + ".out");
    EXPECT_EQ(slurp(stem.string() + ".err"), "");
    fs::remove(stem.string() + ".out");
    fs::remove(stem.string() + ".err");
    EXPECT_EQ(out.find("WARNING"), std::string::npos) << out;
    EXPECT_NE(out.find("[doctrine.human]: starts in 10_open"), std::string::npos) << out;
    EXPECT_NE(out.find("[doctrine.alien]: starts in 10_open"), std::string::npos) << out;
    EXPECT_EQ(out.find("leads out of it"), std::string::npos) << "a state it never leaves: " << out;
}

/// Going live asks a state only for passable ground. This asks what a battle's own opening is asked
/// too -- a deploy site the recycler fits, a hold its units reach and all fit round, none inside
/// the recycler -- and of the states a battle may not visit for an hour.
TEST_F(ContestMission, EveryStateFitsTheGroundOfItsOwnSide) {
    const Opened open;
    for (const std::string& refusal : open.refusals) {
        ASSERT_EQ(refusal, "");
    }
    const std::uint64_t seed = open.map.map.seed;
    const sim::Sim sim = sim::Sim::create(sim::skirmish(seed, open.data));
    for (std::size_t people = 0; people < kPeople.size(); ++people) {
        for (const char* name :
             {"10_open", "20_fortify", "30_defend", "40_assault", "50_last_stand"}) {
            const std::string state = std::string(name) + "_" + kPeople.at(people);
            SCOPED_TRACE(state);
            const app::StatePlan* plan = open.mission.managed.state(state);
            ASSERT_NE(plan, nullptr);
            const std::optional<ai::Doctrine>& doctrine = open.mission.doctrines.at(people);
            EXPECT_TRUE(doctrine.has_value() && doctrine->names(state)) << "never entered";
            app::ScenarioParse parsed = app::load_plan_data(plan->text);
            ASSERT_TRUE(parsed.ok) << parsed.error;
            ASSERT_EQ(sim::choose_script(parsed.data, people == 0), "");
            sim::Script& script = parsed.data.script;
            EXPECT_EQ(open.settle(script), "");
            EXPECT_EQ(sim::check_script_sites(script, seed, sim.units()), "");
            EXPECT_EQ(sim::check_script_holds(script, seed, sim.units(), sim.volumes(),
                                              kSides.at(people)),
                      "");
            EXPECT_TRUE(script.economy.build.empty()) << "`build` goes round for ever";
            // Any tank of the side will do: they all open beside each other.
            const auto tank = std::find_if(
                sim.units().begin(), sim.units().end(), [people](const sim::Unit& unit) {
                    return unit.side == kSides.at(people) && unit.kind == sim::UnitKind::Tank;
                });
            ASSERT_NE(tank, sim.units().end());
            for (const sim::ScriptWave& wave : script.waves) {
                EXPECT_NE(wave.why, "") << wave.name;
                const auto point
                    = std::find_if(script.points.begin(), script.points.end(),
                                   [&wave](const auto& each) { return each.name == wave.to; });
                if (point == script.points.end()) {
                    EXPECT_EQ(wave.to, kPeople.at(1 - people)) << wave.name; // what "enemy" became
                    continue;
                }
                EXPECT_EQ(
                    sim::hold_ground(seed, sim.units(), sim.volumes(), *tank, point->x, point->y),
                    sim::HoldGround::Ok)
                    << "no tank can go to '" << wave.to << "' (" << point->x << ", " << point->y
                    << "), so '" << wave.name << "' would never leave";
            }
        }
    }
}

/// HIS ACCEPTANCE, as far as a machine can say it: it builds up, comes, falls back, comes again.
/// And its scavengers are built up to the minimum and never past it. ONE test, because the shards
/// are processes: two would each play the battle, a minute in Debug.
TEST_F(ContestMission, BothSidesAttackOneComesAgainAndNeitherBreedsScavengers) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP()
            << "one thread, twenty thousand ticks: minutes under ThreadSanitizer, which has "
               "nothing to find in it";
    }
    const Battle seen = battle();
    EXPECT_EQ(seen.complaints, "");
    EXPECT_GE(seen.raids.at(0), 1) << seen.said;
    EXPECT_GE(seen.raids.at(1), 1) << seen.said;
    EXPECT_GE(std::max(seen.raids.at(0), seen.raids.at(1)), 2) << seen.said;
    EXPECT_NE(seen.said.find("HUMAN goes to 30_defend"), std::string::npos) << seen.said;

    const app::Mission mission = app::find_mission(kContest);
    for (std::size_t people = 0; people < kPeople.size(); ++people) {
        SCOPED_TRACE(kPeople.at(people));
        const app::StatePlan* plan
            = mission.managed.state(std::string("20_fortify_") + kPeople.at(people));
        ASSERT_NE(plan, nullptr);
        const std::vector<sim::ScriptMinimum> lines
            = app::load_plan_data(plan->text).data.script.maintain;
        const auto line = std::find_if(lines.begin(), lines.end(), [](const auto& minimum) {
            return minimum.kind == sim::UnitKind::Scavenger;
        });
        ASSERT_NE(line, lines.end());
        EXPECT_EQ(seen.most_scavengers.at(people), line->count);
    }
}

/// The game itself, from each chair and from neither, past the first change of mind.
TEST_F(ContestMission, ItPlaysFromBothChairsAndInAWatch) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer; see "
                        "docs/PLAN.md";
    }
    const fs::path trace
        = fs::temp_directory_path() / ("protekt-g177-" + std::to_string(::getpid()) + ".trace");
    const auto play = [](std::vector<std::string> words) {
        for (const char* word :
             {"--headless", "--no-sound", "--width", "32", "--height", "24", "--slow-frame-ms", "0",
              "--frames", "4", "--ticks-per-frame", "240", "--scenario"}) {
            words.emplace_back(word);
        }
        words.push_back(kContest.string());
        const std::vector<std::string_view> args(words.begin(), words.end());
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(app::run_game_cli(args, out, err), 0) << err.str();
        EXPECT_EQ(err.str().find("cannot go to"), std::string::npos) << err.str();
        return out.str();
    };
    const std::string watched = play({"--watch"});
    EXPECT_NE(watched.find("tick 900: HUMAN goes to 20_fortify"), std::string::npos) << watched;
    EXPECT_NE(watched.find("tick 900: ALIEN goes to 20_fortify"), std::string::npos) << watched;

    (void)play({"--script-trace", trace.string()});
    EXPECT_NE(slurp(trace).find("[900] manager: 10_open_alien -> 20_fortify_alien"),
              std::string::npos)
        << slurp(trace);
    (void)play({"--alien", "--script-trace", trace.string()});
    EXPECT_NE(slurp(trace).find("[900] manager: 10_open_human -> 20_fortify_human"),
              std::string::npos)
        << slurp(trace);
    fs::remove(trace);
}

} // namespace

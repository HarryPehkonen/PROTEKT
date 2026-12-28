// G152: THE CHAIR AND THE SCRIPT ARE ONE ANSWER. `--alien` seats him at the alien's own units and
// the humans' script commands the humans' own; `--watch` commands both. Every battle here is
// played by the app's own frame loop (`run_game_cli`, or `Watcher`, the watch's), and judged by
// where the units stand, not by what a trace line claims.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/args.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/order_gate.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/watch.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt;
namespace fs = std::filesystem;

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif
constexpr const char* kTsanReason
    = "the Vulkan driver races inside itself under ThreadSanitizer; the plain build runs this";

constexpr std::uint64_t kSeed = 42;

std::string group(const std::string& side, const std::string& kind, int dx, int dy) {
    return "[[" + side + ".group]]\nkind = \"" + kind + "\"\ncount = 1\ndx = " + std::to_string(dx)
           + "\ndy = " + std::to_string(dy) + "\n\n";
}

/// One side's plan: its tank out to a point 12 tiles from its own base at once.
std::string plan(const std::string& side, int offset) {
    const std::string script = "script." + side;
    return "[" + script + ".points.of." + side + "]\nout = [" + std::to_string(offset) + ", 0]\n\n"
           + "[[" + script + ".holds]]\nat = \"out\"\nunits = [\"tank\"]\n\n";
}

/// Nothing here moves unless somebody commands it: a tank and a recycler a side.
const std::string kBoth = group("human", "tank", 6, 2) + group("human", "recycler", -3, -3)
                          + group("alien", "tank", -6, 2) + group("alien", "recycler", 3, 3)
                          + plan("human", 12) + plan("alien", -12);

struct Stand {
    std::string kind{};
    bool human{};  ///< spawned nearer the humans' base than the aliens'
    bool player{}; ///< the sim's Player side: his
    int from_x{};
    int from_y{};
    int x{};
    int y{};
    /// Sent somewhere: an idle hull on a slope slides a tile downhill with no order at all.
    [[nodiscard]] bool moved() const {
        return std::abs(x - from_x) > 3 || std::abs(y - from_y) > 3;
    }
};

class BothSides : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = fs::path(::testing::TempDir())
               / (std::string("protekt_g152_")
                  + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(dir_);
        fs::create_directories(dir_);
    }
    void TearDown() override { fs::remove_all(dir_); }

    std::string file(const std::string& name, const std::string& text) const {
        const fs::path path = dir_ / name;
        std::ofstream(path, std::ios::binary) << text;
        return path.string();
    }

    /// Plays `scenario` (a file's path) through the CLI to tick 330: 12 frames of 30 ticks.
    int play(const std::string& scenario, const std::vector<std::string>& extra = {}) {
        std::vector<std::string> words{"--headless", "--no-sound", "--width",           "32",
                                       "--height",   "24",         "--frames",          "12",
                                       "--seed",     "42",         "--ticks-per-frame", "30",
                                       "--scenario", scenario};
        words.insert(words.end(), extra.begin(), extra.end());
        const std::vector<std::string_view> args(words.begin(), words.end());
        std::ostringstream out;
        std::ostringstream err;
        const int code = app::run_game_cli(args, out, err);
        out_ = out.str();
        err_ = err.str();
        return code;
    }

    /// Plays it and reads back where each unit began and where it stands at the last report. With
    /// no fog, because the report (G171) lists only the enemies its side knows.
    std::map<int, Stand> stands(const std::string& text, std::vector<std::string> extra = {}) {
        const auto parse = app::load_scenario_data(text);
        EXPECT_TRUE(parse.ok) << parse.error;
        const sim::Bases bases = sim::base_tiles(kSeed, parse.data);
        const std::string report = (dir_ / "report.txt").string();
        extra.insert(extra.end(), {"--no-fog", "--log-spawns", "--situation-report", report,
                                   "--script-trace", (dir_ / "trace.txt").string()});
        EXPECT_EQ(play(file("both.toml", text), extra), 0) << err_;
        std::map<int, Stand> units;
        std::istringstream spawns(out_);
        for (std::string line; std::getline(spawns, line);) {
            if (!line.starts_with("tick 0 status unit ")) {
                continue;
            }
            std::istringstream words(line.substr(std::string_view("tick 0 status unit ").size()));
            int id = 0;
            Stand unit;
            std::string skip;
            std::string side;
            double x = 0;
            double y = 0;
            words >> id >> unit.kind >> skip >> side >> skip >> x >> y;
            unit.player = side == "player";
            unit.x = unit.from_x = static_cast<int>(x);
            unit.y = unit.from_y = static_cast<int>(y);
            const auto far = [&](const sim::BaseTile& base) {
                const int dx = base.x - unit.x;
                const int dy = base.y - unit.y;
                return dx * dx + dy * dy;
            };
            unit.human = far(bases[0]) < far(bases[1]);
            units[id] = unit;
        }
        std::string now;
        EXPECT_TRUE(app::read_file(report, now));
        EXPECT_NE(now.find("\ntick 300\n"), std::string::npos) << now;
        std::size_t placed = 0;
        std::istringstream rows(now);
        for (std::string line; std::getline(rows, line);) {
            if (!line.starts_with("own ") && !line.starts_with("contact ")) {
                continue;
            }
            std::istringstream words(line);
            std::string skip;
            int id = 0;
            int x = 0;
            int y = 0;
            words >> skip >> id >> skip >> x >> y;
            units.at(id).x = x;
            units.at(id).y = y;
            ++placed;
        }
        EXPECT_EQ(placed, units.size()) << "a unit the report left out was judged by its spawn";
        EXPECT_TRUE(app::read_file(dir_ / "trace.txt", trace_));
        return units;
    }

    static std::string said(int id, const Stand& unit) {
        return "unit " + std::to_string(id) + " " + unit.kind + (unit.human ? " human" : " alien")
               + (unit.player ? " (his)" : " (scripted)") + " from " + std::to_string(unit.from_x)
               + "," + std::to_string(unit.from_y) + " to " + std::to_string(unit.x) + ","
               + std::to_string(unit.y);
    }

    fs::path dir_;
    std::string out_;
    std::string err_;
    std::string trace_;
};

TEST_F(BothSides, TheAliensChairScriptsTheHumansAndLeavesTheAliensToHim) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const auto units = stands(kBoth, {"--alien"});
    ASSERT_EQ(units.size(), 4U);
    for (const auto& [id, unit] : units) {
        EXPECT_NE(unit.player, unit.human) << "he drives the aliens: " << said(id, unit);
        EXPECT_EQ(unit.moved(), unit.human && unit.kind == "tank") << said(id, unit);
    }
    EXPECT_TRUE(trace_.starts_with(
        "script: human side scripted, alien side ignored (you are playing alien)\n"))
        << trace_;
    EXPECT_EQ(trace_.find("order refused"), std::string::npos) << trace_;
}

TEST_F(BothSides, TheHumansChairScriptsOnlyTheAliensAsEver) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const auto units = stands(kBoth);
    ASSERT_EQ(units.size(), 4U);
    for (const auto& [id, unit] : units) {
        EXPECT_EQ(unit.player, unit.human) << said(id, unit);
        EXPECT_EQ(unit.moved(), !unit.human && unit.kind == "tank") << said(id, unit);
    }
    EXPECT_TRUE(trace_.starts_with(
        "script: alien side scripted, human side ignored (you are playing human)\n"))
        << trace_;
    EXPECT_EQ(trace_.find("order refused"), std::string::npos) << trace_;
}

TEST_F(BothSides, TheTwoChairsSitInOneWorld) {
    // The very same units on the very same tiles, whoever sits where: only whose they are changes.
    for (const std::string& text :
         {kBoth, "[alien]\nlitter = 0\n\n[[group]]\nkind = \"tank\"\ncount = 2\n"
                 "dx = 8\ndy = 2\n\n[[group]]\nkind = \"recycler\"\n"
                 "count = 1\ndx = -3\ndy = -3\n"
                     + plan("human", 12) + plan("alien", -12)}) {
        auto parse = app::load_scenario_data(text);
        ASSERT_TRUE(parse.ok) << parse.error;
        ASSERT_EQ(sim::choose_script(parse.data, false), "");
        const sim::Scenario human = sim::skirmish(kSeed, parse.data);
        const sim::Bases bases = sim::base_tiles(kSeed, parse.data);
        ASSERT_EQ(sim::choose_script(parse.data, true), "");
        const sim::Scenario alien = sim::skirmish(kSeed, parse.data);
        const sim::Bases swapped = sim::base_tiles(kSeed, parse.data);
        for (std::size_t i = 0; i < 2; ++i) { // a script point's frame is a people, not a chair
            EXPECT_EQ(swapped.at(i).x, bases.at(i).x);
            EXPECT_EQ(swapped.at(i).y, bases.at(i).y);
            EXPECT_EQ(alien.bases.at(i), human.bases.at(1 - i));
        }
        ASSERT_EQ(alien.spawns.size(), human.spawns.size());
        ASSERT_EQ(alien.scrap.size(), human.scrap.size());
        for (const sim::Spawn& spawn : human.spawns) {
            const auto same = std::count_if(
                alien.spawns.begin(), alien.spawns.end(), [&](const sim::Spawn& other) {
                    return other.tile_x == spawn.tile_x && other.tile_y == spawn.tile_y
                           && other.kind == spawn.kind && other.side != spawn.side;
                });
            EXPECT_EQ(same, 1) << spawn.tile_x << "," << spawn.tile_y;
        }
        ASSERT_EQ(alien.pools.size(), human.pools.size());
        for (std::size_t i = 0; i < human.pools.size(); ++i) {
            EXPECT_EQ(alien.pools.at(i).tile_x, human.pools.at(i).tile_x);
            EXPECT_EQ(alien.pools.at(i).tile_y, human.pools.at(i).tile_y);
        }
    }
}

TEST_F(BothSides, AnAlienSideWithNoTankStillGivesHimASeatOfItsOwn) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    const std::string text = group("human", "tank", 6, 2) + group("human", "recycler", -3, -3)
                             + group("alien", "scavenger", 1, -3)
                             + group("alien", "recycler", -3, -3) + plan("human", 12)
                             + "[script.alien.economy]\nmine = true\n";
    const auto units = stands(text, {"--alien", "--autodrive"});
    ASSERT_EQ(units.size(), 4U);
    for (const auto& [id, unit] : units) {
        EXPECT_NE(unit.player, unit.human) << said(id, unit);
    }
    EXPECT_EQ(units.at(1).kind, "scavenger");
    EXPECT_TRUE(units.at(1).moved()) << "his hands reach nobody: " << said(1, units.at(1));
}

TEST_F(BothSides, AFileThatNamesNoSideIsTheSameBattleFromEitherChair) {
    auto parse = app::load_scenario_data("[[group]]\nkind = \"tank\"\ncount = 2\ndx = 8\ndy = 2\n");
    ASSERT_TRUE(parse.ok) << parse.error;
    ASSERT_FALSE(sim::names_sides(parse.data));
    ASSERT_EQ(sim::choose_script(parse.data, false), "");
    const std::uint64_t human = sim::Sim::create(sim::skirmish(kSeed, parse.data)).state_hash();
    ASSERT_EQ(sim::choose_script(parse.data, true), "");
    EXPECT_EQ(sim::Sim::create(sim::skirmish(kSeed, parse.data)).state_hash(), human);
}

TEST_F(BothSides, AWatchMovesBothSides) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    auto parse = app::load_scenario_data(kBoth);
    ASSERT_TRUE(parse.ok) << parse.error;
    sim::choose_watch_scripts(parse.data);
    app::WatchSetup setup;
    setup.seed = kSeed;
    setup.bases = sim::base_tiles(kSeed, parse.data);
    ASSERT_EQ(sim::resolve_points(parse.data.script, setup.bases, sim::kMapTiles, sim::kMapTiles),
              "");
    ASSERT_EQ(
        sim::resolve_points(parse.data.player_script, setup.bases, sim::kMapTiles, sim::kMapTiles),
        "");
    app::Watcher watcher{sim::Sim::create(sim::skirmish(kSeed, parse.data)),
                         parse.data.player_script, parse.data.script, setup};
    std::ostringstream refusals;
    watcher.say_refusals(&refusals);
    const std::vector<sim::Unit> before(watcher.world().units().begin(),
                                        watcher.world().units().end());
    for (int frame = 0; frame < 12; ++frame) {
        ASSERT_TRUE(watcher.frame({}, game::Extent{32, 24}, 0.03F));
        (void)watcher.advance(30);
    }
    for (std::size_t i = 0; i < before.size(); ++i) {
        const sim::Unit& now = watcher.world().units()[i];
        const bool moved = now.x.raw != before[i].x.raw || now.y.raw != before[i].y.raw;
        EXPECT_EQ(moved, now.kind == sim::UnitKind::Tank)
            << (now.side == sim::Side::Player ? "human " : "alien ") << sim::to_string(now.kind);
    }
    EXPECT_EQ(refusals.str(), "");
    // And the CLI's watch is this very battle: the same hash at the same tick.
    ASSERT_EQ(play(file("both.toml", kBoth), {"--watch", "--capture", (dir_ / "w.ppm").string()}),
              0)
        << err_;
    EXPECT_NE(out_.find("tick 360, hash " + std::to_string(watcher.state_hash())),
              std::string::npos)
        << out_;
    // What the watch's two numbers count: living units.
    EXPECT_NE(out_.find("WATCH  TICK 0  HUMAN 2  ALIEN 2"), std::string::npos) << out_;
}

TEST_F(BothSides, ADumpFromTheAliensChairReplaysAsTheBattleItWas) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << kTsanReason;
    }
    ASSERT_EQ(play(file("both.toml", kBoth),
                   {"--alien", "--key", "12", "p", "--dump-dir", dir_.string()}),
              0)
        << err_;
    std::string text;
    for (const auto& entry : fs::directory_iterator(dir_)) {
        if (entry.path().extension() == ".txt") {
            ASSERT_TRUE(app::read_file(entry.path().string(), text));
        }
    }
    std::string reason;
    const std::optional<app::Dump> read = app::parse_dump(text, &reason);
    ASSERT_TRUE(read.has_value()) << reason;
    const app::Dump dump = read.value_or(app::Dump{});
    ASSERT_EQ(dump.tick, 330U);
    const app::DumpReplay replay = app::replay_dump(dump);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, dump.hash) << "the recorded orders, replayed";
    const app::DumpReplay again = app::rederive_dump(dump);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_EQ(again.hash, dump.hash) << "the script, thought again";
}

TEST_F(BothSides, AnOrderForTheOtherSidesUnitIsRefusedAndSaidOnce) {
    auto parse = app::load_scenario_data(kBoth);
    ASSERT_TRUE(parse.ok) << parse.error;
    const sim::Sim battle = sim::Sim::create(sim::skirmish(kSeed, parse.data));
    ASSERT_EQ(battle.units()[1].side, sim::Side::Player);
    ASSERT_EQ(battle.units()[2].side, sim::Side::Enemy);
    const sim::Order hands{battle.units()[1].id, sim::orders::Stop{}};
    const sim::Order foreign{battle.units()[1].id, sim::orders::Stop{}};
    const sim::Order own{battle.units()[2].id, sim::orders::Stop{}};
    app::OrderGate gate{sim::Side::Enemy};
    std::ostringstream trace;
    gate.say(&trace, "alien", "human");
    for (int think = 0; think < 3; ++think) {
        std::vector<sim::Order> orders{hands, foreign, own};
        gate.check(battle, orders, 1); // the hands' order is not this commander's
        ASSERT_EQ(orders.size(), 2U);
        EXPECT_EQ(orders[0].unit, hands.unit);
        EXPECT_EQ(orders[1].unit, own.unit);
    }
    EXPECT_EQ(trace.str(), "[0] order refused: the alien commander named unit 2 (recycler), which "
                           "is the human side's\n");
}

TEST_F(BothSides, HisMissionSeatsEachPeopleAtItsOwnBaseFromEitherChair) {
    // missions/easy, his acceptance file, on its own map: which people's units the script gets.
    const fs::path easy = fs::path(PROTEKT_SOURCE_DIR) / "missions" / "easy";
    const app::MapParse map = app::load_map_file((easy / "map.map").string());
    ASSERT_TRUE(map.ok) << map.error;
    const world::ScopedGround ground{app::map_ground(map.map)};
    for (const bool alien : {false, true}) {
        auto parse = app::load_scenario_file((easy / "scenarios" / "1_start.toml").string());
        ASSERT_TRUE(parse.ok) << parse.error;
        sim::ScenarioData data = app::map_scenario_data(map.map, std::move(parse.data));
        ASSERT_EQ(sim::choose_script(data, alien), "");
        const sim::Scenario scenario = sim::skirmish(map.map.seed, data);
        const sim::Bases bases = sim::base_tiles(map.map.seed, data);
        for (const sim::Spawn& spawn : scenario.spawns) {
            const bool human = spawn.side == (alien ? sim::Side::Enemy : sim::Side::Player);
            const sim::BaseTile base = bases.at(human ? 0 : 1);
            EXPECT_LE(std::abs(spawn.tile_x - base.x), 12) << sim::to_string(spawn.kind);
            EXPECT_LE(std::abs(spawn.tile_y - base.y), 12) << sim::to_string(spawn.kind);
        }
    }
}

} // namespace

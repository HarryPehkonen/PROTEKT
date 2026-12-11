// THE DUMP (G23): a key in a battle writes the whole situation to a file, and the file REPLAYS --
// the same battle, checked by the sim's own state hash at the dumped tick.
//
// The battles here are built the way the game builds one (the map's ground installed, the map's
// wiring on the composition, the skirmish on top), driven by the real `game::PlayerCommander` --
// the code that turns held keys into the orders the sim sees -- against the scripted enemy. The
// end-to-end test at the bottom presses the real key in the real game loop.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/cli.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/game/player.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/version.hpp"
#include "protekt/world/ground.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using protekt::app::Dump;
using protekt::app::DumpContext;
using protekt::app::DumpReplay;
using protekt::app::InputSample;
using protekt::app::InputTrack;
namespace sim = protekt::sim;

fs::path proving_ground() {
    return fs::path(PROTEKT_SOURCE_DIR) / "assets" / "maps" / "proving_ground.map";
}

std::string slurp(const fs::path& path) {
    std::string text;
    EXPECT_TRUE(protekt::app::read_file(path, text)) << path;
    return text;
}

fs::path fresh_dir(const std::string& stem) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir
        = fs::temp_directory_path() / ("protekt-dump-" + stem + "-" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
}

/// A recorded battle on the Proving Ground: the player's first tank driven by a PlayerCommander
/// whose keys change over the run (throttle, turn, boost, a trigger pull as a FireTowards), the
/// scripted enemy against it, `ticks` ticks stepped -- then, after the last step, one more frame of
/// orders ENQUEUED AND NOT STEPPED, as a frame in which the wall clock ran no tick leaves them. The
/// dump is written at that instant.
struct Recorded {
    std::string dump_text;
    std::uint64_t hash{};
    sim::Tick tick{};
    sim::UnitId driven{};
    std::size_t pending{};
};

Recorded record_battle(sim::Tick ticks, float day_time = -1.0F) {
    const std::string map_text = slurp(proving_ground());
    const protekt::app::MapParse map = protekt::app::parse_map(map_text);
    EXPECT_TRUE(map.ok) << map.error;
    const protekt::world::ScopedGround ground(protekt::app::map_ground(map.map));
    const sim::ScenarioData data = protekt::app::map_scenario_data(map.map, sim::default_data());
    sim::Sim battle = sim::Sim::create(sim::skirmish(map.map.seed, data));

    sim::UnitId driven{};
    for (const sim::Unit& unit : battle.units()) {
        if (unit.side == sim::Side::Player && unit.kind == sim::UnitKind::Tank) {
            driven = unit.id;
            break;
        }
    }
    EXPECT_TRUE(driven.valid());

    protekt::game::PlayerCommander driver;
    protekt::ai::ScriptedCommander enemy;
    InputTrack track;
    battle.enqueue(sim::Order{driven, sim::orders::TakeControl{}});

    const auto frame = [&](sim::Tick t) {
        protekt::game::InputState input{};
        input.throttle = t < ticks / 2 ? 1.0F : 0.4F;
        input.turn = (t / 40) % 3 == 0 ? 0.0F : ((t / 40) % 3 == 1 ? 1.0F : -1.0F);
        input.boost = (t / 75) % 2 == 1;
        driver.set_input(input);
        std::vector<sim::Order> orders;
        driver.think(driven, sim::observe(battle, sim::Side::Player), orders);
        if (t % 50 == 25) { // the trigger: one bolt along the hull's line
            orders.push_back(sim::Order{
                driven, sim::orders::FireTowards{sim::Fixed::from_int(0), sim::Fixed::from_int(1),
                                                 sim::UnitId{}, sim::Fixed::zero()}});
        }
        enemy.think(sim::observe(battle, sim::Side::Enemy), orders);
        for (const sim::Order& order : orders) {
            battle.enqueue(order);
        }
        track.record(InputSample{.tick = t,
                                 .frame = t,
                                 .driven = driven,
                                 .forward = input.throttle > 0.0F,
                                 .left = input.turn < 0.0F,
                                 .right = input.turn > 0.0F,
                                 .boost = input.boost,
                                 .fire = t % 50 == 25});
    };
    for (sim::Tick t = 0; t < ticks; ++t) {
        frame(t);
        battle.step();
    }
    frame(ticks); // the frame that ran no tick: its orders are pending at the dump

    std::size_t pending = 0;
    for (const sim::Command& command : battle.command_log()) {
        pending += command.tick == battle.tick() ? 1U : 0U;
    }
    DumpContext context;
    context.frame = ticks;
    context.driven = driven;
    context.map = protekt::app::DumpSource{proving_ground().string(), map_text};
    context.input = &track;
    context.day_time = day_time;
    return Recorded{protekt::app::write_dump(battle, context), battle.state_hash(), battle.tick(),
                    driven, pending};
}

Dump parsed(const std::string& text) {
    std::string error;
    std::optional<Dump> dump = protekt::app::parse_dump(text, &error);
    EXPECT_TRUE(dump.has_value()) << error;
    return dump.value_or(Dump{});
}

// ---------------------------------------------------------------- 1. the round trip

TEST(Dump, ARecordedBattleDumpedAtTickNReplaysToTheSameHashAtN) {
    const Recorded recorded = record_battle(600);
    ASSERT_GT(recorded.pending, 0U) << "the rig must dump with orders pending, as a frame can";
    const Dump dump = parsed(recorded.dump_text);
    EXPECT_EQ(dump.tick, recorded.tick);
    EXPECT_EQ(dump.hash, recorded.hash);
    EXPECT_EQ(dump.driven, recorded.driven);

    const DumpReplay replay = protekt::app::replay_dump(dump);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.tick, dump.tick);
    EXPECT_EQ(replay.hash, dump.hash) << "the replay is a different battle at the dumped tick";
    EXPECT_EQ(replay.state, dump.state) << protekt::app::first_difference(dump.state, replay.state);
}

// G66: a dump taken at night says night. The time is a look: it is read back, and the replay is the
// same battle with or without it.
TEST(Dump, TheDayTimeTheDumpWasTakenAtIsInTheHeaderAndIsNotReplayed) {
    const Recorded plain = record_battle(300);
    EXPECT_EQ(plain.dump_text.find("\nday-time "), std::string::npos)
        << "no clock, no line: a dump with no day is the dump it always was";
    EXPECT_LT(parsed(plain.dump_text).day_time, 0.0F);

    const Recorded night = record_battle(300, 0.015625F);
    EXPECT_NE(night.dump_text.find("\nday-time 0.015625\n"), std::string::npos);
    const Dump dump = parsed(night.dump_text);
    EXPECT_FLOAT_EQ(dump.day_time, 0.015625F);
    EXPECT_EQ(dump.hash, plain.hash) << "the time of day is outside the hash";
    const DumpReplay replay = protekt::app::replay_dump(dump);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, dump.hash);

    std::string bad = night.dump_text;
    bad.replace(bad.find("day-time 0.015625"), 17, "day-time 1.5");
    std::string error;
    EXPECT_FALSE(protekt::app::parse_dump(bad, &error).has_value())
        << "a time outside [0, 1) is refused, not clamped";
}

TEST(Dump, ItIsNotTheSameHashByAccidentTheBattleMovedAndTheStateSaysSo) {
    // A round trip on a battle in which nothing happened would prove nothing: the driven tank has
    // moved off its spawn, shots have been fired, and the enemy has been given orders.
    const Dump dump = parsed(record_battle(600).dump_text);
    std::size_t fires = 0;
    std::size_t moves = 0;
    std::size_t enemy = 0;
    sim::Tick last_move = 0;
    for (const sim::Command& command : dump.commands.commands) {
        fires += std::holds_alternative<sim::orders::FireTowards>(command.order.payload) ? 1U : 0U;
        const bool move = command.order.unit == dump.driven
                          && std::holds_alternative<sim::orders::MoveTo>(command.order.payload);
        moves += move ? 1U : 0U;
        last_move = move ? command.tick : last_move;
        enemy += command.order.unit != dump.driven ? 1U : 0U;
    }
    EXPECT_GE(fires, 10U);
    // The throttle is one MoveTo a frame FOR AS LONG AS THE TANK LIVES. Until G24 it lived the
    // whole rig (600 MoveTos at 93efa19); with G24's routes the battle on the proving ground goes
    // differently and the tank is killed at tick 569 of the 600 (570 MoveTos, the last at 569).
    const bool died
        = dump.state.find("unit " + std::to_string(dump.driven.value) + " tank player alive 0")
          != std::string::npos;
    EXPECT_GE(moves, static_cast<std::size_t>(last_move) + 1U) << "a frame it lived sent no MoveTo";
    EXPECT_TRUE(moves >= 600U || died) << "the throttle is one MoveTo a frame";
    EXPECT_GE(moves, 500U) << "the driven tank must drive for most of the rig to prove anything";
    EXPECT_GT(enemy, 0U);
    EXPECT_NE(dump.state.find("unit " + std::to_string(dump.driven.value) + " tank player"),
              std::string::npos)
        << dump.state.substr(0, 400);
}

// ---------------------------------------------------------------- 2. the input is load-bearing

TEST(Dump, OneDrivenInputChangedReplaysToADifferentHash) {
    const Dump original = parsed(record_battle(600).dump_text);
    Dump changed = original;
    // One MoveTo of the driven tank -- one tick of his throttle and steering -- a tile further on.
    bool found = false;
    for (sim::Command& command : changed.commands.commands) {
        auto* move = std::get_if<sim::orders::MoveTo>(&command.order.payload);
        if (move != nullptr && command.order.unit == changed.driven && command.tick == 200) {
            move->x = sim::Fixed::from_raw(move->x.raw + (4 * sim::Fixed::kOne));
            found = true;
            break;
        }
    }
    ASSERT_TRUE(found) << "the rig drives every tick, so tick 200 has a MoveTo";
    const DumpReplay same = protekt::app::replay_dump(original);
    const DumpReplay moved = protekt::app::replay_dump(changed);
    ASSERT_TRUE(same.ok) << same.error;
    ASSERT_TRUE(moved.ok) << moved.error;
    EXPECT_EQ(same.hash, original.hash);
    EXPECT_NE(moved.hash, original.hash) << "an input changed and the battle did not";
    EXPECT_FALSE(protekt::app::first_difference(original.state, moved.state).empty());
}

TEST(Dump, ThePendingOrdersAreInTheHashToo) {
    // The orders a frame enqueued after the last step are state (`state_hash` reads them). A replay
    // that dropped them would match a battle one frame earlier, not this one.
    const Dump original = parsed(record_battle(300).dump_text);
    Dump dropped = original;
    std::erase_if(dropped.commands.commands,
                  [&](const sim::Command& command) { return command.tick == original.tick; });
    ASSERT_LT(dropped.commands.commands.size(), original.commands.commands.size());
    const DumpReplay replay = protekt::app::replay_dump(dropped);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_NE(replay.hash, original.hash);
}

// ---------------------------------------------------------------- the file

TEST(Dump, TheFileStandsAloneTheMapOnDiskIsNeverRead) {
    std::string text = record_battle(120).dump_text;
    const std::string path = proving_ground().string();
    const std::size_t at = text.find("map " + path + "\n");
    ASSERT_NE(at, std::string::npos) << text.substr(0, 400);
    text.replace(at, 4 + path.size(), "map /nonexistent/gone.map");
    const Dump dump = parsed(text);
    const DumpReplay replay = protekt::app::replay_dump(dump);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, dump.hash);
}

TEST(Dump, AMapWhoseBytesDoNotMatchItsHashIsRefusedByName) {
    std::string text = record_battle(30).dump_text;
    const std::size_t at = text.find("[terrain]");
    ASSERT_NE(at, std::string::npos);
    text[at + 1] = 'T';
    std::string error;
    EXPECT_FALSE(protekt::app::parse_dump(text, &error).has_value());
    EXPECT_NE(error.find("map-fnv1a64"), std::string::npos) << error;
}

TEST(Dump, TheHeaderSaysWhatAReaderNeedsFirst) {
    const Recorded recorded = record_battle(60);
    std::istringstream in(recorded.dump_text);
    std::string line;
    ASSERT_TRUE(std::getline(in, line));
    EXPECT_EQ(line, protekt::app::kDumpHeader);
    for (const std::string& key : std::vector<std::string>{
             "\ntick 60\n", "\nseed ", "\nhash " + std::to_string(recorded.hash) + "\n",
             "\nversion ", "\ndriven " + std::to_string(recorded.driven.value) + "\n",
             "\nmap-fnv1a64 ", "\nbegin map-text ", "\nbegin state ", "\nbegin input ",
             "\nbegin commands "}) {
        EXPECT_NE(recorded.dump_text.find(key), std::string::npos) << key;
    }
    // The input block is the driver's hands, a line when they change, not one per tick.
    const Dump dump = parsed(recorded.dump_text);
    EXPECT_NE(dump.input.find("input tick 0 frame 0 driven "), std::string::npos) << dump.input;
    EXPECT_LT(std::count(dump.input.begin(), dump.input.end(), '\n'), 30);
}

// G40: a dump names the build that wrote it, so a report about a dump is a report about something.
TEST(Dump, ItNamesTheBuildThatWroteIt) {
    const Recorded recorded = record_battle(30);
    EXPECT_NE(recorded.dump_text.find("\nbuild " + protekt::build_stamp() + "\n"),
              std::string::npos);
    EXPECT_EQ(parsed(recorded.dump_text).build, protekt::build_stamp());
    // A dump written before the stamp existed still reads, and says it has none.
    std::string old = recorded.dump_text;
    const std::size_t at = old.find("\nbuild ");
    ASSERT_NE(at, std::string::npos);
    old.erase(at, old.find('\n', at + 1) - at);
    EXPECT_EQ(old.find("\nbuild "), std::string::npos);
    EXPECT_TRUE(parsed(old).build.empty());
}

TEST(Dump, TheStateIsAPureFunctionOfTheBattle) {
    EXPECT_EQ(record_battle(200).dump_text, record_battle(200).dump_text);
}

TEST(Dump, ADumpNeverOverwritesOneAlreadyWritten) {
    const fs::path dir = fresh_dir("paths");
    const fs::path first = protekt::app::next_dump_path(dir, 42, 900);
    EXPECT_EQ(first.filename(), "protekt-dump-seed42-tick900.txt");
    std::ofstream(first) << "x";
    const fs::path second = protekt::app::next_dump_path(dir, 42, 900);
    EXPECT_EQ(second.filename(), "protekt-dump-seed42-tick900-2.txt");
    std::ofstream(second) << "x";
    EXPECT_EQ(protekt::app::next_dump_path(dir, 42, 900).filename(),
              "protekt-dump-seed42-tick900-3.txt");
    fs::remove_all(dir);
}

TEST(Dump, GarbageIsRefusedNotCrashedOn) {
    for (const std::string& text :
         {std::string{}, std::string{"# protekt dump v1\n"}, std::string{"# protekt replay v1\n"},
          std::string{"# protekt dump v1\ntick 5\nseed 1\nhash 2\nbegin state 99999\nx"},
          std::string{"# protekt dump v1\ntick -1\n"},
          std::string{
              "# protekt dump v1\ntick 1\nseed 1\nhash 1\nbegin state 2\nab\nend nope\n"}}) {
        std::string error;
        EXPECT_FALSE(protekt::app::parse_dump(text, &error).has_value()) << text;
        EXPECT_FALSE(error.empty()) << text;
    }
}

TEST(Dump, ALogThatRunsPastTheDumpIsRefused) {
    Dump dump = parsed(record_battle(30).dump_text);
    dump.tick = 10;
    const DumpReplay replay = protekt::app::replay_dump(dump);
    EXPECT_FALSE(replay.ok);
    EXPECT_NE(replay.error.find("past"), std::string::npos) << replay.error;
}

// ---------------------------------------------------------------- the cost

TEST(DumpCost, AHeldKeyIsOneSampleNotOnePerTick) {
    InputTrack track;
    for (sim::Tick t = 0; t < 3000; ++t) {
        track.record(InputSample{.tick = t, .frame = t, .forward = true});
    }
    EXPECT_EQ(track.samples().size(), 1U);
    track.record(InputSample{.tick = 3000, .frame = 3000, .forward = false});
    EXPECT_EQ(track.samples().size(), 2U);
}

// ---------------------------------------------------------------- the simulator replays it

TEST(DumpCli, TheSimulatorReplaysADumpAndSaysTheHashMatches) {
    const fs::path dir = fresh_dir("cli");
    const fs::path path = dir / "d.txt";
    const Recorded recorded = record_battle(150);
    std::ofstream(path, std::ios::binary) << recorded.dump_text;
    const std::string path_text = path.string();
    std::ostringstream out;
    std::ostringstream err;
    const std::vector<std::string_view> args{"--dump", path_text};
    EXPECT_EQ(protekt::app::run_cli(args, out, err), 0) << err.str();
    EXPECT_NE(out.str().find("tick 150 hash " + std::to_string(recorded.hash) + " matches"),
              std::string::npos)
        << out.str();

    // The same file with one of the driver's orders moved: the simulator says it does NOT match,
    // and names the first line of the state that differs.
    std::string edited = recorded.dump_text;
    const std::size_t block = edited.find("begin commands ");
    ASSERT_NE(block, std::string::npos);
    const std::size_t at
        = edited.find(" move " + std::to_string(recorded.driven.value) + " ", block);
    ASSERT_NE(at, std::string::npos);
    const std::size_t number = at + 6 + std::to_string(recorded.driven.value).size() + 1;
    edited.insert(number, "1");
    const std::size_t count_end = edited.find('\n', block);
    const std::size_t bytes
        = std::stoul(edited.substr(block + 15, count_end - block - 15)); // NOLINT
    edited.replace(block + 15, count_end - block - 15, std::to_string(bytes + 1));
    std::ofstream(path, std::ios::binary | std::ios::trunc) << edited;
    std::ostringstream out2;
    std::ostringstream err2;
    EXPECT_EQ(protekt::app::run_cli(args, out2, err2), 1) << err2.str() << out2.str();
    EXPECT_NE(err2.str().find("does NOT match"), std::string::npos) << err2.str();
    EXPECT_NE(err2.str().find("line "), std::string::npos) << err2.str();
    fs::remove_all(dir);
}

TEST(DumpCli, AFileThatIsNotADumpExitsThree) {
    std::ostringstream out;
    std::ostringstream err;
    const std::vector<std::string_view> args{"--dump", "/nonexistent/x.txt"};
    EXPECT_EQ(protekt::app::run_cli(args, out, err), 3);
    EXPECT_NE(err.str().find("cannot read dump"), std::string::npos) << err.str();
}

// ---------------------------------------------------------------- his acceptance, end to end

/// He presses a key, gets a path, hands the file over, and the same thing happens in the simulator:
/// the real game loop, headless, on the Proving Ground, driving (`--autodrive`), firing and
/// switching weapons, with P pressed on a frame -- then the file it names replayed.
TEST(DumpGame, PressingPWritesAFileThePathIsPrintedAndItReplaysToTheGamesHash) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const fs::path dir = fresh_dir("game");
    const std::string map = proving_ground().string();
    const std::string dir_text = dir.string();
    std::ostringstream out;
    std::ostringstream err;
    const std::vector<std::string_view> args{
        "--headless", "--no-sound", "--frames",   "100",      "--width",     "32",
        "--height",   "24",         "--mapfile",  map,        "--autodrive", "--look-up",
        "40",         "--fire",     "20",         "--switch", "2",           "--key",
        "70",         "p",          "--dump-dir", dir_text};
    ASSERT_EQ(protekt::app::run_game_cli(args, out, err), 0) << err.str();

    const std::string said = out.str();
    const std::string marker = "protekt-game: P, so the situation is dumped to ";
    const std::size_t at = said.find(marker);
    ASSERT_NE(at, std::string::npos) << said;
    const std::size_t end = said.find('\n', at);
    const fs::path path = said.substr(at + marker.size(), end - at - marker.size());
    EXPECT_TRUE(path.is_absolute()) << path;
    EXPECT_EQ(path.parent_path(), fs::absolute(dir)) << path;
    ASSERT_TRUE(fs::exists(path)) << path;
    // The three-line summary under the path.
    EXPECT_NE(said.find("protekt-game:   tick 69 seed ", end), std::string::npos) << said;
    EXPECT_NE(said.find("protekt-game:   driving unit ", end), std::string::npos) << said;
    EXPECT_NE(said.find("protekt-game:   replay it: protekt-sim --dump ", end), std::string::npos)
        << said;

    const Dump dump = parsed(slurp(path));
    EXPECT_EQ(dump.tick, 69U) << "P on frame 70 dumps before that frame steps: 69 ticks have run";
    EXPECT_EQ(dump.map.path, map);
    const DumpReplay replay = protekt::app::replay_dump(dump);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, dump.hash);
    EXPECT_EQ(replay.state, dump.state) << protekt::app::first_difference(dump.state, replay.state);
    // The shot went into the sky, at nobody: a shot whose `aimed_at` is none, which the replay
    // grammar wrote and then refused to read until G23.
    EXPECT_TRUE(std::any_of(dump.commands.commands.begin(), dump.commands.commands.end(),
                            [](const sim::Command& command) {
                                const auto* lob
                                    = std::get_if<sim::orders::FireLob>(&command.order.payload);
                                return lob != nullptr && !lob->aimed_at.valid();
                            }))
        << "the scripted shot must be aimed at nobody, or this test does not cover one";
    // He drove: the input block says W was held, and the trigger was pulled.
    EXPECT_NE(dump.input.find(" W "), std::string::npos) << dump.input;
    EXPECT_NE(dump.input.find(" fire "), std::string::npos) << dump.input;
    fs::remove_all(dir);
}

TEST(DumpGame, ThePKeyIsTakenOutOfTheFrameSoAnArmedPromptStaysArmed) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // G arms the mark prompt, and "any other key cancels" it. P must not be that other key: the
    // dump is taken in the middle of whatever he was doing and changes none of it. With the prompt
    // armed on frame 5 and P on frame 10, the last frame must be the very bytes a run with no P
    // draws -- the prompt's line still on the screen, the battle the same.
    const fs::path dir = fresh_dir("prompt");
    const std::string dir_text = dir.string();
    const auto run = [&](bool press, const std::string& capture) {
        std::vector<std::string_view> args{"--headless", "--no-sound", "--frames",   "20",
                                           "--width",    "320",        "--height",   "200",
                                           "--go",       "5",          "--dump-dir", dir_text,
                                           "--capture",  capture};
        if (press) {
            args.insert(args.end(), {"--key", "10", "p"});
        }
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(protekt::app::run_game_cli(args, out, err), 0) << err.str();
        return out.str();
    };
    const std::string plain = (dir / "plain.ppm").string();
    const std::string dumped = (dir / "dumped.ppm").string();
    const std::string without = run(false, plain);
    const std::string with = run(true, dumped);
    EXPECT_EQ(without.find("dumped to"), std::string::npos) << without;
    EXPECT_NE(with.find("dumped to"), std::string::npos) << with;
    const std::string a = slurp(plain);
    const std::string b = slurp(dumped);
    ASSERT_FALSE(a.empty());
    EXPECT_TRUE(a == b) << "P changed what the frame shows: it reached the session as a key";
    fs::remove_all(dir);
}

} // namespace

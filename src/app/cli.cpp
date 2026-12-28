#include "protekt/app/cli.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/ai/utility.hpp"
#include "protekt/app/args.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/help.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/version.hpp"

namespace protekt::app {

namespace {

constexpr std::uint64_t kMaxTicks = 1'000'000; ///< a sanity bound: the log keeps per-tick state

/// The vocabulary (G28): `--help` prints it and `parse_args` checks every flag against it, so a
/// flag the parser takes is a flag the help names.
constexpr std::array<OptionSpec, 10> kSimOptions{{
    {"--seed", "N", "the battle's seed (default 42)"},
    {"--ticks", "N", "how many ticks to run (default 900, at most 1000000)"},
    {"--commander", "none|scripted|utility",
     "who gives orders: scripted drives both sides (default), utility is the enemy's AI, none "
     "gives no orders"},
    {"--replay", "FILE", "play a recorded replay instead of a commander's battle"},
    {"--replay-out", "FILE", "write the orders issued, as a replay that plays this battle again"},
    {"--status-period", "N", "ticks between status lines; 0 prints events only (default 60)"},
    {"--dump", "FILE", "replay a dump the game wrote on P, and check its state hash"},
    {"--trace-unit", "ID|all",
     "with --dump: one line per tick for that unit (or every unit), from tick zero: where it was, "
     "its route, and every step the mover refused and why"},
    {"--trace-from", "N", "with --trace-unit: start the trace at this tick (default 0)"},
    {"--trace-out", "FILE",
     "with --trace-unit: write the trace to FILE instead of standard output"},
}};

constexpr HelpPage kSimHelp{
    "protekt-sim", "[OPTIONS]",
    "Runs a battle with no window and prints its log: the same battle the tests run, for a human.\n"
    "Exit status: 0 success, 1 a dump that does not match, 2 a bad command line, 3 a file that\n"
    "cannot be read.",
    kSimOptions};

struct Options {
    bool help = false;
    std::uint64_t seed = 42;
    std::uint32_t ticks = 900;
    std::uint32_t status_period = 60;
    bool scripted = true;
    bool utility = false;
    std::optional<std::string> replay_in{};
    std::optional<std::string> replay_out{};
    /// `--dump FILE` (G23): replay a dump the game wrote when P was pressed, and check it.
    std::optional<std::string> dump_in{};
    /// `--trace-unit ID|all` (G30): trace that unit (0 = all) while the dump replays.
    std::optional<std::uint32_t> trace_unit{};
    std::uint32_t trace_from = 0;
    std::optional<std::string> trace_out{};
};

/// Parses the arguments; on failure returns the reason.
std::optional<std::string> parse_args(std::span<const std::string_view> args, Options& opt) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view flag = args[i];
        if (is_help(flag)) {
            opt.help = true;
            return std::nullopt;
        }
        if (find_option(kSimOptions, flag) == nullptr) {
            return "unknown option '" + std::string(flag) + "'";
        }
        if (i + 1 >= args.size()) {
            return "missing value for " + std::string(flag);
        }
        const std::string_view value = args[++i];
        if (flag == "--seed") {
            std::uint64_t n = 0;
            if (!parse_number(value, n)) {
                return "bad --seed value '" + std::string(value) + "'";
            }
            opt.seed = n;
        } else if (flag == "--ticks") {
            std::uint64_t n = 0;
            if (!parse_number(value, n) || n > kMaxTicks) {
                return "bad --ticks value '" + std::string(value) + "'";
            }
            opt.ticks = static_cast<std::uint32_t>(n);
        } else if (flag == "--status-period") {
            std::uint64_t n = 0;
            if (!parse_number(value, n) || n > 0xFFFFFFFFULL) {
                return "bad --status-period value '" + std::string(value) + "'";
            }
            opt.status_period = static_cast<std::uint32_t>(n);
        } else if (flag == "--commander") {
            if (value != "none" && value != "scripted" && value != "utility") {
                return "bad --commander value '" + std::string(value) + "' (none|scripted|utility)";
            }
            opt.scripted = value == "scripted";
            opt.utility = value == "utility";
        } else if (flag == "--replay") {
            opt.replay_in = std::string(value);
        } else if (flag == "--dump") {
            opt.dump_in = std::string(value);
        } else if (flag == "--trace-unit") {
            std::uint64_t n = 0;
            if (value == "all") {
                opt.trace_unit = 0;
            } else if (parse_number(value, n) && n >= 1 && n <= 0xFFFFFFFFULL) {
                opt.trace_unit = static_cast<std::uint32_t>(n);
            } else {
                return "bad --trace-unit value '" + std::string(value) + "' (a unit id, or all)";
            }
        } else if (flag == "--trace-from") {
            std::uint64_t n = 0;
            if (!parse_number(value, n) || n > 0xFFFFFFFFULL) {
                return "bad --trace-from value '" + std::string(value) + "'";
            }
            opt.trace_from = static_cast<std::uint32_t>(n);
        } else if (flag == "--trace-out") {
            opt.trace_out = std::string(value);
        } else {
            opt.replay_out = std::string(value);
        }
    }
    return std::nullopt;
}

/// Passes orders through and notes every one with the tick it was issued on, so a live battle can
/// be written out as a replay.
class RecordingCommander final : public sim::ICommander {
public:
    RecordingCommander(sim::ICommander& inner, std::vector<sim::Command>& sink)
        : inner_(&inner), sink_(&sink) {}

    void think(const sim::Observation& observation, std::vector<sim::Order>& out) override {
        const std::size_t first = out.size();
        inner_->think(observation, out);
        for (std::size_t i = first; i < out.size(); ++i) {
            sink_->push_back(sim::Command{observation.tick, out[i]});
        }
    }

private:
    sim::ICommander* inner_;
    std::vector<sim::Command>* sink_;
};

/// THE DUMP REPLAYED (G23): the battle a dump describes, rebuilt from its own map and composition,
/// its command log fed in, stepped to its tick -- and the state hash there compared with the one
/// the game wrote. 0 when they match; 1, with the first line of the state that differs, when they
/// do not; 3 when the file cannot be read or is not a dump.
int replay_dump_file(const std::string& path, std::ostream& out, std::ostream& err,
                     const Options& opt) {
    std::string text;
    if (!read_file(path, text)) {
        err << "protekt-sim: cannot read dump '" << path << "'\n";
        return 3;
    }
    std::string reason;
    const std::optional<Dump> dump = parse_dump(text, &reason);
    if (!dump.has_value()) {
        err << "protekt-sim: bad dump '" << path << "': " << reason << '\n';
        return 3;
    }
    // THE TRACE (G30): to its own file when asked, else among the lines below.
    std::ofstream trace_file;
    std::ostream* trace_to = &out;
    if (opt.trace_out) {
        trace_file.open(*opt.trace_out, std::ios::binary);
        if (!trace_file) {
            err << "protekt-sim: cannot write trace '" << *opt.trace_out << "'\n";
            return 3;
        }
        trace_to = &trace_file;
    }
    sim::TraceSink sink;
    if (opt.trace_unit) {
        const std::uint64_t seed = dump->seed;
        sink = [trace_to, seed](const sim::UnitTick& tick) {
            *trace_to << sim::trace_line(tick, seed) << '\n';
        };
    }
    const DumpReplay replay
        = replay_dump(*dump, sink, sim::UnitId{opt.trace_unit.value_or(0)}, opt.trace_from);
    if (!replay.ok) {
        err << "protekt-sim: dump '" << path << "' cannot be replayed: " << replay.error << '\n';
        return 3;
    }
    out << "protekt-sim: dump " << path << '\n';
    // G40: a report about a dump is a report about the build that wrote it; say which, and which
    // build is reading it, so a replay that does not match names whether the two even agree.
    out << "protekt-sim:   written by "
        << (dump->build.empty() ? "an unstamped build" : dump->build) << ", read by "
        << protekt::build_stamp() << '\n';
    out << "protekt-sim:   map "
        << (dump->map.path.empty() ? "none (the seed's world)" : dump->map.path) << ", seed "
        << dump->seed << ", " << dump->commands.commands.size() << " commands from tick 0, "
        << (dump->watch ? std::string("a watch, nobody driven")
                        : "driving unit " + std::to_string(dump->driven.value))
        << '\n';
    if (replay.hash != dump->hash) {
        err << "protekt-sim: tick " << replay.tick << " hash " << replay.hash
            << " does NOT match the dump's " << dump->hash << '\n';
        const std::string where = first_difference(dump->state, replay.state);
        if (!where.empty()) {
            err << "protekt-sim:   first difference, " << where << '\n';
        }
        return 1;
    }
    out << "protekt-sim: tick " << replay.tick << " hash " << replay.hash
        << " matches the dump: the same battle\n";
    return 0;
}

/// The log without its status lines (what --status-period 0 asks for).
std::string without_status(const std::string& text) {
    std::string out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = nl == std::string::npos ? text.size() : nl + 1;
        const std::string_view line = std::string_view{text}.substr(pos, end - pos);
        if (line.find(" status unit ") == std::string_view::npos) {
            out.append(line);
        }
        pos = end;
    }
    return out;
}

} // namespace

int run_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err) {
    Options opt;
    if (const auto problem = parse_args(args, opt)) {
        err << "protekt-sim: " << *problem << '\n';
        return 2;
    }
    if (opt.help) {
        print_help(out, kSimHelp);
        return 0;
    }
    if (opt.dump_in) {
        return replay_dump_file(*opt.dump_in, out, err, opt);
    }

    sim::Replay replay{};
    sim::BattleLog log;
    if (opt.replay_in) {
        std::ifstream in(*opt.replay_in, std::ios::binary);
        if (!in) {
            err << "protekt-sim: cannot read replay '" << *opt.replay_in << "'\n";
            return 3;
        }
        const std::string text((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        std::string reason;
        auto parsed = sim::parse(text, &reason);
        if (!parsed) {
            err << "protekt-sim: bad replay '" << *opt.replay_in << "': " << reason << '\n';
            return 3;
        }
        replay = std::move(*parsed);
        // The replay IS the battle: its commands stand in for the commander.
        log = sim::run_battle(sim::skirmish(replay.seed), replay.commands, opt.ticks, nullptr,
                              nullptr);
    } else {
        replay.seed = opt.seed;
        ai::ScriptedCommander scripted_player;
        ai::ScriptedCommander scripted_enemy;
        // The utility opponent, so the AI this project measures is also the AI a person can WATCH:
        // without it, the only way to see it fight was to read a test's output.
        ai::UtilityCommander utility_enemy; // NOLINT(misc-const-correctness): think() is non-const
        // BOTH sides are recorded: a replay missing the enemy's orders replays a different battle
        // -- one side drives while the other stands still.
        RecordingCommander player_recorder(scripted_player, replay.commands);
        RecordingCommander enemy_recorder(scripted_enemy, replay.commands);
        RecordingCommander utility_recorder(utility_enemy, replay.commands);
        if (opt.utility) {
            log = sim::run_battle(sim::skirmish(opt.seed), {}, opt.ticks, &player_recorder,
                                  &utility_recorder);
        } else if (opt.scripted) {
            log = sim::run_battle(sim::skirmish(opt.seed), {}, opt.ticks, &player_recorder,
                                  &enemy_recorder);
        } else {
            log = sim::run_battle(sim::skirmish(opt.seed), {}, opt.ticks, nullptr, nullptr);
        }
    }

    const std::string text = log.to_text(opt.status_period);
    out << (opt.status_period == 0 ? without_status(text) : text);

    if (opt.replay_out) {
        std::ofstream file(*opt.replay_out, std::ios::binary | std::ios::trunc);
        file << sim::to_text(replay);
        if (!file) {
            err << "protekt-sim: cannot write replay '" << *opt.replay_out << "'\n";
            return 1;
        }
    }
    return 0;
}

} // namespace protekt::app

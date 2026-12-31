// protekt-map --seed <u64> --size <N> [--chunk <cx> <cy>]      print one chunk as ASCII + its hash
// protekt-map gen --seed <u64> [--size <N>] [--out PATH]      write a seed's map as a TEXT document
// protekt-map draw MAP.map [--out PATH.png]                   render a map document to an image
// protekt-map check MAP.map                                   load it, say what it holds
// protekt-map check DIR                                       a mission directory: its map, its
//   plan, whether it can be watched and its layouts (G192), what each side's doctrine is (G175),
//   and what winning means to each (G189)
// protekt-map missions [DIR]                                  every mission in DIR the game can
// play protekt-map save MAP.map [--out PATH]                       load it, write it back (G20)
// protekt-map scenario [--out PATH]                           write a template scenario holding
// every
//   table and key the parser accepts (G89); it parses, and the same bytes come out every time
//   An unedited file in canonical form is written back byte for byte. A file that is not is
//   written in canonical form with the same meaning, and the line it was first rewritten from is
//   named. A file with a comment after [map] (which no document holds) is refused, nothing written.
// A bad command line is refused the way its siblings refuse one: a line on stderr, exit code 2.
// Prints the world as ASCII plus the region hash. Its purpose is the one thing unit tests
// cannot check: that the SAME seed gives the SAME bytes in a DIFFERENT process.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "protekt/app/args.hpp"
#include "protekt/app/doctrine.hpp"
#include "protekt/app/help.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/mission_text.hpp"
#include "protekt/app/objectives.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace {

namespace fs = std::filesystem;

/// The vocabulary (G28): the verbs first, then the options; `--help` prints it. The verbs are
/// matched in `main`, the options in the two loops below, and every `--option` literal in this file
/// has to appear here (tests/test_help.cpp reads this source to check).
constexpr std::array<protekt::app::OptionSpec, 10> kMapOptions{{
    {"gen", "--seed N [--size N] [--out PATH]",
     "write a seed's map as a text document (the whole world, the one protekt-game --seed N "
     "plays)"},
    {"draw", "MAP [--out PATH.png]", "render a map document to an image"},
    {"check", "MAP|DIR",
     "load a map document and say what it holds; with a mission directory, say what each side's "
     "doctrine is too: its rules, its states and what leads to each; and what winning means to it; "
     "whether protekt-game --watch takes it, and the names --layout takes"},
    {"missions", "[DIR]",
     "G192: every directory in DIR (default missions) the game can play, a line each: its name, "
     "what it is about, watchable or not watchable; one that is refused is a line on stderr"},
    {"save", "MAP [--out PATH]", "load a map and write it back in canonical form"},
    {"scenario", "[--out PATH]",
     "write a template scenario naming every table and key the parser accepts, each with a "
     "comment; it plays as written"},
    {"--seed", "N", "the world seed (default 1)"},
    {"--size", "N",
     "gen: the map's width and height, 2..256 (default 256, the world the game plays); otherwise "
     "the ASCII chunk's side, clamped to 2..chunk size"},
    {"--chunk", "CX CY", "print the chunk at these chunk coordinates (default 0 0)"},
    {"--out", "PATH",
     "gen, draw, save and scenario: where to write (default: stdout, the .png beside the "
     "map, the map itself)"},
}};

/// With no verb: `--seed N --size N [--chunk CX CY]` prints one chunk as ASCII and its hash.
const protekt::app::HelpPage kMapHelp{
    "protekt-map", "[--seed N] [--size N] [--chunk CX CY]\n       protekt-map VERB ...",
    "Makes, draws, checks and saves map documents; with no verb, prints one chunk of a seed's\n"
    "world as ASCII with its region hash.  A bad command line: a line on stderr, exit 2.",
    kMapOptions};

/// The 1-based line of the first byte where `a` and `b` differ, or 0 when they are the same.
int first_difference(std::string_view a, std::string_view b) {
    const auto [ia, ib] = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    if (ia == a.end() && ib == b.end()) {
        return 0;
    }
    return 1 + static_cast<int>(std::count(a.begin(), ia, '\n'));
}

/// Reads a whole file as bytes; empty when it cannot be read.
std::string read_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// `save`: write `parsed` back to `out` through `save_map_file` -- the one writer, which the edit
/// mode saves through too (G21) -- replacing it whole or not at all.
int save_document(const std::string& input, const protekt::app::MapParse& parsed,
                  const std::string& out) {
    // Read before the write, since `out` may be `input`: the line named is where the file
    // as it was first differs from the file as it is written.
    const std::string before = read_bytes(input);
    const protekt::app::MapSave saved = protekt::app::save_map_file(parsed, out);
    if (!saved.ok) {
        // The refusal names the input; a failed write already names the file it could not write.
        const bool write_failed = saved.error.starts_with("cannot write");
        std::cerr << "protekt-map: " << (write_failed ? std::string{} : input + ": ") << saved.error
                  << "\n";
        return 2;
    }
    const int differs = first_difference(saved.text, before);
    std::cout << "protekt-map: saved " << out
              << (differs == 0
                      ? std::string{" (unchanged)"}
                      : " (rewritten in canonical form from line " + std::to_string(differs) + ")")
              << "\n";
    return 0;
}

/// `gen` and `scenario`: write `text` to `out`, or to stdout when `out` is empty. Returns the exit
/// code; `what` is the parenthesis of the "wrote" line.
int write_text(const std::string& text, const std::string& out, const std::string& what) {
    if (out.empty()) {
        std::cout << text;
        return 0;
    }
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << text;
    if (!file) {
        std::cerr << "protekt-map: cannot write " << out << "\n";
        return 2;
    }
    std::cout << "protekt-map: wrote " << out << " (" << what << ")\n";
    return 0;
}

/// `check`: what a map holds. Returns the exit code, as the rest do.
int check_map(const std::string& input) {
    const protekt::app::MapParse parsed = protekt::app::load_map_file(input);
    if (!parsed.ok) {
        std::cerr << "protekt-map: " << input << ": " << parsed.error << "\n";
        return 2;
    }
    const protekt::app::MapDoc& map = parsed.map;
    std::cout << std::format(
        "{}: \"{}\" seed {} {}x{}, {} spawns, {} places, {} volumes, {} pools\n", input, map.name,
        map.seed, map.width, map.height, map.spawns.size(), map.places.size(), map.volumes.size(),
        map.pools.size());
    return 0;
}

/// G189: why `mission`'s objectives are refused, as a battle on it would refuse them: by the plan,
/// then by the map's own ground, from the human's chair (a point is the same tile from either).
std::string objectives_error(const protekt::app::Mission& mission,
                             protekt::sim::ScenarioData plan) {
    if (mission.objectives.empty()) {
        return {};
    }
    std::string why = protekt::app::objectives_refusal(mission.objectives, plan, mission.managed);
    const protekt::app::MapParse map = protekt::app::load_map_file(mission.map);
    if (why.empty() && map.ok) { // a map that does not read is `check_map`'s to refuse
        const protekt::world::ScopedGround ground(protekt::app::map_ground(map.map));
        plan = protekt::app::map_scenario_data(map.map, std::move(plan));
        why = protekt::app::bind_objectives(mission.objectives, plan, map.map.seed, false,
                                            map.map.width, map.map.height);
    }
    return why.empty()
               ? why
               : (std::filesystem::path(mission.map).parent_path() / "mission.toml").string() + ": "
                     + why;
}

/// A mission directory as a battle would read it: `mission.error` is why one would refuse it.
struct ReadMission {
    protekt::app::Mission mission{};
    protekt::sim::ScenarioData plan{}; ///< the one it opens with
};

ReadMission read_mission(const std::string& dir) {
    ReadMission read;
    read.mission = protekt::app::find_mission(dir);
    std::string& error = read.mission.error;
    if (!error.empty()) {
        return read;
    }
    protekt::app::ScenarioParse plan = protekt::app::load_scenario_file(read.mission.plan);
    if (!plan.ok) {
        error = read.mission.plan + ": " + plan.error;
        return read;
    }
    read.plan = std::move(plan.data);
    error = objectives_error(read.mission, read.plan);
    return read;
}

/// G192: whether the game takes `--watch` with this plan, and the names it takes after `--layout`.
/// `[script]` is one side's; with a script a side, a line says whose its layouts are.
std::string plan_text(const protekt::sim::ScenarioData& plan) {
    const std::string refusal = protekt::sim::watch_refusal(plan);
    std::string text = refusal.empty() ? "watchable: yes\n" : "watchable: no (" + refusal + ")\n";
    const auto layouts = [&text](const protekt::sim::Script& script, std::string_view whose) {
        std::string names;
        for (const protekt::sim::ScriptLayout& layout : script.layouts) {
            names += (names.empty() ? "" : ", ") + layout.name;
        }
        if (!names.empty()) {
            text.append("layouts: ").append(names).append(whose).append("\n");
        }
    };
    if (plan.script_sided) {
        layouts(plan.script_human, " ([script.human])");
        layouts(plan.script_alien, " ([script.alien])");
    } else {
        layouts(plan.script, "");
    }
    return text;
}

/// G175: `check DIR`: the mission is read as a battle would read it, and refused as it would be.
int check_mission(const std::string& input) {
    const ReadMission read = read_mission(input);
    const protekt::app::Mission& mission = read.mission;
    if (!mission.error.empty()) {
        std::cerr << "protekt-map: " << input << ": " << mission.error << "\n";
        return 2;
    }
    if (const int code = check_map(mission.map); code != 0) {
        return code;
    }
    std::cout << mission.plan << ": the plan it opens with\n"
              << plan_text(read.plan) << protekt::app::objectives_text(mission.objectives)
              << protekt::app::doctrine_text(mission);
    return 0;
}

/// What `missions` says a mission is about: one line, its blanks single, so that the two blanks
/// between the parts of a row are only there.
std::string about_text(const fs::path& dir, bool has_settings) {
    if (!has_settings) {
        return "(no mission.toml)";
    }
    std::ifstream in(dir / "mission.toml");
    std::istringstream words(protekt::app::read_mission_text(in).about);
    std::string about;
    for (std::string word; words >> word;) {
        about += (about.empty() ? "" : " ") + word;
    }
    return about.empty() ? "(its mission.toml has no one-line about)" : about;
}

/// G192: `missions [DIR]`: a row on stdout for each directory in `folder` that `check` passes. One
/// that was meant for a mission (it has a `map.map` or a `mission.toml`) and does not pass is not
/// left out in silence: it is `check`'s refusal, a line on stderr. 0 when there is a row, else 1.
int list_missions(const fs::path& folder) {
    std::error_code failed;
    std::error_code ignored;
    std::vector<fs::path> dirs;
    for (fs::directory_iterator it(folder, failed); !failed && it != fs::directory_iterator{};
         it.increment(failed)) {
        if (fs::exists(it->path() / "map.map", ignored)
            || fs::exists(it->path() / "mission.toml", ignored)) {
            dirs.push_back(it->path().lexically_normal());
        }
    }
    if (failed) {
        std::cerr << "protekt-map: missions: cannot read the directory '" << folder.string()
                  << "': " << failed.message() << "\n";
        return 2;
    }
    std::ranges::sort(dirs);
    bool any = false;
    for (const fs::path& dir : dirs) {
        const std::string name = dir.filename().string();
        const ReadMission read = read_mission(dir.string());
        std::string error = read.mission.error;
        if (error.empty()) {
            const protekt::app::MapParse map = protekt::app::load_map_file(read.mission.map);
            error = map.ok ? std::string{} : read.mission.map + ": " + map.error;
        }
        const bool control
            = std::ranges::any_of(name, [](unsigned char c) { return c < ' ' || c == 0x7F; });
        if (error.empty() && (control || name.find("  ") != std::string::npos)) {
            error = "a name with two blanks together, or a control character, cannot be listed";
        }
        if (!error.empty()) {
            std::cerr << "protekt-map: " << dir.string() << ": " << error << "\n";
            continue;
        }
        any = true;
        std::cout << name << "  " << about_text(dir, read.mission.has_settings) << "  "
                  << (protekt::sim::watch_refusal(read.plan).empty() ? "watchable"
                                                                     : "not watchable")
                  << "\n";
    }
    if (!any) {
        std::cerr << "protekt-map: no mission in '" << folder.string()
                  << "' that the game can play\n";
    }
    return any ? 0 : 1;
}

/// The document subcommands: gen, draw, check, missions, save, scenario. Same refusal shape as the
/// rest: a line on stderr, 2.
int run_document(std::string_view verb, std::span<char*> args) {
    std::uint64_t seed = 1;
    int size = protekt::app::kDefaultMapSide; // G43: the world the game plays
    std::string out;
    std::string input;
    for (std::size_t i = 2; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (protekt::app::is_help(arg)) {
            protekt::app::print_help(std::cout, kMapHelp);
            return 0;
        }
        if (arg == "--out" || (verb == "gen" && (arg == "--seed" || arg == "--size"))) {
            if (!has_value) {
                std::cerr << "protekt-map: " << arg << " needs a value\n";
                return 2;
            }
            const std::string_view value = args[++i];
            if (arg == "--out") {
                out = value;
            } else if (arg == "--seed" && !protekt::app::parse_number(value, seed)) {
                std::cerr << "protekt-map: --seed wants an unsigned integer, got '" << value
                          << "'\n";
                return 2;
            } else if (arg == "--size" && !protekt::app::parse_number(value, size)) {
                std::cerr << "protekt-map: --size wants an integer, got '" << value << "'\n";
                return 2;
            }
        } else if (verb != "gen" && verb != "scenario" && input.empty() && !arg.starts_with("-")) {
            input = arg;
        } else {
            std::cerr << "protekt-map: unknown option '" << arg << "'\n";
            return 2;
        }
    }
    if (verb == "gen") {
        return write_text(protekt::app::write_map(protekt::app::generate_map(seed, size)), out,
                          "seed " + std::to_string(seed));
    }
    if (verb == "scenario") {
        return write_text(protekt::app::scenario_template(), out, "the scenario template");
    }
    if (verb == "missions") {
        return list_missions(input.empty() ? "missions" : input);
    }
    if (input.empty()) {
        std::cerr << "protekt-map: " << verb << " needs a map file\n";
        return 2;
    }
    if (verb == "check") {
        std::error_code ignored;
        return std::filesystem::is_directory(input, ignored) ? check_mission(input)
                                                             : check_map(input);
    }
    const protekt::app::MapParse parsed = protekt::app::load_map_file(input);
    if (!parsed.ok) {
        std::cerr << "protekt-map: " << input << ": " << parsed.error << "\n";
        return 2;
    }
    const protekt::app::MapDoc& map = parsed.map;
    if (verb == "save") {
        return save_document(input, parsed, out.empty() ? input : out);
    }
    if (out.empty()) {
        out = std::filesystem::path(input).replace_extension(".png").string();
    }
    if (!protekt::app::draw_map(map, out)) {
        std::cerr << "protekt-map: cannot write " << out << "\n";
        return 2;
    }
    std::cout << "protekt-map: drew " << out << " (" << map.width * protekt::app::kMapDrawScale
              << "x" << map.height * protekt::app::kMapDrawScale << ")\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (protekt::app::answer_version(argc, argv, std::cout)) {
        return 0; // G40: --version names the commit this binary was built from
    }
    const std::span<char*> all{argv, static_cast<std::size_t>(argc)};
    if (all.size() >= 2) {
        const std::string_view verb = all[1];
        if (verb == "gen" || verb == "draw" || verb == "check" || verb == "save"
            || verb == "scenario" || verb == "missions") {
            return run_document(verb, all);
        }
    }
    std::uint64_t seed = 1;
    int size = 32;
    int chunk_x = 0;
    int chunk_y = 0;
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const auto next = [&](std::string_view& value) {
            if (i + 1 >= args.size()) {
                std::cerr << "protekt-map: " << arg << " needs a value\n";
                return false;
            }
            value = args[++i];
            return true;
        };
        std::string_view text;
        std::string_view second;
        if (protekt::app::is_help(arg)) {
            protekt::app::print_help(std::cout, kMapHelp);
            return 0;
        }
        if (arg == "--seed") {
            if (!next(text)) {
                return 2;
            }
            if (!protekt::app::parse_number(text, seed)) {
                std::cerr << "protekt-map: --seed wants an unsigned integer, got '" << text
                          << "'\n";
                return 2;
            }
        } else if (arg == "--size") {
            if (!next(text)) {
                return 2;
            }
            if (!protekt::app::parse_number(text, size)) {
                std::cerr << "protekt-map: --size wants an integer, got '" << text << "'\n";
                return 2;
            }
        } else if (arg == "--chunk") {
            if (!next(text) || !next(second)) {
                return 2;
            }
            if (!protekt::app::parse_number(text, chunk_x)
                || !protekt::app::parse_number(second, chunk_y)) {
                std::cerr << "protekt-map: --chunk wants two integers, got '" << text << "' '"
                          << second << "'\n";
                return 2;
            }
        } else {
            std::cerr << "protekt-map: unknown option '" << arg << "'\n";
            return 2;
        }
    }
    if (size < 2) {
        size = 2;
    }
    if (size > protekt::world::kChunkSize) {
        // On stderr, so the ASCII on stdout stays exactly the chunk a script parses.
        std::cerr << "protekt-map: a chunk is " << protekt::world::kChunkSize
                  << " tiles, and --size is the chunk's side, so " << size << " printed "
                  << protekt::world::kChunkSize << "; to write a map document: protekt-map gen "
                  << "--seed " << seed << " --size " << size << " --out FILE\n";
        size = protekt::world::kChunkSize;
    }

    const protekt::world::Chunk chunk = protekt::world::generate(seed, chunk_x, chunk_y);
    std::cout << std::format("seed 0x{:016X}  chunk ({},{})  {}x{}\n", seed, chunk_x, chunk_y, size,
                             size);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const protekt::world::Tile& tile
                = chunk.tiles.at(static_cast<std::size_t>(y) * protekt::world::kChunkSize + x);
            const int level = tile.height;
            const char glyph = level < -256  ? '~'
                               : level < -64 ? '-'
                               : level < 64  ? '.'
                               : level < 256 ? '+'
                                             : '^';
            std::cout << glyph;
        }
        std::cout << '\n';
    }
    std::cout << std::format(
        "hash 0x{:016X}\n",
        protekt::world::region_hash(seed, std::int64_t{chunk_x} + 1, std::int64_t{chunk_y} + 1));
    return 0;
}

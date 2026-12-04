// protekt-atlas-gen [--seed N] [--out PATH]
// Writes the texture atlas as a PNG (default assets/atlas.png). The pixels come from the SAME
// in-memory builder the game falls back to (game::atlas_pixels), so there is exactly one definition
// of a tile; this tool only gives it a file name. The output is a pure function of the pixels: two
// runs write byte-identical files. --seed picks the camo and metal patterns (default 1, the
// game's game::kAtlasSeed); the committed assets/atlas.png is the default.
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <string>
#include <string_view>

#include "protekt/app/args.hpp"
#include "protekt/app/help.hpp"
#include "protekt/game/atlas.hpp"
#include "protekt/game/png.hpp"

namespace {

/// The vocabulary (G28): `--help` prints it; the parser's own literals must all appear here.
constexpr std::array<protekt::app::OptionSpec, 2> kOptions{{
    {"--seed", "N", "the camo and metal patterns' seed (default: the game's own atlas seed)"},
    {"--out", "PATH", "where to write the PNG (default assets/atlas.png)"},
}};

constexpr protekt::app::HelpPage kHelp{
    "protekt-atlas-gen", "[OPTIONS]",
    "Writes the texture atlas as a PNG, from the same builder the game falls back to; two runs\n"
    "write byte-identical files.  Exit status: 0 success, 2 a bad command line, 3 the file could\n"
    "not be written.",
    kOptions};

} // namespace

int main(int argc, char** argv) {
    if (protekt::app::answer_version(argc, argv, std::cout)) {
        return 0; // G40: --version names the commit this binary was built from
    }
    std::uint64_t seed = protekt::game::kAtlasSeed;
    std::string out = "assets/atlas.png";
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (protekt::app::is_help(arg)) {
            protekt::app::print_help(std::cout, kHelp);
            return 0;
        }
        if (protekt::app::find_option(kOptions, arg) == nullptr) {
            std::cerr << "protekt-atlas-gen: unknown option '" << arg << "' (try --help)\n";
            return 2;
        }
        if (i + 1 >= args.size()) {
            std::cerr << "protekt-atlas-gen: " << arg << " needs a value\n";
            return 2;
        }
        if (arg == "--seed") {
            if (!protekt::app::parse_number(args[++i], seed)) {
                std::cerr << "protekt-atlas-gen: --seed needs a whole number\n";
                return 2;
            }
        } else {
            out = args[++i];
        }
    }
    const auto pixels = protekt::game::atlas_pixels(seed);
    if (!protekt::game::write_png_rgba(out, pixels, protekt::game::kAtlasSide,
                                       protekt::game::kAtlasSide)) {
        std::cerr << "protekt-atlas-gen: cannot write " << out << "\n";
        return 3;
    }
    std::cout << "protekt-atlas-gen: wrote " << out << " (" << protekt::game::kAtlasSide << "x"
              << protekt::game::kAtlasSide << ", seed " << seed << ")\n";
    return 0;
}

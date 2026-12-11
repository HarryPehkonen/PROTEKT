#pragma once

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

#include "protekt/version.hpp"

namespace protekt::app {

/// One entry of a tool's vocabulary (G28): an option, a subcommand or a mode. The table of these is
/// the ONE place a tool's help comes from, and the same table is what its parser checks a word
/// against -- so a word the parser accepts is a word the help names. `name` is what is typed
/// (`--seed`, `gen`), `operands` what follows it (`N`, `FILE`), `text` one line of what it does.
struct OptionSpec {
    std::string_view name;
    std::string_view operands;
    std::string_view text;
};

/// A whole help page: `Usage: <program> <usage>`, a summary, then the table.
struct HelpPage {
    std::string_view program;
    std::string_view usage;
    std::string_view summary;
    std::span<const OptionSpec> options;
};

/// `--help` or `-h`.
[[nodiscard]] constexpr bool is_help(std::string_view arg) {
    return arg == "--help" || arg == "-h";
}

/// `--version` as the FIRST argument (G40): prints `PROTEKT 0.1.0 -- a1b2c3d, clean` to `out` and
/// returns true, and the caller exits 0. Every binary's `main` asks this before anything else, so
/// a person (or the gate) can learn which build they are holding without a tool-specific flag.
[[nodiscard]] inline bool answer_version(int argc, char** argv, std::ostream& out) {
    const std::span<char*> words{argv, static_cast<std::size_t>(argc < 0 ? 0 : argc)};
    if (words.size() < 2 || std::string_view(words[1]) != "--version") {
        return false;
    }
    out << protekt::version_line() << '\n';
    return true;
}

/// The entry for `name`, or null when the tool has no such word.
[[nodiscard]] inline const OptionSpec* find_option(std::span<const OptionSpec> options,
                                                   std::string_view name) {
    const auto it = std::ranges::find(options, name, &OptionSpec::name);
    return it == options.end() ? nullptr : &*it;
}

/// Writes the page to `out`: one line per entry, text aligned, `-h, --help` last.
inline void print_help(std::ostream& out, const HelpPage& page) {
    out << "Usage: " << page.program << (page.usage.empty() ? "" : " ") << page.usage << "\n\n"
        << page.summary << "\n\n";
    const auto head = [](const OptionSpec& o) {
        std::string text{o.name};
        if (!o.operands.empty()) {
            text += ' ';
            text += o.operands;
        }
        return text;
    };
    // A head wider than this puts its text on the next line, so one long entry does not push
    // every description off the screen.
    constexpr std::size_t kWidest = 24;
    constexpr std::string_view kHelpHead = "-h, --help";
    std::size_t width = kHelpHead.size();
    for (const OptionSpec& option : page.options) {
        const std::size_t size = head(option).size();
        width = size <= kWidest ? std::max(width, size) : width;
    }
    const auto line = [&](std::string_view left, std::string_view text) {
        out << "  " << left;
        if (left.size() > width) {
            out << "\n  " << std::string(width, ' ');
        } else {
            out << std::string(width - left.size(), ' ');
        }
        out << "  " << text << '\n';
    };
    out << "Options:\n";
    for (const OptionSpec& option : page.options) {
        line(head(option), option.text);
    }
    line(kHelpHead, "Show this help and exit.");
    line("--version", "Print the version and the commit this build was made from, and exit.");
}

} // namespace protekt::app

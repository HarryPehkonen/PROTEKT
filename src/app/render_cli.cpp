#include <cstddef>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

#include "protekt/app/help.hpp"
#include "protekt/app/render.hpp"

int main(int argc, char** argv) {
    if (protekt::app::answer_version(argc, argv, std::cout)) {
        return 0; // G40: --version names the commit this binary was built from
    }
    const std::span<char*> raw{argv, static_cast<std::size_t>(argc)};
    std::vector<std::string_view> args;
    for (std::size_t i = 1; i < raw.size(); ++i) {
        args.emplace_back(raw[i]);
    }
    return protekt::app::run_render_cli(args, std::cout, std::cerr);
}

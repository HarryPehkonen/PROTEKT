#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <span>
#include <string>

#include "protekt/app/dump.hpp"
#include "protekt/sim/replay.hpp"

// The dump reader's fuzz entry (G23), shared by the libFuzzer binary (`fuzz_dump`, which defines
// PROTEKT_FUZZ_DUMP_MAIN) and the test suite, which feeds it the checked-in corpus and generated
// input on every gate run. Any input at all must be survived: `parse_dump` either refuses it or
// accepts it, and an ACCEPTED dump must read the same way twice and carry a command log that
// survives the replay grammar's own round trip. It never replays: a replay is the sim's business,
// and a hostile tick is bounded by the reader (`kMaxDumpTick`), not here.
int protekt_fuzz_dump(const std::uint8_t* data, std::size_t size) {
    const std::span bytes{data, size};
    const std::string text(bytes.begin(), bytes.end());
    std::string error;
    const std::optional<protekt::app::Dump> dump = protekt::app::parse_dump(text, &error);
    if (!dump.has_value()) {
        return error.empty() ? 3 : 0; // a refusal must say why
    }
    const std::optional<protekt::app::Dump> again = protekt::app::parse_dump(text);
    if (!again.has_value() || again->tick != dump->tick || again->hash != dump->hash
        || again->state != dump->state || again->map.text != dump->map.text
        || again->watch != dump->watch
        || again->script_versions.size() != dump->script_versions.size()
        || again->managed.settings != dump->managed.settings
        || again->managed.states.size() != dump->managed.states.size()) {
        std::cerr << "the same dump read two ways\n";
        return 1;
    }
    if (dump->tick > protekt::app::kMaxDumpTick) {
        std::cerr << "a tick past the bound was accepted: " << dump->tick << '\n';
        return 4;
    }
    // G176: whatever a loader will index by a version's side or look up by its state is there.
    for (const protekt::app::ScriptVersion& version : dump->script_versions) {
        if (version.people.has_value()
            && (!dump->managed.doctrines.at(*version.people).has_value()
                || dump->managed.state(version.state) == nullptr)) {
            std::cerr << "a version of no manager was accepted\n";
            return 5;
        }
    }
    const std::string canonical = protekt::sim::to_text(dump->commands);
    const std::optional<protekt::sim::Replay> log = protekt::sim::parse(canonical);
    if (!log.has_value() || protekt::sim::to_text(*log) != canonical) {
        std::cerr << "the dump's command log does not survive its round trip\n" << canonical;
        return 2;
    }
    return 0;
}

#ifdef PROTEKT_FUZZ_DUMP_MAIN
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    return protekt_fuzz_dump(data, size);
}
#endif

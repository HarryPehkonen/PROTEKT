#include "protekt/app/script_reload.hpp"

#include <algorithm>
#include <ostream>
#include <system_error>
#include <utility>

#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"

namespace protekt::app {

ScriptApply apply_script_version(std::string_view text, ai::ScriptedCommander& commander,
                                 const sim::Observation& now, std::uint64_t seed, int width,
                                 int height, std::string_view layout, const sim::Bases* bases,
                                 bool playing_alien) {
    ScriptApply result;
    ScenarioParse parse = load_scenario_data(text, commander.sent_wave_names());
    if (!parse.ok) {
        result.error = parse.error;
        return result;
    }
    // G97: the one place the driven side decides. G121: and where `[script]`'s "enemy" resolves.
    if (std::string refusal = sim::choose_script(parse.data, playing_alien); !refusal.empty()) {
        result.error = std::move(refusal);
        return result;
    }
    // G93: where a relative point becomes a tile; refused by name when it lands off the map.
    const bool relative = std::any_of(
        parse.data.script.points.begin(), parse.data.script.points.end(),
        [](const sim::ScriptPoint& p) { return p.frame != sim::PointFrame::Absolute; });
    if (relative && bases == nullptr) {
        result.error = "the script has points measured from a base, and no base is known here";
        return result;
    }
    if (relative) {
        if (std::string refusal = sim::resolve_points(parse.data.script, *bases, width, height);
            !refusal.empty()) {
            result.error = std::move(refusal);
            return result;
        }
    }
    if (std::string refusal = sim::check_script(parse.data.script, seed, width, height);
        !refusal.empty()) {
        result.error = std::move(refusal);
        return result;
    }
    sim::ResolvedScript resolved = sim::resolve_layout(parse.data.script, seed, layout);
    if (!resolved.error.empty()) {
        result.error = std::move(resolved.error);
        return result;
    }
    result.error = commander.reload(resolved.script, now, &result.unfilled);
    result.ok = result.error.empty();
    return result;
}

ScriptWatch::ScriptWatch(std::string path, std::string live_text)
    : path_(std::move(path)), live_text_(std::move(live_text)), seen_(stamp()) {}

std::optional<ScriptWatch::Stamp> ScriptWatch::stamp() const {
    std::error_code time_error;
    std::error_code size_error;
    const auto time = std::filesystem::last_write_time(path_, time_error);
    const auto size = std::filesystem::file_size(path_, size_error);
    if (time_error || size_error) {
        return std::nullopt;
    }
    return Stamp{time, size};
}

bool ScriptWatch::poll(const sim::Observation& now, ai::ScriptedCommander& commander,
                       std::uint64_t seed, int width, int height, std::ostream& out,
                       std::ostream& err, std::string_view layout) {
    if (now.tick < next_poll_) {
        return false;
    }
    next_poll_ = now.tick + kScriptPollTicks;
    const std::optional<Stamp> current = stamp();
    if (!current.has_value() || current == seen_) {
        return false; // gone for a moment (an editor's save) or not changed: nothing to say
    }
    seen_ = current;
    std::string text;
    if (!read_file(path_, text) || text == live_text_) {
        return false; // a touch with the same bytes is not a new version
    }
    const ScriptApply applied
        = apply_script_version(text, commander, now, seed, width, height, layout,
                               bases_.has_value() ? &*bases_ : nullptr, alien_);
    if (!applied.ok) {
        // Said once: `seen_` already holds this stamp, so the next poll is silent until the file
        // changes again. The live version is untouched.
        err << "protekt-game: script " << path_ << " refused at tick " << now.tick << ", version "
            << versions_.size() + 1 << " stays live: " << applied.error << '\n';
        commander.trace_note(now.tick, "script refused at tick " + std::to_string(now.tick)
                                           + ", version " + std::to_string(versions_.size() + 1)
                                           + " stays live: " + applied.error);
        return false;
    }
    live_text_ = std::move(text);
    versions_.push_back(ScriptVersion{now.tick, live_text_});
    out << "protekt-game: script " << path_ << " is version " << versions_.size() + 1
        << " from tick " << now.tick;
    if (applied.unfilled > 0) {
        out << " (" << applied.unfilled << " unit(s) its waves ask for are not held, sent short)";
    }
    out << '\n';
    return true;
}

} // namespace protekt::app

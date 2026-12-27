#include "protekt/app/script_reload.hpp"

#include <algorithm>
#include <array>
#include <ostream>
#include <system_error>
#include <utility>

#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"

namespace protekt::app {

namespace {

/// Makes `script`, as parsed, one a commander can run: its relative points become tiles (G93), its
/// points are checked against the ground, and its layout is folded in (G85). The refusal, or empty.
std::string settle(sim::Script& script, std::uint64_t seed, int width, int height,
                   std::string_view layout, const sim::Bases* bases) {
    // G93: where a relative point becomes a tile; refused by name when it lands off the map.
    const bool relative
        = std::any_of(script.points.begin(), script.points.end(), [](const sim::ScriptPoint& p) {
              return p.frame != sim::PointFrame::Absolute;
          });
    if (relative && bases == nullptr) {
        return "the script has points measured from a base, and no base is known here";
    }
    if (relative) {
        if (std::string refusal = sim::resolve_points(script, *bases, width, height);
            !refusal.empty()) {
            return refusal;
        }
    }
    if (std::string refusal = sim::check_script(script, seed, width, height); !refusal.empty()) {
        return refusal;
    }
    sim::ResolvedScript resolved = sim::resolve_layout(script, seed, layout);
    if (resolved.error.empty()) {
        script = std::move(resolved.script);
    }
    return std::move(resolved.error);
}

/// `script` offered to a COPY of `commander`: why its reload would be refused, or empty. The copy
/// writes no trace.
std::string rehearse(ai::ScriptedCommander commander, const sim::Script& script,
                     const sim::Observation& now) {
    commander.set_trace(nullptr);
    return commander.reload(script, now);
}

} // namespace

ScriptApply apply_script_version(std::string_view text, ai::ScriptedCommander& commander,
                                 const sim::Observation& now, std::uint64_t seed, int width,
                                 int height, std::string_view layout, const sim::Bases* bases,
                                 bool playing_alien) {
    ScriptApply result;
    const bool plan = is_plan_text(text); // G174: of the text alone, so a dump reads it the same
    const std::vector<std::string> sent = commander.sent_wave_names();
    ScenarioParse parse = plan ? load_plan_data(text, sent) : load_scenario_data(text, sent);
    if (!parse.ok) {
        result.error = parse.error;
        return result;
    }
    // G97: the one place the driven side decides. G121: and where `[script]`'s "enemy" resolves.
    result.error = sim::choose_script(parse.data, playing_alien);
    // G174: a plan written for the other side only would leave this one with no plan at all.
    const sim::Script& live = parse.data.script;
    if (result.error.empty() && plan && live.waves.empty() && live.holds.empty()
        && live.groups.empty() && live.layouts.empty() && !live.economy_written
        && !live.maintain_written) {
        result.error = std::string("the plan has nothing for the side it was given to: it has no ")
                       + (playing_alien ? "[script.human]" : "[script.alien]");
    }
    if (result.error.empty()) {
        // G174: a plan need not know the name of the layout the battle opened on.
        const bool any = !plan || !live.layouts.empty();
        result.error = settle(parse.data.script, seed, width, height,
                              any ? layout : std::string_view{}, bases);
    }
    if (result.error.empty()) {
        result.error = commander.reload(parse.data.script, now, &result.unfilled);
    }
    result.ok = result.error.empty();
    return result;
}

ScriptApply apply_watched_scripts(std::string_view text, ai::ScriptedCommander& player,
                                  const sim::Observation& player_now, ai::ScriptedCommander& enemy,
                                  const sim::Observation& enemy_now, std::uint64_t seed, int width,
                                  int height, std::string_view layout, const sim::Bases& bases) {
    ScriptApply result;
    const SentWaves sent{.human = player.sent_wave_names(), .alien = enemy.sent_wave_names()};
    const bool plan = is_plan_text(text); // G174
    ScenarioParse parse = plan ? load_watched_plan(text, sent) : load_watched_scenario(text, sent);
    if (!parse.ok) {
        result.error = parse.error;
        return result;
    }
    // What a watch asks of the file it opens on, asked again: a side whose section is gone would
    // otherwise be handed an empty plan.
    result.error = sim::watch_refusal(parse.data);
    if (!result.error.empty()) {
        return result;
    }
    sim::choose_watch_scripts(parse.data);
    struct Half {
        std::string_view whose;
        sim::Script* script;
        ai::ScriptedCommander* commander;
        const sim::Observation* now;
    };
    const std::array<Half, 2> halves{{{"human", &parse.data.player_script, &player, &player_now},
                                      {"alien", &parse.data.script, &enemy, &enemy_now}}};
    // Every question is asked of BOTH halves before either commander is touched: once the first has
    // reloaded there is no way back, and one side new with the other old is the one thing a save
    // must never do.
    for (const Half& half : halves) {
        const bool any = !plan || !half.script->layouts.empty();
        std::string refusal
            = settle(*half.script, seed, width, height, any ? layout : std::string_view{}, &bases);
        if (refusal.empty()) {
            refusal = rehearse(*half.commander, *half.script, *half.now);
        }
        if (!refusal.empty()) {
            result.error = std::string(half.whose) + " side: " + refusal;
            return result;
        }
    }
    for (const Half& half : halves) {
        int unfilled = 0;
        result.error
            += half.commander->reload(*half.script, *half.now, &unfilled); // rehearsed: empty
        result.unfilled += unfilled;
    }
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

std::optional<std::string> ScriptWatch::newer_text(sim::Tick tick) {
    if (tick < next_poll_) {
        return std::nullopt;
    }
    next_poll_ = tick + kScriptPollTicks;
    const std::optional<Stamp> current = stamp();
    if (!current.has_value() || current == seen_) {
        return std::nullopt; // gone for a moment (an editor's save) or not changed
    }
    seen_ = current;
    std::string text;
    if (!read_file(path_, text) || text == live_text_) {
        return std::nullopt; // a touch with the same bytes is not a new version
    }
    return text;
}

std::string ScriptWatch::refuse(std::string_view error, sim::Tick tick, std::ostream& err) const {
    // Said once: `seen_` already holds this stamp, so the next poll is silent until the file
    // changes again. The live version is untouched.
    const std::string what = "refused at tick " + std::to_string(tick) + ", version "
                             + std::to_string(versions_.size() + 1)
                             + " stays live: " + std::string(error);
    err << "protekt-game: script " << path_ << ' ' << what << '\n';
    return "script " + what;
}

void ScriptWatch::accept(std::string text, sim::Tick tick, int unfilled, std::ostream& out) {
    live_text_ = std::move(text);
    versions_.push_back(ScriptVersion{tick, live_text_});
    out << "protekt-game: script " << path_ << " is version " << versions_.size() + 1
        << " from tick " << tick;
    if (unfilled > 0) {
        out << " (" << unfilled << " unit(s) its waves ask for are not held, sent short)";
    }
    out << '\n';
}

bool ScriptWatch::poll(const sim::Observation& now, ai::ScriptedCommander& commander,
                       std::uint64_t seed, int width, int height, std::ostream& out,
                       std::ostream& err, std::string_view layout) {
    std::optional<std::string> text = newer_text(now.tick);
    if (!text.has_value()) {
        return false;
    }
    const ScriptApply applied
        = apply_script_version(*text, commander, now, seed, width, height, layout,
                               bases_.has_value() ? &*bases_ : nullptr, alien_);
    if (!applied.ok) {
        commander.trace_note(now.tick, refuse(applied.error, now.tick, err));
        return false;
    }
    accept(std::move(*text), now.tick, applied.unfilled, out);
    return true;
}

std::optional<ScriptApply>
ScriptWatch::poll_watched(const sim::Observation& player_now, ai::ScriptedCommander& player,
                          const sim::Observation& enemy_now, ai::ScriptedCommander& enemy,
                          std::uint64_t seed, int width, int height, std::ostream& out,
                          std::ostream& err, std::string_view layout) {
    std::optional<std::string> text = newer_text(enemy_now.tick);
    if (!text.has_value() || !bases_.has_value()) {
        return std::nullopt;
    }
    ScriptApply applied = apply_watched_scripts(*text, player, player_now, enemy, enemy_now, seed,
                                                width, height, layout, *bases_);
    if (applied.ok) {
        accept(std::move(*text), enemy_now.tick, applied.unfilled, out);
    } else {
        (void)refuse(applied.error, enemy_now.tick, err);
    }
    return applied;
}

} // namespace protekt::app

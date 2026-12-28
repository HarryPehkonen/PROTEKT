#include "protekt/app/load.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <sstream>
#include <string_view>
#include <utility>

#include "protekt/app/args.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/player_view.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/version.hpp"

namespace protekt::app {

namespace {

/// The enemy commander at the replay's side: bound as the battle bound it, given every tick the
/// battle gave it, its orders dropped.
class ThinkingAlong {
public:
    ThinkingAlong(const Dump& dump, LoadedBattle& loaded) : dump_(&dump), loaded_(&loaded) {}

    /// At tick zero, with the map's ground installed. A script this build will not have is a
    /// warning, not a refusal: the recorded orders still replay, and from there the commander plays
    /// unscripted.
    void open(const sim::ScenarioData& data, const sim::Sim& battle) {
        bases_ = sim::base_tiles(dump_->seed, data);
        loaded_->bases = bases_;
        // The map's own text, not the header's `map-size`: an older dump has no such line.
        if (const MapParse map = parse_map(dump_->map.text); !dump_->map.path.empty() && map.ok) {
            width_ = map.map.width;
            height_ = map.map.height;
        }
        sim::Script script = data.script;
        std::string refusal = sim::resolve_points(script, bases_, width_, height_);
        if (refusal.empty()) {
            sim::ResolvedScript resolved = sim::resolve_layout(script, dump_->seed, dump_->layout);
            refusal = std::move(resolved.error);
            script = std::move(resolved.script);
        }
        if (!refusal.empty()) {
            loaded_->warnings.push_back("the save's script does not bind in this build (" + refusal
                                        + "): from here the enemy plays without one");
            return;
        }
        loaded_->enemy.set_script(script, sim::observe(battle, sim::Side::Enemy));
    }

    void think(const sim::Sim& battle) {
        const sim::Tick tick = battle.tick();
        const bool newer = next_version_ < dump_->script_versions.size()
                           && dump_->script_versions[next_version_].tick <= tick;
        if (!newer && !loaded_->enemy.thinks_at(tick)) {
            return; // an observation is the dear part, and nobody would read this one
        }
        const sim::Observation view = sim::observe(battle, sim::Side::Enemy);
        while (next_version_ < dump_->script_versions.size()
               && dump_->script_versions[next_version_].tick <= tick) {
            const ScriptVersion& version = dump_->script_versions[next_version_];
            const ScriptApply applied
                = apply_script_version(version.text, loaded_->enemy, view, dump_->seed, width_,
                                       height_, dump_->layout, &bases_, dump_->alien);
            ++next_version_;
            if (!applied.ok) {
                loaded_->warnings.push_back("the save's script version "
                                            + std::to_string(next_version_ + 1) + " (tick "
                                            + std::to_string(version.tick)
                                            + ") does not apply in this build: " + applied.error);
            }
        }
        dropped_.clear();
        loaded_->enemy.think(view, dropped_);
    }

private:
    const Dump* dump_;
    LoadedBattle* loaded_;
    sim::Bases bases_{};
    int width_{sim::kMapTiles};
    int height_{sim::kMapTiles};
    std::size_t next_version_{0};
    std::vector<sim::Order> dropped_{};
};

/// The dump was written with the enemy's orders for its own tick already given (a frame in which no
/// tick ran): the commander has had that think.
bool enemy_has_thought(const Dump& dump, const sim::Sim& battle) {
    return std::any_of(dump.commands.commands.rbegin(), dump.commands.commands.rend(),
                       [&](const sim::Command& command) {
                           const sim::Unit* unit = battle.find(command.order.unit);
                           return command.tick == dump.tick && unit != nullptr
                                  && unit->side == sim::Side::Enemy;
                       });
}

} // namespace

LoadedBattle load_battle(const Dump& dump, std::ostream& progress) {
    LoadedBattle loaded;
    const std::string here = protekt::build_stamp();
    const bool other_build = dump.build != here;
    if (other_build) {
        loaded.warnings.push_back(
            "written by " + (dump.build.empty() ? std::string("an unstamped build") : dump.build)
            + ", read by " + here
            + ": this save was written by another build; the battle you get is not the battle that "
              "was saved");
    }
    ThinkingAlong enemy(dump, loaded);
    ReplayWatch watch;
    watch.opened = [&](const sim::ScenarioData& data, const sim::Sim& battle) {
        loaded.stats.emplace(battle);
        enemy.open(data, battle);
    };
    watch.before_step = [&](const sim::Sim& battle) { enemy.think(battle); };
    watch.after_step = [&](const sim::Sim& battle) {
        loaded.stats->observe(battle);
        if (battle.tick() % kLoadProgressTicks == 0 || battle.tick() == dump.tick) {
            progress << "protekt-game: replaying: tick " << battle.tick() << " of " << dump.tick
                     << '\n'
                     << std::flush;
        }
    };
    watch.finished = [&](sim::Sim& battle) {
        if (enemy_has_thought(dump, battle)) {
            enemy.think(battle);
        }
        loaded.sim.emplace(std::move(battle));
    };
    const DumpReplay replay = replay_dump(dump, {}, {}, 0, 0, watch);
    if (!replay.ok) {
        loaded.error = replay.error;
        return loaded;
    }
    loaded.ok = true;
    const bool same_state = replay.hash == dump.hash;
    if (!same_state) {
        loaded.warnings.push_back("tick " + std::to_string(replay.tick) + " hash "
                                  + std::to_string(replay.hash) + " does not match the save's "
                                  + std::to_string(dump.hash)
                                  + ": the battle you get is not the battle that was saved");
    }
    if (other_build) {
        loaded.notice = same_state
                            ? "WARNING - SAVED BY ANOTHER BUILD - THE STATE HASH MATCHES"
                            : "WARNING - SAVED BY ANOTHER BUILD - NOT THE BATTLE THAT WAS SAVED";
    } else if (!same_state) {
        loaded.notice = "WARNING - STATE HASH MISMATCH - NOT THE BATTLE THAT WAS SAVED";
    } else if (!loaded.warnings.empty()) {
        loaded.notice = "WARNING - THE ENEMY SCRIPT IN THIS SAVE DID NOT LOAD";
    }
    if (same_state) {
        progress << "protekt-game: tick " << replay.tick << " hash " << replay.hash
                 << " matches the save"
                 << (other_build ? ": the same battle up to here; from here this build plays it\n"
                                 : ": the same battle\n")
                 << std::flush;
    }
    return loaded;
}

sim::UnitId load_seat(const sim::Sim& sim, sim::UnitId driven) {
    const auto his
        = [](const sim::Unit& unit) { return unit.alive && unit.side == sim::Side::Player; };
    const std::vector<sim::Unit>& units = sim.units();
    if (std::any_of(units.begin(), units.end(), [&](const sim::Unit& unit) {
            return unit.id == driven && his(unit) && sim::is_drivable(unit.kind);
        })) {
        return driven;
    }
    if (const sim::UnitId seat = sim::seat_unit(sim, sim::Side::Player); is_alive(sim, seat)) {
        return seat;
    }
    const auto first = std::find_if(units.begin(), units.end(), [&](const sim::Unit& unit) {
        return his(unit) && sim::can_seat(unit.kind); // one that MOVES: not a turret, not POWER
    });
    return first != units.end() ? first->id : driven;
}

std::optional<LoadedLook> load_look(const Dump& dump, sim::UnitId seat) {
    std::string_view text = dump.input;
    while (!text.empty() && text.back() == '\n') {
        text.remove_suffix(1);
    }
    const std::size_t newline = text.rfind('\n');
    const std::string_view last
        = newline == std::string_view::npos ? text : text.substr(newline + 1);
    const auto number = [&](std::string_view name) -> std::optional<std::int32_t> {
        const std::size_t at = last.find(name);
        if (at == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view rest = last.substr(at + name.size());
        std::int32_t value = 0;
        return parse_number(rest.substr(0, rest.find(' ')), value) ? std::optional{value}
                                                                   : std::nullopt;
    };
    const std::optional<std::int32_t> driven = number(" driven ");
    const std::optional<std::int32_t> heading = number(" heading_mrad ");
    const std::optional<std::int32_t> yaw = number(" view_yaw_mrad ");
    const std::optional<std::int32_t> pitch = number(" view_pitch_mrad ");
    if (!driven || !heading || !yaw || !pitch
        || static_cast<std::int64_t>(*driven) != static_cast<std::int64_t>(seat.value)) {
        return std::nullopt;
    }
    const auto radians
        = [](std::int32_t milliradians) { return static_cast<float>(milliradians) / 1000.0F; };
    return LoadedLook{radians(*heading), radians(*yaw), radians(*pitch)};
}

} // namespace protekt::app

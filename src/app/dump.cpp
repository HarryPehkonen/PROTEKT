#include "protekt/app/dump.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <variant>

#include "protekt/app/args.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/objectives.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/app/think_along.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/version.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::app {

namespace {

/// `name value` with a space between, appended to `out`.
template <typename T> void field(std::string& out, std::string_view name, T value) {
    out += ' ';
    out += name;
    out += ' ';
    if constexpr (std::is_same_v<T, bool>) {
        out += value ? '1' : '0';
    } else {
        out += std::to_string(value);
    }
}

std::string hex16(std::uint64_t value) {
    std::array<char, 16> digits{};
    for (std::size_t i = 0; i < digits.size(); ++i) {
        const auto nibble = static_cast<unsigned>((value >> ((15 - i) * 4)) & 0xFU);
        digits.at(i) = std::string_view{"0123456789abcdef"}.at(nibble);
    }
    return {digits.begin(), digits.end()};
}

/// One command in the replay file's own grammar: `<tick> <verb> <unit> [args...]`. The replay
/// writer is the one definition of how a command is spelled, so it is asked rather than restated.
std::string command_text(std::uint64_t seed, const sim::Command& command) {
    const std::string text = sim::to_text(sim::Replay{seed, {command}});
    const std::size_t end = text.find_last_not_of('\n');
    const std::size_t start = text.rfind('\n', end);
    return text.substr(start + 1, end - start);
}

/// THE HELM, derived: the last `TakeControl` in the log is whom the sim skips in auto-engagement
/// (`Sim::driven_`, which is not hashed and has no accessor -- the log is where it comes from).
sim::UnitId helm_of(const sim::Sim& sim) {
    sim::UnitId helm{};
    for (const sim::Command& command : sim.command_log()) {
        if (std::holds_alternative<sim::orders::TakeControl>(command.order.payload)) {
            helm = command.order.unit;
        }
    }
    return helm;
}

void describe_unit(std::string& out, const sim::Unit& u) {
    out += "unit ";
    out += std::to_string(u.id.value);
    out += ' ';
    out += sim::to_string(u.kind);
    out += ' ';
    out += sim::to_string(u.side);
    field(out, "alive", u.alive);
    field(out, "x", u.x.raw);
    field(out, "y", u.y.raw);
    field(out, "vx", u.vx.raw);
    field(out, "vy", u.vy.raw);
    field(out, "hp", u.hp);
    field(out, "cooldown", u.cooldown);
    out += " stance ";
    out += sim::to_string(u.stance);
    field(out, "target", u.target.value);
    field(out, "focus", u.focus_target.value);
    field(out, "fire_target", u.fire_target.value);
    field(out, "detour_dx", u.detour.dx);
    field(out, "detour_dy", u.detour.dy);
    field(out, "detour_left", u.detour.ticks_left);
    field(out, "guard_x", u.guard_x.raw);
    field(out, "guard_y", u.guard_y.raw);
    field(out, "patrol_x", u.patrol_x.raw);
    field(out, "patrol_y", u.patrol_y.raw);
    field(out, "aim_x", u.aim_x.raw);
    field(out, "aim_y", u.aim_y.raw);
    field(out, "aim_target", u.aim_target.value);
    field(out, "still_ticks", u.still_ticks);
    field(out, "unmount_ticks", u.unmount_ticks);
    field(out, "deploy_ticks", u.deploy_ticks);
    field(out, "shove_ticks", u.shove_ticks);
    field(out, "fetch_beats", u.fetch_beats);
    field(out, "shunned_count", u.shunned_count);
    out += " shunned";
    for (const sim::TileXY& tile : u.shunned) {
        out += ' ';
        out += std::to_string(tile.x);
        out += ',';
        out += std::to_string(tile.y);
    }
    if (u.shuns.any()) { // G32: only once a place has been shunned, so old dumps read as before
        out += " shuns";
        for (const sim::Shun& shun : u.shuns.ring) {
            out += ' ' + std::to_string(shun.tile.x) + ',' + std::to_string(shun.tile.y) + '@'
                   + std::to_string(shun.until);
        }
    }
    field(out, "batch", u.batch);
    field(out, "repair_frac", u.repair_frac);
    if (u.weapon != sim::WeaponId::None) { // G199: only a gun that is not its kind's own
        out += " weapon ";
        out += sim::weapon_spec(u.weapon).name;
    }
    field(out, "face_x", u.face_x);
    field(out, "face_y", u.face_y);
    field(out, "heading_x", u.heading_x);
    field(out, "heading_y", u.heading_y);
    field(out, "queue_count", u.queue.count);
    field(out, "queue_left", u.queue.left);
    out += " queue";
    for (std::size_t i = 0; i < u.queue.count && i < u.queue.entries.size(); ++i) {
        out += ' ';
        out += sim::to_string(u.queue.entries.at(i).kind);
        out += ':';
        out += std::to_string(u.queue.entries.at(i).batch);
        if (u.queue.entries.at(i).weapon != sim::WeaponId::None) { // G199
            out += ':';
            out += sim::weapon_spec(u.queue.entries.at(i).weapon).name;
        }
    }
    if (u.queue.waits) { // G190: only while a finished unit has no room
        field(out, "queue_waits", u.queue.tries);
    }
    field(out, "turned", u.turned);
    field(out, "host", u.host.value);
    field(out, "restore_left", u.restore_left);
    field(out, "build_left", u.build_left);
    field(out, "lift", u.lift.raw);
    field(out, "lift_v", u.lift_v.raw);
    field(out, "falling", u.falling);
    field(out, "roll_vx", u.roll_vx.raw);
    field(out, "roll_vy", u.roll_vy.raw);
    field(out, "grip_released", u.grip_released);
    const bool resting = sim::at_rest_on_default(u); // G165: the hash's own condition
    const bool returning = sim::holds_return_state(u) && !resting;
    if ((u.posture != sim::Posture::Stand && !resting) || returning) {
        // G124: hashed only for a unit with a moving posture, so written only for one: a dump of a
        // battle with no stance in its file reads as before. The posture itself is not written --
        // it is the scenario's `stance`, and the scenario's text is in the dump.
        field(out, "posture_leg", static_cast<unsigned>(u.posture_leg));
    }
    if (returning) {
        // G125: the return leg's state, under the hash's own condition (`holds_return_state`).
        // The leash, `flee_on` and whether the group wrote the stance are scenario text: not here.
        field(out, "post", static_cast<unsigned>(u.post));
        field(out, "post_x", u.post_x.raw);
        field(out, "post_y", u.post_y.raw);
        field(out, "alarm", u.alarm);
        field(out, "alarm_x", u.alarm_x);
        field(out, "alarm_y", u.alarm_y);
        field(out, "flee", u.flee);
        field(out, "provoked", u.provoked);
    }
    if (u.ward.valid()) { // G167: the hash's own condition
        field(out, "ward", u.ward.value);
        field(out, "ward_x", u.ward_x.raw);
        field(out, "ward_y", u.ward_y.raw);
        field(out, "ward_beats", static_cast<unsigned>(u.ward_beats));
    }
    if (u.roam_x != 0 || u.roam_y != 0) { // G166: the hash's own condition
        field(out, "roam_x", u.roam_x);
        field(out, "roam_y", u.roam_y);
        field(out, "roam_tile_x", static_cast<unsigned>(u.roam_tile.x));
        field(out, "roam_tile_y", static_cast<unsigned>(u.roam_tile.y));
        field(out, "roam_beats", static_cast<unsigned>(u.roam_beats));
    }
    if (u.placed) { // G168: the hash's own condition, here and below
        field(out, "placed", u.placed);
    }
    if (u.keeps_wheels) {
        field(out, "keeps_wheels", u.keeps_wheels);
    }
    if (u.aside.walking) { // G180: the hash's own condition
        field(out, "aside_x", static_cast<unsigned>(u.aside.tile.x));
        field(out, "aside_y", static_cast<unsigned>(u.aside.tile.y));
        field(out, "aside_site_x", static_cast<unsigned>(u.aside.site.x));
        field(out, "aside_site_y", static_cast<unsigned>(u.aside.site.y));
        field(out, "aside_width", static_cast<unsigned>(u.aside.width));
        field(out, "aside_height", static_cast<unsigned>(u.aside.height));
        field(out, "aside_redeploy", u.aside.redeploy);
    }
    const sim::Route& r = u.route;
    field(out, "route_has_goal", r.has_goal);
    field(out, "partial", r.partial);
    field(out, "goal_x", r.goal.x);
    field(out, "goal_y", r.goal.y);
    field(out, "from_x", r.from.x);
    field(out, "from_y", r.from.y);
    field(out, "age", r.age);
    field(out, "count", r.count);
    field(out, "next", r.next);
    field(out, "failure", static_cast<unsigned>(r.failure));
    field(out, "hold_goal", r.hold_goal);
    field(out, "ring_goal", r.ring_goal);
    field(out, "stall_ticks", r.stall_ticks);
    field(out, "strays", r.strays);
    if (r.stall_replans
        != 0) { // G33: written only when it is nonzero, so older dumps compare as before
        field(out, "stall_replans", r.stall_replans);
    }
    field(out, "anchor_x", r.anchor_x);
    field(out, "anchor_y", r.anchor_y);
    // Not hashed (see `Route::no_way_round`), and written anyway: it licenses the next shove.
    field(out, "no_way_round", r.no_way_round);
    if (r.hemmed != sim::Hemmed::No) { // G185: only while it is, so older dumps compare as before
        field(out, "hemmed", static_cast<unsigned>(r.hemmed));
        field(out, "push_clear", static_cast<unsigned>(r.push_clear));
    }
    out += " points";
    for (std::size_t i = 0; i < r.count && i < r.points.size(); ++i) {
        out += ' ';
        out += std::to_string(r.points.at(i).x);
        out += ',';
        out += std::to_string(r.points.at(i).y);
    }
    out += '\n';
}

void describe_projectile(std::string& out, const sim::Projectile& p) {
    out += "projectile";
    field(out, "shooter", p.shooter.value);
    out += " side ";
    out += sim::to_string(p.side);
    field(out, "aimed_at", p.aimed_at.value);
    field(out, "x", p.x.raw);
    field(out, "y", p.y.raw);
    field(out, "z", p.z.raw);
    field(out, "vx", p.vx.raw);
    field(out, "vy", p.vy.raw);
    field(out, "vz", p.vz.raw);
    field(out, "damage", p.damage);
    field(out, "age", p.age);
    field(out, "learns", p.learns);
    field(out, "closest_d2", p.closest_d2);
    field(out, "miss_x", p.miss_x.raw);
    field(out, "miss_y", p.miss_y.raw);
    field(out, "round", static_cast<unsigned>(p.round));
    field(out, "bounces", p.bounces);
    field(out, "resting", p.resting);
    field(out, "rested", p.rested);
    field(out, "bounced_off", p.bounced_off.value);
    field(out, "flown", p.flown);
    field(out, "gravity", p.gravity.raw);
    field(out, "splash", p.splash_radius.raw);
    field(out, "max_travel", p.max_travel.raw);
    out += '\n';
}

/// The text after `prefix` on a line that starts with it.
bool after(std::string_view line, std::string_view prefix, std::string_view& rest) {
    if (line.substr(0, prefix.size()) != prefix) {
        return false;
    }
    rest = line.substr(prefix.size());
    return true;
}

bool parse_hex(std::string_view text, std::uint64_t& value) {
    std::uint64_t parsed = 0;
    const char* end = text.data() + text.size();
    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): from_chars takes a length.
    const auto [ptr, ec] = std::from_chars(text.data(), end, parsed, 16);
    if (text.empty() || ec != std::errc{} || ptr != end) {
        return false;
    }
    value = parsed;
    return true;
}

std::optional<Dump> refuse(std::string* error, std::size_t line, const std::string& reason) {
    if (error != nullptr) {
        *error = "line " + std::to_string(line) + ": " + reason;
    }
    return std::nullopt;
}

void write_block(std::string& out, std::string_view name, std::string_view bytes) {
    out += "begin ";
    out += name;
    out += ' ';
    out += std::to_string(bytes.size());
    out += '\n';
    out += bytes;
    out += "\nend ";
    out += name;
    out += '\n';
}

std::string mrad_text(std::int32_t mrad) { return std::to_string(mrad); }

std::string input_line(const InputSample& s) {
    std::string line = "input tick " + std::to_string(s.tick) + " frame " + std::to_string(s.frame)
                       + " driven " + std::to_string(s.driven.value) + " keys";
    const std::array<std::pair<bool, const char*>, 5> keys{
        {{s.forward, "W"}, {s.back, "S"}, {s.left, "A"}, {s.right, "D"}, {s.boost, "E"}}};
    bool any = false;
    for (const auto& [held, name] : keys) {
        if (held) {
            line += ' ';
            line += name;
            any = true;
        }
    }
    if (!any) {
        line += " none";
    }
    line += ' ';
    line += s.fire ? "fire" : "-";
    line += " weapon " + std::to_string(s.weapon) + " heading_mrad " + mrad_text(s.heading_mrad)
            + " view_yaw_mrad " + mrad_text(s.view_yaw_mrad) + " view_pitch_mrad "
            + mrad_text(s.view_pitch_mrad) + '\n';
    return line;
}

} // namespace

void InputTrack::record(const InputSample& sample) {
    if (!samples_.empty()) {
        InputSample last = samples_.back();
        last.tick = sample.tick;
        last.frame = sample.frame;
        if (last == sample) {
            return; // nothing in his hands changed: a held key is one line, not one per tick
        }
    }
    samples_.push_back(sample);
}

std::uint64_t fnv1a64(std::string_view bytes) noexcept {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const char c : bytes) {
        hash ^= static_cast<std::uint8_t>(c);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

std::string describe_state(const sim::Sim& sim) {
    std::string out;
    const sim::Tick tick = sim.tick();
    out += "sim";
    field(out, "tick", tick);
    field(out, "seed", sim.seed());
    field(out, "hash", sim.state_hash());
    field(out, "units", sim.units().size());
    field(out, "ore_player", sim.ore(sim::Side::Player));
    field(out, "ore_enemy", sim.ore(sim::Side::Enemy));
    field(out, "capacity_player", sim.capacity(sim::Side::Player));
    field(out, "capacity_enemy", sim.capacity(sim::Side::Enemy));
    field(out, "helm", helm_of(sim).value);
    out += '\n';
    for (const sim::Unit& unit : sim.units()) {
        describe_unit(out, unit);
    }
    for (const sim::Projectile& projectile : sim.projectiles()) {
        describe_projectile(out, projectile);
    }
    for (const sim::Scrap& scrap : sim.scraps()) {
        out += "scrap";
        field(out, "x", scrap.x.raw);
        field(out, "y", scrap.y.raw);
        out += '\n';
    }
    for (const sim::Pool& pool : sim.pools()) {
        out += "pool";
        field(out, "x", pool.tile_x);
        field(out, "y", pool.tile_y);
        out += '\n';
    }
    for (const sim::PlacedVolume& volume : sim.volumes()) {
        out += "volume";
        field(out, "x", volume.x);
        field(out, "y", volume.y);
        field(out, "turned", volume.turned);
        out += '\n';
    }
    if (sim.has_mission_objectives()) { // G189: the hash's own condition
        out += "objectives";
        for (std::size_t i = 0; i < sim.objectives().size(); ++i) {
            out += ' ' + std::to_string(sim.objective_ticks(i));
        }
        const std::optional<std::size_t> decided = sim.decided_by();
        out += " decided " + (decided.has_value() ? std::to_string(*decided) : std::string("no"));
        out += '\n';
    }
    // The orders accepted and not yet applied: every command stamped with the current tick, since
    // a step applies everything pending and the tick then moves on.
    for (const sim::Command& command : sim.command_log()) {
        if (command.tick == tick) {
            out += "pending " + command_text(sim.seed(), command) + '\n';
        }
    }
    return out;
}

std::string write_dump(const sim::Sim& sim, const DumpContext& context) {
    std::string out;
    out += kDumpHeader;
    out += '\n';
    out += "# Written by protekt-game when P was pressed. The command log below replays from tick\n"
           "# zero to this moment; check it with: protekt-sim --dump <this file>\n";
    out += "tick " + std::to_string(sim.tick()) + '\n';
    out += "seed " + std::to_string(sim.seed()) + '\n';
    out += "hash " + std::to_string(sim.state_hash()) + '\n';
    out += "frame " + std::to_string(context.frame) + '\n';
    out += "version " + std::string(protekt::version()) + '\n';
    out += "build " + protekt::build_stamp() + '\n'; // G40: which build wrote this
    out += "driven " + std::to_string(context.driven.value) + '\n';
    if (context.day_time >= 0.0F) {
        std::array<char, 32> buffer{};
        const auto written
            = std::to_chars(buffer.data(), buffer.data() + buffer.size(),
                            static_cast<double>(context.day_time), std::chars_format::fixed, 6);
        out += "day-time " + std::string(buffer.data(), written.ptr) + '\n'; // G66: a look
    }
    out += "alien " + std::string(context.alien ? "1" : "0") + '\n';
    if (context.watch) {
        out += "watch 1\n"; // G176
    }
    out += "fog " + std::string(sim.sight_enabled() ? "1" : "0") + '\n'; // G116: the mode played
    // G43: how big the world was, said rather than inferred -- the map's own size, read from the
    // very bytes the dump carries, or the whole world when there is no map.
    int width = sim::kMapTiles;
    int height = sim::kMapTiles;
    if (!context.map.path.empty()) {
        if (const MapParse map = parse_map(context.map.text); map.ok) {
            width = map.map.width;
            height = map.map.height;
        }
    }
    out += "map-size " + std::to_string(width) + 'x' + std::to_string(height) + '\n';
    out += "map " + (context.map.path.empty() ? std::string("none") : context.map.path) + '\n';
    if (!context.map.path.empty()) {
        out += "map-fnv1a64 " + hex16(fnv1a64(context.map.text)) + '\n';
    }
    out += "scenario "
           + (context.scenario.path.empty() ? std::string("none") : context.scenario.path) + '\n';
    if (!context.scenario.path.empty()) {
        out += "scenario-fnv1a64 " + hex16(fnv1a64(context.scenario.text)) + '\n';
    }
    if (!context.layout.empty()) {
        out += "layout " + context.layout + '\n';
    }
    if (!context.map.path.empty()) {
        write_block(out, "map-text", context.map.text);
    }
    if (!context.scenario.path.empty()) {
        write_block(out, "scenario-text", context.scenario.text);
    }
    if (const std::string objectives = write_objectives(sim); !objectives.empty()) {
        write_block(out, "objectives", objectives); // G189
    }
    write_block(out, "state", describe_state(sim));
    std::string input;
    if (context.input != nullptr) {
        for (const InputSample& sample : context.input->samples()) {
            input += input_line(sample);
        }
    }
    write_block(out, "input", input);
    if (context.script_versions != nullptr && !context.script_versions->empty()) {
        std::string versions;
        for (const ScriptVersion& version : *context.script_versions) {
            versions += "version " + std::to_string(version.tick) + ' '
                        + std::to_string(version.text.size());
            if (version.people.has_value()) {
                versions += ' ' + std::string(kPeoples.at(*version.people)) + ' ' + version.state;
            }
            versions += '\n' + version.text + '\n';
        }
        write_block(out, "script-versions", versions);
    }
    if (context.managed != nullptr) {
        std::string managers = "mission " + std::to_string(context.managed->settings.size()) + '\n'
                               + context.managed->settings + '\n';
        for (const StatePlan& state : context.managed->states) {
            managers += "state " + state.name + ' ' + std::to_string(state.text.size()) + '\n'
                        + state.text + '\n';
        }
        write_block(out, "managers", managers);
    }
    write_block(out, "commands", sim::to_text(sim::Replay{sim.seed(), sim.command_log()}));
    return out;
}

namespace {

/// Takes `bytes` bytes and the newline after them from `body` at `at`; false when they are not
/// there.
bool take_text(std::string_view body, std::size_t& at, std::size_t bytes, std::string& out) {
    if (bytes >= body.size() - at || body[at + bytes] != '\n') {
        return false;
    }
    out = std::string(body.substr(at, bytes));
    at += bytes + 1;
    return true;
}

/// The words of `line`, split at single spaces: an empty one is a word that is not there.
std::vector<std::string_view> words_of(std::string_view line) {
    std::vector<std::string_view> words;
    for (std::size_t from = 0; from <= line.size();) {
        const std::size_t to = std::min(line.find(' ', from), line.size());
        words.push_back(line.substr(from, to - from));
        from = to + 1;
    }
    return words;
}

/// The `script-versions` body: `version <tick> <bytes>`, and G176 for a manager's ` <side> <state>`
/// after them, a newline, exactly that many bytes, a newline -- repeated. Never reads out of
/// bounds; ticks must not decrease and stay within `kMaxDumpTick`.
bool parse_script_versions(std::string_view body, std::vector<ScriptVersion>& out,
                           std::string& reason) {
    std::size_t at = 0;
    sim::Tick last = 0;
    while (at < body.size()) {
        const std::size_t nl = body.find('\n', at);
        if (nl == std::string_view::npos) {
            reason = "a version line has no end";
            return false;
        }
        const std::string_view head = body.substr(at, nl - at);
        const std::vector<std::string_view> words = words_of(head);
        if (words.front() != "version" || (words.size() != 3 && words.size() != 5)) {
            reason = "expected 'version <tick> <bytes>', and a side and a state or neither";
            return false;
        }
        ScriptVersion version;
        std::size_t bytes = 0;
        if (!parse_number(words.at(1), version.tick) || !parse_number(words.at(2), bytes)
            || version.tick > kMaxDumpTick || version.tick < last) {
            reason = "bad tick or byte count in '" + std::string(head) + "'";
            return false;
        }
        if (words.size() == 5) {
            const auto* const people = std::find(kPeoples.begin(), kPeoples.end(), words.at(3));
            if (people == kPeoples.end() || !is_state_name(words.at(4))) {
                reason = "no side or no state's name in '" + std::string(head) + "'";
                return false;
            }
            version.people = static_cast<std::size_t>(people - kPeoples.begin());
            version.state = std::string(words.at(4));
        }
        at = nl + 1;
        if (!take_text(body, at, bytes, version.text)) {
            reason = "a version's bytes run past the block";
            return false;
        }
        last = version.tick;
        out.push_back(std::move(version));
    }
    return true;
}

/// G176: the `managers` body: `mission <bytes>` and the settings, then `state <name> <bytes>` and
/// its plan for each state, every text followed by a newline.
bool parse_managers(std::string_view body, ManagedMission& out, std::string& reason) {
    std::size_t at = 0;
    while (at < body.size()) {
        const std::size_t nl = body.find('\n', at);
        const std::string_view head = body.substr(at, nl == std::string_view::npos ? nl : nl - at);
        const std::vector<std::string_view> words = words_of(head);
        const bool settings = at == 0;
        std::size_t bytes = 0;
        if (nl == std::string_view::npos || words.size() != (settings ? 2U : 3U)
            || words.front() != (settings ? "mission" : "state")
            || !parse_number(words.back(), bytes)) {
            reason = std::string("expected ")
                     + (settings ? "'mission <bytes>'" : "'state <name> <bytes>'") + ", got '"
                     + std::string(head) + "'";
            return false;
        }
        at = nl + 1;
        std::string& text
            = settings ? out.settings
                       : out.states.emplace_back(StatePlan{std::string(words.at(1)), {}}).text;
        if (!take_text(body, at, bytes, text)) {
            reason = "the bytes of '" + std::string(head) + "' run past the block";
            return false;
        }
    }
    reason = read_managed(out);
    return reason.empty();
}

/// G176: why the versions are not those of the sides' managers, or empty. A file's version and a
/// manager's never stand in one battle: that is two hands on one plan.
std::string versions_refusal(const Dump& dump) {
    const bool managed = !dump.managed.settings.empty();
    for (const ScriptVersion& version : dump.script_versions) {
        const std::string tick = "the version at tick " + std::to_string(version.tick);
        if (version.people.has_value() != managed) {
            return tick
                   + (managed ? " says no side, and there is a managers block"
                              : " is a side's, and there is no managers block");
        }
        if (!managed) {
            continue;
        }
        if (!dump.managed.doctrines.at(*version.people).has_value()
            || dump.managed.state(version.state) == nullptr) {
            return tick + " goes to " + version.state + ", which is no state of the "
                   + std::string(kPeoples.at(*version.people)) + " side's";
        }
        if (!dump.watch && *version.people == (dump.alien ? 1U : 0U)) {
            return tick + " is the " + std::string(kPeoples.at(*version.people))
                   + " side's, which is driven: it has no manager";
        }
    }
    return {};
}
} // namespace

std::optional<Dump> parse_dump(std::string_view text, std::string* error) {
    Dump dump;
    std::size_t pos = 0;
    std::size_t line_no = 0;
    const auto next_line = [&](std::string_view& line) {
        if (pos >= text.size()) {
            return false;
        }
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = nl == std::string_view::npos ? text.size() : nl;
        line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        pos = nl == std::string_view::npos ? text.size() : nl + 1;
        ++line_no;
        return true;
    };

    std::string_view line;
    if (!next_line(line) || line != kDumpHeader) {
        return refuse(error, 1, "not a dump: line 1 must be '" + std::string(kDumpHeader) + "'");
    }
    bool have_tick = false;
    bool have_seed = false;
    bool have_hash = false;
    bool have_state = false;
    bool have_commands = false;
    bool have_map_text = false;
    bool have_scenario_text = false;
    std::optional<std::uint64_t> map_fnv;
    std::optional<std::uint64_t> scenario_fnv;
    std::string_view commands_text;
    while (next_line(line)) {
        std::string_view rest;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        if (after(line, "begin ", rest)) {
            const std::size_t space = rest.find(' ');
            if (space == std::string_view::npos) {
                return refuse(error, line_no, "a block needs a name and a byte count");
            }
            const std::string_view name = rest.substr(0, space);
            std::size_t bytes = 0;
            if (!parse_number(rest.substr(space + 1), bytes) || bytes > text.size() - pos) {
                return refuse(error, line_no,
                              "block '" + std::string(name)
                                  + "' has a byte count past the end of the file");
            }
            const std::string_view body = text.substr(pos, bytes);
            line_no += static_cast<std::size_t>(std::count(body.begin(), body.end(), '\n'));
            pos += bytes;
            if (pos >= text.size() || text[pos] != '\n') {
                return refuse(error, line_no,
                              "block '" + std::string(name)
                                  + "' does not end where its count says");
            }
            ++pos;
            std::string_view closing;
            if (!next_line(closing) || closing != "end " + std::string(name)) {
                return refuse(error, line_no,
                              "block '" + std::string(name) + "' has no 'end " + std::string(name)
                                  + "'");
            }
            if (name == "map-text") {
                dump.map.text = std::string(body);
                have_map_text = true;
            } else if (name == "scenario-text") {
                dump.scenario.text = std::string(body);
                have_scenario_text = true;
            } else if (name == "state") {
                dump.state = std::string(body);
                have_state = true;
            } else if (name == "input") {
                dump.input = std::string(body);
            } else if (name == "script-versions") {
                std::string reason;
                if (!parse_script_versions(body, dump.script_versions, reason)) {
                    return refuse(error, line_no, "the script-versions block: " + reason);
                }
            } else if (name == "managers") {
                std::string reason;
                if (!dump.managed.settings.empty()) {
                    return refuse(error, line_no, "there are two managers blocks");
                }
                if (!parse_managers(body, dump.managed, reason)) {
                    return refuse(error, line_no, "the managers block: " + reason);
                }
            } else if (name == "objectives") {
                if (!dump.objectives.empty()) {
                    return refuse(error, line_no, "there are two objectives blocks");
                }
                if (const std::string reason = parse_objectives(body, dump.objectives);
                    !reason.empty()) {
                    return refuse(error, line_no, "the objectives block: " + reason);
                }
            } else if (name == "commands") {
                commands_text = body;
                have_commands = true;
            } else {
                return refuse(error, line_no, "unknown block '" + std::string(name) + "'");
            }
            continue;
        }
        const std::size_t space = line.find(' ');
        if (space == std::string_view::npos) {
            return refuse(error, line_no, "a header line is '<key> <value>'");
        }
        const std::string_view key = line.substr(0, space);
        const std::string_view value = line.substr(space + 1);
        bool ok = true;
        if (key == "tick") {
            ok = parse_number(value, dump.tick) && dump.tick <= kMaxDumpTick;
            have_tick = ok;
        } else if (key == "seed") {
            ok = parse_number(value, dump.seed);
            have_seed = ok;
        } else if (key == "hash") {
            ok = parse_number(value, dump.hash);
            have_hash = ok;
        } else if (key == "frame") {
            ok = parse_number(value, dump.frame);
        } else if (key == "driven") {
            ok = parse_number(value, dump.driven.value);
        } else if (key == "alien") {
            ok = value == "0" || value == "1";
            dump.alien = value == "1";
        } else if (key == "watch") {
            ok = value == "0" || value == "1";
            dump.watch = value == "1";
        } else if (key == "fog") {
            ok = value == "0" || value == "1";
            dump.fog = value == "1";
        } else if (key == "day-time") {
            double parsed = -1.0;
            const auto read = std::from_chars(value.data(), value.data() + value.size(), parsed);
            ok = read.ec == std::errc{} && read.ptr == value.data() + value.size() && parsed >= 0.0
                 && parsed < 1.0;
            dump.day_time = static_cast<float>(parsed);
        } else if (key == "version") {
            dump.version = std::string(value);
        } else if (key == "build") {
            dump.build = std::string(value);
        } else if (key == "map-size") {
            const std::size_t cross = value.find('x');
            ok = cross != std::string_view::npos
                 && parse_number(value.substr(0, cross), dump.map_width)
                 && parse_number(value.substr(cross + 1), dump.map_height)
                 && dump.map_width >= kMapMinSide && dump.map_width <= kMapMaxSide
                 && dump.map_height >= kMapMinSide && dump.map_height <= kMapMaxSide;
        } else if (key == "map") {
            dump.map.path = value == "none" ? std::string() : std::string(value);
        } else if (key == "scenario") {
            dump.scenario.path = value == "none" ? std::string() : std::string(value);
        } else if (key == "layout") {
            dump.layout = std::string(value);
            ok = !dump.layout.empty();
        } else if (key == "map-fnv1a64" || key == "scenario-fnv1a64") {
            std::uint64_t fnv = 0;
            ok = parse_hex(value, fnv);
            (key == "map-fnv1a64" ? map_fnv : scenario_fnv) = fnv;
        } else {
            return refuse(error, line_no, "unknown key '" + std::string(key) + "'");
        }
        if (!ok) {
            return refuse(error, line_no, "bad value for '" + std::string(key) + "'");
        }
    }
    if (!have_tick || !have_seed || !have_hash) {
        return refuse(error, line_no, "a dump needs 'tick', 'seed' and 'hash'");
    }
    if (!have_state || !have_commands) {
        return refuse(error, line_no, "a dump needs a 'state' and a 'commands' block");
    }
    // The map and the composition are checked against the header's hashes: a dump whose map was
    // edited by hand would replay a different battle, and say nothing of why.
    const auto check
        = [&](const DumpSource& source, bool have_text, const std::optional<std::uint64_t>& fnv,
              std::string_view what) -> std::optional<std::string> {
        if (source.path.empty()) {
            return std::nullopt;
        }
        if (!have_text || !fnv.has_value()) {
            return std::string(what) + " names a file but the dump has no " + std::string(what)
                   + "-text or " + std::string(what) + "-fnv1a64";
        }
        if (fnv1a64(source.text) != *fnv) {
            return std::string(what) + "-fnv1a64 is " + hex16(*fnv) + " but the "
                   + std::string(what) + "-text hashes to " + hex16(fnv1a64(source.text))
                   + ": the embedded file was changed";
        }
        return std::nullopt;
    };
    if (auto problem = check(dump.map, have_map_text, map_fnv, "map")) {
        return refuse(error, line_no, *problem);
    }
    if (auto problem = check(dump.scenario, have_scenario_text, scenario_fnv, "scenario")) {
        return refuse(error, line_no, *problem);
    }
    std::string reason;
    std::optional<sim::Replay> commands = sim::parse(commands_text, &reason);
    if (!commands.has_value()) {
        return refuse(error, line_no, "the commands block is not a replay: " + reason);
    }
    if (commands->seed != dump.seed) {
        return refuse(error, line_no,
                      "the commands block names seed " + std::to_string(commands->seed)
                          + ", the dump " + std::to_string(dump.seed));
    }
    dump.commands = std::move(*commands);
    if (dump.watch && dump.alien) {
        return refuse(error, line_no, "a watch has no alien chair: nobody drives");
    }
    if (const std::string why = versions_refusal(dump); !why.empty()) {
        return refuse(error, line_no, "the script-versions block: " + why);
    }
    return dump;
}

namespace {
/// Which script is live, as the battle chose it: G97 the driven side's opposite, and its wave units
/// spawn from it; G121 `[script]`'s "enemy" resolves here; G176 a watch has both. The refusal, or
/// empty.
std::string choose_live(sim::ScenarioData& data, const Dump& dump) {
    if (!dump.watch) {
        return sim::choose_script(data, dump.alien);
    }
    std::string refusal = sim::watch_refusal(data);
    if (refusal.empty()) {
        sim::choose_watch_scripts(data);
    }
    return refusal;
}
} // namespace

DumpReplay replay_dump(const Dump& dump, const sim::TraceSink& trace, sim::UnitId only,
                       sim::Tick from, sim::Tick extra_ticks, const ReplayWatch& watch) {
    DumpReplay result;
    sim::ScenarioData data = sim::default_data();
    if (!dump.scenario.path.empty()) {
        ScenarioParse parsed = load_scenario_data(dump.scenario.text);
        if (!parsed.ok) {
            result.error = "the dump's scenario does not read: " + parsed.error;
            return result;
        }
        data = std::move(parsed.data);
    }
    if (!dump.commands.commands.empty() && dump.commands.commands.back().tick > dump.tick) {
        result.error = "the command log runs past the dump's tick (" + std::to_string(dump.tick)
                       + "): its last command is at "
                       + std::to_string(dump.commands.commands.back().tick);
        return result;
    }
    // The map's ground for exactly as long as the battle runs, as `run_game_cli`'s battle does.
    std::optional<world::ScopedGround> ground;
    if (!dump.map.path.empty()) {
        const MapParse map = parse_map(dump.map.text);
        if (!map.ok) {
            result.error = "the dump's map does not read: " + map.error;
            return result;
        }
        if (dump.map_width != 0
            && (dump.map_width != map.map.width || dump.map_height != map.map.height)) {
            result.error = "the dump's header says a " + std::to_string(dump.map_width) + 'x'
                           + std::to_string(dump.map_height) + " world, its map is "
                           + std::to_string(map.map.width) + 'x' + std::to_string(map.map.height);
            return result;
        }
        ground.emplace(map_ground(map.map));
        data = map_scenario_data(map.map, std::move(data));
    }
    if (std::string refusal = choose_live(data, dump); !refusal.empty()) {
        result.error = "the dump's scenario: " + std::move(refusal);
        return result;
    }
    data.sight = dump.fog.value_or(false); // G116: the mode it played; none said: before G116
    if (!dump.objectives.empty()) {
        data.objectives = sim::with_built_in(dump.objectives); // G189
    }
    sim::Sim battle = sim::Sim::create(sim::skirmish(dump.seed, data));
    if (trace) {
        battle.trace(trace, only, from);
    }
    if (watch.opened) {
        watch.opened(data, battle);
    }
    // Each command was taken on the tick it is stamped with and applied by the step after it, so
    // it is enqueued before that step; the ones stamped with the dump's own tick were still
    // pending when the key was pressed, and are enqueued after the last step, unstepped.
    const std::vector<sim::Command>& commands = dump.commands.commands;
    std::size_t next = 0;
    for (sim::Tick t = 0; t <= dump.tick; ++t) {
        while (next < commands.size() && commands[next].tick <= t) {
            battle.enqueue(commands[next].order);
            ++next;
        }
        if (t < dump.tick) {
            if (watch.before_step) {
                watch.before_step(battle);
            }
            battle.step();
            if (watch.after_step) {
                watch.after_step(battle);
            }
        }
    }
    for (sim::Tick t = 0; t < extra_ticks; ++t) {
        battle.step();
    }
    result.ok = true;
    result.tick = battle.tick();
    result.hash = battle.state_hash();
    result.state = describe_state(battle);
    if (watch.finished) {
        watch.finished(battle);
    }
    return result;
}

DumpReplay rederive_dump(const Dump& dump) {
    DumpReplay result;
    sim::ScenarioData data = sim::default_data();
    if (!dump.scenario.path.empty()) {
        ScenarioParse parsed = load_scenario_data(dump.scenario.text);
        if (!parsed.ok) {
            result.error = "the dump's scenario does not read: " + parsed.error;
            return result;
        }
        data = std::move(parsed.data);
    }
    std::optional<world::ScopedGround> ground;
    if (!dump.map.path.empty()) {
        const MapParse map = parse_map(dump.map.text);
        if (!map.ok) {
            result.error = "the dump's map does not read: " + map.error;
            return result;
        }
        ground.emplace(map_ground(map.map));
        data = map_scenario_data(map.map, std::move(data));
    }
    if (std::string refusal = choose_live(data, dump); !refusal.empty()) {
        result.error = "the dump's scenario: " + std::move(refusal);
        return result;
    }
    data.sight = dump.fog.value_or(false); // G116: the mode it played; none said: before G116
    if (!dump.objectives.empty()) {
        data.objectives = sim::with_built_in(dump.objectives); // G189
    }
    sim::Sim battle = sim::Sim::create(sim::skirmish(dump.seed, data));
    ThinkingAlong sides(dump);
    if (const std::string refusal = sides.open(data, battle); !refusal.empty()) {
        result.error = "the dump's scenario: " + refusal;
        return result;
    }
    const std::vector<sim::Command>& commands = dump.commands.commands;
    std::size_t next_command = 0;
    std::vector<sim::Order> orders;
    for (sim::Tick t = 0; t <= dump.tick; ++t) {
        while (next_command < commands.size() && commands[next_command].tick <= t) {
            const sim::UnitId unit = commands[next_command].order.unit;
            const auto found = std::find_if(battle.units().begin(), battle.units().end(),
                                            [&](const sim::Unit& u) { return u.id == unit; });
            if (found == battle.units().end() || !sides.scripted(found->side)) {
                battle.enqueue(commands[next_command].order);
            }
            ++next_command;
        }
        if (t == dump.tick) {
            break;
        }
        orders.clear();
        const std::vector<ThinkingAlong::Difference> differences = sides.think(battle, orders);
        if (!differences.empty()) {
            const ThinkingAlong::Difference& first = differences.front();
            result.error = first.version == 0
                               ? "at tick " + std::to_string(first.tick) + " " + first.why
                               : "script version " + std::to_string(first.version) + " at tick "
                                     + std::to_string(first.tick) + " does not apply: " + first.why;
            return result;
        }
        for (const sim::Order& order : orders) {
            battle.enqueue(order);
        }
        battle.step();
    }
    result.ok = true;
    result.tick = battle.tick();
    result.hash = battle.state_hash();
    result.state = describe_state(battle);
    return result;
}

std::string first_difference(std::string_view expected, std::string_view actual) {
    std::size_t line = 1;
    std::size_t a = 0;
    std::size_t b = 0;
    while (a < expected.size() || b < actual.size()) {
        const std::size_t a_end = std::min(expected.find('\n', a), expected.size());
        const std::size_t b_end = std::min(actual.find('\n', b), actual.size());
        const std::string_view x = a < expected.size() ? expected.substr(a, a_end - a) : "";
        const std::string_view y = b < actual.size() ? actual.substr(b, b_end - b) : "";
        if (x != y || (a < expected.size()) != (b < actual.size())) {
            return "line " + std::to_string(line) + ": dump says '" + std::string(x)
                   + "' | replay says '" + std::string(y) + "'";
        }
        a = a_end + 1;
        b = b_end + 1;
        ++line;
    }
    return {};
}

std::filesystem::path next_dump_path(const std::filesystem::path& dir, std::uint64_t seed,
                                     sim::Tick tick) {
    const std::string stem
        = "protekt-dump-seed" + std::to_string(seed) + "-tick" + std::to_string(tick);
    std::filesystem::path path = dir / (stem + ".txt");
    std::error_code ignored;
    for (int n = 2; std::filesystem::exists(path, ignored); ++n) {
        path = dir / (stem + "-" + std::to_string(n) + ".txt");
    }
    return path;
}

bool read_file(const std::filesystem::path& path, std::string& text) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

} // namespace protekt::app

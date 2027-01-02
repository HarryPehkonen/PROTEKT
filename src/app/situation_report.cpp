#include "protekt/app/situation_report.hpp"

#include <array>
#include <cstddef>
#include <fstream>
#include <ostream>
#include <string>
#include <system_error>
#include <utility>

#include "protekt/game/cap_notice.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::app {

namespace {

void line(std::string& out, const std::string& text) {
    out += text;
    out += '\n';
}

std::string num(long long value) { return std::to_string(value); }

const char* flag(bool value) { return value ? "1" : "0"; }

std::string unit_text(const char* tag, const sim::UnitView& unit) {
    return std::string(tag) + ' ' + num(unit.id.value) + ' ' + sim::to_string(unit.kind) + ' '
           + num(unit.x) + ' ' + num(unit.y) + " hp " + num(unit.hp);
}

/// G171: the enemies this side KNOWS, as it knows them (`sim::known_enemies`, with the ticks).
/// `enemy` is every living one, so a row is written only on the word of its sighting.
void contact_lines(std::string& out, const sim::Observation& observation) {
    for (std::size_t i = 0; i < observation.enemy.size(); ++i) {
        sim::Sighting sighting{sim::Sight::Seen, observation.tick};
        if (observation.fog) {
            sighting = observation.sightings.at(i);
        }
        if (sighting.sight == sim::Sight::Unseen) {
            continue;
        }
        const bool seen = sighting.sight == sim::Sight::Seen;
        const sim::UnitView& unit = seen ? observation.enemy.at(i) : observation.remembered.at(i);
        line(out, unit_text("contact", unit) + " seen " + num(sighting.last_seen) + " stale "
                      + num(sighting.last_seen + sim::kSightMemoryTicks) + " state "
                      + (seen ? "seen" : "stale"));
    }
}

} // namespace

std::string situation_report(const sim::Observation& observation,
                             const ai::ScriptedCommander& commander, int width, int height,
                             sim::Side side, const SituationRules& rules) {
    const std::string who = side == sim::Side::Enemy ? "enemy" : "player";
    const ai::ScriptedCommander::Plan plan = commander.plan(observation);
    std::string out;
    out.reserve(256 + 40 * (observation.own.size() + observation.enemy.size()));
    line(out, "protekt-situation 2");
    line(out, "# what the " + who
                  + " commander knows and plans. One fact per line; '#' lines are notes.");
    line(out, "tick " + num(observation.tick));
    line(out, "side " + who);
    line(out, "map " + num(width) + ' ' + num(height));
    // G132: how full the side is against the one cap, so a manager sees the ceiling without
    // reading code. (Not `own units:` -- a line that opens `own` is a unit row to every reader.)
    // G147: counted as the cap counts, so it is fewer than the `own` rows below by the buildings.
    const int units = sim::own_unit_count(observation);
    line(out, "units " + num(units) + " / " + num(sim::kMaxSideUnits));
    // G146: a build this side WANTS and the cap refuses, in the very words the player's own line
    // uses (`unit_cap_message`). A note, so no parser sees a new fact.
    if (sim::at_unit_cap(units) && !plan.economy.build.empty()) {
        line(out, "# " + game::unit_cap_message());
    }
    line(out, "scrap " + num(observation.ore) + " capacity " + num(observation.capacity));

    std::size_t sent = 0;
    for (const auto& wave : plan.waves) {
        sent += wave.sent ? 1 : 0;
    }
    const char* phase = "unscripted";
    if (plan.scripted) {
        phase = sent == 0 ? "holding" : (sent == plan.waves.size() ? "spent" : "attacking");
    }
    line(out, std::string("phase ") + phase);

    for (const sim::ScriptPoint& point : plan.points) {
        line(out, "point " + point.name + ' ' + num(point.x) + ' ' + num(point.y));
    }
    line(out, "pools infinite");
    for (const sim::Pool& pool : observation.pools) {
        line(out, "pool " + num(pool.tile_x) + ' ' + num(pool.tile_y));
    }
    line(out, "litter " + num(static_cast<long long>(observation.scrap.size())));
    line(out, "event hits_taken " + num(observation.hits_taken));
    line(out, "event built " + num(observation.tally.built));
    line(out, "event destroyed " + num(observation.tally.destroyed));
    line(out, "event base_hits " + num(observation.tally.base_hits));

    const ai::Situations now = ai::situations(observation, commander, rules.thresholds, rules.base);
    for (const sim::FactRow& situation : sim::kSituations) {
        line(out,
             "situation " + std::string(situation.name) + ' ' + flag(now.holds(situation.when)));
    }

    line(out, "economy deploy " + (plan.economy.deploy.empty() ? "none" : plan.economy.deploy));
    line(out, std::string("economy mine ") + flag(plan.economy.mine));
    std::string build = "economy build";
    for (const sim::UnitKind kind : plan.economy.build) {
        build += std::string(" ") + sim::to_string(kind);
    }
    line(out, plan.economy.build.empty() ? build + " none" : build);
    line(out, "economy deploy_tries " + num(plan.deploy_tries) + " gave_up "
                  + flag(plan.deploy_gave_up));
    for (const auto& minimum : plan.maintain) {
        line(out, std::string("maintain ") + sim::mounted_name(minimum.kind, minimum.weapon)
                      + " have " + num(minimum.have) + " want " + num(minimum.want));
    }

    for (std::size_t i = 0; i < plan.waves.size(); ++i) {
        const auto& wave = plan.waves[i];
        // G170: only a wave that has them says `who` and `why`. The name is still last but for a
        // `why`, whose quote no name can hold.
        line(out, "wave " + num(static_cast<long long>(i)) + " due "
                      + (wave.due.has_value() ? num(*wave.due) : std::string("unknown")) + " sent "
                      + flag(wave.sent) + " built " + flag(wave.built) + " units "
                      + num(static_cast<long long>(wave.units)) + " to " + wave.to + " after "
                      + (wave.after.empty() ? std::string("-") : wave.after)
                      + (wave.who.empty() ? "" : " who " + wave.who) + " name " + wave.name
                      + (wave.why.empty() ? "" : " why \"" + wave.why + "\""));
    }

    for (const auto& hold :
         plan.holds) { // G84: no hold, no line -- a script without one reads as before
        line(out, "hold at " + hold.at + " slots " + num(static_cast<long long>(hold.slots))
                      + " filled " + num(static_cast<long long>(hold.filled)) + " active "
                      + flag(hold.active) + " from " + (hold.from.empty() ? "-" : hold.from));
    }

    for (const auto& group : plan.groups) {
        std::string units;
        for (const sim::UnitId id : group.units) {
            units += ' ' + num(id.value);
        }
        line(out, "group slots " + num(static_cast<long long>(group.slots)) + " filled "
                      + num(static_cast<long long>(group.units.size())) + " state "
                      + (group.out ? "out" : "home") + " units" + (units.empty() ? " none" : units)
                      + " name " + group.name);
    }
    line(out, "reserve " + num(static_cast<long long>(plan.reserve)));

    // G136: ONE NAME FOR ONE THING. An asset is counted under its plain kind (`asset_kind`, read
    // from the deploy table the sim's own transition reads), its deployed form beside it. Kinds in
    // enum order, none that the side lacks. The per-unit rows below are unchanged.
    std::array<int, sim::kUnitKindCount> held{};
    std::array<int, sim::kUnitKindCount> deployed{};
    for (const sim::UnitView& unit : observation.own) {
        const auto at = static_cast<std::size_t>(sim::asset_kind(unit.kind));
        if (at < held.size()) {
            ++held.at(at);
            deployed.at(at) += sim::is_deployed_form(unit.kind) ? 1 : 0;
        }
    }
    for (std::size_t at = 0; at < held.size(); ++at) {
        if (held.at(at) != 0) {
            line(out, std::string("own-count ") + sim::to_string(static_cast<sim::UnitKind>(at))
                          + ' ' + num(held.at(at)) + " deployed " + num(deployed.at(at)));
        }
    }
    for (const sim::UnitView& unit : observation.own) {
        line(out,
             unit_text("own", unit) + " idle " + flag(unit.idle) + " queued " + num(unit.queued));
    }
    contact_lines(out, observation);
    line(out, "# left out: the other side's bank and queues; every order, heading and speed; "
              "the seed; where each piece of litter lies.");
    line(out, "end");
    return out;
}

bool write_situation_report(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::path partial = path;
    partial += ".part";
    {
        std::ofstream file(partial, std::ios::binary | std::ios::trunc);
        file << text;
        if (!file) {
            return false;
        }
    }
    std::error_code error;
    std::filesystem::rename(partial, path, error);
    return !error;
}

SituationWriter::SituationWriter(std::filesystem::path path, sim::Side side, int width, int height,
                                 const SituationRules& rules, std::ostream& err)
    : path_(std::move(path)), side_(side), width_(width), height_(height), rules_(rules),
      err_(&err) {}

void SituationWriter::update(const sim::Observation& observation,
                             const ai::ScriptedCommander& commander) {
    if (observation.tick < next_) {
        return;
    }
    next_ = observation.tick + kSituationPeriodTicks;
    if (!write_situation_report(
            path_, situation_report(observation, commander, width_, height_, side_, rules_))
        && !warned_) {
        warned_ = true;
        *err_ << "protekt-game: cannot write situation report '" << path_.string() << "'\n";
    }
}

} // namespace protekt::app

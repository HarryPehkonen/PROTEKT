#include "protekt/sim/trace.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>

#include "protekt/sim/observer.hpp"
#include "protekt/world/world.hpp"

namespace protekt::sim {

namespace {

/// Q16.16 raw to tiles, four decimals, truncated towards zero, integer arithmetic only.
void put_tiles(std::string& out, std::int64_t raw) {
    if (raw < 0) {
        out += '-';
        raw = -raw;
    }
    const std::int64_t scaled = raw * 10000 / Fixed::kOne;
    out += std::to_string(scaled / 10000);
    out += '.';
    const std::string frac = std::to_string(scaled % 10000);
    out.append(4 - frac.size(), '0');
    out += frac;
}

void put_pair(std::string& out, std::int64_t a, std::int64_t b) {
    put_tiles(out, a);
    out += ',';
    put_tiles(out, b);
}

void put_tile(std::string& out, std::int64_t x, std::int64_t y) {
    out += std::to_string(x);
    out += ',';
    out += std::to_string(y);
}

/// The four corner heights of a tile: `a,b/c,d` is (x, y), (x+1, y) over (x, y+1), (x+1, y+1).
void put_heights(std::string& out, std::uint64_t seed, int tile_x, int tile_y) {
    const auto corner = [&](int dx, int dy) {
        return std::to_string(world::sample(seed, tile_x + dx, tile_y + dy).height);
    };
    out += corner(0, 0) + ',' + corner(1, 0) + '/' + corner(0, 1) + ',' + corner(1, 1);
}

void put_refusal(std::string& out, const StepRefusal& refusal, std::uint64_t seed) {
    out += to_string(refusal.stage);
    out += ':';
    out += to_string(refusal.why);
    out += '@';
    put_tile(out, refusal.tile_x, refusal.tile_y);
    out += '(';
    put_pair(out, refusal.dx, refusal.dy);
    out += ')';
    if (refusal.why == Refusal::Drivable) {
        out += " h=";
        put_heights(out, seed, refusal.tile_x, refusal.tile_y);
    }
}

} // namespace

const char* to_string(Refusal why) noexcept {
    switch (why) {
    case Refusal::None:
        return "none";
    case Refusal::Impassable:
        return "impassable";
    case Refusal::Drivable:
        return "drivable";
    }
    return "unknown";
}

const char* to_string(StepStage stage) noexcept {
    switch (stage) {
    case StepStage::Wanted:
        return "want";
    case StepStage::SlideX:
        return "slide_x";
    case StepStage::SlideY:
        return "slide_y";
    case StepStage::Detour:
        return "detour";
    case StepStage::DetourWanted:
        return "detour_want";
    case StepStage::Escape:
        return "escape";
    }
    return "unknown";
}

const char* to_string(FriendWay way) noexcept {
    switch (way) {
    case FriendWay::None:
        return "none";
    case FriendWay::Round:
        return "round";
    case FriendWay::Waited:
        return "waited";
    case FriendWay::Shoved:
        return "shoved";
    }
    return "unknown";
}

const char* to_string(GoalShove shove) noexcept {
    switch (shove) {
    case GoalShove::None:
        return "none";
    case GoalShove::Shoved:
        return "shoved";
    case GoalShove::Refused:
        return "shove refused";
    }
    return "unknown";
}

const char* to_string(RouteFailure failure) noexcept {
    switch (failure) {
    case RouteFailure::None:
        return "none";
    case RouteFailure::NoRoute:
        return "no_route";
    case RouteFailure::NoProgress:
        return "no_progress";
    case RouteFailure::Budget:
        return "budget";
    }
    return "unknown";
}

std::string trace_line(const UnitTick& tick, std::uint64_t seed) {
    const Unit& unit = tick.unit;
    const Route& route = unit.route;
    std::string out;
    out.reserve(320);
    out += "t=" + std::to_string(tick.tick);
    out += " u=" + std::to_string(unit.id.value) + ' ' + to_string(unit.kind);
    out += std::string(" stance=") + to_string(unit.stance);
    out += " pos=";
    put_pair(out, unit.x.raw, unit.y.raw);
    out += " tile=";
    put_tile(out, unit.x.floor_int(), unit.y.floor_int());
    out += " v=";
    put_pair(out, unit.vx.raw, unit.vy.raw);
    out += " moved=";
    put_pair(out, tick.moved_x, tick.moved_y);
    out += " drift=";
    put_pair(out, static_cast<std::int64_t>(tick.moved_x) - unit.vx.raw,
             static_cast<std::int64_t>(tick.moved_y) - unit.vy.raw);
    out += " under=";
    put_heights(out, seed, unit.x.floor_int(), unit.y.floor_int());
    out += " route=" + std::to_string(route.next) + '/' + std::to_string(route.count);
    out += " wp=";
    if (route.following()) {
        put_tile(out, route.points.at(route.next).x, route.points.at(route.next).y);
    } else {
        out += '-';
    }
    out += " from=";
    put_tile(out, route.from.x, route.from.y);
    out += " goal=";
    if (route.has_goal) {
        put_tile(out, route.goal.x, route.goal.y);
    } else {
        out += '-';
    }
    out += tick.leg < 0 ? " leg=-" : (tick.leg == 0 ? " leg=shut" : " leg=open");
    out += " age=" + std::to_string(route.age);
    out += " stall=" + std::to_string(route.stall_ticks);
    out += " strays=" + std::to_string(route.strays);
    if (route.stall_replans != 0) {
        out += " stall_replans=" + std::to_string(route.stall_replans);
    }
    out += std::string(" fail=") + to_string(route.failure);
    out += tick.replanned ? " replan=1" : " replan=0";
    out += " shunned=" + std::to_string(unit.shunned_count);
    out += " beats=" + std::to_string(unit.fetch_beats);
    out += " order=";
    put_pair(out, unit.guard_x.raw, unit.guard_y.raw);
    out += " target=" + std::to_string(unit.target.value);
    out += tick.mover_asked ? " mover=asked" : " mover=idle";
    out += " step=";
    out += tick.refusals.landed_valid ? to_string(tick.refusals.landed) : "none";
    out += " refused=[";
    bool first = true;
    for (std::size_t i = 0; i < tick.refusals.count; ++i) {
        out += first ? "" : "; ";
        first = false;
        put_refusal(out, tick.refusals.list.at(i), seed);
    }
    if (tick.refusals.friend_way != FriendWay::None) {
        out += first ? "" : "; ";
        out += "friend:" + std::to_string(tick.refusals.friend_id) + ':'
               + to_string(tick.refusals.friend_way);
    }
    if (tick.refusals.goal_shove != GoalShove::None) {
        out += first ? "" : "; ";
        out += "goal:" + std::to_string(tick.refusals.goal_friend) + ':'
               + to_string(tick.refusals.goal_shove);
    }
    if (tick.refusals.gave_up) {
        out += first ? "" : "; ";
        out += "gave_up:";
        out += tick.refusals.blocker != 0 ? "blocked_by:" + std::to_string(tick.refusals.blocker)
                                          : std::string("ground");
    }
    out += ']';
    return out;
}

std::string scavenge_note_line(const ScavengeNote& note) {
    const std::string pile
        = "(" + std::to_string(note.pile_x) + "," + std::to_string(note.pile_y) + ")";
    const std::string away = std::to_string(note.tenths) + " tenths of a tile";
    std::string facts
        = std::string("pile tile ") + (note.pile_standable ? "standable" : "NOT standable") + ", "
          + (note.holder.value != 0 ? "held by unit " + std::to_string(note.holder.value)
                                    : std::string("held by nobody"))
          + ", route " + (note.route_failed ? "failed" : "no failure noted");
    if (note.kind == ScavengeNote::Kind::Took) {
        return "scavenge unit " + std::to_string(note.unit.value)
               + " emergency reach: took the piece at " + pile + " from " + away + " (" + facts
               + ")";
    }
    return "scavenge unit " + std::to_string(note.unit.value) + " has tried for "
           + std::to_string(kScavengeTryTicks) + " ticks without a pickup at pile " + pile + ": "
           + away + " off, collect radius is 10 tenths, emergency reach is "
           + std::string(note.in_emergency_reach ? "in range" : "out of range") + " (" + facts
           + ")";
}

std::string deploy_note_line(const DeployNote& note) {
    const auto tile = [](std::uint16_t x, std::uint16_t y) {
        return "(" + std::to_string(x) + "," + std::to_string(y) + ")";
    };
    // G144: the drive's own endings. `blocked_*` is the spot, `at_*` where the turret stands.
    const std::string who
        = "unit " + std::to_string(note.unit.value) + " at tile " + tile(note.at_x, note.at_y);
    const std::string spot = tile(note.blocked_x, note.blocked_y);
    if (note.kind == DeployNote::Kind::Retry) {
        return "deploy retry " + std::to_string(std::max<int>(note.tries, 1)) + " of "
               + std::to_string(kDeployRetries) + ": " + who + " plans again for " + spot
               + ", the last drive ended " + to_string(note.why);
    }
    if (note.kind == DeployNote::Kind::Waits) {
        return "deploy waits: the spot " + spot + " is held by unit "
               + std::to_string(note.blocker.value) + ": " + who;
    }
    if (note.kind == DeployNote::Kind::GaveUp) {
        return "deploy refused: " + who + " could not reach " + spot + " (" + to_string(note.why)
               + ") after " + std::to_string(note.tries) + " retries in a row: the order ends";
    }
    if (note.kind == DeployNote::Kind::GroundGone) {
        const std::string why = note.blocker.value != 0
                                    ? "built over by unit " + std::to_string(note.blocker.value)
                                    : std::string(note.steep ? "a slope that holds no unit"
                                                             : "ground no unit may stand on");
        return "deploy refused: the spot " + spot + " is " + why + ": " + who + ": the order ends";
    }
    std::string line = "deploy refused: footprint blocked by ";
    line += note.blocker.value != 0 ? "unit " + std::to_string(note.blocker.value)
                                    : std::string("ground no unit may stand on");
    line += ": unit " + std::to_string(note.unit.value) + " at tile "
            + tile(note.blocked_x, note.blocked_y);
    if (note.kind == DeployNote::Kind::Moved) {
        line += ", goes to " + tile(note.new_x, note.new_y) + " instead";
    } else {
        line += ", no free footprint within " + std::to_string(kDeployReachTiles)
                + " tiles: the order ends";
    }
    return line;
}

std::string build_note_line(const BuildNote& note) {
    const auto tile = [](std::uint16_t x, std::uint16_t y) {
        return "(" + std::to_string(x) + "," + std::to_string(y) + ")";
    };
    std::string line = "build given up: unit " + std::to_string(note.unit.value)
                       + " cannot reach site " + std::to_string(note.site.value) + " at tile "
                       + tile(note.site_x, note.site_y) + ": ";
    line += note.blocked_known ? "could not enter tile " + tile(note.blocked_x, note.blocked_y)
                               : std::string("no tile was refused it");
    line += ", " + std::to_string(note.replans) + " replans spent, no nearer for "
            + std::to_string(note.no_progress)
            + " ticks: the order ends, the site stays to be cancelled";
    return line;
}

std::string stance_note_line(const StanceNote& note) {
    return "stance: turret " + std::to_string(note.unit.value) + " ignores "
           + (note.group ? "its group's" : "the side's") + " \""
           + std::string(posture_row(note.asked).name) + "\": a turret stands";
}

std::string repair_note_line(const RepairNote& note) {
    return "repair: truck " + std::to_string(note.truck.value) + " turns to face "
           + to_string(note.patient_kind) + " " + std::to_string(note.patient.value);
}

} // namespace protekt::sim

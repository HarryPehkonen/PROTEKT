#include "protekt/sim/scenario.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "protekt/rng.hpp"
#include "protekt/sim/fixed.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace protekt::sim {

namespace {

constexpr std::uint64_t kScenarioStream = 3; ///< world = 0, sim = 1, ai = 2 are taken elsewhere
/// Player base centres start in [kEdge, kEdge + kJitter), enemy ones in [kEnemyEdge, kEnemyEdge +
/// kJitter): the high quadrant, but close enough that a tank (which steers in a straight line, with
/// no pathfinding) has a fair chance of crossing the ground between the two before a crater stops
/// it.
constexpr int kEdge = 24;
constexpr int kEnemyEdge = 144;
constexpr int kJitter = 24;
constexpr int kBaseAttempts = 32; ///< enemy base candidates tried per seed

bool passable(std::uint64_t seed, int x, int y) {
    return x >= 0 && y >= 0 && x < kMapTiles && y < kMapTiles && !world::ground_solid(x, y)
           && terrain_speed_factor(world::sample(seed, x, y).terrain).raw != 0;
}

/// Whether a spawn already placed stands on the tile: a unit on its own tile, a building (its
/// spawn tile is its footprint's north-west corner, as `Sim::create` reads it) on any tile of its
/// footprint -- so nothing is placed inside a building.
/// A wheeled recycler standing where `Sim::create` stands a spawn on (`tile_x`, `tile_y`): the
/// tile's corner. Only its kind and position are read (`wheeled_recycler_solid_at`).
[[nodiscard]] Unit recycler_at(int tile_x, int tile_y) {
    Unit unit{};
    unit.kind = UnitKind::Recycler;
    unit.x = Fixed::from_int(tile_x);
    unit.y = Fixed::from_int(tile_y);
    return unit;
}

/// G26: a WHEELED recycler's body is solid (`wheeled_recycler_solid_at`), so nothing is placed
/// inside it either: a spawn already placed takes every tile of the body round it.
bool taken(const std::vector<Spawn>& spawns, int x, int y) {
    return std::any_of(spawns.begin(), spawns.end(), [x, y](const Spawn& s) {
        if (s.kind == UnitKind::Recycler) {
            return wheeled_recycler_solid_at(recycler_at(s.tile_x, s.tile_y), x, y);
        }
        return has_footprint(s.kind)
                   ? footprint_at(footprint_of(s.kind), s.tile_x, s.tile_y).covers(x, y)
                   : s.tile_x == x && s.tile_y == y;
    });
}

/// The wanted tile if free and passable, otherwise the first one found on growing square rings in
/// row-major order. Falls back to the clamped wish if the whole map is somehow blocked. A building
/// needs its whole footprint free and passable, so it never covers a unit placed before it either.
Spawn place(std::uint64_t seed, const std::vector<Spawn>& spawns, UnitKind kind, Side side, int x,
            int y) {
    x = std::clamp(x, 0, kMapTiles - 1);
    y = std::clamp(y, 0, kMapTiles - 1);
    const auto free
        = [&](int tx, int ty) { return passable(seed, tx, ty) && !taken(spawns, tx, ty); };
    const auto ok = [&](int tx, int ty) {
        if (kind == UnitKind::Recycler) {
            // G26: its own tile free, and no tile of its body over anything already placed.
            if (!free(tx, ty)) {
                return false;
            }
            const Unit body = recycler_at(tx, ty);
            const Footprint region = solid_region(body);
            return region.all_tiles([&](int bx, int by) {
                return !wheeled_recycler_solid_at(body, bx, by) || !taken(spawns, bx, by);
            });
        }
        if (!has_footprint(kind)) {
            return free(tx, ty);
        }
        if (tx < 0 || ty < 0 || tx >= kMapTiles || ty >= kMapTiles) {
            return false;
        }
        return footprint_at(footprint_of(kind), tx, ty).all_tiles(free);
    };
    if (ok(x, y)) {
        return Spawn{kind, side, x, y};
    }
    for (int r = 1; r < kMapTiles; ++r) {
        for (int ty = y - r; ty <= y + r; ++ty) {
            for (int tx = x - r; tx <= x + r; ++tx) {
                const bool on_ring = ty == y - r || ty == y + r || tx == x - r || tx == x + r;
                if (on_ring && ok(tx, ty)) {
                    return Spawn{kind, side, tx, ty};
                }
            }
        }
    }
    return Spawn{kind, side, x, y};
}

/// How many tiles on the straight line (x0,y0) -> (x1,y1) a tank could not enter.
int blocked_tiles(std::uint64_t seed, int x0, int y0, int x1, int y1) {
    const int dx = x1 - x0;
    const int dy = y1 - y0;
    const int steps = std::max(std::abs(dx), std::abs(dy));
    int blocked = 0;
    for (int i = 0; i <= steps; ++i) {
        const int x = x0 + dx * i / steps;
        const int y = y0 + dy * i / steps;
        for (int oy = -1; oy <= 1; ++oy) {
            for (int ox = -1; ox <= 1; ++ox) {
                if (!passable(seed, x + ox, y + oy)) {
                    ++blocked;
                }
            }
        }
    }
    return blocked;
}

} // namespace

std::vector<Objective> built_in_objectives() {
    // Loss first: a recycler pair that dies together reads as a loss.
    return {Objective{WarOutcome::PlayerLost, Side::Player, UnitKind::Recycler},
            Objective{WarOutcome::PlayerWon, Side::Enemy, UnitKind::Recycler}};
}

std::vector<Objective> with_built_in(std::vector<Objective> own) {
    for (Objective& objective : built_in_objectives()) {
        own.push_back(std::move(objective));
    }
    return own;
}
// A unit a script's hold seats is near enough to hold the same point for the mission.
static_assert(kObjectiveHoldTiles >= kHoldSeatTiles);

ScenarioData default_data() {
    // In spawn order (creation order is id order): tanks, the hover tank, the factory, the turrets,
    // the support vehicles -- the mortar bike and the rocket tank -- then the recycler. The support
    // vehicles come last so every unit before them keeps its id and tile; the newest kind is
    // appended after them for the same reason, and so that the recycler is the last id on each
    // side. Offsets are from the side's base centre and mirrored for the enemy so the two sides
    // face each other: the tanks lead, the turrets flank the factory, and the mortar bike and
    // rocket tank stand BEHIND it, at the rear of the cluster, where the tanks screen them. The
    // recycler, the base on wheels, stands at the rear beside the factory.
    ScenarioData data;
    data.groups = {
        {UnitKind::Tank, 1, 8, 2},         {UnitKind::Tank, 1, 8, 8},
        {UnitKind::Tank, 1, 2, 8},         {UnitKind::HoverTank, 1, 5, 5},
        {UnitKind::Factory, 1, 0, 0},      {UnitKind::Turret, 1, 5, -3},
        {UnitKind::Turret, 1, -3, 5},      {UnitKind::MortarBike, 1, -4, -1},
        {UnitKind::RocketTank, 1, -1, -4}, {UnitKind::Scavenger, 1, 1, -3},
        {UnitKind::Recycler, 1, -3, -3},
    };
    return data;
}

namespace {

/// G152: whether `side` plays the humans: the Player does, unless he took the alien's chair.
[[nodiscard]] bool plays_humans(const ScenarioData& data, Side side) noexcept {
    return (side == Side::Player) != data.alien_chair;
}

/// How `side` opens: `[human]` or `[alien]`, whichever people it plays.
[[nodiscard]] const SideStart& start_of(const ScenarioData& data, Side side) noexcept {
    return plays_humans(data, side) ? data.player : data.enemy;
}

} // namespace

bool names_sides(const ScenarioData& data) noexcept {
    return data.script_sided || own_groups(data) || data.player != SideStart{}
           || data.enemy != SideStart{};
}

std::vector<Group> side_groups(const ScenarioData& data, Side side) {
    const SideStart& start = start_of(data, side);
    const std::vector<Group>& composition
        = !own_groups(data) ? data.groups
                            : (plays_humans(data, side) ? data.human_groups : data.alien_groups);
    std::vector<Group> groups;
    bool tanks_placed = false;
    if (start.force.has_value()) {
        // A class with no tank group to take the place of goes to the front of the spawn order.
        const bool has_tanks = std::any_of(composition.begin(), composition.end(),
                                           [](const Group& g) { return g.kind == UnitKind::Tank; });
        if (!has_tanks) {
            tanks_placed = true;
            if (force_tank_count(*start.force) > 0) {
                groups.push_back(Group{UnitKind::Tank, force_tank_count(*start.force), kForceTankDx,
                                       kForceTankDy});
            }
        }
    }
    for (const Group& group : composition) {
        if (start.force.has_value() && group.kind == UnitKind::Tank) {
            if (!tanks_placed && force_tank_count(*start.force) > 0) {
                groups.push_back(Group{UnitKind::Tank, force_tank_count(*start.force), kForceTankDx,
                                       kForceTankDy});
            }
            tanks_placed = true;
            continue;
        }
        if (start.standing.has_value() && has_footprint(group.kind)
            && std::find(start.standing->begin(), start.standing->end(), group.kind)
                   == start.standing->end()) {
            continue;
        }
        groups.push_back(group);
    }
    return groups;
}

std::vector<UnitKind> side_roster(const ScenarioData& data, Side side) {
    std::vector<UnitKind> roster;
    for (const Group& group : side_groups(data, side)) {
        roster.insert(roster.end(), static_cast<std::size_t>(group.count), group.kind);
    }
    return roster;
}

std::vector<Tick> wave_ticks(const Script& script) {
    std::vector<Tick> ticks;
    for (const ScriptWave& wave : script.waves) {
        Tick when = wave.at.value_or(wave.after.empty() ? wave.delay : 0);
        if (!wave.at.has_value() && !wave.after.empty()) {
            for (std::size_t i = 0; i < ticks.size(); ++i) {
                if (script.waves.at(i).name == wave.after) {
                    when = ticks.at(i) + wave.delay;
                }
            }
        }
        ticks.push_back(when);
    }
    return ticks;
}

std::size_t layout_index(std::uint64_t seed, std::size_t count) noexcept {
    if (count <= 1) {
        return 0;
    }
    std::uint64_t h = (seed ^ kLayoutSalt) * kLayoutMul;
    h ^= h >> 32;
    return static_cast<std::size_t>(h % count);
}

std::string resolve_wave_sides(Script& script, bool owner_alien, std::string_view whose) {
    const std::string_view own = owner_alien ? kScriptAlien : kScriptEnemy;
    const std::string_view other = owner_alien ? kScriptEnemy : kScriptAlien;
    for (ScriptWave& wave : script.waves) {
        const bool is_point = std::any_of(script.points.begin(), script.points.end(),
                                          [&](const ScriptPoint& p) { return p.name == wave.to; });
        if (is_point) {
            continue;
        }
        if (wave.to == kScriptRelativeEnemy) {
            wave.to = std::string(other);
        } else if (wave.to == own) {
            return "line " + std::to_string(wave.line) + ": wave \"" + wave.name + "\" goes 'to' \""
                   + wave.to + "\", but " + std::string(whose) + " is the " + std::string(own)
                   + " side's own plan, and a plan cannot attack itself: write to = \"enemy\" (the "
                     "side it is against), or move the wave to the other side's section";
        }
    }
    return {};
}

std::string choose_script(ScenarioData& data, bool playing_alien) {
    data.alien_chair = playing_alien && names_sides(data);
    if (!data.script_sided) {
        // `[script]` scripts the side NOT driven; its words are decided here, not at load.
        const std::string whose = std::string("[script] (the side you are not driving: you are "
                                              "playing ")
                                  + (playing_alien ? "alien, so it scripts the human"
                                                   : "human, so it scripts the alien")
                                  + ")";
        return resolve_wave_sides(data.script, !playing_alien, whose);
    }
    data.script = playing_alien ? data.script_human : data.script_alien;
    return {};
}

namespace {
bool blank(const Script& script) { return script.empty() && script.layouts.empty(); }
} // namespace

void choose_watch_scripts(ScenarioData& data) {
    data.alien_chair = false; // nobody is driven: the humans are the Player side
    if (!data.script_sided) {
        return;
    }
    data.script = data.script_alien;
    data.player_script = data.script_human;
}

std::string watch_refusal(const ScenarioData& data) {
    const bool has_alien = data.script_sided && !blank(data.script_alien);
    const bool has_human = data.script_sided && !blank(data.script_human);
    if (has_alien && has_human) {
        return {};
    }
    std::string missing = !has_alien ? "[script.alien]" : "[script.human]";
    if (!has_alien && !has_human) {
        missing = "[script.alien] and [script.human]";
    }
    std::string why
        = "--watch plays two scripts against each other and the scenario is missing " + missing;
    if (!data.script_sided && !blank(data.script)) {
        why += " (it has a plain [script], which scripts one side: a one-sided watch is a game)";
    }
    return why;
}

std::string script_live_line(const ScenarioData& data, bool playing_alien) {
    const std::string driven = playing_alien ? "alien" : "human";
    const std::string scripted = playing_alien ? "human" : "alien";
    const std::string suffix = " (you are playing " + driven + ")";
    if (!data.script_sided) {
        return std::string("script: ")
               + (blank(data.script) ? "none written"
                                     : "[script] scripts the " + scripted + " side")
               + suffix;
    }
    const Script& ignored = playing_alien ? data.script_alien : data.script_human;
    const Script& live = playing_alien ? data.script_human : data.script_alien;
    return "script: " + scripted + " side " + (blank(live) ? "has no script" : "scripted") + ", "
           + driven + " side " + (blank(ignored) ? "not scripted" : "ignored") + suffix;
}

ResolvedScript resolve_layout(const Script& script, std::uint64_t seed, std::string_view forced) {
    ResolvedScript result;
    result.script = script;
    if (script.layouts.empty()) {
        if (!forced.empty()) {
            result.error = "--layout '" + std::string(forced) + "', but the script has no layouts";
        }
        return result;
    }
    std::size_t chosen = layout_index(seed, script.layouts.size());
    if (!forced.empty()) {
        const auto found = std::find_if(script.layouts.begin(), script.layouts.end(),
                                        [&](const ScriptLayout& l) { return l.name == forced; });
        if (found == script.layouts.end()) {
            std::string names;
            for (const ScriptLayout& layout : script.layouts) {
                names += (names.empty() ? "'" : ", '") + layout.name + "'";
            }
            result.error = "--layout '" + std::string(forced)
                           + "' is no layout of the script: it has " + names;
            return result;
        }
        chosen = static_cast<std::size_t>(found - script.layouts.begin());
    }
    const ScriptLayout& layout = script.layouts.at(chosen);
    const auto known = [&](const std::string& point) {
        return std::any_of(script.points.begin(), script.points.end(),
                           [&](const ScriptPoint& p) { return p.name == point; });
    };
    const auto refuse = [&](const std::string& point) {
        result.error = "layout '" + layout.name + "' names point '" + point
                       + "', which is no point in [script.points]";
    };
    if (!layout.recycler.empty() && !known(layout.recycler)) {
        refuse(layout.recycler);
        return result;
    }
    for (const std::string& point : layout.turrets) {
        if (!known(point)) {
            refuse(point);
            return result;
        }
    }
    for (const std::string& point : layout.tanks) {
        if (!known(point)) {
            refuse(point);
            return result;
        }
    }
    if (!layout.recycler.empty()) {
        result.script.economy.deploy = layout.recycler;
    }
    for (const std::string& point : layout.turrets) {
        result.script.holds.push_back(ScriptHold{point, {UnitKind::Turret}, {}});
    }
    for (const std::string& point : layout.tanks) {
        result.script.holds.push_back(ScriptHold{point, {UnitKind::Tank}, {}});
    }
    result.script.layout = layout.name;
    result.script.layouts.clear();
    return result;
}

std::string check_layouts(const Script& script, std::uint64_t seed, std::span<const Unit> units,
                          std::span<const PlacedVolume> volumes, Side side) {
    for (const ScriptLayout& layout : script.layouts) {
        const ResolvedScript resolved = resolve_layout(script, seed, layout.name);
        std::string reason = resolved.error;
        if (reason.empty()) {
            reason = check_script_sites(resolved.script, seed, units);
        }
        if (reason.empty()) {
            reason = check_script_holds(resolved.script, seed, units, volumes, side);
        }
        if (!reason.empty()) {
            return resolved.error.empty() ? "layout '" + layout.name + "': " + reason : reason;
        }
    }
    return {};
}

std::string resolve_points(Script& script, const Bases& bases, int width, int height) {
    std::vector<std::array<int, 2>> tiles; // computed first: a refusal leaves `script` as it was
    tiles.reserve(script.points.size());
    for (const ScriptPoint& point : script.points) {
        if (point.frame == PointFrame::Absolute) {
            tiles.push_back({point.x, point.y});
            continue;
        }
        const bool alien = point.frame == PointFrame::Alien;
        const BaseTile base = bases.at(alien ? 1 : 0);
        const int x = base.x + point.x;
        const int y = base.y + point.y;
        if (x < 0 || y < 0 || x >= width || y >= height) {
            return "script point '" + point.name + "' [" + std::to_string(point.x) + ", "
                   + std::to_string(point.y) + "] of the " + (alien ? "alien" : "human") + " base ("
                   + std::to_string(base.x) + ", " + std::to_string(base.y) + ") is ("
                   + std::to_string(x) + ", " + std::to_string(y) + "), off the "
                   + std::to_string(width) + "x" + std::to_string(height) + " map";
        }
        tiles.push_back({x, y});
    }
    for (std::size_t i = 0; i < script.points.size(); ++i) {
        script.points.at(i).x = tiles.at(i).at(0);
        script.points.at(i).y = tiles.at(i).at(1);
        script.points.at(i).frame = PointFrame::Absolute;
    }
    return {};
}

Bases base_tiles(std::uint64_t seed, const ScenarioData& data) {
    const Scenario scenario = skirmish(seed, data);
    // G152: the scenario's are by SIM side (Player first); these are by people (humans first).
    const std::size_t human = data.alien_chair ? 1 : 0;
    const std::size_t alien = 1 - human;
    return {{{scenario.bases.at(human).at(0), scenario.bases.at(human).at(1)},
             {scenario.bases.at(alien).at(0), scenario.bases.at(alien).at(1)}}};
}

std::string check_script(const Script& script, std::uint64_t seed, int width, int height) {
    for (const ScriptPoint& point : script.points) {
        if (point.frame != PointFrame::Absolute) {
            return "script point '" + point.name
                   + "' is measured from a base and was never resolved (resolve_points)";
        }
        const std::string where
            = "(" + std::to_string(point.x) + ", " + std::to_string(point.y) + ")";
        if (point.x < 0 || point.y < 0 || point.x >= width || point.y >= height) {
            return "script point '" + point.name + "' " + where + " is off the "
                   + std::to_string(width) + "x" + std::to_string(height) + " map";
        }
        if (!tile_passable(seed, point.x, point.y)) {
            return "script point '" + point.name + "' " + where + " is on ground no unit may enter";
        }
    }
    // G82: the deploy site's whole footprint, from the ground alone (what stands on it at tick 0 is
    // `check_script_sites`'s question). A name that is no point is the parser's to refuse, and
    // is refused here too, so a script built in code cannot slip by.
    const std::string& site = script.economy.deploy;
    if (!site.empty()) {
        const auto point = std::find_if(script.points.begin(), script.points.end(),
                                        [&](const ScriptPoint& p) { return p.name == site; });
        if (point == script.points.end()) {
            return "the deploy site '" + site + "' is no point in [script.points]";
        }
        const std::string where
            = "(" + std::to_string(point->x) + ", " + std::to_string(point->y) + ")";
        const Footprint foot = footprint_at(point->x, point->y);
        if (point->x + foot.width > width || point->y + foot.height > height) {
            return "the deploy site '" + site + "' " + where + " needs a "
                   + std::to_string(foot.width) + "x" + std::to_string(foot.height)
                   + " footprint and runs off the " + std::to_string(width) + "x"
                   + std::to_string(height) + " map";
        }
        for (int y = foot.y; y < foot.y + foot.height; ++y) {
            for (int x = foot.x; x < foot.x + foot.width; ++x) {
                if (!tile_passable(seed, x, y)) {
                    std::string reason = "the deploy site '";
                    reason += site;
                    reason += "' ";
                    reason += where;
                    reason += " has ground no unit may enter at (";
                    reason += std::to_string(x);
                    reason += ", ";
                    reason += std::to_string(y);
                    reason += ")";
                    return reason;
                }
            }
        }
    }
    return {};
}

std::string check_script_sites(const Script& script, std::uint64_t seed,
                               std::span<const Unit> units) {
    const std::string& site = script.economy.deploy;
    if (site.empty()) {
        return {};
    }
    for (const ScriptPoint& point : script.points) {
        if (point.name == site && !deploy_site_ok(seed, units, point.x, point.y)) {
            return "the deploy site '" + site + "' (" + std::to_string(point.x) + ", "
                   + std::to_string(point.y)
                   + ") is refused by the sim: off the map, ground no unit may enter, or inside "
                     "another building's footprint";
        }
    }
    return {};
}

namespace {

/// The middle of a turret's tile, the corner any other kind guards: where a `HoldSeat` stands, raw.
std::array<std::int64_t, 2> seat_at(const HoldSeat& seat) noexcept {
    const std::int64_t half = is_turret(seat.kind) ? Fixed::kOne / 2 : 0;
    return {(std::int64_t{seat.x} * Fixed::kOne) + half,
            (std::int64_t{seat.y} * Fixed::kOne) + half};
}

/// The tiles of the seat square as offsets from its middle, nearest first, rows in order on a tie.
std::vector<std::array<int, 2>> seat_offsets() {
    std::vector<std::array<int, 2>> offsets;
    for (int dy = -kHoldSeatTiles; dy <= kHoldSeatTiles; ++dy) {
        for (int dx = -kHoldSeatTiles; dx <= kHoldSeatTiles; ++dx) {
            offsets.push_back({dx, dy});
        }
    }
    std::stable_sort(offsets.begin(), offsets.end(), [](const auto& a, const auto& b) {
        return (a[0] * a[0]) + (a[1] * a[1]) < (b[0] * b[0]) + (b[1] * b[1]);
    });
    return offsets;
}

} // namespace

std::vector<std::vector<HoldSeat>> seat_holds(const Script& script, std::uint64_t seed,
                                              std::span<const Unit> units,
                                              std::span<const PlacedVolume> volumes) {
    std::vector<Unit> buildings;
    std::copy_if(units.begin(), units.end(), std::back_inserter(buildings),
                 [](const Unit& unit) { return unit.alive && has_footprint(unit.kind); });
    const auto point_named = [&script](const std::string& name) {
        return std::find_if(script.points.begin(), script.points.end(),
                            [&name](const ScriptPoint& p) { return p.name == name; });
    };
    const auto yard = point_named(script.economy.deploy);
    const bool has_yard = !script.economy.deploy.empty() && yard != script.points.end();
    const std::vector<std::array<int, 2>> offsets = seat_offsets();
    std::vector<HoldSeat> given;
    const auto clear = [&given](const HoldSeat& seat) {
        const auto at = seat_at(seat);
        return std::none_of(given.begin(), given.end(), [&](const HoldSeat& other) {
            const auto there = seat_at(other);
            const std::int64_t dx = at[0] - there[0];
            const std::int64_t dy = at[1] - there[1];
            const std::int64_t keep = clearance(seat.kind, other.kind);
            return (dx * dx) + (dy * dy) < keep * keep;
        });
    };
    std::vector<std::vector<HoldSeat>> seats;
    for (const ScriptHold& hold : script.holds) {
        std::vector<HoldSeat>& mine = seats.emplace_back();
        const auto point = point_named(hold.at);
        for (const UnitKind kind : hold.units) {
            HoldSeat seat{kind, 0, 0, false};
            if (point == script.points.end()) {
                mine.push_back(seat);
                continue;
            }
            for (const auto& [dx, dy] : offsets) {
                seat.x = point->x + dx;
                seat.y = point->y + dy;
                // The point is not asked about here: `check_script_holds` has, by name.
                const bool the_point = dx == 0 && dy == 0;
                if (clear(seat)
                    && (the_point
                        || ((!has_yard || !footprint_at(yard->x, yard->y).covers(seat.x, seat.y))
                            && seat_reached(seed, buildings, volumes, kind, point->x, point->y,
                                            seat.x, seat.y)))) {
                    seat.seated = true;
                    break;
                }
            }
            if (seat.seated) {
                given.push_back(seat);
            } else {
                seat.x = point->x;
                seat.y = point->y;
            }
            mine.push_back(seat);
        }
    }
    return seats;
}

std::string check_script_holds(const Script& script, std::uint64_t seed,
                               std::span<const Unit> units, std::span<const PlacedVolume> volumes,
                               Side side) {
    for (const ScriptHold& hold : script.holds) {
        const auto point = std::find_if(script.points.begin(), script.points.end(),
                                        [&](const ScriptPoint& p) { return p.name == hold.at; });
        if (point == script.points.end()) {
            return "the hold at '" + hold.at + "' is no point in [script.points]";
        }
        const std::string where = "'" + hold.at + "' (" + std::to_string(point->x) + ", "
                                  + std::to_string(point->y) + ")";
        // The recycler that deploys on the economy's site will stand on its whole footprint: a hold
        // inside it is ground the hold's units can never reach, though it is open at tick 0.
        const auto site
            = std::find_if(script.points.begin(), script.points.end(), [&](const ScriptPoint& p) {
                  return !script.economy.deploy.empty() && p.name == script.economy.deploy;
              });
        if (site != script.points.end()
            && footprint_at(site->x, site->y).covers(point->x, point->y)) {
            return "the hold at " + where + " is inside the footprint of the deploy site '"
                   + site->name + "' (" + std::to_string(site->x) + ", " + std::to_string(site->y)
                   + "), where the recycler will stand";
        }
        for (const UnitKind kind : hold.units) {
            bool asked = false;
            for (const Unit& unit : units) {
                if (!unit.alive || unit.side != side || unit.kind != kind) {
                    continue;
                }
                asked = true;
                const HoldGround verdict
                    = hold_ground(seed, units, volumes, unit, point->x, point->y);
                if (verdict != HoldGround::Ok) {
                    return "the hold at " + where + ": the "
                           + std::string(side == Side::Enemy ? "enemy" : "player") + ' '
                           + std::string(spec_of(kind).name) + " at ("
                           + std::to_string(unit.x.floor_int()) + ", "
                           + std::to_string(unit.y.floor_int()) + ") "
                           + (verdict == HoldGround::NoRoute
                                  ? "has no route to it over this ground"
                                  : "cannot stand and hold there (a slope, a building, or a kind "
                                    "that cannot move)");
                }
            }
            if (!asked && (has_footprint(kind) || !tile_passable(seed, point->x, point->y))) {
                return "the hold at " + where + " cannot be filled: '"
                       + std::string(spec_of(kind).name)
                       + "' is a building or the point is ground no unit may enter";
            }
        }
    }
    const std::vector<std::vector<HoldSeat>> seats = seat_holds(script, seed, units, volumes);
    for (std::size_t i = 0; i < seats.size(); ++i) {
        const std::vector<HoldSeat>& hold = seats.at(i);
        const auto room = std::count_if(hold.begin(), hold.end(),
                                        [](const HoldSeat& seat) { return seat.seated; });
        if (static_cast<std::size_t>(room) != hold.size()) {
            return "the hold at '" + script.holds.at(i).at + "' has room for "
                   + std::to_string(room) + " of its " + std::to_string(hold.size())
                   + " units to stand clear of one another within " + std::to_string(kHoldSeatTiles)
                   + " tiles of the point";
        }
    }
    return {};
}

std::string check_scrap_piles(std::span<const ScrapPile> piles, std::uint64_t seed,
                              std::span<const Unit> units, int width, int height) {
    for (const ScrapPile& pile : piles) {
        const std::string where
            = "[[scrap]] at (" + std::to_string(pile.x) + ", " + std::to_string(pile.y) + ")"
              + (pile.line > 0 ? " (line " + std::to_string(pile.line) + ")" : std::string{});
        if (pile.x < 0 || pile.y < 0 || pile.x >= width || pile.y >= height) {
            return where + " is off the map: tiles run 0.." + std::to_string(width - 1) + " by 0.."
                   + std::to_string(height - 1);
        }
        if (!tile_passable(seed, pile.x, pile.y)) {
            return where + " is on ground no unit may enter (a crater): no scavenger could take it";
        }
        for (const Unit& unit : units) {
            if (unit.alive && has_footprint(unit.kind)
                && footprint_around(unit).covers(pile.x, pile.y)) {
                return where + " is inside the footprint of the "
                       + std::string(spec_of(unit.kind).name) + " (unit "
                       + std::to_string(unit.id.value) + "): no scavenger could take it";
            }
        }
    }
    return {};
}

UnitId seat_unit(const Sim& sim, Side side) {
    const std::span<const Unit> units = sim.units();
    const int marked = sim.seat_spawn(side);
    if (marked >= 0 && static_cast<std::size_t>(marked) < units.size()) {
        const Unit& unit = units[static_cast<std::size_t>(marked)];
        if (unit.side == side && can_seat(unit.kind)) {
            return unit.id;
        }
    }
    for (const Unit& unit : units) {
        if (unit.side == side && unit.kind == UnitKind::Tank) {
            return unit.id;
        }
    }
    return {};
}

Scenario skirmish(std::uint64_t seed) { return skirmish(seed, default_data()); }

namespace {

/// G124: a group's `stance` outranks its side's; G166: a side's reaches no
/// worker, and with neither the unit takes its kind's (`posture_under_side`).
[[nodiscard]] Posture posture_of(const Group& group, const SideStart& start) noexcept {
    return group.posture.value_or(posture_under_side(group.kind, start.posture));
}

/// G163: what a unit of the side whose group names no `target` takes.
[[nodiscard]] TargetChoice target_choice_of(const SideStart& start) noexcept {
    return start.target_choice.value_or(TargetChoice::Nearest);
}

/// G124/G125: a group's spawn takes its posture, its leash (metres to raw), its `flee_on`, and
/// whether the GROUP wrote its stance (a posted scavenger's default yields only to that).
void take_group(Spawn& spawn, const Group& group, const SideStart& start) noexcept {
    spawn.posture = posture_of(group, start);
    spawn.leash_raw = leash_raw_of(group.leash_metres.value_or(kDefaultLeashMetres));
    if (group.flee_on.has_value()) {
        spawn.flee_on = static_cast<std::uint8_t>(*group.flee_on);
    }
    spawn.posture_written = group.posture.has_value();
    spawn.target_choice = group.target_choice.value_or(target_choice_of(start));
    spawn.weapon = group.weapon; // G199
}

} // namespace

Scenario skirmish(std::uint64_t seed, const ScenarioData& data) {
    rng::SplitMix64 stream(rng::stream_seed(seed, kScenarioStream));
    const int jitter = static_cast<int>(kJitter);
    int player_x = kEdge + static_cast<int>(stream.bounded(jitter));
    int player_y = kEdge + static_cast<int>(stream.bounded(jitter));
    if (data.player_base.has_value()) { // the draws above are still taken: the stream stays put
        player_x = data.player_base->x;
        player_y = data.player_base->y;
    }
    // G152: in the alien's chair the bases stay where the humans' and the aliens' were -- the very
    // tiles the same file and seed give when he plays the human -- and the Player side is seated
    // at the aliens'.
    std::optional<BaseTile> enemy_base = data.enemy_base;
    if (data.alien_chair) {
        ScenarioData human_chair = data;
        human_chair.alien_chair = false;
        const Bases bases = base_tiles(seed, human_chair);
        enemy_base = bases.at(0);
        player_x = bases.at(1).x;
        player_y = bases.at(1).y;
    }
    // A SHARED group's offsets, and every script's wave spot, are mirrored for the aliens so that
    // the two bases face each other; whose base it is decides that, not who drives it.
    const int player_sign = data.alien_chair ? -1 : 1;

    Scenario scenario{};
    scenario.seed = seed;
    scenario.objectives = data.objectives; // the mission's conditions travel with its composition
    scenario.volumes = data.volumes;
    // G99: a side's own group is measured from its own base and is not mirrored.
    const int player_group_sign = own_groups(data) ? 1 : player_sign;
    for (const Group& group : side_groups(data, Side::Player)) {
        if (group.player) { // G99: the seat is this group's one unit, the next spawn
            scenario.seats.at(0) = static_cast<int>(scenario.spawns.size());
        }
        for (int i = 0; i < group.count; ++i) {
            scenario.spawns.push_back(place(seed, scenario.spawns, group.kind, Side::Player,
                                            player_x + player_group_sign * group.dx,
                                            player_y + player_group_sign * group.dy));
            take_group(scenario.spawns.back(), group, start_of(data, Side::Player));
        }
    }

    // The enemy base: the candidate (drawn from the same seeded stream) whose straight lines from
    // the player's tanks cross the fewest impassable tiles; the first perfectly clear one wins.
    int enemy_x = kEnemyEdge;
    int enemy_y = kEnemyEdge;
    int fewest = -1;
    for (int attempt = 0; attempt < kBaseAttempts && fewest != 0; ++attempt) {
        if (enemy_base.has_value()) {
            break; // a map named the enemy's base; there is nothing to search for
        }
        const int cx = kEnemyEdge + static_cast<int>(stream.bounded(jitter));
        const int cy = kEnemyEdge + static_cast<int>(stream.bounded(jitter));
        int blocked = 0;
        for (const Spawn& s : scenario.spawns) {
            if (is_tank(s.kind)) {
                blocked += blocked_tiles(seed, s.tile_x, s.tile_y, cx, cy);
            }
        }
        if (fewest < 0 || blocked < fewest) {
            fewest = blocked;
            enemy_x = cx;
            enemy_y = cy;
        }
    }
    if (enemy_base.has_value()) {
        enemy_x = enemy_base->x;
        enemy_y = enemy_base->y;
    }
    const int enemy_group_sign = own_groups(data) ? 1 : -player_sign;
    for (const Group& group : side_groups(data, Side::Enemy)) {
        if (group.player) {
            scenario.seats.at(1) = static_cast<int>(scenario.spawns.size());
        }
        for (int i = 0; i < group.count; ++i) {
            scenario.spawns.push_back(place(seed, scenario.spawns, group.kind, Side::Enemy,
                                            enemy_x + enemy_group_sign * group.dx,
                                            enemy_y + enemy_group_sign * group.dy));
            take_group(scenario.spawns.back(), group, start_of(data, Side::Enemy));
        }
    }

    // G80: the script's wave units stand at the enemy base, behind it, after every other spawn.
    for (const ScriptWave& wave : data.script.waves) {
        if (wave.built) {
            continue; // G82: its units are what the factory will make, not a spawn
        }
        for (const UnitKind kind : wave.units) {
            scenario.spawns.push_back(place(seed, scenario.spawns, kind, Side::Enemy,
                                            enemy_x - player_sign * kWaveDx,
                                            enemy_y - player_sign * kWaveDy));
            scenario.spawns.back().posture
                = posture_under_side(kind, start_of(data, Side::Enemy).posture);
            scenario.spawns.back().target_choice = target_choice_of(start_of(data, Side::Enemy));
        }
    }

    // G98: `--watch`'s Player-side script, the same, at the player's base: after everything.
    for (const ScriptWave& wave : data.player_script.waves) {
        if (wave.built) {
            continue;
        }
        for (const UnitKind kind : wave.units) {
            scenario.spawns.push_back(place(seed, scenario.spawns, kind, Side::Player,
                                            player_x + player_sign * kWaveDx,
                                            player_y + player_sign * kWaveDy));
            scenario.spawns.back().posture
                = posture_under_side(kind, start_of(data, Side::Player).posture);
            scenario.spawns.back().target_choice = target_choice_of(start_of(data, Side::Player));
        }
    }

    // C0: the field each side opens with, around ITS OWN base, once both bases are known.
    const int player_scrap = start_of(data, Side::Player).litter.value_or(data.scrap_per_side);
    const int enemy_scrap = start_of(data, Side::Enemy).litter.value_or(data.scrap_per_side);
    // G108: what each side HOLDS at tick 0 -- zero unless the file said `bank`.
    scenario.start_ore = static_cast<std::uint16_t>(start_of(data, Side::Player).bank.value_or(0));
    scenario.start_ore_enemy
        = static_cast<std::uint16_t>(start_of(data, Side::Enemy).bank.value_or(0));
    scenario.piles = data.piles; // G109: neutral, laid by the sim after the litter has settled
    if (player_scrap > 0) {
        seed_field(scenario.scrap, seed, player_scrap, player_x, player_y);
    }
    if (enemy_scrap > 0) {
        seed_field(scenario.scrap, seed, enemy_scrap, enemy_x, enemy_y);
    }

    // The biometal pools: a map's own when it names any (G20), placed where the person put them;
    // otherwise 3 to 10 from the terrain seed (a designed map names its own count), on open ground
    // and clear of both bases. The seed's lay draws only its own streams, so a map's pools move
    // nothing else. And the store both sides open with.
    // G152: the humans' base first whoever drives, so the pools do not move with the chair.
    std::array<Pool, 2> bases{Pool{player_x, player_y}, Pool{enemy_x, enemy_y}};
    if (data.alien_chair) {
        std::swap(bases.at(0), bases.at(1));
    }
    // A map that says NONE (G29) has none: absence of pools (the seed's lay) is not emptiness.
    if (data.no_pools) {
        scenario.pools.clear();
    } else {
        scenario.pools
            = !data.pools.empty()
                  ? data.pools
                  : lay_pools(seed, data.pool_count > 0 ? data.pool_count : pool_count_for(seed),
                              bases);
    }
    scenario.store_capacity = data.store_capacity;
    scenario.sight = data.sight;
    scenario.bases = {{{player_x, player_y}, {enemy_x, enemy_y}}};
    scenario.postures = {start_of(data, Side::Player).posture, start_of(data, Side::Enemy).posture};
    scenario.target_choices = {target_choice_of(start_of(data, Side::Player)),
                               target_choice_of(start_of(data, Side::Enemy))};
    return scenario;
}

} // namespace protekt::sim

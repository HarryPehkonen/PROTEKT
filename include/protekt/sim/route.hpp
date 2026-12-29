#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <queue>
#include <tuple>
#include <vector>

#include "protekt/sim/fixed.hpp"
#include "protekt/sim/steering.hpp"

namespace protekt::sim {

/// A tile on the map. The map is 256 tiles square, so a tile coordinate is one byte.
struct TileXY {
    std::uint8_t x{};
    std::uint8_t y{};
};
[[nodiscard]] constexpr bool operator==(TileXY a, TileXY b) noexcept {
    return a.x == b.x && a.y == b.y;
}

/// The longest route a unit remembers. A longer one is kept as its first kMaxWaypoints corners and
/// marked `partial`: the unit plans again from where it stands when it runs out.
inline constexpr int kMaxWaypoints = 24;
inline constexpr int kRouteTiles = 256; ///< the map's side; units.hpp asserts it equals kMapTiles

/// A re-plan for a moved goal or a wandered unit waits at least this long after the last plan.
inline constexpr std::uint16_t kReplanMinTicks = 30;
/// The goal tile may drift this far (Chebyshev, tiles) before the route is considered stale.
inline constexpr int kReplanGoalDriftTiles = 2;
/// A unit further than this from the leg it should be on has wedged despite the route.
inline constexpr int kReplanOffRouteTiles = 3;
/// The age a route is given when a new order lands, so a changed goal re-plans at once.
inline constexpr std::uint16_t kRouteAgeFresh = 0xFFFF;

/// A unit that has not left a `kStallRadiusTiles` circle for this many ticks (ten seconds) is
/// making no headway, whatever it is doing inside the circle -- standing, pacing, jittering. A
/// turret spends 90 of them unmounting before it moves at all, so this is well clear of that.
inline constexpr std::uint16_t kStallTicks = 300;
inline constexpr int kStallRadiusTiles = 1;
/// A STALL MUST REPLAN (G33). Harri, tick 17491: a scavenger held a three-waypoint route it could
/// not drive for 266 ticks, `strays` zero -- the stall ended the order at `kStallTicks` and never
/// once asked for another plan ("it would be so easy to go around"). A unit that has sat inside
/// its stall circle this many ticks (four seconds) plans again, round the leg it is stuck on
/// (`shun_leg`: without that a plan from the same tile to the same goal is the same route).
/// WHY 120: above the 90 ticks a turret spends unmounting before it moves at all (so unmounting
/// is never read as a stall), and far under the 300 that ends the order -- his own stall was 266
/// and his other three dumps' stalls sit at 5..29, so no honest unit is within a factor of four.
inline constexpr std::uint16_t kStallReplanTicks = 120;
/// At most this many stall replans per order (`Route::stall_replans`, zeroed by a new order, as
/// `strays` is). Each one restarts the stall count (a plan does), so an impossible place ends the
/// order after at most `kStallReplanBudget * kStallReplanTicks + kStallTicks` ticks (660) -- the
/// old rule, `route_stalled`, still the last word.
inline constexpr std::uint8_t kStallReplanBudget = 3;
/// How far (Chebyshev, tiles) from a goal tile that cannot be entered the planner will look for
/// ground that can, before it says there is no route.
inline constexpr int kGoalSearchTiles = 24;
/// How many times one order's route may stop serving its unit (it was thrown off, or drifted onto
/// a line the route never vouched for) before the order is given up as `NoProgress`: a unit that
/// keeps being put back where it began is going round in a loop no stall circle can see.
inline constexpr std::uint8_t kReplanBudget = 8;

/// A BUILDER THAT CANNOT REACH ITS SITE GIVES UP AND SAYS SO (G142). His constructor ground for
/// 1,590 ticks at a power site: the mover refused the step onto an impassable tile (and the slide
/// with it) every few ticks, its stall circle was re-anchored every ten, `replan` never passed 1,
/// and `fail` stayed `none` -- the order never ended.
///
/// (1) TRY ANOTHER ROUTE FIRST. A build order whose mover has been refused the WANTED step onto
/// impassable ground `kBuildPushTicks` times (cumulative, not consecutive: his refusals came one
/// tick in four) plans again at once, the tile it pushed at shunned so the new plan goes round it;
/// at most `kBuildReplans` such plans per order.
inline constexpr std::uint8_t kBuildPushTicks = 6;
inline constexpr std::uint8_t kBuildReplans = 3;
/// (2) GIVE UP LAST. With those replans spent, a builder that has come no nearer to its site by a
/// whole tile, and reached no waypoint, for this many ticks (ten seconds) ends its order with
/// `NoRoute`. Real progress (a tile nearer than ever, a waypoint reached) restarts the count, and
/// a tile nearer than ever gives the replans back, as `note_progress` does the stall's.
inline constexpr std::uint16_t kBuildStallTicks = 300;

/// SHUNNED LOCATIONS (G32). Harri, 2026-11-30: "Can we 'shun' some paths or locations temporarily?
/// ... That 'shunned paths' could be dangerous. Maybe it should be 'shunned locations'."
///
/// WHY: a plan is a pure function of where the unit stands. A unit thrown off a crest into the
/// gully beside it plans again FROM THE GULLY and is led back to the same crest, `kReplanBudget`
/// times, and then its order ends (`NoProgress`) -- to be given again, and the same plan with it.
/// When an order ends that way the PLACE is what failed, so the unit remembers the tiles of the
/// leg that threw it (`shun_leg`) and its next plans go round them (`live_shuns`, added to the
/// tiles `plan_drive` already routes round: friends' bodies).
///
/// BOUNDED, in three ways. (1) At most `kShunTiles` places at once: a ring, and a new one takes a
/// dead slot first, else the soonest to lapse. (2) EACH EXPIRES `kShunTicks` after it was made --
/// the sim's own tick, no wall clock, so a shun is state and replays, and is hashed. (3) It is a
/// preference and never a wall: a plan that has no way round the live shuns is made again without
/// them (`plan_drive`), so a unit cannot wall itself off from the map; the unit's own tile and the
/// goal's are never shunned. Not the same list as `Unit::shunned` (a scavenger's GIVEN-UP PILES:
/// a choice of target, never expiring, four of them): that remembers what not to want; this
/// remembers where not to drive, for a minute.
inline constexpr std::size_t kShunTiles = 8;
inline constexpr std::uint32_t kShunTicks = 1800; ///< a minute at 30 ticks a second

struct Shun {
    TileXY tile{};
    std::uint32_t until{}; ///< the tick it lapses at: live while `until > now`; 0 is an empty slot
};

struct Shuns {
    std::array<Shun, kShunTiles> ring{};

    [[nodiscard]] bool any() const noexcept {
        return std::any_of(ring.begin(), ring.end(), [](const Shun& s) { return s.until != 0; });
    }
    [[nodiscard]] bool live(TileXY tile, std::uint32_t now) const noexcept {
        return std::any_of(ring.begin(), ring.end(),
                           [&](const Shun& s) { return s.until > now && s.tile == tile; });
    }
    /// Shun `tile` until `now + kShunTicks`: renews it if it is held, else takes a lapsed slot,
    /// else the one that lapses soonest (lowest index on a tie).
    void add(TileXY tile, std::uint32_t now) noexcept {
        Shun* slot = nullptr;
        for (Shun& s : ring) {
            if (s.until != 0 && s.tile == tile) {
                slot = &s;
                break;
            }
        }
        if (slot == nullptr) {
            for (Shun& s : ring) {
                if (s.until <= now) {
                    slot = &s;
                    break;
                }
            }
        }
        if (slot == nullptr) {
            slot = &*std::min_element(ring.begin(), ring.end(), [](const Shun& a, const Shun& b) {
                return a.until < b.until;
            });
        }
        *slot = Shun{tile, now + kShunTicks};
    }
};

/// WHY a unit has no route to follow -- the NAMED failure, readable by anything that holds the
/// unit. `None` while the unit is following a plan or has not planned; a unit that has a failure
/// is not driving: `steer` ends its order (it is Idle) rather than push at the goal for ever.
enum class RouteFailure : std::uint8_t {
    None = 0,
    NoRoute = 1,    ///< the planner searched every tile it could reach: nothing reaches the goal
    NoProgress = 2, ///< it had a route and was driving, but held to one spot for `kStallTicks`
    /// THE SEARCH RAN OUT, NOT THE GROUND (G24): a bounded plan (`plan_route`'s `max_expanded`)
    /// closed its budget of tiles with ground still open to search. A way may exist -- it was only
    /// not found within the budget -- so this verdict asks for a bigger budget
    /// (`climb_detour_tiers`), where `NoRoute` says stop. Never left on a unit: only a bounded plan
    /// says it, and a unit drives on the unbounded plan when a bounded one fails (`plan_drive`).
    Budget = 3,
};

/// THE DETOUR BUDGET (G24): how many tiles a BOUNDED plan may close, tier by tier, cheapest first.
/// A plan made in passing (G13's way round a friend) is bounded because it is made often -- every
/// `kReplanMinTicks` a crowd hems a unit in -- and a search of the whole map each time is what
/// took `Shove.ADenseBlockSentToShuffledGoalsLeavesNobodyStuck` from 0.5 s to 30 s. One budget was
/// the old rule, sized for going round A BUILDING; a way round A MOUNTAIN RANGE is a hundred times
/// longer (his map: every cross-map plan the enemy made round its own crowd ran out at 2048,
/// needing 2111 to 2235), so the search escalates -- and only when the verdict is `Budget`:
///   - kDetourBudgetBuilding, 2048 tiles: a building, a parked crowd, a crater field. The common
///     case, and the old rule's whole budget. About a 45-tile square of search.
///   - kDetourBudgetRange, 16384 tiles: a mountain range between two bases -- a quarter of the
///     256-tile map, eight times the building's cost. THE TOP TIER: bounded, so a goal that cannot
///     be reached costs at most 2048 + 16384 closed tiles a plan, not a search of the whole map.
/// What each costs, measured: `DetourBudget.TheTierLadderInNumbers` prints it.
inline constexpr int kDetourBudgetBuilding = 2048;
inline constexpr int kDetourBudgetRange = 16384;
inline constexpr std::array<int, 2> kDetourTiers{kDetourBudgetBuilding, kDetourBudgetRange};

/// What a climb of the tiers (`climb_detour_tiers`) came to: the verdict of its last plan (`None`
/// when one was found), and how many tiers it tried.
struct DetourClimb {
    RouteFailure verdict{RouteFailure::None};
    int tiers{};
    [[nodiscard]] constexpr bool found() const noexcept { return verdict == RouteFailure::None; }
};

/// THE LADDER (G24), the one place it is decided: plans at each budget in `kDetourTiers`, cheapest
/// first, by `attempt(budget)` -- which plans, and returns its verdict (`None` when it found a
/// way). It climbs ONLY on `Budget`: a search that ran out of tiles is tried again bigger, IN THE
/// SAME PLANNING STEP (no waiting, no watching the unit); a search that ran out of GROUND
/// (`NoRoute`) is the truth at any budget, and the climb stops there and says so. The top tier is
/// bounded, so a climb that is still `Budget` at the top stops too, and says that instead.
template <class Attempt> [[nodiscard]] DetourClimb climb_detour_tiers(const Attempt& attempt) {
    DetourClimb climb{};
    for (const int budget : kDetourTiers) {
        ++climb.tiers;
        climb.verdict = attempt(budget);
        if (climb.verdict != RouteFailure::Budget) {
            break; // found, or no way at all: no bigger budget changes either
        }
    }
    return climb;
}

/// G185: WHAT A UNIT HEMMED IN BY ITS OWN SIDE DOES ABOUT IT, one step further each time the last
/// was not enough (`plan_out_of_friends`, sim.cpp).
///   - No: nothing is wrong. A plan goes round the friends within three tiles, as ever.
///   - Knows: its plans go round EVERY standing friend on the map. Three tiles is what sent his
///     walker 165 to and fro: at each end of a pocket the far end looked open.
///   - Pushes: there is no way round them all, or it stalled again on the one there was. It drives
///     the plain route over the ground and SHOVES the friend in its way (`shove_step`).
enum class Hemmed : std::uint8_t { No = 0, Knows, Pushes };
/// A unit that pushes has pushed itself free when it has driven this many ticks touching nobody.
inline constexpr std::uint8_t kPushClearTicks = 30;
/// Routes laid round a friend in the way, with the goal no nearer by a tile between them, after
/// which the unit is going to and fro, and counts as hemmed in though it never stands still.
inline constexpr std::uint8_t kTurnedBackLimit = 4;

/// The unit's planned route: tile-center waypoints and the goal tile they serve. State, not a
/// decision -- it lives on the unit and in `state_hash()`, because it decides every step.
struct Route {
    std::array<TileXY, kMaxWaypoints> points{};
    std::uint8_t count{}; ///< waypoints stored
    std::uint8_t next{};  ///< the waypoint being followed; `next == count` means the route is spent
    bool has_goal{false}; ///< a plan was attempted for `goal` (a failed one leaves count == 0)
    bool partial{false};  ///< the real route continues beyond points[count - 1]
    TileXY goal{};
    TileXY from{}; ///< where the current leg began: the plan's start, then each waypoint reached
    std::uint16_t age{kRouteAgeFresh}; ///< ticks since the last plan, saturating
    RouteFailure failure{RouteFailure::None};
    /// The goal tile can be entered but not held (a rim the slope throws a unit off): the route
    /// ends beside it, and a unit that has come to the end of it has arrived.
    bool hold_goal{false};
    /// The goal tile cannot be entered at all (a crater, a building's middle): the route ends
    /// beside it. A unit going to a fixed spot has arrived at the end of it; one doing work at the
    /// goal (building, attacking) goes on steering at the goal itself from there.
    bool ring_goal{false};
    /// The no-progress rule: where the unit was when it last left its circle (raw, 1/65536 tile)
    /// and how many ticks it has been inside it. `stall_ticks == 0` means no anchor is set.
    std::int32_t anchor_x{};
    std::int32_t anchor_y{};
    std::uint16_t stall_ticks{};
    std::uint8_t stall_replans{}; ///< plans a stall asked for this order (`kStallReplanBudget`)
    /// G113: the nearest this order has brought the unit to its goal (raw, 1/65536 tile; zero
    /// means "not yet looked"). A unit that gets `kStallProgressRaw` nearer than this has made real
    /// progress, and `note_progress` gives it its stall replans back.
    std::int32_t closest_raw{};
    std::uint8_t strays{}; ///< times this order's route stopped serving the unit (`kReplanBudget`)
    /// G142, a BUILD order's own counters. Not hashed: what they change (a plan, the order's end)
    /// is -- the route, `failure` and the stance are.
    std::uint8_t build_pushes{};  ///< refused wanted steps since the last plan (`kBuildPushTicks`)
    std::uint8_t build_replans{}; ///< plans those asked for this order (`kBuildReplans`)
    std::uint16_t
        no_progress_ticks{};   ///< ticks with no tile nearer and no waypoint (`kBuildStallTicks`)
    bool blocked_known{false}; ///< `blocked_*` is the last tile the mover refused it
    std::uint8_t blocked_x{};
    std::uint8_t blocked_y{};
    /// G13's FALLBACK: the last plan round a friend in this unit's way found NO way round it (and
    /// no way out). Only then may the unit SHOVE that friend (Harri, 2026-11-25: "If there is no
    /// way around, pushing is completely acceptable"). Set and cleared by that plan, made no more
    /// often than `kReplanMinTicks`; cleared too by every plan the unit drives on (`plan_drive`)
    /// and on every tick no friend is in its way, so the verdict is about ONE contact and never
    /// licenses a shove of a friend it was not asked about.
    /// Not hashed, as no part of a route is: what it changes (a shove) moves units, which are.
    bool no_way_round{false};
    /// G185: see `Hemmed`; a new order starts at `No`. Hashed, with `push_clear`, only while it is
    /// not `No`, so a battle in which nobody is hemmed in hashes as before.
    Hemmed hemmed{};
    std::uint8_t push_clear{}; ///< Pushes: ticks of driving clear still to go (`kPushClearTicks`)
    /// Routes laid round a friend since the goal was last a tile nearer (`kTurnedBackLimit`). Not
    /// hashed: what it changes (`hemmed`) is.
    std::uint8_t turned_back{};

    [[nodiscard]] constexpr bool following() const noexcept { return next < count; }
};

namespace route_detail {

[[nodiscard]] constexpr bool in_map(int x, int y) noexcept {
    return x >= 0 && y >= 0 && x < kRouteTiles && y < kRouteTiles;
}

/// The way a tile's slope runs when it THROWS a unit: the press there beats a unit's whole thrust
/// by more than half its step (`press_past_thrust`), so no engine holds any line on it but the one
/// the slope runs -- the old slide's criterion, a drift past half a step, read off the press. As
/// the nearest of the eight unit steps; (0, 0) for a tile that does not throw. The same for every
/// unit (one thrust-to-weight: see steering.hpp), so it takes no speed. A ground without heights
/// has none. A tile is two drawn triangles (`face_triangles`, G7); the one that throws harder is
/// the tile's answer, as the wall is either triangle's.
template <class Ground>
[[nodiscard]] std::array<int, 2> slide_way_of(const Ground& ground, int x, int y) {
    if constexpr (HasHeights<Ground>) {
        const auto height = [&](int tx, int ty) { return ground.height(tx, ty); };
        const std::array<Gradient, 2> faces = face_triangles(height, x, y);
        const Step upper = press_past_thrust(faces[0], Fixed::kOne);
        const Step lower = press_past_thrust(faces[1], Fixed::kOne);
        const auto size = [](Step s) { return (s.dx * s.dx) + (s.dy * s.dy); };
        const Step drift = size(lower) > size(upper) ? lower : upper;
        if (size(drift) * 4 <= std::int64_t{Fixed::kOne} * Fixed::kOne) {
            return {0, 0};
        }
        // Down the slope, to the nearest octant: a component counts when it is more than
        // tan(22.5 degrees) (5/12) of the other, so a drift a few degrees off an axis is that
        // axis, not a diagonal.
        const std::int64_t ax = std::abs(drift.dx);
        const std::int64_t ay = std::abs(drift.dy);
        const int sx = ax * 12 > ay * 5 ? (drift.dx > 0 ? 1 : -1) : 0;
        const int sy = ay * 12 > ax * 5 ? (drift.dy > 0 ? 1 : -1) : 0;
        return {sx, sy};
    } else {
        return {0, 0};
    }
}

/// WHAT THE SLOPE'S PRESS COSTS A STEP ONTO TILE (`x`, `y`) (G31), in the search's own units: a
/// straight step costs `straight`, and a tile whose press is a fraction f of a unit's whole thrust
/// costs f more of it -- the press is the share of every step the ground takes back, so ground that
/// presses at the engine's whole thrust is twice as far as it looks. Capped at one and a half
/// thrusts: past that the press is no longer something to drive over but a wall, which the planner
/// refuses by name (`edge_blocked`), not by price.
///
/// WHY THE PLAN WEIGHS IT (his scavenger, ten thousand ticks on one ledge): the planner took the
/// SHORTEST way, and the shortest way off his ledge was along a crest whose tiles press at 112 to
/// 123 percent of the thrust, a tile from a gully, while a way down at 9 to 20 percent lay one tile
/// west. The press carried the unit off the crest into the gully; `update_route` saw it off its leg
/// and planned again from the gully, which is a pure function of where it stood -- back to the same
/// crest, nine laps, `NoProgress`, and the order given again. Priced, the gentle way is the plan
/// and there is no crest to be thrown from. Before G31 "the press does not weigh the route" was a
/// declared simplification; measured over his whole map (1928 starts and goals, 6000 ticks each) it
/// ended 262 orders `NoProgress`, and weighed, none. The same for every unit (one thrust-to-weight:
/// see steering.hpp), so it takes no speed. A ground without heights has no press.
inline constexpr std::int64_t kPressCostCapNumerator = 3; ///< the cap, as 3 / 2 thrusts
inline constexpr std::int64_t kPressCostCapDenominator = 2;

template <class Ground>
[[nodiscard]] int press_cost_of(const Ground& ground, int x, int y, int straight) {
    if constexpr (HasHeights<Ground>) {
        const auto height = [&](int tx, int ty) { return ground.height(tx, ty); };
        const std::array<Gradient, 2> faces = face_triangles(height, x, y);
        std::int64_t worst = 0; // the harder-pressing of the tile's two drawn triangles
        for (const Gradient& face : faces) {
            const Step press = press_of(face, Fixed::kOne);
            worst = std::max(worst, isqrt_floor((press.dx * press.dx) + (press.dy * press.dy)));
        }
        const std::int64_t cap = Fixed::kOne * kPressCostCapNumerator / kPressCostCapDenominator;
        return static_cast<int>(std::int64_t{straight} * std::min(worst, cap) / Fixed::kOne);
    } else {
        return 0;
    }
}

/// May a unit drive into tile (`x`, `y`) heading ANYWHERE NEAR (`hx`, `hy`)? The planner's form of
/// `drivable` (G24): the edge's own heading, and that heading turned atan(1/2), 26.6 degrees,
/// either way -- (2h - h', 2h' + h) and (2h + h', 2h' - h), h' the heading's left normal.
///
/// WHY A CONE (his map, his recording): the planner judges an edge along the grid -- due north,
/// due north-east -- but a unit does not drive along the grid. It steers from WHERE IT IS in its
/// tile at the centre of the next waypoint, and follows its route to within half a tile; half a
/// tile off the line one tile from the point it steers at is atan(1/2) off the edge's heading. On
/// a face drivable only in a narrow cone -- his tile (10, 34): a climb due north, a wall nine
/// degrees west of it; his (60, 35): a wall due north, a climb due north-east -- the route was a
/// knife edge. The planner laid it, the mover refused the heading the unit actually had, the unit
/// was off its leg, planned again, and again, until `kReplanBudget` ended its order (`NoProgress`):
/// "a lot of vehicles get stuck". A route over such a face is no route; the cone makes it none, and
/// the planner goes round the mountain instead of over its knife edge.
///
/// The mover is not changed: the wall is still `drivable`'s, asked at the heading the unit has.
template <class Height>
[[nodiscard]] bool drivable_cone(const Height& height, int x, int y, int hx, int hy) {
    return drivable(height, x, y, hx, hy) && drivable(height, x, y, (2 * hx) - hy, (2 * hy) + hx)
           && drivable(height, x, y, (2 * hx) + hy, (2 * hy) - hx);
}

/// True when the edge (x, y) -> (nx, ny) is NOT open: the face it drives into is a wall that way
/// (`drivable` -- THE rule, the very question the mover asks, so the planner never opens an edge
/// the mover will not drive), or the face it leaves beats a unit heading that way so it never gets
/// there (the same question, of the tile it stands on), or -- a diagonal -- either face beside the
/// corner it cuts is a wall along it (the same question again), or the tile it leaves holds the
/// unit and the edge is not the way the slope runs (unless `free_exit`: the unit's own tile).
/// `height(x, y)` and `way(x, y)` are the ground's heights and `slide_way_of`, handed in so the
/// planner can cache them and a one-off check need not.
template <class Height, class Way>
[[nodiscard]] bool edge_blocked(const Height& height, const Way& way, int x, int y, int nx, int ny,
                                bool free_exit = false) {
    const auto open
        = [&](int tx, int ty, int hx, int hy) { return drivable_cone(height, tx, ty, hx, hy); };
    if (!open(nx, ny, nx - x, ny - y)) {
        return true; // a wall: the face beyond beats an engine heading near that way
    }
    if (!open(x, y, nx - x, ny - y)) {
        return true; // uphill too steep: the face it stands on beats an engine heading near that
                     // way
    }
    // NO CORNER CUTTING past a wall (G6): a diagonal passes through the corner it cuts, and a unit
    // following it to within half a tile crosses the two faces beside that corner -- so they must
    // not beat an engine heading along the diagonal either, as the two tiles beside it must be
    // enterable (`plan_route`). Without this the turret of GoAround's reported case was led
    // across the corner of the ramp's flank, (17, 27): a face rising 50 a tile south, 42 along
    // its diagonal, that held it there until its order gave up.
    if (nx != x && ny != y && (!open(nx, y, nx - x, ny - y) || !open(x, ny, nx - x, ny - y))) {
        return true;
    }
    if (free_exit) {
        return false; // the tile the unit already stands on: it sets off whichever way it can
    }
    const std::array<int, 2> run = way(x, y);
    return (run[0] != 0 || run[1] != 0) && (nx - x != run[0] || ny - y != run[1]);
}

/// Does the straight line between two tile centers stay on enterable ground? Sampled at half-tile
/// steps in integers; the local steering layer handles anything grazing a rim. `cliff(from, to)` is
/// asked for each edge the line crosses from one tile into the next (a diagonal step included), so
/// a line does not cut across a cliff the mover would refuse. `avoid(x, y)` names tiles the line
/// may not pass through at all (other than its own two ends): the clearance the planner keeps from
/// ground that throws a unit off.
template <class Ground, class Cliff, class Avoid>
[[nodiscard]] bool line_clear(const Ground& ground, TileXY a, TileXY b, const Cliff& cliff,
                              const Avoid& avoid) noexcept {
    const int dx = static_cast<int>(b.x) - a.x;
    const int dy = static_cast<int>(b.y) - a.y;
    const int n = 2 * std::max(std::abs(dx), std::abs(dy));
    if (n == 0) {
        return true;
    }
    int last_x = a.x;
    int last_y = a.y;
    for (int i = 0; i <= n; ++i) {
        const int cx = (2 * a.x + 1) * n + 2 * dx * i; // in units of 1 / (2n) tile
        const int cy = (2 * a.y + 1) * n + 2 * dy * i;
        const int tile_x = cx / (2 * n);
        const int tile_y = cy / (2 * n);
        if (ground.factor(tile_x, tile_y) == 0) {
            return false;
        }
        if ((tile_x != last_x || tile_y != last_y) && cliff(last_x, last_y, tile_x, tile_y)) {
            return false;
        }
        const bool end = (tile_x == a.x && tile_y == a.y) || (tile_x == b.x && tile_y == b.y);
        if (!end && avoid(tile_x, tile_y)) {
            return false;
        }
        last_x = tile_x;
        last_y = tile_y;
    }
    return true;
}

} // namespace route_detail

/// WHAT A PLAN HAS WORKED OUT ABOUT THE GROUND (G61), kept so that it is worked out once. Every
/// answer here is a function of the ground and the tile alone -- never of where a plan starts or
/// how far it may search -- so plans over THE SAME GROUND may share one and ask the ground each
/// question once between them. A round of plans round a friend (`plan_round_friends`: the way
/// round from the unit's tile, from each of the eight beside it, at each budget tier) is ten
/// searches over one ground; on his map each of the ten asked `ground.factor` (a scan of every
/// unit for a building on the tile) about 24 times a closed tile and worked every slope and press
/// out afresh, which was 78% of a 4.6 s first step. A cache must never outlive its ground, nor be
/// shared between two (the friends a route goes round are part of the ground).
struct PlanCache {
    std::vector<std::int64_t> factor;       ///< -1 unknown, else `ground.factor` (never negative)
    std::vector<std::int16_t> heights;      ///< the tile's height, when `height_known`
    std::vector<std::uint8_t> height_known; ///< 0 unknown, 1 known
    std::vector<std::uint8_t> slide_known;  ///< 0 unknown, else 1 + (way_x + 1) * 3 + (way_y + 1)
    std::vector<std::uint8_t> near_known;   ///< 0 unknown, 1 clear, 2 beside a holding tile
    std::vector<std::int16_t> press_known; ///< -1 unknown, else what the press costs a step onto it
    /// The edges (`route_detail::edge_blocked`) out of a tile, one bit each by direction
    /// ((dy + 1) * 3 + dx + 1): asked once, and what it said. Never the unit's own tile's exits
    /// (`free_exit`), which are the one answer that depends on where a plan starts.
    std::vector<std::uint16_t> edge_known;
    std::vector<std::uint16_t> edge_walled;
    /// What the plans given this cache COST, in the unit a search is bounded in (G62): how many
    /// searches ran and how many tiles they closed between them. Output only; no plan reads them.
    std::uint64_t searches{};
    std::uint64_t expanded{};
};

namespace route_detail {
/// A ground asked through a memo: `factor` answers from the function it holds. What `line_clear`
/// is handed so the smoothing of a path asks the cache and not the ground again.
template <class Factor> struct FactorOf {
    Factor ask; // a lambda of references: cheap to hold, and no reference member
    [[nodiscard]] std::int64_t factor(int x, int y) const noexcept { return ask(x, y); }
};
} // namespace route_detail

/// Deterministic integer A* over the tiles, using THE mover's passability: `ground.factor(x, y)`
/// is zero for a tile that cannot be entered. Eight-connected, no corner cutting (a diagonal needs
/// both orthogonal neighbours open), cost 10 per straight step and 14 per diagonal, and the open
/// set is ordered by lowest f, then lowest h, then lowest x, then lowest y -- no tie is left to
/// chance, so every platform finds the same route.
///
/// THE MOVER'S OWN RULE for an edge (a ground that knows heights): an edge is open when neither the
/// face it leaves nor the face it enters beats an engine heading along it (`drivable`, the one rule
/// the mover asks too: the wall is the press's), and a tile the slope will not let a unit hold (a
/// parked drift past half its step: `slide_way_of`) is left only the way the slope runs. A route
/// that ignores the second leads a unit onto a ramp's edge row, which throws it off: the stall
/// this answers.
///
/// A GOAL THAT CANNOT BE ENTERED (a building's centre, a unit standing on solid ground) is not a
/// failure: the plan ends at ground that can be, within one tile of the nearest such ground to the
/// goal on any side, and the unit's own stopping rule (weapon range, build reach) takes it from
/// there. Only a goal with NO enterable ground within `kGoalSearchTiles`, or one the grid cannot
/// reach, is `NoRoute`.
///
/// On success `route` holds the corners of the line-of-sight-smoothed path (the start excluded, the
/// goal last) and true is returned. On failure `route` is left with no waypoints, `failure` says
/// why (`NoRoute`, or `Budget` for a bounded search that ran out), and false is returned. The plan
/// takes no speed: which edge is a wall (`drivable`) and which tile the press holds a unit on
/// (`slide_way_of`) are the same for every unit.
///
/// `max_expanded` bounds the search: a plan that has closed that many tiles without reaching the
/// goal set, with tiles still open, gives up as `Budget` (G24) -- a way may exist beyond the bound
/// -- and one that ran out of tiles to open first is `NoRoute`, whatever the bound. Unbounded by
/// default -- every plan a unit makes for an order searches the whole grid, as it always has; the
/// bound is for a plan made in passing (G13's way round a friend, `kDetourTiers`), which must not
/// cost a search of the whole map each time a crowd hems a unit in.
///
/// `shared` (G61, `PlanCache`) is where the plan keeps what it learns of the ground: null, the plan
/// keeps it to itself; a cache handed in is filled, and used, by every plan given it -- which must
/// all be over the same ground. It changes what the plan COSTS (each tile asked of the ground once)
/// and never what it finds.
template <class Ground>
[[nodiscard]] bool plan_route(const Ground& ground, TileXY start, TileXY goal, Route& route,
                              int max_expanded = 0x7FFFFFFF, PlanCache* shared = nullptr) {
    using route_detail::in_map;
    constexpr int kCells = kRouteTiles * kRouteTiles;
    constexpr int kStraight = 10;
    constexpr int kDiagonal = 14;
    constexpr int kInf = 0x7FFFFFFF;
    constexpr int kClearance = 12; ///< what a step beside ground that throws a unit off costs

    route.count = 0;
    route.next = 0;
    route.partial = false;
    route.goal = goal;
    route.from = start;
    route.has_goal = true;
    route.age = 0;
    route.failure = RouteFailure::None;
    route.stall_ticks = 0;

    const auto index = [](int x, int y) { return y * kRouteTiles + x; };

    // THE WALL (M1, G6) AND THE SLOPE: where the ground knows heights, a face the press beats an
    // engine on is a wall to the mover (`plan_step` asks `drivable`), so it is a wall here too, by
    // the same call -- or a route
    // would lead a unit up to a face it will not climb and leave it there. Each tile's height and
    // slide way are worked out once. The press WEIGHS the route since G31 (`press_cost_of`: a tile
    // costs its press as a fraction of a step more -- it was a declared simplification that the
    // planner took the straightest way, and the straightest way was a crest), and a tile the press
    // will not let the unit hold is left only the way the press runs: the edge rows of a ramp are
    // not part of the ramp. And a route keeps a tile's
    // clearance from such ground (`near_hold`): a unit follows a line to within half a tile, and
    // one that clips a rim is thrown off it.
    PlanCache local;
    PlanCache& cache = shared != nullptr ? *shared : local;
    if (cache.factor.empty()) {
        cache.factor.assign(kCells, -1);
        if constexpr (HasHeights<Ground>) {
            cache.heights.assign(kCells, 0);
            cache.height_known.assign(kCells, 0);
            cache.slide_known.assign(kCells, 0);
            cache.near_known.assign(kCells, 0);
            cache.press_known.assign(kCells, -1);
            cache.edge_known.assign(kCells, 0);
            cache.edge_walled.assign(kCells, 0);
        }
    }
    ++cache.searches;
    std::vector<std::int16_t>& heights = cache.heights;
    std::vector<std::uint8_t>& height_known = cache.height_known;
    std::vector<std::uint8_t>& slide_known = cache.slide_known;
    std::vector<std::uint8_t>& near_known = cache.near_known;
    std::vector<std::int16_t>& press_known = cache.press_known;
    // What the ground says of a tile's passability, asked once a tile (G61).
    const auto factor_at = [&](int x, int y) -> std::int64_t {
        if (!in_map(x, y)) {
            return ground.factor(x, y);
        }
        std::int64_t& known = cache.factor[static_cast<std::size_t>(index(x, y))];
        if (known < 0) {
            known = ground.factor(x, y);
        }
        return known;
    };
    const auto height_at = [&](int x, int y) -> int {
        if constexpr (HasHeights<Ground>) {
            if (!in_map(x, y)) {
                return ground.height(x, y); // a face's far corners, past the last row: not cached
            }
            const int at = index(x, y);
            if (height_known[at] == 0) {
                heights[at] = static_cast<std::int16_t>(ground.height(x, y));
                height_known[at] = 1;
            }
            return heights[at];
        } else {
            return 0;
        }
    };
    const auto slide_way = [&](int x, int y) -> std::array<int, 2> {
        if constexpr (HasHeights<Ground>) {
            if (!in_map(x, y)) {
                return {0, 0};
            }
            const int at = index(x, y);
            if (slide_known[at] == 0) {
                const std::array<int, 2> way = route_detail::slide_way_of(ground, x, y);
                slide_known[at] = static_cast<std::uint8_t>(1 + (way[0] + 1) * 3 + (way[1] + 1));
            }
            const int code = slide_known[at] - 1;
            return {code / 3 - 1, code % 3 - 1};
        } else {
            return {0, 0};
        }
    };
    const auto near_hold = [&](int x, int y) -> bool {
        if constexpr (HasHeights<Ground>) {
            const int at = index(x, y);
            if (near_known[at] == 0) {
                bool beside = false;
                for (int oy = -1; oy <= 1 && !beside; ++oy) {
                    for (int ox = -1; ox <= 1; ++ox) {
                        const std::array<int, 2> way = slide_way(x + ox, y + oy);
                        if ((ox != 0 || oy != 0) && (way[0] != 0 || way[1] != 0)) {
                            beside = true;
                            break;
                        }
                    }
                }
                near_known[at] = beside ? 2 : 1;
            }
            return near_known[at] == 2;
        } else {
            return false;
        }
    };
    // What the press costs a step onto tile (x, y) -- `route_detail::press_cost_of`, once a tile.
    const auto press_cost = [&](int x, int y) -> int {
        if constexpr (HasHeights<Ground>) {
            const int at = index(x, y);
            if (press_known[at] < 0) {
                press_known[at] = static_cast<std::int16_t>(
                    route_detail::press_cost_of(ground, x, y, kStraight));
            }
            return press_known[at];
        } else {
            return 0;
        }
    };
    // True when the edge (x, y) -> (nx, ny) is NOT open to this unit.
    const auto cliff = [&](int x, int y, int nx, int ny) -> bool {
        if constexpr (HasHeights<Ground>) {
            if (x == start.x && y == start.y) {
                return route_detail::edge_blocked(height_at, slide_way, x, y, nx, ny, true);
            }
            if (!in_map(x, y) || std::abs(nx - x) > 1 || std::abs(ny - y) > 1) {
                return route_detail::edge_blocked(height_at, slide_way, x, y, nx, ny, false);
            }
            const auto at = static_cast<std::size_t>(index(x, y));
            const auto bit = static_cast<std::uint16_t>(1U << ((ny - y + 1) * 3 + (nx - x + 1)));
            if ((cache.edge_known[at] & bit) == 0) {
                if (route_detail::edge_blocked(height_at, slide_way, x, y, nx, ny, false)) {
                    cache.edge_walled[at] = static_cast<std::uint16_t>(cache.edge_walled[at] | bit);
                }
                cache.edge_known[at] = static_cast<std::uint16_t>(cache.edge_known[at] | bit);
            }
            return (cache.edge_walled[at] & bit) != 0;
        } else {
            return false;
        }
    };
    // The goal set: the goal tile itself when the unit can enter AND HOLD it, else every such tile
    // within one ring of the nearest (the near side of a building, not only the far one). A tile
    // the slope will not let the unit hold (a plateau's rim) is no place to end a drive: it would
    // arrive, be thrown off, and plan the long way back for ever.
    const auto standable = [&](int x, int y) {
        const std::array<int, 2> way = slide_way(x, y);
        return factor_at(x, y) != 0 && way[0] == 0 && way[1] == 0;
    };
    // ...and on the goal's own level: ground a cliff's height away is no nearer in any way that
    // matters, whatever its distance on the grid.
    // ("A cliff's height" is what the wall comes to on one axis face: `steepest_drivable_rise`,
    // read off the press, not a limit of its own.)
    const auto level_with_goal = [&](int x, int y) {
        return std::abs(height_at(x, y) - height_at(goal.x, goal.y)) <= steepest_drivable_rise();
    };
    int reach = 0;
    int wide_reach = 0; // a ring goal's fallback: one ring further, tried when `reach` has no way
    bool want_level = true; // dropped when there is no ground on the goal's level to be had
    route.hold_goal = false;
    route.ring_goal = false;
    if (!standable(goal.x, goal.y)) {
        route.hold_goal = factor_at(goal.x, goal.y) != 0;
        route.ring_goal = !route.hold_goal;
        int nearest = 0;
        for (int pass = 0; pass < 2 && nearest == 0; ++pass) {
            want_level = pass == 0;
            for (int ring = 1; ring <= kGoalSearchTiles && nearest == 0; ++ring) {
                for (int y = goal.y - ring; y <= goal.y + ring && nearest == 0; ++y) {
                    for (int x = goal.x - ring; x <= goal.x + ring; ++x) {
                        if (std::max(std::abs(x - goal.x), std::abs(y - goal.y)) == ring
                            && route_detail::in_map(x, y) && standable(x, y)
                            && (!want_level || level_with_goal(x, y))) {
                            nearest = ring;
                            break;
                        }
                    }
                }
            }
        }
        if (nearest == 0) {
            route.failure = RouteFailure::NoRoute;
            return false;
        }
        reach = nearest;
        wide_reach = nearest + 1;
    }
    const auto in_goal_set = [&](int x, int y) {
        return std::max(std::abs(x - goal.x), std::abs(y - goal.y)) <= reach
               && (reach == 0 || (standable(x, y) && (!want_level || level_with_goal(x, y))));
    };
    const auto heuristic = [&](int x, int y) {
        const int dx = std::max(0, std::abs(x - goal.x) - reach);
        const int dy = std::max(0, std::abs(y - goal.y) - reach);
        return kStraight * (dx + dy) + (kDiagonal - 2 * kStraight) * std::min(dx, dy);
    };

    bool found = false;
    TileXY goal_reached = goal;
    std::vector<int> parent; // the pass that found the way's tree: the path is read back from it
    bool exhausted = false;  // the last pass ran out of GROUND (not of budget) without a way
    // A RING GOAL IS ENDED AS NEAR AS THE GROUND ALLOWS (G39): the tight set first -- the rings of
    // the nearest ground the goal has -- and the one-ring-wider set only when the tight one has no
    // way (a pocket the nearest ground is walled into). The wide set alone ended a drive on its
    // FAR edge, up to four tiles short of a building whose repair reach is six (the
    // factory's then, the service bay's since G155), and a unit that
    // stood there was "arrived" for ever (his tank, 12 000 ticks, hp 20).
    for (int pass = 0; pass < 2 && !found; ++pass) {
        if (pass == 1) {
            if (wide_reach == 0 || exhausted == false) {
                break; // no wider set to try, or the budget (not the ground) ended the tight one
            }
            reach = wide_reach;
        }
        if (in_goal_set(start.x, start.y)) {
            return true; // already there: an empty route that did not fail
        }
        std::vector<int> best(kCells, kInf);
        parent.assign(kCells, -1);
        std::vector<std::uint8_t> closed(kCells, 0);
        // (f, h, x, y): std::tuple orders lexicographically, so the greater-comparator pops the
        // lowest.
        using Node = std::tuple<int, int, int, int>;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;

        best[index(start.x, start.y)] = 0;
        open.emplace(heuristic(start.x, start.y), heuristic(start.x, start.y), start.x, start.y);

        constexpr std::array<std::array<int, 2>, 8> kRing{{
            {0, -1},
            {-1, 0},
            {1, 0},
            {0, 1},
            {-1, -1},
            {1, -1},
            {-1, 1},
            {1, 1},
        }};

        int expanded = 0;
        while (!open.empty() && expanded < max_expanded) {
            const auto [f, h, x, y] = open.top();
            open.pop();
            (void)f;
            (void)h;
            const int here = index(x, y);
            if (closed[here] != 0) {
                continue;
            }
            closed[here] = 1;
            ++expanded;
            ++cache.expanded;
            if (in_goal_set(x, y)) {
                found = true;
                goal_reached = TileXY{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)};
                break;
            }
            for (const auto& d : kRing) {
                const int nx = x + d[0];
                const int ny = y + d[1];
                if (!in_map(nx, ny) || factor_at(nx, ny) == 0 || cliff(x, y, nx, ny)) {
                    continue;
                }
                const bool diagonal = d[0] != 0 && d[1] != 0;
                if (diagonal && (factor_at(x + d[0], y) == 0 || factor_at(x, y + d[1]) == 0)) {
                    continue;
                }
                // Nor may a diagonal graze a tile the slope throws a unit off: it is followed to
                // within half a tile, and the corner of that tile is where it is clipped.
                if (diagonal) {
                    const std::array<int, 2> side_a = slide_way(x + d[0], y);
                    const std::array<int, 2> side_b = slide_way(x, y + d[1]);
                    if (side_a[0] != 0 || side_a[1] != 0 || side_b[0] != 0 || side_b[1] != 0) {
                        continue;
                    }
                }
                const int there = index(nx, ny);
                if (closed[there] != 0) {
                    continue;
                }
                const int cost = best[here] + (diagonal ? kDiagonal : kStraight)
                                 + (near_hold(nx, ny) ? kClearance : 0) + press_cost(nx, ny);
                if (cost < best[there]) {
                    best[there] = cost;
                    parent[there] = here;
                    const int hh = heuristic(nx, ny);
                    open.emplace(cost + hh, hh, nx, ny);
                }
            }
        }
        exhausted = !found && open.empty();
    }
    if (!found) {
        // Out of GROUND (the open set is empty: every tile it can reach is searched) or out of
        // BUDGET (tiles still open, none of them searched): the two say different things.
        route.failure = exhausted ? RouteFailure::NoRoute : RouteFailure::Budget;
        return false;
    }

    // Walk back to the start, then reverse into start -> goal order.
    std::vector<TileXY> path;
    for (int at = index(goal_reached.x, goal_reached.y); at != -1; at = parent[at]) {
        path.push_back(TileXY{static_cast<std::uint8_t>(at % kRouteTiles),
                              static_cast<std::uint8_t>(at / kRouteTiles)});
    }
    std::reverse(path.begin(), path.end());

    // Smooth: from each anchor, go as far along the path as the straight line stays clear.
    std::vector<TileXY> corners;
    std::size_t anchor = 0;
    while (anchor + 1 < path.size()) {
        std::size_t reach = anchor + 1;
        while (reach + 1 < path.size()
               && route_detail::line_clear(route_detail::FactorOf{factor_at}, path[anchor],
                                           path[reach + 1], cliff, near_hold)) {
            ++reach;
        }
        corners.push_back(path[reach]);
        anchor = reach;
    }
    const std::size_t keep = std::min<std::size_t>(corners.size(), kMaxWaypoints);
    for (std::size_t i = 0; i < keep; ++i) {
        route.points.at(i) = corners[i];
    }
    route.count = static_cast<std::uint8_t>(keep);
    route.partial = corners.size() > keep;
    return true;
}

/// Is the straight line from tile `a` to tile `b` one this unit can drive: enterable ground, and
/// no edge the planner would call blocked? The unit steers along exactly this line to its next
/// waypoint, so when it is false the unit has drifted off its route onto a line the route never
/// vouched for, and it should plan again from where it stands.
template <class Ground>
[[nodiscard]] bool route_leg_open(const Ground& ground, TileXY a, TileXY b) {
    const auto height = [&](int x, int y) -> int {
        if constexpr (HasHeights<Ground>) {
            return ground.height(x, y);
        } else {
            return 0;
        }
    };
    const auto way = [&](int x, int y) { return route_detail::slide_way_of(ground, x, y); };
    const auto cliff = [&](int x, int y, int nx, int ny) {
        if constexpr (HasHeights<Ground>) {
            return route_detail::edge_blocked(height, way, x, y, nx, ny, x == a.x && y == a.y);
        } else {
            return false;
        }
    };
    return route_detail::line_clear(ground, a, b, cliff, [](int, int) { return false; });
}

/// G144: IS `goal` SEALED OFF from `start` -- inside a pocket of ground that `start` is not in?
/// Searched BACKWARDS from the goal, over the planner's own edges (`edge_blocked`, no corner cut),
/// closing at most `budget` tiles. True only when the search ran out of GROUND, so true means there
/// is no route; false means there may be one. (The planner's grazing rule for diagonals is left
/// out: that only makes the pocket larger, never the answer wrong.)
///
/// WHY: a plan to such a goal searches every tile the unit can reach before it says `NoRoute` --
/// measured at about a SECOND on the proving ground, in Release -- and a deploy that tries again
/// asks every `kDeployRetryTicks`. The pocket round the goal is the small side: a post walled in by
/// eight plants is sixteen tiles.
template <class Ground>
[[nodiscard]] bool sealed_off(const Ground& ground, TileXY goal, TileXY start, int budget) {
    const auto index = [](int x, int y) { return (static_cast<std::size_t>(y) * kRouteTiles) + x; };
    const auto height = [&](int x, int y) -> int {
        if constexpr (HasHeights<Ground>) {
            return ground.height(x, y);
        } else {
            return 0;
        }
    };
    const auto way = [&](int x, int y) { return route_detail::slide_way_of(ground, x, y); };
    std::vector<std::uint8_t> seen(index(0, kRouteTiles), 0);
    std::vector<TileXY> open{goal};
    seen.at(index(goal.x, goal.y)) = 1;
    for (std::size_t at = 0; at < open.size(); ++at) {
        const TileXY here = open.at(at);
        if (here == start || at >= static_cast<std::size_t>(budget)) {
            return false;
        }
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int x = here.x + dx;
                const int y = here.y + dy;
                if ((dx == 0 && dy == 0) || !route_detail::in_map(x, y)
                    || seen.at(index(x, y)) != 0) {
                    continue;
                }
                const bool from_start = x == start.x && y == start.y;
                if ((!from_start && ground.factor(x, y) == 0)
                    || (dx != 0 && dy != 0
                        && (ground.factor(x, here.y) == 0 || ground.factor(here.x, y) == 0))) {
                    continue;
                }
                if constexpr (HasHeights<Ground>) {
                    if (route_detail::edge_blocked(height, way, x, y, here.x, here.y, from_start)) {
                        continue;
                    }
                }
                seen.at(index(x, y)) = 1;
                open.push_back(TileXY{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)});
            }
        }
    }
    return true;
}

/// The unit has been thrown off the leg `a` -> `b` once too often (`kReplanBudget`): shun the
/// tiles that leg crosses -- the place that threw it -- at most `kShunTiles` of them, the ones
/// nearest where it `stands` (Chebyshev, then the order along the leg), never `stands` itself nor
/// the leg's far end when that is the `goal` (a unit can always be sent to where it was sent).
/// The tiles are stepped as `line_clear` steps a leg: half a tile at a time.
inline void shun_leg(Shuns& shuns, TileXY a, TileXY b, TileXY stands, TileXY goal,
                     std::uint32_t now) {
    std::vector<TileXY> crossed;
    const int dx = static_cast<int>(b.x) - a.x;
    const int dy = static_cast<int>(b.y) - a.y;
    const int n = 2 * std::max(std::abs(dx), std::abs(dy));
    for (int i = 0; i <= n && n > 0; ++i) {
        const int cx = (((2 * a.x) + 1) * n + (2 * dx * i)) / (2 * n);
        const int cy = (((2 * a.y) + 1) * n + (2 * dy * i)) / (2 * n);
        const TileXY t{static_cast<std::uint8_t>(cx), static_cast<std::uint8_t>(cy)};
        if (t == stands || t == goal
            || std::find(crossed.begin(), crossed.end(), t) != crossed.end()) {
            continue;
        }
        crossed.push_back(t);
    }
    const auto reach = [&](TileXY t) {
        return std::max(std::abs(static_cast<int>(t.x) - stands.x),
                        std::abs(static_cast<int>(t.y) - stands.y));
    };
    std::stable_sort(crossed.begin(), crossed.end(),
                     [&](TileXY l, TileXY r) { return reach(l) < reach(r); });
    for (std::size_t i = 0; i < crossed.size() && i < kShunTiles; ++i) {
        shuns.add(crossed[i], now);
    }
}

/// The tiles of `shuns` still live at `now`, but never `here` (where a plan starts) nor `goal`:
/// what a plan goes round besides the friends' bodies.
[[nodiscard]] inline std::vector<TileXY> live_shuns(const Shuns& shuns, TileXY here, TileXY goal,
                                                    std::uint32_t now) {
    std::vector<TileXY> tiles;
    for (const Shun& shun : shuns.ring) {
        if (shun.until > now && !(shun.tile == here) && !(shun.tile == goal)) {
            tiles.push_back(shun.tile);
        }
    }
    return tiles;
}

/// THE NO-PROGRESS RULE, for a unit that is driving: one tick of it. The unit's position (raw) is
/// compared with the anchor it last left; inside a circle of `kStallRadiusTiles` for `kStallTicks`
/// ticks it is stuck -- however it is moving inside the circle, standing, pacing or jittering --
/// and the failure is named (`NoProgress`) and returned true. Leaving the circle moves the anchor.
[[nodiscard]] inline bool route_stalled(Route& route, std::int32_t x_raw,
                                        std::int32_t y_raw) noexcept {
    const std::int64_t radius = static_cast<std::int64_t>(kStallRadiusTiles) * Fixed::kOne;
    const std::int64_t dx = static_cast<std::int64_t>(x_raw) - route.anchor_x;
    const std::int64_t dy = static_cast<std::int64_t>(y_raw) - route.anchor_y;
    if (route.stall_ticks == 0 || dx * dx + dy * dy >= radius * radius) {
        route.anchor_x = x_raw;
        route.anchor_y = y_raw;
        route.stall_ticks = 1;
        return false;
    }
    if (++route.stall_ticks < kStallTicks) {
        return false;
    }
    route.failure = RouteFailure::NoProgress;
    return true;
}

/// Whether the stall has lasted long enough for this order's route to be planned again (G33): in
/// the circle `kStallReplanTicks`, and the order has replans left. Counts the replan it grants.
[[nodiscard]] inline bool stall_wants_replan(Route& route) noexcept {
    if (route.stall_ticks < kStallReplanTicks || route.stall_replans >= kStallReplanBudget) {
        return false;
    }
    ++route.stall_replans;
    return true;
}

/// REAL PROGRESS REFILLS THE BUDGET (G113). The no-progress circle is fooled by a unit that lurches
/// a hair over a tile every few hundred ticks (his builder, 54 minutes): it was never "stalled" to
/// the rule, yet it never got any nearer. So the budget is not spent for good: a unit that comes a
/// whole tile (`kStallProgressRaw`) nearer its goal than it has ever been this order gets its
/// replans back. Distance, not the circle -- a wobble, or a lurch to and fro, is not nearer.
inline constexpr std::int32_t kStallProgressRaw = Fixed::kOne;

/// One tick of it: `dist_raw` is the unit's distance to the goal it serves. The first look sets
/// the mark; after that the mark only ever moves nearer, a tile at a time.
inline void note_progress(Route& route, std::int64_t dist_raw) noexcept {
    const std::int32_t here = static_cast<std::int32_t>(std::max<std::int64_t>(dist_raw, 1));
    if (route.closest_raw == 0) {
        route.closest_raw = here;
    } else if (here + kStallProgressRaw <= route.closest_raw) {
        route.closest_raw = here;
        route.stall_replans = 0;
        route.turned_back = 0;
    }
}

/// A STALL MUST NOT END IN SILENCE (G113). The replans are spent and the unit has sat in its
/// circle `kStallReplanTicks` again: nothing it can ask for will move it, and standing there for
/// ever is the one outcome nobody can notice. The order ends with the failure named `NoRoute`
/// (what the trace and the log already report). Returns true, and sets the failure, when so.
[[nodiscard]] inline bool stall_gives_up(Route& route) noexcept {
    if (route.stall_ticks < kStallReplanTicks || route.stall_replans < kStallReplanBudget) {
        return false;
    }
    route.failure = RouteFailure::NoRoute;
    return true;
}

/// G142, ONE TICK of a build order's no-progress count: `nearer` is a whole tile nearer than ever
/// (`note_progress` moved the mark), `waypoint` a waypoint reached this tick. Either restarts the
/// count; a tile nearer than ever also gives the replans back. Not `stall_ticks`: that counter is
/// re-anchored every time the unit lurches out of its circle, which is the whole defect.
inline void build_tick(Route& route, bool nearer, bool waypoint) noexcept {
    if (nearer) {
        route.build_replans = 0;
        route.build_pushes = 0;
    }
    if (nearer || waypoint) {
        route.no_progress_ticks = 0;
    } else if (route.no_progress_ticks < 0xFFFF) {
        ++route.no_progress_ticks;
    }
}

/// G142: the mover refused the WANTED step onto impassable ground, at `tile`. True when the route
/// is to be planned again (and that plan is counted): `kBuildPushTicks` refusals since the last,
/// with replans left.
[[nodiscard]] inline bool build_push_wants_replan(Route& route, TileXY tile) noexcept {
    route.blocked_known = true;
    route.blocked_x = tile.x;
    route.blocked_y = tile.y;
    if (++route.build_pushes < kBuildPushTicks) {
        return false;
    }
    route.build_pushes = 0;
    if (route.build_replans >= kBuildReplans) {
        return false;
    }
    ++route.build_replans;
    return true;
}

/// G142: the replans are spent and the builder has come no nearer for `kBuildStallTicks`: the order
/// ends, `NoRoute`. True, with the failure set, when so.
[[nodiscard]] inline bool build_gives_up(Route& route) noexcept {
    if (route.build_replans < kBuildReplans || route.no_progress_ticks < kBuildStallTicks) {
        return false;
    }
    route.failure = RouteFailure::NoRoute;
    return true;
}

/// G144: A DEPLOY ORDER'S PATIENCE, a turret's. NOT hashed and in no dump, as G142's counters are
/// not: every change of it follows from hashed state and the order log a dump carries, and what it
/// decides (a plan, the order's end) is hashed.
struct DeployPatience {
    std::uint16_t wait{};       ///< ticks left standing before the next plan; zero: not waiting
    std::uint8_t retries{};     ///< plans made again IN A ROW (`kDeployRetries`)
    std::int32_t closest_raw{}; ///< the nearest this order has come to its spot (0: not yet looked)
};

/// G144, one tick of it. THE ONE THING THAT GIVES THE RETRIES BACK, besides a new order: the turret
/// came a whole tile (`kStallProgressRaw`) nearer its spot than it has been under this order. Its
/// own mark, not `Route::closest_raw`: that one starts over with every retry, so a turret pacing to
/// and fro would look like one getting there.
inline void deploy_progress(DeployPatience& patience, std::int64_t dist_raw) noexcept {
    const std::int32_t here = static_cast<std::int32_t>(std::max<std::int64_t>(dist_raw, 1));
    if (patience.closest_raw == 0) {
        patience.closest_raw = here;
    } else if (here + kStallProgressRaw <= patience.closest_raw) {
        patience.closest_raw = here;
        patience.retries = 0;
    }
}

/// Squared distance from a point to the segment a-b, all in 1/256 tiles (so nothing overflows).
[[nodiscard]] constexpr std::int64_t point_segment_dist2(std::int64_t px, std::int64_t py,
                                                         std::int64_t ax, std::int64_t ay,
                                                         std::int64_t bx,
                                                         std::int64_t by) noexcept {
    const std::int64_t abx = bx - ax;
    const std::int64_t aby = by - ay;
    const std::int64_t len2 = abx * abx + aby * aby;
    std::int64_t cx = ax;
    std::int64_t cy = ay;
    if (len2 != 0) {
        const std::int64_t dot = (px - ax) * abx + (py - ay) * aby;
        if (dot >= len2) {
            cx = bx;
            cy = by;
        } else if (dot > 0) {
            cx = ax + abx * dot / len2;
            cy = ay + aby * dot / len2;
        }
    }
    return (px - cx) * (px - cx) + (py - cy) * (py - cy);
}

} // namespace protekt::sim

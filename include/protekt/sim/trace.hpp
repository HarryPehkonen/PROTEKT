#pragma once

#include <cstdint>
#include <string>

#include "protekt/sim/sim.hpp"

namespace protekt::sim {

/// THE TRACE'S LINE (G30): what one unit did in one tick, as text -- the form `protekt-sim --dump F
/// --trace-unit N` writes, one line per tick, so a person reads where a unit stopped making
/// headway and a script greps it. `key=value` fields in a fixed order, positions and velocities in
/// tiles to four decimals (integer arithmetic only: the same bytes on every machine):
///
///   t=<tick> u=<id> <kind> stance=<stance> pos=<x>,<y> tile=<tx>,<ty> v=<vx>,<vy> moved=<dx>,<dy>
///   drift=<dx>,<dy> under=<a,b/c,d> route=<next>/<count> wp=<tx>,<ty>|- from=<tx>,<ty>
///   goal=<tx>,<ty>|- leg=open|shut|- age=<a> stall=<n> strays=<n> fail=<name> replan=0|1
///   shunned=<n> beats=<n> order=<x>,<y> target=<id> mover=asked|idle step=<stage that landed>|none
///   refused=[<one entry per refused step>]
///
/// `drift` is `moved` less `v`: what the SLOPE's press and the terrain did to the step the unit was
/// carried by (the commanded step is `v`) -- a unit driving north-west and drifting south-east is
/// being pushed back. `under` is the four corner heights of the tile it stands on.
///
/// `wp` is the waypoint `next` names (the one being driven at; `-` once the route is spent). `leg`
/// is the PLANNER'S view of the straight way from the unit's tile to that waypoint
/// (`route_leg_open`, read in `update_route`): `shut` is NOT the mover refusing anything (that is
/// `refused`) and not the planner and the mover disagreeing (G31 measured it) -- it is the unit
/// standing where the route's line no longer is: the press carried it off the line onto a tile
/// from which the straight way to the waypoint is not drivable. Once the route is `kReplanMinTicks`
/// old `update_route` counts a stray (`strays`) and plans again from where the unit stands. It is
/// read after that and before the unit moves, so the tick that planned again shows the NEW route's
/// leg (`replan=1`, `strays` one higher); the leg that caused it was judged from where the tick
/// before had carried the unit, and is not on any line. `step` is which attempt of `plan_step` the
/// mover took: want, slide_x, slide_y, detour_want, detour, escape.
///
/// A refusal entry is `<stage>:<reason>@<tx>,<ty>(<hx>,<hy>)`, the reason the mover's own word --
/// `impassable` (`Ground::factor` is zero: a crater, a building, a solid tile, the edge) or
/// `drivable` (the tile's face is a wall along that heading: `drivable`, the press beats the
/// engine; its four corner heights follow as `h=a,b/c,d`, the wall being a rise of more than
/// `steepest_drivable_rise()` a tile straight on, less across) -- the tile whose ground said no and
/// the heading asked, in tiles per tick. A friend in the way is `friend:<id>:round|waited|shoved`.
/// An order that ends undone says so once: `gave_up:blocked_by:<id>`, or `gave_up:ground` (G185).
[[nodiscard]] std::string trace_line(const UnitTick& tick, std::uint64_t seed);

/// The mover's words, for a reader and for a test.
[[nodiscard]] const char* to_string(Refusal why) noexcept;
[[nodiscard]] const char* to_string(StepStage stage) noexcept;
[[nodiscard]] const char* to_string(FriendWay way) noexcept;
[[nodiscard]] const char* to_string(GoalShove shove) noexcept;
[[nodiscard]] const char* to_string(RouteFailure failure) noexcept;

/// G133: ONE LINE for a `ScavengeNote`, the form `--script-trace` carries (the caller prefixes
/// `[tick] `). Integers only: the distance is in tenths of a tile, so `24` is 2.4 tiles.
///   scavenge unit 12 waiting at pile (95,215): 24 tenths of a tile away, ...
///   scavenge unit 12 emergency reach: took the piece at (95,215) from 24 tenths of a tile ...
/// It says what the sim MEASURED -- whether the pile's tile is standable, who stands on it, whether
/// the planner failed -- and nothing it did not.
[[nodiscard]] std::string scavenge_note_line(const ScavengeNote& note);

/// G137: ONE LINE for a `DeployNote`, the form `--script-trace` carries (the caller prefixes
/// `[tick] `):
///   deploy refused: footprint blocked by unit 16: unit 21 at tile (129,235), goes to (128,235)
///   deploy refused: footprint blocked by unit 16: unit 21 at tile (129,235), no free footprint ...
/// and G144's, for a turret whose drive to its spot failed:
///   deploy retry 3 of 24: unit 23 at tile (128,236) plans again for (129,235), the last drive
///   ended no_route deploy refused: unit 23 at tile (128,236) could not reach (129,235) (no_route)
///   after 24 retries in a row: the order ends deploy refused: the spot (129,235) is built over by
///   unit 40: unit 23 at tile (128,236): the order ends
[[nodiscard]] std::string deploy_note_line(const DeployNote& note);

/// G142: ONE LINE for a `BuildNote`, the form `--script-trace` carries (the caller prefixes
/// `[tick] `):
///   build given up: unit 12 cannot reach site 31 at tile (24,39): could not enter tile (26,43),
///   3 replans spent, no nearer for 300 ticks: the order ends, the site stays to be cancelled
[[nodiscard]] std::string build_note_line(const BuildNote& note);

/// G187: ONE LINE for a `StanceNote`, the form `--script-trace` carries (the caller prefixes
/// `[tick] `):
///   stance: turret 12 ignores the side's "seek": a turret stands
///   stance: turret 12 ignores its group's "seek": a turret stands
[[nodiscard]] std::string stance_note_line(const StanceNote& note);

/// G195: ONE LINE for a `RepairNote`, the form `--script-trace` carries (the caller prefixes
/// `[tick] `):
///   repair: truck 12 turns to face tank 7
[[nodiscard]] std::string repair_note_line(const RepairNote& note);

} // namespace protekt::sim

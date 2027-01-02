#include "protekt/sim/projectile.hpp"

#include "protekt/sim/pellets.hpp"
#include "protekt/sim/spec.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>

namespace protekt::sim {

namespace {

// The last representable position: just inside the map's far edge.
constexpr std::int64_t kMaxPosRaw = static_cast<std::int64_t>(kMapTiles) * Fixed::kOne - 1;

struct Point {
    std::int64_t x;
    std::int64_t y;
    std::int64_t along; ///< how far along the step it is, out of `length2`
    std::int64_t length2;
};

// The point on the segment from (ax, ay) along (dx, dy) nearest to (px, py), and how far along the
// segment it is (`along` out of `length2`, so a caller can find the bolt's height there). Positions
// are inside the map and a step is a fraction of a tile, so every product fits int64.
Point nearest_on_segment(std::int64_t ax, std::int64_t ay, std::int64_t dx, std::int64_t dy,
                         std::int64_t px, std::int64_t py) noexcept {
    const std::int64_t length2 = dx * dx + dy * dy;
    const std::int64_t along = (px - ax) * dx + (py - ay) * dy;
    Point c{ax, ay, 0, length2};
    if (length2 > 0 && along > 0) {
        if (along >= length2) {
            c = Point{ax + dx, ay + dy, length2, length2};
        } else {
            c = Point{ax + dx * along / length2, ay + dy * along / length2, along, length2};
        }
    }
    return c;
}

// Does the straight line from one point in the air to another stay clear of the ground, with a
// little to spare? Points are map positions (raw tiles) and heights (raw height units). The ground
// is looked at four times a tile, a good deal finer than a bolt's half-tile step.
bool line_clears_ground(std::uint64_t seed, std::int64_t ax, std::int64_t ay, std::int64_t az,
                        std::int64_t bx, std::int64_t by, std::int64_t bz) noexcept {
    constexpr std::int64_t kSamplesPerTile = 4;
    constexpr std::int64_t kClearance = std::int64_t{2} * Fixed::kOne; // height units
    const std::int64_t run = isqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
    const std::int64_t samples = std::max<std::int64_t>(1, run * kSamplesPerTile / Fixed::kOne);
    for (std::int64_t i = 1; i < samples; ++i) {
        const Fixed x = Fixed::from_raw(static_cast<std::int32_t>(ax + (bx - ax) * i / samples));
        const Fixed y = Fixed::from_raw(static_cast<std::int32_t>(ay + (by - ay) * i / samples));
        if (ground_height(seed, x, y).raw + kClearance >= az + (bz - az) * i / samples) {
            return false;
        }
    }
    return true;
}

// The same question for a LOB: does the ARC the shell will really fly (its own launch, stepped the
// way the flight steps it -- move, then lose `gravity` of climb) stay clear of the ground until it
// comes within a tile of the target? The one rule for the lob, beside `line_clears_ground` for the
// flat gun; `has_line_from` is where both are asked. Reaching that near is the end of the test: the
// descent onto a target on a hillside ends in the hill, and that is the shot, not a block.
bool arc_clears_ground(const Projectile& shell, std::int64_t aim_x, std::int64_t aim_y,
                       std::uint64_t seed) noexcept {
    constexpr std::int64_t kClearance = std::int64_t{2} * Fixed::kOne; // as line_clears_ground
    constexpr std::int64_t kShort = Fixed::kOne;
    constexpr int kMaxTicks = 256;
    const std::int64_t to_x = aim_x - shell.x.raw;
    const std::int64_t to_y = aim_y - shell.y.raw;
    const std::int64_t run = isqrt(to_x * to_x + to_y * to_y);
    if (run <= kShort) {
        return true;
    }
    std::int64_t x = shell.x.raw;
    std::int64_t y = shell.y.raw;
    std::int64_t z = shell.z.raw;
    std::int64_t vz = shell.vz.raw;
    for (int tick = 0; tick < kMaxTicks; ++tick) {
        x += shell.vx.raw;
        y += shell.vy.raw;
        z += vz;
        vz -= shell.gravity.raw;
        const std::int64_t flown_x = x - shell.x.raw;
        const std::int64_t flown_y = y - shell.y.raw;
        if (isqrt(flown_x * flown_x + flown_y * flown_y) >= run - kShort) {
            return true;
        }
        const Fixed at_x = Fixed::from_raw(static_cast<std::int32_t>(x));
        const Fixed at_y = Fixed::from_raw(static_cast<std::int32_t>(y));
        if (ground_height(seed, at_x, at_y).raw + kClearance >= z) {
            return false;
        }
    }
    return true;
}

// Where within a body standing at (point_x, point_y) a gun at (ax, ay) with its muzzle at `az`
// aims: the lowest point it can see -- the middle, or higher if a rise in the ground would stop a
// bolt on its way to the middle. `clear` says whether any of them was seen; if none was, `z` is the
// highest.
struct AimHeight {
    std::int64_t z;
    bool clear;
};

AimHeight aim_height(std::uint64_t seed, std::int64_t ax, std::int64_t ay, std::int64_t az,
                     std::int64_t point_x, std::int64_t point_y, UnitKind kind) noexcept {
    const std::int64_t stands
        = ground_height(seed, Fixed::from_raw(static_cast<std::int32_t>(point_x)),
                        Fixed::from_raw(static_cast<std::int32_t>(point_y)))
              .raw;
    const std::int64_t low = body_bottom(kind).raw;
    const std::int64_t height = static_cast<std::int64_t>(body_top(kind).raw) - low;
    AimHeight aim{0, false};
    for (const std::int64_t sixteenths : {8, 12, 15}) {
        aim.z = stands + low + height * sixteenths / 16;
        if (line_clears_ground(seed, ax, ay, az, point_x, point_y, aim.z)) {
            aim.clear = true;
            break; // otherwise the last, highest one stands
        }
    }
    return aim;
}

void take_damage(Unit& unit, std::uint16_t damage) noexcept {
    unit.hp = unit.hp > damage ? static_cast<std::uint16_t>(unit.hp - damage) : std::uint16_t{0};
    if (unit.hp == 0) {
        unit.alive = false;
        unit.stance = Stance::Dead;
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
    }
}

// Tracks the bolt's closest approach to the unit it was aimed at, over this tick's step, and says
// whether the bolt has now PASSED it: the nearest point of this step is not the step's end, so the
// distance has stopped falling and is rising again. A bolt that has passed has told its shooter
// everything it can. A target that is gone has nothing left to measure and nothing to pass.
bool track_approach(Projectile& bolt, const std::vector<Unit>& units, std::int64_t from_x,
                    std::int64_t from_y, std::int64_t step_x, std::int64_t step_y) noexcept {
    for (const Unit& unit : units) {
        if (unit.id != bolt.aimed_at) {
            continue;
        }
        if (!unit.alive) {
            return false; // the last approach stands
        }
        const Point c = nearest_on_segment(from_x, from_y, step_x, step_y, unit.x.raw, unit.y.raw);
        const std::int64_t mx = static_cast<std::int64_t>(unit.x.raw) - c.x;
        const std::int64_t my = static_cast<std::int64_t>(unit.y.raw) - c.y;
        const std::int64_t d2 = mx * mx + my * my;
        if (d2 < bolt.closest_d2) {
            bolt.closest_d2 = d2;
            bolt.miss_x = Fixed::from_raw(static_cast<std::int32_t>(mx));
            bolt.miss_y = Fixed::from_raw(static_cast<std::int32_t>(my));
        }
        return c.length2 > 0 && c.along < c.length2;
    }
    return false;
}

// The bolt has passed its target (or expired without having): the shooter adds the miss it saw to
// its aim estimate. The correction is the target's position when the bolt was nearest MINUS the
// bolt's, so it is measured from where the target WAS a flight-time ago: against a steady course it
// lands on the right lead, and against one that has changed it is wrong by exactly the change. That
// staleness is the evasion, not a flaw. It is about the map plane alone: a target's height does
// not evade, so the vertical aim has nothing to learn.
void learn_from(const Projectile& bolt, std::vector<Unit>& units) noexcept {
    if (!bolt.learns || bolt.closest_d2 == INT64_MAX) {
        return;
    }
    for (Unit& shooter : units) {
        if (shooter.id != bolt.shooter) {
            continue;
        }
        if (!shooter.alive || shooter.aim_target != bolt.aimed_at) {
            return; // dead, or it has moved on: one belief at a time, and this is not about it
        }
        std::int64_t x = static_cast<std::int64_t>(shooter.aim_x.raw) + bolt.miss_x.raw;
        std::int64_t y = static_cast<std::int64_t>(shooter.aim_y.raw) + bolt.miss_y.raw;
        const std::int64_t length = isqrt(x * x + y * y);
        if (length > kMaxAimLeadRaw) {
            x = x * kMaxAimLeadRaw / length;
            y = y * kMaxAimLeadRaw / length;
        }
        shooter.aim_x = Fixed::from_raw(static_cast<std::int32_t>(x));
        shooter.aim_y = Fixed::from_raw(static_cast<std::int32_t>(y));
        return;
    }
}

// A splashing bolt has ended at (at_x, at_y): every living unit of either side whose centre is
// within the bolt's splash radius takes its damage, in ascending id (the unit table's order).
// `skip` is the unit a direct hit already hurt.
void splash(const Projectile& bolt, std::int64_t at_x, std::int64_t at_y, const Unit* skip,
            std::vector<Unit>& units, std::vector<Impact>& impacts) noexcept {
    if (bolt.splash_radius.raw <= 0) {
        return;
    }
    const std::int64_t radius2
        = static_cast<std::int64_t>(bolt.splash_radius.raw) * bolt.splash_radius.raw;
    for (Unit& unit : units) {
        if (!unit.alive || &unit == skip || unit.kind == UnitKind::PowerLung) {
            continue; // a Lung is hurt only by a bolt aimed at it (N3), never by what lands near
        }
        const std::int64_t dx = static_cast<std::int64_t>(unit.x.raw) - at_x;
        const std::int64_t dy = static_cast<std::int64_t>(unit.y.raw) - at_y;
        if (dx * dx + dy * dy <= radius2) {
            take_damage(unit, bolt.damage);
            impacts.push_back(Impact{bolt.shooter, unit.id, unit.hp});
        }
    }
}

// A fraction of a step, `num` out of `den` (den > 0): exact, so two moments along one step compare
// without a division.
struct Frac {
    std::int64_t num;
    std::int64_t den;
};

bool earlier(Frac a, Frac b) noexcept { return a.num * b.den < b.num * a.den; }

// Where a step first meets a BUILDING: the moment it is inside the building's footprint (the one
// rectangle that also blocks units and refuses placements) and no higher than its top. A flat bolt
// is at that moment at the edge it came in by. A shell that crosses the footprint ABOVE the top is
// not stopped by the edge: it goes over -- but if it comes down inside the rectangle (its height
// falls to the top before it leaves), it is stopped there, on the roof. `top` is a height in raw
// height units, like `from_z`. Returns false when the step never meets the building.
bool meets_building(const Footprint& site, std::int64_t top, std::int64_t from_x,
                    std::int64_t from_y, std::int64_t from_z, std::int64_t step_x,
                    std::int64_t step_y, std::int64_t step_z, Frac& when) noexcept {
    Frac enters{0, 1};
    Frac leaves{1, 1};
    const auto clip
        = [&](std::int64_t from, std::int64_t step, std::int64_t lo, std::int64_t hi) noexcept {
              if (step == 0) {
                  return from >= lo && from < hi;
              }
              const Frac in = step > 0 ? Frac{lo - from, step} : Frac{from - hi, -step};
              const Frac out = step > 0 ? Frac{hi - from, step} : Frac{from - lo, -step};
              if (earlier(enters, in)) {
                  enters = in;
              }
              if (earlier(out, leaves)) {
                  leaves = out;
              }
              return true;
          };
    constexpr std::int64_t kTile = Fixed::kOne;
    if (!clip(from_x, step_x, site.x * kTile, (site.x + site.width) * kTile)
        || !clip(from_y, step_y, site.y * kTile, (site.y + site.height) * kTile)
        || !earlier(enters, leaves)) {
        // (G37: not `earlier(leaves, enters)`. A step that only TOUCHES the rectangle -- enters and
        // leaves at one moment, as a bolt does that leaves a gun standing on a tile corner, on
        // the rim of a wheeled recycler's disc, and flies away from it -- has not met it.)
        return false;
    }
    when = enters;
    if (from_z + step_z * enters.num / enters.den <= top) {
        return true;
    }
    if (step_z >= 0) {
        return false; // above the roof and not coming down
    }
    const Frac lands{from_z - top, -step_z}; // the moment its height falls to the top
    if (earlier(lands, enters)) {
        return true; // (cannot happen: it was above the top at `enters`) kept for exactness
    }
    if (earlier(leaves, lands)) {
        return false; // it has crossed the whole footprint above the roof
    }
    when = lands;
    return true;
}

} // namespace

bool operator==(const Projectile& a, const Projectile& b) noexcept {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.vx == b.vx && a.vy == b.vy && a.vz == b.vz
           && a.gravity == b.gravity && a.splash_radius == b.splash_radius
           && a.max_travel == b.max_travel && a.shooter == b.shooter && a.side == b.side
           && a.aimed_at == b.aimed_at && a.damage == b.damage && a.age == b.age
           && a.learns == b.learns && a.closest_d2 == b.closest_d2 && a.miss_x == b.miss_x
           && a.miss_y == b.miss_y && a.round == b.round && a.bounces == b.bounces
           && a.resting == b.resting && a.rested == b.rested && a.bounced_off == b.bounced_off
           && a.flown == b.flown && a.weapon == b.weapon;
}

std::int64_t isqrt(std::int64_t n) noexcept {
    if (n <= 0) {
        return 0;
    }
    auto rest = static_cast<std::uint64_t>(n);
    std::uint64_t root = 0;
    std::uint64_t bit = std::uint64_t{1} << 62;
    while (bit > rest) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (rest >= root + bit) {
            rest -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return static_cast<std::int64_t>(root);
}

Fixed ground_height(std::uint64_t seed, Fixed x, Fixed y) noexcept {
    const std::int32_t mask = Fixed::kOne - 1;
    const int tx = x.floor_int();
    const int ty = y.floor_int();
    const std::int64_t fx = x.raw & mask;
    const std::int64_t fy = y.raw & mask;
    const std::int64_t h00 = world::sample(seed, tx, ty).height;
    const std::int64_t h10 = world::sample(seed, tx + 1, ty).height;
    const std::int64_t h01 = world::sample(seed, tx, ty + 1).height;
    const std::int64_t h11 = world::sample(seed, tx + 1, ty + 1).height;
    // Two planes per tile, split along the p00-p11 diagonal, exactly as the scene's mesh is.
    const std::int64_t raw = fx >= fy ? h00 * Fixed::kOne + (h10 - h00) * fx + (h11 - h10) * fy
                                      : h00 * Fixed::kOne + (h01 - h00) * fy + (h11 - h01) * fx;
    return Fixed::from_raw(static_cast<std::int32_t>(raw));
}

Fixed body_bottom(UnitKind /*kind*/) noexcept { return kRideHeight; }

Fixed body_top(UnitKind kind) noexcept {
    const Fixed body = kind == UnitKind::Factory ? kFactoryBodyHeight : kBodyHeight;
    return Fixed::from_raw(kRideHeight.raw + body.raw);
}

Fixed roof_top(UnitKind kind) noexcept {
    if (!has_solid_body(kind)) {
        return body_top(kind);
    }
    return volume_of(kind).top; // ONE height: the volume the mover is stopped by (M5)
}

void retarget_aim(Unit& shooter, UnitId target) noexcept {
    if (shooter.aim_target != target) {
        shooter.aim_x = Fixed::zero();
        shooter.aim_y = Fixed::zero();
        shooter.aim_target = target;
    }
}

namespace {

/// 45 degrees, as a slope: the elevation that throws a lob farthest.
constexpr std::int64_t kHalfwayUp = Fixed::kOne;

/// How high a lob leaving at `slope` (rise per run, Q16.16) is above its muzzle when it has flown
/// `dist` across the map, in height units (Q16.16). The shell crosses the map at its split's speed
/// across plus `along`, the gun's own drive towards the aim point, and steps with the climb it has
/// and then loses `gravity`, so after t ticks it has risen t*climb - g*t*(t-1)/2.
std::int64_t lob_rise_at(const WeaponSpec& weapon, std::int64_t slope, std::int64_t dist,
                         std::int64_t along) noexcept {
    const std::int64_t gravity = weapon.gravity.raw;
    const MortarSplit split = lob_climb(weapon, Fixed::kOne, slope);
    const std::int64_t closing = std::max<std::int64_t>(1, split.across + along);
    const std::int64_t t = std::clamp<std::int64_t>(dist * Fixed::kOne / closing, Fixed::kOne,
                                                    std::int64_t{256} * Fixed::kOne);
    return split.climb * t / Fixed::kOne
           - (gravity * t / Fixed::kOne) * (t - Fixed::kOne) / (std::int64_t{2} * Fixed::kOne);
}

/// The elevation (a slope, Q16.16) at which the weapon's one muzzle speed carries a lob `rise`
/// height units up or down over `dist` tiles of map: the HIGH arc, the steepest shot that gets
/// there, so the shell clears whatever stands between the gun and the target. Two elevations reach
/// a point, one either side of 45 degrees (the rise at `dist` grows with the slope up to the peak
/// and then falls), and the search is bounded above by `cap`: the spec's `arc`, about 76 degrees.
/// (A `cap` of 45 degrees leaves only the LOW arc, which is how a bouncer is thrown.)
/// The boundaries read like this:
///  - past the reach of the muzzle speed (the rise at 45 degrees falls short) it gets 45 degrees,
///    the farthest it throws, not a steeper shot that falls shorter;
///  - when the cap is itself too steep (the rise at `arc` is still over the aim point: a level
///    target nearer than about 6.6 tiles) the high arc lies beyond the cap and every elevation up
///    to it overshoots, so it takes the LOW arc, the steepest one that really comes down there;
///  - when the shot at the cap falls short of the aim point, a bisection between 45 degrees and
///    the cap finds the steepest slope that still reaches it.
std::int64_t lob_slope_to(const WeaponSpec& weapon, std::int64_t cap, std::int64_t dist,
                          std::int64_t rise, std::int64_t along) noexcept {
    const std::int64_t farthest = kHalfwayUp;
    if (lob_rise_at(weapon, farthest, dist, along) < rise) {
        return farthest;
    }
    if (lob_rise_at(weapon, cap, dist, along) < rise) {
        std::int64_t reaches = farthest;
        std::int64_t falls_short = cap;
        while (falls_short - reaches > 1) {
            const std::int64_t mid = reaches + (falls_short - reaches) / 2;
            if (lob_rise_at(weapon, mid, dist, along) < rise) {
                falls_short = mid;
            } else {
                reaches = mid;
            }
        }
        return reaches;
    }
    std::int64_t low = -cap;
    std::int64_t high = farthest;
    if (lob_rise_at(weapon, low, dist, along) >= rise) {
        return low;
    }
    while (high - low > 1) {
        const std::int64_t mid = low + (high - low) / 2;
        if (lob_rise_at(weapon, mid, dist, along) < rise) {
            low = mid;
        } else {
            high = mid;
        }
    }
    return high;
}

/// The round a weapon's shell is: one that bounces if its row says so.
Round round_of(const WeaponSpec& weapon) noexcept {
    return weapon.bounce.count > 0 ? Round::Skip : Round::Contact;
}

/// `launch`, with a lob's elevation held to `cap` (a slope); a flat gun does not read it.
Projectile launch_under(const Unit& shooter, const Unit& target, std::uint16_t damage,
                        std::uint64_t seed, std::int64_t cap) noexcept {
    const WeaponSpec& weapon = gun_of(shooter);
    const bool lob = weapon.gravity.raw > 0;
    // Aim at where the target IS, plus what this gun has learned about how far to lead it.
    const std::int64_t dx
        = static_cast<std::int64_t>(target.x.raw) - shooter.x.raw + shooter.aim_x.raw;
    const std::int64_t dy
        = static_cast<std::int64_t>(target.y.raw) - shooter.y.raw + shooter.aim_y.raw;
    const std::int64_t dist = isqrt(dx * dx + dy * dy);
    Projectile bolt{};
    bolt.weapon = weapon.id;
    bolt.x = shooter.x;
    bolt.y = shooter.y;
    bolt.z = Fixed::from_raw(ground_height(seed, shooter.x, shooter.y).raw + kMuzzleHeight.raw);

    // The speed across the map. A flat gun's is its `bolt_speed`. A lob has one MUZZLE speed, and
    // the elevation splits it between reach and climb (`mortar_climb`, the same split the player's
    // `launch_lob` uses), so its speed across is whatever the elevation that reaches the aim point
    // leaves it; a lob aimed at nothing flies level.
    std::int64_t bolt_speed = weapon.bolt_speed.raw;
    std::int64_t climb = 0;
    if (lob) {
        MortarSplit split = lob_climb(weapon, Fixed::kOne, 0);
        if (dist > 0) {
            // The aim point's height: the ground there plus the middle of the body, since a lob
            // goes OVER the ground between and does not need the straight line the flat guns look
            // for.
            const std::int64_t point_x = static_cast<std::int64_t>(shooter.x.raw) + dx;
            const std::int64_t point_y = static_cast<std::int64_t>(shooter.y.raw) + dy;
            const std::int64_t aim_z
                = ground_height(seed, Fixed::from_raw(static_cast<std::int32_t>(point_x)),
                                Fixed::from_raw(static_cast<std::int32_t>(point_y)))
                      .raw
                  + body_bottom(target.kind).raw
                  + (static_cast<std::int64_t>(body_top(target.kind).raw)
                     - body_bottom(target.kind).raw)
                        / 2;
            // The gun's own drive adds to the shell's speed across the aim point or takes from it,
            // so the flight time is over the real closing speed, not the speed it was aimed at.
            const std::int64_t along = (static_cast<std::int64_t>(shooter.vx.raw) * dx
                                        + static_cast<std::int64_t>(shooter.vy.raw) * dy)
                                       / dist;
            const std::int64_t slope = lob_slope_to(weapon, cap, dist, aim_z - bolt.z.raw, along);
            split = lob_climb(weapon, Fixed::kOne, slope);
        }
        bolt_speed = split.across;
        climb = split.climb;
    }
    // An aim point exactly on the gun has no direction to aim in; due east is as good as any and
    // keeps the answer defined.
    std::int64_t aim_x = bolt_speed;
    std::int64_t aim_y = 0;
    if (dist > 0) {
        aim_x = dx * bolt_speed / dist;
        aim_y = dy * bolt_speed / dist;
    }
    bolt.vx = Fixed::from_raw(static_cast<std::int32_t>(aim_x + shooter.vx.raw));
    bolt.vy = Fixed::from_raw(static_cast<std::int32_t>(aim_y + shooter.vy.raw));
    bolt.gravity = weapon.gravity;
    bolt.splash_radius = weapon.splash_radius;
    bolt.max_travel = weapon.max_travel;

    if (lob) {
        bolt.vz = Fixed::from_raw(static_cast<std::int32_t>(climb));
    } else if (dist > 0) {
        // The vertical aim is exact: the aim POINT is on the ground it is over, and a body stands
        // on it. With no estimate that is the target where it really stands; with one, it is where
        // the target is expected to be, at the height the ground has THERE, so a target walking up
        // a slope is aimed at on the slope. There is no vertical estimate to learn or to be wrong:
        // the height follows from the horizontal aim. Within the body the gun takes the lowest
        // point it can see -- the middle, or higher if a rise in the ground would stop a bolt on
        // its way to the middle -- since a shot that stops short of a target on a hillside teaches
        // nothing and repeats forever. The rise is spread over the run to the aim point.
        const std::int64_t point_x = static_cast<std::int64_t>(shooter.x.raw) + dx;
        const std::int64_t point_y = static_cast<std::int64_t>(shooter.y.raw) + dy;
        const std::int64_t aim_z = aim_height(seed, shooter.x.raw, shooter.y.raw, bolt.z.raw,
                                              point_x, point_y, target.kind)
                                       .z;
        // The rise is spread over the bolt's real closing speed on the aim point -- the gun's own
        // drive adds to it or takes from it -- not over the speed it was aimed at, or a moving
        // gun's bolt would arrive early and low (or late and high).
        const std::int64_t closing = (static_cast<std::int64_t>(bolt.vx.raw) * dx
                                      + static_cast<std::int64_t>(bolt.vy.raw) * dy)
                                     / dist;
        const std::int64_t speed = closing > 0 ? closing : bolt_speed;
        const std::int64_t steepest = static_cast<std::int64_t>(weapon.arc.raw) * bolt_speed
                                      / Fixed::kOne * kHeightUnitsPerTile;
        const std::int64_t vz = (aim_z - bolt.z.raw) * speed / dist;
        bolt.vz = Fixed::from_raw(static_cast<std::int32_t>(std::clamp(vz, -steepest, steepest)));
    }
    bolt.shooter = shooter.id;
    bolt.side = shooter.side;
    bolt.aimed_at = target.id;
    bolt.damage = damage;
    bolt.learns = true;
    bolt.round = round_of(weapon);
    return bolt;
}

/// G200: does this Skip shell, in its own real flight, bounces and all, strike a body like
/// `target`'s standing at the point it is aimed at? Nobody else is in its way: who is, is
/// `shot_hurts_friend`'s question, asked when it fires.
bool skips_into(const Projectile& shell, const Unit& target, std::int64_t point_x,
                std::int64_t point_y, std::uint64_t seed) noexcept {
    std::vector<Unit> body{target};
    body.front().x = Fixed::from_raw(static_cast<std::int32_t>(point_x));
    body.front().y = Fixed::from_raw(static_cast<std::int32_t>(point_y));
    std::vector<Projectile> flight{shell};
    flight.front().learns = false; // a probe teaches nobody
    std::vector<Impact> impacts;
    constexpr int kMaxTicks = 256; // as arc_clears_ground
    for (int tick = 0; tick < kMaxTicks && !flight.empty(); ++tick) {
        advance_projectiles(flight, body, impacts, seed);
    }
    return !impacts.empty();
}

/// Does a lob's shell get to the point it was aimed at? Its arc clears the ground between; or, for
/// one that bounces, it gets there on the bounce.
bool lob_arrives(const Projectile& shell, const Unit& target, std::int64_t point_x,
                 std::int64_t point_y, std::uint64_t seed) noexcept {
    return arc_clears_ground(shell, point_x, point_y, seed)
           || (shell.round == Round::Skip && skips_into(shell, target, point_x, point_y, seed));
}

} // namespace

Projectile launch(const Unit& shooter, const Unit& target, std::uint16_t damage,
                  std::uint64_t seed) noexcept {
    const WeaponSpec& weapon = gun_of(shooter);
    if (weapon.bounce.count > 0) {
        // G200: A BOUNCER IS THROWN LOW, so that what it misses it skims past at hull height. Only
        // where the ground stops that shot (and it does not bounce over) is it lobbed like a
        // mortar's.
        const Projectile low = launch_under(shooter, target, damage, seed, kHalfwayUp);
        if (lob_arrives(low, target, static_cast<std::int64_t>(target.x.raw) + shooter.aim_x.raw,
                        static_cast<std::int64_t>(target.y.raw) + shooter.aim_y.raw, seed)) {
            return low;
        }
    }
    return launch_under(shooter, target, damage, seed, weapon.arc.raw);
}

bool can_see(std::uint64_t seed, Fixed from_x, Fixed from_y, Fixed at_x, Fixed at_y,
             UnitKind kind) noexcept {
    const std::int64_t muzzle = ground_height(seed, from_x, from_y).raw + kMuzzleHeight.raw;
    return aim_height(seed, from_x.raw, from_y.raw, muzzle, at_x.raw, at_y.raw, kind).clear;
}

bool has_line(const Unit& shooter, const Unit& target, std::uint64_t seed) noexcept {
    return has_line_from(shooter, shooter.x, shooter.y, target, seed);
}

bool has_line_from(const Unit& shooter, Fixed from_x, Fixed from_y, const Unit& target,
                   std::uint64_t seed) noexcept {
    // The aim point `launch` uses: where the target is plus what this gun has learned of the lead.
    const std::int64_t point_x = static_cast<std::int64_t>(target.x.raw) + shooter.aim_x.raw;
    const std::int64_t point_y = static_cast<std::int64_t>(target.y.raw) + shooter.aim_y.raw;
    if (gun_of(shooter).gravity.raw > 0) {
        // THE LOB'S RULE: the ground is tested against the ARC the shell will really fly, not a
        // straight line -- so a lob that clears a ridge is allowed (Harri's ruling) and one whose
        // arc comes down in the hill is declined.
        Unit gun = shooter;
        gun.x = from_x;
        gun.y = from_y;
        return lob_arrives(launch(gun, target, 0, seed), target, point_x, point_y, seed);
    }
    return can_see(seed, from_x, from_y, Fixed::from_raw(static_cast<std::int32_t>(point_x)),
                   Fixed::from_raw(static_cast<std::int32_t>(point_y)), target.kind);
}

bool friend_in_lane(const Unit& shooter, Fixed from_x, Fixed from_y, const Unit& target,
                    std::span<const Unit> units) noexcept {
    // A lob flies over the friends under its arc; a deliberate shot at a friend is not second-
    // guessed (the same two exemptions `shot_hurts_friend` makes). A bouncer is thrown low (G200):
    // it skims, so the friends in front of it are in its way.
    const WeaponSpec& weapon = gun_of(shooter);
    if ((weapon.gravity.raw > 0 && weapon.bounce.count == 0) || target.side == shooter.side) {
        return false;
    }
    // The segment the flat bolt flies: from the muzzle to the aim point `has_line_from` uses.
    const std::int64_t seg_x
        = static_cast<std::int64_t>(target.x.raw) + shooter.aim_x.raw - from_x.raw;
    const std::int64_t seg_y
        = static_cast<std::int64_t>(target.y.raw) + shooter.aim_y.raw - from_y.raw;
    const std::int64_t len2 = seg_x * seg_x + seg_y * seg_y;
    if (len2 == 0) {
        return false;
    }
    const std::int64_t len = isqrt(len2);
    // |cross| / len is the friend's distance off the line: compared as |cross| <= radius * len, so
    // there is no square of a cross product (which would not fit 64 bits) and no division.
    const std::int64_t reach = static_cast<std::int64_t>(kProjectileHitRadius.raw) * len;
    for (const Unit& other : units) {
        if (!other.alive || other.side != shooter.side || other.id == shooter.id
            || has_solid_body(other) || other.kind == UnitKind::PowerLung || airborne(other)) {
            continue;
        }
        const std::int64_t rel_x = static_cast<std::int64_t>(other.x.raw) - from_x.raw;
        const std::int64_t rel_y = static_cast<std::int64_t>(other.y.raw) - from_y.raw;
        const std::int64_t along = rel_x * seg_x + rel_y * seg_y;
        if (along <= 0 || along >= len2) {
            continue; // behind the gun, or at or beyond the aim point: the target is struck first
        }
        if (std::abs(rel_x * seg_y - rel_y * seg_x) <= reach) {
            return true;
        }
    }
    return false;
}

bool has_open_lane_from(const Unit& shooter, Fixed from_x, Fixed from_y, const Unit& target,
                        std::span<const Unit> units, std::uint64_t seed) noexcept {
    // The friend test first: a few multiplies a unit, where the ground test marches a ray.
    return !friend_in_lane(shooter, from_x, from_y, target, units)
           && has_line_from(shooter, from_x, from_y, target, seed);
}

Projectile launch_towards(const Unit& shooter, Fixed dir_x, Fixed dir_y, Fixed dir_z,
                          UnitId aimed_at, std::uint16_t damage, std::uint64_t seed) noexcept {
    return launch_towards(shooter, dir_x, dir_y, dir_z, aimed_at, damage, seed, gun_of(shooter));
}

Projectile launch_towards(const Unit& shooter, Fixed dir_x, Fixed dir_y, Fixed dir_z,
                          UnitId aimed_at, std::uint16_t damage, std::uint64_t seed,
                          const WeaponSpec& spec) noexcept {
    const std::int64_t bolt_speed = spec.bolt_speed.raw;
    std::int64_t dx = dir_x.raw;
    std::int64_t dy = dir_y.raw;
    std::int64_t dz = dir_z.raw;
    // Three squares of a 32-bit value can overflow 64 bits, and a replay may carry any value: only
    // the direction matters, so a huge one is scaled down first.
    const std::int64_t largest = std::max({std::abs(dx), std::abs(dy), std::abs(dz)});
    if (largest > (std::int64_t{1} << 28)) {
        dx >>= 8;
        dy >>= 8;
        dz >>= 8;
    }
    const std::int64_t length = isqrt(dx * dx + dy * dy + dz * dz);
    std::int64_t aim_x = bolt_speed;
    std::int64_t aim_y = 0;
    std::int64_t aim_z = 0;
    if (length > 0) {
        aim_x = dx * bolt_speed / length;
        aim_y = dy * bolt_speed / length;
        // The same direction, the same speed: a rise of one tile is 64 height units.
        aim_z = dz * bolt_speed * kHeightUnitsPerTile / length;
    }
    Projectile bolt{};
    bolt.x = shooter.x;
    bolt.y = shooter.y;
    bolt.z = Fixed::from_raw(ground_height(seed, shooter.x, shooter.y).raw + kMuzzleHeight.raw);
    bolt.vx = Fixed::from_raw(static_cast<std::int32_t>(aim_x + shooter.vx.raw));
    bolt.vy = Fixed::from_raw(static_cast<std::int32_t>(aim_y + shooter.vy.raw));
    bolt.vz = Fixed::from_raw(static_cast<std::int32_t>(aim_z));
    bolt.gravity = spec.gravity;
    bolt.splash_radius = spec.splash_radius;
    bolt.max_travel = spec.max_travel;
    bolt.shooter = shooter.id;
    bolt.side = shooter.side;
    bolt.aimed_at = aimed_at; // intent only: the velocity above never looked at it
    bolt.damage = damage;
    bolt.round = round_of(spec);
    bolt.weapon = spec.id;
    return bolt;
}

namespace {

constexpr bool pellet_counts_fit() noexcept {
    for (const WeaponSpec& spec : kWeaponSpecs) {
        if (spec.pellets > kMaxPellets) {
            return false;
        }
    }
    return true;
}
static_assert(pellet_counts_fit(), "a spec asks for more pellets than the fan has room for");

} // namespace

void fan_out(const Projectile& bolt, std::uint8_t pellets, Fixed cone_half_tan,
             std::vector<Projectile>& into) noexcept {
    if (pellets <= 1) {
        into.push_back(bolt);
        return;
    }
    const std::int64_t hspeed = isqrt(static_cast<std::int64_t>(bolt.vx.raw) * bolt.vx.raw
                                      + static_cast<std::int64_t>(bolt.vy.raw) * bolt.vy.raw);
    const PelletFan fan = pellet_fan(Fixed2D{bolt.vx, bolt.vy}, pellets, cone_half_tan);
    for (int i = 0; i < fan.count; ++i) {
        const Fixed2D dir = fan.dir.at(static_cast<std::size_t>(i));
        Projectile pellet = bolt;
        // dir is about kOne long, so dir * speed / kOne keeps the horizontal speed; vz is the
        // aimed bolt's own, so every pellet climbs as the aim does and stays as flat as it is.
        pellet.vx = Fixed::from_raw(static_cast<std::int32_t>(dir.x.raw * hspeed / Fixed::kOne));
        pellet.vy = Fixed::from_raw(static_cast<std::int32_t>(dir.y.raw * hspeed / Fixed::kOne));
        pellet.learns = false;
        into.push_back(pellet);
    }
}

MortarSplit mortar_climb(std::int64_t run, std::int64_t rise) noexcept {
    return lob_climb(weapon_spec(WeaponId::Mortar), run, rise);
}

MortarSplit lob_climb(const WeaponSpec& weapon, std::int64_t run, std::int64_t rise) noexcept {
    const std::int64_t muzzle = weapon.bolt_speed.raw;
    // The aim as a slope, clamped to the cap BEFORE the elevation is taken. Straight up or down is
    // the cap itself, over a run of one tile.
    std::int64_t flat = run;
    std::int64_t lean = rise;
    if (run > 0) {
        const std::int64_t steepest = static_cast<std::int64_t>(weapon.arc.raw) * run / Fixed::kOne;
        lean = std::clamp(rise, -steepest, steepest);
    } else {
        flat = Fixed::kOne;
        lean = rise < 0 ? -static_cast<std::int64_t>(weapon.arc.raw) : weapon.arc.raw;
    }
    const std::int64_t hypotenuse = isqrt(flat * flat + lean * lean);
    return MortarSplit{muzzle * flat / hypotenuse,
                       muzzle * lean / hypotenuse * kHeightUnitsPerTile};
}

Projectile launch_lob(const Unit& shooter, Fixed dir_x, Fixed dir_y, Fixed dir_z, UnitId aimed_at,
                      std::uint16_t damage, std::uint64_t seed, Round round) noexcept {
    const WeaponSpec& mortar = weapon_spec(WeaponId::Mortar);
    std::int64_t dx = dir_x.raw;
    std::int64_t dy = dir_y.raw;
    std::int64_t dz = dir_z.raw;
    const std::int64_t largest = std::max({std::abs(dx), std::abs(dy), std::abs(dz)});
    if (largest > (std::int64_t{1} << 28)) {
        dx >>= 8;
        dy >>= 8;
        dz >>= 8;
    }
    const std::int64_t run = isqrt(dx * dx + dy * dy);
    const MortarSplit split = mortar_climb(run, dz);
    std::int64_t aim_x = split.across;
    std::int64_t aim_y = 0;
    if (run > 0) {
        aim_x = dx * split.across / run;
        aim_y = dy * split.across / run;
    }
    Projectile bolt{};
    bolt.x = shooter.x;
    bolt.y = shooter.y;
    bolt.z = Fixed::from_raw(ground_height(seed, shooter.x, shooter.y).raw + kMuzzleHeight.raw);
    bolt.vx = Fixed::from_raw(static_cast<std::int32_t>(aim_x));
    bolt.vy = Fixed::from_raw(static_cast<std::int32_t>(aim_y));
    bolt.vz = Fixed::from_raw(static_cast<std::int32_t>(split.climb));
    bolt.gravity = mortar.gravity;
    bolt.splash_radius = mortar.splash_radius;
    bolt.max_travel = round == Round::Bounce ? kBouncerTravel : mortar.max_travel;
    bolt.shooter = shooter.id;
    bolt.side = shooter.side;
    bolt.aimed_at = aimed_at;
    bolt.damage = damage;
    bolt.weapon = mortar.id;
    if (round == Round::Bounce) {
        // The bouncer bursts nowhere: no splash, and its damage is the pulse's, from the spec.
        bolt.round = Round::Bounce;
        bolt.splash_radius = Fixed::zero();
        bolt.damage = kBouncer.pulse_damage;
    }
    return bolt;
}

void advance_projectiles(std::vector<Projectile>& projectiles, std::vector<Unit>& units,
                         std::vector<Impact>& impacts, std::uint64_t seed) noexcept {
    std::vector<Landing> unobserved;
    advance_projectiles(projectiles, units, impacts, unobserved, seed);
}

namespace {

/// One shrapnel pulse from a resting bouncer: every living unit of EITHER side within the spec's
/// radius (map plane) takes the pulse damage scaled linearly down to nothing at the rim, in
/// ascending id.
void pulse(const Projectile& shell, std::vector<Unit>& units,
           std::vector<Impact>& impacts) noexcept {
    const std::int64_t radius = kBouncer.pulse_radius.raw;
    for (Unit& unit : units) {
        if (!unit.alive || unit.kind == UnitKind::PowerLung) {
            continue; // a Lung is hurt only by a bolt aimed at it (N3)
        }
        const std::int64_t dx = unit.x.raw - static_cast<std::int64_t>(shell.x.raw);
        const std::int64_t dy = unit.y.raw - static_cast<std::int64_t>(shell.y.raw);
        const std::int64_t d2 = dx * dx + dy * dy;
        if (d2 >= radius * radius) {
            continue;
        }
        const auto hurt = static_cast<std::uint16_t>(static_cast<std::int64_t>(shell.damage)
                                                     * (radius - isqrt(d2)) / radius);
        if (hurt == 0) {
            continue;
        }
        take_damage(unit, hurt);
        impacts.push_back(Impact{shell.shooter, unit.id, unit.hp});
    }
}

/// The numbers a shell bounces by: the weapon's row for a Skip shell (G200), `kBouncer`'s for the
/// carried round.
BounceSpec bounce_of(const Projectile& shell) noexcept {
    return shell.round == Round::Skip
               ? weapon_spec(WeaponId::Bouncer).bounce
               : BounceSpec{kBouncer.max_bounces, kBouncer.restitution, kBouncer.horizontal_keep,
                            kBouncer.min_bounce_vz};
}

/// What a bouncer's contact does with its vertical speed: the rebound it would have (fall speed
/// times the spec's restitution), and whether that is a bounce at all -- not past the cap, not
/// below the threshold.
struct Rebound {
    std::int64_t vz{};
    bool bounces{};
};

Rebound rebound_of(const Projectile& shell) noexcept {
    const std::int64_t fall = std::abs(static_cast<std::int64_t>(shell.vz.raw));
    const BounceSpec row = bounce_of(shell);
    const std::int64_t up = fall * row.up_keep.raw / Fixed::kOne;
    return Rebound{up, shell.bounces < row.count && up >= row.least_up.raw};
}

void damp_horizontal(Projectile& shell) noexcept {
    const Fixed keep = bounce_of(shell).along_keep;
    shell.vx = Fixed::from_raw(static_cast<std::int32_t>(static_cast<std::int64_t>(shell.vx.raw)
                                                         * keep.raw / Fixed::kOne));
    shell.vy = Fixed::from_raw(static_cast<std::int32_t>(static_cast<std::int64_t>(shell.vy.raw)
                                                         * keep.raw / Fixed::kOne));
}

} // namespace

void advance_projectiles(std::vector<Projectile>& projectiles, std::vector<Unit>& units,
                         std::vector<Impact>& impacts, std::vector<Landing>& landings,
                         std::uint64_t seed, StepTimings* timings,
                         std::span<const PlacedVolume> terrain) noexcept {
    // N7: the hit tests' clock. With no `timings` nothing here reads a clock.
    using Clock = std::chrono::steady_clock;
    const auto hit_mark = [&]() { return timings != nullptr ? Clock::now() : Clock::time_point{}; };
    const auto hit_add = [&](Clock::time_point from) {
        if (timings != nullptr) {
            timings->hit_tests_ns
                += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - from)
                       .count();
        }
    };
    const auto land = [&](const Projectile& shell, std::int64_t raw_x, std::int64_t raw_y,
                          std::int64_t raw_z, bool hit) {
        landings.push_back(Landing{
            shell.shooter, static_cast<std::int32_t>(raw_x >> 16),
            static_cast<std::int32_t>(raw_y >> 16), hit, shell.gravity.raw > 0, false, shell.weapon,
            Fixed::from_raw(static_cast<std::int32_t>(raw_x)),
            Fixed::from_raw(static_cast<std::int32_t>(raw_y)),
            Fixed::from_raw(static_cast<std::int32_t>(raw_z)), shell.vx, shell.vy, shell.vz});
    };
    const std::int64_t radius2
        = static_cast<std::int64_t>(kProjectileHitRadius.raw) * kProjectileHitRadius.raw;
    std::size_t kept = 0;
    // Index order is spawn order. A unit killed by an earlier bolt in this loop is dead for the
    // later ones, so the order bolts were fired in decides who lands the killing blow.
    for (std::size_t i = 0; i < projectiles.size(); ++i) {
        Projectile bolt = projectiles[i];
        if (bolt.resting) {
            // A bouncer at rest spins in place: a pulse every interval, gone after the last.
            ++bolt.age;
            ++bolt.rested;
            if (bolt.rested % kBouncer.pulse_interval == 0) {
                pulse(bolt, units, impacts);
            }
            if (bolt.rested < kBouncer.rest_ticks) {
                projectiles[kept++] = bolt;
            }
            continue;
        }
        const std::int64_t from_x = bolt.x.raw;
        const std::int64_t from_y = bolt.y.raw;
        const std::int64_t from_z = bolt.z.raw;
        std::int64_t step_x = bolt.vx.raw;
        std::int64_t step_y = bolt.vy.raw;
        std::int64_t step_z = bolt.vz.raw;
        ++bolt.age;

        // Where the step ends. If that is in the ground, the bolt flies only as far as the ground:
        // the fraction of the step before the two heights cross, found along the straight line
        // between them.
        const std::int64_t to_x = from_x + step_x;
        const std::int64_t to_y = from_y + step_y;
        const std::int64_t end_clearance
            = from_z + step_z
              - ground_height(seed, Fixed::from_raw(static_cast<std::int32_t>(to_x)),
                              Fixed::from_raw(static_cast<std::int32_t>(to_y)))
                    .raw;
        const bool grounded = end_clearance <= 0;
        if (grounded) {
            const std::int64_t start_clearance = from_z - ground_height(seed, bolt.x, bolt.y).raw;
            const std::int64_t until = start_clearance > 0 ? start_clearance : 0;
            const std::int64_t whole = until - end_clearance; // end_clearance <= 0 <= until
            if (whole > 0) {
                step_x = step_x * until / whole;
                step_y = step_y * until / whole;
                step_z = step_z * until / whole;
            } else {
                step_x = 0; // already on the ground, and going nowhere
                step_y = 0;
                step_z = 0;
            }
        }

        // A bouncer's bounces carry it on past its first landing, and the cap bounds the whole
        // flight across the map: a bounced shell whose step would spend the rest of it flies only
        // that far and comes to rest there.
        bool spent = false;
        if (bolt.round != Round::Contact) {
            const std::int64_t reach = isqrt(step_x * step_x + step_y * step_y);
            const std::int64_t room = bolt.max_travel.raw - bolt.flown;
            if (bolt.bounces > 0 && reach > room) {
                step_x = step_x * room / reach;
                step_y = step_y * room / reach;
                step_z = step_z * room / reach;
                spent = true;
            }
            bolt.flown += static_cast<std::int32_t>(spent ? room : reach);
        }

        const bool passed
            = bolt.learns && track_approach(bolt, units, from_x, from_y, step_x, step_y);

        // A bolt AIMED AT a Power Lung (N3) goes in through the walls of the structure the Lung is
        // built into: pointing at a Lung and firing is how a raid disables a Spire, and the
        // footprint it is built into must not stop the shot meant for it. Only that structure's;
        // any other building in the way still stops it.
        const Clock::time_point units_from = hit_mark();
        UnitId through{};
        for (const Unit& named : units) {
            if (named.id == bolt.aimed_at) {
                if (named.kind == UnitKind::PowerLung) {
                    through = named.host;
                }
                break;
            }
        }
        Unit* hit = nullptr;
        std::int64_t hit_d2 = radius2 + 1;
        for (Unit& unit : units) { // ascending id, so a tie keeps the lowest
            // Dead units and the unit a bouncer last glanced off are skipped; a unit of the bolt's
            // OWN side is not (friendly fire: the rule is the rule, for every weapon). The one
            // addition: a bolt still leaving its own gun -- its step starts inside the hit radius
            // of the shooter's centre -- passes through the gun that fired it, because it is born
            // on top of it and would otherwise hit its shooter on its first tick.
            if (!unit.alive || unit.id == bolt.bounced_off || has_solid_body(unit)) {
                continue; // (a building is struck by its drawn box, below)
            }
            if (unit.kind == UnitKind::PowerLung && unit.id != bolt.aimed_at) {
                continue; // a Lung is struck only by a bolt aimed at it, never in passing (N3)
            }
            if (unit.id == bolt.shooter) {
                const std::int64_t gx = unit.x.raw - from_x;
                const std::int64_t gy = unit.y.raw - from_y;
                if (gx * gx + gy * gy <= radius2) {
                    continue;
                }
            }
            const Point c
                = nearest_on_segment(from_x, from_y, step_x, step_y, unit.x.raw, unit.y.raw);
            const std::int64_t d2
                = (unit.x.raw - c.x) * (unit.x.raw - c.x) + (unit.y.raw - c.y) * (unit.y.raw - c.y);
            if (d2 > radius2 || d2 >= hit_d2) {
                continue;
            }
            // Close enough in the map plane; now is the bolt level with the body, at that moment?
            const std::int64_t z = c.length2 > 0 ? from_z + step_z * c.along / c.length2 : from_z;
            const std::int64_t stands = ground_height(seed, unit.x, unit.y).raw;
            // A unit in a jump (M5) is hit where its body IS: its heights are raised by its lift.
            if (z >= stands + body_bottom(unit.kind).raw + unit.lift.raw
                && z <= stands + body_top(unit.kind).raw + unit.lift.raw) {
                hit = &unit;
                hit_d2 = d2;
            }
        }
        hit_add(units_from);
        // Where the bolt meets what it hit: where its path was nearest the body (a unit's point of
        // a hit circle), or, for a BUILDING, where it first meets the footprint.
        std::int64_t strike_x = 0;
        std::int64_t strike_y = 0;
        std::int64_t strike_z = from_z;
        if (hit != nullptr) {
            const Point c
                = nearest_on_segment(from_x, from_y, step_x, step_y, hit->x.raw, hit->y.raw);
            strike_x = c.x;
            strike_y = c.y;
            strike_z = c.length2 > 0 ? from_z + step_z * c.along / c.length2 : from_z;
        }
        // A BUILDING'S HIT SHAPE IS ITS SOLID SHAPE (`building_solid_at`, M4: its mask, or its
        // drawn box where it declares none -- the one shape a unit is refused by, so a bolt may fly
        // down a corridor, or between a Gun Spire's prongs, that a tank may drive down). A bolt
        // that comes into the shape below the building's top is stopped by it, whichever side
        // either is on -- unless a unit in front of it was struck first. A shell above the top goes
        // over (see `meets_building`).
        const Clock::time_point buildings_from = hit_mark();
        for (Unit& unit : units) {
            if (!unit.alive || !has_solid_body(unit) || unit.id == bolt.bounced_off
                || unit.id == bolt.shooter || unit.id == through) {
                continue; // a building's own bolt leaves through its own walls
            }
            const std::int64_t top
                = ground_height(seed, unit.x, unit.y).raw + volume_of(unit.kind).top.raw;
            // The building's solid shape (`building_solid_at`: the very tiles that refuse a unit):
            // one rectangle for a kind with no mask, a rectangle per solid tile for one with. The
            // bolt meets the first of them along its path.
            Frac when{};
            Footprint site{};
            bool met = false;
            for_each_solid_rect(unit, [&](const Footprint& rect) {
                Frac at{};
                if (meets_building(rect, top, from_x, from_y, from_z, step_x, step_y, step_z, at)
                    && (!met || earlier(at, when))) {
                    met = true;
                    when = at;
                    site = rect;
                }
            });
            if (!met) {
                continue;
            }
            if (hit != nullptr) {
                // The unit struck so far is struck at this fraction of the step; whichever is
                // first along the path takes it, and the lower id keeps a tie.
                const Point c
                    = nearest_on_segment(from_x, from_y, step_x, step_y, hit->x.raw, hit->y.raw);
                const Frac there{c.length2 > 0 ? c.along : 0, c.length2 > 0 ? c.length2 : 1};
                if (!earlier(when, there)) {
                    continue;
                }
            }
            // The point is on the rectangle's edge, nudged inside it: its tile is the building's.
            const auto inside = [&](std::int64_t value, int first, int count) {
                return std::clamp(value, static_cast<std::int64_t>(first) * Fixed::kOne,
                                  static_cast<std::int64_t>(first + count) * Fixed::kOne - 1);
            };
            hit = &unit;
            strike_x = inside(from_x + step_x * when.num / when.den, site.x, site.width);
            strike_y = inside(from_y + step_y * when.num / when.den, site.y, site.height);
            strike_z = from_z + step_z * when.num / when.den;
        }
        // TERRAIN VOLUMES (M5): the very volumes that stop a unit (`volume_stops`) stop a bolt,
        // tile by tile of their extent: below the top and not under the base. A bolt that meets one
        // before it meets a unit comes down at the wall's face -- no damage, but a shell bursts.
        bool walled = false;
        Frac wall_when{};
        for (const PlacedVolume& placed : terrain) {
            const int wide
                = placed.turned ? placed.volume.extent.height : placed.volume.extent.width;
            const int deep
                = placed.turned ? placed.volume.extent.width : placed.volume.extent.height;
            for (int ty = placed.y; ty < placed.y + deep; ++ty) {
                for (int tx = placed.x; tx < placed.x + wide; ++tx) {
                    if (!placed_solid_at(placed, tx, ty)) {
                        continue;
                    }
                    const std::int64_t datum
                        = ground_height(seed,
                                        Fixed::from_raw(static_cast<std::int32_t>(
                                            tx * Fixed::kOne + Fixed::kOne / 2)),
                                        Fixed::from_raw(static_cast<std::int32_t>(
                                            ty * Fixed::kOne + Fixed::kOne / 2)))
                              .raw;
                    Frac at{};
                    if (!meets_building(Footprint{tx, ty, 1, 1}, datum + placed.volume.top.raw,
                                        from_x, from_y, from_z, step_x, step_y, step_z, at)
                        || from_z + step_z * at.num / at.den < datum + placed.volume.base.raw) {
                        continue; // not met, or flown UNDER a raised volume
                    }
                    if (!walled || earlier(at, wall_when)) {
                        walled = true;
                        wall_when = at;
                    }
                }
            }
        }
        if (walled && hit != nullptr) {
            const Point c
                = nearest_on_segment(from_x, from_y, step_x, step_y, hit->x.raw, hit->y.raw);
            const Frac there{c.length2 > 0 ? c.along : 0, c.length2 > 0 ? c.length2 : 1};
            walled = earlier(wall_when, there); // whichever is first along the path takes it
        }
        hit_add(buildings_from);
        if (walled) {
            const std::int64_t wall_x = from_x + step_x * wall_when.num / wall_when.den;
            const std::int64_t wall_y = from_y + step_y * wall_when.num / wall_when.den;
            splash(bolt, wall_x, wall_y, nullptr, units, impacts);
            land(bolt, wall_x, wall_y, from_z + step_z * wall_when.num / wall_when.den, false);
            continue;
        }
        if (hit != nullptr && bolt.round == Round::Bounce) {
            // A bouncer takes no life: it glances off the body where its path was nearest it. A
            // rebound too weak to be a bounce just loses its climb and drops to the ground.
            const Rebound rebound = rebound_of(bolt);
            bolt.x = Fixed::from_raw(static_cast<std::int32_t>(strike_x));
            bolt.y = Fixed::from_raw(static_cast<std::int32_t>(strike_y));
            bolt.z = Fixed::from_raw(static_cast<std::int32_t>(strike_z));
            damp_horizontal(bolt);
            bolt.vz = Fixed::from_raw(static_cast<std::int32_t>(rebound.bounces ? rebound.vz : 0));
            bolt.bounces += rebound.bounces ? 1 : 0;
            bolt.bounced_off = hit->id;
            ++bolt.age;
            projectiles[kept++] = bolt;
            continue;
        }
        if (hit != nullptr) {
            take_damage(*hit, bolt.damage);
            impacts.push_back(Impact{bolt.shooter, hit->id, hit->hp});
            // The shell bursts where its path met the body it hit.
            splash(bolt, strike_x, strike_y, hit, units, impacts);
            land(bolt, strike_x, strike_y, strike_z, true);
            continue; // a hit teaches nothing: there was nothing to correct
        }
        if (passed) {
            learn_from(bolt, units); // it has told the shooter all it can; not again at the end
            bolt.learns = false;
        }
        if (bolt.round == Round::Skip && (spent || (grounded && !rebound_of(bolt).bounces))) {
            // G200: no travel, no bounce or no speed left: it bursts where it stops.
            splash(bolt, from_x + step_x, from_y + step_y, nullptr, units, impacts);
            land(bolt, from_x + step_x, from_y + step_y, from_z + step_z, false);
            continue;
        }
        if (spent) {
            // The cap is spent: it drops to the ground where it is and spins.
            bolt.x = Fixed::from_raw(static_cast<std::int32_t>(from_x + step_x));
            bolt.y = Fixed::from_raw(static_cast<std::int32_t>(from_y + step_y));
            bolt.z = ground_height(seed, bolt.x, bolt.y);
            bolt.vx = Fixed::zero();
            bolt.vy = Fixed::zero();
            bolt.vz = Fixed::zero();
            bolt.resting = true;
            bolt.bounced_off = UnitId{};
            ++bolt.age;
            projectiles[kept++] = bolt;
            continue;
        }
        if (grounded && bolt.round != Round::Contact) {
            const Rebound rebound = rebound_of(bolt);
            bolt.x = Fixed::from_raw(static_cast<std::int32_t>(from_x + step_x));
            bolt.y = Fixed::from_raw(static_cast<std::int32_t>(from_y + step_y));
            bolt.z = Fixed::from_raw(static_cast<std::int32_t>(from_z + step_z));
            bolt.bounced_off = UnitId{};
            if (rebound.bounces) {
                damp_horizontal(bolt);
                bolt.vz = Fixed::from_raw(static_cast<std::int32_t>(rebound.vz));
                ++bolt.bounces;
                if (bolt.round == Round::Skip) {
                    landings.push_back(Landing{bolt.shooter, bolt.x.raw >> 16, bolt.y.raw >> 16,
                                               false, false, true, bolt.weapon, bolt.x, bolt.y,
                                               bolt.z, bolt.vx, bolt.vy, bolt.vz});
                }
            } else {
                bolt.vx = Fixed::zero();
                bolt.vy = Fixed::zero();
                bolt.vz = Fixed::zero();
                bolt.resting = true;
            }
            ++bolt.age;
            projectiles[kept++] = bolt;
            continue;
        }
        if (grounded) {
            // Gone where it met the ground: no direct damage, no mark, no lesson -- but a shell
            // bursts there.
            splash(bolt, from_x + step_x, from_y + step_y, nullptr, units, impacts);
            land(bolt, from_x + step_x, from_y + step_y, from_z + step_z, false);
            continue;
        }

        const std::int64_t vz_tiles = static_cast<std::int64_t>(bolt.vz.raw) / kHeightUnitsPerTile;
        const std::int64_t speed
            = isqrt(static_cast<std::int64_t>(bolt.vx.raw) * bolt.vx.raw
                    + static_cast<std::int64_t>(bolt.vy.raw) * bolt.vy.raw + vz_tiles * vz_tiles);
        // A bolt with gravity has no constant speed: its range is the ground it has covered.
        const std::int64_t hspeed = isqrt(static_cast<std::int64_t>(bolt.vx.raw) * bolt.vx.raw
                                          + static_cast<std::int64_t>(bolt.vy.raw) * bolt.vy.raw);
        // A bouncer's first flight is the one the range bounds; what the bounces add is bounded
        // by the cap.
        const bool out_of_range
            = bolt.bounces == 0
              && static_cast<std::int64_t>(bolt.age) * (bolt.gravity.raw != 0 ? hspeed : speed)
                     >= bolt.max_travel.raw;
        const bool off_map = to_x < 0 || to_y < 0 || to_x > kMaxPosRaw || to_y > kMaxPosRaw;
        if (speed == 0 || out_of_range || off_map) {
            learn_from(bolt, units);
            continue; // fizzles: no damage, and no impact to report
        }
        bolt.x = Fixed::from_raw(static_cast<std::int32_t>(to_x));
        bolt.y = Fixed::from_raw(static_cast<std::int32_t>(to_y));
        bolt.z = Fixed::from_raw(static_cast<std::int32_t>(from_z + step_z));
        bolt.vz = Fixed::from_raw(static_cast<std::int32_t>(bolt.vz.raw - bolt.gravity.raw));
        projectiles[kept++] = bolt;
    }
    projectiles.resize(kept);
}

} // namespace protekt::sim

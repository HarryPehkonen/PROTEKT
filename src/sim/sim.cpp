#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

#include "protekt/rng.hpp"
#include "protekt/sim/spec.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>

namespace protekt::sim {

UnitProfile profile(UnitKind kind) noexcept {
    if (static_cast<std::size_t>(kind) >= kUnitSpecs.size()) {
        return UnitProfile{};
    }
    const UnitSpec& spec = spec_of(kind);
    return UnitProfile{spec.hp,
                       spec.max_speed,
                       spec.range(),
                       spec.gun().damage,
                       spec.gun().cooldown,
                       spec.max_speed.raw > 0,
                       spec.turn_decidegrees};
}

UnitProfile profile(const Unit& unit) noexcept {
    UnitProfile out = profile(unit.kind);
    if (unit.weapon != WeaponId::None) { // G199: the gun on it, not its kind's
        const WeaponSpec& gun = weapon_spec(unit.weapon);
        out.weapon_range = gun.range;
        out.damage = gun.damage;
        out.cooldown_ticks = gun.cooldown;
    }
    return out;
}

Fixed tallest_body() noexcept {
    std::int32_t tallest = 0;
    for (int k = 0; k < kUnitKindCount; ++k) {
        const auto kind = static_cast<UnitKind>(k);
        if (profile(kind).mobile) {
            tallest = std::max(tallest, body_height_of(kind).raw);
        }
    }
    return Fixed::from_raw(tallest);
}

Fixed terrain_speed_factor(world::Terrain terrain) noexcept {
    switch (terrain) {
    case world::Terrain::Flat:
        return Fixed::from_int(1);
    case world::Terrain::Rough:
        return Fixed::from_raw(Fixed::kOne * 3 / 4);
    case world::Terrain::Ridge:
        return Fixed::from_raw(Fixed::kOne / 2);
    case world::Terrain::Crater:
        return Fixed::zero();
    }
    return Fixed::zero();
}

namespace {

// The last representable position: just inside the map's far edge.
constexpr std::int32_t kMaxPosRaw = kMapTiles * Fixed::kOne - 1;

/// "No piece" from `nearest_scrap`.
constexpr std::size_t kNoScrap = static_cast<std::size_t>(-1);

Fixed clamp_pos(Fixed v) noexcept {
    return Fixed::from_raw(std::clamp<std::int32_t>(v.raw, 0, kMaxPosRaw));
}

// Positions and goals are always inside the map, so coordinate differences are < 2^24 raw and
// their squares fit comfortably in int64.
std::int64_t dist2(Fixed ax, Fixed ay, Fixed bx, Fixed by) noexcept {
    const std::int64_t dx = static_cast<std::int64_t>(bx.raw) - ax.raw;
    const std::int64_t dy = static_cast<std::int64_t>(by.raw) - ay.raw;
    return dx * dx + dy * dy;
}

Unit* find_mut(std::vector<Unit>& units, UnitId id) noexcept {
    if (!id.valid() || id.value > units.size()) {
        return nullptr;
    }
    Unit& unit = units[id.value - 1];
    return unit.id == id ? &unit : nullptr;
}

const Unit* find_const(const std::vector<Unit>& units, UnitId id) noexcept {
    if (!id.valid() || id.value > units.size()) {
        return nullptr;
    }
    const Unit& unit = units[id.value - 1];
    return unit.id == id ? &unit : nullptr;
}

/// G180: `unit` is told to step aside: by an order, or (G190) by a producer whose door it is on.
void tell_aside(Unit& unit, const orders::StepAside& told) noexcept {
    // A turret already on its way down was told so by somebody: it stays down.
    const bool redeploy
        = unit.aside.redeploy || (unit.kind == UnitKind::DeployedTurret && unit.deploy_ticks == 0);
    unit.aside = Aside{
        true,
        redeploy,
        TileXY{static_cast<std::uint8_t>(told.tile_x), static_cast<std::uint8_t>(told.tile_y)},
        TileXY{static_cast<std::uint8_t>(told.site_x), static_cast<std::uint8_t>(told.site_y)},
        static_cast<std::uint8_t>(told.site_width),
        static_cast<std::uint8_t>(told.site_height)};
}

/// The unit an order shoots at, if its kind has one that must be a living enemy.
const UnitId* order_target(const Order& order) noexcept {
    if (const auto* attack = std::get_if<orders::Attack>(&order.payload)) {
        return &attack->target;
    }
    if (const auto* fire = std::get_if<orders::FocusFire>(&order.payload)) {
        return &fire->target;
    }
    if (const auto* follow = std::get_if<orders::Follow>(&order.payload)) {
        return &follow->target; // a living unit of either side, never itself: the same rule
    }
    if (const auto* defend = std::get_if<orders::Defend>(&order.payload)) {
        return &defend->target; // chosen by the issuer, as an attack's is: the same rule again
    }
    if (const auto* repair = std::get_if<orders::Repair>(&order.payload)) {
        return &repair->target; // living and never the truck itself, as the rest are
    }
    return nullptr;
}

/// Whether `queue` takes one more entry of `kind` under `batch`: a QUEUE IS ONE BATCH (Harri,
/// 2026-10-28). An empty queue takes anything, so a batch's first entry fixes its kind and its
/// token; after that only the same kind under the same token joins, up to the cap -- which is the
/// batch's own, not a pool shared with any other. A lone build's id lies above every token an order
/// can carry, so no order matches it: it closes the queue to everything until it is done.
/// G199: and the same gun on it (`mount`, none for the kind's own): one batch is one thing built.
bool build_fits(const BuildQueue& queue, UnitKind kind, std::uint32_t batch,
                WeaponId mount) noexcept {
    if (queue.count == 0) {
        return true;
    }
    const BuildEntry& front = queue.entries.at(0);
    return queue.count < kBuildQueueDepth && front.kind == kind && front.batch == batch
           && front.weapon == mount;
}

bool order_is_valid(const std::vector<Unit>& units, const std::vector<Pool>& pools,
                    const Order& order, std::uint64_t seed) noexcept {
    const Unit* unit = find_const(units, order.unit);
    if (unit == nullptr || !unit->alive) {
        return false;
    }
    // A DEPLOYED SCAVENGER CAN NEVER BE UN-DEPLOYED (Harri, 2026-10-31): it takes no order at all,
    // so there is no recall, no move and no second deploy. Its 20 is committed while it lives.
    if (unit->kind == UnitKind::DeployedScavenger) {
        return false;
    }
    if (const auto* deploy = std::get_if<orders::Deploy>(&order.payload)) {
        // A recycler deploys onto a site it can stand on; a scavenger onto a biometal POOL no other
        // deployed scavenger holds (ONE PER POOL, either side's). Nothing else deploys -- which is
        // also what refuses a second deploy, since the first changed the kind.
        if (unit->kind == UnitKind::Scavenger) {
            const Pool* pool = pool_at(pools, deploy->tile_x, deploy->tile_y);
            return pool != nullptr && !pool_taken(units, *pool);
        }
        if (is_turret(unit->kind)) {
            // A turret deploys wherever it can stand. A spot too near a deployed unit is not
            // refused HERE (G151): the turret is moved on to clear ground when it gets there.
            return tile_passable(seed, deploy->tile_x, deploy->tile_y)
                   && !building_blocks(units, deploy->tile_x, deploy->tile_y);
        }
        return unit->kind == UnitKind::Recycler
               && deploy_site_ok(seed, units, deploy->tile_x, deploy->tile_y);
    }
    // G126: A POSTURE names a row of the table, and `flee_on` is a whole per cent in the range the
    // file's own key takes. Any living unit that takes orders may be told either.
    if (const auto* set = std::get_if<orders::SetPosture>(&order.payload)) {
        return static_cast<std::size_t>(set->posture) < kPostures.size();
    }
    if (const auto* set = std::get_if<orders::SetFleeOn>(&order.payload)) {
        static_assert(kMinFleeOn == 0, "an unsigned per cent has no lower end to ask about");
        return set->per_cent <= kMaxFleeOn;
    }
    if (std::holds_alternative<orders::KeepWheels>(order.payload)) {
        return unit->kind == UnitKind::Scavenger; // G168: nobody else takes a pool
    }
    // G180: STEP ASIDE is for what can leave the site: a vehicle, or a turret off its mount.
    if (const auto* step = std::get_if<orders::StepAside>(&order.payload)) {
        constexpr int kMaxSide = UINT8_MAX;
        const Footprint site{step->site_x, step->site_y, step->site_width, step->site_height};
        return (profile(unit->kind).mobile || unit->kind == UnitKind::DeployedTurret) && site.x >= 0
               && site.y >= 0 && site.x < kMapTiles && site.y < kMapTiles && site.width > 0
               && site.height > 0 && site.width <= kMaxSide && site.height <= kMaxSide
               && !site.covers(step->tile_x, step->tile_y)
               && tile_passable(seed, step->tile_x, step->tile_y)
               && !building_blocks(units, step->tile_x, step->tile_y);
    }
    // PLACE is a Constructor's, for a kind it may place and a site `place_ok` accepts. The bank is
    // not asked here (this function sees no bank): `Sim::enqueue` and the apply step ask it.
    if (const auto* placed = std::get_if<orders::Place>(&order.payload)) {
        return unit->kind == UnitKind::Constructor
               // G132: a side at its cap places nothing either. (G147: a building takes no place
               // under the cap any more, but the refusal is G132's and was not asked to move.)
               && !at_unit_cap(side_unit_count(units, unit->side))
               // G156: one site a builder, whoever commands it.
               && !builder_busy(units, *unit)
               && place_ok(seed, units, placed->kind, placed->turned, placed->tile_x,
                           placed->tile_y);
    }
    // JUMP (M5) is a mobile vehicle's, off the ground and at speed: `kJumpSpeedRaw` or better,
    // read off the velocity its last tick's steering gave it. A unit already in the air cannot
    // jump again, and one below the speed simply does not leave the ground (his rule: "below a
    // threshold you just bump the obstacle").
    if (std::holds_alternative<orders::Jump>(order.payload)) {
        const std::int64_t vx = unit->vx.raw;
        const std::int64_t vy = unit->vy.raw;
        return profile(unit->kind).mobile && !airborne(*unit)
               && isqrt(vx * vx + vy * vy) >= kJumpSpeedRaw;
    }
    // BOOST (G10) is a mobile vehicle's: nothing about a building can be let go of by the ground.
    if (std::holds_alternative<orders::Boost>(order.payload)) {
        return profile(unit->kind).mobile;
    }
    // UN-DEPLOY is a deployed turret's alone (a plain turret has nothing to take down, and a
    // deployed scavenger takes no order at all, above).
    if (std::holds_alternative<orders::Undeploy>(order.payload)) {
        return unit->kind == UnitKind::DeployedTurret;
    }
    // DEFEND is a turret's, plain or deployed, and needs somebody to defend against: the generic
    // target rule below (a living unit, never itself) is the rest of it.
    if (std::holds_alternative<orders::Defend>(order.payload) && !is_turret(unit->kind)) {
        return false;
    }
    // REPAIR is a truck's, and only for a patient of its own side: a truck mends what is its
    // side's, and the generic target rule below is the rest of it (living, never itself).
    if (const auto* repair = std::get_if<orders::Repair>(&order.payload)) {
        const Unit* patient = find_const(units, repair->target);
        if (unit->kind != UnitKind::ServiceTruck || patient == nullptr
            || patient->side != unit->side) {
            return false;
        }
    }
    if (const auto* build = std::get_if<orders::Build>(&order.payload)) {
        // A BUILD goes to a producer, by KIND (a side may have several), for a kind that has a
        // price and a time, under a token an order can carry, and only into a queue that is empty
        // or already holds this very batch (`build_fits`). The same check runs when the order is
        // applied; `Sim::enqueue` additionally weighs the builds already pending this tick.
        // A factory still being BUILT (K3) is a site, not a producer: it takes no queue yet.
        // G199: with a gun its hull may carry, or none named.
        // G132: and not from a side at its unit cap (`at_unit_cap`): the entry would only wait.
        return is_producer(unit->kind) && !under_construction(*unit) && is_queueable(build->kind)
               && (build->weapon == WeaponId::None || may_mount(build->kind, build->weapon))
               && build->batch <= kMaxBatchToken
               && build_fits(unit->queue, build->kind, build->batch,
                             mount_of(build->kind, build->weapon))
               && !at_unit_cap(side_unit_count(units, unit->side));
    }
    // CANCELLING A SITE (G114) is the site's own: the order addresses the building under
    // construction. A finished building takes none (it is recycled, for half).
    if (std::holds_alternative<orders::CancelSite>(order.payload)) {
        return under_construction(*unit);
    }
    // CANCELLING a queue is a producer's, whatever the queue holds (an empty one takes it and is
    // unchanged), so an order laid down in the same tick as a build is never judged against a
    // queue it has not seen yet.
    if (std::holds_alternative<orders::CancelBuild>(order.payload)) {
        return is_producer(unit->kind);
    }
    if (const auto* recycle = std::get_if<orders::Recycle>(&order.payload)) {
        // A RECYCLE goes into a LIVING recycler of the unit's OWN side: the base is the side's, and
        // recycling into the enemy's would hand it the scrap. A unit may not name itself (the
        // recycler cannot recycle itself), and the target must be a recycler kind -- the vehicle or
        // the building, since "the recycler" means the base either way.
        const Unit* target = find_const(units, recycle->recycler);
        return target != nullptr && target->alive && target->id != unit->id
               && target->side == unit->side
               && (target->kind == UnitKind::Recycler
                   || target->kind == UnitKind::DeployedRecycler);
    }
    if (const UnitId* id = order_target(order)) {
        const Unit* target = find_const(units, *id);
        // Any live unit is a legal explicit target, the issuer's own side included: the player may
        // deliberately shoot his own. Only auto-engagement is restricted to hostiles. A unit may
        // never name ITSELF, though: it sits at distance zero from itself, so the order would be
        // accepted and the unit would shoot itself dead without the player aiming at anything.
        return target != nullptr && target->alive && target->id != unit->id;
    }
    return true;
}

/// The world as the mover sees it: one question, answered from the seed and from the buildings
/// standing on it. A designed map answers the same question from its own tiles, and a route planner
/// asks it many times, without the sim caring. A building's footprint cannot be entered, exactly as
/// a crater cannot (`building_blocks`); the terrain's own answer is unchanged.
struct WorldGround {
    std::uint64_t seed;
    std::span<const Unit> units;
    /// Whether any unit in `units` has a solid body (`has_solid_body`: a footprint, or since G26 a
    /// wheeled recycler -- so in a battle with a recycler this is always yes). While none does --
    /// every battle until something deploys -- `building_blocks` is "no" for every tile, and asking
    /// it per tile anyway cost the route planner a fifth of its time (protekt-measure 2400: 99.6 s
    /// without the question, 122.2 s asking it of every tile). `ground_of` reads it off the units.
    bool buildings;
    /// The world-anchored volumes (`Scenario::volumes`): terrain that stops a unit at some heights.
    std::span<const PlacedVolume> terrain{};
    /// How high above the ground the unit asking is (`Unit::lift`): zero for the route planner and
    /// every caller that is not a unit in the air, so a grounded unit's answer is unchanged.
    Fixed lift{};
    /// HOW TALL the unit asking is (G16, `body_height_of` its kind): a volume stops it where its
    /// span overlaps the unit's (`volume_stops`). Only a ground with volumes or buildings on it
    /// reads it, and `ground_of` -- the one way such a ground is made -- takes it from the asker.
    Fixed body{};
    /// WHERE the asking unit's span STARTS (G18, `span_floor_of` its kind): the ride height for a
    /// ground unit -- the default, so a ground nobody asks as a unit is a ground unit's -- and the
    /// flight altitude for an aircraft. Every height question below passes it to the one rule
    /// (`volume_stops`); nothing here names a kind.
    Fixed floor{kRideHeight};
    /// WHO is asking (G26, `Asker`): a wheeled recycler is not stopped by its own body, and a unit
    /// inside one may drive out of it. Nobody, for a ground no unit asks.
    Asker asker{};
    [[nodiscard]] std::int64_t factor(int tile_x, int tile_y) const noexcept {
        if (buildings && building_stops_units(units, tile_x, tile_y, lift, body, floor, asker)) {
            return 0;
        }
        for (const PlacedVolume& placed : terrain) {
            if (placed_solid_at(placed, tile_x, tile_y)
                && volume_stops(placed.volume, lift, body, floor)) {
                return 0;
            }
        }
        // A map's solid mask stops a unit whatever its terrain says -- at the heights G18 gives it
        // (`kSolidGround`, ground to the tallest roof), asked by the same rule as every volume.
        if (world::ground_solid(tile_x, tile_y) && volume_stops(kSolidGround, lift, body, floor)) {
            return 0;
        }
        const world::Tile tile = world::sample(seed, tile_x, tile_y);
        return terrain_speed_factor(tile.terrain).raw;
    }
    /// The tile's height, at the tile's CORNER (the drawn ground's convention): what the slope
    /// rules read -- the press (`plan_press`) and the wall it makes (`drivable`), which the mover
    /// (`plan_step`) and the route planner (`plan_route`, through `HasHeights`) both ask.
    [[nodiscard]] int height(int tile_x, int tile_y) const noexcept {
        return world::sample(seed, tile_x, tile_y).height;
    }
};

/// The ground as `asker` sees it now, with `WorldGround::buildings` read off the units: at the
/// height `lift` (its own `Unit::lift` in the air, zero for what it plans over) and at ITS OWN body
/// height (G16, `body_height_of`), so a volume a short vehicle passes under is open to it and shut
/// to a tall one. No default for either: every ground a unit is judged on names whose it is.
[[nodiscard]] WorldGround ground_of(std::uint64_t seed, std::span<const Unit> units,
                                    std::span<const PlacedVolume> terrain, const Unit& asker,
                                    Fixed lift) noexcept {
    const bool buildings = std::any_of(units.begin(), units.end(), [](const Unit& unit) {
        return unit.alive && has_solid_body(unit);
    });
    return WorldGround{seed,
                       units,
                       buildings,
                       terrain,
                       lift,
                       body_height_of(asker.kind),
                       span_floor_of(asker.kind),
                       Asker{true, asker.id, asker.x, asker.y}};
}

/// Where a position-bearing order sends the unit; unused points are the origin, as they always
/// were.
/// The middle of a whole tile: where a scavenger stands on its pool.
[[nodiscard]] Fixed tile_centre_of(int tile) noexcept {
    return fixed_add(Fixed::from_int(tile), Fixed::from_raw(Fixed::kOne / 2));
}

void apply_posted(Unit& unit, Stance stance, Fixed x, Fixed y, Fixed x2, Fixed y2) noexcept {
    unit.stance = stance;
    unit.guard_x = clamp_pos(x);
    unit.guard_y = clamp_pos(y);
    unit.patrol_x = clamp_pos(x2);
    unit.patrol_y = clamp_pos(y2);
    unit.target = UnitId{};
    unit.route.age = kRouteAgeFresh; // a new goal re-plans at once; the same goal keeps its route
    unit.fetch_beats = 0; // a new order is a new trip: nothing carries over from the old one
    unit.patience = DeployPatience{}; // G144: nor any retries of a deploy
}

/// One tick of sideways drift. Applied where the order is, not stored: the lateral term is an input
/// like a throttle, so a tick with no Strafe order has none, and a zero direction moves nothing.
/// The step goes through the same terrain rule as any move, but a strafe never starts or ends a
/// detour -- that state belongs to the unit's MoveTo.
///
/// The vector's LENGTH is the throttle the driver's eased input asks for, capped at one tile-unit
/// (Fixed::kOne); its direction is where. A full-length vector therefore gives exactly 3/4 of the
/// unit's speed, as it always did -- which is why a commander that sends one (the AI) behaves
/// exactly as before. Integer parts only, and a zero length returns before any division.
void apply_strafe(Unit& unit, const orders::Strafe& strafe, const WorldGround& ground) noexcept {
    const UnitProfile prof = profile(unit);
    const std::int64_t length = isqrt(static_cast<std::int64_t>(strafe.dx.raw) * strafe.dx.raw
                                      + static_cast<std::int64_t>(strafe.dy.raw) * strafe.dy.raw);
    // A FALLING unit is driven by nothing (G8): a strafe is the engine's, and its speed across the
    // map is the one it left the ground with (`glide`). (A jump is steered in the air, as M5 made
    // it, strafe and all.)
    if (!prof.mobile || length == 0 || unit.falling) {
        return;
    }
    const std::int64_t full = prof.max_speed.raw * kStrafeSpeedNumerator / kStrafeSpeedDenominator;
    const std::int64_t speed = full * std::min<std::int64_t>(length, Fixed::kOne) / Fixed::kOne;
    if (speed == 0) {
        return;
    }
    StepRequest request;
    request.x = unit.x;
    request.y = unit.y;
    request.want_dx = strafe.dx.raw * speed / length;
    request.want_dy = strafe.dy.raw * speed / length;
    request.speed = speed;
    const StepPlan plan = plan_step(request, ground);
    if (!plan.moved) {
        return;
    }
    unit.x = Fixed::from_raw(static_cast<std::int32_t>(
        std::clamp<std::int64_t>(unit.x.raw + plan.step.dx, 0, kMaxPosRaw)));
    unit.y = Fixed::from_raw(static_cast<std::int32_t>(
        std::clamp<std::int64_t>(unit.y.raw + plan.step.dy, 0, kMaxPosRaw)));
    unit.still_ticks = 0; // moved: a turret is unmounted
}

/// PLACE, the whole of it (defined beside `fresh_unit`): pays the cost and stands the building.
/// Stands `unit` at the centre of `site`: an EVEN side's centre is a tile corner, which is where
/// `fresh_unit` already put it; an ODD side's (POWER's one tile) is the middle of the middle tile,
/// half a tile on.
void centre_on_footprint(Unit& unit, const Footprint& site) noexcept {
    constexpr std::int32_t kHalf = Fixed::kOne / 2;
    unit.x = Fixed::from_raw(unit.x.raw + (site.width % 2 != 0 ? kHalf : 0));
    unit.y = Fixed::from_raw(unit.y.raw + (site.height % 2 != 0 ? kHalf : 0));
}

void place_building(std::vector<Unit>& units, std::vector<Scrap>& scraps, std::uint64_t seed,
                    std::uint32_t& next_id, std::array<std::uint16_t, 2>& ore, UnitId builder,
                    const orders::Place& order) noexcept;

void sweep_deploy_ground(std::vector<Scrap>& scraps, std::uint64_t seed,
                         const std::vector<Unit>& units, const Footprint& site) noexcept;

void set_way(Unit& unit, std::int64_t speed, std::int64_t dx, std::int64_t dy) noexcept;

/// G124: whether an order of `kind` tells its unit where to be or what to go and do -- the orders
/// that outrank a posture. The trigger (`Fire*`, `FocusFire`), the helm (`Strafe`, `Jump`, `Boost`,
/// `TakeControl`) and a producer's queue and sites do not: they say nothing about where the hull
/// goes. No default, so a new kind is a -Wswitch error until it is sorted here.
[[nodiscard]] constexpr bool orders_the_hull(OrderKind kind) noexcept {
    switch (kind) {
    case OrderKind::MoveTo:
    case OrderKind::GuardAt:
    case OrderKind::Patrol:
    case OrderKind::Attack:
    case OrderKind::Stop:
    case OrderKind::Follow:
    case OrderKind::Deploy:
    case OrderKind::Recycle:
    case OrderKind::Undeploy:
    case OrderKind::Defend:
    case OrderKind::Repair:
        return true;
    case OrderKind::FocusFire:
    case OrderKind::FireTowards:
    case OrderKind::Strafe:
    case OrderKind::FireLob:
    case OrderKind::FireFan:
    case OrderKind::FireRocket:
    case OrderKind::TakeControl:
    case OrderKind::Build:
    case OrderKind::CancelBuild:
    case OrderKind::Place:
    case OrderKind::CancelSite:
    case OrderKind::Jump:
    case OrderKind::Boost:
    case OrderKind::SetPosture: // G126: it IS the stance, not an order that outranks one
    case OrderKind::SetFleeOn:
    case OrderKind::KeepWheels: // G168: about the pools it takes unasked, not about where it goes
    case OrderKind::StepAside:  // G180: what it was doing goes on once it is out of the way
        return false;
    }
    return false;
}

/// G125: every return-leg field back to nothing (an order took the unit, or it settled for good).
/// The latch is the exception: `provoked` is for the battle, and nothing here clears it.
void clear_return_state(Unit& unit) noexcept {
    unit.post = PostKind::None;
    unit.post_x = Fixed{};
    unit.post_y = Fixed{};
    unit.alarm = false;
    unit.alarm_x = 0;
    unit.alarm_y = 0;
    unit.flee = false;
    unit.refuge = UnitId{};
    unit.ward = UnitId{};
    unit.ward_x = Fixed{};
    unit.ward_y = Fixed{};
    unit.ward_beats = 0;
    unit.roam_x = 0;
    unit.roam_y = 0;
    unit.roam_tile = TileXY{};
    unit.roam_beats = 0;
    if (unit.posture_leg != PostureLeg::Ordered) {
        unit.posture_leg = PostureLeg::Free;
    }
}

/// G125: A POST WHERE IT STANDS (`PostKind::Place`) for a unit whose posture has one and moves it
/// -- set when it is spawned or made, the "where it stopped" of the ruling. Nothing for any other.
void post_where_it_stands(Unit& unit) noexcept {
    if (posture_has_post(unit.posture) && posture_governs(unit.kind, unit.posture)) {
        unit.post = PostKind::Place;
        unit.post_x = unit.x;
        unit.post_y = unit.y;
    }
}

/// G165: a scavenger or a recycler about to become a building: it will never run again, so the
/// posture its KIND gave it goes with its wheels. One written for it is left alone, as it was.
void settle_for_good(Unit& unit) noexcept {
    if (on_kind_default(unit)) {
        clear_return_state(unit);
        unit.posture = Posture::Stand;
    }
}

/// G124/G125: AN ORDER OUTRANKS A STANCE. A unit told where to be (or to stop) is the order's from
/// now on, and its posture never moves it again (`PostureLeg::Ordered`), with two exceptions, both
/// of them A POST (`stationed_at`): a `GuardAt` on a unit whose posture has one
/// (`posture_has_post`) moves its post to the guarded place -- a `[[script.holds]]` entry is a
/// GuardAt -- and the posture goes on from there; and a scavenger's `Deploy` on a pool is its
/// job, which is its post (`acting_posture`). G166: for a worker on `seek` or `leash` (and G167: on
/// `defend`) a MoveTo is a
/// post too: it works round the spot it was sent to, and goes back to it. G165: and a unit on its
/// KIND's posture
/// (`on_kind_default`) is only suspended: the order is obeyed while it lasts, and once it is done
/// the unit is on its default again WHERE IT WAS PUT, or a worker driven anywhere once would never
/// flee again. Either way the return-leg state before it is
/// dropped -- but never `provoked`, which is for the battle. Only the hull's orders count
/// (`orders_the_hull`): the trigger, the helm and the queues leave the posture alone.
void posture_takes_order(Unit& unit, const Order& order) noexcept {
    if (!orders_the_hull(order.kind())) {
        return;
    }
    unit.aside = Aside{}; // G180: told to go somewhere else, it goes there
    unit.placed = false;  // G168: put somewhere again when it gets there (`arrived_on_order`)
    if (unit.posture == Posture::Stand) {
        if (holds_return_state(unit)) {
            clear_return_state(unit); // a posted scavenger told something else: that is its job now
        }
        return;
    }
    clear_return_state(unit);
    if (const auto* guard = std::get_if<orders::GuardAt>(&order.payload);
        guard != nullptr && posture_has_post(unit.posture)) {
        unit.posture_leg = PostureLeg::Free;
        unit.post = PostKind::Guard;
        unit.post_x = clamp_pos(guard->x); // as `apply_posted` clamps the guard point
        unit.post_y = clamp_pos(guard->y);
        return;
    }
    if (const auto* move = std::get_if<orders::MoveTo>(&order.payload);
        move != nullptr && posture_has_post(unit.posture)
        && (works_on(unit.kind, unit.posture) || shields(unit.kind, unit.posture))) {
        unit.posture_leg = PostureLeg::Free;
        unit.post = PostKind::Place;
        unit.post_x = clamp_pos(move->x);
        unit.post_y = clamp_pos(move->y);
        return;
    }
    // G168: and a truck's `Repair` is ITS job, as the pool is the scavenger's.
    if ((order.kind() == OrderKind::Deploy && unit.kind == UnitKind::Scavenger)
        || (order.kind() == OrderKind::Repair && unit.kind == UnitKind::ServiceTruck)) {
        unit.posture_leg = PostureLeg::Free;
        return;
    }
    if (on_kind_default(unit)) {
        return; // its leg is free and it has no post: it is posted where it stands when it runs
    }
    unit.posture_leg = PostureLeg::Ordered;
}

void apply_order(std::vector<Unit>& units, std::vector<Projectile>& projectiles,
                 std::vector<Sim::Shot>& shots, UnitId& driven, std::uint32_t& lone_batches,
                 std::uint32_t& next_id, std::array<std::uint16_t, 2>& ore,
                 std::vector<Scrap>& scraps, const std::vector<Pool>& pools,
                 std::span<const PlacedVolume> terrain, const Order& order, std::uint64_t seed,
                 std::uint16_t base_capacity) noexcept {
    // Re-validated here: the unit may have died between enqueue and the tick it takes effect.
    if (!order_is_valid(units, pools, order, seed)) {
        return;
    }
    Unit& unit = *find_mut(units, order.unit);
    posture_takes_order(unit, order);
    // Dispatch by kind() and read with get_if, rather than std::visit: this function is noexcept
    // and `std::visit` is not -- bad_variant_access is a terminate this code can never actually
    // reach, and a terminate is not a failure mode to admit into the tick loop. The switch has NO
    // default, so a new kind is a -Wswitch error rather than a silently ignored order.
    switch (order.kind()) {
    case OrderKind::MoveTo:
        if (const auto* o = std::get_if<orders::MoveTo>(&order.payload)) {
            apply_posted(unit, Stance::MoveTo, o->x, o->y, Fixed{}, Fixed{});
        }
        break;
    case OrderKind::GuardAt:
        if (const auto* o = std::get_if<orders::GuardAt>(&order.payload)) {
            apply_posted(unit, Stance::GuardAt, o->x, o->y, Fixed{}, Fixed{});
        }
        break;
    case OrderKind::Patrol:
        if (const auto* o = std::get_if<orders::Patrol>(&order.payload)) {
            apply_posted(unit, Stance::Patrol, o->x, o->y, o->x2, o->y2);
        }
        break;
    case OrderKind::Attack:
        if (const auto* o = std::get_if<orders::Attack>(&order.payload)) {
            if (scoots(unit.kind) && unit.stance != Stance::Attack) {
                // No spot is pending when an engagement begins: it holds the ground it stands on
                // until its first shot picks the next. (A re-issued Attack keeps its spot.)
                unit.guard_x = unit.x;
                unit.guard_y = unit.y;
            }
            unit.stance = Stance::Attack;
            unit.target = o->target;
            unit.route.age = kRouteAgeFresh;
        }
        break;
    case OrderKind::Follow:
        if (const auto* o = std::get_if<orders::Follow>(&order.payload)) {
            unit.stance = Stance::Follow;
            unit.target = o->target;
            unit.route.age = kRouteAgeFresh;
        }
        break;
    case OrderKind::Stop:
        unit.stance = Stance::Idle;
        unit.target = UnitId{};
        unit.focus_target = UnitId{}; // and hold fire
        unit.route = Route{};
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        break;
    case OrderKind::FocusFire:
        if (const auto* o = std::get_if<orders::FocusFire>(&order.payload)) {
            // Nothing but the target: no stance, no destination, no velocity. The shot it names
            // clears it, and so does Stop.
            unit.focus_target = o->target;
        }
        break;
    case OrderKind::Strafe:
        if (const auto* o = std::get_if<orders::Strafe>(&order.payload)) {
            apply_strafe(unit, *o, ground_of(seed, units, terrain, unit, unit.lift));
        }
        break;
    case OrderKind::Recycle:
        if (const auto* o = std::get_if<orders::Recycle>(&order.payload)) {
            // Drive to the recycler's CURRENT position; `recycle_step` re-aims every tick, so a
            // recycler still on wheels is followed rather than chased to where it used to be.
            const Unit* target = find_const(units, o->recycler);
            if (target != nullptr) {
                unit.stance = Stance::Recycle;
                unit.target = o->recycler;
                unit.guard_x = target->x;
                unit.guard_y = target->y;
                unit.route.age = kRouteAgeFresh;
            }
        }
        break;
    case OrderKind::Deploy:
        if (const auto* o = std::get_if<orders::Deploy>(&order.payload)) {
            // Off to the site's centre, as a MoveTo would go; the countdown starts once it is there
            // (`deploy_step`). A new deploy order starts the count again from nothing.
            if (is_turret(unit.kind)) {
                // A turret goes to the middle of the tile it was pointed at. A DEPLOYED one keeps
                // its `deploy_ticks`, which count its un-deploy: the order is "take it down, go
                // there, put it up", and the first leg must not lose its progress.
                apply_posted(unit, Stance::Deploy, tile_centre_of(o->tile_x),
                             tile_centre_of(o->tile_y), Fixed{}, Fixed{});
                if (unit.kind == UnitKind::Turret) {
                    unit.deploy_ticks = 0;
                }
                break;
            }
            if (unit.kind == UnitKind::Scavenger) {
                // A scavenger goes to the middle of its pool's tile.
                apply_posted(unit, Stance::Deploy, tile_centre_of(o->tile_x),
                             tile_centre_of(o->tile_y), Fixed{}, Fixed{});
                unit.deploy_ticks = 0;
                break;
            }
            const Footprint site = footprint_at(o->tile_x, o->tile_y);
            apply_posted(unit, Stance::Deploy, Fixed::from_int(site.centre_x()),
                         Fixed::from_int(site.centre_y()), Fixed{}, Fixed{});
            unit.deploy_ticks = 0;
        }
        break;
    case OrderKind::FireLob:
        if (const auto* o = std::get_if<orders::FireLob>(&order.payload)) {
            // The player's mortar: FireTowards' rules (armed, reloaded, mounted, no naming
            // oneself, no Fired event) with the MORTAR's shell, damage and reload.
            const UnitProfile prof = profile(unit);
            const WeaponSpec& shell = weapon_spec(WeaponId::Mortar);
            if (prof.weapon_range.raw > 0 && prof.damage > 0 && unit.cooldown == 0
                && is_mounted(unit)) {
                const UnitId aimed_at = o->aimed_at == unit.id ? UnitId{} : o->aimed_at;
                projectiles.push_back(launch_lob(unit, o->dir_x, o->dir_y, o->dir_z, aimed_at,
                                                 shell.damage, seed, o->round));
                shots.push_back(
                    Sim::Shot{unit.id, UnitId{}, WeaponId::Mortar, o->dir_x.raw, o->dir_y.raw});
                unit.cooldown = shell.cooldown;
            }
        }
        break;
    case OrderKind::FireTowards:
        if (const auto* o = std::get_if<orders::FireTowards>(&order.payload)) {
            // The player's trigger: the bolt is launched here, where the order is applied, and the
            // gun reloads as it does after any other shot. A gun still reloading, or a unit with
            // none, fires nothing. The bolt flies on through this tick's step 3, along the
            // direction and nowhere else. `aimed_at` only says whose miss the bolt measures.
            // A unit may not name itself: its own bolt starts on top of it.
            const UnitProfile prof = profile(unit);
            if (prof.weapon_range.raw > 0 && prof.damage > 0 && unit.cooldown == 0
                && is_mounted(unit)) {
                const UnitId aimed_at = o->aimed_at == unit.id ? UnitId{} : o->aimed_at;
                fan_out(
                    launch_towards(unit, o->dir_x, o->dir_y, o->dir_z, aimed_at, prof.damage, seed),
                    gun_of(unit).pellets, gun_of(unit).cone_half_tan, projectiles);
                // The rule: the sim reports `Fired` for the shots it decided to make (gun fire); a
                // player's manual shot is the app's to announce, with its own sound. So the Shot is
                // recorded with NO target whatever `aimed_at` says -- a valid target here is what
                // the observer turns into a Fired event, and the player would hear it twice.
                shots.push_back(
                    Sim::Shot{unit.id, UnitId{}, weapon_of(unit), o->dir_x.raw, o->dir_y.raw});
                unit.cooldown = prof.cooldown_ticks;
            }
        }
        break;
    case OrderKind::FireFan:
        if (const auto* o = std::get_if<orders::FireFan>(&order.payload)) {
            // THE SHOTGUN'S TRIGGER (A): FireTowards' rules -- armed, mounted, reloaded, no naming
            // oneself, no Fired event -- with the WEAPON's own numbers from `kShotgunSpec`: its
            // per-pellet damage, its pellet count and cone, its flat flight and its tripled reload.
            // The order carries the aim only; the balance numbers are the spec row's, so retuning
            // the gun does not change what a recorded battle meant (as with FireLob and the
            // mortar).
            const WeaponSpec& gun = kShotgunSpec;
            if (gun.damage > 0 && gun.pellets > 1 && unit.cooldown == 0 && is_mounted(unit)) {
                const UnitId aimed_at = o->aimed_at == unit.id ? UnitId{} : o->aimed_at;
                fan_out(launch_towards(unit, o->dir_x, o->dir_y, o->dir_z, aimed_at, gun.damage,
                                       seed, gun),
                        gun.pellets, gun.cone_half_tan, projectiles);
                shots.push_back(Sim::Shot{unit.id, UnitId{}, gun.id, o->dir_x.raw, o->dir_y.raw});
                unit.cooldown = gun.cooldown;
            }
        }
        break;
    case OrderKind::FireRocket:
        if (const auto* o = std::get_if<orders::FireRocket>(&order.payload)) {
            // THE ROCKET'S TRIGGER (B), FireFan's rule for a single bolt: armed, mounted, reloaded,
            // no naming oneself, no Fired event, and the WEAPON's own numbers from `kRocketSpec` --
            // its long reach, its triple damage, its quintuple reload and its three-quarter bolt
            // speed. ONE bolt: `pellets` is zero, so there is no fan to spread (the hull's gun
            // fires through FireTowards, which still reads the shooter's kind).
            const WeaponSpec& gun = kRocketSpec;
            if (gun.range.raw > 0 && gun.damage > 0 && unit.cooldown == 0 && is_mounted(unit)) {
                const UnitId aimed_at = o->aimed_at == unit.id ? UnitId{} : o->aimed_at;
                projectiles.push_back(launch_towards(unit, o->dir_x, o->dir_y, o->dir_z, aimed_at,
                                                     gun.damage, seed, gun));
                shots.push_back(Sim::Shot{unit.id, UnitId{}, gun.id, o->dir_x.raw, o->dir_y.raw});
                unit.cooldown = gun.cooldown;
            }
        }
        break;
    case OrderKind::Build:
        if (const auto* o = std::get_if<orders::Build>(&order.payload)) {
            // Joins the back of the producer's queue. A lone build (batch 0) takes the next id of
            // the sim's own, above every token an order can carry; a shift run keeps its token.
            const std::uint32_t batch = o->batch != 0 ? o->batch : kFirstLoneBatch + lone_batches++;
            unit.queue.entries.at(unit.queue.count)
                = BuildEntry{o->kind, batch, mount_of(o->kind, o->weapon)};
            ++unit.queue.count;
        }
        break;
    case OrderKind::CancelBuild:
        // The rest of the queue goes, the entry under way included. That entry paid its whole cost
        // on the tick it started (`production_step`), and nothing of it was built, so the cost
        // comes back; an entry still waiting for scrap paid nothing and returns nothing. The
        // units the queue already delivered are units like any other and stay. Step 6b clamps a
        // bank the refund pushed past its store.
        if (unit.queue.count > 0 && unit.queue.left > 0) {
            std::uint16_t& bank = ore.at(static_cast<std::size_t>(unit.side));
            const BuildEntry& front = unit.queue.entries.at(0);
            bank = static_cast<std::uint16_t>(bank + price_of(front.kind, front.weapon));
        }
        unit.queue = BuildQueue{};
        break;
    case OrderKind::Undeploy:
        // The count itself is `turret_deploy_step`'s; the order only says "take it down".
        unit.stance = Stance::Undeploy;
        unit.target = UnitId{};
        break;
    case OrderKind::Defend:
        if (const auto* o = std::get_if<orders::Defend>(&order.payload)) {
            unit.stance = Stance::Defend;
            unit.target = o->target;
            unit.route.age = kRouteAgeFresh;
            if (unit.kind == UnitKind::Turret) {
                unit.deploy_ticks = 0; // a deployed turret's count is its un-deploy: keep it
            }
        }
        break;
    case OrderKind::Repair:
        if (const auto* o = std::get_if<orders::Repair>(&order.payload)) {
            unit.stance = Stance::Repair;
            unit.target = o->target;
            unit.route.age = kRouteAgeFresh;
        }
        break;
    case OrderKind::Place:
        if (const auto* o = std::get_if<orders::Place>(&order.payload)) {
            // `unit` is not touched again: pushing the building may move the table.
            place_building(units, scraps, seed, next_id, ore, unit.id, *o);
        }
        break;
    case OrderKind::CancelSite: {
        // G114. The site goes quietly -- no impact, so step 6 scatters no wreck -- and the WHOLE
        // price it was paid at placement comes back into the side's bank as far as the store
        // holds NOW: the capacity of THIS tick (`store_capacity`, scavengers included), not the
        // one the site was placed under. What does not fit is lost (`store_credit`).
        std::uint16_t& bank = ore.at(static_cast<std::size_t>(unit.side));
        bank = store_credit(bank, spec_of(unit.kind).cost(),
                            store_capacity(units, unit.side, base_capacity));
        unit.alive = false;
        unit.hp = 0;
        unit.stance = Stance::Dead;
        unit.target = UnitId{};
        unit.build_left = 0;
        break;
    }
    case OrderKind::SetPosture:
        if (const auto* o = std::get_if<orders::SetPosture>(&order.payload)) {
            // G126: the stance menu's choice, through the setter the file's `stance` uses -- and
            // WRITTEN for this unit, as a group's stance is, so a posted scavenger's default is
            // off once he has said what it does. G187: a turret's menu has no such row, so only an
            // older save's log says this to one; it is no word of the file's for the trace.
            if (!is_turret(unit.kind)) {
                take_posture(unit, o->posture, true);
            }
        }
        break;
    case OrderKind::SetFleeOn:
        if (const auto* o = std::get_if<orders::SetFleeOn>(&order.payload)) {
            take_flee_on(unit, o->per_cent); // G126: the setter the file's `flee_on` uses
        }
        break;
    case OrderKind::KeepWheels:
        unit.keeps_wheels = true;
        break;
    case OrderKind::StepAside:
        if (const auto* o = std::get_if<orders::StepAside>(&order.payload)) {
            tell_aside(unit, *o);
        }
        break;
    case OrderKind::Jump:
        // Off the ground at the launch speed. The route is dropped: a jump is a hop along the line
        // it was begun on, so the unit steers straight at its goal while it is in the air
        // (`steer`) and plans afresh from wherever it lands.
        unit.lift_v = kJumpLaunch;
        unit.route = Route{};
        break;
    case OrderKind::Boost:
        if (const auto* o = std::get_if<orders::Boost>(&order.payload)) {
            unit.grip_released = o->held; // the movement step reads it (`press`)
        }
        break;
    case OrderKind::TakeControl:
        // THE PLAYER TAKES THE HELM: one slot, so this unit becomes the driven one and the last
        // one (if any) is released. Nothing else about the unit changes -- no stance, no
        // destination, no velocity -- because the player steers it every tick. The boost is the
        // DRIVER's (G10): the hull he leaves gets the ground's grip back. G154: the way the unit
        // has on as he takes it is the way his helm starts from, so it is not stopped dead.
        if (driven != order.unit) {
            if (Unit* left = find_mut(units, driven); left != nullptr) {
                left->grip_released = false;
            }
            const std::int64_t vx = unit.vx.raw;
            const std::int64_t vy = unit.vy.raw;
            set_way(unit, isqrt((vx * vx) + (vy * vy)), vx, vy);
        }
        driven = order.unit;
        break;
    }
}

struct Coord {
    int x;
    int y;
};

// The tile itself when `ok` accepts it; otherwise the first tile `ok` accepts scanning square rings
// of growing radius in row-major order. The wish itself when nothing anywhere is acceptable.
// `max_radius` bounds the scan (the whole map by default); the wish is the answer when none is
// found.
template <class Ok>
Coord nearest_where(int x, int y, Ok ok, int max_radius = kMapTiles - 1) noexcept {
    if (ok(x, y)) {
        return Coord{x, y};
    }
    for (int r = 1; r <= max_radius; ++r) {
        for (int dy = -r; dy <= r; ++dy) {
            const int step = (dy == -r || dy == r) ? 1 : 2 * r;
            for (int dx = -r; dx <= r; dx += step) {
                if (ok(x + dx, y + dy)) {
                    return Coord{x + dx, y + dy};
                }
            }
        }
    }
    return Coord{x, y};
}

// A tile a unit may stand on: passable terrain (`tile_passable`, which is on the map and not a
// crater) and no building's footprint (`building_blocks`).
bool standable(std::uint64_t seed, std::span<const Unit> units, int tx, int ty) noexcept {
    return tile_passable(seed, tx, ty) && !building_blocks(units, tx, ty);
}

/// The sim's own RNG stream for a scoot's first-tried hop: world 0, sim 1, ai 2, scenario 3 and the
/// pool's 4 to 6 are taken elsewhere.
constexpr std::uint64_t kScootStream = 7;

/// cos and sin, Q16.16, of every sector's angle (`kScootSectors` of them, 22.5 degrees apart). A
/// table, because the sim has no trigonometry.
constexpr std::array<std::array<std::int32_t, 2>, kScootSectors> kSectorDirections{{
    {65536, 0},
    {60547, 25080},
    {46341, 46341},
    {25080, 60547},
    {0, 65536},
    {-25080, 60547},
    {-46341, 46341},
    {-60547, 25080},
    {-65536, 0},
    {-60547, -25080},
    {-46341, -46341},
    {-25080, -60547},
    {0, -65536},
    {25080, -60547},
    {46341, -46341},
    {60547, -25080},
}};

// The nearest tile a unit may stand on (`standable`), so a unit never starts inside a crater or a
// building.
Coord nearest_passable(std::uint64_t seed, std::span<const Unit> units, int x, int y) noexcept {
    return nearest_where(x, y,
                         [seed, units](int tx, int ty) { return standable(seed, units, tx, ty); });
}

// Whether a building may be PLACED with its north-west tile here: the site is one a deploy could
// use (`deploy_site_ok`), and no living unit is standing inside it -- a building is never spawned
// on top of a unit, as a unit is never spawned inside a building.
bool building_fits(std::uint64_t seed, std::span<const Unit> units, FootprintSize size, int tx,
                   int ty) noexcept {
    if (!site_ok(seed, units, size, tx, ty)) {
        return false;
    }
    const Footprint site = footprint_at(size, tx, ty);
    return std::none_of(units.begin(), units.end(), [&site](const Unit& unit) {
        return unit.alive && site.covers(unit.x.floor_int(), unit.y.floor_int());
    });
}

// Sets unit.vx/vy for this tick from the unit's stance. Pure integer steering: head straight at
// the goal at max speed; once inside the arrive radius (or, for a chase, inside weapon range)
// stand still. A patrol that arrives swaps its two ends, so it walks back and forth.
constexpr std::int64_t kWaypointArriveRaw = 1 << 15; ///< half a tile

[[nodiscard]] TileXY tile_of(Fixed x, Fixed y) noexcept {
    return TileXY{static_cast<std::uint8_t>(std::clamp(x.floor_int(), 0, kMapTiles - 1)),
                  static_cast<std::uint8_t>(std::clamp(y.floor_int(), 0, kMapTiles - 1))};
}

[[nodiscard]] Fixed tile_center(std::uint8_t tile) noexcept {
    return Fixed::from_raw((static_cast<std::int32_t>(tile) << Fixed::kShift) + (Fixed::kOne / 2));
}

} // namespace

std::optional<ScootSpot> scoot_spot(std::uint64_t seed, std::span<const Unit> units,
                                    const Unit& bike, const Unit& target, Tick tick) noexcept {
    const std::int64_t range = gun_of(bike).range.raw;
    const std::int64_t reach = range - kScootMarginRaw;
    if (reach <= 0) {
        return std::nullopt;
    }
    // The sector the bike stands in, seen from the target: the direction its offset points most
    // nearly along, the lower sector on a tie.
    const std::int64_t ox = static_cast<std::int64_t>(bike.x.raw) - target.x.raw;
    const std::int64_t oy = static_cast<std::int64_t>(bike.y.raw) - target.y.raw;
    std::size_t here = 0;
    std::int64_t best_dot = 0;
    for (std::size_t k = 0; k < kSectorDirections.size(); ++k) {
        const std::int64_t dot
            = ox * kSectorDirections.at(k).at(0) + oy * kSectorDirections.at(k).at(1);
        if (k == 0 || dot > best_dot) {
            here = k;
            best_dot = dot;
        }
    }
    rng::SplitMix64 mix(rng::stream_seed(seed, kScootStream)
                        ^ (static_cast<std::uint64_t>(bike.id.value) << 32)
                        ^ static_cast<std::uint64_t>(tick));
    const std::size_t first = static_cast<std::size_t>(mix.next() % kScootSectorSteps.size());
    for (std::size_t i = 0; i < kScootSectorSteps.size(); ++i) {
        const int step = kScootSectorSteps.at((first + i) % kScootSectorSteps.size());
        const std::size_t sector
            = (here + static_cast<std::size_t>(kScootSectors + step)) % kScootSectors;
        const std::int64_t sx
            = target.x.raw + (reach * kSectorDirections.at(sector).at(0) >> Fixed::kShift);
        const std::int64_t sy
            = target.y.raw + (reach * kSectorDirections.at(sector).at(1) >> Fixed::kShift);
        const int tx = static_cast<int>(sx >> Fixed::kShift);
        const int ty = static_cast<int>(sy >> Fixed::kShift);
        if (!standable(seed, units, tx, ty)) {
            continue; // off the map, a crater or a building: the next hop
        }
        const Fixed cx = tile_center(static_cast<std::uint8_t>(tx));
        const Fixed cy = tile_center(static_cast<std::uint8_t>(ty));
        if (dist2(cx, cy, target.x, target.y) > range * range) {
            continue; // snapped to the tile's middle it would be out of range: never relocate there
        }
        return ScootSpot{cx, cy};
    }
    return std::nullopt;
}

std::optional<ScootSpot> firing_spot(std::uint64_t seed, std::span<const Unit> units,
                                     const Unit& shooter, const Unit& target) noexcept {
    const std::int64_t range = profile(shooter).weapon_range.raw;
    if (!profile(shooter.kind).mobile || range <= 0) {
        return std::nullopt;
    }
    const int home_x = shooter.x.raw >> Fixed::kShift;
    const int home_y = shooter.y.raw >> Fixed::kShift;
    std::optional<ScootSpot> best{};
    std::int64_t best_d2 = 0;
    for (int ty = home_y - kFiringSpotReachTiles; ty <= home_y + kFiringSpotReachTiles; ++ty) {
        for (int tx = home_x - kFiringSpotReachTiles; tx <= home_x + kFiringSpotReachTiles; ++tx) {
            if (!standable(seed, units, tx, ty)) {
                continue;
            }
            const Fixed cx = tile_center(static_cast<std::uint8_t>(tx));
            const Fixed cy = tile_center(static_cast<std::uint8_t>(ty));
            const std::int64_t d2 = dist2(shooter.x, shooter.y, cx, cy);
            // Strict: ties keep the first found. The line is the dear question, so it is asked
            // last, and only of a tile that would beat the best so far.
            if ((best && d2 >= best_d2) || dist2(cx, cy, target.x, target.y) > range * range
                || !has_open_lane_from(shooter, cx, cy, target, units, seed)) {
                continue;
            }
            best = ScootSpot{cx, cy};
            best_d2 = d2;
        }
    }
    return best;
}

namespace {

/// THE GROUND A ROUTE IS PLANNED OVER WHEN A FRIEND IS IN THE WAY (G13). Terrain and buildings
/// are already in `WorldGround::factor`; this adds the third thing a route goes round, A FRIEND:
/// the tiles in `friends` cannot be entered. Everything else is the ground's own answer, so the
/// planner (`plan_route`) is the go-around planner unchanged, asked about a fuller list.
struct AroundFriends {
    // BY VALUE, not a reference member: WorldGround is trivially copyable (a seed, two
    // spans, a bool and a Fixed), and a const-reference data member is a lint finding for
    // good reason -- the referent can outlive nothing. Every `ground.factor(...)` call below
    // is unchanged.
    WorldGround ground;
    std::span<const TileXY> friends;
    [[nodiscard]] std::int64_t factor(int tile_x, int tile_y) const noexcept {
        for (const TileXY tile : friends) {
            if (tile.x == tile_x && tile.y == tile_y) {
                return 0;
            }
        }
        return ground.factor(tile_x, tile_y);
    }
    [[nodiscard]] int height(int tile_x, int tile_y) const noexcept {
        return ground.height(tile_x, tile_y);
    }
};

/// How far (Chebyshev, tiles) round the mover a STANDING friend is planned around, besides the one
/// in the way: a crowd at a choke point is planned round as a crowd, not one body at a time.
inline constexpr int kFriendPlanTiles = 3;
/// G185: ... unless the unit is hemmed in: then every standing friend is.
[[nodiscard]] constexpr int friend_plan_reach(const Route& route) noexcept {
    return route.hemmed == Hemmed::No ? kFriendPlanTiles : kMapTiles;
}
/// Whether a unit is STANDING: no velocity of its own this tick (a unit later in the id order has
/// last tick's). The friends a route is planned round are the standing ones; a moving one will be
/// gone by the time the route gets there.
[[nodiscard]] constexpr bool standing(const Unit& u) noexcept {
    return u.vx.raw == 0 && u.vy.raw == 0;
}

/// The tiles a route planned for `unit` goes round because a FRIEND's body is on them (G13): for
/// every living mobile STANDING friend within `friend_plan_reach` of `unit` (and `also`, the friend
/// in its way, wherever it is), every tile whose CENTRE is inside the friend's body
/// (`clearance(unit.kind, friend.kind)`, G117). A route is followed through tile centres, and a
/// unit spawns on a tile's corner, where its body covers the four tiles round it -- the one tile
/// its corner floors to would leave three open that no unit can drive through. `unit`'s own tile is
/// never in the list (it is where a plan starts).
[[nodiscard]] std::vector<TileXY> friend_tiles(std::span<const Unit> units, const Unit& unit,
                                               const Unit* also) {
    const TileXY start = tile_of(unit.x, unit.y);
    std::vector<TileXY> tiles;
    for (const Unit& other : units) {
        if (!other.alive || other.id == unit.id || other.side != unit.side
            || other.deploy_ticks != 0 || !profile(other.kind).mobile || !standing(other)) {
            continue;
        }
        // G117: how far a tile's centre must be from THIS friend for `unit` to stand on it -- the
        // two kinds' radii together, not one number for every pair.
        const std::int64_t keep = clearance(unit.kind, other.kind);
        const TileXY at = tile_of(other.x, other.y);
        const int reach = std::max(std::abs(static_cast<int>(at.x) - start.x),
                                   std::abs(static_cast<int>(at.y) - start.y));
        if (reach > friend_plan_reach(unit.route) && (also == nullptr || other.id != also->id)) {
            continue;
        }
        for (int ty = at.y - 1; ty <= at.y + 1; ++ty) {
            for (int tx = at.x - 1; tx <= at.x + 1; ++tx) {
                if (tx < 0 || ty < 0 || tx >= kMapTiles || ty >= kMapTiles
                    || (tx == start.x && ty == start.y)) {
                    continue;
                }
                const std::int64_t cx = (static_cast<std::int64_t>(tx) << Fixed::kShift)
                                        + (Fixed::kOne / 2) - other.x.raw;
                const std::int64_t cy = (static_cast<std::int64_t>(ty) << Fixed::kShift)
                                        + (Fixed::kOne / 2) - other.y.raw;
                if ((cx * cx) + (cy * cy) < keep * keep) {
                    tiles.push_back(
                        TileXY{static_cast<std::uint8_t>(tx), static_cast<std::uint8_t>(ty)});
                }
            }
        }
    }
    return tiles;
}

/// Whether `unit` can drive in a straight line from where it stands to the centre of tile (`tx`,
/// `ty`) without coming inside the body (`clearance`, G117) of any friend. In 1/256 tile, as
/// `point_segment_dist2` is asked elsewhere.
[[nodiscard]] bool clear_of_friends(std::span<const Unit> units, const Unit& unit, int tx,
                                    int ty) noexcept {
    const std::int64_t ax = unit.x.raw >> 8;
    const std::int64_t ay = unit.y.raw >> 8;
    const std::int64_t bx = (static_cast<std::int64_t>(tx) << 8) + 128;
    const std::int64_t by = (static_cast<std::int64_t>(ty) << 8) + 128;
    for (const Unit& other : units) {
        if (!other.alive || other.id == unit.id || other.side != unit.side
            || other.deploy_ticks != 0 || !profile(other.kind).mobile) {
            continue;
        }
        const std::int64_t body = clearance(unit.kind, other.kind) >> 8;
        if (point_segment_dist2(other.x.raw >> 8, other.y.raw >> 8, ax, ay, bx, by) < body * body) {
            return false;
        }
    }
    return true;
}

/// One rung of `plan_round_friends`: the plan from the unit's tile, then -- when that fails -- the
/// way out, each search closing no more than `budget` tiles. `None` with `route` laid when there
/// is a way; else `Budget` when ANY of the searches ran out of budget (a bigger one may find it),
/// and `NoRoute` only when every one of them ran out of ground. The way out is tried only when the
/// unit's own search ran out of ground (G62): a search that ran out of budget is not a unit boxed
/// in.
///
/// THE WAY OUT: a unit whose own tile the bodies of friends crowd round -- pressed into the mouth
/// of a gap between two of them, where every tile beside its own is a friend's or is reached only
/// by cutting a friend's corner -- has no plan from its tile, though it can always back out (moving
/// away from a body is never refused). So when the plan from its tile fails, it is made from each
/// tile beside it in turn (the planner's own ring order) that is open and that the unit reaches in
/// a straight line clear of every friend (`clear_of_friends`), and that tile is the route's first
/// waypoint.
[[nodiscard]] RouteFailure plan_round_friends_within(const WorldGround& ground, const Unit& unit,
                                                     std::span<const TileXY> friends, TileXY goal,
                                                     Route& route, int budget, PlanCache& cache) {
    const AroundFriends around{ground, friends};
    const TileXY start = tile_of(unit.x, unit.y);
    Route first = route;
    if (plan_route(around, start, goal, first, budget, &cache)) {
        route = first;
        return RouteFailure::None;
    }
    RouteFailure verdict = first.failure;
    // THE BOUND (G62): the way out is for a unit HEMMED IN -- its own search ran out of GROUND. One
    // that ran out of BUDGET reached `budget` tiles and is not hemmed in: the tiles beside it
    // search the same ground and run out the same way (seven searches of 2048 tiles on his tick
    // 7005, for a route the next tier found in 8399). It climbs to the next tier instead, and
    // at the top tier it drives on its unbounded plan, as it always has.
    if (verdict == RouteFailure::Budget) {
        return verdict;
    }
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
    for (const auto& d : kRing) {
        const int nx = start.x + d[0];
        const int ny = start.y + d[1];
        if (nx < 0 || ny < 0 || nx >= kMapTiles || ny >= kMapTiles || around.factor(nx, ny) == 0
            || !clear_of_friends(ground.units, unit, nx, ny)) {
            continue;
        }
        const TileXY out{static_cast<std::uint8_t>(nx), static_cast<std::uint8_t>(ny)};
        Route from = route;
        if (!plan_route(around, out, goal, from, budget, &cache)) {
            if (from.failure == RouteFailure::Budget) {
                verdict = RouteFailure::Budget;
            }
            continue;
        }
        // The way out first, then the route from it (its last corner dropped, and the route marked
        // partial, if that is one more than a route holds).
        const int kept = std::min<int>(from.count, kMaxWaypoints - 1);
        for (int i = kept; i > 0; --i) {
            from.points.at(static_cast<std::size_t>(i))
                = from.points.at(static_cast<std::size_t>(i - 1));
        }
        from.points.at(0) = out;
        from.partial = from.partial || kept < from.count;
        from.count = static_cast<std::uint8_t>(kept + 1);
        from.next = 0;
        from.from = start;
        route = from;
        return RouteFailure::None;
    }
    return verdict;
}

/// A route for `unit` to `goal` round `friends` (`friend_tiles`) as well as terrain and buildings
/// (`plan_round_friends_within`), searched with the DETOUR BUDGET (G24, `climb_detour_tiers`):
/// the building's budget first, the mountain range's only when that one ran out of tiles, and no
/// further. True, with `route` laid, when there is one; `tally` is told how it went.
[[nodiscard]] bool plan_round_friends(const WorldGround& ground, const Unit& unit,
                                      std::span<const TileXY> friends, TileXY goal, Route& route,
                                      DetourTally& tally) {
    // One ground, so one cache for every search of the climb (G61): ten searches ask it once.
    PlanCache cache;
    const DetourClimb climb = climb_detour_tiers([&](int budget) {
        return plan_round_friends_within(ground, unit, friends, goal, route, budget, cache);
    });
    tally.searches += cache.searches;
    tally.expanded += cache.expanded;
    if (climb.found()) {
        ++tally.found_at.at(static_cast<std::size_t>(climb.tiers - 1));
        return true;
    }
    if (climb.verdict == RouteFailure::Budget) {
        ++tally.over_budget;
    } else {
        ++tally.no_way;
    }
    return false;
}

/// THE PLAN A UNIT DRIVES ON (`update_route`): to `goal` round terrain, buildings AND STANDING
/// FRIENDS (`friend_tiles`, G13) -- so a route is not laid through the gap between two parked
/// tanks that no body fits through, which the step aside would only wedge the unit into. When the
/// friends leave no way (a unit inside a parked cluster, or a way longer than the top tier of
/// `kDetourTiers` searches), the plan is the plain one over terrain and buildings, as it always
/// was: friends stand aside in time, and a unit is never refused an order because friends are
/// round it. The plain plan is unbounded, so a route that exists is always found and driven.
///
/// AND ROUND THE UNIT'S SHUNNED PLACES (G32, `Shuns`): the live ones (not lapsed at `now`) go in
/// with the friends' tiles -- the same list, the same fallback. Never its own tile nor the goal's.
/// When there is no way round them all the plan is the plain one: a shun is a preference, and a
/// unit whose every way out is shunned drives out by the way it was told not to rather than not at
/// all (it renews the shun when that fails again, and each lapses on its own).
void plan_drive(const WorldGround& ground, const Unit& unit, TileXY goal, Route& route,
                DetourTally& tally, std::uint32_t now) {
    route.no_way_round = false; // a new plan: whether a friend can be gone round is asked afresh
    if (route.hemmed == Hemmed::Pushes) { // G185: through them, by the ground's own shortest way
        (void)plan_route(ground, tile_of(unit.x, unit.y), goal, route);
        return;
    }
    std::vector<TileXY> friends = friend_tiles(ground.units, unit, nullptr);
    const TileXY here = tile_of(unit.x, unit.y);
    const std::vector<TileXY> shunned = live_shuns(unit.shuns, here, goal, now);
    friends.insert(friends.end(), shunned.begin(), shunned.end());
    if (!friends.empty() && plan_round_friends(ground, unit, friends, goal, route, tally)) {
        return;
    }
    (void)plan_route(ground, here, goal, route);
}

/// G185: how much further than touching a friend may stand and still be what holds a unit.
constexpr std::int64_t kHeldGapRaw = Fixed::kOne / 2;

/// The nearest standing friend a unit that is getting nowhere is up against (within `kHeldGapRaw`
/// of touching), or null. Ties go to the lower id.
[[nodiscard]] const Unit* friend_against(std::span<const Unit> units, const Unit& unit) noexcept {
    const Unit* nearest = nullptr;
    std::int64_t least = 0;
    for (const Unit& other : units) {
        if (!other.alive || other.id == unit.id || other.side != unit.side
            || other.deploy_ticks != 0 || !profile(other.kind).mobile || airborne(other)
            || !standing(other)) {
            continue;
        }
        const std::int64_t reach = clearance(unit.kind, other.kind) + kHeldGapRaw;
        const std::int64_t d2 = dist2(unit.x, unit.y, other.x, other.y);
        if (d2 < reach * reach && (nearest == nullptr || d2 < least)) {
            nearest = &other;
            least = d2;
        }
    }
    return nearest;
}

/// Whether `unit` has come to THE CROWD AT ITS OWN GOAL: it stands inside the disc that every
/// friend bound for (or at rest from an order to) the same tile will fill there, by the measure
/// `crowd_is_there` settles a move with. That is no pocket. Pushed into, a crowd ends with one unit
/// inside another; at its edge the drive is over, or the order ends and says who was in the way.
[[nodiscard]] bool in_goal_crowd(std::span<const Unit> units, const Unit& unit, Fixed goal_x,
                                 Fixed goal_y) noexcept {
    const TileXY goal = tile_of(goal_x, goal_y);
    std::int64_t disc = std::int64_t{kArriveRadiusRaw} * kArriveRadiusRaw;
    bool shared = false;
    for (const Unit& other : units) {
        if (!other.alive || other.id == unit.id || other.side != unit.side
            || !profile(other.kind).mobile
            || (other.stance != Stance::Idle && other.stance != Stance::MoveTo
                && other.stance != Stance::GuardAt)
            || !(tile_of(other.guard_x, other.guard_y) == goal)) {
            continue;
        }
        const std::int64_t gap = clearance(unit.kind, other.kind);
        disc += gap * gap;
        shared = true;
    }
    return shared && dist2(unit.x, unit.y, goal_x, goal_y) < disc;
}

/// G185: THE WAY OUT OF A POCKET. Called for a unit held against a friend, on the beat its stall is
/// already measured on (`kStallReplanTicks`), or when it keeps being sent to and fro
/// (`kTurnedBackLimit`): one step up `Hemmed`. First a route round EVERY standing friend, searched
/// within the detour's own budget; when there is none, or it has stalled on that one too, it PUSHES
/// its way out along the plain route ("If there is no way around, pushing is completely
/// acceptable"). The leg is not shunned: it is the friend that holds it, not the ground.
///
/// COST: at most one bounded climb (`climb_detour_tiers`) and one plain plan, and no more often
/// than a stall is granted a replan or four routes round a friend have been laid.
void plan_out_of_friends(const WorldGround& ground, Unit& unit, TileXY goal,
                         PlanMeter& meter) noexcept {
    Route& route = unit.route;
    ++meter.plans;
    route.turned_back = 0;
    if (route.hemmed == Hemmed::No) {
        route.hemmed = Hemmed::Knows;
        route.no_way_round = false;
        const std::vector<TileXY> friends = friend_tiles(ground.units, unit, nullptr);
        if (plan_round_friends(ground, unit, friends, goal, route, meter.detours)) {
            return;
        }
    }
    route.hemmed = Hemmed::Pushes;
    route.push_clear = kPushClearTicks;
    plan_drive(ground, unit, goal, route, meter.detours, meter.tick);
}

/// Keeps `unit.route` serving `goal`: plans when the goal tile has drifted more than
/// kReplanGoalDriftTiles from the one served, when the unit has strayed more than
/// kReplanOffRouteTiles from its leg, or when a truncated route has run out -- the last two (and
/// the first, once a route exists) no sooner than kReplanMinTicks after the previous plan. A plan
/// that finds no route leaves the unit with a NAMED failure (`Route::failure`), and `steer` ends
/// its order rather than steer at the goal and push for ever (it used to).
///
/// A new order lands with the route's age at `kRouteAgeFresh`: the order is the moment the unit is
/// allowed to try again, so the no-progress count starts over and a failed plan is replanned (the
/// world may have changed since), and the age is set to "settled" so a changed goal replans at
/// once while the same goal keeps its route.
void update_route(Unit& unit, Fixed goal_x, Fixed goal_y, const WorldGround& ground,
                  PlanMeter& meter) noexcept {
    Route& route = unit.route;
    bool replan = false;
    if (route.age == kRouteAgeFresh) {
        route.age = kReplanMinTicks;
        route.stall_ticks = 0;
        route.strays = 0;
        route.stall_replans = 0;
        route.closest_raw = 0;  // a new order measures its own progress
        route.build_pushes = 0; // G142: and a build order its own pushes, replans and patience
        route.build_replans = 0;
        route.no_progress_ticks = 0;
        route.blocked_known = false;
        route.hemmed = Hemmed::No; // G185: whether its friends still hem it in is asked afresh
        route.push_clear = 0;
        route.turned_back = 0;
        replan = route.failure != RouteFailure::None;
    } else if (route.age < kRouteAgeFresh - 1) {
        ++route.age; // never reaches the order marker by counting
    }
    const TileXY goal = tile_of(goal_x, goal_y);
    if (!route.has_goal) {
        replan = true;
    } else if (!replan) {
        const int drift = std::max(std::abs(static_cast<int>(goal.x) - route.goal.x),
                                   std::abs(static_cast<int>(goal.y) - route.goal.y));
        const bool settled = route.age >= kReplanMinTicks;
        const bool drifted = drift > kReplanGoalDriftTiles && settled;
        const bool spent = !route.following() && route.partial;
        if (drifted || spent) {
            replan = true;
        } else if (route.following() && settled) {
            const std::int64_t ax = static_cast<std::int64_t>(route.from.x) * 256 + 128;
            const std::int64_t ay = static_cast<std::int64_t>(route.from.y) * 256 + 128;
            const std::int64_t bx
                = static_cast<std::int64_t>(route.points.at(route.next).x) * 256 + 128;
            const std::int64_t by
                = static_cast<std::int64_t>(route.points.at(route.next).y) * 256 + 128;
            const std::int64_t off
                = point_segment_dist2(unit.x.raw >> 8, unit.y.raw >> 8, ax, ay, bx, by);
            const std::int64_t limit = static_cast<std::int64_t>(kReplanOffRouteTiles) * 256;
            // Off the leg by more than three tiles, or standing where the straight way to the
            // next waypoint is no longer one it can drive (it drifted, or was thrown, off the
            // route): the route no longer serves it.
            replan
                = off > limit * limit
                  || !route_leg_open(ground, tile_of(unit.x, unit.y), route.points.at(route.next));
            if (replan && ++route.strays > kReplanBudget) {
                route.failure = RouteFailure::NoProgress; // round and round: the order is over
                // ...and the PLACE is what failed, not the order (G32): the next plan, from
                // wherever the unit stands, goes round the leg that kept throwing it.
                shun_leg(unit.shuns, route.from, route.points.at(route.next),
                         tile_of(unit.x, unit.y), goal, meter.tick);
                return;
            }
        }
    }
    // A STALL MUST REPLAN (G33): held in one place `kStallReplanTicks` with a route it cannot
    // drive, the plan from here is a pure function of here -- so the leg that holds it is shunned
    // first, and the new plan goes round it. A spent route has no leg to shun: it is planned again
    // anyway (the goal is steered at live; a fresh plan is the only other thing a stall can
    // change).
    if (route.has_goal) {
        // G113: nearer than ever by a whole tile gives the stall replans back, so a unit that is
        // really getting there is never ended by a budget that an earlier snag spent.
        note_progress(route, isqrt(dist2(unit.x, unit.y, goal_x, goal_y)));
    }
    if (route.hemmed == Hemmed::Pushes) {
        if (route.push_clear == 0) {
            route.hemmed = Hemmed::Knows; // G185: out, and it goes round the rest of them
            replan = true;
        } else if (in_goal_crowd(ground.units, unit, goal_x, goal_y)) {
            route.hemmed = Hemmed::No; // it is where it was going: no pushing here
            replan = true;
        }
    }
    if (!replan && route.has_goal && route.failure == RouteFailure::None) {
        if (route.turned_back >= kTurnedBackLimit
            && !in_goal_crowd(ground.units, unit, goal_x, goal_y)) {
            plan_out_of_friends(ground, unit, goal, meter);
            return;
        }
        if (stall_wants_replan(route)) {
            if (friend_against(ground.units, unit) != nullptr
                && !in_goal_crowd(ground.units, unit, goal_x, goal_y)) {
                plan_out_of_friends(ground, unit, goal, meter);
                return;
            }
            if (route.following()) {
                shun_leg(unit.shuns, route.from, route.points.at(route.next),
                         tile_of(unit.x, unit.y), goal, meter.tick);
            }
            replan = true;
        } else if (stall_gives_up(route)) {
            // G113: the replans are spent and the unit sits still again: the order ends, named.
            return;
        }
    }
    if (!replan) {
        return;
    }
    ++meter.plans;
    plan_drive(ground, unit, goal, route, meter.detours, meter.tick);
}

/// A unit whose route has failed (or that has made no headway) stops asking: its order ends. It is
/// Idle and its `route.failure` says why, which is what a test, a panel or a commander reads. A
/// scavenger on a trip keeps its stance so `scavenge_step` can give the pile up and not re-pick it.
void refuse_order(Unit& unit) noexcept {
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    if (unit.stance == Stance::Fetch) {
        return;
    }
    unit.stance = Stance::Idle;
    unit.target = UnitId{};
    unit.deploy_ticks = 0;
    // G185: and it keeps no route it is not going to drive: only `failure`, which says why.
    unit.route.count = 0;
    unit.route.next = 0;
    unit.route.partial = false;
    unit.route.stall_ticks = 0;
}

/// G185: WHO STANDS IN THE WAY of a unit whose order has just ended undone, for the trace: the
/// friend it is up against (`friend_against`), else the nearest body solid in the ground
/// (`building_blocker`: a building, a wheeled recycler) on the tiles round it, ring by ring; none
/// when it is the ground alone. Asked once an order, and only while the unit is traced.
[[nodiscard]] UnitId blocker_of(const WorldGround& ground, const Unit& unit) noexcept {
    if (const Unit* held = friend_against(ground.units, unit); held != nullptr) {
        return held->id;
    }
    const TileXY at = tile_of(unit.x, unit.y);
    for (int r = 1; r <= kFriendPlanTiles; ++r) {
        for (int ty = at.y - r; ty <= at.y + r; ++ty) {
            for (int tx = at.x - r; tx <= at.x + r; ++tx) {
                if (std::max(std::abs(tx - at.x), std::abs(ty - at.y)) != r) {
                    continue;
                }
                if (const Unit* solid = building_blocker(ground.units, tx, ty, ground.lift,
                                                         ground.body, ground.floor, ground.asker);
                    solid != nullptr) {
                    return solid->id;
                }
            }
        }
    }
    return UnitId{};
}

/// The first tile `accept` takes of a producer's yard: its own tile, then growing square rings,
/// rows in order, to `kBuildSpawnRadiusTiles`; `{-1, -1}` when it takes none.
template <class Accept> Coord yard_where(Fixed fx, Fixed fy, Accept accept) {
    const TileXY home = tile_of(fx, fy);
    if (accept(home.x, home.y)) {
        return Coord{home.x, home.y};
    }
    for (int r = 1; r <= kBuildSpawnRadiusTiles; ++r) {
        for (int ty = home.y - r; ty <= home.y + r; ++ty) {
            for (int tx = home.x - r; tx <= home.x + r; ++tx) {
                const bool on_ring
                    = ty == home.y - r || ty == home.y + r || tx == home.x - r || tx == home.x + r;
                if (on_ring && accept(tx, ty)) {
                    return Coord{tx, ty};
                }
            }
        }
    }
    return Coord{-1, -1};
}

/// Whether `unit` stands too near tile (`tx`, `ty`) for a new unit of `kind` to appear there:
/// nearer than the two kinds' `clearance` (G185), from where it really stands, not the tile it is
/// on.
[[nodiscard]] bool holds_door(const Unit& unit, UnitKind kind, int tx, int ty) noexcept {
    const std::int64_t keep = clearance(kind, unit.kind);
    return unit.alive
           && dist2(Fixed::from_int(tx), Fixed::from_int(ty), unit.x, unit.y) < keep * keep;
}

/// Where a producer's new unit of `kind` appears: the first tile of its yard (`yard_where`) that is
/// FREE: ground a unit may stand on (`standable`) that nobody holds (`holds_door`). `{-1, -1}`
/// means the yard is full.
Coord builder_spot(std::uint64_t seed, const std::vector<Unit>& units, UnitKind kind, Fixed fx,
                   Fixed fy) noexcept {
    return yard_where(fx, fy, [seed, &units, kind](int tx, int ty) {
        return standable(seed, units, tx, ty)
               && std::none_of(units.begin(), units.end(), [kind, tx, ty](const Unit& unit) {
                      return holds_door(unit, kind, tx, ty);
                  });
    });
}

/// A unit as `create` makes one, for the one path that adds a unit after the battle has started:
/// a producer's finished build. The tile is a whole tile, as a spawn's is.
/// G199: `weapon` is the gun on it, and the kind's own is stored as none, so a gun spelled out is
/// the same unit as one left unsaid.
Unit fresh_unit(std::uint32_t id, UnitKind kind, Side side, Coord tile,
                WeaponId weapon = WeaponId::None) noexcept {
    Unit unit{};
    unit.id = UnitId{id};
    unit.kind = kind;
    unit.weapon = mount_of(kind, weapon);
    const UnitProfile prof = profile(unit);
    unit.side = side;
    unit.x = Fixed::from_int(tile.x);
    unit.y = Fixed::from_int(tile.y);
    unit.hp = prof.hp;
    unit.cooldown = prof.cooldown_ticks; // a fresh gun starts reloading
    if (kind == UnitKind::Turret) {
        unit.still_ticks = kMountTicks; // every turret starts mounted
    }
    unit.stance = Stance::Idle;
    unit.alive = true;
    return unit;
}

void place_building(std::vector<Unit>& units, std::vector<Scrap>& scraps, std::uint64_t seed,
                    std::uint32_t& next_id, std::array<std::uint16_t, 2>& ore, UnitId builder,
                    const orders::Place& order) noexcept {
    const Side side = find_const(units, builder)->side;
    std::uint16_t& bank = ore.at(static_cast<std::size_t>(side));
    const std::uint16_t cost = spec_of(order.kind).cost();
    if (bank < cost) {
        return; // short of scrap: refused whole, nothing charged
    }
    // The scrap is paid NOW and the building does NOT stand: this leaves a SITE (K2). The site is a
    // building's unit like any other -- so its footprint is reserved and solid from this tick --
    // but it carries `build_left`, the ticks of construction still to run, and that only counts
    // down while a friendly Constructor is within reach (`build_site_step`).
    //
    // BUILD TIME IS PROVISIONAL: the length is the row's `build_ticks` (the 20-ticks-a-scrap the
    // other rows use: POWER's 30 scrap is 600 ticks, twenty seconds). The owner has not given a
    // number for a building; when he does, it changes in the spec row and nowhere else.
    //
    // It stands on the footprint's centre: for even sides a whole tile, like a spawn's; for an ODD
    // side (POWER's one tile) the middle of the middle tile, half a tile on. `footprint_around`
    // reads either back to the same rectangle.
    const FootprintSize size = order.turned ? FootprintSize{footprint_of(order.kind).height,
                                                            footprint_of(order.kind).width}
                                            : footprint_of(order.kind);
    const Footprint site = footprint_at(size, order.tile_x, order.tile_y);
    bank = static_cast<std::uint16_t>(bank - cost);
    // G103: the footprint is solid from this tick, so the litter on it goes NOW -- the one rule
    // every deploy follows (nearest tile a unit may enter, destroyed when there is none).
    sweep_deploy_ground(scraps, seed, units, site);
    Unit built = fresh_unit(next_id++, order.kind, side, Coord{site.centre_x(), site.centre_y()});
    centre_on_footprint(built, site);
    built.turned = order.turned;
    built.build_left = spec_of(order.kind).build_ticks;
    const UnitId raised = built.id;
    const Fixed raised_x = built.x;
    const Fixed raised_y = built.y;
    units.push_back(built);
    // THE JOB: the Constructor that placed it is sent to it, by the sim's own steering -- the
    // player does not have to drive it there. (Pushing may have moved the table, so it is found
    // again by id.)
    for (Unit& unit : units) {
        if (unit.id == builder) {
            apply_posted(unit, Stance::Build, raised_x, raised_y, Fixed{}, Fixed{});
            unit.target = raised;
            break;
        }
    }
}

/// G190: what a producer's step reads that is not the units: whose hands are where, and who
/// listens.
struct Yard {
    std::uint64_t seed{};
    std::span<const PlacedVolume> volumes;
    std::uint32_t tick{};
    UnitId driven{};
    const DoorSink* sink{nullptr};
};

/// G190: the door a producer could have, or (`block` set) why it can have none: `blocker` holds
/// `at`, on `door`.
struct DoorReading {
    SiteBlock block{SiteBlock::Ground};
    UnitId blocker{};
    TileXY at{};
    TileXY door{};
    Footprint ground{};
    std::vector<Swept> sweep;
};

/// How many doors a search asks the way out of (each a few plans of the route) before it gives up.
constexpr int kDoorsAsked = 4;

/// One door: who holds it, and where each of them would go.
[[nodiscard]] DoorReading read_door(const std::vector<Unit>& units, Side side, UnitKind kind,
                                    int tx, int ty, const Yard& yard) {
    DoorReading out;
    out.block = SiteBlock::None;
    out.door = TileXY{static_cast<std::uint8_t>(tx), static_cast<std::uint8_t>(ty)};
    // A unit appears on its tile's CORNER, so the ground it takes is the four tiles that meet
    // there.
    const int left = std::max(tx - 1, 0);
    const int top = std::max(ty - 1, 0);
    out.ground = Footprint{left, top, tx - left + 1, ty - top + 1};
    std::vector<const Unit*> friends;
    for (const Unit& unit : units) { // ascending id: the first of a kind is the one named
        if (!holds_door(unit, kind, tx, ty)) {
            continue;
        }
        const SiteBlock block = block_of(unit, side, yard.driven);
        if (block == SiteBlock::None) {
            friends.push_back(&unit);
        } else if (out.block == SiteBlock::None || block < out.block) {
            out.block = block;
            out.blocker = unit.id;
            out.at = tile_of(unit.x, unit.y);
        }
    }
    if (out.block != SiteBlock::None) {
        return out;
    }
    for (const Unit* unit : friends) {
        const std::optional<TileXY> to = unit->aside.walking
                                             ? std::optional<TileXY>{unit->aside.tile}
                                             : tile_beside(yard.seed, units, yard.volumes, *unit,
                                                           out.ground, nullptr, out.sweep);
        const TileXY from = tile_of(unit->x, unit->y);
        if (!to.has_value()) {
            out.block = SiteBlock::NoRoom;
            out.blocker = unit->id;
            out.at = from;
            return out;
        }
        out.sweep.push_back(Swept{unit->id, from, *to});
    }
    return out;
}

/// The nearest door of the yard whose holders can all step aside; with none, why the nearest cannot
/// be had; and with no door at all, the nearest building that stands where one would be.
[[nodiscard]] DoorReading find_door(const std::vector<Unit>& units, const Unit& producer,
                                    UnitKind kind, const Yard& yard) {
    DoorReading out;
    bool named = false;
    int asked = 0;
    (void)yard_where(producer.x, producer.y, [&](int tx, int ty) {
        if (asked == kDoorsAsked) {
            return false;
        }
        if (!standable(yard.seed, units, tx, ty)) {
            if (!named && !out.blocker.valid() && tile_passable(yard.seed, tx, ty)) {
                const auto built = std::find_if(units.begin(), units.end(), [&](const Unit& unit) {
                    return unit.alive && unit.id != producer.id && has_footprint(unit.kind)
                           && footprint_around(unit).covers(tx, ty);
                });
                if (built != units.end()) {
                    out.block = SiteBlock::Building;
                    out.blocker = built->id;
                    out.at = TileXY{static_cast<std::uint8_t>(tx), static_cast<std::uint8_t>(ty)};
                }
            }
            return false;
        }
        DoorReading here = read_door(units, producer.side, kind, tx, ty, yard);
        asked += here.block == SiteBlock::NoRoom ? 1 : 0;
        const bool found = here.block == SiteBlock::None;
        if (found || !named) {
            out = std::move(here);
            named = true;
        }
        return found;
    });
    return out;
}

/// G190: THE FINISHED UNIT HAS NO ROOM (`builder_spot` found none). Whoever stands on the nearest
/// door that can be cleared is told to step aside, by G180's own rule (`tile_beside`,
/// `tell_aside`): the tick the unit is finished, then every `kDoorAgainTicks` while the door is
/// still held, `kSweepTries` times at most. One that is driving by then is left to it. When nobody
/// can be moved the producer says why ONCE, and waits.
void clear_door(std::vector<Unit>& units, std::size_t index, UnitKind kind, const Yard& yard) {
    const UnitId producer = units.at(index).id;
    const bool opening = !units.at(index).queue.waits;
    units.at(index).queue.waits = true;
    if (!opening && (yard.tick + producer.value) % kDoorAgainTicks != 0) {
        return;
    }
    DoorReading door = find_door(units, units.at(index), kind, yard);
    BuildQueue& queue = units.at(index).queue;
    DoorNote note{};
    note.tick = yard.tick;
    note.producer = producer;
    note.kind = kind;
    note.door = door.door;
    const auto say = [&yard, &note] {
        if (yard.sink != nullptr && *yard.sink) {
            (*yard.sink)(note);
        }
    };
    if (door.block == SiteBlock::None && queue.tries >= kSweepTries) {
        door.block = SiteBlock::NoRoom; // told again and again, and still there
        door.blocker = door.sweep.front().unit;
        door.at = door.sweep.front().from;
    }
    if (door.block != SiteBlock::None) {
        if (!queue.refused) {
            queue.refused = true;
            note.what = DoorNote::Kind::Waits;
            note.block = door.block;
            note.unit = door.blocker;
            note.from = door.at;
            say();
        }
        return;
    }
    bool told = false;
    for (const Swept& swept : door.sweep) {
        Unit& unit = *find_mut(units, swept.unit);
        if (unit.aside.walking || (!opening && (unit.vx.raw != 0 || unit.vy.raw != 0))) {
            continue; // on its way
        }
        tell_aside(unit, orders::StepAside{swept.to.x, swept.to.y, door.ground.x, door.ground.y,
                                           door.ground.width, door.ground.height});
        told = true;
        note.unit = swept.unit;
        note.from = swept.from;
        note.to = swept.to;
        say();
    }
    queue.tries = static_cast<std::uint8_t>(queue.tries + (told ? 1 : 0));
}

/// THE QUEUE (BUILD-QUEUE). One producer's line for one tick: the front entry waits for its scrap,
/// pays the whole cost on the tick it starts, counts its build time down, and on the tick the count
/// ends its unit appears beside the producer and the entry leaves the queue.
///
/// SCRAP SHORT PAUSES; it never cancels. A front entry the bank cannot pay for holds exactly where
/// it is -- nothing spent, nothing counted -- and starts on the first tick the bank can. A producer
/// that has died builds nothing and charges nothing (what its current entry paid is gone with it).
/// The spot is `builder_spot`'s, the factory's own placer, so a unit is never put inside a
/// building's footprint; a yard with no room holds the finished unit and tries again next tick.
///
/// G132: AT THE UNIT CAP (`at_unit_cap`, the one predicate) a producer IDLES. An entry that has
/// not started waits unpaid -- nothing spent, nothing counted down, and the build list's next
/// entry is nobody's to take (the commander does not order at the cap either). An entry already
/// paid and finished is held like one with no room, and arrives the first tick the side is below
/// the cap again.
///
/// G190: WITH NO ROOM the finished unit is held and the queue stands still -- paid once, nothing
/// refunded, nothing asked for again -- while `clear_door` has whoever can move step aside.
///
/// Takes the producer by INDEX: the arrival appends to `units`, which invalidates a reference.
void production_step(std::vector<Unit>& units, std::array<std::uint16_t, 2>& ore,
                     std::uint32_t& next_id, std::size_t index, const Yard& yard) noexcept {
    BuildQueue& queue = units.at(index).queue;
    if (!units.at(index).alive || queue.count == 0) {
        return;
    }
    const BuildEntry front = queue.entries.at(0);
    const std::uint16_t price = price_of(front.kind, front.weapon);
    const Side side = units.at(index).side;
    std::uint16_t& bank = ore.at(static_cast<std::size_t>(side));
    if (queue.left == 0) {
        if (bank < price || at_unit_cap(side_unit_count(units, side))) {
            return; // paused: the bank is short (or the side is full), so nothing is spent
        }
        bank = static_cast<std::uint16_t>(bank - price);
        queue.left = spec_of(front.kind).build_ticks;
        return;
    }
    if (--queue.left > 0) {
        return;
    }
    if (at_unit_cap(side_unit_count(units, side))) {
        queue.left = 1; // the cap holds it, not the yard
        queue.waits = false;
        return;
    }
    const Coord spot
        = builder_spot(yard.seed, units, front.kind, units.at(index).x, units.at(index).y);
    if (spot.x < 0) {
        queue.left = 1; // no room to put it: it is finished, and arrives the first tick there is
        clear_door(units, index, front.kind, yard);
        return;
    }
    for (std::size_t i = 1; i < queue.count; ++i) {
        queue.entries.at(i - 1) = queue.entries.at(i);
    }
    --queue.count;
    queue.entries.at(queue.count) = BuildEntry{};
    queue.waits = false;
    queue.tries = 0;
    queue.refused = false;
    Unit made = fresh_unit(next_id++, front.kind, side, spot, front.weapon);
    made.batch = front.batch;
    units.push_back(made);
}

/// Whether `unit` has given up on the work at `tile` (`give_up_place`): it is not offered it again.
bool gave_up_on(const Unit& unit, TileXY tile) noexcept {
    const std::size_t known
        = std::min(static_cast<std::size_t>(unit.shunned_count), unit.shunned.size());
    return std::any_of(unit.shunned.begin(),
                       unit.shunned.begin() + static_cast<std::ptrdiff_t>(known),
                       [&](const TileXY& shunned) { return shunned == tile; });
}

/// The unit gives up the work at `tile`: it remembers it (the ring overwrites the oldest).
void give_up_place(Unit& unit, TileXY tile) noexcept {
    unit.shunned.at(static_cast<std::size_t>(unit.shunned_count) % unit.shunned.size()) = tile;
    if (unit.shunned_count < 0xFF) {
        ++unit.shunned_count;
    }
}

/// The unit gives up the pile at `piece` (`give_up_place`), and the trip is over.
void give_up_pile(Unit& unit, const Scrap& piece) noexcept {
    give_up_place(unit, tile_of(piece.x, piece.y));
    unit.stance = Stance::Idle;
    unit.fetch_beats = 0;
}

/// The nearest piece of wreckage, ties broken by the order the pieces were made in -- which is the
/// order `scraps_` itself is in, so "the nearest" is a function of the litter and not of the walk.
std::size_t nearest_scrap(const std::vector<Scrap>& scraps, const Unit& unit) noexcept {
    std::size_t best = kNoScrap;
    std::int64_t best_d = 0;
    for (std::size_t i = 0; i < scraps.size(); ++i) {
        if (gave_up_on(unit, tile_of(scraps.at(i).x, scraps.at(i).y))) {
            continue;
        }
        const std::int64_t d = dist2(unit.x, unit.y, scraps.at(i).x, scraps.at(i).y);
        if (best == kNoScrap || d < best_d) {
            best = i;
            best_d = d;
        }
    }
    return best;
}

/// Whether a PEER of `unit` -- another living unit of the same side -- is already on its way to
/// this pile: `Stance::Fetch` with the pile's spot in `guard_x/y`. The claim is the commitment, so
/// it stands from the beat the peer sets off and dies with the `Fetch` that held it (arrival,
/// give-up, an order). Same side only: an enemy's errand is not a sensor for this side.
bool claimed_by_peer(const std::vector<Unit>& units, const Unit& unit,
                     const Scrap& piece) noexcept {
    return std::any_of(units.begin(), units.end(), [&](const Unit& other) {
        return other.alive && other.id != unit.id && other.side == unit.side
               && other.stance == Stance::Fetch && other.guard_x == piece.x
               && other.guard_y == piece.y;
    });
}

/// THE SCAVENGERS SPREAD OUT: the nearest pile inside `reach_sq` that `wanted` accepts, that `unit`
/// has not given up on and that no peer is already fetching, or `kNoScrap`; ties by litter order.
/// Order, not chance: whoever commits first this tick (the beat is phased by unit id) holds the
/// nearer pile and the next one sees the claim.
template <class Wanted>
std::size_t nearest_free_scrap(const std::vector<Scrap>& scraps, const std::vector<Unit>& units,
                               const Unit& unit, std::int64_t reach_sq, Wanted wanted) noexcept {
    std::size_t best = kNoScrap;
    std::int64_t best_d = 0;
    for (std::size_t i = 0; i < scraps.size(); ++i) {
        const Scrap& piece = scraps.at(i);
        const std::int64_t d = dist2(unit.x, unit.y, piece.x, piece.y);
        if (d > reach_sq || gave_up_on(unit, tile_of(piece.x, piece.y)) || !wanted(piece.x, piece.y)
            || claimed_by_peer(units, unit, piece)) {
            continue;
        }
        if (best == kNoScrap || d < best_d) {
            best = i;
            best_d = d;
        }
    }
    return best;
}

/// What an idle scavenger goes to: the nearest free pile, or with every pile in reach claimed
/// `nearest_scrap`, so nobody stands idle.
std::size_t nearest_free_scrap(const std::vector<Scrap>& scraps, const std::vector<Unit>& units,
                               const Unit& unit, std::int64_t reach_sq) noexcept {
    const std::size_t best
        = nearest_free_scrap(scraps, units, unit, reach_sq, [](Fixed, Fixed) { return true; });
    return best != kNoScrap ? best : nearest_scrap(scraps, unit);
}

/// How far from a wreck its litter may settle, in tiles: the scatter's reach plus the walk east
/// that finds a free tile. This bounds the connectivity check below to a (2R+1)^2 window of tiles.
constexpr int kLitterRegionRadius = kScrapScatterRadius + kScrapSpan;
constexpr int kLitterRegionSide = (2 * kLitterRegionRadius) + 1;
constexpr std::size_t kLitterRegionCells
    = static_cast<std::size_t>(kLitterRegionSide) * static_cast<std::size_t>(kLitterRegionSide);

/// THE TILES A COLLECTOR COULD DRIVE TO FROM A WRECK: a flood fill, over the window of
/// `kLitterRegionRadius` tiles about `home`, of the standable tiles joined to `home` the way the
/// route planner joins them (eight ways, no corner cut). Integer, deterministic, and bounded: at
/// most 15 x 15 = 225 tiles, once per wreck. A tile outside the window is "not in the region" --
/// the safe answer, since a pile placed only where this says yes is always reachable.
class LitterRegion {
public:
    LitterRegion(std::uint64_t seed, std::span<const Unit> units, Coord home) noexcept
        : seed_(seed), units_(units), left_(home.x - kLitterRegionRadius),
          top_(home.y - kLitterRegionRadius) {
        std::array<Coord, kLitterRegionCells> queue{};
        std::size_t head = 0;
        std::size_t tail = 0;
        mark(home.x, home.y);
        queue.at(tail++) = home;
        while (head < tail) {
            const Coord at = queue.at(head++);
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const bool diagonal = dx != 0 && dy != 0;
                    if ((dx == 0 && dy == 0) || !open(at.x + dx, at.y + dy)
                        || (diagonal
                            && (!standable(seed_, units_, at.x + dx, at.y)
                                || !standable(seed_, units_, at.x, at.y + dy)))) {
                        continue;
                    }
                    mark(at.x + dx, at.y + dy);
                    queue.at(tail++) = Coord{at.x + dx, at.y + dy};
                }
            }
        }
    }
    [[nodiscard]] bool contains(int x, int y) const noexcept {
        return inside(x, y) && seen_.at(index(x, y));
    }

private:
    [[nodiscard]] bool inside(int x, int y) const noexcept {
        return x >= left_ && y >= top_ && x < left_ + kLitterRegionSide
               && y < top_ + kLitterRegionSide;
    }
    [[nodiscard]] std::size_t index(int x, int y) const noexcept {
        return (static_cast<std::size_t>(y - top_) * static_cast<std::size_t>(kLitterRegionSide))
               + static_cast<std::size_t>(x - left_);
    }
    /// A tile the fill may enter: in the window, standable, and not yet visited.
    [[nodiscard]] bool open(int x, int y) const noexcept {
        return inside(x, y) && !seen_.at(index(x, y)) && standable(seed_, units_, x, y);
    }
    void mark(int x, int y) noexcept { seen_.at(index(x, y)) = true; }

    std::uint64_t seed_;
    std::span<const Unit> units_;
    int left_;
    int top_;
    std::array<bool, kLitterRegionCells> seen_{};
};

} // namespace

/// Wreckage settles where a hauler can reach it: a piece the hash dropped on ground no vehicle may
/// enter -- a crater -- moves to the nearest tile one can, and never onto a tile another piece of
/// the same wreck already holds. Deterministic, like the scatter itself: the same battle settles
/// the same way. Without this a piece can lie in a crater where the only way to it is a tile the
/// hauler cannot stand on, and a scavenger drives at the crater rim forever.
///
/// AND WHERE A HAULER CAN GET TO: a wreck's pieces settle only in the region the wreck itself lay
/// in (`LitterRegion`), so the scatter can no longer drop a piece on a tile ringed by craters --
/// an island nothing can drive onto. `home_x/y` is the wreck's tile; with `home_x < 0` (a
/// scenario's own pile, which its author put where he meant it) there is no check, as before.
void settle_litter(std::vector<Scrap>& scraps, std::size_t first, std::uint64_t seed,
                   std::span<const Unit> units, int home_x, int home_y) noexcept {
    std::optional<LitterRegion> region;
    if (home_x >= 0 && first < scraps.size()) {
        region.emplace(seed, units, nearest_where(home_x, home_y, [seed, units](int tx, int ty) {
                           return standable(seed, units, tx, ty);
                       }));
    }
    const auto lands = [&](int tx, int ty) {
        return standable(seed, units, tx, ty) && (!region || region->contains(tx, ty));
    };
    for (std::size_t i = first; i < scraps.size(); ++i) {
        TileXY at = tile_of(scraps.at(i).x, scraps.at(i).y);
        // A building's footprint is no more reachable than a crater: a piece never settles in one.
        if (!lands(at.x, at.y)) {
            const Coord spot = nearest_where(at.x, at.y, lands);
            at = TileXY{static_cast<std::uint8_t>(spot.x), static_cast<std::uint8_t>(spot.y)};
        }
        // One tile, one piece of this wreck: step east (a standable tile, the same way every time)
        // while a piece of the same wreck already lies where this one would.
        for (int step = 0; step < kScrapSpan; ++step) {
            bool taken = false;
            for (std::size_t j = first; j < i && !taken; ++j) {
                const TileXY other = tile_of(scraps.at(j).x, scraps.at(j).y);
                taken = other.x == at.x && other.y == at.y;
            }
            if (!taken) {
                break;
            }
            const Coord next = nearest_where(static_cast<int>(at.x) + 1, at.y, lands);
            at = TileXY{static_cast<std::uint8_t>(next.x), static_cast<std::uint8_t>(next.y)};
        }
        scraps.at(i) = Scrap{tile_center(at.x), tile_center(at.y)};
    }
}

namespace {

/// G133: another living, grounded unit standing on `tile` (the lowest id when several), or an
/// invalid id. The tile a unit stands on is `tile_of` its position, as everywhere else.
UnitId holder_of_tile(const std::vector<Unit>& units, const Unit& self, TileXY tile) noexcept {
    for (const Unit& other : units) {
        if (other.alive && other.id != self.id && !airborne(other)
            && tile_of(other.x, other.y) == tile) {
            return other.id;
        }
    }
    return UnitId{};
}

/// SCAVENGING BY A TRIP (C2, AR). Called for every living scavenger before it is steered, in
/// ascending unit order, so a piece a lower id took this tick is already gone when a higher id
/// looks.
///
/// Nothing is carried and nothing is delivered (Harri: scavengers "just collect, and scrap
/// magically appears in your stores. It's immediately available!"): a piece taken goes straight
/// into its side's bank in the same tick. But the scavenger must be AT the pile
/// (`kScavengeCollectRadiusRaw`, one tile) to take it (Harri, 2026-11-08: "it has to actually go to
/// the spot where the scraps are to pick them up. They shouldn't just magically disappear"):
///   - Idle, on the beat (`kScavengeIntervalTicks`, phased by unit id so a group does not all act
///   on
///     the same tick), it looks at the NEAREST pile inside its own radar (`radar_radius_tiles`).
///     One it is standing at is taken there and then; a farther one sends it off: stance `Fetch`,
///     the pile's spot in `guard_x/y`, driven there by `steer` like a MoveTo.
///   - Under `Fetch` it is committed to that pile (no flip between two equally near ones). On
///     the first beat after it arrives it takes the pile and is Idle again (so it may stand a
///     moment, under a second, at the pile: the pickup keeps the beat, which is what keeps the
///     bank rising one piece per scavenger per second and never two on a tick); the beat after
///     picks the next pile. If the pile is gone on the way (another scavenger took it) it re-aims
///     at the nearest in its radar, and with none it stands down. A full store also stands it down.
///   - A pile it CANNOT REACH is given up, not waited for: if the route planner found no route to
///     the pile's tile, or the trip has taken `kFetchGiveUpBeats` beats, it goes Idle and does not
///     choose that pile again (`give_up_pile`), so the next beat takes another pile or none.
/// Only an IDLE or FETCHING scavenger collects: any order the player gives (a move, a follow, a
/// hold) replaces `Fetch` and is a stance of its own that the sim never argues with; `Stop` -- the
/// `3 Scavenge` row -- sets it scavenging again. A DEPLOYED scavenger is another kind altogether
/// and never comes here: its pool is drawn in by `store_step`, with no pile and no trip.
///
/// `chooses` is whether it looks for a pile itself (`work_from`). One that does not only finishes
/// the trip it is on: G166, its stance sends it to work and `work_step` chooses for it, a pool as
/// well as a pile; G168, he put it where it stands, or it is on `stand`.
void scavenge_step(std::vector<Scrap>& scraps, const std::vector<Unit>& units,
                   std::array<std::uint16_t, 2>& ore, std::array<std::uint32_t, 2>& collected,
                   Unit& unit, std::uint32_t tick, std::uint16_t capacity, std::uint64_t seed,
                   bool chooses, const ScavengeSink* sink) noexcept {
    const bool fetching = unit.stance == Stance::Fetch;
    if (!fetching && (unit.stance != Stance::Idle || !chooses)) {
        return;
    }
    if ((tick + unit.id.value) % static_cast<std::uint32_t>(kScavengeIntervalTicks) != 0) {
        return; // the beat: everything below, driving off included, happens once a second
    }
    std::uint16_t& bank = ore.at(static_cast<std::size_t>(unit.side));
    // A FULL STORE STOPS COLLECTION: the piece stays where it lies, not taken and not destroyed.
    if (bank >= capacity) {
        if (fetching) {
            unit.stance = Stance::Idle;
            unit.fetch_beats = 0;
        }
        return;
    }
    const std::int64_t reach = static_cast<std::int64_t>(radar_radius_tiles(unit.kind))
                               << Fixed::kShift;
    const std::int64_t arrive = kScavengeCollectRadiusRaw;
    // A trip in hand keeps its pile while the pile is there; otherwise the nearest in the radar.
    std::size_t pick = chooses ? nearest_free_scrap(scraps, units, unit, reach * reach) : kNoScrap;
    if (fetching) {
        const auto held = std::find_if(scraps.begin(), scraps.end(), [&](const Scrap& piece) {
            return piece.x == unit.guard_x && piece.y == unit.guard_y;
        });
        if (held != scraps.end()) {
            pick = static_cast<std::size_t>(held - scraps.begin());
        }
    }
    if (pick == kNoScrap
        || dist2(unit.x, unit.y, scraps.at(pick).x, scraps.at(pick).y) > reach * reach) {
        if (fetching) {
            unit.stance = Stance::Idle; // nothing left in sight: the errand is over
            unit.fetch_beats = 0;
        }
        return;
    }
    if (dist2(unit.x, unit.y, scraps.at(pick).x, scraps.at(pick).y) > arrive * arrive) {
        // Not at it: drive there. Re-aiming at an unchanged pile keeps the route (steer re-plans
        // only on a new goal), so this costs nothing each tick.
        if (!fetching || unit.guard_x != scraps.at(pick).x || unit.guard_y != scraps.at(pick).y) {
            apply_posted(unit, Stance::Fetch, scraps.at(pick).x, scraps.at(pick).y, Fixed{},
                         Fixed{});
            return;
        }
        // A TRIP IT CANNOT FINISH IS GIVEN UP (the stalled-fetch fix). Held on a pile for a beat or
        // more, the route planner has had its say: a plan that found no route to the pile's tile
        // means no drive ends there (`steer` would only press on the rim), and `kFetchGiveUpBeats`
        // on one trip is the backstop for any wedge the plan did not foresee.
        if (unit.fetch_beats < 0xFF) {
            ++unit.fetch_beats;
        }
        const TileXY pile_tile = tile_of(scraps.at(pick).x, scraps.at(pick).y);
        // G133: EMERGENCY REACH. After `kScavengeTryBeats` on this pile, and only when the pile's
        // own tile is one a unit cannot stand on or another unit holds, the scavenger takes it from
        // `kScavengeEmergencyRadiusRaw` instead of `kScavengeCollectRadiusRaw`. THE ACCEPTED RISK
        // (Harri's choice, G133): there is NO line-of-ground test here, so a scavenger may take a
        // piece through a cliff face it could never drive round -- a tractor beam through rock, for
        // a moment, on screen. That is the trade against a unit that waits for ever. The same act
        // otherwise: the piece goes, the bank is credited, the unit is idle again.
        if (unit.fetch_beats >= kScavengeTryBeats) {
            const std::int64_t d2 = dist2(unit.x, unit.y, scraps.at(pick).x, scraps.at(pick).y);
            const bool standable_tile = standable(seed, units, pile_tile.x, pile_tile.y);
            const UnitId holder = holder_of_tile(units, unit, pile_tile);
            const bool in_reach = d2 <= static_cast<std::int64_t>(kScavengeEmergencyRadiusRaw)
                                            * kScavengeEmergencyRadiusRaw;
            ScavengeNote note{
                ScavengeNote::Kind::Waiting,
                tick,
                unit.id,
                pile_tile.x,
                pile_tile.y,
                static_cast<std::uint16_t>(
                    std::min<std::int64_t>(isqrt_floor(d2) * 10 / Fixed::kOne, 0xFFFF)),
                standable_tile,
                holder,
                unit.route.failure != RouteFailure::None && unit.route.goal == pile_tile,
                in_reach};
            if (in_reach && (!standable_tile || holder.value != 0)) {
                note.kind = ScavengeNote::Kind::Took;
                if (sink != nullptr && *sink) {
                    (*sink)(note);
                }
                scraps.erase(scraps.begin() + static_cast<std::ptrdiff_t>(pick));
                unit.stance = Stance::Idle;
                unit.fetch_beats = 0;
                bank = static_cast<std::uint16_t>(std::min(static_cast<int>(bank) + 1, 0xFFFF));
                ++collected.at(static_cast<std::size_t>(unit.side));
                return;
            }
            if (unit.fetch_beats == kScavengeTryBeats && sink != nullptr && *sink) {
                (*sink)(note); // once per crossing: the beat the count reaches the try period
            }
        }
        const bool no_route = unit.route.failure != RouteFailure::None
                              && unit.route.goal == pile_tile
                              && !(tile_of(unit.x, unit.y) == pile_tile);
        if (no_route || unit.fetch_beats >= kFetchGiveUpBeats) {
            give_up_pile(unit, scraps.at(pick));
        }
        return;
    }
    scraps.erase(scraps.begin() + static_cast<std::ptrdiff_t>(pick));
    unit.stance = Stance::Idle;
    unit.fetch_beats = 0;
    bank = static_cast<std::uint16_t>(std::min(static_cast<int>(bank) + 1, 0xFFFF));
    ++collected.at(static_cast<std::size_t>(unit.side));
}

/// The nearest pool inside `reach_sq` that `wanted` accepts, that nobody holds (`pool_taken`) and
/// that no other scavenger is driving to; ties by the map's order. Null when there is none.
template <class Wanted>
const Pool* nearest_free_pool(const std::vector<Unit>& units, const std::vector<Pool>& pools,
                              const Unit& unit, std::int64_t reach_sq, Wanted wanted) noexcept {
    const Pool* best = nullptr;
    std::int64_t best_d = 0;
    for (const Pool& pool : pools) {
        const Fixed px = tile_centre_of(pool.tile_x);
        const Fixed py = tile_centre_of(pool.tile_y);
        const std::int64_t d = dist2(unit.x, unit.y, px, py);
        if (d > reach_sq || !wanted(px, py) || pool_taken(units, pool)
            || (best != nullptr && d >= best_d)) {
            continue;
        }
        const bool claimed = std::any_of(units.begin(), units.end(), [&](const Unit& other) {
            return other.alive && other.id != unit.id && other.kind == UnitKind::Scavenger
                   && other.stance == Stance::Deploy && other.guard_x.floor_int() == pool.tile_x
                   && other.guard_y.floor_int() == pool.tile_y;
        });
        // G164: a claim does not bar the scavenger that is ON the pool: the one that claimed it is
        // waiting for this very unit to be off it (`pool_spot_holder`), and would wait for ever.
        const std::int64_t on_it = clearance(UnitKind::DeployedScavenger, unit.kind);
        if (!claimed || d < on_it * on_it) {
            best = &pool;
            best_d = d;
        }
    }
    return best;
}

/// The unit sets off for `pool`, to deploy on it: the very stance a `Deploy` order sets.
void go_deploy(Unit& unit, const Pool& pool) noexcept {
    apply_posted(unit, Stance::Deploy, tile_centre_of(pool.tile_x), tile_centre_of(pool.tile_y),
                 Fixed{}, Fixed{});
    unit.deploy_ticks = 0;
}

/// The pool an idle scavenger would take by itself: the nearest free one on its radar, and none
/// while it sees LITTER there: collecting comes first.
[[nodiscard]] const Pool* idle_pool(const std::vector<Unit>& units, const std::vector<Pool>& pools,
                                    const std::vector<Scrap>& scraps, const Unit& unit) noexcept {
    const std::int64_t reach = static_cast<std::int64_t>(radar_radius_tiles(unit.kind))
                               << Fixed::kShift;
    const std::size_t litter = nearest_scrap(scraps, unit);
    if (litter != kNoScrap
        && dist2(unit.x, unit.y, scraps.at(litter).x, scraps.at(litter).y) <= reach * reach) {
        return nullptr;
    }
    return nearest_free_pool(units, pools, unit, reach * reach, [](Fixed, Fixed) { return true; });
}

/// A SCAVENGER WITH NO ORDER DEPLOYS ITSELF (Harri, 2026-11-01, watched in BattleZone 2: pointed at
/// the ground near a pool, "Go To", and "it waited there for a few seconds. Then, ON ITS OWN, it
/// went to the pool and deployed itself"). Called for every living scavenger after its deploy step
/// and before it collects, on the same once-a-second beat, ONLY WHEN THE SCAVENGER HAS NO ORDER
/// (`Stance::Idle`): a Follow Me, a Go To or anything else suspends it for as long as that order
/// stands and going idle resumes it, which is how a player leads a scavenger past a pool without it
/// stopping. Its own radar gates it, the number that is also its collection range, so it never acts
/// on a pool it cannot see; and it deploys only when it sees NO litter there (litter is the faster
/// income, and `scavenge_step` has first call on it). The pool is the nearest free one in reach,
/// and one another scavenger is already driving to is not free, so a second idle scavenger takes
/// the next pool and does not make a wasted trip after the first. It sets the very stance a
/// `Deploy` order sets, so everything after is `scavenger_deploy_step`'s. The enemy's
/// any-vehicle-points-at-it order is a separate path and is untouched; this is the scavenger's own
/// idle decision, and it applies to both sides.
///
/// G168: only while its work is its own to find (`work_from`), and not once it was told to keep its
/// wheels (`orders::KeepWheels`): the player's side hands its pools out by order.
void auto_deploy_step(const std::vector<Unit>& units, const std::vector<Pool>& pools,
                      const std::vector<Scrap>& scraps, Unit& unit, std::uint32_t tick) noexcept {
    if (unit.keeps_wheels || unit.stance != Stance::Idle
        || (tick + unit.id.value) % static_cast<std::uint32_t>(kScavengeIntervalTicks) != 0) {
        return;
    }
    if (const Pool* pool = idle_pool(units, pools, scraps, unit)) {
        go_deploy(unit, *pool);
    }
}

/// G164: whether a building of `kind` that came to stand round `other` would be solid to it at the
/// height it has: a unit over the roof (a jump, an aircraft) is not in the way of what rises there.
[[nodiscard]] bool would_stop(UnitKind kind, const Unit& other) noexcept {
    return volume_stops(volume_of(kind), other.lift, body_height_of(other.kind),
                        span_floor_of(other.kind));
}

/// G164: whether `other`'s body is on the ground the scavenger `self` is about to take: a solid
/// body (`building_solid_at`) on the pool's tile, or anything else nearer its middle than
/// `clearance(DeployedScavenger, kind)`, the predicate `deploy_blocker` keeps two turrets apart by.
/// (Every clearance is longer than the way from a tile's middle to its corner, so a spot nobody
/// holds has nobody's centre on the tile.)
[[nodiscard]] bool holds_pool_spot(const Unit& other, const Unit& self) noexcept {
    if (has_solid_body(other.kind)) {
        return building_solid_at(other, self.guard_x.floor_int(), self.guard_y.floor_int());
    }
    const std::int64_t keep = clearance(UnitKind::DeployedScavenger, other.kind);
    return dist2(other.x, other.y, self.guard_x, self.guard_y) < keep * keep
           && other.kind != UnitKind::PowerLung && would_stop(UnitKind::DeployedScavenger, other);
}

/// G164: WHO HOLDS THE GROUND a scavenger is about to take. `self`, deployed, stands on the middle
/// of its pool (`guard_x`, `guard_y`), up to a tile from where it counts, and it is a solid body
/// there: a vehicle under it was trapped. The lowest-id other living unit that `holds_pool_spot`;
/// invalid when the spot is free. G178: a friend PARKED there is on its way off (`step_off_pool`).
///
/// TWO SENT TO ONE POOL would each wait for the other for ever, so a rival under the same order
/// holds the spot only when it is the nearer to it (a tie to the lower id): the nearer deploys, and
/// the other's order ends on the taken pool, as it always did.
[[nodiscard]] UnitId pool_spot_holder(const std::vector<Unit>& units, const Unit& self) noexcept {
    const std::int64_t mine = dist2(self.x, self.y, self.guard_x, self.guard_y);
    for (const Unit& other : units) {
        if (!other.alive || other.id == self.id) {
            continue;
        }
        const std::int64_t gap = dist2(other.x, other.y, self.guard_x, self.guard_y);
        if (other.kind == UnitKind::Scavenger && other.stance == Stance::Deploy
            && other.guard_x == self.guard_x && other.guard_y == self.guard_y
            && (gap > mine || (gap == mine && self.id < other.id))) {
            continue; // a rival behind this one: it waits for this one
        }
        if (holds_pool_spot(other, self)) {
            return other.id; // units are in id order: the first is the lowest
        }
    }
    return UnitId{};
}

/// G178: the scavenger of `unit`'s own side that is COUNTING at a pool `unit` holds the spot of,
/// or null. Asked of every vehicle that is not on a deploy of its own.
[[nodiscard]] const Unit* pool_wanted_by(const std::vector<Unit>& units,
                                         const Unit& unit) noexcept {
    if (unit.stance == Stance::Deploy || unit.deploy_ticks != 0) {
        return nullptr;
    }
    const auto found = std::find_if(units.begin(), units.end(), [&unit](const Unit& self) {
        return self.alive && self.kind == UnitKind::Scavenger && self.stance == Stance::Deploy
               && self.deploy_ticks != 0 && self.side == unit.side && self.id != unit.id
               && holds_pool_spot(unit, self);
    });
    return found == units.end() ? nullptr : &*found;
}

/// G164: whether `unit` stands on the site the recycler `base` is counting at. A vehicle only -- it
/// can leave -- and not another recycler deploying (the first of two to finish ends the other's
/// order, as it always did).
[[nodiscard]] bool on_recycler_site(const Unit& unit, const Unit& base) noexcept {
    return unit.alive && unit.id != base.id && profile(unit.kind).mobile
           && !(unit.kind == UnitKind::Recycler && unit.deploy_ticks != 0)
           && footprint_around(UnitKind::DeployedRecycler, base.guard_x, base.guard_y)
                  .covers(unit.x.floor_int(), unit.y.floor_int())
           && would_stop(UnitKind::DeployedRecycler, unit);
}

/// G164: a recycler COUNTING at its site. From the first tick of the count the site is taken: what
/// stands on it steps off (`walk_out`) and nothing drives on (`body_or_site_at`), so that the
/// ground is clear when the count is done and the deploy is no tick later for it.
[[nodiscard]] bool site_taken(const Unit& base) noexcept {
    return base.alive && base.kind == UnitKind::Recycler && base.stance == Stance::Deploy
           && base.deploy_ticks != 0;
}

/// G164: A DEPLOY WAITS FOR THE GROUND IT IS ABOUT TO TAKE. Called each tick the deployer `unit`
/// stands counting, with whoever holds that ground: while somebody does, the count stops one short
/// of done, so the unit deploys on the tick the ground is clear; and once a beat the note says who.
/// Returns whether the count is over and the deploy may go ahead.
[[nodiscard]] bool deploy_count_done(Unit& unit, UnitId holder, std::uint32_t tick,
                                     const DeploySink* sink) {
    if (holder.valid() && sink != nullptr && *sink
        && (tick + unit.id.value) % static_cast<std::uint32_t>(kScavengeIntervalTicks) == 0) {
        const TileXY at = tile_of(unit.x, unit.y);
        const TileXY spot = tile_of(unit.guard_x, unit.guard_y);
        DeployNote note{};
        note.kind = DeployNote::Kind::Waits;
        note.tick = tick;
        note.unit = unit.id;
        note.blocker = holder;
        note.blocked_x = spot.x;
        note.blocked_y = spot.y;
        note.at_x = at.x;
        note.at_y = at.y;
        (*sink)(note);
    }
    if (holder.valid() && unit.deploy_ticks + 1 >= deploy_count_ticks(unit)) {
        return false;
    }
    ++unit.deploy_ticks;
    return unit.deploy_ticks >= deploy_count_ticks(unit);
}

/// DEPLOYING A SCAVENGER ON A POOL. Called for every living scavenger before it is steered; returns
/// true when it is not to be steered this tick (counting at its pool, just deployed, or its order
/// has failed). The shape is `deploy_step`'s: away from the pool it drives there like a MoveTo with
/// the count at zero, at it the count runs to `scavenger_deploy_ticks`, and the site is re-checked
/// every tick -- a pool another scavenger has finished on ends the order whole, the loser standing
/// idle, still a scavenger. G164: while another unit's body is on the pool the count waits, one
/// tick short of done (`pool_spot_holder`, `deploy_count_done`). The finished unit is the same
/// unit, settled on the pool's middle, as a `DeployedScavenger`: its store (+20) exists from this
/// tick and the order can never be undone.
bool scavenger_deploy_step(const std::vector<Unit>& units, const std::vector<Pool>& pools,
                           Unit& unit, std::uint32_t tick, const DeploySink* sink) noexcept {
    if (unit.stance != Stance::Deploy) {
        unit.deploy_ticks = 0;
        return false;
    }
    const Pool* pool = pool_at(pools, unit.guard_x.floor_int(), unit.guard_y.floor_int());
    if (pool == nullptr || pool_taken(units, *pool)) {
        unit.stance = Stance::Idle;
        unit.deploy_ticks = 0;
        unit.route = Route{};
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        return true;
    }
    constexpr std::int64_t kArrive = kArriveRadiusRaw;
    if (dist2(unit.x, unit.y, unit.guard_x, unit.guard_y) >= kArrive * kArrive) {
        unit.deploy_ticks = 0;
        return false;
    }
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    if (!deploy_count_done(unit, pool_spot_holder(units, unit), tick, sink)) {
        return true;
    }
    settle_for_good(unit);
    unit.kind = deployed_form(unit.kind);
    unit.x = unit.guard_x;
    unit.y = unit.guard_y;
    unit.stance = Stance::Idle;
    unit.deploy_ticks = 0;
    unit.route = Route{};
    unit.detour = Detour{};
    return true;
}

/// THE STORE, once a tick (after the shooting, so a deployed scavenger killed this tick has already
/// taken its 20 with it). First the bank is CLAMPED to what each side can hold -- "you can't have
/// more scrap than capacity to hold it": a lost deployed scavenger destroys the scrap above the new
/// capacity. Then each side that holds a deployed scavenger extracts ONE unit on the global beat,
/// whatever number of pools it holds (the rate does not scale), into whatever room is left. The
/// beat is the fast one inside the gold band and the slow one above it.
void store_step(const std::vector<Unit>& units, std::array<std::uint16_t, 2>& ore,
                std::array<std::uint32_t, 2>& collected, std::uint16_t base,
                std::uint32_t tick) noexcept {
    for (const Side side : {Side::Player, Side::Enemy}) {
        std::uint16_t& bank = ore.at(static_cast<std::size_t>(side));
        const std::uint16_t capacity = store_capacity(units, side, base);
        bank = std::min(bank, capacity);
        // THE PASSIVE TRICKLE (G3): a side that still holds a recycler gets one scrap every
        // `kTrickleIntervalTicks` with no scavenger at all, so "no scavenger, too little to build
        // one" is not a soft-lock. Into room only (never litter), and not counted as collected.
        if (tick != 0 && tick % static_cast<std::uint32_t>(kTrickleIntervalTicks) == 0
            && bank < capacity
            && std::any_of(
                units.begin(), units.end(),
                [side](const Unit& unit) {
                    return unit.alive && unit.side == side
                           && (unit.kind == UnitKind::Recycler
                               || unit.kind == UnitKind::DeployedRecycler);
                })) {
            ++bank;
        }
        // THE TWO RATES: the bank fills at the fast beat while its level is inside the gold band
        // (the bottom `capacity - base` of the store) and at the slow one once it climbs into the
        // green. The band is the only thing a deployed scavenger changes -- see
        // `kPoolFastIntervalTicks` -- so no rate here depends on how many scavengers there are.
        const int beat = bank < capacity - base ? kPoolFastIntervalTicks : kPoolSlowIntervalTicks;
        if (tick % static_cast<std::uint32_t>(beat) != 0 || bank >= capacity) {
            continue;
        }
        const bool extracting = std::any_of(units.begin(), units.end(), [side](const Unit& unit) {
            return unit.alive && unit.side == side && unit.kind == UnitKind::DeployedScavenger;
        });
        if (extracting) {
            ++bank;
            ++collected.at(static_cast<std::size_t>(side));
        }
    }
}

/// Whether `unit` stands within `kBuildReachTiles` of `site`'s footprint: the distance from the
/// unit to the NEAREST POINT of the rectangle, so a unit touching the building is at zero and one a
/// whole tile off its edge is at exactly one. Integers only.
[[nodiscard]] std::int64_t build_gap_squared(const Unit& unit, const Unit& site) noexcept {
    const Footprint rect = footprint_around(site);
    const auto nearest = [](std::int64_t at, int low, int size) {
        const std::int64_t lo = static_cast<std::int64_t>(low) * Fixed::kOne;
        const std::int64_t hi = static_cast<std::int64_t>(low + size) * Fixed::kOne;
        return std::clamp(at, lo, hi);
    };
    const std::int64_t dx = unit.x.raw - nearest(unit.x.raw, rect.x, rect.width);
    const std::int64_t dy = unit.y.raw - nearest(unit.y.raw, rect.y, rect.height);
    return dx * dx + dy * dy;
}

[[nodiscard]] bool within_build_reach(const Unit& unit, const Unit& site) noexcept {
    const std::int64_t reach = static_cast<std::int64_t>(kBuildReachTiles) * Fixed::kOne;
    return build_gap_squared(unit, site) <= reach * reach;
}

/// The site a Constructor on a BUILD errand was sent to (`Unit::target`), while it is a site: null
/// for a builder with no errand, and once the building is finished or gone.
[[nodiscard]] const Unit* errand_site(std::span<const Unit> units, const Unit& builder) noexcept {
    if (builder.stance != Stance::Build) {
        return nullptr;
    }
    const auto sent = std::find_if(units.begin(), units.end(), [&builder](const Unit& unit) {
        return unit.id == builder.target;
    });
    return sent != units.end() && sent->alive && under_construction(*sent) ? &*sent : nullptr;
}

/// THE ONE SITE A BUILDER WORKS (G114, Harri: "a builder builds one site at a time"). A Constructor
/// on a BUILD errand works the site it was sent to (`Unit::target`) and no other: in reach of it,
/// it builds it; not yet there, it builds nothing on the way, whatever it passes. Any other
/// Constructor (idle, moving, holding) that has sites of its own side in reach works the NEAREST
/// one -- the least distance to the footprint, a tie to the lowest id (the table is in id order,
/// and only a strictly nearer site replaces the one held). Null when there is none. Deterministic,
/// integers.
[[nodiscard]] const Unit* site_worked_by(std::span<const Unit> units,
                                         const Unit& builder) noexcept {
    if (!builder.alive || builder.kind != UnitKind::Constructor) {
        return nullptr;
    }
    if (const Unit* sent = errand_site(units, builder); sent != nullptr) {
        return within_build_reach(builder, *sent) ? sent : nullptr;
    }
    const Unit* best = nullptr;
    std::int64_t best_gap = 0;
    for (const Unit& site : units) {
        if (!site.alive || site.side != builder.side || !under_construction(site)
            || !within_build_reach(builder, site)) {
            continue;
        }
        const std::int64_t gap = build_gap_squared(builder, site);
        if (best == nullptr || gap < best_gap) {
            best = &site;
            best_gap = gap;
        }
    }
    return best;
}

/// THE DEPLOY RULE, for anything that deploys: whatever litter lies on the ground `site` the
/// deployer is about to take is moved OUT of it, to the nearest tile a unit may enter (`standable`)
/// that is not in `site` and lies within `kSweepReachTiles` of it. Nearest by the ring scan every
/// settle uses, so the same battle sweeps the same way. A piece with no such tile is DESTROYED
/// (removed, banked nowhere): burying it would leave a pile no scavenger can ever reach, and
/// refusing the deploy would let a few pieces of litter stop a building. Pieces outside `site` are
/// untouched. Asked on EVERY tick the deployer stands counting at its site, so litter that lands
/// there mid-count (a wreck) is swept too, and the tick it deploys is the last the ground is
/// checked.
void sweep_deploy_ground(std::vector<Scrap>& scraps, std::uint64_t seed,
                         const std::vector<Unit>& units, const Footprint& site) noexcept {
    const Footprint reach{site.x - kSweepReachTiles, site.y - kSweepReachTiles,
                          site.width + (2 * kSweepReachTiles),
                          site.height + (2 * kSweepReachTiles)};
    const auto lands = [&](int tx, int ty) {
        return reach.covers(tx, ty) && !site.covers(tx, ty) && standable(seed, units, tx, ty);
    };
    const int radius = std::max(site.width, site.height) + kSweepReachTiles;
    for (std::size_t i = 0; i < scraps.size();) {
        const TileXY at = tile_of(scraps.at(i).x, scraps.at(i).y);
        if (!site.covers(at.x, at.y)) {
            ++i;
            continue;
        }
        const Coord spot = nearest_where(at.x, at.y, lands, radius);
        if (!lands(spot.x, spot.y)) {
            scraps.erase(scraps.begin() + static_cast<std::ptrdiff_t>(i)); // nowhere to go
            continue;
        }
        scraps.at(i) = Scrap{tile_center(static_cast<std::uint8_t>(spot.x)),
                             tile_center(static_cast<std::uint8_t>(spot.y))};
        ++i;
    }
}

/// DEPLOY (R2). Called for every living recycler before it is steered. Returns true when the
/// recycler is not to be steered this tick: it is standing at its site counting, it has just become
/// a building, or its order has just failed.
///
/// The countdown is a matter of being AT the site: inside the arrive radius of its centre, the
/// radius a MoveTo stops in. Away from it the recycler is steered there like a MoveTo and the count
/// is zero. The site is re-checked every tick, so one that stops being usable (another building has
/// been deployed over it) ends the order whole: the recycler stands, idle, still a `Recycler` --
/// there is no half-deployed state to be left in.
///
/// G164: nor does it come down on a VEHICLE: the site is eight tiles square and `deploy_site_ok`
/// asks it only for buildings and craters. What stands on it steps off while it counts
/// (`walk_out`), and with the count done it waits for the last vehicle to be off.
bool deploy_step(const std::vector<Unit>& units, std::vector<Scrap>& scraps, Unit& unit,
                 std::uint64_t seed, std::uint32_t tick, const DeploySink* sink) noexcept {
    if (unit.stance != Stance::Deploy) {
        unit.deploy_ticks = 0; // a countdown never outlives the order that started it
        return false;
    }
    const Footprint site = footprint_around(UnitKind::DeployedRecycler, unit.guard_x, unit.guard_y);
    if (!deploy_site_ok(seed, units, site.x, site.y)) {
        unit.stance = Stance::Idle;
        unit.deploy_ticks = 0;
        unit.route = Route{};
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        return true;
    }
    constexpr std::int64_t kArrive = kArriveRadiusRaw; // the radius a MoveTo stops in
    if (dist2(unit.x, unit.y, unit.guard_x, unit.guard_y) >= kArrive * kArrive) {
        unit.deploy_ticks = 0;
        return false; // on its way: steered like a MoveTo
    }
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    sweep_deploy_ground(scraps, seed, units, site); // the ground it is about to take, clear
    const auto on_site = std::find_if(units.begin(), units.end(), [&unit](const Unit& other) {
        return on_recycler_site(other, unit);
    });
    if (!deploy_count_done(unit, on_site != units.end() ? on_site->id : UnitId{}, tick, sink)) {
        return true;
    }
    // The transformation, IN PLACE: the same entry in the table, so the same id, and the hit points
    // it has now -- deploying neither heals nor wounds it. It settles on the site's centre, which
    // is what puts its footprint on the site's four tiles.
    settle_for_good(unit);
    unit.kind = deployed_form(unit.kind);
    unit.x = unit.guard_x;
    unit.y = unit.guard_y;
    unit.stance = Stance::Idle;
    unit.deploy_ticks = 0;
    unit.route = Route{};
    unit.detour = Detour{};
    return true;
}

/// BUILD (K2). Called for every living Constructor before it is steered. Returns true when it is
/// not to be steered this tick. A Constructor under a `Place` order is bound to the SITE it raised
/// (`Unit::target`): away from the site it drives at its centre like a MoveTo (this is the whole of
/// its journey -- the sim's own steering, no player needed); within `kBuildReachTiles` of the
/// footprint it stands, and the site's countdown (`build_site_step`) is what runs. Once the site
/// stands, or is gone, the errand ends and the Constructor is idle. Nothing here counts anything:
/// the progress is the SITE's -- but a Constructor works ONE site (`site_worked_by`), the one it
/// was sent to, so a builder passing by helps only the nearest, and two builders are no faster than
/// one.
bool build_step(const std::vector<Unit>& units, Unit& unit) noexcept {
    if (unit.stance != Stance::Build) {
        return false;
    }
    const Unit* site = find_const(units, unit.target);
    if (site == nullptr || !site->alive || !under_construction(*site)) {
        unit.stance = Stance::Idle;
        unit.target = UnitId{};
        unit.route = Route{};
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        return true;
    }
    if (within_build_reach(unit, *site)) {
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        return true; // arrived: it stands while the site is built
    }
    unit.guard_x = site->x;
    unit.guard_y = site->y;
    return false; // on its way: steered like a MoveTo
}

/// Where the Lung of `host` stands: on the footprint's EAST edge, half a tile in (inside the
/// rectangle, so it takes no ground of its own and no building is ever refused for it), level with
/// the structure's middle.
[[nodiscard]] Coord lung_spot_tiles(const Unit& host) noexcept {
    const Footprint site = footprint_around(host);
    return Coord{site.x + site.width, host.y.floor_int()};
}

/// Builds the Lung into `host`: appended to the table as a unit of the host's side, alive and
/// whole. Called the tick a structure comes to stand, and for every structure a scenario spawns
/// standing.
void build_lung_into(std::vector<Unit>& units, std::uint32_t& next_id, const Unit& host) {
    const Coord edge = lung_spot_tiles(host);
    Unit lung = fresh_unit(next_id++, UnitKind::PowerLung, host.side, edge);
    lung.x = Fixed::from_raw(edge.x * Fixed::kOne - Fixed::kOne / 2);
    lung.y = host.y;
    lung.host = host.id;
    units.push_back(lung);
}

/// THE SITES' COUNTDOWN (K2), once per tick after every unit has moved: each site that has a
/// friendly Constructor within reach (`site_builder`) has one tick less to build; one that has none
/// waits, untouched. The tick a site reaches zero it STANDS -- there is no other half-built state.
void build_site_step(std::vector<Unit>& units, std::uint32_t& next_id) {
    // The structures that came to stand THIS tick: each is completed WITH its Lung (N3), appended
    // after the loop because an append moves the table.
    std::vector<UnitId> finished;
    for (Unit& site : units) {
        if (site.alive && under_construction(site) && site_builder(units, site) != nullptr) {
            --site.build_left;
            if (site.build_left == 0 && needs_lung(site.kind)) {
                finished.push_back(site.id);
            }
        }
    }
    for (const UnitId id : finished) {
        const Unit host = *find_const(units, id); // a copy: `build_lung_into` appends
        build_lung_into(units, next_id, host);
    }
}

/// THE LUNGS' UPKEEP (N3), once per tick after the guns have fired. A Lung whose structure has been
/// destroyed goes with it. A DEAD Lung of a standing structure is RESTORED by a friendly
/// Constructor within reach (`site_builder`, the one rule that says who is building): it pays
/// `kLungRestoreCost` on the tick it starts -- a non-zero `restore_left` IS "paid for", as a queue
/// entry's `left` is -- and counts `kLungRestoreTicks` down while the Constructor stays, pausing
/// when it leaves and never cancelling. Short of scrap it waits. The restored Lung is whole; the
/// structure's own hit points are untouched all the way through.
void lung_step(std::vector<Unit>& units, std::array<std::uint16_t, 2>& ore) noexcept {
    for (Unit& lung : units) {
        if (lung.kind != UnitKind::PowerLung) {
            continue;
        }
        const Unit* host = find_const(units, lung.host);
        if (host == nullptr || !host->alive) {
            lung.alive = false;
            lung.hp = 0;
            lung.restore_left = 0;
            continue;
        }
        if (lung.alive || site_builder(units, *host) == nullptr) {
            continue;
        }
        if (lung.restore_left == 0) {
            std::uint16_t& bank = ore.at(static_cast<std::size_t>(lung.side));
            if (bank < kLungRestoreCost) {
                continue;
            }
            bank = static_cast<std::uint16_t>(bank - kLungRestoreCost);
            lung.restore_left = kLungRestoreTicks;
        }
        if (--lung.restore_left == 0) {
            lung.alive = true;
            lung.hp = kLungHp;
            lung.stance = Stance::Idle;
        }
    }
}

/// Whether an order a `DeployedTurret` holds asks it to leave its spot: an un-deploy by name, or
/// any stance that goes somewhere -- a move, a patrol, a follow, a redeploy, a defend, a recycle,
/// or a post it is not standing at. Hold (a post under its own feet), Attack and Idle keep it up.
bool wants_to_leave(const Unit& unit) noexcept {
    if (unit.aside.walking) {
        return true; // G180: a building is about to stand here
    }
    switch (unit.stance) {
    case Stance::Undeploy:
    case Stance::MoveTo:
    case Stance::Patrol:
    case Stance::Follow:
    case Stance::Deploy:
    case Stance::Defend:
    case Stance::Recycle:
    case Stance::Repair:
    case Stance::Build:
        return true;
    case Stance::GuardAt: {
        constexpr std::int64_t kArrive = kArriveRadiusRaw;
        return dist2(unit.x, unit.y, unit.guard_x, unit.guard_y) >= kArrive * kArrive;
    }
    case Stance::Idle:
    case Stance::Attack:
    case Stance::Dead:
    case Stance::Fetch:
        break;
    }
    return false;
}

/// G140: WHO HOLDS THE GROUND at (`x`, `y`) for a turret about to deploy there: the lowest-id other
/// living unit whose footprint covers its tile -- a building's box, a deploying recycler's site --
/// or, G151, a deployed turret (or one whose own count is running) nearer than `clearance`. It used
/// to be asked only whether it stood on the same TILE, and two turrets on neighbouring tiles stood
/// half a tile apart. A site is not PUSHED (the mover still skips it) but it is not BUILT OVER
/// either. Invalid when the ground is clear.
[[nodiscard]] UnitId deploy_blocker(const std::vector<Unit>& units, const Unit& self, Fixed x,
                                    Fixed y) noexcept {
    const TileXY tile = tile_of(x, y);
    for (const Unit& other : units) {
        if (!other.alive || other.id == self.id) {
            continue;
        }
        bool holds = false;
        if (has_footprint(other.kind)) {
            holds = footprint_around(other).covers(tile.x, tile.y);
        } else if (other.kind == UnitKind::Recycler && other.deploy_ticks != 0) {
            holds = footprint_around(UnitKind::DeployedRecycler, other.guard_x, other.guard_y)
                        .covers(tile.x, tile.y);
        } else if (other.kind == UnitKind::DeployedTurret
                   || (other.kind == UnitKind::Turret && other.deploy_ticks != 0)) {
            const std::int64_t keep = clearance(self.kind, other.kind);
            holds = dist2(x, y, other.x, other.y) < keep * keep;
        }
        if (holds) {
            return other.id; // units are in id order: the first is the lowest
        }
    }
    return UnitId{};
}

/// G140: the nearest tile to `spot` within `kDeployReachTiles` whose MIDDLE is clear ground
/// (`deploy_blocker`), on square rings out from it (ring 0 is the spot), row-major within a ring;
/// never a tile whose slope throws a unit off (G144: sent there, its order would end for the
/// ground).
[[nodiscard]] bool free_deploy_tile(std::uint64_t seed, const std::vector<Unit>& units,
                                    const Unit& self, TileXY spot, TileXY& found) noexcept {
    const WorldGround slopes{seed, {}, false};
    const auto holds = [&slopes](int x, int y) {
        return route_detail::slide_way_of(slopes, x, y) == std::array<int, 2>{0, 0};
    };
    for (int ring = 0; ring <= kDeployReachTiles; ++ring) {
        for (int dy = -ring; dy <= ring; ++dy) {
            for (int dx = -ring; dx <= ring; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != ring) {
                    continue;
                }
                const int tx = spot.x + dx;
                const int ty = spot.y + dy;
                if (tx < 0 || ty < 0 || tx >= kRouteTiles || ty >= kRouteTiles
                    || !tile_passable(seed, tx, ty) || !holds(tx, ty)) {
                    continue;
                }
                const TileXY here{static_cast<std::uint8_t>(tx), static_cast<std::uint8_t>(ty)};
                if (deploy_blocker(units, self, tile_centre_of(tx), tile_centre_of(ty)).value
                    == 0) {
                    found = here;
                    return true;
                }
            }
        }
    }
    return false;
}

/// G144: a turret on its way to the spot it is to deploy on.
[[nodiscard]] bool deploying_turret(const Unit& unit) noexcept {
    return unit.kind == UnitKind::Turret && unit.stance == Stance::Deploy;
}

/// G144: how near its spot a deploying unit stops (`steer`) and counts (`turret_deploy_step`).
/// `fetch_beats` counts the times a turret's order was moved on to a free tile. G151: one moved on
/// whose spot is clear drives until the ground UNDER it is clear too -- to the spot's very middle
/// if need be (a last crawl's length from it; `turret_deploy_step` takes that step).
[[nodiscard]] std::int64_t deploy_arrive_raw(const std::vector<Unit>& units,
                                             const Unit& unit) noexcept {
    if (!deploying_turret(unit) || unit.fetch_beats == 0) {
        return kArriveRadiusRaw;
    }
    const bool press_on = unit.deploy_ticks == 0 // a count begun holds the ground it stands on
                          && deploy_blocker(units, unit, unit.x, unit.y).value != 0
                          && deploy_blocker(units, unit, unit.guard_x, unit.guard_y).value == 0;
    return press_on ? kTurretSpeedRaw : kDeployMovedArriveRaw;
}

/// G144: a `DeployNote` about the DRIVE of `unit`'s deploy order (`Retry`, `GaveUp`, `GroundGone`),
/// filled in from the unit as it is.
[[nodiscard]] DeployNote drive_note(DeployNote::Kind kind, const Unit& unit,
                                    std::uint32_t tick) noexcept {
    const TileXY at = tile_of(unit.x, unit.y);
    const TileXY spot = tile_of(unit.guard_x, unit.guard_y);
    DeployNote note{};
    note.kind = kind;
    note.tick = tick;
    note.unit = unit.id;
    note.blocked_x = spot.x;
    note.blocked_y = spot.y;
    note.at_x = at.x;
    note.at_y = at.y;
    note.why = unit.route.failure;
    note.tries = unit.patience.retries;
    return note;
}

void tell(const DeploySink* sink, const DeployNote& note) {
    if (sink != nullptr && *sink) {
        (*sink)(note);
    }
}

/// G144: A DEPLOY ORDER IS NOT FINISHED BY A FAILED ROUTE. The drive to the spot has ended
/// (`route.failure` says why): the turret keeps its order and stands `kDeployRetryTicks` before it
/// plans again -- unless `kDeployRetries` in a row are spent, when the order ends and says so. The
/// count is given back by `deploy_progress`, and by a new order, and by nothing else.
void deploy_drive_failed(Unit& unit, std::uint32_t tick, const DeploySink* sink) {
    if (unit.patience.retries >= kDeployRetries) {
        tell(sink, drive_note(DeployNote::Kind::GaveUp, unit, tick));
        refuse_order(unit);
        unit.fetch_beats = 0;
        unit.patience = DeployPatience{};
        return;
    }
    ++unit.patience.retries;
    unit.patience.wait = kDeployRetryTicks;
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
}

/// G144: the ground at the spot is gone for good, so waiting would not help: the order ends, whole,
/// and `route.failure` and the note say why.
void deploy_ground_gone(Unit& unit, UnitId builder, bool steep, std::uint32_t tick,
                        const DeploySink* sink) {
    DeployNote note = drive_note(DeployNote::Kind::GroundGone, unit, tick);
    note.why = RouteFailure::NoRoute;
    note.blocker = builder;
    note.steep = steep;
    tell(sink, note);
    refuse_order(unit);
    unit.fetch_beats = 0;
    unit.patience = DeployPatience{};
    unit.route = Route{};
    unit.route.failure = RouteFailure::NoRoute;
}

/// THE TURRET'S DEPLOY AND UN-DEPLOY (TURRET-CMD). Called for every living turret, plain or
/// deployed, before it is steered; returns true when it is not to be steered this tick.
///
/// A plain `Turret` under a `Deploy` order drives to its spot (the tile's middle, within the
/// MoveTo's arrive radius) and counts `kTurretDeployTicks` there; under a `Defend` order it drives
/// at its enemy until it is within its own WEAPON RANGE of it (`profile(unit).weapon_range`:
/// 16 tiles with the turret's gun, 18 with the rocket) and counts from there. On the last tick it
/// is the SAME unit as a `DeployedTurret`, where it stands: the gun is up and it takes no step.
///
/// A `DeployedTurret` counts `kTurretUndeployTicks` once it has been told to leave -- by an
/// `Undeploy` order or by any order that goes somewhere (`wants_to_leave`) -- and then is a plain
/// `Turret` again with its stance as the order left it, so a move or a follow carries straight on.
/// A count once begun runs to the end: Stop does not put the gun back. Both ways go through
/// `deploy_ticks`, which on a deployed turret is the un-deploy's count.
///
/// A DEPLOY WHOSE DRIVE FAILS IS TRIED AGAIN (G144, `deploy_drive_failed`): the turret stands,
/// still under its order, and plans again when `patience.wait` runs out here. Standing on its spot
/// when the spot comes free, it deploys at once; it need not wait the rest out.
bool turret_deploy_step(const std::vector<Unit>& units, std::vector<Scrap>& scraps, Unit& unit,
                        std::uint64_t seed, std::uint32_t tick, const DeploySink* sink) noexcept {
    if (unit.kind == UnitKind::DeployedTurret) {
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        if (unit.deploy_ticks == 0 && unit.stance == Stance::Defend) {
            // Already up, and the enemy is already in range: there is nothing to take down.
            const Unit* enemy = find_const(units, unit.target);
            const std::int64_t range = profile(unit).weapon_range.raw;
            if (enemy != nullptr && enemy->alive
                && dist2(unit.x, unit.y, enemy->x, enemy->y) < range * range) {
                unit.stance = Stance::Idle;
                unit.target = UnitId{};
                return true;
            }
        }
        if (unit.deploy_ticks == 0 && !wants_to_leave(unit)) {
            return true;
        }
        if (++unit.deploy_ticks < deploy_count_ticks(unit)) {
            return true;
        }
        unit.kind = plain_form(unit.kind);
        unit.deploy_ticks = 0;
        unit.still_ticks = 0; // off its mount: it crawls, and mounts again as any turret does
        unit.unmount_ticks = 0;
        if (unit.stance == Stance::Undeploy) {
            unit.stance = Stance::Idle;
        }
        return true;
    }
    if (unit.kind != UnitKind::Turret) {
        return false;
    }
    if (unit.stance != Stance::Deploy) {
        unit.patience = DeployPatience{};
        if (unit.stance != Stance::Defend) {
            unit.deploy_ticks = 0;
            return false;
        }
    }
    std::int64_t radius = deploy_arrive_raw(units, unit); // a spot: the radius a MoveTo stops in
    if (unit.stance == Stance::Defend) {
        const Unit* enemy = find_const(units, unit.target);
        if (enemy == nullptr || !enemy->alive) {
            unit.stance = Stance::Idle; // moot: nobody left to defend against
            unit.target = UnitId{};
            unit.deploy_ticks = 0;
            return false;
        }
        unit.guard_x = enemy->x; // steered at like a MoveTo, re-aimed every tick
        unit.guard_y = enemy->y;
        radius = profile(unit).weapon_range.raw;
    } else if (!tile_passable(seed, unit.guard_x.floor_int(), unit.guard_y.floor_int())
               || building_blocks(units, unit.guard_x.floor_int(), unit.guard_y.floor_int())) {
        // The spot stopped being ground: the order ends whole, and says why.
        deploy_ground_gone(unit, deploy_blocker(units, unit, unit.guard_x, unit.guard_y), false,
                           tick, sink);
        return false;
    } else {
        deploy_progress(unit.patience, isqrt(dist2(unit.x, unit.y, unit.guard_x, unit.guard_y)));
        // G144: the wait is over: `steer` plans again this very tick.
        const bool waited = unit.patience.wait == 1;
        if (unit.patience.wait != 0) {
            --unit.patience.wait;
        }
        if (waited) {
            tell(sink, drive_note(DeployNote::Kind::Retry, unit, tick));
            unit.fetch_beats = 0; // its moves too: the ground round the spot may have cleared
            unit.route.age = kRouteAgeFresh;
            radius = deploy_arrive_raw(units, unit);
        }
    }
    if (dist2(unit.x, unit.y, unit.guard_x, unit.guard_y) >= radius * radius) {
        unit.deploy_ticks = 0;
        return false; // on its way
    }
    // G151: in range of its enemy but on a friend's lap, a `Defend` drives on until it is clear.
    if (unit.stance == Stance::Defend && unit.deploy_ticks == 0
        && deploy_blocker(units, unit, unit.x, unit.y).value != 0) {
        return false;
    }
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    if (radius == kTurretSpeedRaw) {
        unit.x = unit.guard_x; // G151: the last crawl, whole: the middle is clear, short of it not
        unit.y = unit.guard_y;
    }
    // The one tile it stands on is what it takes: the deploy rule, as the recycler's.
    const TileXY under = tile_of(unit.x, unit.y);
    // G140: ONE DEPLOY, ONE FOOTPRINT. Not on ground another's footprint holds: look for the
    // nearest free tile round the spot it was sent to and drive on there; told once, the tick it
    // happens. Only a count not yet begun is asked -- a count begun holds its own tile.
    if (unit.stance == Stance::Deploy && unit.deploy_ticks == 0) {
        // The SPOT it was sent to is asked as well as the tile it stands on: a turret that stopped
        // on a free tile beside a taken spot still says the spot was taken.
        const TileXY sent = tile_of(unit.guard_x, unit.guard_y);
        UnitId blocker = deploy_blocker(units, unit, unit.guard_x, unit.guard_y);
        const bool spot_taken = blocker.value != 0;
        if (!spot_taken) {
            blocker = deploy_blocker(units, unit, unit.x, unit.y);
        }
        if (blocker.value != 0 && unit.patience.wait != 0) {
            return false; // waiting its turn beside a taken spot: asked, and told, when it is over
        }
        if (blocker.value != 0) {
            DeployNote note{};
            note.tick = tick;
            note.unit = unit.id;
            note.blocker = blocker;
            note.blocked_x = spot_taken ? sent.x : under.x;
            note.blocked_y = spot_taken ? sent.y : under.y;
            TileXY free_tile{};
            // `fetch_beats` (a scavenger's, never a turret's) counts the moves of this order.
            const bool room = free_deploy_tile(seed, units, unit, sent, free_tile);
            if (room && unit.fetch_beats >= kDeployMoveLimit) {
                // G144: there IS room, it was only never got to first: not the end, a wait.
                unit.route.failure = RouteFailure::NoRoute;
                deploy_drive_failed(unit, tick, sink);
                return false;
            }
            if (room) {
                ++unit.fetch_beats;
                if (!(free_tile == sent)) {
                    unit.patience.closest_raw = 0; // another spot: its own mark, the same retries
                }
                unit.guard_x = tile_centre_of(free_tile.x);
                unit.guard_y = tile_centre_of(free_tile.y);
                unit.route.age = kRouteAgeFresh;
                note.kind = DeployNote::Kind::Moved;
                note.new_x = free_tile.x;
                note.new_y = free_tile.y;
                tell(sink, note);
                return false; // on its way to the new spot
            }
            unit.stance = Stance::Idle;
            unit.fetch_beats = 0;
            unit.route = Route{};
            unit.route.failure = RouteFailure::NoRoute;
            unit.patience = DeployPatience{};
            note.kind = DeployNote::Kind::NoRoom;
            tell(sink, note);
            return false;
        }
    }
    unit.patience.wait = 0; // G144: it is there and it is deploying: nothing left to retry
    sweep_deploy_ground(scraps, seed, units, Footprint{under.x, under.y, 1, 1});
    if (++unit.deploy_ticks < deploy_count_ticks(unit)) {
        return true;
    }
    unit.kind = deployed_form(unit.kind);
    unit.stance = Stance::Idle;
    unit.target = UnitId{};
    unit.deploy_ticks = 0;
    unit.fetch_beats = 0;
    unit.patience = DeployPatience{};
    unit.route = Route{};
    unit.detour = Detour{};
    return true;
}

/// How near a unit must come to a DEPLOYED recycler's solid box to be recycled into it, in tiles
/// from the nearest point of the box: the unit's own body and the half-tile the route's ring
/// leaves, with a little to spare. A dial; the unit is never nearer than the wall itself.
inline constexpr int kRecycleReachTiles = 2;

/// Whether `unit` stands within `kRecycleReachTiles` of the nearest point of `base`'s solid shape
/// (`solid_bounds`: the wall a unit is stopped at). G14 MOVED this from the drawn box. The
/// recycler's volume is now solid on every row of its footprint, so a unit arriving at either end
/// stops a tile further from the old box than the reach was measured from.
[[nodiscard]] bool within_recycle_reach(const Unit& unit, const Unit& base) noexcept {
    const Footprint box = solid_bounds(base);
    const auto nearest = [](std::int64_t at, int low, int size) {
        const std::int64_t lo = static_cast<std::int64_t>(low) * Fixed::kOne;
        const std::int64_t hi = static_cast<std::int64_t>(low + size) * Fixed::kOne;
        return std::clamp(at, lo, hi);
    };
    const std::int64_t dx = unit.x.raw - nearest(unit.x.raw, box.x, box.width);
    const std::int64_t dy = unit.y.raw - nearest(unit.y.raw, box.y, box.height);
    const std::int64_t reach = static_cast<std::int64_t>(kRecycleReachTiles) * Fixed::kOne;
    return dx * dx + dy * dy <= reach * reach;
}

/// RECYCLE. Called for every living unit before it is steered. Returns true when the unit is not to
/// be steered this tick: it is standing at its recycler and has just been consumed into the ledger.
/// Away from it the unit chases the recycler's CURRENT position -- an undeployed recycler can drive
/// -- so the goal is re-written every tick and a moving base is followed, not missed. The unit is
/// set !alive WITHOUT an Impact, which is what keeps step 6 from scattering a wreck: its value goes
/// to the ledger, and the ground gets nothing.
bool recycle_step(std::vector<Unit>& units, std::vector<Scrap>& scraps, Unit& unit,
                  std::array<std::uint16_t, 2>& ore, std::uint16_t base,
                  std::uint64_t seed) noexcept {
    if (unit.stance != Stance::Recycle) {
        return false;
    }
    const Unit* target = find_const(units, unit.target);
    if (target == nullptr || !target->alive) {
        unit.stance = Stance::Idle; // the recycler is gone: stand down, still a unit
        unit.target = UnitId{};
        return true;
    }
    constexpr std::int64_t kArrive = kArriveRadiusRaw; // the radius a MoveTo stops in
    // ARRIVAL. A recycler on wheels is reached at its centre, as ever. A DEPLOYED one is a building
    // whose drawn box is solid (G2), so its centre can never be reached: arriving is being within
    // `kRecycleReachTiles` of the box's nearest point -- the edge the route ends beside. Asking for
    // the centre there was the stall: the unit pressed on the wall for ever and was never consumed.
    // G26: and a recycler ON WHEELS is a solid body now too (`wheeled_recycler_solid_at`), its
    // centre as unreachable as the deployed one's: both forms are reached at the edge of the solid.
    const bool reached = has_solid_body(*target)
                             ? within_recycle_reach(unit, *target)
                             : dist2(unit.x, unit.y, target->x, target->y) < kArrive * kArrive;
    if (!reached) {
        unit.guard_x = target->x;
        unit.guard_y = target->y;
        return false; // on its way: steered like a MoveTo
    }
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    unit.alive = false;
    unit.stance = Stance::Dead;
    unit.target = UnitId{};
    const auto side = static_cast<std::size_t>(unit.side);
    // What a recycle returns goes into the store as far as the store has room. THE REMAINDER LANDS
    // ON THE GROUND AS COLLECTABLE LITTER where the unit stood (Harri, 2026-11-01): nothing is
    // destroyed and nothing is blocked, and it is the rule a destroyed building already follows --
    // `scatter` -- one piece to the unit of refund. Do not turn this back into a clamp: a silent
    // clamp is invisible, and the capacity design depends on the economy staying legible.
    const int refund = static_cast<int>(recycle_refund(unit.kind, unit.weapon));
    const int room = std::max(0, static_cast<int>(store_capacity(units, unit.side, base))
                                     - static_cast<int>(ore.at(side)));
    const int banked = std::min(room, static_cast<int>(refund));
    ore.at(side) = static_cast<std::uint16_t>(ore.at(side) + banked);
    if (banked < static_cast<int>(refund)) {
        const std::size_t first = scraps.size();
        scatter(scraps, seed, unit.id, unit.x, unit.y, static_cast<int>(refund) - banked);
        settle_litter(scraps, first, seed, units, unit.x.floor_int(), unit.y.floor_int());
    }
    return true;
}

// THE TURN RATE. A machine whose spec limits it (`turn_decidegrees`, the Walker) carries a heading
// (`Unit::heading_x/y`) and `steer` turns it toward the way it wants to go by at most one step a
// tick; until it faces that way it stands and turns, then it sets off. Integers only: the step's
// sine and cosine come from a Taylor series in Q28, no float, no table, no clock.
constexpr int kTrigBits = 28;
constexpr std::int64_t kTrigOne = std::int64_t{1} << kTrigBits;

struct Rotation {
    std::int64_t sin{};
    std::int64_t cos{};
};

/// sin and cos of `decidegrees` tenths of a degree, Q28. The angle in radians is
/// decidegrees * pi / 1800; pi is taken as 3.14159265358979 in Q28 (843314857). Terms to x^9 are
/// far below one part in 2^28 for the few degrees a tick this is used with.
[[nodiscard]] constexpr Rotation rotation_of(std::int64_t decidegrees) noexcept {
    constexpr std::int64_t kPiQ28 = 843314857;
    const std::int64_t x = decidegrees * kPiQ28 / 1800;
    const std::int64_t x2 = x * x >> kTrigBits;
    std::int64_t sin = x;
    std::int64_t cos = kTrigOne;
    std::int64_t term = x;        // x^(2k+1) / (2k+1)!
    std::int64_t even = kTrigOne; // x^(2k) / (2k)!
    for (std::int64_t k = 1; k <= 4; ++k) {
        even = even * x2 / (kTrigOne * (2 * k - 1) * (2 * k)) * -1;
        term = term * x2 / (kTrigOne * (2 * k) * (2 * k + 1)) * -1;
        cos += even;
        sin += term;
    }
    return Rotation{sin, cos};
}

/// (vx, vy) scaled so the larger component is `kHeadingScale`; a zero vector stays zero.
void scale_heading(std::int64_t vx, std::int64_t vy, std::int32_t& out_x,
                   std::int32_t& out_y) noexcept {
    const std::int64_t major = std::max(std::abs(vx), std::abs(vy));
    if (major == 0) {
        out_x = 0;
        out_y = 0;
        return;
    }
    out_x = static_cast<std::int32_t>(vx * kHeadingScale / major);
    out_y = static_cast<std::int32_t>(vy * kHeadingScale / major);
}

/// G154: gives `unit` way on: `speed` raw a tick along (dx, dy). No speed, or no direction, is
/// rest.
void set_way(Unit& unit, std::int64_t speed, std::int64_t dx, std::int64_t dy) noexcept {
    unit.way = HelmWay{};
    if (speed <= 0 || (dx == 0 && dy == 0)) {
        return;
    }
    unit.way.speed = Fixed::from_raw(static_cast<std::int32_t>(speed));
    scale_heading(dx, dy, unit.way.dir_x, unit.way.dir_y);
}

/// Turns the direction (`x`, `y`), scaled as `kHeadingScale`, toward (dx, dy) by at most
/// `decidegrees` tenths of a degree. True when it now points that way exactly (it was within one
/// step and snapped).
[[nodiscard]] bool turn_direction(std::int32_t& x, std::int32_t& y, std::int64_t dx,
                                  std::int64_t dy, std::uint16_t decidegrees) noexcept {
    std::int32_t wx = 0;
    std::int32_t wy = 0;
    scale_heading(dx, dy, wx, wy);
    // Never turned: +Y, the way the presentation draws a hull that has not moved.
    const bool unset = x == 0 && y == 0;
    const std::int64_t hx = unset ? 0 : x;
    const std::int64_t hy = unset ? kHeadingScale : y;
    const std::int64_t cross = hx * wy - hy * wx;
    const std::int64_t dot = hx * wx + hy * wy;
    const Rotation step = rotation_of(decidegrees);
    // Within one step when tan(angle) <= tan(step) with the angle acute: |cross| * cos <= dot *
    // sin.
    if (dot > 0 && std::abs(cross) * step.cos <= dot * step.sin) {
        x = wx;
        y = wy;
        return true;
    }
    // Otherwise one full step toward it (the long way round is never taken: the sign of the cross
    // product picks the nearer side; exactly behind turns the same way every time).
    const std::int64_t s = cross >= 0 ? step.sin : -step.sin;
    const std::int64_t nx = (hx * step.cos - hy * s) >> kTrigBits;
    const std::int64_t ny = (hx * s + hy * step.cos) >> kTrigBits;
    scale_heading(nx, ny, x, y);
    return false;
}

/// Turns `unit`'s heading toward (dx, dy) by at most `decidegrees`. True when it now faces that
/// way, so it may move this tick.
[[nodiscard]] bool turn_toward(Unit& unit, std::int64_t dx, std::int64_t dy,
                               std::uint16_t decidegrees) noexcept {
    return turn_direction(unit.heading_x, unit.heading_y, dx, dy, decidegrees);
}

/// THE TRUCK'S NEXT PATIENT (G112): the nearest living, hurt unit of `truck`'s own side, other than
/// the truck, within `kServiceRepairSearchTiles` of the truck -- by squared distance, ties to the
/// lower id -- or null when nothing near is hurt. "Hurt" is the repair list's own test (below the
/// kind's full hit points), and a unit is measured from where it stands now. Units are in id order
/// and only a strictly nearer one replaces the best, so the lower id keeps a tie. Two trucks that
/// finish together choose alike and go on together: their mending adds. G166: a truck working by
/// its stance chooses by the same rule, within its radar and among those `wanted` accepts.
template <class Wanted>
const Unit* next_patient(const std::vector<Unit>& units, const Unit& truck, int reach_tiles,
                         Wanted wanted) noexcept {
    const std::int64_t reach = static_cast<std::int64_t>(reach_tiles) * Fixed::kOne;
    const Unit* best = nullptr;
    std::int64_t best_d = reach * reach;
    for (const Unit& other : units) {
        if (!other.alive || other.id == truck.id || other.side != truck.side
            || other.hp >= profile(other.kind).hp) {
            continue;
        }
        const std::int64_t d = dist2(truck.x, truck.y, other.x, other.y);
        if ((d < best_d || (d == best_d && best == nullptr)) && wanted(other)) {
            best = &other;
            best_d = d;
        }
    }
    return best;
}

[[nodiscard]] bool planted(const Unit& unit) noexcept;

/// G119: A FRIEND STANDING ON THE GOAL IS SHOVED OFF IT. Called from `steer` when a drive has come
/// to its end BESIDE a goal tile that the planner closed to it (`Route::ring_goal`): the tile is a
/// friend's body. The lowest-id standing friendly VEHICLE whose body covers the goal tile's centre
/// (`clearance`, as `friend_tiles` reads it) is moved one step aside, to the nearest tile that is
/// standable (`standable`: passable ground, no footprint), leaves the goal tile's centre outside
/// its own body, and has no other vehicle's body on it -- Chebyshev rings out from the goal tile,
/// rows in order in a ring (the spawn yard's search, `builder_spot`). Nothing else is shovable: a
/// foe is not a friend (it is attacked), a building is not a vehicle (it is planned round), a
/// wheeled recycler is a solid, a unit mid-deploy is a site, a mounted turret holds its ground, a
/// unit in the air has no tile to be moved on. With no tile to take it the shove is REFUSED, and
/// the trace says `shove refused` every beat it is asked again.
///
/// COST: on a beat of `kGoalShoveBeatTicks` only, and only for a unit already parked at a ring
/// goal: one pass over the units, and -- when a friend does cover the goal -- at most
/// (2 * `kGoalShoveRadiusTiles` + 1)^2 candidate tiles, each a pass over the units. No new state:
/// the friend's position is the whole of it (hashed already). Returns whether the goal's tile is
/// FREE now -- a friend was moved off it, or the one that closed it has gone of its own accord (the
/// route that ends beside it is stale either way) -- so the caller plans afresh.
bool clear_goal_of_friends(std::vector<Unit>& units, const WorldGround& ground, const Unit& unit,
                           Fixed goal_x, Fixed goal_y, PlanMeter& meter) noexcept {
    const std::uint64_t seed = ground.seed;
    if ((meter.tick + unit.id.value) % kGoalShoveBeatTicks != 0) {
        return false;
    }
    const TileXY goal = tile_of(goal_x, goal_y);
    if (ground.factor(goal.x, goal.y) == 0 || !standable(seed, units, goal.x, goal.y)) {
        return false; // the ground, a solid body or a building closes it, not a friend: a ring
                      // goal indeed, and no business of the shove's
    }
    const std::int64_t gx
        = (static_cast<std::int64_t>(goal.x) << Fixed::kShift) + (Fixed::kOne / 2);
    const std::int64_t gy
        = (static_cast<std::int64_t>(goal.y) << Fixed::kShift) + (Fixed::kOne / 2);
    Unit* blocker = nullptr;
    for (Unit& other : units) {
        if (!other.alive || other.id == unit.id || other.side != unit.side
            || other.deploy_ticks != 0 || !profile(other.kind).mobile
            || other.kind == UnitKind::Recycler || airborne(other) || planted(other)
            || !standing(other)) {
            continue;
        }
        const std::int64_t keep = clearance(unit.kind, other.kind);
        const std::int64_t ox = other.x.raw - gx;
        const std::int64_t oy = other.y.raw - gy;
        if ((ox * ox) + (oy * oy) < keep * keep) {
            blocker = &other;
            break;
        }
    }
    if (blocker == nullptr) {
        return true; // the friend that closed it has gone: the ring route is stale, plan afresh
    }
    // Free of every other body at the tile's centre, and leaving the goal's centre clear.
    const auto free_for = [&](int tx, int ty) {
        const std::int64_t cx
            = (static_cast<std::int64_t>(tx) << Fixed::kShift) + (Fixed::kOne / 2);
        const std::int64_t cy
            = (static_cast<std::int64_t>(ty) << Fixed::kShift) + (Fixed::kOne / 2);
        const std::int64_t away = clearance(unit.kind, blocker->kind);
        if (((cx - gx) * (cx - gx)) + ((cy - gy) * (cy - gy)) < away * away) {
            return false;
        }
        for (const Unit& other : units) {
            if (!other.alive || other.id == blocker->id || !profile(other.kind).mobile) {
                continue;
            }
            const std::int64_t body = clearance(blocker->kind, other.kind);
            const std::int64_t ox = cx - other.x.raw;
            const std::int64_t oy = cy - other.y.raw;
            if ((ox * ox) + (oy * oy) < body * body) {
                return false;
            }
        }
        return true;
    };
    for (int r = 1; r <= kGoalShoveRadiusTiles; ++r) {
        for (int ty = goal.y - r; ty <= goal.y + r; ++ty) {
            for (int tx = goal.x - r; tx <= goal.x + r; ++tx) {
                const bool on_ring
                    = ty == goal.y - r || ty == goal.y + r || tx == goal.x - r || tx == goal.x + r;
                if (!on_ring || !standable(seed, units, tx, ty) || !free_for(tx, ty)) {
                    continue;
                }
                blocker->x = Fixed::from_raw(static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(tx) << Fixed::kShift) + (Fixed::kOne / 2)));
                blocker->y = Fixed::from_raw(static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(ty) << Fixed::kShift) + (Fixed::kOne / 2)));
                blocker->vx = Fixed::zero();
                blocker->vy = Fixed::zero();
                blocker->roll_vx = Fixed::zero();
                blocker->roll_vy = Fixed::zero();
                blocker->still_ticks = 0;
                if (meter.refusals != nullptr) {
                    meter.refusals->goal_friend = blocker->id.value;
                    meter.refusals->goal_shove = GoalShove::Shoved;
                }
                return true;
            }
        }
    }
    if (meter.refusals != nullptr) {
        meter.refusals->goal_friend = blocker->id.value;
        meter.refusals->goal_shove = GoalShove::Refused;
    }
    return false;
}

/// G119: WHERE A FOLLOWER GOES TO KEEP OFF ITS LEADER'S GOAL. A leader whose order has it driving
/// to a spot (a scavenger on a pile `Fetch`, a `MoveTo`, a `GuardAt`, a `Deploy`) owns the disc
/// `kFollowKeepOffTiles` round that spot. A follower inside the disc is sent to the point
/// `kFollowBehindTiles` from the spot along the line from the spot to the LEADER -- behind the
/// leader, which is within the follow radius of it (the leader is at most a tile from a pile it is
/// collecting) -- or, when the leader is on the spot itself, straight out the way the follower
/// already lies from it. None when the follower is outside the disc (it follows as ever), when the
/// leader has no spot, and when the point is not ground a unit may stand on (a follower is never
/// sent where no route goes, which would end its order).
[[nodiscard]] std::optional<ScootSpot> keep_off_goal(const Unit& follower, const Unit& leader,
                                                     std::uint64_t seed) noexcept {
    switch (leader.stance) {
    case Stance::Fetch:
    case Stance::MoveTo:
    case Stance::GuardAt:
    case Stance::Deploy:
        break;
    default:
        return std::nullopt;
    }
    const std::int64_t disc = static_cast<std::int64_t>(kFollowKeepOffTiles) << Fixed::kShift;
    if (dist2(follower.x, follower.y, leader.guard_x, leader.guard_y) >= disc * disc) {
        return std::nullopt;
    }
    std::int64_t dx = static_cast<std::int64_t>(leader.x.raw) - leader.guard_x.raw;
    std::int64_t dy = static_cast<std::int64_t>(leader.y.raw) - leader.guard_y.raw;
    if (dx == 0 && dy == 0) {
        dx = static_cast<std::int64_t>(follower.x.raw) - leader.guard_x.raw;
        dy = static_cast<std::int64_t>(follower.y.raw) - leader.guard_y.raw;
    }
    if (dx == 0 && dy == 0) {
        dx = Fixed::kOne;
    }
    const std::int64_t len = isqrt((dx * dx) + (dy * dy));
    const std::int64_t out = static_cast<std::int64_t>(kFollowBehindTiles) << Fixed::kShift;
    const std::int64_t px = leader.guard_x.raw + (dx * out / len);
    const std::int64_t py = leader.guard_y.raw + (dy * out / len);
    if (px < 0 || py < 0 || px > kMaxPosRaw || py > kMaxPosRaw) {
        return std::nullopt;
    }
    const ScootSpot spot{Fixed::from_raw(static_cast<std::int32_t>(px)),
                         Fixed::from_raw(static_cast<std::int32_t>(py))};
    const TileXY tile = tile_of(spot.x, spot.y);
    if (!tile_passable(seed, tile.x, tile.y)) {
        return std::nullopt;
    }
    return spot;
}

/// G145: WHOSE MOVE ENDS AT ITS DESTINATION: a unit under a `MoveTo` ORDER. Not the helm's (the
/// player's heading, re-stated every frame), not a unit in the air (it ends its move once it has
/// landed), and not a posture's own walk (`PostureLeg::Approach`, `Return`, `Flee`), which the
/// posture ends itself and reads the stance of to do it.
[[nodiscard]] bool move_ends_here(const Unit& unit, bool helm) noexcept {
    return unit.stance == Stance::MoveTo && !helm && !airborne(unit)
           && unit.posture_leg != PostureLeg::Approach && unit.posture_leg != PostureLeg::Return
           && unit.posture_leg != PostureLeg::Flee;
}

/// G168: A WORKER HAS COME TO WHERE IT WAS SENT, and that is the spot he put it (`Unit::placed`).
/// Not one on a stance that means work (`works_by_stance`): the same order posted it there, and it
/// works from there.
void arrived_on_order(Unit& unit) noexcept {
    unit.placed = has_work(unit.kind) && !works_by_stance(unit);
}

/// G145: ARRIVAL IS FINAL. The move is over: Idle, no route, no goal, nothing planned again. Only
/// when it ended BESIDE its goal (`beside`: a crowd, a rim or a building kept it out of the arrival
/// radius) does the empty route say so -- `ring_goal`, with the goal and the tile it stands on --
/// so that the same order given again (`settled_beside`) is seen to be done already. A commander
/// that repeats its orders would otherwise buy a plan with every one of them.
void settle_move(Unit& unit, bool beside) noexcept {
    arrived_on_order(unit);
    unit.stance = Stance::Idle;
    unit.target = UnitId{};
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    unit.shove_ticks = 0;
    unit.detour = Detour{};
    unit.route = Route{};
    if (beside) {
        unit.route.ring_goal = true;
        unit.route.goal = tile_of(unit.guard_x, unit.guard_y);
        unit.route.from = tile_of(unit.x, unit.y);
    }
}

/// G145: this unit has already ended a move beside this very goal, and stands where it ended it.
[[nodiscard]] bool settled_beside(const Unit& unit) noexcept {
    return unit.route.ring_goal && !unit.route.has_goal
           && unit.route.goal == tile_of(unit.guard_x, unit.guard_y)
           && unit.route.from == tile_of(unit.x, unit.y);
}

/// G145: A CROWD'S DESTINATION IS A DISC. Three to six bodies fit inside the arrival radius; the
/// twentieth unit sent to the tile never will be. `unit`, on its way, has run into the friend
/// `ahead`: its move is over there when `ahead` has ended ITS move to the same tile and `unit`
/// stands within the disc the crowd fills -- the arrival radius squared, and one clearance squared
/// for every friend that settled there nearer the goal than `unit` is. So the first arrivals take
/// the middle, the disc grows as they do, and a queue does not stop where its head did (a line of n
/// is n clearances long, the disc's radius is only the root of n): it goes on round.
///
/// COST: asked on a tick it touches a standing friend, and only a friend settled on the same tile
/// buys the one pass over the units.
[[nodiscard]] bool crowd_is_there(std::span<const Unit> units, const Unit& unit,
                                  const Unit& ahead) noexcept {
    const TileXY goal = tile_of(unit.guard_x, unit.guard_y);
    const auto settled = [&](const Unit& other) {
        return other.alive && other.id != unit.id && other.side == unit.side
               && other.stance == Stance::Idle && profile(other.kind).mobile && standing(other)
               && tile_of(other.guard_x, other.guard_y) == goal;
    };
    if (!settled(ahead)) {
        return false;
    }
    const std::int64_t here = dist2(unit.x, unit.y, unit.guard_x, unit.guard_y);
    std::int64_t disc = std::int64_t{kArriveRadiusRaw} * kArriveRadiusRaw;
    for (const Unit& other : units) {
        if (settled(other) && dist2(other.x, other.y, unit.guard_x, unit.guard_y) < here) {
            const std::int64_t gap = clearance(unit.kind, other.kind);
            disc += gap * gap;
        }
    }
    return here < disc;
}

/// G154, THE HELM: the driven unit's velocity this tick. It BUILDS UP and it COASTS -- until this
/// slice a helm step was `max_speed` from its first tick and nothing on the tick it was let go.
///
/// THE HELM is steered by the player, not by the planner (G4). Its MoveTo is a point a few tiles
/// along the hull's heading, re-stated every frame: the heading IS the order. Planned, it was a
/// route that keeps clear of ground the slope throws a unit off, and beside a rim that route's
/// first waypoint is the centre of a tile behind the tank -- so the player, driving straight ahead
/// along a hill, was steered backwards. Steered straight, the hull goes where it points; the mover
/// still refuses a cliff and the slide still carries it (the ruling: the slope wins until you're
/// off it).
///
/// What the point says:
///   * past the arrival radius the helm is HELD: the speed gains `helm_gain_raw` a tick up to the
///     kind's `max_speed`, along the line to the point;
///   * inside it (or with no MoveTo at all: a Stop) the helm is LET GO: the speed loses the same
///     amount a tick, and the point only says which way the hull lies, so a coasting vehicle still
///     goes where its hull points. The hull's own position says nothing: it coasts as it was going.
///   * held against the way it is going (S at speed), it brakes, `kHelmBrakeFactor` times as fast
///     as a coast, and only from rest sets off the other way. The speed never changes sign at once.
/// A TURN-LIMITED machine (the walker) goes the way it faces: held, it comes round to the point by
/// its turn rate and gathers speed once it faces it, and coasts along its heading meanwhile.
void helm_steer(Unit& unit, const UnitProfile& prof) noexcept {
    std::int64_t dx = 0;
    std::int64_t dy = 0;
    bool held = false;
    if (unit.stance == Stance::MoveTo) {
        dx = static_cast<std::int64_t>(unit.guard_x.raw) - unit.x.raw;
        dy = static_cast<std::int64_t>(unit.guard_y.raw) - unit.y.raw;
        held = (dx * dx) + (dy * dy) >= std::int64_t{kArriveRadiusRaw} * kArriveRadiusRaw;
        unit.route.stall_ticks = 0;
        if (held) {
            unit.route = Route{}; // nothing planned is followed, so nothing planned is kept
        }
    }
    const std::int64_t gain = helm_gain_raw(unit.kind);
    std::int64_t speed = unit.way.speed.raw;
    if (prof.turn_decidegrees != 0) {
        if (held && !turn_toward(unit, dx, dy, prof.turn_decidegrees)) {
            held = false; // still coming round: no engine yet
        }
        if (!held && (unit.heading_x != 0 || unit.heading_y != 0)) {
            dx = unit.heading_x;
            dy = unit.heading_y;
        }
    }
    if (dx == 0 && dy == 0) {
        dx = unit.way.dir_x;
        dy = unit.way.dir_y;
    }
    const bool against = speed != 0 && (dx * unit.way.dir_x) + (dy * unit.way.dir_y) < 0;
    if (!held) {
        speed = std::max<std::int64_t>(speed - gain, 0);
    } else if (against) {
        speed = std::max<std::int64_t>(speed - (gain * kHelmBrakeFactor), 0);
    } else {
        speed = std::min<std::int64_t>(speed + gain, prof.max_speed.raw);
    }
    set_way(unit, speed, against ? -dx : dx, against ? -dy : dy);
    const std::int64_t length = isqrt((dx * dx) + (dy * dy));
    if (speed == 0 || length == 0) {
        return;
    }
    const std::int64_t ahead = against ? -speed : speed;
    unit.vx = Fixed::from_raw(static_cast<std::int32_t>(dx * ahead / length));
    unit.vy = Fixed::from_raw(static_cast<std::int32_t>(dy * ahead / length));
}

/// G154: a detour the driven unit is on, at the speed it has NOW. `plan_step` remembers an escape
/// as a step at the speed the unit had when it began, which for the helm may be a crawl.
[[nodiscard]] Detour detour_at(const Detour& from, std::int64_t speed) noexcept {
    const auto sign = [](std::int64_t v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
    const std::int64_t size
        = from.dx != 0 && from.dy != 0 ? speed * kDiagonalNumerator / kDiagonalDenominator : speed;
    return Detour{sign(from.dx) * size, sign(from.dy) * size, from.ticks_left};
}

void steer(std::vector<Unit>& units, Unit& unit, const UnitProfile& prof, const WorldGround& ground,
           PlanMeter& meter, bool helm) noexcept {
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    // The helm is a MoveTo, or no order at all (a Stop). A driven unit given any other errand is
    // driven by the mover, and plans, as every unit is.
    if (helm && (unit.stance == Stance::MoveTo || unit.stance == Stance::Idle)) {
        helm_steer(unit, prof);
        return;
    }
    unit.way = HelmWay{}; // nobody's helm: the mover drives it, at its speed from the first tick
    Fixed goal_x = unit.guard_x;
    Fixed goal_y = unit.guard_y;
    std::int64_t stop_radius = kArriveRadiusRaw;
    switch (unit.stance) {
    case Stance::MoveTo:
    case Stance::GuardAt:
    case Stance::Patrol:
    // A scavenger on a trip to a pile of litter (`scavenge_step`) drives at the pile's spot, which
    // it wrote into guard_x/y.
    case Stance::Fetch:
    // A deploy drives to its site's centre, which the order wrote into guard_x/guard_y.
    case Stance::Deploy:
        // G144: a turret whose drive failed stands until its next plan (`turret_deploy_step`); one
        // moved on to a free tile drives right on to it.
        if (deploying_turret(unit)) {
            if (unit.patience.wait != 0) {
                return;
            }
            stop_radius = deploy_arrive_raw(units, unit);
        }
        break;
    // A recycle drives at its recycler, whose CURRENT position `recycle_step` writes into
    // guard_x/y.
    case Stance::Recycle:
    // A defend drives at its enemy's CURRENT position, which `turret_deploy_step` writes into
    // guard_x/y every tick; an undeploy has nowhere to go, and a turret in it never steers.
    case Stance::Defend:
    case Stance::Undeploy:
    // A Constructor on its way to the site it raised: `build_step` wrote the site's centre into
    // guard_x/y and stops it a tile short of the footprint, so this only ever steers it there.
    case Stance::Build:
        break;
    case Stance::Attack: {
        const Unit* target = find_const(units, unit.target);
        if (target == nullptr || !target->alive) {
            unit.stance = Stance::Idle;
            unit.target = UnitId{};
            return;
        }
        if (unit.kind == UnitKind::Turret) {
            return; // shoots the named target in place (see step 4); an attack never moves a turret
        }
        goal_x = target->x;
        goal_y = target->y;
        if (prof.weapon_range.raw > 0) {
            stop_radius = prof.weapon_range.raw;
        }
        // Shoot and scoot: while it reloads, with the target still in range, the bike drives to
        // the spot its last shot chose (`guard_x/y`) instead of standing where it fired. Out of
        // range, or loaded, it is the plain engagement above: close until in range, hold, fire.
        const std::int64_t reach = prof.weapon_range.raw;
        if (scoots(unit.kind) && unit.cooldown > 0
            && dist2(unit.x, unit.y, target->x, target->y) <= reach * reach) {
            goal_x = unit.guard_x;
            goal_y = unit.guard_y;
            stop_radius = kArriveRadiusRaw;
        }
        // An attacker in range with no line to the target (a hill between) would stand there for
        // ever: it goes to the nearest tile that has one. Loaded or not, it keeps the target.
        // G107: a FRIEND in the lane is the same "no line" -- the gun would hold fire behind it
        // for ever -- and `has_open_lane_from` is asked here and in `firing_spot`, so the spot it
        // picks is clear of both.
        if (dist2(unit.x, unit.y, target->x, target->y) < reach * reach
            && !has_open_lane_from(unit, unit.x, unit.y, *target, units, ground.seed)) {
            if (const std::optional<ScootSpot> spot
                = firing_spot(ground.seed, units, unit, *target)) {
                goal_x = spot->x;
                goal_y = spot->y;
                // Not the arrival radius: the nearest tile with a line can be inside it, and a
                // unit "arrived" there would stand in the hill's shadow. Having a line ends this.
                stop_radius = 0;
            }
        }
        break;
    }
    case Stance::Follow: {
        // Shadow the target's CURRENT position: close to the radius, hold inside it. Unlike an
        // attack there is no weapon range here and nothing else is ever chased -- the gun fires
        // from step 4 at whatever is in range, wherever the follower happens to be.
        const Unit* target = find_const(units, unit.target);
        if (target == nullptr || !target->alive) {
            unit.stance = Stance::Idle; // moot: defend in place
            unit.target = UnitId{};
            return;
        }
        goal_x = target->x;
        goal_y = target->y;
        stop_radius = static_cast<std::int64_t>(kFollowRadiusTiles) << Fixed::kShift;
        // G119: a leader on its way to a spot, or working one, is not followed onto it.
        if (const std::optional<ScootSpot> behind = keep_off_goal(unit, *target, ground.seed)) {
            goal_x = behind->x;
            goal_y = behind->y;
            stop_radius = kArriveRadiusRaw;
        }
        break;
    }
    case Stance::Repair: {
        // Close on the patient's CURRENT position to the approach radius and hold; the mending is
        // `service_repair_step`'s. A patient that is whole or gone ends the errand.
        const Unit* target = find_const(units, unit.target);
        if (target == nullptr || !target->alive || target->hp >= profile(target->kind).hp) {
            // THE TRUCK KEEPS WORKING (G112): the errand he gave is over, so the truck chooses the
            // next hurt friend near it; only when there is none does it idle. G166: an errand of
            // its stance's (`work_step`) ends here instead, and the stance chooses the next. G168:
            // and one on `stand` finds no work by itself: the one he named was all of it.
            target = unit.posture_leg == PostureLeg::Approach || unit.posture == Posture::Stand
                         ? nullptr
                         : next_patient(units, unit, kServiceRepairSearchTiles,
                                        [](const Unit&) { return true; });
            if (target == nullptr) {
                unit.stance = Stance::Idle;
                unit.target = UnitId{};
                return;
            }
            unit.target = target->id;
            unit.route.age = kRouteAgeFresh; // a new goal re-plans at once
        }
        goal_x = target->x;
        goal_y = target->y;
        stop_radius = static_cast<std::int64_t>(kServiceRepairApproachTiles) << Fixed::kShift;
        break;
    }
    case Stance::Idle:
    case Stance::Dead:
        return;
    }

    const std::int64_t d2 = dist2(unit.x, unit.y, goal_x, goal_y);
    if (d2 < stop_radius * stop_radius) {
        unit.route.stall_ticks = 0; // arrived is not stalled
        if (unit.stance == Stance::Patrol) {
            std::swap(unit.guard_x, unit.patrol_x);
            std::swap(unit.guard_y, unit.patrol_y);
        }
        if (unit.stance == Stance::GuardAt) {
            arrived_on_order(unit); // G168
        }
        if (move_ends_here(unit, helm)) {
            settle_move(unit, false); // G145: there, so the order is over
        }
        return;
    }
    if (move_ends_here(unit, helm) && settled_beside(unit)) {
        settle_move(unit, true); // G145: the order it has already carried out, given again
        return;
    }
    // The route, if there is one: aim at the current waypoint (a tile center) and pop it on
    // arrival; the goal itself is only steered at once the waypoints are spent.
    // A unit in the air plans nothing and follows nothing: a JUMP is a hop along the line it
    // began on (`orders::Jump` dropped its route), so it steers straight at the goal and lands
    // where the arc takes it. (A FALL is never steered at all: `glide`.)
    const bool hopping = airborne(unit);
    const std::int32_t closest_before = unit.route.closest_raw;
    bool reached_waypoint = false;
    if (!hopping) {
        // G144: a plan that found no way is not made again while the spot is sealed off: that is a
        // search of the whole map for the same answer.
        if (deploying_turret(unit) && unit.patience.retries != 0 && unit.route.age == kRouteAgeFresh
            && unit.route.count == 0 && unit.route.failure == RouteFailure::NoRoute
            && sealed_off(ground, tile_of(goal_x, goal_y), tile_of(unit.x, unit.y),
                          kDetourBudgetBuilding)) {
            deploy_drive_failed(unit, meter.tick, meter.deploy_notes);
            return;
        }
        update_route(unit, goal_x, goal_y, ground, meter);
        // A DEPLOY on ground the slope will not let it hold is refused by name: the turret would
        // stand on the rim and be thrown off before the gun came up.
        if (unit.stance == Stance::Deploy && unit.route.hold_goal) {
            unit.route.failure = RouteFailure::NoRoute;
        }
        if (unit.route.failure != RouteFailure::None
            || route_stalled(unit.route, unit.x.raw, unit.y.raw)) {
            if (deploying_turret(unit)) { // G144: not over: it waits, and tries again
                if (unit.route.hold_goal) {
                    deploy_ground_gone(unit, UnitId{}, true, meter.tick, meter.deploy_notes);
                } else {
                    deploy_drive_failed(unit, meter.tick, meter.deploy_notes);
                }
                return;
            }
            if (meter.refusals != nullptr) { // G185: and by whom
                meter.refusals->gave_up = true;
                meter.refusals->blocker = blocker_of(ground, unit).value;
            }
            refuse_order(unit); // no route, or no headway: say so, and stop pushing
            return;
        }
    }
    Fixed aim_x = goal_x;
    Fixed aim_y = goal_y;
    // Going to a fixed spot, a route that ends beside a goal no tile can enter ends the drive.
    const bool fixed_spot = unit.stance == Stance::MoveTo || unit.stance == Stance::GuardAt
                            || unit.stance == Stance::Fetch;
    const bool ends_beside = unit.route.hold_goal || (unit.route.ring_goal && fixed_spot);
    if (!hopping && ends_beside && !unit.route.following() && !unit.route.partial) {
        unit.route.stall_ticks = 0;
        // G119: ... unless the tile it was to take is a FRIEND'S body: that friend is shoved off it
        // and the route is planned afresh to the goal itself. ONLY a `Fetch` needs the tile (the
        // pile is taken from its own tile): a Go To is done within the arrival radius, and ten
        // units sent to one tile end round it, each beside the one before (G117) -- shoving the
        // arrived ones off it would have the group trade the spot for ever.
        if (unit.stance == Stance::Fetch && unit.route.ring_goal && !unit.route.hold_goal
            && clear_goal_of_friends(units, ground, unit, goal_x, goal_y, meter)) {
            unit.route = Route{};
        }
        if (unit.stance == Stance::GuardAt) {
            arrived_on_order(unit); // G168: as near to the spot as it can stand
        }
        if (move_ends_here(unit, helm)) {
            settle_move(unit, true); // G145: ... and for a move that is the end of the order
        }
        return; // it has come as near as ground it can hold allows: the rim itself is not for it
    }
    while (!hopping && unit.route.following()) {
        const TileXY wp = unit.route.points.at(unit.route.next);
        // G113: but only when it IS the goal's tile. A RING goal (a site, a building: a tile no
        // unit may enter) ends the route on a tile BESIDE it, and that tile is driven to like any
        // waypoint -- popped unreached, the unit steered at the goal from wherever the one before
        // had left it, through whatever stood between (his builder, 54 minutes, against a plant).
        if (!unit.route.partial && !ends_beside && !unit.route.ring_goal
            && unit.route.next + 1 == unit.route.count) {
            // The last waypoint is the goal's own tile: the live goal (which may have moved, or
            // sit off the tile center) is a better thing to steer at, so the route ends here.
            unit.route.from = wp;
            ++unit.route.next;
            break;
        }
        aim_x = tile_center(wp.x);
        aim_y = tile_center(wp.y);
        if (dist2(unit.x, unit.y, aim_x, aim_y) >= kWaypointArriveRaw * kWaypointArriveRaw) {
            break;
        }
        unit.route.from = wp;
        ++unit.route.next;
        reached_waypoint = true;
        aim_x = goal_x;
        aim_y = goal_y;
    }
    // G142: A BUILDER THAT CANNOT REACH ITS SITE GIVES UP AND SAYS SO. The count is its own (the
    // stall circle is re-anchored by every lurch): a tile nearer than ever, or a waypoint reached,
    // is progress; the replans (`move`) spent and none for `kBuildStallTicks`, the order ends.
    if (!hopping && unit.stance == Stance::Build) {
        const bool nearer = closest_before != 0 && unit.route.closest_raw != closest_before;
        build_tick(unit.route, nearer, reached_waypoint);
        if (build_gives_up(unit.route)) {
            if (meter.build_notes != nullptr && *meter.build_notes) {
                BuildNote note{};
                note.tick = meter.tick;
                note.unit = unit.id;
                note.site = unit.target;
                const TileXY at = tile_of(goal_x, goal_y);
                note.site_x = at.x;
                note.site_y = at.y;
                note.blocked_known = unit.route.blocked_known;
                note.blocked_x = unit.route.blocked_x;
                note.blocked_y = unit.route.blocked_y;
                note.replans = unit.route.build_replans;
                note.no_progress = unit.route.no_progress_ticks;
                (*meter.build_notes)(note);
            }
            refuse_order(unit); // the SITE stays: it is his to cancel
            return;
        }
    }
    const std::int64_t dist = isqrt(dist2(unit.x, unit.y, aim_x, aim_y));
    if (dist == 0) {
        return;
    }
    const std::int64_t dx = static_cast<std::int64_t>(aim_x.raw) - unit.x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(aim_y.raw) - unit.y.raw;
    if (prof.turn_decidegrees != 0 && !turn_toward(unit, dx, dy, prof.turn_decidegrees)) {
        return; // still coming round: it stands (the velocity is zero from the top of `steer`)
    }
    const std::int64_t speed = prof.max_speed.raw;
    std::int64_t vx = dx;
    std::int64_t vy = dy;
    if (dist > speed) {
        vx = dx * speed / dist;
        vy = dy * speed / dist;
    }
    unit.vx = Fixed::from_raw(static_cast<std::int32_t>(vx));
    unit.vy = Fixed::from_raw(static_cast<std::int32_t>(vy));
}

// The unmount gate. A turret that wants to move (steer gave it a velocity) but is mounted first
// spends kUnmountTicks unmounting: no movement, no fire (still_ticks is 0 for the duration, so it
// is not mounted). A turret that stops wanting to move mid-way abandons the unmount and mounts
// again after a fresh kMountTicks of stillness -- the progress is not kept. Returns whether the
// turret may move this tick.
[[nodiscard]] bool turret_may_move(Unit& unit) noexcept {
    if (unit.vx.raw == 0 && unit.vy.raw == 0) {
        if (unit.unmount_ticks != 0) {
            unit.unmount_ticks = 0;
            unit.still_ticks = 1; // this tick was still too: the pre-step skipped its count
        }
        return true; // nothing to move anyway
    }
    if (unit.unmount_ticks == 0 && unit.still_ticks < kMountTicks) {
        return true; // already unmounted: crawls
    }
    if (unit.unmount_ticks == 0) {
        unit.still_ticks = 0; // the gun comes off its mount now
    }
    unit.unmount_ticks = static_cast<std::uint16_t>(unit.unmount_ticks + 1);
    if (unit.unmount_ticks >= kUnmountTicks) {
        unit.unmount_ticks = 0; // unmounted (still_ticks is 0): it crawls from the next tick
    }
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
    return false;
}

/// Whose vehicle `vehicle_in_the_way` is asked about: any side, the mover's own (a FRIEND, which
/// the mover steps aside for, G13), or the other side's (a FOE, which it still shoves).
enum class Whose : std::uint8_t { Any, Friend, Foe };

/// The vehicle a step would run into, or null: the first living MOBILE unit (by id) that the step
/// brings inside `clearance(unit.kind, other.kind)` (G117: the two radii together) of `unit` AND
/// closer than it was, so two vehicles already overlapping can always drive apart. A building is
/// not a vehicle -- the ground already refuses it -- and a unit in the middle of deploying is a
/// site, not a body: it is not moved. `whose` narrows the question to friends or to foes.
[[nodiscard]] Unit* vehicle_in_the_way(std::vector<Unit>& units, const Unit& unit, std::int64_t dx,
                                       std::int64_t dy, Whose whose = Whose::Any) noexcept {
    // G26: a WHEELED RECYCLER is a solid in the ground (`has_solid_body`), so it is not a vehicle
    // anyone runs into -- the ground refuses it first, and nothing shoves it. When it is the one
    // MOVING, what it runs into is met at the edge of its body, not three quarters of a tile from
    // its centre, so it does not drive its body over a vehicle.
    for (Unit& other : units) {
        if (!other.alive || other.id == unit.id || other.deploy_ticks != 0
            || !profile(other.kind).mobile || other.kind == UnitKind::Recycler) {
            continue;
        }
        // G117: the recycler's body is still met at its own edge plus the old whole-tank
        // clearance (not changed); every other pair keeps the sum of the two kinds' radii.
        const std::int64_t radius
            = unit.kind == UnitKind::Recycler
                  ? (static_cast<std::int64_t>(kRecyclerBodyRadiusTiles) * Fixed::kOne)
                        + kBodyRadiusRaw
                  : clearance(unit.kind, other.kind);
        if ((whose == Whose::Friend && other.side != unit.side)
            || (whose == Whose::Foe && other.side == unit.side)) {
            continue;
        }
        const std::int64_t ox = other.x.raw - unit.x.raw;
        const std::int64_t oy = other.y.raw - unit.y.raw;
        const std::int64_t before = (ox * ox) + (oy * oy);
        const std::int64_t after = ((ox - dx) * (ox - dx)) + ((oy - dy) * (oy - dy));
        if (after < radius * radius && after < before) {
            return &other;
        }
    }
    return nullptr;
}

/// Whether a vehicle may be carried to (x, y): on the map and onto ground it can enter.
[[nodiscard]] bool can_stand(const WorldGround& ground, std::int64_t x, std::int64_t y) noexcept {
    if (x < 0 || y < 0 || x > kMaxPosRaw || y > kMaxPosRaw) {
        return false;
    }
    const Fixed fx = Fixed::from_raw(static_cast<std::int32_t>(x));
    const Fixed fy = Fixed::from_raw(static_cast<std::int32_t>(y));
    return ground.factor(fx.floor_int(), fy.floor_int()) != 0;
}

/// THE SHOVE. `step` is where `unit` is about to go. If that runs it into a vehicle `whose` names,
/// the unit goes at `kShoveSpeedNumerator/kShoveSpeedDenominator` of the step and the vehicle is
/// carried the same distance, with half as much again to the side it already lies on so a head-on
/// pair slides past instead of cancelling out. WHO IS SHOVED (G13): a FOE, always (`Whose::Foe`,
/// the ordinary call); a FRIEND only as the LAST answer (`Whose::Any`, from `move`), when the mover
/// has no way round it -- route first, push last. Never a wall, three ways over:
///   * a vehicle that cannot be carried (the map's edge, a crater, a building) is simply driven
///     through, at the same reduced speed;
///   * a unit that has shoved for `kShoveYieldTicks` in a row stops colliding (with what it is
///     shoving) until it has been clear of it for one tick;
///   * nothing is ever refused, so the step always lands.
/// `step` is rewritten to the step to take. Only the pusher moves a vehicle -- a shoved vehicle
/// does not shove in turn, so a convoy is not a chain reaction.
void shove_step(std::vector<Unit>& units, const WorldGround& ground, Unit& unit, Step& step,
                Whose whose = Whose::Foe) noexcept {
    Unit* other = vehicle_in_the_way(units, unit, step.dx, step.dy, whose);
    if (other == nullptr) {
        unit.shove_ticks = 0;
        return;
    }
    if (unit.shove_ticks >= kShoveYieldTicks) {
        return; // yielding: through, at full speed, until clear
    }
    ++unit.shove_ticks;
    step.dx = step.dx * kShoveSpeedNumerator / kShoveSpeedDenominator;
    step.dy = step.dy * kShoveSpeedNumerator / kShoveSpeedDenominator;
    if (!can_stand(ground, unit.x.raw + step.dx, unit.y.raw + step.dy)) {
        step = Step{}; // the thinner step is not enterable; stand this tick, the next differs
        return;
    }
    // Which side the vehicle lies on, from the cross product of the step and the offset to it;
    // dead ahead (zero) is settled by id, which both vehicles agree on.
    const std::int64_t cross
        = (step.dx * (other->y.raw - unit.y.raw)) - (step.dy * (other->x.raw - unit.x.raw));
    const std::int64_t side = cross > 0 ? 1 : (cross < 0 ? -1 : (unit.id < other->id ? 1 : -1));
    const std::int64_t lx = -step.dy * side / 2;
    const std::int64_t ly = step.dx * side / 2;
    const std::array<Step, 3> carry{Step{step.dx + lx, step.dy + ly}, step, Step{lx, ly}};
    // Where the CARRIED vehicle may go is asked at ITS height and ITS body (G16), not the
    // pusher's: a bike pushing a tank must not carry the tank under a slab only the bike clears.
    WorldGround carried = ground;
    carried.lift = other->lift;
    carried.body = body_height_of(other->kind);
    carried.floor = span_floor_of(other->kind);
    carried.asker = Asker{true, other->id, other->x, other->y};
    for (const Step& c : carry) {
        if (can_stand(carried, other->x.raw + c.dx, other->y.raw + c.dy)) {
            other->x = Fixed::from_raw(static_cast<std::int32_t>(other->x.raw + c.dx));
            other->y = Fixed::from_raw(static_cast<std::int32_t>(other->y.raw + c.dy));
            other->still_ticks = 0; // carried: a turret is unmounted
            return;
        }
    }
}

/// A FRIEND IN THE WAY JOINS TERRAIN AND BUILDINGS IN THE LIST OF THINGS A ROUTE IS PLANNED AROUND
/// (G13, "the mover would step aside"). Every plan a unit drives on already goes round the friends
/// standing near it when it is made (`plan_drive`); this is the plan made AGAIN when the unit's
/// step runs into `in_the_way`, a STANDING friend (a moving one will be gone; the step aside is
/// enough for it) -- the friend may have stopped there since, or stood beyond `kFriendPlanTiles`
/// when the route was laid. The unit plans to its route's goal over `AroundFriends`
/// (`friend_tiles`: that friend, and every other standing friend within `kFriendPlanTiles`),
/// searching tier by tier up to the top of `kDetourTiers` (`plan_round_friends`, the way out
/// included), and follows the route it finds. No sooner than `kReplanMinTicks` after its last plan,
/// so a unit pressed against a friend does not plan every tick. The plan keeps the route's stall
/// count, so a unit that keeps re-planning in one place is still seen to be making no headway.
///
/// THE VERDICT (`Route::no_way_round`, G13's fallback): a plan that finds a way round clears it; a
/// plan that finds NO way round and no way out sets it, keeps the route, and from then on the unit
/// SHOVES the friend (`move`) -- his ruling, "If there is no way around, pushing is completely
/// acceptable". So a friend is shoved only once the planner has said there is no way round it,
/// never while one exists. A unit with no route (the helm, a unit in the air) plans nothing: its
/// way round is the step aside alone (`move`).
void plan_around_friends(const WorldGround& ground, Unit& unit, const Unit& in_the_way,
                         PlanMeter& meter) noexcept {
    Route& route = unit.route;
    if (!route.has_goal || airborne(unit) || route.age < kReplanMinTicks || !standing(in_the_way)) {
        return;
    }
    const std::vector<TileXY> friends = friend_tiles(ground.units, unit, &in_the_way);
    route.age = 0; // tried now, whatever it finds: the next try is kReplanMinTicks away
    if (friends.empty()) {
        // The friend's body covers only the unit's own tile: no tile grid goes round that.
        route.no_way_round = true;
        return;
    }
    ++meter.plans;
    Route around = route;
    if (!plan_round_friends(ground, unit, friends, route.goal, around, meter.detours)) {
        route.no_way_round = true; // no way round, and no way out: keep the route, and push
        return;
    }
    around.no_way_round = false;
    if (around.turned_back < kTurnedBackLimit) {
        ++around.turned_back; // G185: `update_route` reads it, and `note_progress` clears it
    }
    around.anchor_x = route.anchor_x;
    around.anchor_y = route.anchor_y;
    around.stall_ticks = route.stall_ticks;
    around.strays = route.strays;
    route = around;
}

/// THE STEP ASIDE (G13): `want` would run `unit` into the friend `other`, so it goes ROUND it
/// instead -- the same length of step, along the tangent of the friend's body, on the side `want`
/// already leans to. A step along the tangent takes the unit no closer, so it is never "in the
/// way" (`vehicle_in_the_way`), and the unit steered at a goal behind the friend circles it and
/// leaves it behind. Dead ahead (no lean either way) both of a head-on pair turn the same hand --
/// the offset's left, each from its own side -- so they part rather than mirror each other.
[[nodiscard]] Step step_aside(const Unit& unit, const Unit& other, Step want) noexcept {
    const std::int64_t ox = static_cast<std::int64_t>(other.x.raw) - unit.x.raw;
    const std::int64_t oy = static_cast<std::int64_t>(other.y.raw) - unit.y.raw;
    const std::int64_t gap = isqrt((ox * ox) + (oy * oy));
    const std::int64_t length = isqrt((want.dx * want.dx) + (want.dy * want.dy));
    if (gap == 0 || length == 0) {
        return Step{}; // on top of it, or not moving: no tangent to take
    }
    const std::int64_t px = -oy; // the offset's left
    const std::int64_t py = ox;
    const std::int64_t lean = (want.dx * px) + (want.dy * py);
    const std::int64_t hand = lean < 0 ? -1 : 1;
    return Step{hand * px * length / gap, hand * py * length / gap};
}

/// G142: TRY ANOTHER ROUTE FIRST. A builder whose mover was refused the WANTED step onto
/// impassable ground (the trace's `want:impassable@x,y`) is pushing at a tile its route says it may
/// cross -- a stale route, or one the planner and the mover disagree on. After `kBuildPushTicks`
/// such refusals the route is invalidated and planned again, here and now, by the same planner
/// `update_route` asks (`plan_drive`), with the tile it pushed at shunned so that the new plan goes
/// round it. It is done HERE and not in `steer` because only the mover knows the ground said no:
/// `steer` has already chosen the velocity, and the route it chose it from was a good one as far as
/// the planner could tell. At most `kBuildReplans` per order; the end of the order is `steer`'s.
void build_pushed(const WorldGround& ground, Unit& unit, const StepRefusals& refused,
                  PlanMeter& meter) noexcept {
    if (refused.count == 0 || !unit.route.has_goal || airborne(unit)) {
        return;
    }
    const StepRefusal& first = refused.list.at(0);
    if (first.why != Refusal::Impassable || first.stage != StepStage::Wanted || first.tile_x < 0
        || first.tile_y < 0 || first.tile_x >= kMapTiles || first.tile_y >= kMapTiles) {
        return;
    }
    const TileXY tile{static_cast<std::uint8_t>(first.tile_x),
                      static_cast<std::uint8_t>(first.tile_y)};
    if (!build_push_wants_replan(unit.route, tile)) {
        return;
    }
    const TileXY goal = tile_of(unit.guard_x, unit.guard_y);
    if (!(tile == tile_of(unit.x, unit.y)) && !(tile == goal)) {
        unit.shuns.add(tile, meter.tick);
    }
    ++meter.plans;
    plan_drive(ground, unit, goal, unit.route, meter.detours, meter.tick);
}

// Moves a unit by the step `plan_step` chose: straight on where it can, along a rim where it must,
// and around an obstacle it cannot pass. The choice itself lives in sim/steering.hpp, which is the
// seam a planned route will plug into.
//
// THE MOVER STEPS ASIDE (G13, Harri: "I think the mover would step aside"): the unit that is MOVING
// yields to the one in its way when that one is a FRIEND. The order of answers is ROUTE FIRST, PUSH
// LAST (his ruling, 2026-11-25: "If there is no way around, pushing is completely acceptable"):
//   1. it plans round the friend (`plan_around_friends`) -- a friend joins terrain and buildings in
//      the list a route goes round -- and, this tick, steps round it (`step_aside`);
//   2. if that step aside runs into the ground or another friend while a way round EXISTS (or has
//      not yet been asked for), it WAITS this tick (stands, no velocity): the route takes it round;
//   3. once the planner has said there is NO way round (`Route::no_way_round`), or for a unit with
//      no route (the helm, a unit in the air) whose step aside is refused, it SHOVES the friend
//      (`shove_step`, `Whose::Any`), with every rule the shove has: two thirds of its step, and
//      through after `kShoveYieldTicks`.
// THE ROUTE-AROUND IS THE COURTESY; THE SHOVE IS THE GUARANTEE. A friend in a corridor cannot leave
// two units each waiting for the other, because the one that cannot route round pushes, and a push
// always makes headway. A FOE in the way is shoved, as it always was.
void move(std::vector<Unit>& units, const WorldGround& ground, const UnitProfile& prof, Unit& unit,
          PlanMeter& meter, bool helm) noexcept {
    if (unit.vx.raw == 0 && unit.vy.raw == 0) {
        return;
    }
    StepRequest request;
    request.x = unit.x;
    request.y = unit.y;
    request.want_dx = unit.vx.raw;
    request.want_dy = unit.vy.raw;
    request.speed = prof.max_speed.raw;
    request.detour = unit.detour;
    if (unit.way.speed.raw != 0) { // G154: the helm's: it goes round a thing at the speed it has
        request.speed = unit.way.speed.raw;
        request.detour = detour_at(unit.detour, request.speed);
    }

    const auto wait = [&unit] {
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        unit.shove_ticks = 0;
    };
    // A builder's refusals are read whether or not it is traced (`build_pushed`).
    StepRefusals pushed;
    StepRefusals* const record
        = unit.stance == Stance::Build && meter.refusals == nullptr ? &pushed : meter.refusals;
    StepPlan plan = plan_step(request, ground, record);
    if (unit.stance == Stance::Build && record != nullptr) {
        build_pushed(ground, unit, *record, meter);
    }
    if (!plan.moved) {
        unit.detour = plan.detour;
        unit.vx = Fixed::zero();
        unit.vy = Fixed::zero();
        return;
    }
    // The friend is asked about the step the ground actually gives (scaled by the terrain, bent
    // round a rim), not the one wanted: beside a body, a shorter step can come nearer where the
    // longer one would end further off.
    Whose shoved = Whose::Foe;
    if (const Unit* ahead
        = vehicle_in_the_way(units, unit, plan.step.dx, plan.step.dy, Whose::Friend);
        ahead != nullptr) {
        if (move_ends_here(unit, helm) && crowd_is_there(units, unit, *ahead)) {
            settle_move(unit, true); // G145: at the edge of the crowd sent where it was sent
            return;
        }
        const bool pushes = unit.route.hemmed == Hemmed::Pushes; // G185: no way round: it knows
        if (pushes) {
            unit.route.push_clear = kPushClearTicks;
        } else {
            plan_around_friends(ground, unit, *ahead, meter);
        }
        if (meter.refusals != nullptr) {
            meter.refusals->friend_id = ahead->id.value;
        }
        const auto way = [&meter](FriendWay chosen) {
            if (meter.refusals != nullptr) {
                meter.refusals->friend_way = chosen;
            }
        };
        const bool routed = unit.route.has_goal && !airborne(unit);
        if (pushes || (routed && unit.route.no_way_round)) {
            shoved = Whose::Any; // 3: the planner found no way round -- push, the guarantee
            way(FriendWay::Shoved);
        } else {
            const Step aside = step_aside(unit, *ahead, Step{unit.vx.raw, unit.vy.raw});
            StepPlan round = plan;
            if (aside.dx != 0 || aside.dy != 0) {
                request.want_dx = aside.dx;
                request.want_dy = aside.dy;
                round = plan_step(request, ground);
            }
            const bool refused
                = (aside.dx == 0 && aside.dy == 0) || !round.moved
                  || vehicle_in_the_way(units, unit, round.step.dx, round.step.dy, Whose::Friend)
                         != nullptr;
            if (!refused) {
                plan = round; // 1: round it
                way(FriendWay::Round);
            } else if (routed) {
                way(FriendWay::Waited);
                wait(); // 2: a way round exists, or is not yet asked for: the route takes it round
                return;
            } else {
                shoved = Whose::Any; // 3: no route to go round by, and no step round: push
                way(FriendWay::Shoved);
            }
        }
    } else {
        // Clear of every friend: the verdict was about THAT contact. The next friend met is asked
        // about afresh, so a "no way round" never licenses shoving a friend it was not about.
        unit.route.no_way_round = false;
        if (unit.route.hemmed == Hemmed::Pushes && unit.route.push_clear != 0) {
            --unit.route.push_clear;
        }
    }
    unit.detour = plan.detour;
    Step step = plan.step;
    shove_step(units, ground, unit, step, shoved);
    unit.x = Fixed::from_raw(
        static_cast<std::int32_t>(std::clamp<std::int64_t>(unit.x.raw + step.dx, 0, kMaxPosRaw)));
    unit.y = Fixed::from_raw(
        static_cast<std::int32_t>(std::clamp<std::int64_t>(unit.y.raw + step.dy, 0, kMaxPosRaw)));
    unit.still_ticks = 0; // moved: a turret is unmounted
}

/// How far (Chebyshev, tiles) `way_out` looks for open ground: past the half of the widest building
/// from its middle, with room to go round what stands beside it.
constexpr int kWalkOutTiles = 16;

/// G164: the first leg of the shortest way from where `unit` stands to a tile `open(x, y)` says yes
/// to: from its position to the middle of the first tile of that way, raw; zero when there is none.
/// A Dijkstra over the tiles within `kWalkOutTiles`, side to side, through ground `leaving` lets
/// the unit enter and up no face that is a wall that way (`drivable`: the mover's own two
/// questions). The first leg costs what is left of it, so the unit goes to the side it is nearest
/// and, going there, never changes its mind. Ties go north, west, east, south.
template <class Open>
[[nodiscard]] Step way_out(const WorldGround& leaving, const Unit& unit, const Open& open) {
    constexpr int kSide = (2 * kWalkOutTiles) + 1;
    constexpr std::int64_t kFar = std::numeric_limits<std::int64_t>::max();
    constexpr std::array<std::array<int, 2>, 4> kSides{{{0, -1}, {-1, 0}, {1, 0}, {0, 1}}};
    const int west = unit.x.floor_int() - kWalkOutTiles;
    const int north = unit.y.floor_int() - kWalkOutTiles;
    const auto height = [&leaving](int x, int y) { return leaving.height(x, y); };
    struct Node {
        std::int64_t cost{kFar};
        bool done{false};
        Step first{}; ///< the leg that leaves the unit's own tile on the way here
    };
    std::vector<Node> nodes(static_cast<std::size_t>(kSide) * kSide);
    std::size_t at = (static_cast<std::size_t>(kWalkOutTiles) * kSide) + kWalkOutTiles;
    const std::size_t start = at;
    nodes.at(at).cost = 0;
    while (nodes.at(at).cost != kFar) {
        Node& here = nodes.at(at);
        here.done = true;
        const int tx = west + static_cast<int>(at % kSide);
        const int ty = north + static_cast<int>(at / kSide);
        if (at != start && open(tx, ty)) {
            return here.first;
        }
        for (const std::array<int, 2>& side : kSides) {
            const int nx = tx + side[0];
            const int ny = ty + side[1];
            if (nx < std::max(west, 0) || ny < std::max(north, 0)
                || nx >= std::min(west + kSide, kMapTiles)
                || ny >= std::min(north + kSide, kMapTiles)) {
                continue;
            }
            Step leg{std::int64_t{side[0]} * Fixed::kOne, std::int64_t{side[1]} * Fixed::kOne};
            if (at == start) {
                leg = Step{tile_centre_of(nx).raw - std::int64_t{unit.x.raw},
                           tile_centre_of(ny).raw - std::int64_t{unit.y.raw}};
            }
            Node& next = nodes.at((static_cast<std::size_t>(ny - north) * kSide)
                                  + static_cast<std::size_t>(nx - west));
            const std::int64_t cost = here.cost + isqrt((leg.dx * leg.dx) + (leg.dy * leg.dy));
            if (next.done || cost >= next.cost || leaving.factor(nx, ny) == 0
                || !drivable(height, nx, ny, leg.dx, leg.dy)) {
                continue;
            }
            next.cost = cost;
            next.first = at == start ? leg : here.first;
        }
        std::int64_t least = kFar;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (!nodes.at(i).done && nodes.at(i).cost < least) {
                least = nodes.at(i).cost;
                at = i;
            }
        }
        if (least == kFar) {
            break;
        }
    }
    return Step{};
}

/// One tick of a walk along `way`, out of the way of something. `leaving` is the ground as
/// `Asker::leaving` answers. The step is `plan_step`'s; a vehicle in the way is shoved, friend or
/// foe (`shove_step`: never a wall); the order is kept, and its route is planned afresh afterwards.
/// Returns whether the unit's tick is spent: not when there is no way.
bool walk_leg(std::vector<Unit>& units, const WorldGround& leaving, const UnitProfile& prof,
              Unit& unit, Step way) noexcept {
    const std::int64_t length = isqrt((way.dx * way.dx) + (way.dy * way.dy));
    if (length == 0) {
        return false; // no way out
    }
    StepRequest request;
    request.x = unit.x;
    request.y = unit.y;
    request.speed = prof.max_speed.raw;
    request.want_dx = way.dx * request.speed / length;
    request.want_dy = way.dy * request.speed / length;
    request.detour = unit.detour;
    const StepPlan plan = plan_step(request, leaving);
    if (!plan.moved) {
        return false;
    }
    unit.vx = Fixed::from_raw(static_cast<std::int32_t>(request.want_dx));
    unit.vy = Fixed::from_raw(static_cast<std::int32_t>(request.want_dy));
    if (unit.kind == UnitKind::Turret && !turret_may_move(unit)) {
        return true; // its gun comes off the mount first
    }
    unit.detour = plan.detour;
    unit.route.age = kRouteAgeFresh; // planned from in here, or from before: again, once out
    Step step = plan.step;
    shove_step(units, leaving, unit, step, Whose::Any);
    unit.x = Fixed::from_raw(
        static_cast<std::int32_t>(std::clamp<std::int64_t>(unit.x.raw + step.dx, 0, kMaxPosRaw)));
    unit.y = Fixed::from_raw(
        static_cast<std::int32_t>(std::clamp<std::int64_t>(unit.y.raw + step.dy, 0, kMaxPosRaw)));
    unit.still_ticks = 0;
    return true;
}

/// One tick of a walk (`walk_leg`) to the nearest tile, by the way there is (`way_out`), that
/// `open(x, y)` says yes to: `walk_out`'s, G178 `step_off_pool`'s and G180 `step_aside`'s.
template <class Open>
bool walk_to_open(std::vector<Unit>& units, const WorldGround& leaving, const UnitProfile& prof,
                  Unit& unit, const Open& open) noexcept {
    return walk_leg(units, leaving, prof, unit, way_out(leaving, unit, open));
}

/// G164: A UNIT INSIDE A SOLID BODY WALKS OUT, before anything else it was told. Its centre is
/// INSIDE when the tile under it is one another unit's body is solid on, at the height it has
/// (`building_blocker`): stood there by a scenario, a shove or a battle saved before a deploy
/// asked for clear ground. Every step it was asked for landed on that same tile, and the body
/// refused it, for ever.
///
/// WHERE TO: the open tile with the shortest WAY to it (`way_out`), so a cliff beside the body is
/// gone round and not pushed at. No random and no state: a battle walks out the same way twice.
/// WHILE IT DOES, the bodies it is inside of do not stop it (`Asker::leaving`); every other wall
/// does, and the step is `plan_step`'s, which goes round those. A vehicle in the
/// way is shoved, friend or foe (`shove_step`: never a wall). Its order is kept, and its route is
/// planned afresh once it is out.
///
/// And (`deploy_step`) a vehicle ON THE SITE of a recycler that is counting there steps off it the
/// same way; not the one the player drives, whose hands are on it: the recycler waits for him.
///
/// A WHEELED RECYCLER's body is not asked: it holds nobody (G26, `wheeled_lets_through`: any tile
/// of it no nearer its middle may be entered, the unit's own included), and it is a disc round a
/// long, narrow hull, so what is parked in it mostly stands beside the recycler, not inside it.
///
/// Returns whether the unit's tick is spent. No way out at all leaves it to its order, as before.
bool walk_out(std::vector<Unit>& units, const WorldGround& ground, const UnitProfile& prof,
              Unit& unit, bool helm) noexcept {
    if (!ground.buildings) {
        return false;
    }
    WorldGround leaving = ground;
    leaving.asker.leaving = true;
    // The same ground as a unit standing far off sees it: every body on it is a wall.
    WorldGround stranger = ground;
    stranger.asker.x = Fixed::from_int(-kMapTiles);
    stranger.asker.y = Fixed::from_int(-kMapTiles);
    const Coord here{unit.x.floor_int(), unit.y.floor_int()};
    const Unit* inside = building_blocker(units, here.x, here.y, ground.lift, ground.body,
                                          ground.floor, stranger.asker);
    if (inside == nullptr) {
        return false;
    }
    if (inside->kind == UnitKind::Recycler
        && (helm || std::none_of(units.begin(), units.end(), [&unit](const Unit& base) {
                return site_taken(base) && on_recycler_site(unit, base);
            }))) {
        return false;
    }
    return walk_to_open(units, leaving, prof, unit,
                        [&stranger](int tx, int ty) { return stranger.factor(tx, ty) != 0; });
}

/// G178: A FRIEND PARKED ON THE POOL STEPS OFF IT (Harri: "should get nudged off, just like scrap
/// from a footprint when deploying anything"). While a scavenger counts at its pool, a vehicle of
/// its side that holds the spot walks to the nearest open ground from which it no longer does, the
/// way a unit walks out of a body (`walk_to_open`), and no farther: the tick `holds_pool_spot` is
/// false it is its own again, and the count, done by then, need not wait.
///
/// PARKED: asked after `steer`, of a unit that is going nowhere this tick, or that guards a place
/// on that very spot. One driving across is off by itself. The player's own unit is never moved,
/// nor is one with no way out: the scavenger waits for it and the trace says so.
///
/// IT KEEPS ITS ORDER, AND DOES NOT COME BACK: the place it was told to keep (the guarded spot, a
/// move that has arrived, its post) moves with it when that place is on the spot. A `Pool` post is
/// a scavenger's job there and stays. `placed` is not touched: it was put here, or it was not.
bool step_off_pool(std::vector<Unit>& units, const WorldGround& ground, const UnitProfile& prof,
                   Unit& unit, bool helm) noexcept {
    if (helm || !ground.buildings) {
        return false;
    }
    const Unit* counting = pool_wanted_by(units, unit);
    if (counting == nullptr) {
        return false;
    }
    const auto on_spot = [&unit, &counting](Fixed x, Fixed y) { // would it hold the pool there?
        Unit there = unit;
        there.x = x;
        there.y = y;
        return holds_pool_spot(there, *counting);
    };
    const bool keeps_place = (unit.stance == Stance::GuardAt || unit.stance == Stance::MoveTo)
                             && on_spot(unit.guard_x, unit.guard_y);
    const bool going = unit.vx.raw != 0 || unit.vy.raw != 0;
    if (going && !(keeps_place && unit.stance == Stance::GuardAt)) { // a move ends once it is there
        return false;
    }
    WorldGround leaving = ground;
    leaving.asker.leaving = true;
    const auto off_it = [&on_spot, &leaving](int tx, int ty) {
        return leaving.factor(tx, ty) != 0 && !on_spot(tile_centre_of(tx), tile_centre_of(ty));
    };
    if (!walk_to_open(units, leaving, prof, unit, off_it)) {
        return false;
    }
    if (keeps_place) {
        unit.guard_x = unit.x;
        unit.guard_y = unit.y;
    }
    if ((unit.post == PostKind::Place || unit.post == PostKind::Guard)
        && on_spot(unit.post_x, unit.post_y)) {
        unit.post_x = unit.x;
        unit.post_y = unit.y;
    }
    return true;
}

/// G180: `unit` has stepped aside, as far as it could. It is its own again WHERE IT STANDS: a place
/// it was told to keep that lies on the site it left (the guarded spot, a move's end, a leg of its
/// patrol, a turret's deploy spot, its post) moves here, so it does not walk back in. A place
/// elsewhere is not touched: it was on its way there, and goes on. A turret that came off its mount
/// for this deploys again here.
void end_aside(Unit& unit) noexcept {
    const Aside aside = std::exchange(unit.aside, Aside{});
    const Footprint site{aside.site.x, aside.site.y, aside.width, aside.height};
    const auto keep_off = [&unit, &site](Fixed& x, Fixed& y) {
        if (site.covers(x.floor_int(), y.floor_int())) {
            x = unit.x;
            y = unit.y;
        }
    };
    if (unit.stance == Stance::GuardAt || unit.stance == Stance::MoveTo
        || unit.stance == Stance::Patrol || deploying_turret(unit)) {
        keep_off(unit.guard_x, unit.guard_y);
    }
    if (unit.stance == Stance::Patrol) {
        keep_off(unit.patrol_x, unit.patrol_y);
    }
    if (unit.post == PostKind::Place || unit.post == PostKind::Guard) {
        keep_off(unit.post_x, unit.post_y);
    }
    if (aside.redeploy && unit.kind == UnitKind::Turret) {
        apply_posted(unit, Stance::Deploy, unit.x, unit.y, Fixed{}, Fixed{});
    }
}

/// G180: ONE TICK OF STEPPING ASIDE (`orders::StepAside`), before anything else the unit was told:
/// to the tile it was given (`walk_to_open`), and on to that tile's middle, so that no hull is left
/// half inside the wall that rises beside it. It ends there, or where it can go no further. Not for
/// the unit the player drives: his hands are on it. Returns whether the unit's tick is spent.
bool step_aside(std::vector<Unit>& units, const WorldGround& ground, const UnitProfile& prof,
                Unit& unit, bool helm) noexcept {
    if (helm) {
        unit.aside = Aside{};
        return false;
    }
    unit.deploy_ticks = 0; // a count under way is off: it is no longer standing at its spot
    WorldGround leaving = ground;
    leaving.asker.leaving = true;
    const TileXY goal = unit.aside.tile;
    if (!(tile_of(unit.x, unit.y) == goal)) {
        if (walk_to_open(units, leaving, prof, unit,
                         [goal](int tx, int ty) { return tx == goal.x && ty == goal.y; })) {
            return true;
        }
        end_aside(unit);
        return false;
    }
    const Fixed from_x = unit.x;
    const Fixed from_y = unit.y;
    const Step in{std::int64_t{tile_centre_of(goal.x).raw} - from_x.raw,
                  std::int64_t{tile_centre_of(goal.y).raw} - from_y.raw};
    if (isqrt((in.dx * in.dx) + (in.dy * in.dy)) > prof.max_speed.raw
        && walk_leg(units, leaving, prof, unit, in) && (unit.x != from_x || unit.y != from_y)) {
        return true;
    }
    end_aside(unit);
    return false;
}

/// Whether a unit is planted: a Turret that has finished mounting holds its ground, it is not
/// standing on tracks. Every other mobile unit slides; this is the one exception, and it is about
/// the mount rather than about weight (the factor is still one for every unit).
[[nodiscard]] bool planted(const Unit& unit) noexcept {
    return unit.kind == UnitKind::Turret && unit.unmount_ticks == 0
           && unit.still_ticks >= kMountTicks;
}

/// THE KICK (A3, RECOIL), the shove's kind of rule for the recoil of a shot. A weapon whose class
/// carries the hull (`KickSpec::hull_back`, HEAVY) drives `unit` that far straight back from the
/// line `shot` left along; a LIGHT weapon's row carries it nowhere, so this moves nothing for it.
/// The shove's own tests decide where the hull may go, and the kick is never a wall either:
///   * a hull that cannot move -- a building (`UnitProfile::mobile`) or a planted turret -- takes
///     the kick into its mount and stands;
///   * ground the shove could not carry a vehicle onto (`can_stand`: the map's edge, a crater, a
///     building) stops it, all of it: the hull stands this tick;
///   * a vehicle at its back stops it too: a kick is not a drive, so it SHOVES NOBODY (only a
///     driven step does, at its two-thirds cost) -- the hull takes the kick into its tracks.
/// What it costs is the distance itself: ground the hull gives back for every shot it fires (the
/// figures, against the shove's third of a step, are at `kHeavyKickRaw`). A kicked turret is
/// unmounted, as a carried one is.
void kick_step(std::vector<Unit>& units, const WorldGround& ground, Unit& unit,
               const Sim::Shot& shot) noexcept {
    const std::int64_t back = kick_spec(weapon_spec(shot.weapon).kick).hull_back.raw;
    if (back == 0 || !profile(unit.kind).mobile || planted(unit)) {
        return;
    }
    const std::int64_t lx = shot.line_x;
    const std::int64_t ly = shot.line_y;
    const std::int64_t length = isqrt((lx * lx) + (ly * ly));
    if (length == 0) {
        return; // straight up or down: no line in the map plane to be driven back along
    }
    const std::int64_t dx = -(lx * back) / length;
    const std::int64_t dy = -(ly * back) / length;
    if (vehicle_in_the_way(units, unit, dx, dy) != nullptr
        || !can_stand(ground, unit.x.raw + dx, unit.y.raw + dy)) {
        return;
    }
    unit.x = Fixed::from_raw(static_cast<std::int32_t>(unit.x.raw + dx));
    unit.y = Fixed::from_raw(static_cast<std::int32_t>(unit.y.raw + dy));
    unit.still_ticks = 0;
}

/// Moves `unit` by `push` where it can go: all of it, else each axis of it alone, as the mover
/// tries a step; else nothing. The velocity carrying it (`vel_x`, `vel_y`: the roll, or in the air
/// the flight) is lost on an axis it is stopped on. G185: `bodies`, when it is given, stop it as
/// the ground does (`vehicle_in_the_way`): a step that brings it nearer one than `clearance`.
void slide_by(const WorldGround& ground, Unit& unit, Step push, Fixed& vel_x, Fixed& vel_y,
              std::vector<Unit>* bodies = nullptr) noexcept {
    const int here_x = unit.x.floor_int();
    const int here_y = unit.y.floor_int();
    const auto height = [&](int tx, int ty) { return ground.height(tx, ty); };
    for (const Step& tried : {push, Step{push.dx, 0}, Step{0, push.dy}}) {
        if (tried.dx == 0 && tried.dy == 0) {
            continue;
        }
        const std::int64_t to_x = unit.x.raw + tried.dx;
        const std::int64_t to_y = unit.y.raw + tried.dy;
        if (!can_stand(ground, to_x, to_y)
            || (bodies != nullptr
                && vehicle_in_the_way(*bodies, unit, tried.dx, tried.dy) != nullptr)) {
            continue;
        }
        const Fixed nx = Fixed::from_raw(static_cast<std::int32_t>(to_x));
        const Fixed ny = Fixed::from_raw(static_cast<std::int32_t>(to_y));
        const bool leaves = nx.floor_int() != here_x || ny.floor_int() != here_y;
        if (leaves && !drivable(height, nx.floor_int(), ny.floor_int(), tried.dx, tried.dy)) {
            continue; // a wall to the press as to the engine: the same question (`drivable`)
        }
        unit.x = nx;
        unit.y = ny;
        // A roll that went only one way lost its speed the other way, against what stopped it.
        if (tried.dx == 0) {
            vel_x = Fixed::zero();
        }
        if (tried.dy == 0) {
            vel_y = Fixed::zero();
        }
        return;
    }
    vel_x = Fixed::zero(); // stopped dead
    vel_y = Fixed::zero();
}

void slide_by(const WorldGround& ground, Unit& unit, Step push) noexcept {
    slide_by(ground, unit, push, unit.roll_vx, unit.roll_vy);
}

/// Back on the ground (`rise`, `settle`): no height and no vertical speed, and a fall's speed
/// across the map kept as its roll.
void land(Unit& unit) noexcept {
    unit.lift = Fixed::zero();
    unit.lift_v = Fixed::zero();
    if (unit.falling) {
        unit.roll_vx = unit.vx; // what it lands with, it keeps
        unit.roll_vy = unit.vy;
    }
    unit.falling = false;
}

/// IN THE AIR (M5, G8) -- a jump's and a fall's flight are one machine, in three parts a tick.
///
/// 1. `rise`: the unit's OWN height (the ground under it plus `lift`) moves by its vertical speed,
///    and gravity takes from that speed -- height first, then speed, the order the jump has always
///    used (its peak of 55 and its 21-tick flight are pinned on it). Gravity is the Earth's for a
///    fall (`kGravityHeightRaw`) and the jump's own for a jump (`kJumpGravity`, M5's chosen 2.9 g).
///    `lift` is set, for now, against the ground it is crossing FROM, so every volume the mover
///    asks this tick is asked at the height it now has; where that height is spent it is back on
///    the ground before it moves, as a jump always was.
/// 2. Across the map. A FALL goes at the speed it left the ground with (`glide`: `vx`/`vy` frozen;
///    no engine, no slope and no steering touch it). A JUMP is steered by the engine at its goal,
///    as M5 made it (the caller's `steer` and `move`).
/// 3. `settle`: `lift` is measured again, against the ground it is over NOW -- so the ground
///    falling away under it is not its fall (until G8 it was: the frame itself moved). Where the
///    height is spent it LANDS at the terrain's own height; the vertical speed is spent on the
///    ground, all of it (no bounce), and a fall's speed across the map is kept as its roll
///    (`Unit::roll_vx`), which an engine takes over the next tick and friction otherwise spends.
///
/// Returns the unit's own height (Q16.16 height units) for `settle`.
[[nodiscard]] std::int64_t rise(const WorldGround& plain, Unit& unit) noexcept {
    const std::int64_t here = height_under(plain, unit.x, unit.y);
    const std::int64_t z = here + unit.lift.raw + unit.lift_v.raw;
    const std::int64_t gravity = unit.falling ? kGravityHeightRaw : kJumpGravity.raw;
    unit.lift_v = Fixed::from_raw(static_cast<std::int32_t>(unit.lift_v.raw - gravity));
    if (z - here <= 0) {
        land(unit);
    } else {
        unit.lift = Fixed::from_raw(static_cast<std::int32_t>(z - here));
    }
    return z;
}

/// A FALL's tick across the map (`rise`, part 2): by its frozen speed, asking every volume at the
/// height it has (`flight`), stopped as a roll is stopped (`slide_by`).
void glide(const WorldGround& flight, Unit& unit) noexcept {
    if (unit.vx.raw != 0 || unit.vy.raw != 0) {
        slide_by(flight, unit, Step{unit.vx.raw, unit.vy.raw}, unit.vx, unit.vy);
        unit.still_ticks = 0; // carried: a turret is unmounted, in the air as on the ground
    }
}

/// `rise`, part 3: the unit's own height `z`, measured against the ground it is over now.
void settle(const WorldGround& plain, Unit& unit, std::int64_t z) noexcept {
    const std::int64_t lift = z - height_under(plain, unit.x, unit.y);
    if (lift <= 0) {
        land(unit);
    } else {
        unit.lift = Fixed::from_raw(static_cast<std::int32_t>(lift));
    }
}

/// THE EDGE (G8). A unit on the ground that stood at (`from_x`, `from_y`) when the tick began and
/// has now driven, rolled and been pressed to where it is: did the ground fall away from under it
/// (`falls_off`: off the edge of a cliff)? Then it is in the air from here, as a jump is -- a fall
/// is a jump with the terrain for a trigger instead of the E key: its height the one the ground it
/// left was carrying it at, its vertical speed that ground's (the rate the face it stood on fell
/// along its step: zero off level ground), gravity's from now on (`falling`), and its speed across
/// the map the whole of this tick's step, kept (`glide`). Its route is dropped as a jump's is: it
/// plans afresh from where it lands.
void take_off(const WorldGround& ground, Unit& unit, Fixed from_x, Fixed from_y) noexcept {
    const std::int64_t dx = static_cast<std::int64_t>(unit.x.raw) - from_x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(unit.y.raw) - from_y.raw;
    if (dx == 0 && dy == 0) {
        return;
    }
    const Gradient here = gradient_under(ground, from_x, from_y);
    const std::int64_t z0 = height_under(ground, from_x, from_y);
    const std::int64_t to = height_under(ground, unit.x, unit.y);
    if (!falls_off(z0, here, dx, dy, to, gradient_under(ground, unit.x, unit.y))) {
        return;
    }
    const std::int64_t vz = ((here.x2 * dx) + (here.y2 * dy)) / 2;
    unit.lift = Fixed::from_raw(static_cast<std::int32_t>(z0 + vz - to));
    unit.lift_v = Fixed::from_raw(static_cast<std::int32_t>(vz - kGravityHeightRaw));
    unit.falling = true;
    unit.vx = Fixed::from_raw(static_cast<std::int32_t>(dx));
    unit.vy = Fixed::from_raw(static_cast<std::int32_t>(dy));
    unit.roll_vx = Fixed::zero(); // in the air its speed is the flight's
    unit.roll_vy = Fixed::zero();
    unit.route = Route{};
}

/// THE PRESS (M1, G6). After the unit has moved as commanded, the slope has its say: `plan_press`'s
/// step for a unit whose step on this ground is `thrust`, ADDED to the commanded move, not instead
/// of it, so steering never cancels it. A unit that drove this tick (`drove_dx`, `drove_dy`: its
/// own move) feels it as a vehicle does, rolling along its heading and gripping across it
/// (`driven_press`); one that did not is gravity's and friction's (below, G7). Not a drive:
/// `still_ticks` is left alone, so a
/// crawling turret does not count the press as motion of its own, and no vehicle is shoved.
///
/// The press goes where it points unless that is ground the unit cannot stand on or a face that
/// is a wall that way (`drivable`); then each axis of it alone, as the mover tries a step; else
/// nothing this tick. A wall is a wall to the press as it is to the engine.
///
/// THE GROUND OF THE TICK (G5): the press is the slope under (`from_x`, `from_y`), where the unit
/// stood when the tick began -- one tick's forces from one state. Read from where the move ENDED
/// instead, the tick that carried a unit over the brow of a climb gave it the climb on the way up
/// AND the slope of the tile above, back down that same edge: one edge's gravity twice, which held
/// a tank at the top of a climbable step for ever -- "I can climb a VERY steep hill, but not get
/// over the very top of it".
///
/// THE UNDRIVEN UNIT (G7). One that did not drive this tick is no longer "on its brakes, held on
/// everything it can climb" (G6, which meant a unit let go on a hill it had just climbed sat there
/// -- his report): it is gravity's and friction's (`slide_tick`). Its roll velocity
/// (`Unit::roll_vx`) gains gravity's pull down the slope under (`from_x`, `from_y`) and loses
/// friction's grip, and it moves by it; on ground friction holds it does not move at all. A unit
/// that drives has the engine's say instead, and its roll is spent (the engine holds the speed it
/// is commanded). Where the roll is stopped -- ground it cannot stand on, a wall -- the speed into
/// it is lost. G185: ANOTHER VEHICLE STOPS IT TOO. A roll asked about nobody, so every unit his
/// factory built on a hillside came to rest on one and the same point of the hollow below it, nine
/// walkers in one ("I built ten ... I only saw two"). Now the second comes to rest against the
/// first. The roll only: what a driven unit's press does is as it was.
///
/// THE GRIP RELEASED (G10, `Unit::grip_released`: the driver holds E). The ground holds nothing:
/// the roll is gravity's with NO friction (`kNoFriction`), so a unit parked on a ramp friction
/// would hold slides down it, and the roll is KEPT whether or not the unit drives. A driven unit
/// still has its engine's step and the press on it exactly as it had (the slow climb, the fast
/// descent, the veer) -- what the grip took away each tick, the speed gravity adds past that, is
/// now added up instead: driving downhill boosted, the tank is faster than the normal downhill
/// speed from its first tick, and faster every tick after, by gravity's whole pull. One act, two
/// effects, both the ground letting go: no friction for the parked, and no friction for the
/// driven.
void press(std::vector<Unit>& units, const WorldGround& ground, Unit& unit, std::int64_t thrust,
           Fixed from_x, Fixed from_y, std::int64_t drove_dx, std::int64_t drove_dy) noexcept {
    const bool driving = drove_dx != 0 || drove_dy != 0;
    if (!driving || unit.grip_released) {
        const Step v = slide_tick(gradient_under(ground, from_x, from_y),
                                  Step{unit.roll_vx.raw, unit.roll_vy.raw}, kGravity,
                                  unit.grip_released ? kNoFriction : kGroundFriction);
        unit.roll_vx = Fixed::from_raw(static_cast<std::int32_t>(v.dx));
        unit.roll_vy = Fixed::from_raw(static_cast<std::int32_t>(v.dy));
        const Step push
            = driving ? plan_press(ground, from_x, from_y, thrust, drove_dx, drove_dy) : Step{};
        const Step moved{v.dx + push.dx, v.dy + push.dy};
        if (moved.dx != 0 || moved.dy != 0) {
            slide_by(ground, unit, moved, unit.roll_vx, unit.roll_vy, driving ? nullptr : &units);
        }
        return;
    }
    unit.roll_vx = Fixed::zero(); // the engine has it now
    unit.roll_vy = Fixed::zero();
    const Step push = plan_press(ground, from_x, from_y, thrust, drove_dx, drove_dy);
    if (push.dx == 0 && push.dy == 0) {
        return;
    }
    slide_by(ground, unit, push);
    unit.roll_vx = Fixed::zero(); // a driven unit's press is not a roll it keeps
    unit.roll_vy = Fixed::zero();
}

/// G154: A CLIMB TAKES THE WAY OFF the driven unit. Uphill the engine holds the speed it is asked
/// for only while it has the thrust to spare (`driven_press`), and what the slope takes from the
/// step the hull has not got: let go, it coasts from the speed it was MAKING, and over the brow it
/// gathers the rest again. `helm` is the helm's own step this tick, on ground whose whole step is
/// `thrust` of the kind's `top`. Downhill, and on the level, nothing is taken.
void climb_takes_way(const WorldGround& ground, Unit& unit, std::int64_t thrust, std::int64_t top,
                     Fixed from_x, Fixed from_y, Step helm) noexcept {
    const std::int64_t length = isqrt((helm.dx * helm.dx) + (helm.dy * helm.dy));
    if (unit.way.speed.raw == 0 || length == 0 || thrust <= 0) {
        return;
    }
    const Step push = plan_press(ground, from_x, from_y, thrust, helm.dx, helm.dy);
    const std::int64_t along = ((push.dx * helm.dx) + (push.dy * helm.dy)) / length;
    if (along < 0) {
        const std::int64_t left = unit.way.speed.raw + (along * top / thrust);
        unit.way.speed
            = Fixed::from_raw(static_cast<std::int32_t>(std::max<std::int64_t>(left, 0)));
    }
}

// FNV-1a over little-endian bytes: specified here, so the hash is the same on every machine.
class Hasher {
public:
    void u64(std::uint64_t value) noexcept {
        for (int shift = 0; shift < 64; shift += 8) {
            state_ = (state_ ^ ((value >> shift) & 0xFFU)) * 0x100000001B3ULL;
        }
    }
    void i32(std::int32_t value) noexcept { u64(static_cast<std::uint32_t>(value)); }
    [[nodiscard]] std::uint64_t value() const noexcept { return state_; }

private:
    std::uint64_t state_ = 0xCBF29CE484222325ULL;
};

/// How long the friendly-fire probe flies a shot before it gives up: ten seconds, far past the
/// longest flight (a mortar lob lands in a couple), so a probe always ends with the shot.
constexpr int kLaneProbeTicks = 10 * kTicksPerSecond;

/// WOULD THIS SHOT HURT A UNIT ON THE SHOOTER'S OWN SIDE? (friendly fire: everybody should TRY to
/// avoid it. The damage is untouched -- a round that hits a friend still hurts it; this only lets a
/// gun decline the shot.) The shot is the very one `launch` builds for `target`, flown to its end
/// on a copy of the nearby units by the real flight (`advance_projectiles`), so there is one
/// geometry: a flat bolt is stopped by the first body in its lane, whichever side it is on (a
/// hostile in front shields the friend behind it; and a BUILDING, by its whole footprint, shields
/// what is behind it, so a gun holds fire when its own building is in the lane), and a lobbed
/// shell flies OVER the friends under its arc (and over a building it clears) and counts only the
/// body it comes down on and the splash around the landing. The lane is the bolt's own hit radius,
/// not a wider one, so a gun does not refuse a shot that would have missed. The shooter itself
/// counts: a shell that comes down on its own gun is a friend hit. A target that is itself on the
/// shooter's side is a DELIBERATE shot (an explicit order on a friendly): it is not second-guessed.
/// Positions are as they are now; a friend who moves into the lane afterwards is not foreseen.
[[nodiscard]] bool shot_hurts_friend(const std::vector<Unit>& units, const Unit& shooter,
                                     const Unit& target, std::uint16_t damage, std::uint64_t seed,
                                     std::span<const PlacedVolume> terrain) {
    if (target.side == shooter.side) {
        return false;
    }
    const WeaponSpec& weapon = gun_of(shooter);
    // The aim estimate is about one target: judge the shot the gun would make at THIS one, not
    // the belief it holds about another. A copy, so the real gun's belief is not thrown away.
    Unit gun = shooter;
    retarget_aim(gun, target.id);
    Projectile bolt = launch(gun, target, damage, seed);
    bolt.learns = false; // a probe teaches nobody
    std::vector<Projectile> flight;
    flight.reserve(std::max<std::size_t>(1, weapon.pellets));
    fan_out(bolt, weapon.pellets, weapon.cone_half_tan, flight);

    // Only what the shot can reach: within its travel and its splash of the gun.
    const std::int64_t reach = static_cast<std::int64_t>(weapon.max_travel.raw)
                               + static_cast<std::int64_t>(weapon.splash_radius.raw);
    // A building is reached by its EDGE, not its centre: it counts from half its longest side
    // further out.
    std::int64_t widest = 0;
    for (const Unit& unit : units) {
        if (unit.alive && has_footprint(unit.kind)) {
            const FootprintSize size = footprint_of(unit);
            widest = std::max<std::int64_t>(widest, std::max(size.width, size.height));
        }
    }
    std::vector<Unit> near;
    near.reserve(units.size());
    for (const Unit& unit : units) {
        // G26: a wheeled recycler is reached by the edge of its body's disc, a tile past its
        // radius at most (`solid_region`).
        const std::int64_t margin
            = has_footprint(unit.kind)
                  ? widest * Fixed::kOne / 2 * 3 / 2 // half-diagonal
                  : (unit.kind == UnitKind::Recycler
                         ? static_cast<std::int64_t>(kRecyclerBodyRadiusTiles + 1) * Fixed::kOne
                         : (extractor_body(unit) ? static_cast<std::int64_t>(Fixed::kOne) : 0));
        const std::int64_t within = reach + margin;
        if (unit.alive && dist2(shooter.x, shooter.y, unit.x, unit.y) <= within * within) {
            near.push_back(unit);
        }
    }
    std::vector<Impact> impacts;
    std::vector<Landing> unseen;
    for (int tick = 0; tick < kLaneProbeTicks && !flight.empty(); ++tick) {
        advance_projectiles(flight, near, impacts, unseen, seed, nullptr, terrain);
    }
    return std::any_of(impacts.begin(), impacts.end(), [&](const Impact& impact) {
        return std::any_of(near.begin(), near.end(), [&](const Unit& unit) {
            return unit.id == impact.victim && unit.side == shooter.side;
        });
    });
}

} // namespace

std::int64_t service_repair_weight(const Unit& truck, const Unit& patient) noexcept {
    const std::int64_t radius_raw
        = static_cast<std::int64_t>(kServiceRepairRadiusTiles) * Fixed::kOne;
    const std::int64_t radius2 = radius_raw * radius_raw;
    const std::int64_t d2 = dist2(patient.x, patient.y, truck.x, truck.y);
    if (d2 > radius2) {
        return 0;
    }
    const std::int64_t distance
        = kServiceRepairFull - (kServiceRepairFull - kServiceRepairEdge) * d2 / radius2;
    // THE CONE. cos^2 of the angle between the truck's facing and the line to the patient, in
    // 65536ths, from the squared dot product over the squared lengths: no root, no float. The
    // line is read a 256th of a tile at a time so the squares fit; a patient nearer than that is
    // on the truck and takes the whole share.
    const bool moved = truck.face_x != 0 || truck.face_y != 0;
    const std::int64_t face_x = moved ? truck.face_x : 0;
    const std::int64_t face_y = moved ? truck.face_y : kServiceFacingScale; // +Y until it moves
    const std::int64_t to_x
        = (static_cast<std::int64_t>(patient.x.raw) - truck.x.raw) / kServiceConeStep;
    const std::int64_t to_y
        = (static_cast<std::int64_t>(patient.y.raw) - truck.y.raw) / kServiceConeStep;
    if (to_x == 0 && to_y == 0) {
        return distance;
    }
    const std::int64_t dot = (to_x * face_x) + (to_y * face_y);
    if (dot <= 0) {
        return 0; // abeam or behind: his "90 degrees, no effect" and "nothing BEHIND"
    }
    const std::int64_t cos2
        = (dot * dot * kServiceRepairFull)
          / (((to_x * to_x) + (to_y * to_y)) * ((face_x * face_x) + (face_y * face_y)));
    std::int64_t share = cos2;
    for (int power = 1; power < kServiceRepairConePower; ++power) {
        share = share * cos2 / kServiceRepairFull;
    }
    return distance * share / kServiceRepairFull;
}

namespace {

/// Points `truck` along (`vx`, `vy`), scaled so the larger component is `kServiceFacingScale`. No
/// motion leaves the facing as it was.
void face_along(Unit& truck, std::int64_t vx, std::int64_t vy) noexcept {
    const std::int64_t major = std::max(std::abs(vx), std::abs(vy));
    if (major == 0) {
        return;
    }
    truck.face_x = static_cast<std::int16_t>(vx * kServiceFacingScale / major);
    truck.face_y = static_cast<std::int16_t>(vy * kServiceFacingScale / major);
}

/// G195: WHOM A STANDING TRUCK MINDS, or null: the patient of its `Repair` order; else the friend
/// it defends (`Unit::ward`), while that one is hurt and in reach; else the nearest hurt friend it
/// can mend from where it stands (`next_patient`, within `kServiceRepairRadiusTiles`).
[[nodiscard]] const Unit* minded_patient(const std::vector<Unit>& units,
                                         const Unit& truck) noexcept {
    const auto hurt = [](const Unit* unit) {
        return unit != nullptr && unit->alive && unit->hp < profile(unit->kind).hp;
    };
    if (truck.stance == Stance::Repair) {
        if (const Unit* ordered = find_const(units, truck.target); hurt(ordered)) {
            return ordered;
        }
    }
    constexpr std::int64_t kReach = std::int64_t{kServiceRepairRadiusTiles} * Fixed::kOne;
    if (const Unit* ward = find_const(units, truck.ward);
        hurt(ward) && dist2(truck.x, truck.y, ward->x, ward->y) <= kReach * kReach) {
        return ward;
    }
    return next_patient(units, truck, kServiceRepairRadiusTiles, [](const Unit&) { return true; });
}

/// G195: A STANDING TRUCK TURNS TO ITS PATIENT, on the spot, by at most `kServiceTurnDecidegrees` a
/// tick, and keeps facing it while it mends: the cone aims itself. With nobody to mind it keeps its
/// facing. `say` hears of it once per change of patient.
void aim_truck(const std::vector<Unit>& units, Unit& truck, std::uint32_t tick,
               const RepairSink& say) {
    const Unit* patient = minded_patient(units, truck);
    if (patient == nullptr) {
        return;
    }
    const std::int64_t dx = static_cast<std::int64_t>(patient->x.raw) - truck.x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(patient->y.raw) - truck.y.raw;
    if (dx == 0 && dy == 0) {
        return; // on top of it: the cone has no side to it there
    }
    const bool unset = truck.face_x == 0 && truck.face_y == 0;
    const auto was_x = truck.face_x;
    const auto was_y = unset ? static_cast<std::int16_t>(kServiceFacingScale) : truck.face_y;
    constexpr std::int32_t kFiner = kHeadingScale / kServiceFacingScale;
    std::int32_t x = was_x * kFiner;
    std::int32_t y = was_y * kFiner;
    (void)turn_direction(x, y, dx, dy, kServiceTurnDecidegrees);
    Unit aimed = truck;
    face_along(aimed, x, y);
    if (aimed.face_x == was_x && aimed.face_y == was_y) {
        return; // it faces it already (one that points +Y unset stays unset: nothing to hash)
    }
    truck.face_x = aimed.face_x;
    truck.face_y = aimed.face_y;
    if (truck.turned_to != patient->id) {
        truck.turned_to = patient->id;
        if (say) {
            say(RepairNote{tick, truck.id, patient->id, patient->kind});
        }
    }
}

/// THE PLATFORM (N1): what a standing Service Bay or Dower gives `patient`, in the same 65536ths a
/// truck's `service_repair_weight` counts in: the truck's own weight for a patient ON the machine
/// (`kServiceRepairFull`), for a unit of the building's own side whose centre lies inside the
/// footprint, and nothing for anyone merely near -- there is no cone and no reach here, and no
/// second rate: the building is asked as a truck standing at the patient's own spot. A building
/// does not mend itself, and one still being built mends nothing.
std::int64_t platform_weight(std::span<const Unit> units, const Unit& bay,
                             const Unit& patient) noexcept {
    // A DOWER whose Lung is dead is DISABLED (N3): its platform mends nobody until it is restored.
    if (!bay.alive || !has_drivable_footprint(bay.kind) || under_construction(bay)
        || structure_disabled(units, bay) || bay.side != patient.side || bay.id == patient.id
        || !footprint_around(bay).covers(patient.x.floor_int(), patient.y.floor_int())) {
        return 0;
    }
    Unit at_the_patient = bay;
    at_the_patient.x = patient.x;
    at_the_patient.y = patient.y;
    return service_repair_weight(at_the_patient, patient);
}

/// SERVICE TRUCKS. For each living, hurt unit, the sum over every OTHER living friendly truck of
/// `service_repair_weight`: the weight (`kServiceRepairFull` at the truck's own spot, falling
/// linearly in the squared distance to `kServiceRepairEdge` at `kServiceRepairRadiusTiles`) times
/// the cone's share. The
/// unit gains `max_hp * weight / (kServiceRepairTicks * kServiceRepairFull)` hit points that tick,
/// carried as a remainder (`repair_frac`) so a fraction of a hit point is not lost: a tank's
/// 100 / 600 is a sixth of one. One rule for every kind -- a building, a vehicle, a turret
/// mounted or not -- and the trucks add, so two mend twice as fast.
///
/// Ascending id and integers throughout, so the order of units is the only order there is. It runs
/// after the shooting: a unit shot dead this tick is already !alive and is skipped, and the hit
/// points land on what the tick's damage left. Last, each truck takes its facing: the direction it
/// moved this tick, or, standing, a step of the turn to its patient (`aim_truck`). So the cone a
/// tick mends by is the one the tick before left, which is what `game::repair_links` reads between
/// steps.
void service_repair_step(std::vector<Unit>& units, std::uint32_t tick, const RepairSink& say) {
    for (Unit& unit : units) {
        if (!unit.alive) {
            continue;
        }
        const std::uint16_t max_hp = profile(unit.kind).hp;
        if (unit.hp >= max_hp) {
            unit.repair_frac = 0;
            continue;
        }
        std::int64_t weight = 0;
        for (const Unit& truck : units) {
            if (!truck.alive || truck.kind != UnitKind::ServiceTruck || truck.side != unit.side
                || truck.id == unit.id) {
                continue;
            }
            weight += service_repair_weight(truck, unit);
        }
        for (const Unit& bay : units) {
            weight += platform_weight(units, bay, unit);
        }
        if (weight == 0) {
            continue;
        }
        std::int64_t frac = unit.repair_frac + static_cast<std::int64_t>(max_hp) * weight;
        while (frac >= kServiceRepairHitPoint && unit.hp < max_hp) {
            frac -= kServiceRepairHitPoint;
            ++unit.hp;
        }
        unit.repair_frac = unit.hp >= max_hp ? 0 : static_cast<std::uint32_t>(frac);
    }
    for (Unit& truck : units) {
        if (truck.alive && truck.kind == UnitKind::ServiceTruck) {
            face_along(truck, truck.vx.raw, truck.vy.raw);
            if (truck.vx.raw == 0 && truck.vy.raw == 0) {
                aim_truck(units, truck, tick, say);
            }
        }
    }
}

/// G155: whether `mender` can mend `unit` at all: a bay or truck (`is_mender`) of its own side,
/// standing, finished, and not itself. How near it must be is the caller's.
[[nodiscard]] bool mends_for(const Unit& mender, const Unit& unit) noexcept {
    return mender.alive && is_mender(mender.kind) && mender.side == unit.side
           && mender.id != unit.id && !under_construction(mender);
}

/// G124: the posture's errand is over: the unit stands where it is, holding nothing.
void posture_halt(Unit& unit) noexcept {
    unit.stance = Stance::Idle;
    unit.fetch_beats = 0;
    unit.target = UnitId{};
    unit.route = Route{};
    unit.vx = Fixed::zero();
    unit.vy = Fixed::zero();
}

} // namespace

/// G125: the posture a unit ACTS on this beat. Its own (`Unit::posture`), except THE POSTED
/// SCAVENGER: one sent to a biometal pool (a `Deploy` there, or the pool remembered while it is
/// away from it) whose GROUP wrote no stance is posted at the pool with `withdraw` BY DEFAULT, so
/// being shot at does not cost it its job -- it runs, and goes back to work when its radar is
/// clear. The side's stance does not reach it there; a stance written for its group does (bait, his
/// tactic).
Posture acting_posture(const Unit& unit) noexcept {
    if (unit.kind == UnitKind::Scavenger && !unit.posture_written
        && unit.posture_leg != PostureLeg::Approach // G166: a pool its own stance sent it to
        && (unit.stance == Stance::Deploy || unit.post == PostKind::Pool)) {
        return Posture::Withdraw;
    }
    return unit.posture;
}

void take_posture(Unit& unit, Posture posture, bool written) noexcept {
    if (is_turret(unit.kind)) { // G187: it has no stance: it stands and shoots
        unit.posture_ignored = posture;
        posture = Posture::Stand;
    }
    const bool has_it = works_on(unit.kind, posture) || shields(unit.kind, posture);
    // A unit on its posture's OWN errand (a walk to a sighting, the return leg, a flight) stops
    // it: that walk was the old posture's. An errand an ORDER gave it is its order's and runs on.
    // A fresh unit (spawned, or just made) holds none of this, so for it this is the bare three
    // assignments and the post the spawn path always gave.
    const bool own_errand
        = unit.posture_leg == PostureLeg::Approach || unit.posture_leg == PostureLeg::Return
          || unit.posture_leg == PostureLeg::Flee
          // G166: a trip to a pile is nobody's order: the stance chooses anew
          // (G168: and `stand` chooses none)
          || (unit.stance == Stance::Fetch && (has_it || posture == Posture::Stand));
    clear_return_state(unit);
    unit.posture_leg = PostureLeg::Free;
    if (own_errand) {
        posture_halt(unit);
    }
    unit.posture = posture;
    unit.posture_written = written;
    unit.placed = false; // G168: choosing a stance says otherwise
    post_where_it_stands(unit);
    if (unit.post == PostKind::Place && unit.stance == Stance::MoveTo && has_it) {
        unit.post_x = unit.guard_x; // G166: on its way somewhere: that is its post, not half way
        unit.post_y = unit.guard_y;
    }
}

void take_flee_on(Unit& unit, int per_cent) noexcept {
    unit.flee_on = static_cast<std::uint8_t>(std::clamp(per_cent, kMinFleeOn, kMaxFleeOn));
}

namespace {

/// G125: within `tiles` whole tiles (a circle, raw) of (`x`, `y`).
[[nodiscard]] bool within_tiles(const Unit& unit, Fixed x, Fixed y, std::int64_t tiles) noexcept {
    const std::int64_t reach = tiles * Fixed::kOne;
    return dist2(unit.x, unit.y, x, y) <= reach * reach;
}

/// G125: within the unit's LEASH of its post (`Unit::leash_raw`; a unit with no post has none).
[[nodiscard]] bool within_leash(const Unit& unit, Fixed x, Fixed y) noexcept {
    if (unit.post == PostKind::None) {
        return true;
    }
    const std::int64_t leash = unit.leash_raw;
    return dist2(unit.post_x, unit.post_y, x, y) <= leash * leash;
}

/// G125: THE RETURN LEG BEGINS -- the unit's own MoveTo to its post (no new order: the same errand
/// the posture posts for an approach, so nothing reaches the command log). With no post it stops
/// where it is, as G124's `seek` did.
void begin_return(Unit& unit) noexcept {
    unit.alarm = false;
    unit.refuge = UnitId{};
    unit.ward = UnitId{};
    unit.ward_x = Fixed{};
    unit.ward_y = Fixed{};
    unit.ward_beats = 0;
    if (unit.post == PostKind::None) {
        posture_halt(unit);
        unit.posture_leg = PostureLeg::Free;
        return;
    }
    apply_posted(unit, Stance::MoveTo, unit.post_x, unit.post_y, Fixed{}, Fixed{});
    unit.posture_leg = PostureLeg::Return;
}

/// G125: ON THE RETURN LEG, at the beat. Home -- inside a MoveTo's own arrive radius of the post,
/// or at rest within `kPostureArriveTiles` of it -- it RESUMES what the post means (`PostKind`):
/// it stands (`Place`), it guards (`Guard`), or it deploys on its pool again (`Pool`: back to
/// work, and the Deploy is its post from then on). Refused the way (its MoveTo ended), it gives
/// the leg up where it is.
void return_step(Unit& unit) noexcept {
    const bool home = dist2(unit.x, unit.y, unit.post_x, unit.post_y)
                          <= std::int64_t{kArriveRadiusRaw} * kArriveRadiusRaw
                      || (unit.vx.raw == 0 && unit.vy.raw == 0
                          && within_tiles(unit, unit.post_x, unit.post_y, kPostureArriveTiles));
    if (!home && unit.stance == Stance::MoveTo) {
        return; // on its way
    }
    unit.posture_leg = PostureLeg::Free;
    if (!home) {
        if (unit.post == PostKind::Pool) {
            unit.post = PostKind::None; // the pool is out of reach: the scavenger is free again
        }
        return;
    }
    switch (unit.post) {
    case PostKind::Guard:
        apply_posted(unit, Stance::GuardAt, unit.post_x, unit.post_y, Fixed{}, Fixed{});
        break;
    case PostKind::Pool:
        apply_posted(unit, Stance::Deploy, unit.post_x, unit.post_y, Fixed{}, Fixed{});
        unit.deploy_ticks = 0;
        unit.post = PostKind::None;
        break;
    case PostKind::Place:
    case PostKind::None:
        posture_halt(unit);
        break;
    }
}

/// G125: the nearest enemy on the unit's OWN radar (`on_own_radar`) that `wanted` accepts, ties to
/// the lowest id, never a Lung; and its squared distance.
template <class Wanted>
[[nodiscard]] const Unit* nearest_contact(const std::vector<Unit>& units, const Unit& unit,
                                          std::uint64_t seed, std::int64_t& best_d2,
                                          Wanted wanted) noexcept {
    const Unit* contact = nullptr;
    best_d2 = 0;
    for (const Unit& other : units) {
        if (other.side == unit.side || other.kind == UnitKind::PowerLung
            || !on_own_radar(unit, other, seed) || !wanted(other)) {
            continue;
        }
        const std::int64_t d2 = dist2(unit.x, unit.y, other.x, other.y);
        if (contact == nullptr || d2 < best_d2) { // strict: ties keep the lowest id
            contact = &other;
            best_d2 = d2;
        }
    }
    return contact;
}

/// G155: WITHDRAW'S REFUGE: the NEAREST FRIENDLY SERVICE BAY OR SERVICE TRUCK (`mends_for`), ties
/// to the lowest id. Never a factory: it does not mend. Null when the side has neither.
[[nodiscard]] const Unit* nearest_mender(const std::vector<Unit>& units,
                                         const Unit& unit) noexcept {
    const Unit* best = nullptr;
    std::int64_t best_d2 = 0;
    for (const Unit& other : units) {
        if (!mends_for(other, unit)) {
            continue;
        }
        const std::int64_t d2 = dist2(unit.x, unit.y, other.x, other.y);
        if (best == nullptr || d2 < best_d2) { // strict: ties keep the lowest id
            best = &other;
            best_d2 = d2;
        }
    }
    return best;
}

/// G155: the unit's own MoveTo to `mender`, as a flight: the standable tile nearest a truck; the
/// middle of a bay's PLATFORM, which is driven onto (`nearest_passable` would stop it on the last
/// ground outside the footprint).
void run_to(const std::vector<Unit>& units, Unit& unit, const Unit& mender,
            std::uint64_t seed) noexcept {
    unit.refuge = mender.id;
    Fixed gx = mender.x;
    Fixed gy = mender.y;
    if (!has_drivable_footprint(mender.kind)) {
        const Coord tile = nearest_passable(seed, units, gx.floor_int(), gy.floor_int());
        gx = tile_centre_of(tile.x);
        gy = tile_centre_of(tile.y);
    }
    apply_posted(unit, Stance::MoveTo, gx, gy, Fixed{}, Fixed{});
    unit.posture_leg = PostureLeg::Flee;
}

/// G155: THE FLIGHT IS LOOKED AT AGAIN, once a beat. A TRUCK MOVES: one that has driven more than
/// `kPostureArriveTiles` from the place the unit is making for is made for where it is now -- on
/// the way and after arriving alike, but not once the way to it was refused. A BAY does not move,
/// and is planned to once. A bay or truck that is gone is replaced by the nearest there is; with
/// none left the unit takes the return leg to its post. False when that ended the flight.
[[nodiscard]] bool keep_to_refuge(const std::vector<Unit>& units, Unit& unit,
                                  std::uint64_t seed) noexcept {
    if (!unit.refuge.valid()) {
        return true; // running to its post, which stays where it is
    }
    const Unit* mender = find_const(units, unit.refuge);
    if (mender == nullptr || !mends_for(*mender, unit)) {
        mender = nearest_mender(units, unit);
        if (mender == nullptr) {
            begin_return(unit);
            return false;
        }
        run_to(units, unit, *mender, seed);
        return true;
    }
    const bool refused = unit.stance != Stance::MoveTo && unit.route.failure != RouteFailure::None;
    if (mender->kind == UnitKind::ServiceTruck && !refused
        && !within_tiles(*mender, unit.guard_x, unit.guard_y, kPostureArriveTiles)) {
        run_to(units, unit, *mender, seed);
    }
    return true;
}

struct WorkField;

/// G173: AWAY FROM THE HOSTILE (below, with the roam's geometry).
void run_clear(const std::vector<Unit>& units, Unit& unit, const WorkField& field,
               std::uint64_t seed) noexcept;

/// G173: THE FLIGHT FROM A HOSTILE IS LOOKED AT AGAIN, once a beat. It is aimed again only when the
/// nearest hostile on the unit's own radar is now closer to the goal than to the unit. Once it
/// stands where it ran to (or was refused the way) there is no aim left, and a new HIT begins a new
/// flight: a gun that came after it finds it running again.
void keep_clear(const std::vector<Unit>& units, Unit& unit, bool hit, const WorkField& field,
                std::uint64_t seed) noexcept {
    const bool there = unit.stance != Stance::MoveTo
                       || within_tiles(unit, unit.guard_x, unit.guard_y, kPostureArriveTiles);
    if (there) {
        if (hit) {
            run_clear(units, unit, field, seed);
        }
        return;
    }
    std::int64_t d2 = 0;
    const Unit* hostile = nearest_contact(units, unit, seed, d2, [](const Unit&) { return true; });
    if (hostile != nullptr && dist2(hostile->x, hostile->y, unit.guard_x, unit.guard_y) < d2) {
        run_clear(units, unit, field, seed);
    }
}

/// G125: `Movement::Flee` at the beat (`withdraw`, `bolt`, and the posted scavenger's default). For
/// `bolt` (G165, `Trigger::Radar`) a hostile on its OWN radar is enough, whatever its `flee_on`;
/// for both, a hit at or
/// below `flee_on` (`Unit::flee`, set by `posture_hits`) sends it on its own MoveTo
/// (`PostureLeg::Flee`) to the nearest friendly service bay or truck (`nearest_mender`, G155); with
/// neither, to its POST if it is away from it. A scavenger leaving its pool remembers the pool as
/// its post, which is where it was shot and so never a place to run to. With nowhere to go it is
/// CORNERED: it stands (and its gun, if it has one, fights; a scavenger works on) and the battle
/// log says so (`EventKind::Cornered`). At the refuge -- or refused the way there -- it waits until
/// its OWN radar is clear, then takes the return leg. A scavenger still counting its deploy has no
/// body to run with: the hit waits for it (and is dropped once it is deployed for good). A unit
/// whose `flee_on` is NEVER (G148) never runs: told so with a hit still to answer it drops the hit,
/// and told so on the run it turns round and takes the return leg.
/// G173: a Constructor or a wheeled recycler (`runs_from_hostile`) runs to no mender and to no
/// post, but AWAY from the hostile (`run_clear`, `keep_clear`); all the rest is the same.
void flee_step(std::vector<Unit>& units, Unit& unit, const PostureRow& row, const WorkField& field,
               std::uint64_t seed) noexcept {
    if (unit.kind == UnitKind::Scavenger && unit.deploy_ticks != 0) {
        return;
    }
    const bool at_sight = row.trigger == Trigger::Radar;
    if (unit.flee_on == kFleeOnNever) {
        unit.flee = false;
        if (unit.posture_leg == PostureLeg::Flee && !at_sight) {
            begin_return(unit);
            return;
        }
    }
    std::int64_t d2 = 0;
    const auto any = [](const Unit&) { return true; };
    if (unit.posture_leg == PostureLeg::Flee) {
        const bool hit = std::exchange(unit.flee, false); // already running
        if (runs_from_hostile(unit.kind)) {
            keep_clear(units, unit, hit, field, seed);
        } else if (!keep_to_refuge(units, unit, seed)) {
            return;
        }
        const bool there = unit.stance != Stance::MoveTo
                           || within_tiles(unit, unit.guard_x, unit.guard_y, kPostureArriveTiles);
        if (there && nearest_contact(units, unit, seed, d2, any) == nullptr) {
            begin_return(unit);
        }
        return;
    }
    if (at_sight && nearest_contact(units, unit, seed, d2, any) != nullptr) {
        unit.flee = true;
    }
    if (!unit.flee) {
        if (unit.posture_leg == PostureLeg::Return) {
            return_step(unit);
        } else if (unit.posture_leg == PostureLeg::Cornered
                   && nearest_contact(units, unit, seed, d2, any) == nullptr) {
            unit.posture_leg = PostureLeg::Free; // the ground is clear: the episode is over
        }
        return;
    }
    unit.flee = false;
    if (unit.kind == UnitKind::Scavenger && unit.stance == Stance::Deploy) {
        unit.post = PostKind::Pool; // its job: the return leg deploys it here again
        unit.post_x = unit.guard_x;
        unit.post_y = unit.guard_y;
    } else if (unit.post == PostKind::None) {
        post_where_it_stands(unit); // G165: an order put it here, so here is where it comes back to
    }
    if (runs_from_hostile(unit.kind)) {
        run_clear(units, unit, field, seed);
        return;
    }
    if (const Unit* mender = nearest_mender(units, unit)) {
        run_to(units, unit, *mender, seed);
        return;
    }
    if (unit.posture_leg == PostureLeg::Return) {
        return; // nothing mends, and it is on its way to its post already: on it goes
    }
    if ((unit.post == PostKind::Place || unit.post == PostKind::Guard)
        && !within_tiles(unit, unit.post_x, unit.post_y, kPostureArriveTiles)) {
        apply_posted(unit, Stance::MoveTo, unit.post_x, unit.post_y, Fixed{}, Fixed{});
        unit.posture_leg = PostureLeg::Flee;
        return;
    }
    unit.posture_leg = PostureLeg::Cornered;
}

/// G124/G125: `Movement::Approach` at the beat. THE TRIGGER (`PostureRow::trigger`) wakes a unit
/// that is `Free` or on its return leg: `always` every beat; `radar` a contact on its own radar;
/// `damaged` its latch (`provoked`) and then a contact or the place it was hit from (`alarm`);
/// `ally_damaged` the place a friend on its own radar was hit from (`alarm`). Once on its errand
/// (`PostureLeg::Approach`) it engages what its own radar finds whatever woke it.
///
///   - A CONTACT (the nearest on its own radar; for `leash`, the nearest WITHIN THE LEASH of its
///     post) is approached to its tile (a MoveTo there, posted again only when the tile changes);
///     within the gun's reach and with a line it stops and the gun does the rest.
///   - No contact but an alarm: it goes to the alarm's tile (for `leash`, only one inside it).
///   - Neither: a unit still driving to its last sighting goes on to it. Arrived, or refused the
///     way: `always` heads for the enemy base and never returns; every other row takes THE RETURN
///     LEG to its post. For `leash` this is where the LEASH ends the chase: a contact past the
///     line is no contact, so the chase is over while the enemy is still in sight.
void approach_step(std::vector<Unit>& units, Unit& unit, const PostureRow& row, std::uint64_t seed,
                   const std::array<std::array<int, 2>, 2>& bases) noexcept {
    const bool leashed = row.returns_on == ReturnsOn::Leash;
    std::int64_t best_d2 = 0;
    const Unit* contact = nearest_contact(units, unit, seed, best_d2, [&](const Unit& other) {
        return !leashed || within_leash(unit, other.x, other.y);
    });
    const bool on_errand = unit.posture_leg == PostureLeg::Approach;
    bool triggered = false;
    switch (row.trigger) {
    case Trigger::Always:
        triggered = true;
        break;
    case Trigger::Radar:
        triggered = contact != nullptr;
        break;
    case Trigger::Damaged:
        triggered = unit.provoked && (contact != nullptr || unit.alarm);
        break;
    case Trigger::AllyDamaged:
        triggered = unit.alarm;
        break;
    case Trigger::WeaponsRange:
    case Trigger::Never:
        break;
    }
    if (contact != nullptr && (triggered || on_errand)) {
        unit.alarm = false; // a contact answers the alarm
        const std::int64_t range = profile(unit).weapon_range.raw;
        if (best_d2 <= range * range && has_line(unit, *contact, seed)) {
            if (unit.stance == Stance::MoveTo) {
                posture_halt(unit); // in reach: the gun engages it from here
            }
            unit.posture_leg = PostureLeg::Approach;
            return;
        }
        if (unit.stance != Stance::MoveTo || unit.posture_leg != PostureLeg::Approach
            || tile_of(unit.guard_x, unit.guard_y) != tile_of(contact->x, contact->y)) {
            apply_posted(unit, Stance::MoveTo, contact->x, contact->y, Fixed{}, Fixed{});
        }
        unit.posture_leg = PostureLeg::Approach;
        return;
    }
    if (unit.alarm && triggered) {
        unit.alarm = false;
        const Fixed ax = tile_centre_of(unit.alarm_x);
        const Fixed ay = tile_centre_of(unit.alarm_y);
        if (!leashed || within_leash(unit, ax, ay)) {
            apply_posted(unit, Stance::MoveTo, ax, ay, Fixed{}, Fixed{});
            unit.posture_leg = PostureLeg::Approach;
            return;
        }
    }
    const std::int64_t near = std::int64_t{kPostureArriveTiles} * Fixed::kOne;
    if (on_errand && unit.stance == Stance::MoveTo
        && dist2(unit.x, unit.y, unit.guard_x, unit.guard_y) > near * near) {
        return; // still holds a sighting (or an alarm): on to it
    }
    if (row.trigger == Trigger::Always) {
        const std::array<int, 2>& base
            = bases.at(unit.side == Side::Player ? std::size_t{1} : std::size_t{0});
        const Fixed bx = tile_centre_of(std::clamp(base.at(0), 0, kMapTiles - 1));
        const Fixed by = tile_centre_of(std::clamp(base.at(1), 0, kMapTiles - 1));
        const bool there = tile_of(unit.guard_x, unit.guard_y) == tile_of(bx, by);
        if (there && unit.stance == Stance::Idle && unit.route.failure != RouteFailure::None) {
            return; // the base cannot be reached from here: it was tried, and it waits
        }
        if (!there || unit.stance != Stance::MoveTo) {
            apply_posted(unit, Stance::MoveTo, bx, by, Fixed{}, Fixed{});
        }
        unit.posture_leg = PostureLeg::Approach;
        return;
    }
    if (on_errand) {
        begin_return(unit); // the radar is clear, or the leash says no further: home
        return;
    }
    if (unit.posture_leg == PostureLeg::Return) {
        return_step(unit);
    }
}

/// G166: what `work_step` works on, besides the units: the litter, the pools and the walls of the
/// map, where the two bases are, and what each side holds of its store.
struct WorkField {
    const std::vector<Scrap>* scraps{nullptr}; ///< never null
    const std::vector<Pool>* pools{nullptr};   ///< never null
    std::span<const PlacedVolume> terrain;
    std::array<std::array<int, 2>, 2> bases{};
    std::array<std::uint16_t, 2> ore{};
    std::uint16_t base_capacity{};
};

/// G166: A TARGET THAT IS WORK. `stance` is the errand it takes (`Fetch` a pile, `Deploy` on a
/// pool, `Repair` a patient), or Idle for no work at all.
struct WorkTarget {
    Stance stance{Stance::Idle};
    const Scrap* pile{nullptr};
    const Pool* pool{nullptr};
    const Unit* patient{nullptr};
};

/// G166: WORK IS A TARGET (Harri: '"scrap that needs to be picked up" and "friend that needs
/// mending" would all be work, or targets, just like an enemy vehicle is to a tank'). THE ONE
/// PREDICATE: what `unit`, on its OWN radar, would go to work on now.
///   - A SCAVENGER: the nearer of the nearest free pile and the nearest free pool, by the searches
///     an idle one uses; a tie is the pile, which can be left again. With its side's store full a
///     pile is no work, and a pool still is.
///   - A SERVICE TRUCK: the nearest hurt friend it can see (`next_patient`, `on_own_radar`).
///   - Every other kind has none.
/// On `leash` only what lies within the leash of its post counts; what it has given up
/// (`give_up_place`) never does.
[[nodiscard]] WorkTarget work_target(const std::vector<Unit>& units, const Unit& unit,
                                     const WorkField& field, std::uint64_t seed) noexcept {
    const auto wanted = [&](Fixed x, Fixed y) {
        return (unit.posture != Posture::Leash || within_leash(unit, x, y))
               && !gave_up_on(unit, tile_of(x, y));
    };
    WorkTarget out;
    if (unit.kind == UnitKind::ServiceTruck) {
        out.patient = next_patient(units, unit, radar_radius_tiles(unit.kind), [&](const Unit& u) {
            return wanted(u.x, u.y) && on_own_radar(unit, u, seed);
        });
        out.stance = out.patient != nullptr ? Stance::Repair : Stance::Idle;
        return out;
    }
    if (unit.kind != UnitKind::Scavenger) {
        return out;
    }
    const std::int64_t reach = static_cast<std::int64_t>(radar_radius_tiles(unit.kind))
                               << Fixed::kShift;
    const std::uint16_t bank = field.ore.at(static_cast<std::size_t>(unit.side));
    if (bank < store_capacity(units, unit.side, field.base_capacity)) {
        const std::size_t pick
            = nearest_free_scrap(*field.scraps, units, unit, reach * reach, wanted);
        if (pick != kNoScrap) {
            out.pile = &field.scraps->at(pick);
            out.stance = Stance::Fetch;
        }
    }
    const Pool* pool = nearest_free_pool(units, *field.pools, unit, reach * reach, wanted);
    if (pool != nullptr
        && (out.pile == nullptr
            || dist2(unit.x, unit.y, tile_centre_of(pool->tile_x), tile_centre_of(pool->tile_y))
                   < dist2(unit.x, unit.y, out.pile->x, out.pile->y))) {
        out.pool = pool;
        out.stance = Stance::Deploy;
    }
    return out;
}

/// G166: at work: on an errand `work_step` gave it, and not roaming.
[[nodiscard]] bool at_work(const Unit& unit) noexcept {
    return unit.posture_leg == PostureLeg::Approach
           && (unit.stance == Stance::Fetch || unit.stance == Stance::Deploy
               || unit.stance == Stance::Repair);
}

/// G166: THE LEASH IS NEVER PASSED ON THE WAY EITHER. Called every tick for a worker at work on
/// `leash`: a route with a waypoint outside the leash (the way round a wall) is one it does not
/// take, and the work at the end of it is given up. A circle is convex, so a way whose waypoints
/// are all inside is inside. The goal's own tile is not asked: the goal is inside, by
/// `work_target`.
void keep_leash(const std::vector<Unit>& units, Unit& unit) noexcept {
    bool passes = !within_leash(unit, unit.x, unit.y);
    for (std::size_t i = unit.route.next;
         i + (unit.route.partial ? 0U : 1U) < unit.route.count && !passes; ++i) {
        const TileXY& at = unit.route.points.at(i);
        passes = !within_leash(unit, tile_centre_of(at.x), tile_centre_of(at.y));
    }
    if (!passes) {
        return;
    }
    const Unit* patient = unit.stance == Stance::Repair ? find_const(units, unit.target) : nullptr;
    give_up_place(unit, patient != nullptr ? tile_of(patient->x, patient->y)
                                           : tile_of(unit.guard_x, unit.guard_y));
    posture_halt(unit);
}

/// G166: how far ahead of itself a roaming worker is sent at a time, in tiles; how near the end of
/// that it is sent on; the least open way worth taking (a move of one tile is already arrived); and
/// how long one tile may hold it before it takes the next turn.
constexpr int kRoamLegTiles = 16;
constexpr int kRoamOnTiles = 5;
constexpr int kRoamLeastTiles = 2;
constexpr std::uint8_t kRoamHeldBeats = 10 * kTicksPerSecond / kThinkBeatTicks;

/// G166: the point `tiles` out from `unit` along (dx, dy), a heading scaled to `kHeadingScale`;
/// none when it is off the map.
[[nodiscard]] std::optional<ScootSpot> roam_point(const Unit& unit, std::int32_t dx,
                                                  std::int32_t dy, int tiles) noexcept {
    const std::int64_t length = static_cast<std::int64_t>(tiles) * Fixed::kOne;
    const std::int64_t x = unit.x.raw + (dx * length / kHeadingScale);
    const std::int64_t y = unit.y.raw + (dy * length / kHeadingScale);
    constexpr std::int64_t kEnd = static_cast<std::int64_t>(kMapTiles) * Fixed::kOne;
    if (x < 0 || y < 0 || x >= kEnd || y >= kEnd) {
        return std::nullopt;
    }
    return ScootSpot{Fixed::from_raw(static_cast<std::int32_t>(x)),
                     Fixed::from_raw(static_cast<std::int32_t>(y))};
}

/// G166: how many tiles, up to `most`, the unit can drive STRAIGHT along (dx, dy) from
/// where it stands: ground it may enter and edges it may climb, by the planner's own rule for a leg
/// (`route_leg_open`), and on the map.
[[nodiscard]] int open_way(const WorldGround& ground, const Unit& unit, std::int32_t dx,
                           std::int32_t dy, int most) noexcept {
    const TileXY here = tile_of(unit.x, unit.y);
    int open = 0;
    for (int tiles = 1; tiles <= most; ++tiles) {
        const std::optional<ScootSpot> at = roam_point(unit, dx, dy, tiles);
        if (!at.has_value() || !route_leg_open(ground, here, tile_of(at->x, at->y))) {
            break;
        }
        open = tiles;
    }
    return open;
}

/// G173: WHERE SAFETY IS (Harri: "away from the enemy or whatever"): from the nearest hostile on
/// the unit's OWN radar, or with none there from the place the hit came from
/// (`alarm_x/alarm_y`), straight on through the unit and out to the farthest tile it can drive to
/// in a straight line (`open_way`: standable and reached with no way round, which could lead past
/// the gun), at most `kSafetyTiles`. A line shut within `kPostureArriveTiles` is BLOCKED: a goal
/// that near is one it stands at already. Then 45 degrees left of it is tried, then right, then 90
/// left, then right; none when all five are blocked. Integers, and no draw.
[[nodiscard]] std::optional<ScootSpot> safety_from(const std::vector<Unit>& units, const Unit& unit,
                                                   const WorkField& field,
                                                   std::uint64_t seed) noexcept {
    std::int64_t d2 = 0;
    const Unit* hostile = nearest_contact(units, unit, seed, d2, [](const Unit&) { return true; });
    const std::int64_t from_x
        = hostile != nullptr ? hostile->x.raw : tile_centre_of(unit.alarm_x).raw;
    const std::int64_t from_y
        = hostile != nullptr ? hostile->y.raw : tile_centre_of(unit.alarm_y).raw;
    const std::int64_t dx = unit.x.raw - from_x;
    const std::int64_t dy = dx == 0 && unit.y.raw == from_y ? 1 : unit.y.raw - from_y;
    const std::array<std::array<std::int64_t, 2>, 5> ways{
        {{dx, dy}, {dx - dy, dy + dx}, {dx + dy, dy - dx}, {-dy, dx}, {dy, -dx}}};
    const WorldGround ground = ground_of(seed, units, field.terrain, unit, Fixed::zero());
    for (const auto& [way_x, way_y] : ways) {
        std::int32_t x = 0;
        std::int32_t y = 0;
        scale_heading(way_x, way_y, x, y);
        const int tiles = open_way(ground, unit, x, y, kSafetyTiles);
        if (tiles <= kPostureArriveTiles) {
            continue;
        }
        if (const std::optional<ScootSpot> goal = roam_point(unit, x, y, tiles)) {
            return goal;
        }
    }
    return std::nullopt;
}

/// G173: the unit's own MoveTo to safety (`safety_from`), as a flight. With nowhere to run it
/// stays: `Cornered` where it stood, and one that was already on a leg stops and takes the return
/// leg when its radar is clear.
void run_clear(const std::vector<Unit>& units, Unit& unit, const WorkField& field,
               std::uint64_t seed) noexcept {
    if (const std::optional<ScootSpot> goal = safety_from(units, unit, field, seed)) {
        apply_posted(unit, Stance::MoveTo, goal->x, goal->y, Fixed{}, Fixed{});
        unit.posture_leg = PostureLeg::Flee;
        return;
    }
    if (unit.posture_leg == PostureLeg::Flee || unit.posture_leg == PostureLeg::Return) {
        posture_halt(unit);
        unit.posture_leg = PostureLeg::Flee;
        return;
    }
    unit.posture_leg = PostureLeg::Cornered;
}

/// G166: `Movement::Roam` at the beat (Harri: "keep the last direction, and keep going that way.
/// When it gets to something unpassable, bounce in some repeatable way"). The worker drives
/// straight on in the heading it last moved in (one that never moved: away from its own base), a
/// leg of `kRoamLegTiles` at a time. Where the way ahead is shut -- ground it cannot enter, a
/// cliff, the edge of the map -- it turns 90 degrees LEFT, else RIGHT, else BACK, and keeps that
/// heading. A leg the mover refused, or ten seconds on one tile (`kRoamHeldBeats`), counts as shut:
/// no corner and no crowd holds it. SHUT IN ON ALL FOUR SIDES (a steep face that is only left on
/// the slant), it asks the planner for a way to the first of the four that has ground to stand on;
/// a no is not asked again until the ten seconds are up, for a no is a search of the whole map.
/// Integers, and no draw: the same battle bounces the same way.
void roam_step(const std::vector<Unit>& units, Unit& unit, const WorkField& field,
               std::uint64_t seed) noexcept {
    const TileXY here = tile_of(unit.x, unit.y);
    if (unit.roam_x == 0 && unit.roam_y == 0) {
        std::int64_t dx = unit.went_x;
        std::int64_t dy = unit.went_y;
        if (dx == 0 && dy == 0) {
            const std::array<int, 2>& base = field.bases.at(static_cast<std::size_t>(unit.side));
            dx = static_cast<std::int64_t>(unit.x.raw) - Fixed::from_int(base.at(0)).raw;
            dy = static_cast<std::int64_t>(unit.y.raw) - Fixed::from_int(base.at(1)).raw;
        }
        scale_heading(dx, dx == 0 && dy == 0 ? 1 : dy, unit.roam_x, unit.roam_y);
    }
    const bool under_way = unit.roam_beats != 0; // and not just come from its work
    const bool refused
        = under_way && unit.stance != Stance::MoveTo && unit.route.failure != RouteFailure::None;
    if (!under_way || unit.roam_tile != here) {
        unit.roam_tile = here;
        unit.roam_beats = 1;
    } else if (unit.roam_beats <= kRoamHeldBeats) {
        ++unit.roam_beats;
    }
    const bool held = unit.roam_beats > kRoamHeldBeats;
    const bool shut = refused || held;
    if (!shut && under_way && unit.stance == Stance::MoveTo
        && !within_tiles(unit, unit.guard_x, unit.guard_y, kRoamOnTiles)) {
        return; // the leg in hand has a way to go
    }
    const std::int32_t dx = unit.roam_x;
    const std::int32_t dy = unit.roam_y;
    const std::array<std::array<std::int32_t, 2>, 4> headings{
        {{dx, dy}, {-dy, dx}, {dy, -dx}, {-dx, -dy}}}; // on, left, right, back
    const WorldGround ground = ground_of(seed, units, field.terrain, unit, Fixed::zero());
    const auto drive = [&](std::size_t turn, const ScootSpot& goal) {
        if (turn != 0) {
            unit.roam_x = headings.at(turn).at(0);
            unit.roam_y = headings.at(turn).at(1);
            unit.roam_beats = 1;
        }
        apply_posted(unit, Stance::MoveTo, goal.x, goal.y, Fixed{}, Fixed{});
        unit.posture_leg = PostureLeg::Approach;
    };
    const std::size_t first = shut ? 1 : 0;
    for (std::size_t turn = first; turn < headings.size(); ++turn) {
        const auto [x, y] = headings.at(turn);
        const int tiles = open_way(ground, unit, x, y, kRoamLegTiles);
        const std::optional<ScootSpot> goal = roam_point(unit, x, y, tiles);
        if (tiles >= kRoamLeastTiles && goal.has_value()) {
            drive(turn, *goal);
            return;
        }
    }
    if (refused && !held) {
        return; // the planner has just said no: it is not asked again before the ten seconds are up
    }
    for (std::size_t turn = first; turn < headings.size(); ++turn) {
        const auto [x, y] = headings.at(turn);
        for (int tiles = kRoamLegTiles; tiles >= kRoamOnTiles; tiles /= 2) {
            const std::optional<ScootSpot> goal = roam_point(unit, x, y, tiles);
            if (goal.has_value()
                && standable(seed, units, goal->x.floor_int(), goal->y.floor_int())) {
                drive(turn, *goal);
                return;
            }
        }
    }
    posture_halt(unit); // nothing to drive to at all: it looks again next beat
    unit.roam_beats = 1;
    unit.posture_leg = PostureLeg::Approach;
}

/// G168: at the job an ORDER gave it, which its stance does not re-aim and only a flight breaks
/// off: a scavenger's `Deploy`, a truck's `Repair`.
[[nodiscard]] bool on_ordered_job(const Unit& unit) noexcept {
    return unit.posture_leg == PostureLeg::Free
           && ((unit.kind == UnitKind::Scavenger && unit.stance == Stance::Deploy)
               || (unit.kind == UnitKind::ServiceTruck && unit.stance == Stance::Repair));
}

/// G166: `seek`, `leash` and `hunt` (and G168 `retaliate`) for a WORKER, at the beat:
/// `approach_step` with `work_target` for its contact.
///   - AT WORK it stays at it: the pile is taken by `scavenge_step`, the pool by
///     `scavenger_deploy_step`, the patient mended by `service_repair_step`, and each ends its own
///     errand. A patient that has left its radar or its leash is let go. Work whose way was refused
///     is given up (`give_up_place`), or it would be planned to again every beat.
///   - With none in hand it takes the nearest (`work_target`), on its way home as well.
///   - With none to take: `hunt` roams (`roam_step`); `seek` and `leash` take THE RETURN LEG to
///     their post, and stand there.
/// A job an ORDER gave it (`on_ordered_job`) is not looked at: it is not re-aimed.
void work_step(std::vector<Unit>& units, Unit& unit, const WorkField& field,
               std::uint64_t seed) noexcept {
    const bool leashed = unit.posture == Posture::Leash;
    if (on_ordered_job(unit)) {
        return;
    }
    if (unit.posture_leg == PostureLeg::Free) {
        // An order's pool that was taken leaves it no post, and a post it cannot get to is none:
        // where it stands is where it works from.
        if (unit.post == PostKind::None
            || (leashed && unit.post == PostKind::Place && !within_leash(unit, unit.x, unit.y))) {
            post_where_it_stands(unit);
        }
    }
    if (at_work(unit)) {
        const Unit* patient = find_const(units, unit.target);
        if (unit.stance != Stance::Repair
            || (patient != nullptr && radar_reaches(unit, *patient)
                && (!leashed || within_leash(unit, patient->x, patient->y)))) {
            return;
        }
        posture_halt(unit);
    } else if (unit.posture_leg == PostureLeg::Approach && unit.stance == Stance::Idle
               && unit.roam_beats == 0 && unit.route.failure != RouteFailure::None) {
        give_up_place(unit, unit.route.goal);
        unit.route = Route{};
    }
    const bool strayed = leashed && !within_leash(unit, unit.x, unit.y);
    const WorkTarget target = strayed ? WorkTarget{} : work_target(units, unit, field, seed);
    if (target.stance != Stance::Idle) {
        unit.roam_beats = 0;
        if (target.pool != nullptr) {
            go_deploy(unit, *target.pool);
        } else if (target.pile != nullptr) {
            apply_posted(unit, Stance::Fetch, target.pile->x, target.pile->y, Fixed{}, Fixed{});
        } else {
            unit.stance = Stance::Repair; // as the order sets it
            unit.target = target.patient->id;
            unit.route.age = kRouteAgeFresh;
        }
        unit.posture_leg = PostureLeg::Approach;
        return;
    }
    if (movement_for(unit.kind, unit.posture) == Movement::Roam) {
        roam_step(units, unit, field, seed);
    } else if (unit.posture_leg == PostureLeg::Approach) {
        begin_return(unit);
    } else if (unit.posture_leg == PostureLeg::Return) {
        return_step(unit);
    }
}

/// G167: how far from the spot it wants, in tiles each way, a defending worker looks for ground to
/// stand on when that spot is blocked. Past it there is none: it stays where it is.
constexpr int kDefendSearchTiles = 6;

/// G167: the posture beats a defending worker's friend goes unhit before a hit on another takes the
/// worker off it: ten seconds, longer than any gun takes to reload.
constexpr std::uint8_t kWardQuietBeats = 10 * kTicksPerSecond / kThinkBeatTicks;

/// G167: WHERE A WORKER ON `defend` STANDS (Harri: the truck goes "behind vehicles with weapons so
/// they can keep firing"; scavengers "in the middle of the firefight to draw fire"). THE ONE RULE,
/// the kind choosing the side, on the line from the THREAT (the tile the friend was hit from)
/// through the FRIEND:
///   - a SERVICE TRUCK: BEHIND, past the friend, at the mending approach distance
///     (`kServiceRepairApproachTiles`);
///   - a SCAVENGER: BETWEEN, half way from the friend to the threat.
/// It is the middle of a tile. One that is not `standable`, or that the rounding put on the other
/// side of the friend, gives way to the nearest that is standable and on the same side, within
/// `kDefendSearchTiles`; none when there is none, or when friend and threat are on one spot.
[[nodiscard]] std::optional<ScootSpot> defend_spot(const std::vector<Unit>& units, const Unit& unit,
                                                   const Unit& ward, TileXY threat,
                                                   std::uint64_t seed) noexcept {
    const std::int64_t away_x = static_cast<std::int64_t>(ward.x.raw) - tile_center(threat.x).raw;
    const std::int64_t away_y = static_cast<std::int64_t>(ward.y.raw) - tile_center(threat.y).raw;
    const std::int64_t gap = isqrt((away_x * away_x) + (away_y * away_y));
    if (gap == 0) {
        return std::nullopt;
    }
    const bool behind = unit.kind == UnitKind::ServiceTruck;
    const std::int64_t out
        = behind ? std::int64_t{kServiceRepairApproachTiles} * Fixed::kOne : -gap / 2;
    const std::int64_t want_x = ward.x.raw + (away_x * out / gap);
    const std::int64_t want_y = ward.y.raw + (away_y * out / gap);
    const auto middle
        = [](int tile) { return (std::int64_t{tile} * Fixed::kOne) + (Fixed::kOne / 2); };
    const auto fits = [&](int x, int y) {
        const std::int64_t past
            = ((middle(x) - ward.x.raw) * away_x) + ((middle(y) - ward.y.raw) * away_y);
        return (behind ? past > 0 : past < 0) && standable(seed, units, x, y);
    };
    const int tx = static_cast<int>(want_x >> Fixed::kShift);
    const int ty = static_cast<int>(want_y >> Fixed::kShift);
    std::optional<Coord> best;
    if (fits(tx, ty)) {
        best = Coord{tx, ty};
    } else {
        std::int64_t best_d2 = 0;
        for (int y = ty - kDefendSearchTiles; y <= ty + kDefendSearchTiles; ++y) {
            for (int x = tx - kDefendSearchTiles; x <= tx + kDefendSearchTiles; ++x) {
                const std::int64_t dx = middle(x) - want_x;
                const std::int64_t dy = middle(y) - want_y;
                const std::int64_t d2 = (dx * dx) + (dy * dy);
                if ((!best.has_value() || d2 < best_d2) && fits(x, y)) { // ties keep the first
                    best = Coord{x, y};
                    best_d2 = d2;
                }
            }
        }
    }
    if (!best.has_value()) {
        return std::nullopt;
    }
    return ScootSpot{tile_centre_of(best->x), tile_centre_of(best->y)};
}

/// G167: `defend` for a WORKER (`shields`), at the beat. `posture_hits` names the friend
/// (`Unit::ward`) and the place it was hit from; this drives to `defend_spot` and keeps it.
///   - THE SPOT IS CHOSEN AGAIN only when the alarm is up (a new friend, or a new place it is hit
///     from) or the friend is more than two tiles from where it was, and driven to only when it is
///     another tile.
///   - STANDING, a truck turns to its friend while that one is hurt (`aim_truck`, G195: it drove
///     past it and faces away), and the mending is `service_repair_step`'s.
///   - A friend that is dead or off its radar is let go: it stops, and waits for the next.
///   - With its OWN radar clear, once there, it takes THE RETURN LEG.
/// A job an ORDER gave it (`on_ordered_job`) is not left.
void defend_step(const std::vector<Unit>& units, Unit& unit, std::uint64_t seed) noexcept {
    if (on_ordered_job(unit)) {
        unit.alarm = false;
        unit.ward = UnitId{};
        return;
    }
    if (unit.posture_leg == PostureLeg::Free && unit.post == PostKind::None) {
        post_where_it_stands(unit);
    }
    if (unit.ward.valid() && unit.ward_beats < kWardQuietBeats) {
        ++unit.ward_beats;
    }
    const Unit* ward = find_const(units, unit.ward);
    if (ward != nullptr && (!ward->alive || !radar_reaches(unit, *ward))) {
        ward = nullptr;
    }
    if (ward == nullptr) {
        unit.ward = UnitId{};
        unit.alarm = false;
        if (unit.posture_leg == PostureLeg::Approach && unit.stance != Stance::Idle) {
            posture_halt(unit);
        }
    } else if (unit.alarm || !within_tiles(*ward, unit.ward_x, unit.ward_y, kPostureArriveTiles)) {
        unit.alarm = false;
        unit.ward_x = ward->x;
        unit.ward_y = ward->y;
        const TileXY threat{static_cast<std::uint8_t>(unit.alarm_x),
                            static_cast<std::uint8_t>(unit.alarm_y)};
        const std::optional<ScootSpot> spot = defend_spot(units, unit, *ward, threat, seed);
        // On its way there, there, or refused the way there: the same tile is not sent for again.
        const bool in_hand
            = unit.posture_leg == PostureLeg::Approach
              && (unit.stance == Stance::MoveTo || unit.route.failure != RouteFailure::None
                  || within_tiles(unit, unit.guard_x, unit.guard_y, kPostureArriveTiles));
        if (!spot.has_value()) {
            posture_halt(unit);
        } else if (!in_hand || tile_of(unit.guard_x, unit.guard_y) != tile_of(spot->x, spot->y)) {
            apply_posted(unit, Stance::MoveTo, spot->x, spot->y, Fixed{}, Fixed{});
        }
        unit.posture_leg = PostureLeg::Approach;
        return;
    }
    if (unit.posture_leg == PostureLeg::Return) {
        return_step(unit);
        return;
    }
    if (unit.posture_leg != PostureLeg::Approach) {
        return;
    }
    const bool there = unit.stance != Stance::MoveTo
                       || within_tiles(unit, unit.guard_x, unit.guard_y, kPostureArriveTiles);
    std::int64_t d2 = 0;
    if (there
        && nearest_contact(units, unit, seed, d2, [](const Unit&) { return true; }) == nullptr) {
        begin_return(unit);
    }
}

/// G125: whether the posture step may act on this unit now. Its own errand (any leg but `Free`),
/// or nothing of its own: Idle; guarding its post, once there; a scavenger's Deploy on its pool
/// (the posted scavenger: only a hit moves it) and G168 a truck's Repair, or a truck sent to mend
/// would never run. Anything else is something the unit is working
/// (an order the sim began, a fetch) and the posture leaves it alone.
[[nodiscard]] bool free_to_act(const Unit& unit) noexcept {
    if (unit.posture_leg != PostureLeg::Free) {
        return true;
    }
    switch (unit.stance) {
    case Stance::Idle:
        return true;
    case Stance::GuardAt:
        return unit.post == PostKind::Guard && unit.guard_x == unit.post_x
               && unit.guard_y == unit.post_y
               && within_tiles(unit, unit.post_x, unit.post_y, kPostureArriveTiles);
    case Stance::Deploy:
        return unit.kind == UnitKind::Scavenger;
    case Stance::Repair:
        return unit.kind == UnitKind::ServiceTruck;
    default:
        return false;
    }
}

/// G124/G125: THE POSTURES THAT MOVE (`posture.hpp`), once a beat per unit (`kThinkBeatTicks`,
/// phased by id as the guns are), ascending id, after the orders and before the mover. A unit acts
/// only when the posture it acts on (`acting_posture`) moves its kind (`posture_governs`), nobody
/// drives it, no order holds it (`PostureLeg::Ordered`) and it is free to (`free_to_act`). An
/// approach row runs `approach_step`, a flee row `flee_step`, a worker's `seek`, `leash` and
/// `hunt` `work_step` (G166) and its `defend` `defend_step` (G167). The contacts are the unit's OWN
/// radar (`on_own_radar`), never its side's knowledge, so one scout's sighting does not wake every
/// tank on the board. Integers only; nothing here reads a clock, and a battle with every unit
/// `stand` and no scavenger shot to a quarter on its way to a pool runs none of it.
void posture_step(std::vector<Unit>& units, std::uint64_t seed, std::uint32_t tick, UnitId driven,
                  const WorkField& field) noexcept {
    for (Unit& unit : units) {
        if (has_work(unit.kind) && (unit.vx.raw != 0 || unit.vy.raw != 0)) {
            unit.went_x = unit.vx.raw; // G166: the way it went last tick, for a hunt to keep
            unit.went_y = unit.vy.raw;
        }
        if (unit.kind == UnitKind::DeployedScavenger && holds_return_state(unit)) {
            clear_return_state(unit); // deployed for good: it will never move again
        }
        if (!unit.alive || unit.id == driven || unit.posture_leg == PostureLeg::Ordered) {
            continue;
        }
        const Posture posture = acting_posture(unit);
        if (posture == Posture::Stand || !posture_governs(unit.kind, posture)
            || under_construction(unit)) {
            continue;
        }
        if (posture == Posture::Leash && works_by_stance(unit) && at_work(unit)) {
            keep_leash(units, unit);
        }
        if ((static_cast<std::uint64_t>(tick) + unit.id.value)
                % static_cast<std::uint64_t>(kThinkBeatTicks)
            != 0) {
            continue;
        }
        if (unit.stance == Stance::Build) {
            // G173: AN ORDER OUTRANKS A STANCE, and `Place` is one that leaves the hull's legs
            // alone (`orders_the_hull`): a run under way is over, or its return leg would walk the
            // builder off its site; and where it built is the spot it comes back to from now on.
            unit.posture_leg = PostureLeg::Free;
            unit.post = PostKind::None;
        }
        if (!free_to_act(unit)) {
            // G165: a worker on its default is under an order: what hits it on the way is not kept
            // to be run from once it has arrived. A trip to a pile is its own idea: that hit waits.
            if (on_kind_default(unit) && unit.stance != Stance::Fetch) {
                unit.flee = false;
            }
            if (shields(unit.kind, posture)) { // G167: nor a friend's
                unit.alarm = false;
                unit.ward = UnitId{};
            }
            continue;
        }
        const PostureRow& row = posture_row(posture);
        if (row.movement == Movement::Flee) {
            flee_step(units, unit, row, field, seed);
        } else if (works_on(unit.kind, posture)) {
            work_step(units, unit, field, seed);
        } else if (shields(unit.kind, posture)) {
            defend_step(units, unit, seed);
        } else {
            approach_step(units, unit, row, seed, field.bases);
        }
    }
}

/// G127: THE ONE PREDICATE A HIT IS READ BY. A hit counts -- for a posture's `damaged` and
/// `ally_damaged` (`posture_hits`), for the reveal of whoever fired it (G88, `refresh_sight`), and
/// for a side's plan waiting on `when = "attacked"` (`tally_hits`) -- when both the victim and the
/// shooter are in the unit table and they are on DIFFERENT sides. A friend's stray bolt is not an
/// attack on anyone.
[[nodiscard]] bool hostile_hit(const Unit* victim, const Unit* shooter) noexcept {
    return victim != nullptr && shooter != nullptr && shooter->side != victim->side;
}

/// One more, saturating.
void count_one(std::uint32_t& tally) noexcept {
    tally += tally == std::numeric_limits<std::uint32_t>::max() ? 0U : 1U;
}

/// G127: THE SIDE WAS HIT. Every hostile hit of this step (`hostile_hit`, every damage path's
/// record in `impacts`) adds one to the victim's side's tally, saturating. A kill is a hit. Read by
/// the side's commander (`Observation::hits_taken`), which compares it with the tally it last saw.
///
/// G162: the same records say what else a plan may wait on. A hostile hit on a BUILDING, or on the
/// Lung that is part of one, is a `base_hits`. A hit that left its victim nothing is a death
/// (`destroyed`) whoever fired it, a friend's stray bolt included: the unit is as dead. A Lung is a
/// component, in no commander's view, so its loss is no unit's death.
void tally_hits(const std::vector<Unit>& units, const std::vector<Impact>& impacts,
                std::array<std::uint32_t, 2>& hits_taken,
                std::array<SideTally, 2>& tallies) noexcept {
    for (const Impact& impact : impacts) {
        const Unit* victim = find_const(units, impact.victim);
        if (victim == nullptr) {
            continue;
        }
        const auto side = static_cast<std::size_t>(victim->side);
        const bool lung = victim->kind == UnitKind::PowerLung;
        if (impact.victim_hp == 0 && !lung) {
            count_one(tallies.at(side).destroyed);
        }
        if (!hostile_hit(victim, find_const(units, impact.shooter))) {
            continue;
        }
        count_one(hits_taken.at(side));
        if (lung || has_footprint(victim->kind)) {
            count_one(tallies.at(side).base_hits);
        }
    }
}

/// G167: A HIT ON A FRIEND of `unit`, a worker on `defend`, from the tile (`from_x`, `from_y`): the
/// friend (`Unit::ward`), the threat's place and the alarm, for its next beat. The friend must be
/// ARMED and alive. The one it stands by already is kept until it is dead, off its radar or unhit
/// for ten seconds (`kWardQuietBeats`), or two fights at once would have it drive to and fro; and a
/// hit on that friend from the place it knows is no news.
void ward_hit(const std::vector<Unit>& units, Unit& unit, const Unit& victim, std::int16_t from_x,
              std::int16_t from_y) noexcept {
    if (!victim.alive || !is_armed(victim.kind)) {
        return;
    }
    if (unit.ward == victim.id) {
        unit.ward_beats = 0;
        if (unit.alarm_x == from_x && unit.alarm_y == from_y) {
            return;
        }
    } else if (const Unit* ward = find_const(units, unit.ward); ward != nullptr && ward->alive
                                                                && unit.ward_beats < kWardQuietBeats
                                                                && radar_reaches(unit, *ward)) {
        return;
    }
    unit.ward = victim.id;
    unit.ward_beats = 0;
    unit.alarm = true;
    unit.alarm_x = from_x;
    unit.alarm_y = from_y;
}

/// G125: THE HITS A POSTURE ANSWERS, read off the step's own record of every hit (`impacts`, the
/// one hook every damage path writes, as G88's reveal reads it), after the damage. For each hit by
/// an enemy whose shooter still stands, the PLACE IT CAME FROM is the shooter's tile as the bolt
/// landed:
///   - the victim, if it acts on `damaged` and approaches (`retaliate`), is PROVOKED for good and
///     given the place as its alarm;
///   - the victim, if it acts on a flee row, is told to run (`Unit::flee`) when the hit left its
///     hull at or below its `flee_on` (`hull_at_or_below`, integers), and G173: one that runs from
///     the hostile (`runs_from_hostile`) keeps the place;
///   - every friend of the victim acting on `ally_damaged` (`defend`) that has the victim ON ITS
///     OWN RADAR (`on_own_radar`, never the side's knowledge) is given the place as its alarm.
///     G167: a worker among them (`shields`) is given the friend too, and only an ARMED one that
///     lived (`ward_hit`).
/// Nothing reads a clock. Ascending impact order, so two hits in a tick leave the later's place.
void posture_hits(std::vector<Unit>& units, const std::vector<Impact>& impacts,
                  std::uint64_t seed) noexcept {
    if (impacts.empty()) {
        return;
    }
    const bool defenders = std::any_of(units.begin(), units.end(), [](const Unit& u) {
        return u.alive && u.posture != Posture::Stand
               && posture_row(u.posture).trigger == Trigger::AllyDamaged;
    });
    for (const Impact& impact : impacts) {
        Unit* victim = find_mut(units, impact.victim);
        const Unit* shooter = find_const(units, impact.shooter);
        if (!hostile_hit(victim, shooter)) {
            continue;
        }
        const auto from_x
            = static_cast<std::int16_t>(std::clamp(shooter->x.floor_int(), 0, kMapTiles - 1));
        const auto from_y
            = static_cast<std::int16_t>(std::clamp(shooter->y.floor_int(), 0, kMapTiles - 1));
        const Posture posture = acting_posture(*victim);
        if (victim->alive && posture != Posture::Stand && posture_governs(victim->kind, posture)) {
            const PostureRow& row = posture_row(posture);
            // G168: a worker on `retaliate` is at its work already: no hit sends it anywhere.
            if (row.trigger == Trigger::Damaged && row.movement == Movement::Approach
                && !works_on(victim->kind, posture)) {
                victim->provoked = true; // THE LATCH: for the battle
                victim->alarm = true;
                victim->alarm_x = from_x;
                victim->alarm_y = from_y;
            }
            if (row.movement == Movement::Flee
                && hull_at_or_below(impact.victim_hp, profile(victim->kind).hp, victim->flee_on)) {
                victim->flee = true;
                if (runs_from_hostile(victim->kind)) { // G173: a long shot is run from all the same
                    victim->alarm_x = from_x;
                    victim->alarm_y = from_y;
                }
            }
        }
        if (!defenders) {
            continue;
        }
        for (Unit& friend_unit : units) {
            if (!friend_unit.alive || friend_unit.side != victim->side
                || friend_unit.id == victim->id || friend_unit.posture == Posture::Stand
                || posture_row(friend_unit.posture).trigger != Trigger::AllyDamaged
                || friend_unit.posture_leg == PostureLeg::Ordered
                || !on_own_radar(friend_unit, *victim, seed)) {
                continue;
            }
            if (shields(friend_unit.kind, friend_unit.posture)) {
                if (shooter->alive) { // a dead gun's last bolt names no threat
                    ward_hit(units, friend_unit, *victim, from_x, from_y);
                }
                continue;
            }
            friend_unit.alarm = true;
            friend_unit.alarm_x = from_x;
            friend_unit.alarm_y = from_y;
        }
    }
}

} // namespace

Sim Sim::create(const Scenario& scenario) {
    Sim sim;
    sim.scenario_ = scenario;
    if (std::any_of(scenario.objectives.begin(), scenario.objectives.end(),
                    [](const Objective& objective) { return objective.mission; })) {
        sim.banked_.assign(scenario.objectives.size(), 0);
    }
    sim.ore_.at(static_cast<std::size_t>(Side::Player)) = scenario.start_ore;
    sim.ore_.at(static_cast<std::size_t>(Side::Enemy)) = scenario.start_ore_enemy;
    sim.units_.reserve(scenario.spawns.size());
    for (const Spawn& spawn : scenario.spawns) {
        // Out-of-range spawns are clamped onto the map rather than rejected: total, not UB.
        const int x = std::clamp(spawn.tile_x, 0, kMapTiles - 1);
        const int y = std::clamp(spawn.tile_y, 0, kMapTiles - 1);
        const std::span<const Unit> placed{sim.units_};
        Coord tile{};
        Footprint site{};
        if (has_footprint(spawn.kind)) {
            // A building is placed whole: its north-west tile is the wish, or the nearest one whose
            // square is clear, and it stands at that square's centre.
            const FootprintSize size = footprint_of(spawn.kind);
            const Coord corner = nearest_where(x, y, [&scenario, placed, size](int tx, int ty) {
                return building_fits(scenario.seed, placed, size, tx, ty);
            });
            site = footprint_at(size, corner.x, corner.y);
            tile = Coord{site.centre_x(), site.centre_y()};
        } else {
            tile = nearest_passable(scenario.seed, placed, x, y);
        }
        sim.units_.push_back(
            fresh_unit(sim.next_id_++, spawn.kind, spawn.side, tile, spawn.weapon));
        sim.units_.back().leash_raw = spawn.leash_raw; // G125, the scenario's, like the posture
        take_flee_on(sim.units_.back(), spawn.flee_on.value_or(default_flee_on(spawn.kind)));
        sim.units_.back().target_choice = spawn.target_choice;
        if (has_footprint(spawn.kind)) {
            centre_on_footprint(sim.units_.back(), site);
        }
        if (spawn.hp != 0) {
            sim.units_.back().hp = std::min(spawn.hp, sim.units_.back().hp);
        }
        if (spawn.kind == UnitKind::ServiceTruck) {
            face_along(sim.units_.back(), spawn.face_x, spawn.face_y);
        }
        // G124/G125/G126: the scenario's stance, and its post where it stands, through THE ONE
        // SETTER the stance menu's order uses (`orders::SetPosture`). G165: none written, its
        // kind's.
        take_posture(sim.units_.back(), spawn.posture.value_or(default_posture(spawn.kind)),
                     spawn.posture_written);
    }
    // N3: every structure that STANDS from the first tick comes with its Lung, appended after every
    // spawn so no spawned unit's id moves.
    const std::size_t spawned = sim.units_.size();
    for (std::size_t i = 0; i < spawned; ++i) {
        if (needs_lung(sim.units_.at(i).kind) && !under_construction(sim.units_.at(i))) {
            const Unit host = sim.units_.at(i);
            build_lung_into(sim.units_, sim.next_id_, host);
        }
    }
    // C0: the ground the battle starts on. The scenario placed it as a pure function of its seed;
    // it settles here because settling needs the units that now stand on the map (a piece under a
    // hull is invisible and unfetchable at once).
    sim.scraps_ = scenario.scrap;
    // G103: a building a scenario spawns is solid from the first tick, so what lies under it is
    // swept by the deploy rule (`sweep_deploy_ground`), in spawn order, before the settle. A piece
    // with no tile within reach is destroyed, as under a deploy; the settle after only deals with
    // craters.
    for (const Unit& built : sim.units_) {
        if (has_footprint(built.kind) && !sim.scraps_.empty()) {
            sweep_deploy_ground(sim.scraps_, scenario.seed, sim.units_, footprint_around(built));
        }
    }
    settle_litter(sim.scraps_, 0, scenario.seed, sim.units_, -1, -1);
    // G109: a neutral pile is laid after everything above (so a file with none is untouched) and
    // settled ALONE, from its own tile: each piece lands where a hauler could drive to from the
    // pile, the rule a wreck's pieces keep, so no piece is left on an island of craters.
    for (std::size_t i = 0; i < scenario.piles.size(); ++i) {
        const ScrapPile& pile = scenario.piles.at(i);
        const std::size_t first = sim.scraps_.size();
        lay_pile(sim.scraps_, scenario.seed, static_cast<int>(i), pile.x, pile.y, pile.count);
        settle_litter(sim.scraps_, first, scenario.seed, sim.units_, pile.x, pile.y);
    }
    sim.refresh_sight();
    return sim;
}

void Sim::refresh_sight() {
    if (!scenario_.sight) {
        return; // the model is off: no side's knowledge is kept, and nothing below runs
    }
    // G88: whoever hurt a unit this step is revealed to the hurt unit's side. `impacts_` is every
    // damage path's record (a bolt, its splash, a bouncer's pulse), so one hook covers them all.
    std::array<std::vector<UnitId>, 2> revealed;
    for (const Impact& impact : impacts_) {
        const Unit* victim = find_const(units_, impact.victim);
        const Unit* shooter = find_const(units_, impact.shooter);
        if (!hostile_hit(victim, shooter)) {
            continue; // (a friend's stray bolt tells nobody anything)
        }
        revealed.at(static_cast<std::size_t>(victim->side)).push_back(shooter->id);
    }
    for (const Side side : {Side::Player, Side::Enemy}) {
        knowledge_.at(static_cast<std::size_t>(side))
            .update(units_, side, tick_, revealed.at(static_cast<std::size_t>(side)));
    }
}

void Sim::enqueue(const Order& order) {
    // The generic command channel: the human's input layer, a replay being replayed, and an AI all
    // arrive here. The sim has no idea WHO is issuing, so it must not filter by side -- ownership
    // is the commander's responsibility. Filtering here silently killed the enemy commander.
    if (!order_is_valid(units_, scenario_.pools, order, scenario_.seed)) {
        return;
    }
    // A PLACEMENT the bank cannot pay for is refused here, so it never reaches the log. (Two
    // placements enqueued in one tick are each judged against the bank as it stands now; the
    // apply step weighs them in turn, and the second is refused whole if the first spent the
    // scrap -- the replay applies the same rule, so the battle is the same.)
    if (const auto* placed = std::get_if<orders::Place>(&order.payload)) {
        const Side side = find_const(units_, order.unit)->side;
        if (ore_.at(static_cast<std::size_t>(side)) < spec_of(placed->kind).cost()) {
            return;
        }
        // G156: a placement this builder was given earlier in the tick makes it busy, though the
        // table does not show the site yet; the second is refused here, out of the log.
        if (std::any_of(pending_.begin(), pending_.end(), [&order](const Order& earlier) {
                return earlier.unit == order.unit
                       && std::holds_alternative<orders::Place>(earlier.payload);
            })) {
            return;
        }
    }
    // A build is judged against the queue AS IT WILL BE when this order is applied: the builds
    // already pending for the same producer are laid onto a copy first. Without that, the second
    // of two conflicting orders enqueued in one tick passed here, was dropped when applied, and
    // had already reached the log -- and so the replay -- as an order the sim never took.
    if (const auto* build = std::get_if<orders::Build>(&order.payload)) {
        BuildQueue queue = find_const(units_, order.unit)->queue;
        for (const Order& earlier : pending_) {
            const auto* before = std::get_if<orders::Build>(&earlier.payload);
            if (before != nullptr && earlier.unit == order.unit
                && build_fits(queue, before->kind, before->batch,
                              mount_of(before->kind, before->weapon))) {
                // A lone build's id is above every token, so any stand-in above them matches none.
                queue.entries.at(queue.count)
                    = BuildEntry{before->kind, before->batch != 0 ? before->batch : kFirstLoneBatch,
                                 mount_of(before->kind, before->weapon)};
                ++queue.count;
            }
        }
        if (!build_fits(queue, build->kind, build->batch, mount_of(build->kind, build->weapon))) {
            return;
        }
    }
    pending_.push_back(order);
    log_.push_back(Command{tick_, order});
}

void Sim::step(StepTimings* timings) {
    // N7: the phase clock. With no `timings` it reads no clock and does nothing.
    using Clock = std::chrono::steady_clock;
    const bool timed = timings != nullptr;
    Clock::time_point lap_start{};
    Clock::time_point step_start{};
    if (timed) {
        *timings = StepTimings{};
        timings->projectiles_in = projectiles_.size();
        for (const Unit& unit : units_) {
            timings->units_alive += unit.alive ? 1U : 0U;
        }
        step_start = Clock::now();
        lap_start = step_start;
    }
    const auto lap = [&](std::int64_t StepTimings::* field) {
        if (timed) {
            const Clock::time_point now = Clock::now();
            timings->*field
                += std::chrono::duration_cast<std::chrono::nanoseconds>(now - lap_start).count();
            lap_start = now;
        }
    };
    // THE TRACE (G30): off, this is one test of a bool. On, each traced unit's record is begun here
    // (where it stood) and finished where the tick ends; nothing in between reads it.
    const bool tracing = static_cast<bool>(trace_sink_) && tick_ >= trace_from_;
    std::vector<UnitTick> traced;
    if (tracing) {
        traced.resize(units_.size());
        for (std::size_t i = 0; i < units_.size(); ++i) {
            traced[i].moved_x = units_[i].x.raw;
            traced[i].moved_y = units_[i].y.raw;
        }
    }
    // 1. orders, in the order enqueued.
    shots_.clear();
    // A turret that has not moved yet this tick has been still one tick longer; any move below
    // (a strafe in this step's orders, or the mover) puts it back to zero.
    for (Unit& unit : units_) {
        if (unit.kind == UnitKind::Turret && unit.still_ticks < kMountTicks
            && unit.unmount_ticks == 0) {
            ++unit.still_ticks;
        }
    }
    // THE STRAFE IS DRIVING (G6): a Strafe moves its unit HERE, among the orders, before the mover
    // runs, so what each unit was carried by its orders is noted, by id, for the press below -- a
    // strafing hover drives under its own power as much as a driven one does, and must feel the
    // slope the same way (heading and ground), not stand on its brakes.
    struct Before {
        UnitId id;
        std::int32_t x;
        std::int32_t y;
    };
    std::vector<Before> before_orders;
    before_orders.reserve(units_.size());
    for (const Unit& unit : units_) {
        before_orders.push_back(Before{unit.id, unit.x.raw, unit.y.raw});
    }
    for (const Order& order : pending_) {
        apply_order(units_, projectiles_, shots_, driven_, lone_batches_, next_id_, ore_, scraps_,
                    scenario_.pools, scenario_.volumes, order, scenario_.seed,
                    scenario_.store_capacity);
    }
    pending_.clear();
    std::vector<Step> strafed(units_.size());
    for (std::size_t i = 0; i < before_orders.size() && i < units_.size(); ++i) {
        if (units_[i].id == before_orders[i].id) {
            strafed[i] = Step{static_cast<std::int64_t>(units_[i].x.raw) - before_orders[i].x,
                              static_cast<std::int64_t>(units_[i].y.raw) - before_orders[i].y};
        }
    }
    lap(&StepTimings::orders_ns);

    // 1b. THE POSTURES (G124): after the orders, so an order given this tick outranks them, and
    //     before the mover, so an errand posted here is driven this very tick.
    posture_step(units_, scenario_.seed, tick_, driven_,
                 WorkField{&scraps_, &scenario_.pools, scenario_.volumes, scenario_.bases, ore_,
                           scenario_.store_capacity});

    // 2. movement, ascending id (units_ is stored in id order).
    const std::uint64_t seed = scenario_.seed;
    for (Unit& unit : units_) {
        if (!unit.alive) {
            continue;
        }
        const auto slot = static_cast<std::size_t>(&unit - units_.data());
        const bool watched = tracing && (!trace_only_.valid() || unit.id == trace_only_);
        meter_.refusals = watched ? &traced[slot].refusals : nullptr;
        meter_.tick = tick_;
        meter_.build_notes = &build_sink_;
        meter_.deploy_notes = &deploy_sink_;
        const std::uint32_t plans_before = meter_.plans;
        // The deploy, before the mover: it may stand the recycler still, or turn it into a
        // building that does not move at all.
        // A unit held by an errand of its own this tick does not roll on (G7): its roll is spent.
        const auto held = [](Unit& u) {
            u.roll_vx = Fixed::zero();
            u.roll_vy = Fixed::zero();
            u.way = HelmWay{}; // nor does a driven one keep its way on (G154)
        };
        // G180: in the way of a building about to stand here, it steps aside before anything it was
        // told, a count of its own included. (A deployed turret comes down first, just below.)
        if (unit.aside.walking && unit.kind != UnitKind::DeployedTurret && !airborne(unit)
            && step_aside(units_, ground_of(seed, units_, scenario_.volumes, unit, Fixed::zero()),
                          profile(unit), unit, unit.id == driven_)) {
            held(unit);
            continue;
        }
        if (unit.kind == UnitKind::Recycler
            && deploy_step(units_, scraps_, unit, seed, tick_, &deploy_sink_)) {
            held(unit);
            continue;
        }
        if (unit.kind == UnitKind::Scavenger
            && scavenger_deploy_step(units_, scenario_.pools, unit, tick_, &deploy_sink_)) {
            held(unit);
            continue;
        }
        if (is_turret(unit.kind)
            && turret_deploy_step(units_, scraps_, unit, seed, tick_, &deploy_sink_)) {
            held(unit);
            continue;
        }
        if (recycle_step(units_, scraps_, unit, ore_, scenario_.store_capacity, seed)) {
            held(unit);
            continue;
        }
        if (unit.kind == UnitKind::Constructor && build_step(units_, unit)) {
            held(unit);
            continue;
        }
        // Asked afresh for each unit, so a recycler that deployed earlier in this very loop is
        // already in the way of every unit after it.
        // IN THE AIR (M5, G8) -- a jump or a fall (`rise`): its height is its own. A fall goes on
        // at the speed it left the ground with (`glide`), a jump is steered as M5 made it, and
        // neither is pressed; the tick it lands is still a tick of the flight.
        const WorldGround plain = ground_of(seed, units_, scenario_.volumes, unit, Fixed::zero());
        const std::int64_t own_height = airborne(unit) ? rise(plain, unit) : 0;
        const bool aloft = airborne(unit); // still in the air after the rise: moves as a flight
        // The ground the unit MOVES over answers at its height; the one it PLANS over (a route)
        // is the ground at height zero, so a unit on the ground plans round a wall it would
        // otherwise try to jump, and one in the air plans nothing (`steer`).
        const WorldGround& ground = plain;
        const WorldGround flight = ground_of(seed, units_, scenario_.volumes, unit, unit.lift);
        const UnitProfile prof = profile(unit);
        // Scavenging, before the mover: it takes from where the unit stands and sets no goal (C2).
        if (unit.kind == UnitKind::Scavenger) {
            // G168: THE RULE (`work_from`). Only a scavenger whose work is its own to find chooses
            // here (G166: and one he drives does, whatever its stance); any other finishes the trip
            // it is on.
            const WorkFrom from = work_from(unit);
            const bool chooses
                = from == WorkFrom::Auto || (from == WorkFrom::Stance && unit.id == driven_);
            if (chooses) {
                auto_deploy_step(units_, scenario_.pools, scraps_, unit, tick_);
            }
            scavenge_step(scraps_, units_, ore_, collected_, unit, tick_,
                          store_capacity(units_, unit.side, scenario_.store_capacity), seed,
                          chooses, &scavenge_sink_);
        }
        if (!prof.mobile) {
            unit.vx = Fixed::zero();
            unit.vy = Fixed::zero();
            held(unit);
            continue;
        }
        if (aloft && unit.falling) {
            glide(flight, unit); // a fall: its own speed, nothing steers it
            settle(plain, unit, own_height);
            continue;
        }
        // G164: inside another unit's solid body, it walks out before it does what it was told.
        if (!aloft && walk_out(units_, ground, prof, unit, unit.id == driven_)) {
            held(unit);
            continue;
        }
        const Clock::time_point steer_from = timed ? Clock::now() : Clock::time_point{};
        steer(units_, unit, prof, ground, meter_, unit.id == driven_);
        if (timed) {
            timings->steer_ns
                += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - steer_from)
                       .count();
        }
        // G178: parked where a friend is about to deploy, it steps off.
        if (!aloft && step_off_pool(units_, ground, prof, unit, unit.id == driven_)) {
            held(unit);
            continue;
        }
        if (watched) {
            UnitTick& record = traced[slot];
            record.replanned = meter_.plans != plans_before;
            record.mover_asked = unit.vx.raw != 0 || unit.vy.raw != 0;
            if (unit.route.following() && !airborne(unit)) {
                record.leg = route_leg_open(ground, tile_of(unit.x, unit.y),
                                            unit.route.points.at(unit.route.next))
                                 ? 1
                                 : 0;
            }
        }
        // The ground of the tick: where the unit stood before it drove, strafe included -- the
        // press reads it (`press`).
        const auto index = static_cast<std::size_t>(&unit - units_.data());
        const Step strafe = index < strafed.size() ? strafed[index] : Step{};
        const Fixed from_x = Fixed::from_raw(static_cast<std::int32_t>(unit.x.raw - strafe.dx));
        const Fixed from_y = Fixed::from_raw(static_cast<std::int32_t>(unit.y.raw - strafe.dy));
        if (!(unit.kind == UnitKind::Turret && !turret_may_move(unit))) {
            move(units_, flight, prof, unit, meter_, unit.id == driven_);
        }
        if (unit.vx.raw == 0 && unit.vy.raw == 0) {
            unit.way = HelmWay{}; // stopped by a wall, or a turret still unmounting: no way on
        }
        if (aloft) {
            settle(plain, unit, own_height); // a jump, steered in the air as M5 made it
            unit.roll_vx = Fixed::zero();    // in the air nothing rolls it
            unit.roll_vy = Fixed::zero();
            continue;
        }
        if (!planted(unit)) {
            // Driving is MOVING under its own power this tick -- the mover's step and a strafe's
            // alike -- and the heading is the way it moved: a unit held by a wall, unmounting, or
            // with nowhere to go is not driven (a zero heading): gravity and friction have it.
            const std::int64_t drove_dx = static_cast<std::int64_t>(unit.x.raw) - from_x.raw;
            const std::int64_t drove_dy = static_cast<std::int64_t>(unit.y.raw) - from_y.raw;
            // The press is measured in the unit's step ON THIS GROUND: the terrain's drag that
            // slows the engine (rough ground, a quarter off) slows the slope's push alike, so a
            // slope a unit climbs on open ground it climbs on rough -- one wall, on all of it.
            // "This ground" is the ground the ENGINE's step was measured on: the mover scales a
            // step by the terrain of the tile its whole commanded step REACHES (`plan_step`'s
            // `lands`), so the thrust is that tile's too. (G6: it was the tile the unit stood on,
            // so a tank driving uphill from open ground towards slower ground took a half-size
            // step, still on the open ground, against a full-size press -- and was held there for
            // ever: FiringSpot's seed-24 case.) A unit with no command (or only a strafe) reaches
            // the tile it stands on, and so does one whose command reaches ground it cannot enter.
            // (In the air nothing touches the slope.)
            const Fixed reach_x = Fixed::from_raw(static_cast<std::int32_t>(
                std::clamp<std::int64_t>(from_x.raw + std::int64_t{unit.vx.raw}, 0, kMaxPosRaw)));
            const Fixed reach_y = Fixed::from_raw(static_cast<std::int32_t>(
                std::clamp<std::int64_t>(from_y.raw + std::int64_t{unit.vy.raw}, 0, kMaxPosRaw)));
            std::int64_t ahead = ground.factor(reach_x.floor_int(), reach_y.floor_int());
            if (ahead == 0) { // ground it cannot enter: its step was not measured there
                ahead = ground.factor(from_x.floor_int(), from_y.floor_int());
            }
            const std::int64_t thrust = prof.max_speed.raw * ahead >> Fixed::kShift;
            climb_takes_way(ground, unit, thrust, prof.max_speed.raw, from_x, from_y,
                            Step{drove_dx - strafe.dx, drove_dy - strafe.dy});
            press(units_, ground, unit, thrust, from_x, from_y, drove_dx, drove_dy);
            take_off(ground, unit, from_x, from_y);
        } else {
            unit.roll_vx = Fixed::zero(); // planted: nothing rolls it
            unit.roll_vy = Fixed::zero();
        }
    }

    // 2b. the sites' countdown (K2): after every unit has moved, so a Constructor that arrived this
    //     tick counts this tick.
    build_site_step(units_, next_id_);
    lap(&StepTimings::movement_ns);

    // 3. the bolts already in the air, in spawn order. Before the guns, so a unit killed here does
    //    not shoot this tick, and a bolt fired this tick has not moved yet.
    impacts_.clear();
    landings_.clear();
    advance_projectiles(projectiles_, units_, impacts_, landings_, seed, timings,
                        scenario_.volumes);
    lap(&StepTimings::bolts_ns);

    // N7: the two tests the target search leans on, timed when asked. Behaviour is unchanged: each
    // forwards to the function it wraps.
    const auto line_to = [&](const Unit& shooter, const Unit& target) {
        if (!timed) {
            return has_line(shooter, target, seed);
        }
        const Clock::time_point from = Clock::now();
        const bool seen = has_line(shooter, target, seed);
        timings->line_ns
            += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - from).count();
        ++timings->line_calls;
        timings->line_blocked += seen ? 0U : 1U;
        return seen;
    };
    const auto hurts_friend = [&](const Unit& shooter, const Unit& target, std::uint16_t damage) {
        if (!timed) {
            return shot_hurts_friend(units_, shooter, target, damage, seed, scenario_.volumes);
        }
        const Clock::time_point from = Clock::now();
        const bool hurts
            = shot_hurts_friend(units_, shooter, target, damage, seed, scenario_.volumes);
        timings->probe_ns
            += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - from).count();
        ++timings->probe_calls;
        timings->probe_refused += hurts ? 1U : 0U;
        return hurts;
    };
    // 4. fire, ascending id. The shot leaves the gun now; its damage arrives with it.
    for (Unit& unit : units_) {
        if (!unit.alive) {
            continue;
        }
        const UnitProfile prof = profile(unit);
        if (prof.weapon_range.raw <= 0 || prof.damage == 0) {
            continue;
        }
        if (under_construction(unit)) {
            continue; // a building site is not a gun yet (K5)
        }
        if (structure_disabled(units_, unit)) {
            continue; // its Lung is dead: the gun is silent until the Lung is restored (N3)
        }
        if (unit.cooldown > 0) {
            --unit.cooldown;
        }
        if (unit.cooldown > 0 || !is_mounted(unit)) {
            continue; // reloading, or a turret that has not redeployed (the gun reloads meanwhile)
        }
        const std::int64_t range = prof.weapon_range.raw;
        Unit* best = nullptr;
        // N9: THE BEAT. A unit chooses its target, and proves a line to it, once every
        // `kThinkBeatTicks` (the AI's own 15-tick beat, phased by unit id so the guns do not all
        // search on one tick), and KEEPS the choice (`fire_target`) in between. N7 measured the
        // search as the whole cost of a battle: a gun whose every candidate a friend shields is
        // ready again the next tick, and searched everything again, hundreds of times a tick.
        const bool on_beat = (static_cast<std::uint64_t>(tick_) + unit.id.value)
                                 % static_cast<std::uint64_t>(kThinkBeatTicks)
                             == 0;
        // What the trigger named outranks everything else. It is the only order that says "shoot
        // THIS one" without touching stance or movement, which is what lets a player who is driving
        // a unit choose a target without the sim steering there.
        if (unit.focus_target.valid()) {
            Unit* focused = find_mut(units_, unit.focus_target);
            if (focused != nullptr && focused->alive
                && dist2(unit.x, unit.y, focused->x, focused->y) <= range * range
                && !hurts_friend(unit, *focused, prof.damage)) {
                best = focused;
            }
        }
        // An explicit Attack order outranks auto-engagement: while the named target is alive, in
        // range and in sight the gun engages it, even when a closer hostile is in range too.
        if (best == nullptr && on_beat && unit.stance == Stance::Attack && unit.target.valid()) {
            Unit* named = find_mut(units_, unit.target);
            if (named != nullptr && named->alive
                && dist2(unit.x, unit.y, named->x, named->y) <= range * range
                && line_to(unit, *named) && !hurts_friend(unit, *named, prof.damage)) {
                best = named;
            }
        }
        // G100: what the side KNOWS. With the knowledge model off every living hostile is known,
        // as it always was; with it on only a `Seen` one is -- never a memory, never an unseen
        // unit. (A gun's reach is always inside its own side's radar, so this refuses nothing a
        // living gun could have chosen; it is the rule written down where the choice is made.)
        const auto known = [&](const Unit& other) {
            return !scenario_.sight
                   || knowledge_.at(static_cast<std::size_t>(unit.side))
                              .sighting(other.id, tick_)
                              .sight
                          == Sight::Seen;
        };
        // G111: FIRE WHILE YOU DRIVE. Every armed unit but the driven hull picks its own target,
        // whatever it is doing: a MoveTo or a Fetch fires at what it passes WITHOUT changing its
        // destination, route or stance (the gun is separate from the drive). G100 had silenced
        // exactly these two stances until arrival; Harri overruled that line. Nothing is stored:
        // the target is a pure function of the world, as before.
        const bool free_to_choose = unit.id != driven_;
        if (best == nullptr && on_beat && free_to_choose) {
            std::int64_t best_d2 = 0;
            for (Unit& other : units_) {
                if (!other.alive || other.side == unit.side || other.kind == UnitKind::PowerLung
                    || !known(other)) {
                    continue; // (a Lung is shot only when it is NAMED: pointed at, never picked)
                }
                const std::int64_t d2 = dist2(unit.x, unit.y, other.x, other.y);
                // A gun does not shoot a hill: without a line the enemy is not a target, and a
                // farther one it can see is.
                // Nor does it shoot through a friend: a candidate whose shot would hurt one is
                // passed over for the next (a gun TRIES not to; the damage itself is unchanged).
                // G163: `target_choice` orders the candidates (`shot_before`), and only that:
                // `Nearest` is the distance alone; a tie keeps the lowest id under every choice.
                if (d2 <= range * range
                    && (best == nullptr
                        || shot_before(unit.target_choice, other.kind, d2, best->kind, best_d2))
                    && line_to(unit, other) && !hurts_friend(unit, other, prof.damage)) {
                    best = &other;
                    best_d2 = d2;
                }
            }
        }
        if (!on_beat && best == nullptr && unit.fire_target.valid()) {
            // BETWEEN BEATS: the kept target, if it is still there and still in reach. Its line
            // was proved when it was chosen and is not asked again (the ground does not move); the
            // friend probe IS asked again, because a friend can wander into the lane and it costs
            // one flight per shot, not per tick. A target gone, out of reach or now shielded is
            // dropped, and the next beat chooses.
            Unit* kept = free_to_choose ? find_mut(units_, unit.fire_target) : nullptr;
            if (kept != nullptr && kept->alive && known(*kept)
                && dist2(unit.x, unit.y, kept->x, kept->y) <= range * range
                && !hurts_friend(unit, *kept, prof.damage)) {
                best = kept;
            }
        }
        unit.fire_target = best != nullptr ? best->id : UnitId{};
        if (best == nullptr) {
            if (on_beat) {
                retarget_aim(unit, UnitId{}); // nothing to aim at: the belief goes with it
            }
            continue;
        }
        retarget_aim(unit, best->id);
        fan_out(launch(unit, *best, prof.damage, seed), gun_of(unit).pellets,
                gun_of(unit).cone_half_tan, projectiles_);
        shots_.push_back(Shot{unit.id, best->id, weapon_of(unit), best->x.raw - unit.x.raw,
                              best->y.raw - unit.y.raw});
        unit.cooldown = prof.cooldown_ticks;
        // The bike scoots the moment it has fired: the spot it will reload at, for `steer`. Only
        // an engaging bike (an Attack stance) does; one on a guard post fires from it.
        if (scoots(unit.kind) && unit.stance == Stance::Attack) {
            if (const std::optional<ScootSpot> spot
                = scoot_spot(seed, units_, unit, *best, tick_)) {
                unit.guard_x = spot->x;
                unit.guard_y = spot->y;
            }
        }
        // The focus is spent by the shot it names: one click, one bolt. Whoever it was fired at,
        // the choice of target does not persist; auto-engagement resumes on the next chance.
        if (unit.focus_target.valid() && best->id == unit.focus_target) {
            unit.focus_target = UnitId{};
        }
    }

    lap(&StepTimings::fire_ns);

    // 4a. THE KICK (A3): every shot of this tick, the orders' and the guns', in the order made.
    //     Only a weapon whose class carries the hull asks for the ground, so a battle with no
    //     heavy gun in it costs nothing here.
    for (const Shot& shot : shots_) {
        if (kick_spec(weapon_spec(shot.weapon).kick).hull_back.raw == 0) {
            continue;
        }
        Unit* shooter = find_mut(units_, shot.shooter);
        if (shooter != nullptr && shooter->alive) {
            kick_step(units_, ground_of(seed, units_, scenario_.volumes, *shooter, Fixed::zero()),
                      *shooter, shot);
        }
    }

    // 4b. THE LUNGS (N3): one whose structure is gone goes with it; a dead one beside a Constructor
    //     is restored. After the guns, so a Lung killed this tick has already silenced its gun.
    lung_step(units_, ore_);

    // 5. repair, ascending id. AFTER movement and fire on purpose: a unit shot dead this tick is
    //    already !alive and is skipped, so repair never undoes a kill, and the +1 lands on the hp
    //    the tick's damage left. `tick_ % interval` keeps the beat global: no per-unit state.
    //    G155: the SERVICE BAY mends, and only it; the factory used to.
    if (tick_ % static_cast<std::uint64_t>(kRepairTickInterval) == 0) {
        const std::int64_t radius_raw = static_cast<std::int64_t>(kRepairRadiusTiles) << 16;
        for (Unit& unit : units_) {
            if (!unit.alive || unit.kind == UnitKind::Factory) {
                continue; // a factory never mended on this beat, and a bay does not begin to
            }
            const std::uint16_t max_hp = profile(unit.kind).hp;
            if (unit.hp >= max_hp) {
                continue;
            }
            for (const Unit& bay : units_) {
                if (bay.kind == UnitKind::ServiceBay && mends_for(bay, unit)
                    && dist2(unit.x, unit.y, bay.x, bay.y) <= radius_raw * radius_raw) {
                    ++unit.hp;
                    break;
                }
            }
        }
    }

    // 5b. THE TRUCKS. Every friendly truck in reach mends what is hurt, on every tick.
    service_repair_step(units_, tick_, repair_sink_);

    // 6. THE WRECKS (C1). Every unit this tick's damage killed leaves scrap on the ground. The dead
    //    are read off `impacts_` -- an impact reports the victim's hit points AFTER the hit, so
    //    hp == 0 is exactly a kill -- and scattered in ASCENDING VICTIM ID, so the litter's order
    //    (and so the state hash) is a function of the battle, not of the order the bolts flew in.
    //    A dead unit is never hit again in the same step, so one victim means one wreck.
    if (!impacts_.empty()) {
        std::vector<UnitId> wrecked;
        for (const Impact& impact : impacts_) {
            if (impact.victim_hp == 0) {
                wrecked.push_back(impact.victim);
            }
        }
        std::sort(wrecked.begin(), wrecked.end());
        wrecked.erase(std::unique(wrecked.begin(), wrecked.end()), wrecked.end());
        for (const UnitId id : wrecked) {
            const Unit* dead = find_const(units_, id);
            if (dead != nullptr && dead->kind != UnitKind::PowerLung) { // a Lung leaves no wreck
                const std::size_t first = scraps_.size();
                scatter(scraps_, scenario_.seed, id, dead->x, dead->y);
                // The pieces land where the hash says; then they settle where a hauler can reach
                // them (and where a second piece of the same wreck is not already lying).
                settle_litter(scraps_, first, scenario_.seed, units_, dead->x.floor_int(),
                              dead->y.floor_int());
            }
        }
    }
    // 6b. THE STORE: the bank is clamped to what the side can hold, then the side's deployed
    //     scavengers extract on the global beat (see `store_step`).
    store_step(units_, ore_, collected_, scenario_.store_capacity, tick_);
    // 7. THE QUEUES (BUILD-QUEUE). Every producer's line runs, in ascending id, over the producers
    //    that existed when the tick began, because an arrival appends to the table and a new unit
    //    is nobody's producer yet.
    const std::size_t made_from = units_.size();
    const Yard yard{scenario_.seed, scenario_.volumes, tick_, driven_, &door_sink_};
    for (std::size_t i = 0, n = units_.size(); i < n; ++i) {
        production_step(units_, ore_, next_id_, i, yard);
    }
    // G124: what a producer made takes its side's posture (`Scenario::postures`); G125: and, if
    // the posture has one, its post where it was made. G165: or its kind's (`posture_under_side`).
    for (std::size_t i = made_from; i < units_.size(); ++i) {
        const auto side = static_cast<std::size_t>(units_[i].side);
        const UnitKind made = units_[i].kind;
        take_posture(units_[i], posture_under_side(made, scenario_.postures.at(side)), false);
        take_flee_on(units_[i], default_flee_on(made));
        units_[i].target_choice = scenario_.target_choices.at(side); // G163
        count_one(tally_.at(side).built); // G162: for a plan's `when = "unit_built"`
    }
    note_ignored_stances();
    // G125: the hits this step's damage made, for the postures that answer them (`posture_hits`).
    posture_hits(units_, impacts_, scenario_.seed);
    // G127: and for a side's plan that waits on being hit (`when = "attacked"`).
    // G162: or on a death, or on a building being hit.
    tally_hits(units_, impacts_, hits_taken_, tally_);
    if (tracing) {
        meter_.refusals = nullptr;
        for (std::size_t i = 0; i < traced.size() && i < units_.size(); ++i) {
            const Unit& unit = units_[i];
            if (trace_only_.valid() && unit.id != trace_only_) {
                continue;
            }
            UnitTick& record = traced[i];
            record.tick = tick_;
            record.had_start = true;
            record.moved_x = unit.x.raw - record.moved_x;
            record.moved_y = unit.y.raw - record.moved_y;
            record.unit = unit;
            trace_sink_(record);
        }
    }
    ++tick_;
    judge_objectives(); // G189: does nothing in a battle with no mission's objective
    refresh_sight();    // G86: what each side's radars reach at the tick the units now stand at
    lap(&StepTimings::rest_ns);
    if (timed) {
        timings->total_ns
            = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - step_start)
                  .count();
    }
}

void Sim::trace(TraceSink sink, UnitId only, std::uint32_t from_tick) {
    trace_sink_ = std::move(sink);
    trace_only_ = only;
    trace_from_ = from_tick;
}

std::uint32_t Sim::tick() const noexcept { return tick_; }

std::uint32_t Sim::route_plans() const noexcept { return meter_.plans; }

const DetourTally& Sim::detour_tally() const noexcept { return meter_.detours; }

namespace {

/// `kind_wiped_out` for every kind `is_one` accepts: the side had at least one, and none is alive.
template <class Is> bool wiped_out(const std::vector<Unit>& units, Side side, Is is_one) noexcept {
    bool had_one = false;
    for (const Unit& unit : units) {
        if (unit.side != side || !is_one(unit.kind)) {
            continue;
        }
        if (unit.alive) {
            return false;
        }
        had_one = true; // a dead unit stays in the table, so "had one" needs no second record
    }
    return had_one;
}

/// ONE UNIT, TWO FORMS. Deploying changes the KIND of the same unit: the recycler becomes the
/// deployed recycler. A condition that named the vehicle alone would therefore forget a deployed
/// one, and that unit's death would decide nothing -- so a condition on a kind accepts its deployed
/// form too (G189: a scavenger's and a turret's as the recycler's), which is the whole of this rule
/// and the only place it lives.
bool same_unit(const UnitKind asked, const UnitKind actual) noexcept {
    return actual == asked || plain_form(actual) == asked;
}

} // namespace

bool Sim::kind_wiped_out(Side side, UnitKind kind) const noexcept {
    return wiped_out(units_, side, [kind](UnitKind k) { return same_unit(kind, k); });
}

WarOutcome Sim::war_outcome() const noexcept {
    // The scenario's own list, asked in order: the first condition that fires hands down the
    // verdict and the rest are never reached. The built-in list puts the player's loss first, so a
    // recycler pair that dies together reads as a loss. A scenario with no conditions is a sandbox:
    // it is never decided, which is a scenario rather than an error.
    // G189: with a mission's own among them, the step asked them and the first verdict stands: a
    // hold that was won is not lost by driving off, nor a dead recycler outlived by a clock.
    if (has_mission_objectives()) {
        return decided_by_.has_value() ? scenario_.objectives[*decided_by_].verdict
                                       : WarOutcome::Undecided;
    }
    for (const Objective& objective : scenario_.objectives) {
        if (kind_wiped_out(objective.side, objective.kind)) {
            return objective.verdict;
        }
    }
    return WarOutcome::Undecided;
}

Tick Sim::objective_ticks(std::size_t index) const noexcept {
    return index < banked_.size() ? banked_[index] : 0;
}

bool Sim::has_mission_objectives() const noexcept { return !banked_.empty(); }

bool Sim::has_recycler(Side side) const noexcept {
    return std::any_of(units_.begin(), units_.end(), [side](const Unit& unit) {
        return unit.alive && unit.side == side && same_unit(UnitKind::Recycler, unit.kind);
    });
}

GroundHeld Sim::ground_held(const Objective& objective) const noexcept {
    GroundHeld who;
    for (const Unit& unit : units_) {
        // An unfinished building's gun does not shoot yet, so it neither holds nor contests.
        if (!unit.alive || !is_armed(unit.kind) || under_construction(unit)
            || std::abs((unit.x.raw >> Fixed::kShift) - objective.x) > kObjectiveHoldTiles
            || std::abs((unit.y.raw >> Fixed::kShift) - objective.y) > kObjectiveHoldTiles) {
            continue;
        }
        (unit.side == objective.side ? who.own : who.hostile) = true;
    }
    return who;
}

bool Sim::objective_met(std::size_t index) const noexcept {
    const Objective& objective = scenario_.objectives[index];
    return objective.rule == ObjectiveRule::Destroy ? kind_wiped_out(objective.side, objective.kind)
                                                    : objective_ticks(index) >= objective.ticks;
}

void Sim::judge_objectives() {
    if (!has_mission_objectives() || decided_by_.has_value()) {
        return; // decided once: what happens after it is a battle nobody is judging
    }
    std::vector<bool> turned(banked_.size()); // its clock started or stopped on this tick
    for (std::size_t i = 0; i < banked_.size(); ++i) {
        const Objective& objective = scenario_.objectives[i];
        const Tick before = banked_[i];
        if (objective.rule == ObjectiveRule::Hold) {
            banked_[i] = ground_held(objective).held() ? before + 1 : 0;
        } else if (objective.rule == ObjectiveRule::Survive && has_recycler(objective.side)) {
            banked_[i] = std::min(tick_, objective.ticks);
        }
        turned[i] = (before == 0) != (banked_[i] == 0);
    }
    for (std::size_t i = 0; i < scenario_.objectives.size() && !decided_by_.has_value(); ++i) {
        if (objective_met(i)) {
            decided_by_ = i;
        }
    }
    if (!objective_sink_) {
        return;
    }
    const bool beat = tick_ % static_cast<Tick>(kTicksPerSecond) == 0;
    for (std::size_t i = 0; i < banked_.size(); ++i) {
        const bool met = decided_by_ == std::optional{i};
        // (The built-in pair is said only when it is what decided the war.)
        if (met
            || (scenario_.objectives[i].mission
                && (tick_ == 1 || turned[i] || (beat && banked_[i] != 0)))) {
            objective_sink_(ObjectiveNote{tick_, i});
        }
    }
}

std::uint64_t Sim::seed() const noexcept { return scenario_.seed; }

void Sim::note_ignored_stances() {
    if (!stance_sink_) {
        return;
    }
    for (Unit& unit : units_) {
        if (unit.posture_ignored != Posture::Stand) {
            stance_sink_(StanceNote{tick_, unit.id, unit.posture_ignored, unit.posture_written});
            unit.posture_ignored = Posture::Stand; // said once
        }
    }
}

bool posture_governs(UnitKind kind, Posture posture) noexcept {
    const PostureRow& row = posture_row(posture);
    const UnitProfile prof = profile(kind);
    if (posture == Posture::Stand || spec_of(kind).max_speed.raw <= 0 || !prof.mobile) {
        return false;
    }
    switch (movement_for(kind, posture)) {
    case Movement::Roam:
        return true; // G166: a worker's `hunt`
    case Movement::Approach:
        // G124/G125: a gun on wheels, woken by anything but its own weapon's reach; G166: or a
        // worker after its work.
        // G167: or one that stands by an armed friend.
        return works_on(kind, posture) || shields(kind, posture)
               || (row.trigger != Trigger::WeaponsRange && row.trigger != Trigger::Never
                   && prof.weapon_range.raw > 0 && prof.damage > 0);
    case Movement::Flee:
        return true; // G125: anything that can drive can run, armed or not
    case Movement::Stay:
        break;
    }
    return false;
}

AutoWork auto_work(const Sim& sim, const Unit& unit) noexcept {
    AutoWork out;
    if (!unit.alive || unit.stance != Stance::Idle || work_from(unit) != WorkFrom::Auto) {
        return out;
    }
    if (unit.kind == UnitKind::Scavenger) {
        if (const Pool* pool = idle_pool(sim.units(), sim.pools(), sim.scraps(), unit)) {
            out.pool = *pool;
        }
        return out;
    }
    if (unit.posture_leg != PostureLeg::Free && unit.posture_leg != PostureLeg::Ordered) {
        return out; // at its refuge, or cornered: the hit comes first
    }
    const bool refused = unit.route.failure != RouteFailure::None;
    const Unit* patient
        = next_patient(sim.units(), unit, radar_radius_tiles(unit.kind), [&](const Unit& hurt) {
              return hurt.kind != UnitKind::PowerLung // no commander's view lists one (N3)
                     && !(refused && unit.route.goal == tile_of(hurt.x, hurt.y))
                     && on_own_radar(unit, hurt, sim.seed());
          });
    if (patient != nullptr) {
        out.patient = patient->id;
    }
    return out;
}

bool tile_passable(std::uint64_t seed, int tile_x, int tile_y) noexcept {
    return tile_x >= 0 && tile_y >= 0 && tile_x < kMapTiles && tile_y < kMapTiles
           && !world::ground_solid(tile_x, tile_y)
           && terrain_speed_factor(world::sample(seed, tile_x, tile_y).terrain).raw != 0;
}

Step slide_at(std::uint64_t seed, Fixed x, Fixed y) noexcept {
    const WorldGround ground{seed, {}, false};
    return slide_tick(gradient_under(ground, x, y), Step{}, kGravity);
}

Step press_at(std::uint64_t seed, Fixed x, Fixed y, std::int64_t thrust) noexcept {
    const WorldGround ground{seed, {}, false};
    const std::int64_t here = ground.factor(x.floor_int(), y.floor_int());
    return press_of(gradient_under(ground, x, y), thrust * here >> Fixed::kShift);
}

bool building_blocks(std::span<const Unit> units, int tile_x, int tile_y) noexcept {
    return std::any_of(units.begin(), units.end(), [tile_x, tile_y](const Unit& unit) {
        return unit.alive && has_footprint(unit.kind)
               && footprint_around(unit).covers(tile_x, tile_y);
    });
}

namespace {

/// The squared distance from the centre of tile (`tx`, `ty`) to (`x`, `y`), in raw units.
[[nodiscard]] std::int64_t tile_centre_d2(int tx, int ty, Fixed x, Fixed y) noexcept {
    const std::int64_t dx
        = (static_cast<std::int64_t>(tx) * Fixed::kOne) + (Fixed::kOne / 2) - x.raw;
    const std::int64_t dy
        = (static_cast<std::int64_t>(ty) * Fixed::kOne) + (Fixed::kOne / 2) - y.raw;
    return (dx * dx) + (dy * dy);
}

/// Whether the solid body `unit` is solid to the MOVER on tile (`tx`, `ty`): where it is solid to
/// everything (`building_solid_at`), and, G164, on the whole site of a recycler counting at it
/// (`site_taken`): the building it is about to be.
[[nodiscard]] bool body_or_site_at(const Unit& unit, int tx, int ty) noexcept {
    return building_solid_at(unit, tx, ty)
           || (site_taken(unit)
               && footprint_around(UnitKind::DeployedRecycler, unit.guard_x, unit.guard_y)
                      .covers(tx, ty));
}

/// G26: whether the MOVING solid body `rec` (the wheeled recycler; G36: and an extractor's body, a
/// scavenger counting down) lets `asker` onto tile (`tx`, `ty`), which it is solid on: never its
/// own body, and OUT of it for a unit already inside (see `Asker`).
[[nodiscard]] bool wheeled_lets_through(const Unit& rec, const Asker& asker, int tx,
                                        int ty) noexcept {
    if (!asker.named) {
        return false;
    }
    if (asker.id == rec.id) {
        return true;
    }
    const int ax = asker.x.floor_int();
    const int ay = asker.y.floor_int();
    if (!body_or_site_at(rec, ax, ay)) {
        return false; // outside it: the body is a wall
    }
    // Out, never further in. An extractor's body at a tile's corner is four tiles all as near its
    // centre as each other: STRICTLY farther there, or a unit would cross it tile to tile.
    return rec.kind == UnitKind::Recycler
               ? tile_centre_d2(tx, ty, rec.x, rec.y) >= tile_centre_d2(ax, ay, rec.x, rec.y)
               : tile_centre_d2(tx, ty, rec.x, rec.y) > tile_centre_d2(ax, ay, rec.x, rec.y);
}

} // namespace

const Unit* building_blocker(std::span<const Unit> units, int tile_x, int tile_y, Fixed lift,
                             Fixed body, Fixed floor, Asker asker) noexcept {
    const auto found = std::find_if(
        units.begin(), units.end(), [tile_x, tile_y, lift, body, floor, &asker](const Unit& unit) {
            return unit.alive && has_solid_body(unit)
                   && !(has_drivable_footprint(unit.kind) && !under_construction(unit))
                   && body_or_site_at(unit, tile_x, tile_y)
                   && volume_stops(volume_of(unit.kind), lift, body, floor)
                   && !((unit.kind == UnitKind::Recycler || extractor_body(unit))
                        && wheeled_lets_through(unit, asker, tile_x, tile_y))
                   && !(asker.leaving
                        && body_or_site_at(unit, asker.x.floor_int(), asker.y.floor_int()));
        });
    return found == units.end() ? nullptr : &*found;
}

bool building_stops_units(std::span<const Unit> units, int tile_x, int tile_y, Fixed lift,
                          Fixed body, Fixed floor, Asker asker) noexcept {
    return building_blocker(units, tile_x, tile_y, lift, body, floor, asker) != nullptr;
}

const Unit* lung_of(std::span<const Unit> units, const Unit& host) noexcept {
    if (!needs_lung(host.kind)) {
        return nullptr;
    }
    for (const Unit& unit : units) {
        if (unit.kind == UnitKind::PowerLung && unit.host == host.id) {
            return &unit;
        }
    }
    return nullptr;
}

bool structure_disabled(std::span<const Unit> units, const Unit& structure) noexcept {
    const Unit* lung = lung_of(units, structure);
    return lung != nullptr && !lung->alive;
}

const Unit* site_builder(std::span<const Unit> units, const Unit& site) noexcept {
    // A SITE is built by a Constructor that is WORKING it (`site_worked_by`: one site a builder);
    // a standing structure (a Lung's restore asks the same question of its host) by any
    // Constructor of its side within reach, as it always was.
    const bool is_site = site.alive && under_construction(site);
    for (const Unit& unit : units) {
        if (unit.alive && unit.kind == UnitKind::Constructor && unit.side == site.side
            && within_build_reach(unit, site)
            && (!is_site || site_worked_by(units, unit) == &site)) {
            return &unit;
        }
    }
    return nullptr;
}

bool builder_busy(std::span<const Unit> units, const Unit& builder) noexcept {
    return builder.alive && builder.kind == UnitKind::Constructor
           && (errand_site(units, builder) != nullptr || site_worked_by(units, builder) != nullptr);
}

bool site_ok(std::uint64_t seed, std::span<const Unit> units, FootprintSize size, int tile_x,
             int tile_y) noexcept {
    if (tile_x < 0 || tile_y < 0 || tile_x >= kMapTiles || tile_y >= kMapTiles) {
        return false; // aimed off the map: refused, never clipped back onto it
    }
    return footprint_at(size, tile_x, tile_y).all_tiles([&](int tx, int ty) {
        return standable(seed, units, tx, ty);
    });
}

bool deploy_site_ok(std::uint64_t seed, std::span<const Unit> units, int tile_x,
                    int tile_y) noexcept {
    return site_ok(seed, units, kDeployedRecyclerFootprint, tile_x, tile_y);
}

HoldGround hold_ground(std::uint64_t seed, std::span<const Unit> units,
                       std::span<const PlacedVolume> volumes, const Unit& unit, int tile_x,
                       int tile_y) {
    if (!profile(unit.kind).mobile && !is_turret(unit.kind)) {
        return HoldGround::NoStand;
    }
    if (tile_x < 0 || tile_y < 0 || tile_x >= kRouteTiles || tile_y >= kRouteTiles
        || !tile_passable(seed, tile_x, tile_y) || building_blocks(units, tile_x, tile_y)) {
        return HoldGround::NoStand;
    }
    const WorldGround ground = ground_of(seed, units, volumes, unit, Fixed::zero());
    Route route;
    if (!plan_route(ground, tile_of(unit.x, unit.y),
                    TileXY{static_cast<std::uint8_t>(tile_x), static_cast<std::uint8_t>(tile_y)},
                    route)) {
        return HoldGround::NoRoute;
    }
    // The planner stops a unit on a ring beside a tile it cannot hold (a slope's face): it would
    // arrive near the point, not at it.
    return route.hold_goal || route.ring_goal ? HoldGround::NoStand : HoldGround::Ok;
}

bool seat_reached(std::uint64_t seed, std::span<const Unit> units,
                  std::span<const PlacedVolume> volumes, UnitKind kind, int from_x, int from_y,
                  int tile_x, int tile_y) {
    if (!standable(seed, units, from_x, from_y) || !standable(seed, units, tile_x, tile_y)) {
        return false;
    }
    Unit asker{};
    asker.kind = kind;
    asker.x = tile_centre_of(from_x);
    asker.y = tile_centre_of(from_y);
    const WorldGround ground = ground_of(seed, units, volumes, asker, Fixed::zero());
    Route route;
    return plan_route(ground, tile_of(asker.x, asker.y),
                      TileXY{static_cast<std::uint8_t>(tile_x), static_cast<std::uint8_t>(tile_y)},
                      route, kDetourBudgetBuilding)
           && !route.hold_goal && !route.ring_goal;
}

bool place_ok(std::uint64_t seed, std::span<const Unit> units, UnitKind kind, bool turned,
              int tile_x, int tile_y) noexcept {
    if (!is_placeable(kind)) {
        return false;
    }
    const FootprintSize base = footprint_of(kind);
    const FootprintSize size = turned ? FootprintSize{base.height, base.width} : base;
    if (!site_ok(seed, units, size, tile_x, tile_y)) {
        return false;
    }
    // A building is never stood on top of a unit, as a unit is never spawned inside a building.
    const Footprint site = footprint_at(size, tile_x, tile_y);
    return std::none_of(units.begin(), units.end(), [&site](const Unit& unit) {
        return unit.alive && site.covers(unit.x.floor_int(), unit.y.floor_int());
    });
}

const std::vector<Unit>& Sim::units() const noexcept { return units_; }

const Unit* Sim::find(UnitId id) const noexcept { return find_const(units_, id); }

const std::vector<Projectile>& Sim::projectiles() const noexcept { return projectiles_; }

const std::vector<Scrap>& Sim::scraps() const noexcept { return scraps_; }

std::uint16_t Sim::ore(Side side) const noexcept { return ore_.at(static_cast<std::size_t>(side)); }

std::uint32_t Sim::collected(Side side) const noexcept {
    return collected_.at(static_cast<std::size_t>(side));
}

std::uint16_t Sim::capacity(Side side) const noexcept {
    return store_capacity(units_, side, scenario_.store_capacity);
}

std::uint16_t Sim::fast_band(Side side) const noexcept {
    return store_fast_band(units_, side, scenario_.store_capacity);
}

const std::vector<Pool>& Sim::pools() const noexcept { return scenario_.pools; }

const std::vector<PlacedVolume>& Sim::volumes() const noexcept { return scenario_.volumes; }

const std::vector<Impact>& Sim::impacts() const noexcept { return impacts_; }

const std::vector<Sim::Shot>& Sim::shots() const noexcept { return shots_; }

const std::vector<Landing>& Sim::landings() const noexcept { return landings_; }

const std::vector<Command>& Sim::command_log() const noexcept { return log_; }

std::uint64_t Sim::state_hash() const noexcept {
    Hasher h;
    h.u64(scenario_.seed);
    h.u64(tick_);
    h.u64(next_id_);
    h.u64(units_.size());
    for (const Unit& u : units_) {
        h.u64(u.id.value);
        h.u64(static_cast<std::uint64_t>(u.kind));
        h.u64(static_cast<std::uint64_t>(u.side));
        h.i32(u.x.raw);
        h.i32(u.y.raw);
        h.i32(u.vx.raw);
        h.i32(u.vy.raw);
        h.i32(static_cast<std::int32_t>(u.detour.dx));
        h.i32(static_cast<std::int32_t>(u.detour.dy));
        h.u64(u.detour.ticks_left);
        h.u64(u.hp);
        h.u64(u.cooldown);
        h.u64(u.still_ticks);
        if (u.unmount_ticks != 0) {
            h.u64(u.unmount_ticks); // only when set, so a sim that never unmounts hashes as before
        }
        h.u64(static_cast<std::uint64_t>(u.stance));
        h.u64(u.target.value);
        h.u64(u.focus_target.value);
        h.i32(u.guard_x.raw);
        h.i32(u.guard_y.raw);
        h.i32(u.patrol_x.raw);
        h.i32(u.patrol_y.raw);
        h.i32(u.aim_x.raw);
        h.i32(u.aim_y.raw);
        h.u64(u.aim_target.value);
        h.u64(u.alive ? 1 : 0);
        if (u.fire_target.valid()) {
            h.u64(u.fire_target.value); // only while it holds one (N9): it decides the next shot
        }
        if (u.fetch_beats != 0) {
            h.u64(u.fetch_beats); // only while on a trip: a battle with none hashes as before
        }
        if (u.shunned_count != 0) {
            h.u64(u.shunned_count); // only once it has given up a pile
            for (const TileXY& tile : u.shunned) {
                h.u64(tile.x);
                h.u64(tile.y);
            }
        }
        if (u.shuns.any()) {
            for (const Shun& shun : u.shuns.ring) { // only once it has shunned a place (G32)
                h.u64(shun.tile.x);
                h.u64(shun.tile.y);
                h.u64(shun.until);
            }
        }
        if (u.turned) {
            h.u64(1); // a placed building turned a quarter: no other unit's is ever set
        }
        if (u.shove_ticks != 0) {
            h.u64(u.shove_ticks); // only when set: a battle that never shoves hashes as before
        }
        if (u.repair_frac != 0) {
            h.u64(u.repair_frac); // only when set: a battle no truck mends in hashes as before
        }
        if (u.weapon != WeaponId::None) {
            h.u64(static_cast<std::uint64_t>(u.weapon)); // G199: likewise, a gun not its kind's
        }
        if (u.face_x != 0 || u.face_y != 0) {
            h.i32(u.face_x); // a truck that has moved: no other unit's is ever set
            h.i32(u.face_y);
        }
        if (u.heading_x != 0 || u.heading_y != 0) {
            h.i32(u.heading_x); // a turn-limited machine that has turned: no other unit's is set
            h.i32(u.heading_y);
        }
        if (u.build_left != 0) {
            h.u64(u.build_left); // a site still being built: no standing building's is ever set
        }
        if (airborne(u)) {
            h.i32(u.lift.raw);   // a unit in a jump: nobody on the ground has either, so a battle
            h.i32(u.lift_v.raw); // that never jumps hashes exactly as it did before there was one
        }
        if (u.falling) {
            h.u64(1); // a flight begun off a cliff (G8): set for no unit on the ground, or jumping
        }
        if (u.roll_vx.raw != 0 || u.roll_vy.raw != 0) {
            h.i32(u.roll_vx.raw); // a unit rolling with nobody driving it (G7): set for no other
            h.i32(u.roll_vy.raw);
        }
        if (u.grip_released) {
            h.u64(1); // a unit its driver boosts (G10): set for no unit an AI commands
        }
        if (u.way.speed.raw != 0) {
            h.i32(u.way.speed.raw); // the driven vehicle, under way (G154): set for no other unit
            h.i32(u.way.dir_x);
            h.i32(u.way.dir_y);
        }
        const bool resting = at_rest_on_default(u);
        const bool returning = holds_return_state(u) && !resting;
        if ((u.posture != Posture::Stand && !resting) || returning) {
            // G124: the posture's errand, for a unit that has one; a battle with no stance in its
            // file hashes exactly as it did before the table existed (G165: until a worker runs).
            h.u64(static_cast<std::uint64_t>(u.posture_leg));
        }
        if (returning) {
            // G125: THE RETURN LEG's state -- the post, a hit pending its answer, a flight, the
            // latch -- only while the unit holds any (`holds_return_state`), so a battle with no
            // stance in it (and no scavenger shot to a quarter on its way to a pool) hashes as it
            // did. Every field here is set by the sim from the battle itself, so a dump that
            // carries the scenario's text and the command log rebuilds it tick for tick.
            h.u64(static_cast<std::uint64_t>(u.post));
            h.u64(static_cast<std::uint32_t>(u.post_x.raw));
            h.u64(static_cast<std::uint32_t>(u.post_y.raw));
            h.u64((u.alarm ? 1U : 0U) | (u.flee ? 2U : 0U) | (u.provoked ? 4U : 0U));
            h.u64(static_cast<std::uint16_t>(u.alarm_x));
            h.u64(static_cast<std::uint16_t>(u.alarm_y));
            if (u.refuge.valid()) {
                h.u64(u.refuge.value); // G155: the bay or truck it is running to
            }
        }
        if (u.ward.valid()) {
            h.u64(u.ward.value); // a worker by the friend it defends (G167): set for no other unit
            h.i32(u.ward_x.raw);
            h.i32(u.ward_y.raw);
            h.u64(u.ward_beats);
        }
        if (u.roam_x != 0 || u.roam_y != 0) {
            h.i32(u.roam_x); // a worker that hunts (G166): set for no other unit
            h.i32(u.roam_y);
            h.u64(u.roam_tile.x);
            h.u64(u.roam_tile.y);
            h.u64(u.roam_beats);
        }
        if (u.placed) {
            h.u64(1); // a worker he put where it stands (G168): set for no worker never moved
        }
        if (u.keeps_wheels) {
            h.u64(2); // a scavenger told to leave the pools alone (G168)
        }
        if (u.aside.walking) { // stepping aside for a building (G180)
            h.u64(u.aside.redeploy ? 4U : 3U);
            for (const std::uint8_t part : {u.aside.tile.x, u.aside.tile.y, u.aside.site.x,
                                            u.aside.site.y, u.aside.width, u.aside.height}) {
                h.u64(part);
            }
        }
        if (u.host.valid()) {
            h.u64(u.host.value); // a Power Lung's structure: no other kind has one
        }
        if (u.restore_left != 0) {
            h.u64(u.restore_left); // a dead Lung being restored: set for no other unit
        }
        if (u.deploy_ticks != 0) {
            h.u64(
                u.deploy_ticks); // only when set too: a battle that never deploys hashes as before
        }
        // The batch a unit was built in, and a producer's queue: only for a unit that has either,
        // so a battle that queues nothing hashes exactly as it did before the queue existed.
        if (u.batch != 0 || u.queue.count != 0) {
            h.u64(u.batch);
            h.u64(u.queue.count);
            h.u64(u.queue.left);
            for (std::size_t i = 0; i < u.queue.count; ++i) {
                h.u64(static_cast<std::uint64_t>(u.queue.entries.at(i).kind));
                h.u64(u.queue.entries.at(i).batch);
                if (u.queue.entries.at(i).weapon != WeaponId::None) {
                    h.u64(static_cast<std::uint64_t>(u.queue.entries.at(i).weapon)); // G199
                }
            }
            if (u.queue.waits) { // G190: a finished unit with no room
                h.u64(5);
                h.u64(u.queue.tries);
            }
        }
        // The route: the goal it serves, the leg it is on, and every waypoint.
        h.u64(u.route.has_goal ? 1 : 0);
        h.u64(u.route.partial ? 1 : 0);
        h.u64(u.route.goal.x);
        h.u64(u.route.goal.y);
        h.u64(u.route.from.x);
        h.u64(u.route.from.y);
        h.u64(u.route.age);
        h.u64(u.route.count);
        h.u64(u.route.next);
        h.u64(static_cast<std::uint64_t>(u.route.failure));
        h.u64(u.route.hold_goal ? 1 : 0);
        h.u64(u.route.ring_goal ? 1 : 0);
        h.u64(u.route.stall_ticks);
        h.u64(u.route.strays);
        if (u.route.stall_replans
            != 0) { // G33: absent while zero, so a battle with no stall replan hashes as before
            h.u64(u.route.stall_replans);
        }
        if (u.route.stall_replans != 0) {
            h.u64(static_cast<std::uint32_t>(u.route.closest_raw)); // G113: what refills them
        }
        if (u.route.hemmed != Hemmed::No) { // G185: only a unit its friends hem in
            h.u64(static_cast<std::uint64_t>(u.route.hemmed));
            h.u64(u.route.push_clear);
        }
        if (u.route.stall_ticks != 0) {
            h.u64(static_cast<std::uint32_t>(u.route.anchor_x));
            h.u64(static_cast<std::uint32_t>(u.route.anchor_y));
        }
        for (std::size_t i = 0; i < u.route.count; ++i) {
            h.u64(u.route.points.at(i).x);
            h.u64(u.route.points.at(i).y);
        }
    }
    // Bolts in the air are state. An empty sky adds nothing to the stream, so a battle that never
    // fired a shot hashes exactly as it did before bolts existed.
    if (!projectiles_.empty()) {
        h.u64(projectiles_.size());
        for (const Projectile& p : projectiles_) {
            h.i32(p.x.raw);
            h.i32(p.y.raw);
            h.i32(p.z.raw);
            h.i32(p.vx.raw);
            h.i32(p.vy.raw);
            h.i32(p.vz.raw);
            h.u64(p.shooter.value);
            h.u64(static_cast<std::uint64_t>(p.side));
            h.u64(p.aimed_at.value);
            h.u64(p.damage);
            h.u64(p.age);
            h.u64(p.learns ? 1 : 0);
            h.u64(static_cast<std::uint64_t>(p.closest_d2));
            h.i32(p.miss_x.raw);
            h.i32(p.miss_y.raw);
            // The bouncer's state only for a bouncer, so a contact battle hashes as it always did.
            if (p.round != Round::Contact) {
                h.u64(static_cast<std::uint64_t>(p.round));
                h.u64(p.bounces);
                h.u64(p.resting ? 1 : 0);
                h.u64(p.rested);
                h.u64(p.bounced_off.value);
                h.i32(p.flown);
            }
            // Ballistics only when a bolt has any, so a straight single-target battle hashes as it
            // always did.
            if (p.gravity.raw != 0 || p.splash_radius.raw != 0
                || p.max_travel != kProjectileRange) {
                h.i32(p.gravity.raw);
                h.i32(p.splash_radius.raw);
                h.i32(p.max_travel.raw);
            }
        }
    }
    // The wreckage on the ground is state (C1). Bare ground adds nothing to the stream, so a battle
    // that has not lost a unit hashes exactly as it did before wrecks existed.
    if (!scraps_.empty()) {
        h.u64(scraps_.size());
        for (const Scrap& s : scraps_) {
            h.i32(s.x.raw);
            h.i32(s.y.raw);
        }
    }
    // The ledger (C3), for the same reason: a war that has delivered nothing hashes as it did
    // before ore existed.
    if (ore_.at(0) != 0 || ore_.at(1) != 0) {
        h.u64(ore_.at(0));
        h.u64(ore_.at(1));
    }
    // How many lone builds have been numbered: the next one's id depends on it. Only once one has.
    if (lone_batches_ != 0) {
        h.u64(lone_batches_);
    }
    // G189: a mission's clocks and its verdict. A battle with no such objective has neither.
    if (has_mission_objectives()) {
        for (const Tick banked : banked_) {
            h.u64(banked);
        }
        h.u64(decided_by_.has_value() ? *decided_by_ + 1 : 0);
    }
    // Orders accepted but not yet applied are part of the state: they will change the next tick.
    h.u64(pending_.size());
    for (const Order& o : pending_) {
        h.u64(static_cast<std::uint64_t>(o.kind()));
        h.u64(o.unit.value);
        // The hashed stream keeps its original shape -- x, y, x2, y2, target, zero where the kind
        // has none -- through the same reader the replay writer uses, so there is one definition of
        // a payload's contents rather than two.
        const OrderFields f = fields_of(o.payload);
        for (const Fixed position : f.positions) {
            h.i32(position.raw);
        }
        h.u64(f.target.value);
    }
    return h.value();
}

} // namespace protekt::sim

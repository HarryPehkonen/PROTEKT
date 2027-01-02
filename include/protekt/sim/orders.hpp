#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <variant>

#include "protekt/sim/units.hpp"

namespace protekt::sim {

/// An order is plain data with no behaviour. The human commander and the AI commander produce
/// the SAME values through the same path -- that is what makes the AI replaceable, and what
/// makes a commander testable with no renderer and no window.
///
/// Each kind's payload holds that kind's fields and NOTHING else. An order used to be a flat record
/// carrying `x, y, x2, y2, target` for every kind at once, with a comment naming which kind read
/// which -- so a "shoot this unit" order could carry a destination, and the replay format's idea of
/// how many numbers a verb writes was a hand-written count kept in step with the struct by memory.
/// It came apart exactly that way: the trigger was added as a kind, the verb table was not, and
/// recorded replays silently dropped every shot the player took.
///
/// Now the kind IS the variant's index, and everything that has to know what a kind contains visits
/// the payload: a kind that no visitor handles does not compile.

namespace orders {

/// Move to a point and hold there.
struct MoveTo {
    Fixed x{};
    Fixed y{};
};

/// Hold this post, engage what comes into range.
struct GuardAt {
    Fixed x{};
    Fixed y{};
};

/// Walk between two points, forever.
struct Patrol {
    Fixed x{};
    Fixed y{};
    Fixed x2{};
    Fixed y2{};
};

/// Close with `target` and engage it.
struct Attack {
    UnitId target{};
};

/// Stop where you are, keep firing if armed.
struct Stop {};

/// Keep within kFollowRadiusTiles of `target`, wherever it goes. A standing order: it closes when
/// outside the radius, holds inside it, fires at what is in range on the way but never leaves the
/// radius to chase. It names the unit, not whoever drives it; if the target dies the order lapses.
struct Follow {
    UnitId target{};
};

/// Shoot THIS unit, and change nothing else. Deliberately does NOT set a stance or a
/// destination: a unit the player is driving is steered by the player's keys every tick, so an
/// order that also moved it would fight the keyboard. This is the trigger, as an order.
struct FocusFire {
    UnitId target{};
};

/// Fire one bolt along a direction, at whatever is in the way. The direction (map x, map y, up)
/// need not be normalised: a shot at the ground or the sky is still a shot. `dir_z` is the pitch:
/// zero is level, and it comes LAST so that a level shot is written as it always was. Like
/// FocusFire it sets no stance and no destination, and the weapon's cooldown applies to it.
///
/// `aimed_at` is INTENT, not a path: the bolt flies along `dir_x`/`dir_y` either way. It names who
/// the shot is for and so who it may hurt on its own side (friendly fire); invalid is a shot at
/// nothing.
struct FireTowards {
    Fixed dir_x{};
    Fixed dir_y{};
    UnitId aimed_at{};
    Fixed dir_z{};
};

/// Lob one MORTAR shell along a barrel direction, whatever the shooter is: the player's manual
/// mortar (M2). The same payload as FireTowards, a different flight: the shell is the mortar's own
/// (its bolt speed across the map, its gravity, arc cap, splash and travel, its damage and its
/// cooldown), leaves the muzzle climbing `dir_z` per unit of horizontal run, and goes where that
/// parabola goes. No aim solve, no lead, no shooter velocity. `aimed_at` is intent, as in
/// FireTowards. A zero horizontal run (straight up or down) climbs or falls at the arc cap.
struct FireLob {
    Fixed dir_x{};
    Fixed dir_y{};
    UnitId aimed_at{};
    Fixed dir_z{};
    /// Contact is the order as it always was; Bounce is the bouncer's (M3). Last, and defaulted,
    /// so a four-field order keeps its meaning.
    Round round{Round::Contact};
};

/// Fire the SHOTGUN: a fan of pellets along a direction, whatever the shooter's kind. The payload
/// is FireTowards' (direction and intent) because the fan's numbers are the WEAPON's, not the
/// order's: the sim reads `kShotgunSpec` for the pellet count, cone, per-pellet damage and reload,
/// exactly as `FireLob` reads the mortar's row. So a replay records the aim and not the balance
/// numbers -- retuning the shotgun does not invalidate a recorded battle, and does not silently
/// replay an old battle with new numbers either (the same contract the mortar already keeps).
struct FireFan {
    Fixed dir_x{};
    Fixed dir_y{};
    UnitId aimed_at{};
    Fixed dir_z{};
};

/// Fire the ROCKET: one bolt along a direction with the CARRIED weapon's own numbers, whatever the
/// shooter's kind. The payload is FireTowards' (direction and intent) for the same reason
/// `FireFan`'s is: the balance numbers belong to the WEAPON, not the order, so the sim reads
/// `kRocketSpec` for its long reach, its damage, its reload and its bolt speed, and a replay
/// records the aim and not the numbers. Without this order the rocket in the ring was a tank bolt
/// with a rocket crosshair: `FireTowards` reads the SHOOTER's kind, so a rocket fired from a tank
/// reached the tank's 12 tiles.
struct FireRocket {
    Fixed dir_x{};
    Fixed dir_y{};
    UnitId aimed_at{};
    Fixed dir_z{};
};

/// THE PLAYER TAKES THE HELM: from now on this unit is the one the player is driving. Empty -- the
/// order already addresses a unit -- and a fact rather than a call, because a replay's only input
/// is the recorded order stream: a driver the sim learned about any other way would not be in that
/// stream, and a replayed battle would diverge from the live one.
///
/// The one thing it changes is that step 4's auto-engagement SKIPS this unit: a hull under the
/// player's hand fires when the player pulls the trigger and not before. Taking a second unit
/// releases the first, and the helm lapses if the unit dies. Nothing else about the AI moves.
struct TakeControl {};

/// One tick of sideways drift, as an INPUT: the direction (map x, map y; need not be normalised,
/// zero is no strafe at all) a hover tank slides this tick. The sim scales it to a fixed fraction
/// of the unit's speed, so the commander says where and the sim says how fast. It sets no stance
/// and no destination and nothing is remembered: the next tick without a Strafe order has no
/// strafe, which is what keeps it an input like a throttle and not a state on the unit.
struct Strafe {
    Fixed dx{};
    Fixed dy{};
};

/// DEPLOY a recycler at a site: drive to it, stand there `kDeployTicks`, and become a
/// `DeployedRecycler` in place (see `Sim`'s tick order). The tile is the footprint's NORTH-WEST
/// corner as aimed (`footprint_at` clips it so the whole rectangle is on the map). Refused for any
/// kind but a `Recycler`, which is also what refuses deploying twice, and for a site that is off
/// the map, on ground no unit may enter, or inside another building's footprint (`deploy_site_ok`).
struct Deploy {
    std::int32_t tile_x{};
    std::int32_t tile_y{};
};

/// RECYCLE a unit: drive to the named recycler -- the side's own, deployed or still on wheels --
/// and, on arrival, be consumed there into that side's scrap reserve. The unit leaves NO wreckage:
/// its value goes to the ledger instead of onto the ground. Refused for a target that is not a
/// living recycler of the unit's own side, and for a unit naming itself (see `order_is_valid`).
struct Recycle {
    UnitId recycler{};
};

/// QUEUE one unit of `kind` at the producer this order addresses: a living `Factory` or
/// `DeployedRecycler`, with room in its queue (`kBuildQueueDepth`), and a kind that has a price and
/// a build time (`spec_of(kind).cost()` and `.build_ticks`, both non-zero -- that is what buildable
/// means). It carries a kind and a batch rather than coordinates or a target.
///
/// `batch` is chosen by whoever ISSUES the order, never by the sim, so it is part of the replayed
/// command log: zero is a lone build, for which the sim assigns a fresh id of its own; a non-zero
/// token, at most `kMaxBatchToken`, is shared by the presses of one shift gesture and rides every
/// unit of that run to the one function key.
///
/// G199: `weapon` is the gun to build it with; none is the kind's own. Refused for one the hull may
/// not carry (`may_mount`). The log writes it only when it is set.
struct Build {
    UnitKind kind{};
    std::uint32_t batch{};
    WeaponId weapon{};
};

/// UN-DEPLOY a deployed turret, at will: the gun comes off its mount over `kTurretUndeployTicks`
/// and the unit returns to a plain `Turret`, the same unit with the same id. Empty -- the order
/// already addresses the unit. Refused for any kind but a `DeployedTurret`. A deployed SCAVENGER
/// has no such order and takes none: its capacity is committed for as long as it lives.
struct Undeploy {};

/// DEFEND with a turret: drive at `target` until within the turret's weapon range of it, deploy
/// there (`kTurretDeployTicks`) and start shooting. The target is chosen by whoever ISSUES the
/// order, as an Attack's is, so a replay records the choice. Refused for any kind but a `Turret` or
/// a `DeployedTurret` (which un-deploys first), and for a target that is not a living unit other
/// than the turret itself.
struct Defend {
    UnitId target{};
};

/// CANCEL the rest of a producer's build queue: every entry still waiting goes, and so does the
/// one under way, whose cost comes back to the side's bank (nothing of it was ever built). What the
/// queue has already delivered stays where it stands. Empty -- the order already addresses the
/// producer. Refused for any kind but a producer (`is_producer`); a producer with an empty queue
/// takes it and nothing changes.
struct CancelBuild {};

/// REPAIR a friendly unit, by being SENT to it (D1b, Harri 2026-11-05: "the same logic that's used
/// to attack an enemy can be used to repair a friendly"): a service truck drives at `target` until
/// it is within `kServiceRepairApproachTiles` of it, and holds there; the mending itself is D1's,
/// automatic for any truck in reach, so this order only brings the truck. It LAPSES to idle when
/// the patient is whole or gone -- which is why `Follow` could not carry it: a follow never ends,
/// so a truck sent to a tank would trail it for ever. Refused for any kind but a `ServiceTruck`,
/// and for a target that is not a living unit of the truck's own side other than the truck itself.
struct Repair {
    UnitId target{};
};

/// PLACE a building (round 17, J3; a JOB since round 18, K2): a Constructor puts a `kind` (a
/// placeable building, `Power`) on the footprint whose north-west tile is (`tile_x`, `tile_y`),
/// `turned` a quarter or not. The scrap is paid on the tick the order is applied and a SITE is left
/// there -- its footprint reserved and solid -- which does NOT stand yet: it waits for a friendly
/// Constructor within `kBuildReachTiles` of it and is then built over the kind's `build_ticks`
/// (`Unit::build_left`). The Constructor that placed it is sent to the site by the sim's own
/// steering (`Stance::Build`). Refused for anything but a Constructor, for a kind that is not a
/// placeable building, for a site `place_ok` refuses (off the map, forbidden ground, another
/// building's footprint, a unit standing inside), for a Constructor that is still building another
/// site (G156, `builder_busy`), and for a side whose bank is short of the cost: a refused order
/// charges NOTHING and places nothing.
struct Place {
    UnitKind kind{};
    std::int32_t tile_x{};
    std::int32_t tile_y{};
    bool turned{};
};

/// JUMP (M5, Harri: "SPEED is what it takes: below a threshold you just bump the obstacle; above
/// it, you clear it"): the unit leaves the ground. Empty -- the order addresses the unit. It is
/// REFUSED (a no-op the sim drops, like an order for a dead unit) unless the unit is a mobile
/// vehicle on the ground and moving at `kJumpSpeedRaw` or better when the order is applied; a
/// jump below that speed does not happen, and the obstacle is bumped as ever.
struct Jump {};

/// BOOST (G10): THE DRIVER TAKES THE VEHICLE OFF THE GROUND'S GRIP, or gives it back. One key (E,
/// held) and one act, seen twice: the hull rises along the ground's normal (the drawing's
/// `game::Hover`, M2) and the ground stops holding it -- friction is zero (`Unit::grip_released`,
/// `slide_tick`), so gravity's pull down the slope is opposed by nothing and is KEPT as speed, a
/// tick at a time. Harri: "Hitting boost should reduce friction to zero, just like with a
/// hovercraft." `held` is the key's state: the order is sent when it changes, and the unit keeps
/// it until told otherwise (a held key is a state, like a throttle's MoveTo, not one tick's input
/// like a Strafe: a frame that steps two ticks must not boost the first and grip on the second).
/// It is the driver's, not the vehicle's: the helm leaving the unit gives it its grip back.
/// Refused for a unit that is not a mobile vehicle (nothing about a building can slide).
struct Boost {
    bool held{};
};

/// CANCEL A SITE (G114, Harri: "if a build is cancelled, ALL of the scrap is refunded, except if it
/// exceeds my storage, that extra scrap is lost"). The order addresses the SITE -- a building still
/// under construction (`under_construction`) -- and removes it: its footprint is free from the next
/// tick and the whole cost it was paid at placement goes back into its side's bank, as far as the
/// store can hold AT THE TICK OF THE CANCEL (`store_capacity`); what does not fit is lost, not
/// scattered. Empty. Refused for anything that is not a living site: a FINISHED building is
/// recycled for half, never cancelled. Not `CancelBuild`, which empties a producer's unit queue.
struct CancelSite {};

/// G126: TAKE A POSTURE (`posture.hpp`), where the unit stands NOW: the stance menu's `8 Stance`
/// row. Applied through `take_posture`, THE ONE SETTER the scenario's `stance` also goes through
/// at spawn, so a posture set in play and a posture written in the file are the same values: the
/// row, the post where it stands (`posture_has_post`), a free leg, and "written for this unit"
/// (which is what lets him turn a posted scavenger's `withdraw` default off: bait). It is no order
/// of the HULL (`orders_the_hull`): it sets what the unit does when it has none. Refused for a
/// value that names no row of `kPostures`.
struct SetPosture {
    Posture posture{};
};

/// G126: `flee_on`, the per cent of the hull at or below which a fleeing posture runs (0 is NEVER):
/// the stance menu's `8 Flee On` row. Applied through `take_flee_on`, the setter the scenario's
/// `flee_on` also goes through. Refused outside `kMinFleeOn..kMaxFleeOn`.
struct SetFleeOn {
    std::uint8_t per_cent{kDefaultFleeOn};
};

/// G168: KEEP YOUR WHEELS: the scavenger takes no pool of its own accord from now on
/// (`Unit::keeps_wheels`), because whoever commands it hands the pools out. A pool is for ever, and
/// the player's side (`Interaction::tend`) never spends its last wheeled scavenger on one by
/// itself; the sim's own idle rule (`auto_deploy_step`) cannot hold back, or every battle recorded
/// before this would replay to another end. It is no order of the hull (`orders_the_hull`): it
/// still fetches scrap, still obeys a `Deploy`, and is not placed by it. Empty; never taken back,
/// because the same commander's `Deploy` is what spends it. Refused for any other kind.
struct KeepWheels {};

/// G180: STEP ASIDE, then go on with what you were doing. The unit leaves the ground a building is
/// about to take (`site_*`: the rectangle, north-west tile and size) for the tile (`tile_x`,
/// `tile_y`) beside it, and stands there. It is no order of the hull (`orders_the_hull`): the
/// stance, the target and the posture are kept, and a place the unit was told to keep that lies ON
/// the site moves with it (`end_aside`, sim.cpp), so it does not walk back in. A DEPLOYED TURRET
/// comes off its mount first, as it does for any order that goes somewhere, and deploys again where
/// it lands. A later order of the hull, or the player's own hands, ends it. Refused for what cannot
/// move, and for a tile no unit may stand on or that is on the site. The player's side gives it
/// (`game::SiteSweeps`); no commander does.
struct StepAside {
    std::int32_t tile_x{};
    std::int32_t tile_y{};
    std::int32_t site_x{};
    std::int32_t site_y{};
    std::int32_t site_width{};
    std::int32_t site_height{};
};

} // namespace orders

using OrderPayload
    = std::variant<orders::MoveTo, orders::GuardAt, orders::Patrol, orders::Attack, orders::Stop,
                   orders::FocusFire, orders::FireTowards, orders::Strafe, orders::Follow,
                   orders::FireLob, orders::Deploy, orders::Recycle, orders::FireFan,
                   orders::FireRocket, orders::TakeControl, orders::Build, orders::Undeploy,
                   orders::Defend, orders::CancelBuild, orders::Repair, orders::Place, orders::Jump,
                   orders::Boost, orders::CancelSite, orders::SetPosture, orders::SetFleeOn,
                   orders::KeepWheels, orders::StepAside>;

/// How each payload alternative is named and reported. This is the payload's index, in the
/// payload's order, and the assertions below make that true rather than intended.
enum class OrderKind : std::uint8_t {
    MoveTo = 0,
    GuardAt = 1,
    Patrol = 2,
    Attack = 3,
    Stop = 4,
    FocusFire = 5,
    FireTowards = 6,
    Strafe = 7,
    Follow = 8,
    FireLob = 9,
    Deploy = 10,
    Recycle = 11,
    FireFan = 12,
    /// Appended after FireFan, never inserted: a kind's value is what a replay and an observation
    /// carry, so inserting one would move every recorded order.
    FireRocket = 13,
    /// Appended after FireRocket, never inserted, for the reason every value above was: the number
    /// is what a replay and an observation carry.
    TakeControl = 14,
    /// Appended after TakeControl, never inserted, for the reason every value above was.
    Build = 15,
    /// Appended after Build, never inserted, for the reason every value above was.
    Undeploy = 16,
    Defend = 17,
    /// Appended after Defend, never inserted, for the reason every value above was.
    CancelBuild = 18,
    /// Appended after CancelBuild, never inserted, for the reason every value above was.
    Repair = 19,
    /// Appended after Repair, never inserted, for the reason every value above was.
    Place = 20,
    /// Appended after Place, never inserted, for the reason every value above was.
    Jump = 21,
    /// Appended after Jump, never inserted, for the reason every value above was.
    Boost = 22,
    /// Appended after Boost, never inserted, for the reason every value above was.
    CancelSite = 23,
    /// Appended after CancelSite, never inserted, for the reason every value above was (G126).
    SetPosture = 24,
    SetFleeOn = 25,
    /// Appended after SetFleeOn, never inserted, for the reason every value above was (G168).
    KeepWheels = 26,
    /// Appended after KeepWheels, never inserted, for the reason every value above was (G180).
    StepAside = 27,
};

inline constexpr std::size_t kOrderKindCount = static_cast<std::size_t>(OrderKind::StepAside) + 1;

static_assert(std::variant_size_v<OrderPayload> == kOrderKindCount,
              "every alternative needs a kind, and every kind an alternative");

/// The two directions of one fact, checked by the compiler: the alternative at a kind's index IS
/// that kind's payload type. Reordering `OrderPayload` without reordering `OrderKind` fails to
/// compile.
template <OrderKind K>
using PayloadOf = std::variant_alternative_t<static_cast<std::size_t>(K), OrderPayload>;

static_assert(std::is_same_v<PayloadOf<OrderKind::MoveTo>, orders::MoveTo>);
static_assert(std::is_same_v<PayloadOf<OrderKind::GuardAt>, orders::GuardAt>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Patrol>, orders::Patrol>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Attack>, orders::Attack>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Stop>, orders::Stop>);
static_assert(std::is_same_v<PayloadOf<OrderKind::FocusFire>, orders::FocusFire>);
static_assert(std::is_same_v<PayloadOf<OrderKind::FireTowards>, orders::FireTowards>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Strafe>, orders::Strafe>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Follow>, orders::Follow>);
static_assert(std::is_same_v<PayloadOf<OrderKind::FireLob>, orders::FireLob>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Deploy>, orders::Deploy>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Recycle>, orders::Recycle>);
static_assert(std::is_same_v<PayloadOf<OrderKind::FireFan>, orders::FireFan>);
static_assert(std::is_same_v<PayloadOf<OrderKind::FireRocket>, orders::FireRocket>);
static_assert(std::is_same_v<PayloadOf<OrderKind::TakeControl>, orders::TakeControl>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Build>, orders::Build>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Undeploy>, orders::Undeploy>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Defend>, orders::Defend>);
static_assert(std::is_same_v<PayloadOf<OrderKind::CancelBuild>, orders::CancelBuild>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Repair>, orders::Repair>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Place>, orders::Place>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Jump>, orders::Jump>);
static_assert(std::is_same_v<PayloadOf<OrderKind::Boost>, orders::Boost>);
static_assert(std::is_same_v<PayloadOf<OrderKind::CancelSite>, orders::CancelSite>);
static_assert(std::is_same_v<PayloadOf<OrderKind::SetPosture>, orders::SetPosture>);
static_assert(std::is_same_v<PayloadOf<OrderKind::SetFleeOn>, orders::SetFleeOn>);
static_assert(std::is_same_v<PayloadOf<OrderKind::KeepWheels>, orders::KeepWheels>);
static_assert(std::is_same_v<PayloadOf<OrderKind::StepAside>, orders::StepAside>);

/// The kind is the payload's own index. There is no second field that can disagree with it, which
/// is precisely what the flat record could not promise.
[[nodiscard]] constexpr OrderKind kind_of(const OrderPayload& payload) noexcept {
    return static_cast<OrderKind>(payload.index());
}

/// What a payload carries, in the canonical order: up to four positions and an optional target,
/// zero where the kind has none. This is the ONE definition of a payload's contents, and its two
/// callers need it for different reasons -- the replay writer has to know how many numbers a verb
/// writes, and the state hash has to feed the same fixed-shape stream it always has (kind, unit, x,
/// y, x2, y2, target) so that recorded hashes do not move.
struct OrderFields {
    std::array<Fixed, 4> positions{};
    std::size_t position_count = 0;
    bool has_target = false;
    UnitId target{};
};

/// Reads a payload's contents. NON-THROWING on purpose: it is called from `noexcept` functions, and
/// `std::visit` and `std::get` may throw `bad_variant_access`. That cannot happen here -- no
/// payload holds a type whose move can throw, so the variant can never be valueless -- but the
/// compiler cannot know that, and a `std::terminate` is not a failure mode worth admitting into the
/// tick loop to save an if-chain.
[[nodiscard]] inline OrderFields fields_of(const OrderPayload& payload) noexcept {
    OrderFields out{};
    if (const auto* p = std::get_if<orders::MoveTo>(&payload)) {
        out.positions[0] = p->x;
        out.positions[1] = p->y;
        out.position_count = 2;
    } else if (const auto* p = std::get_if<orders::GuardAt>(&payload)) {
        out.positions[0] = p->x;
        out.positions[1] = p->y;
        out.position_count = 2;
    } else if (const auto* p = std::get_if<orders::Patrol>(&payload)) {
        out.positions[0] = p->x;
        out.positions[1] = p->y;
        out.positions[2] = p->x2;
        out.positions[3] = p->y2;
        out.position_count = 4;
    } else if (const auto* p = std::get_if<orders::Attack>(&payload)) {
        out.has_target = true;
        out.target = p->target;
    } else if (const auto* p = std::get_if<orders::Follow>(&payload)) {
        out.has_target = true;
        out.target = p->target;
    } else if (const auto* p = std::get_if<orders::FocusFire>(&payload)) {
        out.has_target = true;
        out.target = p->target;
    } else if (const auto* p = std::get_if<orders::FireTowards>(&payload)) {
        out.positions[0] = p->dir_x;
        out.positions[1] = p->dir_y;
        out.positions[2] = p->dir_z;
        out.position_count = 3;
        out.has_target = true; // the intent: replays and the hash must keep it
        out.target = p->aimed_at;
    } else if (const auto* p = std::get_if<orders::FireLob>(&payload)) {
        out.positions[0] = p->dir_x;
        out.positions[1] = p->dir_y;
        out.positions[2] = p->dir_z;
        // The round rides in the fourth slot as its raw number: zero for Contact, so the hashed
        // stream (which always walks four slots) of every existing lob is unchanged.
        out.positions[3] = Fixed::from_raw(static_cast<std::int32_t>(p->round));
        out.position_count = 4;
        out.has_target = true;
        out.target = p->aimed_at;
    } else if (const auto* p = std::get_if<orders::Strafe>(&payload)) {
        out.positions[0] = p->dx;
        out.positions[1] = p->dy;
        out.position_count = 2;
    } else if (const auto* p = std::get_if<orders::Deploy>(&payload)) {
        // The tile as a position, a whole tile: a replay reads it back with `floor_int`.
        out.positions[0] = Fixed::from_int(p->tile_x);
        out.positions[1] = Fixed::from_int(p->tile_y);
        out.position_count = 2;
    } else if (const auto* p = std::get_if<orders::FireFan>(&payload)) {
        out.positions[0] = p->dir_x;
        out.positions[1] = p->dir_y;
        out.positions[2] = p->dir_z;
        out.position_count = 3;
        out.has_target = true;
        out.target = p->aimed_at;
    } else if (const auto* p = std::get_if<orders::FireRocket>(&payload)) {
        // The rocket is a single bolt aimed along a direction, exactly as the shotgun's fan is:
        // the aim is the order's, the weapon's numbers are the spec row's.
        out.positions[0] = p->dir_x;
        out.positions[1] = p->dir_y;
        out.positions[2] = p->dir_z;
        out.position_count = 3;
        out.has_target = true;
        out.target = p->aimed_at;
    } else if (const auto* p = std::get_if<orders::Build>(&payload)) {
        // Two whole numbers, as a Deploy's tile is: the kind's index and the batch, each a position
        // a replay reads back with `floor_int`. The fixed shape of the hashed stream is unchanged.
        out.positions[0] = Fixed::from_int(static_cast<std::int32_t>(p->kind));
        out.positions[1] = Fixed::from_int(static_cast<std::int32_t>(p->batch));
        out.position_count = 2;
        if (static_cast<std::uint8_t>(p->weapon) != 0) { // G199: a third, the gun, only when set
            out.positions[2] = Fixed::from_int(static_cast<std::int32_t>(p->weapon));
            out.position_count = 3;
        }
    } else if (const auto* p = std::get_if<orders::Defend>(&payload)) {
        out.has_target = true;
        out.target = p->target;
    } else if (const auto* p = std::get_if<orders::Repair>(&payload)) {
        out.has_target = true;
        out.target = p->target;
    } else if (const auto* p = std::get_if<orders::Place>(&payload)) {
        // Four whole numbers, as a Deploy's tile and a Build's kind are: the kind's index, the
        // north-west tile and the turn (0 or 1), each a position a replay reads back with
        // `floor_int`. The hashed stream's fixed shape (four position slots) is unchanged.
        out.positions[0] = Fixed::from_int(static_cast<std::int32_t>(p->kind));
        out.positions[1] = Fixed::from_int(p->tile_x);
        out.positions[2] = Fixed::from_int(p->tile_y);
        out.positions[3] = Fixed::from_int(p->turned ? 1 : 0);
        out.position_count = 4;
    } else if (const auto* p = std::get_if<orders::Boost>(&payload)) {
        // The key's state as a whole number, 0 or 1, read back with `floor_int`.
        out.positions[0] = Fixed::from_int(p->held ? 1 : 0);
        out.position_count = 1;
    } else if (const auto* p = std::get_if<orders::SetPosture>(&payload)) {
        // G126: the row's index in `kPostures` as a whole number, read back with `floor_int`.
        out.positions[0] = Fixed::from_int(static_cast<std::int32_t>(p->posture));
        out.position_count = 1;
    } else if (const auto* p = std::get_if<orders::SetFleeOn>(&payload)) {
        // G126: the per cent as a whole number, read back with `floor_int`.
        out.positions[0] = Fixed::from_int(static_cast<std::int32_t>(p->per_cent));
        out.position_count = 1;
    } else if (const auto* p = std::get_if<orders::StepAside>(&payload)) {
        // G180: the tile, then the site: its north-west tile as the whole part of a position and
        // its size as the raw fraction under it, so six numbers fit the four slots the hashed
        // stream has.
        out.positions[0] = Fixed::from_int(p->tile_x);
        out.positions[1] = Fixed::from_int(p->tile_y);
        out.positions[2] = Fixed::from_raw((p->site_x * Fixed::kOne) + p->site_width);
        out.positions[3] = Fixed::from_raw((p->site_y * Fixed::kOne) + p->site_height);
        out.position_count = 4;
    } else if (const auto* p = std::get_if<orders::Recycle>(&payload)) {
        // The recycler as the target and nothing else: the destination is read from the unit when
        // the order is applied, so a recycler that drives away is followed rather than missed.
        out.has_target = true;
        out.target = p->recycler;
    }
    // Stop carries nothing, and neither does TakeControl (the order already addresses a unit) or
    // anything else that reaches here: an empty payload reads as zero positions and no target.
    return out;
}

/// An order, addressed to one unit.
struct Order {
    UnitId unit{}; ///< must exist, be alive, and belong to the side issuing it
    OrderPayload payload{};

    [[nodiscard]] constexpr OrderKind kind() const noexcept { return kind_of(payload); }
};

/// An order stamped with the tick it takes effect on. A replay is a seed plus these.
struct Command {
    Tick tick{};
    Order order{};
};

} // namespace protekt::sim

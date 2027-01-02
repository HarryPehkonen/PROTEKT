#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "protekt/sim/fixed.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/route.hpp"
#include "protekt/sim/steering.hpp"
#include "protekt/sim/target_choice.hpp"
#include "protekt/world/world.hpp"

namespace protekt::sim {

/// Which round a lob fires: a Contact shell bursts where it lands (the mortar's), a Bounce shell
/// bounces, comes to rest and pulses shrapnel (the bouncer's, `kBouncer`). A round, not a unit.
/// G200: a Skip shell is the bouncer WEAPON's (`WeaponSpec::bounce`): it bounces too, but it bursts
/// on the first hull it meets, or where it stops. No order carries a Skip: a gun fires it.
enum class Round : std::uint8_t { Contact = 0, Bounce = 1, Skip = 2 };

inline constexpr int kMapTiles = 256; ///< the playable world is [0, kMapTiles) tiles square
static_assert(kMapTiles == kRouteTiles, "a tile coordinate in a Route is one byte");
/// A tick counter. Named once so the sim, orders, replays and observers cannot drift apart on it.
using Tick = std::uint32_t;

inline constexpr int kTicksPerSecond = 30;

enum class UnitKind : std::uint8_t {
    Tank = 0,
    Turret = 1,
    Factory = 2,
    HoverTank = 3,
    /// The mortar BIKE: a motorcycle that carries mortars (and can carry bouncers). "Mortar" is a
    /// weapon, never a vehicle (Harri, 2026-10-29), so the kind is named for what it is. Renamed
    /// from `Mortar` in place: the value 4 is hashed, packed and replayed, and did not move.
    /// Lobs a splashing shell over hills; outranged by a turret.
    MortarBike = 4,
    /// The rocket TANK, renamed from `Rocket` for the same reason; the value 5 did not move.
    /// Slow, heavy, single-target.
    RocketTank = 5,
    /// Appended after RocketTank so every kind's index -- and every hash, replay and observation
    /// that carries one -- is unchanged by its arrival. Unarmed: it hauls wreckage, and never
    /// shoots.
    Scavenger = 6,
    /// Appended after Scavenger for the same reason: the kind is hashed, packed into observations
    /// and serialised in replays, so inserting it anywhere else would move every recorded value.
    /// Unarmed, and it MOVES: each side's one recycler, the base on wheels, before it deploys.
    Recycler = 7,
    /// The recycler once a `Deploy` order has run its countdown (DEPLOY): the SAME unit -- the same
    /// `UnitId`, the same entry in the unit table, the hit points it had -- turned into a building.
    /// Appended after Recycler, never inserted, for the reason every kind above was. It never moves
    /// and never fires, and it stands on a `footprint_of` rectangle no unit may enter.
    DeployedRecycler = 8,
    /// The fast, lightly armoured recon vehicle (VIS), with a short-range rapid-fire gun. Appended
    /// after DeployedRecycler, never inserted, for the reason every kind above was: the kind is
    /// hashed, packed into observations and serialised in replays. What it is FOR is the game
    /// layer's: its radar reaches twice as far as any other kind's (`viewer_radar_radius`).
    Scout = 9,
    /// The heavier tank (the factory's build row 5): the tank's gun at 3/2 the hull and the damage.
    /// Appended after Scout, never inserted, for the reason every kind above was: it moves no
    /// recorded hash, observation or replay.
    AssaultTank = 10,
    /// The slow, heavy walker (build row 6): twice the tank's hull and damage at half its speed.
    /// Appended after AssaultTank so that no recorded value moves.
    Walker = 11,
    /// The armoured personnel carrier (build row 7): the fastest ground vehicle. It has no
    /// troop-carrying role yet, so it carries a light gun. Appended after Walker so that no
    /// recorded value moves.
    Apc = 12,
    /// The bomber (build row 8): a lobbed-shell carrier, the mortar's bomb on a wide flat hull.
    /// Appended after Apc so that no recorded value moves.
    Bomber = 13,
    /// The scout carrying missiles (the factory's row 2, `MSL Scout`): a vehicle of its own, NOT
    /// the scout under a second price -- in Battlezone 2 the Scout and the Scout with missiles are
    /// two vehicles, and one kind may carry only one price. The scout's hull, the rocket tank's
    /// rocket. Appended after Bomber so that no recorded value moves.
    MslScout = 14,
    /// The scavenger once it has finished deploying on a biometal pool: the SAME unit, turned into
    /// a fixture that extracts there and holds `kStoreCapacityPerDeployed` of store. It never
    /// moves, never fires, takes no order and can never be un-deployed. Appended after MslScout so
    /// that no recorded value moves.
    DeployedScavenger = 15,
    /// The turret once a deploy has run its countdown (TURRET-CMD): the SAME unit -- the same
    /// `UnitId`, the same F key, the hit points it had -- standing on its spot with its gun up. It
    /// fires, never moves, and UNLIKE the two kinds above it goes back: an un-deploy (an
    /// `Undeploy` order, or any order that would move it) counts `kTurretUndeployTicks` and returns
    /// it to a plain `Turret`. The scavenger's permanence exists for the capacity it grants; a
    /// turret grants none, so the two rules are different on purpose. Appended after
    /// DeployedScavenger so that no recorded value moves.
    DeployedTurret = 16,
    /// The four support vehicles the human recycler's list names (build rows 4 to 7). Each is
    /// appended after DeployedTurret, in the list's key order and never inserted, for the reason
    /// every kind above was: the kind is hashed, packed into observations and serialised in
    /// replays, so a value moved would move every recorded number. All four are UNARMED (`range`
    /// zero) and move, like the scavenger, so each is selectable, takes an F key and can be driven.
    /// The Tug hauls; its towing is not built yet.
    Tug = 17,
    /// Raises the buildings a recycler cannot. It is buildable and driveable and does NOT place
    /// buildings: that needs a placement feature that does not exist yet.
    Constructor = 18,
    /// The repair vehicle: mends every friendly unit within `kServiceRepairRadiusTiles` on its own.
    ServiceTruck = 19,
    /// The small, cheap craft. It does not repair: only the truck does.
    ServicePod = 20,
    /// The first building a Constructor places (round 17, J3): POWER. Appended after ServicePod,
    /// never inserted, for the reason every kind above was. A building: it never moves, never
    /// fires, and stands on a `footprint_of` rectangle no unit may enter. It supplies NOTHING yet:
    /// the power grid is the next slice.
    Power = 21,
    /// The other seven buildings of a Constructor's panel (round 18, K3), appended in the panel's
    /// own order after Power, never inserted. (The panel's FACTORY row is the `Factory` above: that
    /// kind already existed and is wired, not duplicated.) Each is a building that never moves and
    /// never moves, and stands on a `footprint_of` rectangle. THEIR FUNCTIONS ARE NOT BUILT (but
    /// the gun tower's, K5, which fires): the relay bunker relays nothing, the armory unlocks
    /// nothing, the service bay's AMMUNITION half is not built (N1: weapons have cooldowns, not
    /// rounds) though its platform repairs, the training centre and the tech centre do nothing
    /// beyond the prerequisites the panel already models, and the bomber bay holds no bomber.
    RelayBunker = 22,
    Armory = 23,
    ServiceBay = 24,
    GunTower = 25,
    TrainingCentre = 26,
    TechCentre = 27,
    BomberBay = 28,
    /// The ALIEN Builder's six buildings (round 18, K6), appended after BomberBay in the panel's
    /// own order, never inserted. Faction-less like every kind: the Builder's panel names them, and
    /// a human side never lists them. Buildings that never move, on a `footprint_of` rectangle (see
    /// the table: the owner gave the Kiln, Antenna and Stronghold). THEIR FUNCTIONS ARE NOT BUILT:
    /// the Kiln produces nothing, the Gun Spire does not shoot, the Antenna detects nothing, the
    /// Dower's platform repairs (N1) and it does nothing else, the Jammer jams nothing and the
    /// Stronghold constructs no weapons and no shields. There is NO power grid on the alien side
    /// (his ruling), and the Power Lungs are not built.
    Kiln = 29,
    GunSpire = 30,
    Antenna = 31,
    Dower = 32,
    Stronghold = 33,
    Jammer = 34,
    /// THE POWER LUNG (N3), appended after the Jammer, never inserted: a COMPONENT of an alien
    /// structure, built into it (`needs_lung`), standing just outside its footprint's east edge.
    /// Never moves, never fires, and is not a structure in its own right: it owns no footprint.
    /// It is a unit so a gun can be told to shoot it -- the pick path finds it, the `3 Attack`
    /// list does not (`Unit::host` links it to the structure it powers). Killing it DISABLES the
    /// host (`structure_disabled`); it never destroys it. A Builder restores it cheaply
    /// (`kLungRestoreCost`, `kLungRestoreTicks`).
    PowerLung = 35
};
inline constexpr int kUnitKindCount = 36;

/// Tanks and hover tanks: every rule written "for a tank" (orders, retreat, defend, swap, the AI's
/// hunters) takes both. The hover tank has the tank's profile and, until it is drivable, its
/// behaviour.
[[nodiscard]] constexpr bool is_tank(UnitKind kind) noexcept {
    return kind == UnitKind::Tank || kind == UnitKind::HoverTank;
}

/// A turret, standing or crawling: the plain `Turret` and the `DeployedTurret` it becomes. One
/// thing that changes state both ways, so a rule written "for a turret" (its look, its bar, its
/// map mark) takes both.
[[nodiscard]] constexpr bool is_turret(UnitKind kind) noexcept {
    return kind == UnitKind::Turret || kind == UnitKind::DeployedTurret;
}

/// G136: THE DEPLOY PAIRS -- the one table of "this kind turns into that kind when its countdown
/// ends". The sim's three deploy transitions (`deployed_form`) and the turret's take-down
/// (`plain_form`), and every count that must name an asset once (`asset_kind`: the situation
/// report), read THIS and nothing else, so the transition and the grouping cannot drift. A new
/// two-form kind is one row here.
struct DeployPair {
    UnitKind plain;
    UnitKind deployed;
};
inline constexpr std::array<DeployPair, 3> kDeployPairs{{
    {UnitKind::Recycler, UnitKind::DeployedRecycler},
    {UnitKind::Scavenger, UnitKind::DeployedScavenger},
    {UnitKind::Turret, UnitKind::DeployedTurret},
}};

/// Whether `kind` has a deployed form (it is the plain half of a pair).
[[nodiscard]] constexpr bool has_deployed_form(UnitKind kind) noexcept {
    for (const DeployPair& pair : kDeployPairs) {
        if (pair.plain == kind) {
            return true;
        }
    }
    return false;
}

/// What `kind` becomes when it deploys; `kind` itself when it has no deployed form.
[[nodiscard]] constexpr UnitKind deployed_form(UnitKind kind) noexcept {
    for (const DeployPair& pair : kDeployPairs) {
        if (pair.plain == kind) {
            return pair.deployed;
        }
    }
    return kind;
}

/// Whether `kind` is the deployed half of a pair.
[[nodiscard]] constexpr bool is_deployed_form(UnitKind kind) noexcept {
    for (const DeployPair& pair : kDeployPairs) {
        if (pair.deployed == kind) {
            return true;
        }
    }
    return false;
}

/// What a deployed `kind` goes back to (only the turret does, in play; the table is symmetric
/// all the same); `kind` itself when it is not a deployed form.
[[nodiscard]] constexpr UnitKind plain_form(UnitKind kind) noexcept {
    for (const DeployPair& pair : kDeployPairs) {
        if (pair.deployed == kind) {
            return pair.plain;
        }
    }
    return kind;
}

/// THE ONE NAME of an asset: its plain kind, whichever form it stands in. Anything that groups
/// or counts units by kind for a reader asks this.
[[nodiscard]] constexpr UnitKind asset_kind(UnitKind kind) noexcept { return plain_form(kind); }

/// The kinds that build: the factory, and the recycler once it has deployed. Chosen BY KIND, never
/// as "the one building" -- a side may have several, and each has a queue of its own.
[[nodiscard]] constexpr bool is_producer(UnitKind kind) noexcept {
    return kind == UnitKind::Factory || kind == UnitKind::DeployedRecycler;
}

/// G155: THE KINDS THAT MEND, and so the only ones a hurt unit runs to: the SERVICE BAY and the
/// SERVICE TRUCK. A factory does not (it did, until G155). The Dower mends what parks on its
/// platform, and is not here: the ruling names the bay and the truck.
[[nodiscard]] constexpr bool is_mender(UnitKind kind) noexcept {
    return kind == UnitKind::ServiceBay || kind == UnitKind::ServiceTruck;
}

/// Every ARMED kind can be driven (swapped into): the tanks, the mortar bike, the rocket tank and
/// the turret. The factory is unarmed and cannot move, so there is nothing to drive. The scavenger
/// is unarmed too, but it DOES move, so it can be driven -- an order from the player outranks the
/// fetch it would otherwise run (see `Unit::fetching`). The recycler is the same case: unarmed, and
/// it moves (it has to reach the site it deploys at), so it is driven like the hauler. Once
/// deployed it is a building, like the factory, and there is nothing to drive.
[[nodiscard]] constexpr bool is_drivable(UnitKind kind) noexcept {
    return kind != UnitKind::Factory && kind != UnitKind::DeployedRecycler
           && kind != UnitKind::DeployedScavenger;
}

/// A kind that ALWAYS stands on a FOOTPRINT (see `Footprint`): the deployed recycler, the factory,
/// POWER and the buildings of round 18's K3. ROUND 19, L2: the FACTORY is here now, whoever raised
/// it. It used to be a point unit when a scenario spawned it (and only a Constructor's stood on a
/// footprint), so every battle recorded before spawned it with none; the owner ruled it scales
/// ("we also need to scale the factory and recycler"), so the kind has one in BOTH states and the
/// battles it stands in are re-recorded (each named in its test).
[[nodiscard]] constexpr bool has_footprint(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::DeployedRecycler:
    case UnitKind::Factory:
    case UnitKind::Power:
    case UnitKind::RelayBunker:
    case UnitKind::Armory:
    case UnitKind::ServiceBay:
    case UnitKind::GunTower:
    case UnitKind::TrainingCentre:
    case UnitKind::TechCentre:
    case UnitKind::BomberBay:
    case UnitKind::Kiln:
    case UnitKind::GunSpire:
    case UnitKind::Antenna:
    case UnitKind::Dower:
    case UnitKind::Stronghold:
    case UnitKind::Jammer:
        return true;
    default:
        return false;
    }
}

/// WHAT MAY PASS A BUILDING'S DRAWN BODY (N5, and N1 before it): a per-kind property, so no call
/// site names a kind. `Blocks` is the default -- a unit cannot enter the building's drawn box
/// (`drawn_box`). `Drivable` is the PLATFORM: the Service Bay and its alien twin the Dower, whose
/// box a unit may drive onto. Either way the box is the hit shape that stops a bolt, and the
/// footprint around it is where no other building may be placed.
enum class Passage : std::uint8_t { Blocks = 0, Drivable = 1 };

[[nodiscard]] constexpr Passage passage_of(UnitKind kind) noexcept {
    return kind == UnitKind::ServiceBay || kind == UnitKind::Dower ? Passage::Drivable
                                                                   : Passage::Blocks;
}

/// A kind whose FOOTPRINT IS A PLATFORM (N1): the SERVICE BAY and its alien twin the DOWER. Units
/// may drive onto it; the footprint is otherwise a building's in every respect -- no other building
/// may be placed inside it, it is the hit shape that stops a bolt, and the build site and the
/// connection rule are unchanged. A unit of the building's own side standing inside is mended at
/// the Service Truck's own rate (`service_repair_step`), and since G155 the Service Bay also mends
/// what is NEAR it on the repair beat (`kRepairRadiusTiles`). Every other kind's body blocks units,
/// and that stays the default. Since N5 this is the kind's `passage_of`, read, not a second flag.
///
/// NOT BUILT, and said so: the Service Bay's AMMUNITION half. PROTEKT's weapons have cooldowns,
/// not rounds, so there is nothing to refill; no resource is faked.
[[nodiscard]] constexpr bool has_drivable_footprint(UnitKind kind) noexcept {
    return passage_of(kind) == Passage::Drivable;
}

enum class Side : std::uint8_t { Player = 0, Enemy = 1 };

/// What a unit is currently doing. Orders set a stance; the sim advances it.
enum class Stance : std::uint8_t {
    Idle = 0,
    MoveTo = 1,
    GuardAt = 2,
    Patrol = 3,
    Attack = 4,
    Dead = 5,
    Follow = 6, ///< appended after Dead, so every recorded stance value (and hash) is unchanged
    /// A scavenger on a trip to a pile of litter (AR): `scavenge_step` sets it with the pile's spot
    /// in `guard_x/y`, `steer` drives it there like a MoveTo, and the pickup on arrival ends it.
    /// Any order the player gives replaces it. (It was retired for a while, when scavengers took
    /// scrap from where they stood; the value never changed, so a recorded one still names it.)
    Fetch = 7,
    /// A recycler under a `Deploy` order (DEPLOY), appended for the same reason: it drives to the
    /// site's centre (`guard_x`/`guard_y`) and, once there, counts `Unit::deploy_ticks` up to
    /// `kDeployTicks`. Any other order replaces it, and the count with it.
    Deploy = 8,
    /// A RECYCLE order (RECYCLE): drive to the named recycler and, on arrival, be consumed there
    /// into the side's scrap reserve. Appended for the same reason as every value above.
    Recycle = 9,
    /// An UNDEPLOY order (TURRET-CMD) on a `DeployedTurret`: the gun comes off its mount over
    /// `kTurretUndeployTicks` and the unit is a plain `Turret` again, idle. Appended for the same
    /// reason as every value above.
    Undeploy = 10,
    /// A DEFEND order (TURRET-CMD): drive at the named enemy until within the turret's weapon
    /// range of it, then count `kTurretDeployTicks` standing there and become a `DeployedTurret`.
    Defend = 11,
    /// A REPAIR order (D1b) on a service truck: drive at the named friendly until within
    /// `kServiceRepairApproachTiles` of it and hold, until it is whole or gone. Appended for the
    /// same reason as every value above.
    Repair = 12,
    /// A CONSTRUCTOR under a `Place` order (round 18, K2), appended for the same reason: `target`
    /// is the site it raised, and it drives there like a MoveTo (the site's centre, rewritten into
    /// `guard_x/y`) until it is within `kBuildReachTiles` of the footprint, where it stands until
    /// the site is built (or gone) and then goes idle. Any other order replaces it.
    Build = 13
};

struct UnitId {
    std::uint32_t value{}; ///< 0 means "none"
    [[nodiscard]] constexpr bool valid() const noexcept { return value != 0; }
};
[[nodiscard]] constexpr bool operator==(UnitId a, UnitId b) noexcept { return a.value == b.value; }
[[nodiscard]] constexpr bool operator!=(UnitId a, UnitId b) noexcept { return a.value != b.value; }
[[nodiscard]] constexpr bool operator<(UnitId a, UnitId b) noexcept { return a.value < b.value; }

/// THE BUILD QUEUE (BUILD-QUEUE). A producer builds one unit at a time, in the order they were
/// asked for, and holds at most this many entries -- one per shift-press.
inline constexpr std::size_t kBuildQueueDepth = 10;

/// The largest batch token an ORDER can carry. A token rides in an order as a whole-number
/// position (`Fixed::from_int`), so it is bounded by what that holds. The sim's own batch ids, the
/// ones it gives a lone build, are all ABOVE this, so a token and an id can never be the same
/// number.
inline constexpr std::uint32_t kMaxBatchToken = 32767;

/// The first id the sim gives a LONE build's batch; each further lone build takes the next. Above
/// `kMaxBatchToken`, so it can never be a token an order carried.
inline constexpr std::uint32_t kFirstLoneBatch = kMaxBatchToken + 1;

/// A weapon, by name (`kWeaponSpecs`, spec.hpp, which defines it); zero is none.
enum class WeaponId : std::uint8_t;

/// What one entry of a queue names: the kind to build and the batch it will arrive in.
struct BuildEntry {
    UnitKind kind{};
    std::uint32_t batch{};
    /// G199: the gun it is built with (`Unit::weapon`); none is the kind's own. Hashed and dumped
    /// only when set.
    WeaponId weapon{};
};

/// A producer's queue: the entries in order, and the front entry's countdown. `left` is zero while
/// the front entry has not started (it is waiting for its scrap) and the ticks still to run once it
/// has; the entry pays its cost on the tick it starts, so a non-zero `left` IS "paid for". A plain
/// count of ticks, never a time: the sim has no clock.
struct BuildQueue {
    std::array<BuildEntry, kBuildQueueDepth> entries{};
    std::uint8_t count{}; ///< entries held, 0..kBuildQueueDepth
    std::uint16_t left{}; ///< ticks until the front entry's unit arrives; 0 = not started
    /// G190: THE FRONT ENTRY IS BUILT AND HAS NO ROOM TO ARRIVE IN: the queue stands still, paid
    /// once, until there is. `tries` counts how often somebody was told to step aside for it.
    /// Hashed and dumped only while it waits.
    bool waits{};
    std::uint8_t tries{};
    /// Nobody could be moved for it, and that has been said. For the trace and the notice alone: no
    /// rule reads it, so it is neither hashed nor dumped.
    bool refused{};
};

/// A scavenger GIVES UP A PILE it cannot reach (the stalled-fetch fix). Two ways to find out, both
/// deterministic: the route planner says the pile's tile is not joined to the scavenger's (so no
/// drive can end there) and it gives up on the next beat; or, whatever the reason -- a wedge the
/// planner did not foresee -- it has spent `kFetchGiveUpBeats` beats on the one trip. 60 beats is a
/// minute: a 40-tile radar over the roughest ground at the slowest speed is a trip of well under
/// that. It then goes IDLE, which is what lets it look for another pile, and a pile it has given
/// up is not chosen again (the last `kFetchShunned` of them are remembered).
inline constexpr std::uint8_t kFetchGiveUpBeats = 60;
inline constexpr std::size_t kFetchShunned = 4;

/// G180: where a unit is stepping to, out of which rectangle (`orders::StepAside`), and whether it
/// was a deployed turret, which deploys again when it is there.
struct Aside {
    bool walking{};
    bool redeploy{};
    TileXY tile{};
    TileXY site{}; ///< the north-west tile of the ground it leaves
    std::uint8_t width{};
    std::uint8_t height{};
};

/// G154: THE WAY ON A DRIVEN VEHICLE HAS -- how fast its helm has it going and which way: the speed
/// built up while the helm is held and coasted off when it is let go (`helm_steer` in sim.cpp;
/// `ticks_to_top_speed` in spec.hpp says how quickly). The direction is a vector whose larger
/// component is `kHeadingScale`, meaningless while the speed is zero. It is the ENGINE's speed, as
/// `max_speed` is: rough ground and the slope act on it after, as they do on every unit's.
struct HelmWay {
    Fixed speed{}; ///< raw tiles a tick, 0 to the kind's `max_speed`
    std::int32_t dir_x{};
    std::int32_t dir_y{};
};

struct Unit {
    UnitId id{};
    UnitKind kind{};
    Side side{};
    Fixed x{};
    Fixed y{};
    Fixed vx{};
    Fixed vy{};
    std::uint16_t hp{};
    std::uint16_t cooldown{}; ///< ticks until this unit may fire again
    Stance stance{};
    UnitId target{}; ///< Attack: the unit being hunted; Follow: the unit being shadowed
    /// FocusFire: what the trigger named, if anything. Preferred over both the Attack stance and
    /// auto-engagement while it is alive and in range.
    UnitId focus_target{};
    /// N9: whom this gun chose on its last beat (`kThinkBeatTicks`) and keeps between beats; none
    /// when it found nothing. Dropped when the target is dead, out of reach or shielded by a
    /// friend. Hashed only while it holds one, so a battle in which no gun has a target hashes as
    /// before.
    UnitId fire_target{};
    /// The obstacle this unit is working around, if any. State, not a decision: a one-tick escape
    /// cancels itself out, because steering re-aims at the goal every tick.
    Detour detour{};
    Fixed guard_x{}; ///< GuardAt: the post to hold
    Fixed guard_y{};
    Fixed patrol_x{}; ///< Patrol: the far end of the beat (the near end is the post)
    Fixed patrol_y{};
    /// The aim estimate: how far ahead of its target this unit's gun believes it should aim,
    /// learned from where its own earlier bolts missed (see `launch` and `advance_projectiles`).
    /// Zero means "aim where the target is". It is the SHOOTER's one belief, held about
    /// `aim_target` alone, and it is hashed: it changes what the next bolt does.
    Fixed aim_x{};
    Fixed aim_y{};
    UnitId aim_target{}; ///< whom the estimate was learned against; none when it is zero
    /// Ticks since this unit last moved, saturating at kMountTicks. Only a Turret's is ever
    /// advanced (see `is_mounted`); it is hashed because it decides whether the gun may fire.
    std::uint16_t still_ticks{};
    /// A mounted turret that has been told to move spends kUnmountTicks unmounting first, and this
    /// counts them (0 = not unmounting). Hashed only when non-zero.
    std::uint16_t unmount_ticks{};
    /// The planned route to this unit's goal (see sim/route.hpp). Hashed: it decides every step.
    Route route{};
    /// DEPLOY: ticks this recycler has stood at its site under a `Deploy` order, counting up to
    /// `kDeployTicks`; zero whenever it is not standing there under one. Hashed only when non-zero,
    /// so a battle in which nothing deploys hashes exactly as it did before.
    std::uint16_t deploy_ticks{};
    /// Consecutive ticks this unit has spent shoving a vehicle (`kShoveYieldTicks`): a FOE's, or a
    /// FRIEND's it has no way round (G13's fallback); zero whenever it is clear of what it would
    /// shove, and while it steps aside for or waits on a friend. Hashed only when non-zero, so a
    /// battle in which nothing is ever shoved hashes as it did before.
    std::uint16_t shove_ticks{};
    /// A SCAVENGER'S TRIP IN HAND: how many beats (`kScavengeIntervalTicks`) it has spent under
    /// `Fetch` for the pile in `guard_x/y`; `kFetchGiveUpBeats` of them and the pile is given up.
    /// Zero whenever it is not fetching. Hashed only when non-zero, so a battle with no scavenger
    /// on a trip hashes as it did before.
    std::uint8_t fetch_beats{};
    /// The tiles of the piles this scavenger GAVE UP ON (a ring of `kFetchShunned`, oldest
    /// overwritten first), and how many it has ever given up, which also says where the ring is
    /// full. It does not choose these piles again. Hashed only when `shunned_count` is non-zero.
    std::array<TileXY, kFetchShunned> shunned{};
    std::uint8_t shunned_count{};
    /// THE PLACES THIS UNIT'S ROUTES NOW GO ROUND (G32, `Shuns` in route.hpp): the tiles of a leg
    /// that threw it `kReplanBudget` times, each for `kShunTicks`. Hashed only while any is held.
    Shuns shuns{};
    DeployPatience patience{}; ///< G144: a turret's `Deploy` order only
    /// The batch this unit was BUILT in (BUILD-QUEUE): the id its queue entry carried. Zero for a
    /// unit the scenario placed, which belongs to no batch; a lone build gets an id of its own, so
    /// a built unit's is never zero. The row groups by it. Hashed only when non-zero,
    /// so a battle that builds nothing hashes exactly as it did before there was a queue.
    std::uint32_t batch{};
    /// SERVICE TRUCKS: the part of a hit point the trucks have mended so far, in
    /// `kServiceRepairHitPoint`ths -- always less than one hit point, because the whole ones are
    /// paid out as they complete. Zero whenever the unit is whole. Hashed only when non-zero, so
    /// a battle no truck ever mends in hashes exactly as it did before there were trucks.
    std::uint32_t repair_frac{};
    /// SERVICE TRUCKS (AJ): which way the truck points -- the axis of its repair cone -- scaled so
    /// the larger of the two is `kServiceFacingScale`: the direction it is moving in, or, G195,
    /// standing still, turned toward its patient (`kServiceTurnDecidegrees`). Both zero means it
    /// has neither moved nor turned and points +Y, as the presentation draws a hull that has not
    /// (`Headings`, which reads this for a standing truck). Only a truck's is ever set, and it is
    /// hashed only when it is, so a battle with no truck that moved or turned hashes exactly as it
    /// did before the cone.
    std::int16_t face_x{};
    std::int16_t face_y{};
    /// G195: the patient this truck last turned to, so that `Sim::repair_notes` says it once per
    /// change of patient. For the trace alone: no rule reads it, and it is neither hashed nor
    /// dumped.
    UnitId turned_to{};
    /// A TURN-LIMITED MACHINE's heading (only the Walker today: `UnitSpec::turn_decidegrees`
    /// non-zero), a direction scaled so its larger component is `kHeadingScale`; both zero means it
    /// has never turned and points +Y (yaw 0, as `Headings` draws a hull that has not moved). Every
    /// other kind turns at once and has no heading in the sim, so theirs stay zero. Hashed only
    /// when set, so a battle with no Walker that has turned hashes as before.
    std::int32_t heading_x{};
    std::int32_t heading_y{};
    /// G199: THE WEAPON ON THIS ONE, when it is not its kind's own (`UnitSpec::weapon`); none means
    /// the kind's, which is every unit of every battle before it. Read it through `weapon_of` or
    /// `gun_of` (spec.hpp), never alone. Set when the unit is made, from the scenario's `weapon` or
    /// its queue entry's, and kept through a turret's deploy and un-deploy: it is the same unit.
    /// Hashed and dumped only when set, so a battle with none hashes and dumps as before.
    WeaponId weapon{};
    /// This unit's build queue, if it is a producer (see `is_producer`). Hashed only when it holds
    /// an entry, for the same reason.
    BuildQueue queue{};
    /// A PLACED BUILDING turned a quarter (`~ Rotate Buildings`): its footprint's width and height
    /// are swapped. Only a placed building's is ever set; hashed only when set.
    bool turned{};
    bool alive{true};
    /// A POWER LUNG's structure (N3): the unit this component is built into; none for every other
    /// kind. Hashed only when set.
    UnitId host{};
    /// A DEAD Power Lung being restored: the ticks of the restoration still to run, counted down
    /// only while a friendly Constructor is within reach of the host. Non-zero IS "paid for"
    /// (`kLungRestoreCost` was taken on the tick it started). Hashed only when non-zero.
    std::uint16_t restore_left{};
    /// A BUILDING STILL BEING BUILT (round 18, K2): the ticks of construction it has LEFT. Set to
    /// the kind's `build_ticks` when a Constructor places it, counted down only while a friendly
    /// Constructor is within `kBuildReachTiles` of its footprint, and zero for a building that
    /// stands -- which is every building a scenario deploys or spawns. Hashed only when non-zero,
    /// so a battle with no site under construction hashes exactly as it did before there was one.
    std::uint16_t build_left{};
    /// THE JUMP (M5): how high the unit's body is lifted above the ground under it, in height units
    /// (`kHeightUnitsPerTile` to a tile), Q16.16; zero is ON THE GROUND, which is every unit until
    /// one jumps or falls. The mover asks a volume whether it blocks "at this height"
    /// (`volume_stops`), so a raised unit passes what a grounded one cannot. Hashed only while the
    /// unit is in the air.
    ///
    /// THE REFERENCE FRAME (G8). It is still measured from the ground under the unit, but IN THE
    /// AIR THE HEIGHT THAT IS KEPT IS THE UNIT'S OWN: the ground's height plus this. A tick in the
    /// air moves that height by `lift_v`, the unit across the map, and only then measures `lift`
    /// again against the ground it is now over (`rise`, `settle`). Until G8 the ground's fall was
    /// the unit's fall -- the frame itself moved -- so a unit driven off a cliff went down it at
    /// once.
    Fixed lift{};
    /// Its vertical speed, height units a tick, Q16.16, in the world's frame (not the ground's):
    /// set by a `Jump`, or by the ground falling away (`falls_off`), and spent by gravity -- a
    /// jump's `kJumpGravity`, a fall's `kGravityHeightRaw` (`falling`). Zero with `lift` zero IS
    /// grounded (`airborne`).
    Fixed lift_v{};
    /// THE FALL (G8): this flight began with the ground falling away under the unit, not with a
    /// jump, so it falls at the Earth's gravity (`kGravityHeightRaw`), where a jump keeps the
    /// chosen `kJumpGravity` it was tuned with. Set only in the air; hashed only when set.
    bool falling{};
    /// THE ROLL (G7): how fast the ground is carrying this unit while NOBODY DRIVES IT, raw tiles
    /// a tick in the plane -- gravity's gain less friction's, a tick at a time (`slide_tick`). Zero
    /// for a unit held by friction, driven, planted or in the air, which is every unit on every
    /// slope gentler than 25.6 a tile -- unless its driver has released the grip (G10,
    /// `grip_released`): then friction is zero, the roll is gravity's alone and is kept while it
    /// drives as well, on top of its engine's step; hashed only when non-zero, so a battle where
    /// nothing rolls hashes as it did before there was one. (G8: in the air the unit's speed across
    /// the map is `vx`/`vy`, frozen at the speed it left the ground with; it LANDS with that speed
    /// as its roll, which an engine then takes over and friction otherwise spends.)
    Fixed roll_vx{};
    Fixed roll_vy{};
    /// THE GRIP RELEASED (G10): the driver holds the boost (`orders::Boost`), so the ground does
    /// not hold this unit -- friction is zero (`kNoFriction`) and its roll keeps all of gravity's
    /// pull, driven or not (`press`). Set and cleared only by the order, and cleared when the helm
    /// leaves the unit; hashed only when set, so a battle nobody boosts in hashes as before.
    bool grip_released{};
    /// G154: the way on, for the one unit the player DRIVES; at rest for every other (the mover
    /// clears it), so it is hashed only while moving and a battle nobody drives in hashes as it did
    /// before there was one. A dump does not write it: replaying the commands rebuilds it.
    HelmWay way{};
    /// G124: THE POSTURE (`posture.hpp`): what this unit does with what it knows when it holds no
    /// order. Set at spawn (or when a producer makes it) from the scenario's `stance`, and since
    /// G126 by the stance menu's `orders::SetPosture` -- both through `take_posture`. Not in the
    /// hash: it is a function of the scenario text and the command log, both of which a dump
    /// carries. `Stand` (zero) for every unit of every battle before G124.
    Posture posture{};
    /// G187: the stance the FILE asked of a turret, which has none (`take_posture`); `Stand` when
    /// it asked for nothing else, and once `Sim::stance_notes` has said so. For the trace alone: no
    /// rule reads it, and it is neither hashed nor dumped.
    Posture posture_ignored{};
    /// G124: where the posture's errand stands (`PostureLeg`). Hashed, and written by the dump,
    /// only for a unit whose posture is not `Stand`, so a battle with no stance in it hashes and
    /// dumps exactly as it did before there was one.
    PostureLeg posture_leg{};
    /// G125: THE POST (`stationed_at`) -- where the return leg ends, and what it resumes there
    /// (`PostKind`). Given at spawn (or when a producer makes it) to a unit whose posture has one
    /// (`posture_has_post`), moved by a `GuardAt` (a hold), and remembered from a scavenger's pool
    /// when it flees. The RETURN LEG is no order: the posture step posts the unit's own `MoveTo`
    /// to this place (`PostureLeg::Return`), as it posts every errand, so the command log, which
    /// records orders, is not touched. Hashed and dumped only while `holds_return_state`.
    PostKind post{};
    Fixed post_x{};
    Fixed post_y{};
    /// G125: A HIT TO ANSWER, pending the unit's next posture beat: the TILE the shot came from
    /// (the shooter's, as the bolt landed). `retaliate` sets it on its own hit, `defend` when a
    /// friend on its own radar is hit. G173: a kind that runs from the hostile
    /// (`runs_from_hostile`) keeps the place alone, with `flee`. Hashed only while
    /// `holds_return_state`.
    bool alarm{};
    std::int16_t alarm_x{};
    std::int16_t alarm_y{};
    /// G125: a hit left its hull at or below `flee_on`: `withdraw` runs at its next beat.
    bool flee{};
    /// G125: RETALIATE'S LATCH. Once hit, it stays provoked FOR THE BATTLE -- he chose "you shoot
    /// at me, I'm going to shoot at your whole family" over a calm-down timer -- so from that hit
    /// on it acts on what its own radar sees, as `seek` does. Never cleared.
    bool provoked{};
    /// G155: WHO IT IS RUNNING TO: the service bay or truck a flight (`PostureLeg::Flee`) is to, so
    /// a truck that drives off is followed and a dead one given up; none on a flight to its post,
    /// or (G173) away from a hostile. Hashed only while set. A dump does not write it: replaying
    /// the commands rebuilds it.
    UnitId refuge{};
    /// G167: THE FRIEND A WORKER ON `defend` STANDS BY (`shields`), and where that friend stood
    /// when its spot was last chosen (`defend_spot`): two tiles from there it is chosen again. The
    /// THREAT is `alarm_x/alarm_y`, which stay after the alarm is answered. `ward_beats` is the
    /// posture beats since that friend was last hit (`kWardQuietBeats`, sim.cpp). Hashed and dumped
    /// only while there is a friend.
    UnitId ward{};
    Fixed ward_x{};
    Fixed ward_y{};
    std::uint8_t ward_beats{};
    /// G166: THE HUNT OF A WORKER (`Movement::Roam`). The heading it keeps, scaled as `heading_x`
    /// is and both zero while it does not roam; the tile it was last seen to change to; and the
    /// posture beats it has been on that tile, zero while it is at work and not driving on. Hashed
    /// and dumped only while it has a heading, so a battle in which no worker hunts is as before.
    std::int32_t roam_x{};
    std::int32_t roam_y{};
    TileXY roam_tile{};
    std::uint8_t roam_beats{};
    /// G166: the way a scavenger or a truck last MOVED (its last velocity that was not zero), the
    /// heading a hunt begins with. A function of the battle so far that nothing but the start of a
    /// hunt reads, so it is neither hashed nor dumped: a replay rebuilds it.
    std::int32_t went_x{};
    std::int32_t went_y{};
    /// G125: the leash (`leash`, metres in the file) as a raw distance, and `flee_on` (per cent).
    /// Like `posture`, functions of the scenario text (and, for `flee_on` since G126, of the menu's
    /// `orders::SetFleeOn` in the command log), so neither is hashed nor dumped.
    std::int32_t leash_raw{leash_raw_of(kDefaultLeashMetres)};
    std::uint8_t flee_on{kDefaultFleeOn};
    /// G125: the stance was written for this unit's GROUP (not inherited from its side), or (G126)
    /// chosen for it from the stance menu. A scavenger at a pool with none of its own is posted
    /// there with `withdraw` BY DEFAULT; one given a stance keeps it (bait is a tactic). Scenario
    /// text and command log again: not hashed.
    bool posture_written{};
    /// G163: who its gun picks among what it can see and reach (`target_choice.hpp`), from the
    /// scenario's `target`. Scenario text, like `leash_raw`: neither hashed nor dumped.
    TargetChoice target_choice{};
    /// G168: HE PUT IT HERE (`work_from`). A unit with work of its own that arrived where a
    /// `MoveTo` or a `GuardAt` sent it, and that no stance of its own takes to work from there. Any
    /// later order of the hull lifts it, and so does choosing a stance; a flight does not. Set for
    /// either side (the sim cannot tell who gives an order). Hashed and dumped only while set, so a
    /// battle in which no worker was moved hashes and dumps as before.
    bool placed{};
    /// G168: this scavenger takes no pool of its OWN accord (`orders::KeepWheels`): the commander
    /// that said so hands the pools out. Hashed and dumped only while set.
    bool keeps_wheels{};
    /// G180: a unit STEPPING ASIDE for a building (`orders::StepAside`). Hashed and dumped only
    /// while it walks, so a battle in which nobody is swept hashes and dumps as before.
    Aside aside{};
};

/// G165: A WORKER is a kind that drives and carries no weapon. The six there are;
/// test_unarmed_stance holds this list to the unit sheet (spec.hpp, which includes this file and
/// not the reverse).
[[nodiscard]] constexpr bool is_worker(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::Scavenger:
    case UnitKind::Recycler:
    case UnitKind::Tug:
    case UnitKind::Constructor:
    case UnitKind::ServiceTruck:
    case UnitKind::ServicePod:
        return true;
    default:
        return false;
    }
}

/// G173: A KIND THAT RUNS AWAY FROM THE ENEMY (Harri: "run away to "safety", meaning away from the
/// enemy or whatever"), not towards a mender: the builder and the recycler on wheels, which a side
/// can least afford to drive through a gun to its base. Every other kind's flight is G155's.
[[nodiscard]] constexpr bool runs_from_hostile(UnitKind kind) noexcept {
    return kind == UnitKind::Constructor || kind == UnitKind::Recycler;
}
/// G173: how far that flight goes, in tiles, at most.
inline constexpr int kSafetyTiles = 20;

/// G166: A WORKER WHOSE WORK IS A TARGET, as an enemy is a gun's (`work_target`, sim.cpp): the
/// scavenger's is scrap and pools, the service truck's a hurt friend. The pod and the tug have none
/// (nothing in the sim gives them any), and the Constructor and the recycler are told where to
/// build.
[[nodiscard]] constexpr bool has_work(UnitKind kind) noexcept {
    return kind == UnitKind::Scavenger || kind == UnitKind::ServiceTruck;
}

/// G166: whether `posture` sends a unit of `kind` after its WORK: `seek`, `hunt` and `leash`, for a
/// kind that has some, and since G168 `retaliate`, which works as `seek` does and lets no hit break
/// it off (no row of the table that approaches ever flees). `defend` names no work: it is
/// `shields`.
[[nodiscard]] constexpr bool works_on(UnitKind kind, Posture posture) noexcept {
    return has_work(kind)
           && (posture == Posture::Seek || posture == Posture::Hunt || posture == Posture::Leash
               || posture == Posture::Retaliate);
}

/// G167: whether `posture` has a unit of `kind` STAND BY AN ARMED FRIEND that is hit, having no gun
/// to answer with: `defend`, for the two kinds the menu offers it to -- the truck behind the
/// friend, the scavenger in front of it (`defend_spot`, sim.cpp).
[[nodiscard]] constexpr bool shields(UnitKind kind, Posture posture) noexcept {
    return has_work(kind) && posture == Posture::Defend;
}

/// G166: the movement column as `kind` acts on it: the row's, but a worker has no enemy base to
/// march on, so its `hunt` roams.
[[nodiscard]] constexpr Movement movement_for(UnitKind kind, Posture posture) noexcept {
    return posture == Posture::Hunt && works_on(kind, posture) ? Movement::Roam
                                                               : posture_row(posture).movement;
}

/// G165: THE POSTURE A UNIT TAKES WHEN NOBODY WROTE ONE FOR IT -- no `stance` for its group, none
/// for its side -- a property of the KIND, as `body_radius` is (ruled 2026-12-26).
[[nodiscard]] constexpr Posture default_posture(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::ServicePod:
        return Posture::Bolt;    // fast and thin: running costs it little, one hit costs it a lot
    case UnitKind::Scavenger:    // a sighting is no reason to leave a pool; a hit is
    case UnitKind::ServiceTruck: // its work is near the fighting: at sight it would never mend
    case UnitKind::Recycler:     // the base on wheels: slow, so it goes only when it is touched
    case UnitKind::Constructor:  // it builds at the front: a sighting must not stop a site
    case UnitKind::Tug:          // it hauls where the wrecks are: the same
        return Posture::Withdraw;
    default:
        return Posture::Stand; // a gun stands and fights, and a building stands
    }
}

/// G165/G166: what a SIDE's `stance` (none: the side wrote none) makes of a unit whose group wrote
/// none. THE SIDE'S STANCE IS FOR ITS GUNS: no word of it reaches a worker, which takes its group's
/// stance, the menu's, or its kind's default. "The tanks stand" (`[alien] stance = "stand"`) must
/// not idle that side's economy by accident. A turret is ASKED here like any gun; that it has no
/// stance (G187) is `take_posture`'s rule, which every path goes through.
[[nodiscard]] constexpr Posture posture_under_side(UnitKind kind,
                                                   std::optional<Posture> side) noexcept {
    return side.has_value() && !is_worker(kind) ? *side : default_posture(kind);
}

/// G165: the `flee_on` a unit takes when its group wrote none: a worker runs at the first scratch.
[[nodiscard]] constexpr int default_flee_on(UnitKind kind) noexcept {
    return is_worker(kind) ? kWorkerFleeOn : kDefaultFleeOn;
}

/// G165: whether the unit acts on its KIND's posture and not on one written for it. Such a posture
/// is what it does when nobody has said otherwise, so an order suspends it and does not end it
/// (`posture_takes_order`, sim.cpp), as the posted scavenger's always was.
[[nodiscard]] constexpr bool on_kind_default(const Unit& unit) noexcept {
    return !unit.posture_written && unit.posture != Posture::Stand
           && unit.posture == default_posture(unit.kind);
}

/// G125: whether the unit holds any return-leg state: a post, a pending hit, a fleeing or provoked
/// unit, a leg under way. False for every unit of a battle with no stance in its file (unless a
/// scavenger at a pool flees by default), and then the hash and the dump carry none of it.
[[nodiscard]] constexpr bool holds_return_state(const Unit& unit) noexcept {
    return unit.post != PostKind::None || unit.alarm || unit.flee || unit.provoked
           || unit.posture_leg != PostureLeg::Free;
}

/// G166: whether `unit` is one its STANCE sends to work: on a row that does (`works_on`), with no
/// order holding it. Nobody drives it: the caller says so. G167: or one on `defend` (`shields`),
/// which has no work: it stands by at its post, and does not leave it for a pile or a pool.
[[nodiscard]] constexpr bool works_by_stance(const Unit& unit) noexcept {
    return (works_on(unit.kind, unit.posture) || shields(unit.kind, unit.posture))
           && unit.posture_leg != PostureLeg::Ordered;
}

/// G168: WHO DECIDES WHAT A WORKER DOES NOW. THE RULE, and the one place it is written (Harri: "Yes
/// to all, but 'hold' it something should make it refrain, to stay in the spot I put it"):
/// ORDER > THE SPOT HE PUT IT > A STANCE HE CHOSE > AUTO-WORK > NOTHING.
enum class WorkFrom : std::uint8_t {
    Order,   ///< it is on an errand it was given (or, on its default, running from a hit)
    Spot,    ///< it was put here (`Unit::placed`): it stays, and does no work
    Stance,  ///< `seek`, `leash`, `hunt`, `retaliate` or `defend` chooses for it (`work_step`)
    Auto,    ///< nobody said anything: it finds work by itself
    Nothing, ///< `stand`, or a kind with no work
};

[[nodiscard]] constexpr WorkFrom work_from(const Unit& unit) noexcept {
    if (!has_work(unit.kind)) {
        return WorkFrom::Nothing;
    }
    // A trip to a pile is nobody's order (`scavenge_step` makes it): it asks who may end it.
    if (unit.stance != Stance::Idle && unit.stance != Stance::Fetch) {
        return WorkFrom::Order;
    }
    if (unit.placed) {
        return WorkFrom::Spot;
    }
    if (works_by_stance(unit)) {
        return WorkFrom::Stance;
    }
    return unit.posture == Posture::Stand ? WorkFrom::Nothing : WorkFrom::Auto;
}

/// G165: a worker at rest on its kind's default: nothing pending, nowhere to be. Its posture and
/// its post are then functions of the scenario and the commands, as `Unit::posture` always was, so
/// neither the hash nor the dump carries them: a battle in which no worker runs hashes and dumps
/// as it did before the workers had a default.
[[nodiscard]] constexpr bool at_rest_on_default(const Unit& unit) noexcept {
    return on_kind_default(unit) && unit.posture_leg == PostureLeg::Free && !unit.alarm
           && !unit.flee && !unit.provoked && unit.post != PostKind::Pool;
}

/// True while `unit` is in the air (a jump begun and not yet landed).
[[nodiscard]] constexpr bool airborne(const Unit& unit) noexcept {
    return unit.lift.raw != 0 || unit.lift_v.raw != 0;
}

/// A Constructor must be within this many TILES of a site's footprint (the nearest point of its
/// rectangle) for the site to progress. The owner's "within one block" -- his block is this tree's
/// tile.
inline constexpr int kBuildReachTiles = 1;

/// THE POWER LUNG (N3). A Lung's hit points: a fraction of a building's (`kPlacedBuildingHp`), so
/// a gun that points at it kills it long before it could kill the structure. PROVISIONAL.
inline constexpr std::uint16_t kLungHp = 30;
/// RESTORING A DEAD LUNG IS CHEAP, deliberately (his rule 4: "They are easy to repair" -- the
/// counter-play is a raid, not a demolition): a few scrap and a few seconds, against the Gun
/// Spire's 75 scrap and 1500 ticks. A test pins both as small fractions of the structure's.
/// PROVISIONAL: he has given no figure.
inline constexpr std::uint16_t kLungRestoreCost = 5;
inline constexpr std::uint16_t kLungRestoreTicks = 90;

/// True while `unit` is a site still being built: solid like any building, but not yet standing.
[[nodiscard]] constexpr bool under_construction(const Unit& unit) noexcept {
    return unit.build_left != 0;
}

/// A turret is a DEPLOYABLE weapon: it crawls unmounted and cannot fire, and it mounts after this
/// many ticks (3 s) of unbroken stillness. Moving unmounts it (see kUnmountTicks).
inline constexpr std::uint16_t kMountTicks = 90;

/// A MOUNTED turret told to move first spends this many ticks (3 s, as long as mounting takes)
/// unmounting, during which it neither moves nor fires; only then does it crawl.
inline constexpr std::uint16_t kUnmountTicks = 90;

/// True when the gun may fire. Every other kind fires on the move, so it is always "mounted".
///
/// A DEPLOYED turret fires from the tick it exists until an un-deploy begins: `deploy_ticks` is the
/// un-deploy's count on that kind, so a non-zero count is a gun coming off its mount.
[[nodiscard]] constexpr bool is_mounted(const Unit& unit) noexcept {
    if (unit.kind == UnitKind::DeployedTurret) {
        return unit.deploy_ticks == 0;
    }
    return unit.kind != UnitKind::Turret || unit.still_ticks >= kMountTicks;
}

/// Frozen balance (M2). These live in the contract on purpose: a test asserts "a tank shot
/// costs a factory 8 hit points", and that must be a property of the game, not of whatever the
/// implementation happened to pick.
inline constexpr std::uint16_t kTankHp = 100;
inline constexpr std::uint16_t kTurretHp = 150;
inline constexpr std::uint16_t kFactoryHp = 400;
/// A follower holds within this many tiles of the unit it follows, and closes in when outside it.
inline constexpr int kFollowRadiusTiles = 4;
/// G119: A FOLLOWER KEEPS OFF ITS LEADER'S GOAL. A leader heading for a spot (a scavenger's pile, a
/// Go To) or working one is given this many tiles round it (centre to centre); a follower inside
/// that disc goes to the spot `kFollowBehindTiles` out from the goal, on the leader's side, and
/// holds there. Collection needs the pile's own tile, so a follower parked on it is a hard block.
inline constexpr int kFollowKeepOffTiles = 2;
inline constexpr int kFollowBehindTiles = 3;
inline constexpr int kRepairRadiusTiles
    = 6; ///< a standing friendly service bay mends units this near
/// N9: THE THINK BEAT, 15 ticks (half a second). The cadence the AI's controllers think on and the
/// idle tanks' defence uses (`game::kDefendCadence` is this), and now the cadence on which a gun
/// chooses its target and proves a line of sight to it. Between beats a gun keeps its choice.
inline constexpr int kThinkBeatTicks = 15;
inline constexpr int kRepairTickInterval = 6; ///< ...by 1 hp every this many ticks
/// SERVICE TRUCKS. A truck mends a friendly unit by `max_hp / kServiceRepairTicks` a tick at its
/// closest, whatever the unit is, so the time to mend scales with max hit points exactly as the
/// time to destroy it does: 20 s for a tank (Harri's figure), 80 s for a factory. This is the ONE
/// rate; no kind has a number of its own.
inline constexpr int kServiceRepairTicks = 20 * kTicksPerSecond;
inline constexpr int kServiceRepairRadiusTiles = 6; ///< a truck mends only what is this close
/// How near a truck SENT to a patient (`orders::Repair`) comes before it holds: well inside the
/// radius, so it mends at over four fifths of the full rate, and clear of a 2x2 building's edge.
inline constexpr int kServiceRepairApproachTiles = 3;
/// THE TRUCK KEEPS WORKING (G112, Harri: "once it has been repaired, or completely destroyed, the
/// service trucks will go to another asset nearby and fix it automatically"). A truck holding a
/// Repair order whose patient is whole or gone looks for the nearest OTHER hurt friend within this
/// many tiles of ITSELF and goes on to that. Twelve: twice the six tiles it mends across, so what
/// it picks is a short drive off, not the next tile along, and no more than a screen's width, so
/// it never crosses the map on its own. Past it the truck idles where it stands.
inline constexpr int kServiceRepairSearchTiles = 12;
/// How hard one truck mends at distance `d`, in 65536ths of the full rate: the full rate at
/// d = 0, falling LINEARLY IN d^2 (integers all the way; no square root) to `kServiceRepairEdge`
/// at the radius. Closer is faster, and a truck on the very edge still mends, half as quickly.
inline constexpr std::int64_t kServiceRepairFull = 1 << 16;
inline constexpr std::int64_t kServiceRepairEdge = 1 << 15;
/// THE SHOTGUN BEAM (AJ). A truck's mending of a patient is the distance weight above times a SHARE
/// set by how near the truck's facing the patient lies: cos^2 of the angle between them, which is
/// 1.00 dead ahead, 0.75 at 30 degrees, 0.50 at 45, 0.25 at 60 and 0.00 at 90 -- Harri's "shotgun
/// microphone" -- and ZERO for anything behind. In integers it is
/// `dot^2 / (|to patient|^2 * |facing|^2)`, no square root. Everything in reach and ahead of the
/// truck's side-line is mended; the centre simply gets the most.
/// THE KNOB: the share is raised to this power. 1 is cos^2, the wide shotgun; 2 is cos^4, a tighter
/// one (0.56 at 30 degrees, 0.25 at 45). It is the one number that sets the angle and the drop-off.
inline constexpr int kServiceRepairConePower = 1;
/// A turn-limited machine's stored heading is scaled so its larger component is this
/// (`Unit::heading_x`).
inline constexpr std::int32_t kHeadingScale = 1 << 16;
/// A truck's stored facing is scaled so its larger component is this (`Unit::face_x`).
inline constexpr int kServiceFacingScale = 1024;
/// G195: how fast a STANDING truck turns to its patient, in tenths of a degree a tick: three
/// degrees, so a quarter turn takes one second and an about-turn two. A moving truck is not turned:
/// it points the way it drives.
inline constexpr std::uint16_t kServiceTurnDecidegrees = 30;
/// The vector to the patient is read in this many raw Q16.16 units at a time (1/256 of a tile), so
/// that the squared products below stay inside 64 bits at the reach of `kServiceRepairRadiusTiles`.
inline constexpr std::int64_t kServiceConeStep = 256;
/// What truck `truck` gives patient `patient` per tick, in 65536ths of the full rate: the distance
/// weight times the cone's share, or zero when the patient is out of reach, behind the truck, or
/// abeam of it. `service_repair_step` sums it over trucks; the scene asks it to draw only the beams
/// that mend.
[[nodiscard]] std::int64_t service_repair_weight(const Unit& truck, const Unit& patient) noexcept;
/// The unit `Unit::repair_frac` counts in: a hit point is this many `max_hp * weight` units, so
/// that a full-rate truck adds `max_hp * kServiceRepairFull` of them a tick and the hit point
/// completes after `kServiceRepairTicks` of that for a unit with one hit point to its name.
inline constexpr std::int64_t kServiceRepairHitPoint = kServiceRepairTicks * kServiceRepairFull;
/// RECYCLE. What one recycled unit returns to its side's scrap reserve, in the same delivered loads
/// the ledger counts. PROVISIONAL: one flat number is refunded for every kind, chosen to be tunable
/// in one place, not a designed economy; a refund that follows each kind's own
/// `spec_of(kind).cost()` would replace it. A recycled unit leaves NO wreckage -- its value goes to
/// the ledger instead of onto the ground -- so a recycle is not a second harvest of the same hull.
inline constexpr std::uint16_t kRecycleOre = 2;
/// WHAT A RECYCLED UNIT IS WORTH (G3, Harri: "they should get un-built and increment the amount of
/// scrap in the stores"): HALF of what it cost to build, `spec_of(kind).cost() / 2`, so a recycle
/// is never a free undo -- a tank (55) returns 27, a turret (40) 20, a scavenger (20) 10. A kind
/// with no price (cost 0) still returns `kRecycleOre`, the old flat floor. The value is declared
/// in `spec.hpp` as `recycle_refund`; this line says WHY half, and the one place to change it is
/// `kRecycleRefundDivisor`.
inline constexpr int kRecycleRefundDivisor = 2;
/// How far from a producer's centre a built unit may be put, `clearance` kept from every other: the
/// half of the 8 x 8 footprint every producer stands on (4 tiles, round 19, L2) and the three tiles
/// of yard it had beyond a point.
inline constexpr int kBuildSpawnRadiusTiles = 7;
inline constexpr std::uint16_t kTankDamage = 8;
inline constexpr std::uint16_t kTurretDamage = 12;
inline constexpr std::uint16_t kTankCooldownTicks = 15;
inline constexpr std::uint16_t kTurretCooldownTicks = 20;
inline constexpr std::int32_t kTankSpeedRaw = 13107; ///< 0.2 tiles/tick = 6 tiles/second
/// A turret crawls at a quarter of tank speed (0.05 tiles/tick = 1.5 tiles/second): a defense that
/// can be repositioned, not a rolling wall of guns.
inline constexpr std::int32_t kTurretSpeedRaw = kTankSpeedRaw / 4;
/// A strafe slides at this fraction of the unit's speed (3/4), in integer parts.
inline constexpr std::int64_t kStrafeSpeedNumerator = 3;
inline constexpr std::int64_t kStrafeSpeedDenominator = 4;
inline constexpr std::int32_t kTankRangeRaw = 12 << 16; ///< 12 tiles
inline constexpr std::int32_t kTurretRangeRaw = 16 << 16;
inline constexpr std::int32_t kArriveRadiusRaw = 1 << 16; ///< 1 tile

// VEHICLES AND EACH OTHER. A vehicle cannot be driven through another. A FRIEND in the way is
// stepped round (G13, "the mover would step aside"): the mover plans round it and slides past it,
// or waits while a way round exists -- and, where the planner finds NO way round, shoves it (his
// ruling, "If there is no way around, pushing is completely acceptable"): route first, push last.
// See `move`. A FOE in the way is SHOVED: the mover pushes it along with it, and pays for it. No
// wall -- see `shove_step`.
/// How close two vehicle centres may come before one is "in" the other: three quarters of a tile.
/// Spawn placement keeps units a whole tile apart, so a fresh battle starts with nobody touching.
inline constexpr std::int32_t kBodyRadiusRaw = (3 << 16) / 4;

/// G117, THE BODY RADIUS IS A PROPERTY OF THE KIND. `kBodyRadiusRaw` above is what two TANKS keep
/// between their centres; it was the one number for every kind, so ten turrets (a 2 m barrel) and
/// ten scavengers (a 1.88 m scoop out front) were packed as close as ten tanks. Each kind now has
/// its own `body_radius`, and two vehicles keep `clearance` -- the SUM of their two radii --
/// between their centres. Two tanks therefore keep exactly `kBodyRadiusRaw`, as they always did.
///
/// WHERE THE NUMBERS COME FROM: THE DRAWING, as `body_height_of` does. A kind's radius is HALF of
/// the farthest it is drawn to reach from its centre in plan, rounded UP to an eighth of a tile (a
/// tile is 2 m, so 0.25 m) -- so two of a kind stand a whole reach apart. `game::shape_extent` and
/// the turret's gun numbers are the reference; test_body_radius.cpp measures the drawing and fails
/// when a model is redrawn past its radius.
/// The tank's is the hull's corner, sqrt(1.3^2 + 0.6^2) = 1.432 m = 0.716 tile, so 0.75 tile and
/// a radius of 0.375. The turret's is the barrel's tip, `game::kTurretBarrelTip` = 2.0 m = 1.0
/// tile, so a radius of 0.5. The scavenger's is the scoop's corner, sqrt(1.88^2 + 0.62^2) = 1.98 m
/// = 0.99 tile, so 1.0 tile and a radius of 0.5.
///
/// G185: EVERY MOBILE KIND, by the same rule, none of them under the tank's (a kind drawn smaller
/// -- the bike, the pod -- stands no closer than it did). The hover tank, the APC and the service
/// truck reach 1.616 m, the tug 1.569 m: 0.875 tile, a radius of 7/16. The bomber's wing corner
/// is 1.806 m: 1.0 tile, a radius of a half. The wheeled recycler is not an authored shape: it is a
/// solid body in the ground (`kRecyclerBodyRadiusTiles`), and this number is not asked for its
/// size. THE WALKER'S IS ITS WHOLE REACH, NOT HALF. It reaches 1.093 m, so half of it is less than
/// the tank's radius it already had -- and he still saw his walkers inside each other: half a reach
/// keeps two of a kind apart side by side, not nose to nose. 9/16 of a tile keeps two walkers 2.25
/// m apart, past both reaches (2.19 m) whichever way each faces, and past the gun arm (1.8 m).
[[nodiscard]] constexpr std::int32_t body_radius(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::Turret:
    case UnitKind::DeployedTurret:
    case UnitKind::Scavenger:
    case UnitKind::Bomber:
        return 1 << 15; // half a tile
    case UnitKind::HoverTank:
    case UnitKind::Apc:
    case UnitKind::Tug:
    case UnitKind::ServiceTruck:
        return (7 << 16) / 16;
    case UnitKind::Walker:
        return (9 << 16) / 16;
    default:
        return kBodyRadiusRaw / 2; // three eighths of a tile
    }
}
/// How far apart two vehicles' centres must stay: the sum of their radii.
[[nodiscard]] constexpr std::int32_t clearance(UnitKind a, UnitKind b) noexcept {
    return body_radius(a) + body_radius(b);
}
static_assert(clearance(UnitKind::Tank, UnitKind::Tank) == kBodyRadiusRaw,
              "two tanks keep what they always kept");
/// THE COST OF A SHOVE: a unit pushing another moves at this fraction of its speed (2/3) -- the
/// number "with difficulty" is. The shoved vehicle is carried the pusher's step, so the pair moves
/// at two thirds of the pusher's free speed.
inline constexpr std::int64_t kShoveSpeedNumerator = 2;
inline constexpr std::int64_t kShoveSpeedDenominator = 3;
/// The deadlock breaker: after this many consecutive ticks of shoving (1.5 s) a unit stops
/// colliding with what it is shoving until it has been clear of it for a tick. Two vehicles each
/// shoving the other cancel out; without this they could hold one another for ever. A FRIEND is
/// shoved only when the mover has no way round it (G13's fallback), so this lets a unit through a
/// friend only then -- the guarantee that two friends never hold each other for good.
inline constexpr std::uint16_t kShoveYieldTicks = 45;
/// G119: A FRIEND STANDING ON THE GOAL IS SHOVED OFF IT. A unit whose drive ends beside a goal that
/// a standing friendly vehicle covers moves that vehicle to the nearest free tile (Chebyshev rings
/// out from the goal's tile, up to this many, rows in order within a ring), asked on a beat of
/// `kGoalShoveBeatTicks` (phased by unit id) so a refusal does not search every tick.
inline constexpr int kGoalShoveRadiusTiles = 4;

/// G137: HOW FAR A TURRET WHOSE DEPLOY SPOT IS TAKEN will go for a free one: the nearest free tile
/// on square rings round the point it was sent to, as far as this many tiles (a 7 x 7 square: forty
/// eight tiles, where a hold is three). Past it the deploy is refused and the order ends.
inline constexpr int kDeployReachTiles = 3;

/// G137: HOW MANY TIMES one deploy order may move its turret on to a new spot before it is refused:
/// a turret stops within a tile of the spot it is sent to, so it can stand on a tile that is taken
/// beside a spot that is free, and it is sent on; this is the bound on that.
inline constexpr std::uint8_t kDeployMoveLimit = 6;

/// G144: A TURRET THAT COULD NOT DEPLOY TRIES AGAIN. A deploy whose drive ended (no route, no
/// headway, or its moves spent) is not over: the turret stands where it is, still under its order,
/// for `kDeployRetryTicks` (ten seconds), then plans again -- at most `kDeployRetries` times IN A
/// ROW, four minutes of standing besides what each drive takes. Then, and only then, the order ends
/// and says so.
inline constexpr std::uint16_t kDeployRetryTicks = 300;
inline constexpr std::uint8_t kDeployRetries = 24;

/// G144: WHERE A TURRET MOVED ON TO A FREE TILE STOPS: half a tile from its centre, so it is ON
/// that tile. An order's own spot is reached within `kArriveRadiusRaw` (a whole tile), as ever; but
/// a turret moved on stands on a tile that is taken, and a free one beside it is already within a
/// tile: stopped there it never drove, and spent its six moves in six ticks without a step.
inline constexpr std::int32_t kDeployMovedArriveRaw = Fixed::kOne / 2;
inline constexpr std::uint32_t kGoalShoveBeatTicks = 8;

// THE MORTAR BIKE'S SHOOT-AND-SCOOT (Harri, 2026-11-03: "they go to a spot, fire their mortar, and
// then move to a different spot immediately"). It is the VEHICLE's doctrine, not its weapon's: the
// bomber shares the mortar and does not do it, and the weapon still owns the range. A bike that is
// ENGAGING (an Attack stance) fires, picks a new spot at once and drives to it while it reloads; a
// bike told to move, guard or patrol does what it was told. The relocation is a step round the
// circle that keeps the target in range (`scoot_spot`), so the next shot still reaches it.
/// Whether this kind relocates after every shot it fires from an Attack stance.
[[nodiscard]] constexpr bool scoots(UnitKind kind) noexcept { return kind == UnitKind::MortarBike; }
/// The circle it scoots round the target is this far inside the weapon's range, so the spot, which
/// is snapped to a tile centre, is never past it. One tile.
inline constexpr std::int32_t kScootMarginRaw = Fixed::kOne;
/// How far, in tiles each way from where it stands, a unit with an Attack order and no line to its
/// target looks for a tile that has one (`firing_spot`). A square of 13 x 13 tiles: it bounds the
/// search, and a hill wider than that leaves the unit where it is.
inline constexpr int kFiringSpotReachTiles = 6;
/// The circle is cut into this many equal sectors; a spot is a sector's point on the circle.
inline constexpr int kScootSectors = 16;
/// A relocation moves one or two sectors, either way round -- on the 13-tile circle that is a
/// 5-tile or a 10-tile hop, which the bike's speed covers inside its 45-tick reload. The SPOT is
/// the hop; the INTERVAL is the reload itself (`WeaponSpec::cooldown`), because a new spot is
/// chosen exactly when a shot is fired and not otherwise.
inline constexpr std::array<int, 4> kScootSectorSteps{-2, -1, 1, 2};

/// The scavenger (C2). Unarmed, and heavily armoured: TWICE the tank's hull, 200 (Harri,
/// 2026-12-18: "Let's DOUBLE the armour on scavengers... They should take a heavy pounding"). It
/// was the tank's own 100 (his 2026-10-30 ruling, "they should take a beating -- they have thick
/// armour"; before that 3/5 of it, 60). He means them to be shot at and survive: killed scavengers
/// scatter scrap, more come to pick it up, and the enemy tries to shoot the thick-skinned,
/// weaponless ones. The arithmetic, so a reader can check the number: a scout deals 4 damage a
/// shot, so a kill takes 50 shots (it took 25 at 100, 15 at 60); a tank deals 8, so 25 (13 at 100).
/// THE CONSEQUENCE HE IS CHOOSING: raiding a scavenger with light weapons stops paying -- the
/// 2026-10-30 worry, that above 100 a 20-scrap unarmed vehicle becomes unraidable, is accepted for
/// the scout; it still dies when focused. Its speed (three quarters of the tank's), its unarmed
/// state and its 20/300 build row are unchanged. The deployed scavenger reads the same constant
/// (`spec.hpp`) and doubles with it.
inline constexpr std::uint16_t kScavengerHp = 2 * kTankHp;
inline constexpr std::int32_t kScavengerSpeedRaw = kTankSpeedRaw * 3 / 4;
/// THE RADAR'S REACH, in tiles: 40 for every kind but the scout, 80 for the scout (VIS, twice as
/// far). It lives in the sim because the sim reads it too -- a scavenger's collection range IS its
/// radar's range (Harri: "they look for scrap in their radar") -- and the game layer's radar takes
/// its numbers from here, so the two cannot drift apart.
inline constexpr int kRadarRadiusTiles = 40;
inline constexpr int kScoutRadarRadiusTiles = 80;
[[nodiscard]] constexpr int radar_radius_tiles(UnitKind kind) noexcept {
    return kind == UnitKind::Scout ? kScoutRadarRadiusTiles : kRadarRadiusTiles;
}

/// How often one idle scavenger takes a piece of scrap from inside its radar, in ticks: once a
/// second. A dial, Harri's to set; several scavengers over ample scrap multiply it.
inline constexpr int kScavengeIntervalTicks = kTicksPerSecond;

/// HOW CLOSE A SCAVENGER MUST BE TO A PILE OF LITTER TO TAKE IT (AR): one tile, the very radius a
/// MoveTo stops in (`kArriveRadiusRaw`). That is the point: a scavenger sent to a pile is, on
/// arrival, by construction inside the radius that collects it, so there is no gap in which it
/// stands "arrived" yet cannot take the pile; and it is tight enough that a pile two tiles off is
/// a drive, not a reach. Litter is collected by a trip (Harri: "it has to actually go to the spot
/// where the scraps are"); the deployed scavenger's pool is a different thing and has no radius.
inline constexpr std::int32_t kScavengeCollectRadiusRaw = kArriveRadiusRaw;

/// G133: HOW LONG A SCAVENGER TRIES BEFORE THE LAST RESORT: 150 ticks, five seconds -- Harri's
/// "after they have tried for a while". Counted in the beats the trip already carries
/// (`fetch_beats`, one per `kScavengeIntervalTicks` held on the same pile without a pickup), so it
/// adds no state. An ordinary trip lands inside it; a unit that is still short of the pile after it
/// is stuck, not slow.
inline constexpr int kScavengeTryTicks = 150;
inline constexpr int kScavengeTryBeats = kScavengeTryTicks / kScavengeIntervalTicks;

/// G133: EMERGENCY REACH -- three tiles instead of one, once `kScavengeTryTicks` have passed and
/// the pile's own tile is not standable or another unit holds it. Three because the rim of a tile a
/// unit cannot enter is about one tile and a quarter from the pile's centre (body radius plus the
/// half tile), and a neighbour holding the tile keeps the next one a body gap (0.75) further off:
/// two and a half measured, three leaves room without making the reach a way to pick up across a
/// battlefield. A dial, Harri's.
inline constexpr std::int32_t kScavengeEmergencyRadiusRaw = 3 << 16;

/// The recycler's hull, and the deployed recycler's. The recycler's is BORROWED from the tank (see
/// its spec entry). The deployed recycler's equals it -- a building that heals or wounds itself by
/// deploying would make the countdown a repair bay -- and it is a DEFAULT, Harri's to change: it is
/// named here, beside the recycler's, so that change is this one line and nothing else.
inline constexpr std::uint16_t kRecyclerHp = kTankHp;
inline constexpr std::uint16_t kDeployedRecyclerHp = kRecyclerHp;

/// DEPLOY: how many ticks a recycler stands at its site before it becomes a `DeployedRecycler` --
/// 300, ten seconds at `kTicksPerSecond`. The one number to change for a faster or slower deploy.
inline constexpr std::uint16_t kDeployTicks = 300;

/// THE SCRAP STORE (Harri, 2026-10-31). A side's store holds this much at the start of the game
/// (Instant Action is always 40; a scenario may supply its own, `Scenario::store_capacity`) and
/// each COMPLETED deployed scavenger adds `kStoreCapacityPerDeployed` -- 40, 60, 80. Space only,
/// never scrap. Losing a deployed scavenger takes the 20 away again and the bank is clamped to what
/// is left.
inline constexpr std::uint16_t kStoreStartCapacity = 40;
inline constexpr std::uint16_t kStoreCapacityPerDeployed = 20;

/// THE TWO POOL RATES (Harri, 2026-11-01: "When the store is in the green section, it accumulates
/// very slowly. When it's in the yellow section, which is what a deployed scavenger gives, it
/// accumulates faster."). A side that holds a deployed scavenger extracts ONE unit per beat, and
/// the beat depends on where the bank's level sits in the store: inside the GOLD band (the bottom
/// `kStoreCapacityPerDeployed` for each deployed scavenger) it is `kPoolFastIntervalTicks`, once
/// the level climbs into the GREEN (the base `kStoreStartCapacity`) it is `kPoolSlowIntervalTicks`.
/// Both are dials, Harri's to set; the fast one keeps the number the single pool rate had, one a
/// second, and the slow one is five times slower. Litter keeps its own, `kScavengeIntervalTicks`.
///
/// THIS DOES NOT CONTRADICT "the rate does not scale with more pools or scavengers". There are
/// exactly these two rates and neither depends on how many scavengers a side has. What a deployed
/// scavenger changes is the SIZE OF THE FAST REGION: the gold band is `kStoreCapacityPerDeployed`
/// tall per deployed scavenger. Three scavengers do not fill faster than one; they give a 60-unit
/// band at the fast rate instead of a 20-unit band. More room AT the fast rate, never a faster
/// rate. The beat is the global tick, not a per-unit timer.
inline constexpr int kPoolFastIntervalTicks = kTicksPerSecond;
inline constexpr int kPoolSlowIntervalTicks = 5 * kTicksPerSecond;

/// THE PASSIVE TRICKLE (G3, Harri: "When no scavenger is deployed, and no scavenger exists, scrap
/// stores should still accumulate, but VERY slowly ... In BattleZone 2, if I wait long enough,
/// scrap accumulates even with no scavenger"). A side that still holds a recycler (vehicle or
/// deployed) is given ONE scrap every `kTrickleIntervalTicks`, whatever else it has: 600 ticks,
/// one every 20 seconds, 3 a minute. It is what ends the soft-lock of "no scavenger, too little
/// scrap to build one": from an empty store a scavenger (cost 20) is affordable after
/// 20 x 600 = 12000 ticks, 400 seconds, 6 min 40 s. It never scales with anything, goes into room
/// the store has (it is never litter) and is not counted as `collected`. A deployed scavenger
/// still out-earns it twentyfold in the gold band (`kPoolFastIntervalTicks`, 30 ticks) and
/// fourfold in the green (`kPoolSlowIntervalTicks`, 150 ticks).
inline constexpr int kTrickleIntervalTicks = 20 * kTicksPerSecond;

/// THE TURRET'S DEPLOY AND UN-DEPLOY (Harri, 2026-11-01: "Deploying takes maybe five seconds" and
/// "I can un-deploy them at will, but it takes maybe three seconds"). Ticks, at `kTicksPerSecond`:
/// 150 is five seconds and 90 is three. Per-entity, like the recycler's and the scavenger's: a
/// turret's deploy is its own number, and nothing else reads these.
inline constexpr std::uint16_t kTurretDeployTicks = 150;
inline constexpr std::uint16_t kTurretUndeployTicks = 90;

/// How long a scavenger stands on its pool before it is deployed, per side: the human and the alien
/// harvester follow identical rules and only this constant may differ (Harri, 2026-10-31). Five
/// seconds, 150 ticks (his, 2026-11-01); it was a DEFAULT borrowed from the recycler's
/// `kDeployTicks`, which keeps its own 300.
inline constexpr std::array<std::uint16_t, 2> kScavengerDeployTicks{150, 150}; ///< by `Side`
[[nodiscard]] constexpr std::uint16_t scavenger_deploy_ticks(Side side) noexcept {
    return kScavengerDeployTicks.at(static_cast<std::size_t>(side));
}

/// HOW MANY TICKS IS THIS UNIT'S `deploy_ticks` COUNT? The one answer, read by the sim's countdowns
/// AND by the HUD's deploy bar, so the bar cannot disagree with the clock (G120: the bar divided
/// every kind by the recycler's 300 and so stopped half way for a 150). A `Recycler` counts
/// `kDeployTicks`, a `Scavenger` `scavenger_deploy_ticks(side)`, a `Turret` `kTurretDeployTicks`
/// and a `DeployedTurret` (its count is the UN-deploy) `kTurretUndeployTicks`. Any other kind keeps
/// no such count; it answers `kDeployTicks` so a caller never divides by zero.
[[nodiscard]] constexpr std::uint16_t deploy_count_ticks(const Unit& unit) noexcept {
    switch (unit.kind) {
    case UnitKind::Scavenger:
        return scavenger_deploy_ticks(unit.side);
    case UnitKind::Turret:
        return kTurretDeployTicks;
    case UnitKind::DeployedTurret:
        return kTurretUndeployTicks;
    default:
        return kDeployTicks;
    }
}

/// "POINTING AT": a vehicle points at a place when the angle between its facing and the line to the
/// place is no more than this -- the same cone the player's assist uses (`kAssistConeDegrees`, 4.0,
/// pinned equal by a test). The sim tests it in integers, as the tangent in millionths:
/// tan(4 degrees) = 0.0699268.
inline constexpr int kPointingConeDegrees = 4;
inline constexpr std::int64_t kPointingConeTanMillionths = 69927;

/// How many tiles a building covers: `width` along x, `height` along y. A footprint is a RECTANGLE
/// (his correction, 2026-11-11: "they are not all completely square? Some are rectangular?"), so
/// the two numbers are separate everywhere they are carried and nothing may reuse one for both.
struct FootprintSize {
    int width{};
    int height{};
    friend constexpr bool operator==(FootprintSize a, FootprintSize b) noexcept {
        return a.width == b.width && a.height == b.height;
    }
};

/// POWER's hull: the tank's, a DEFAULT borrowed like the recycler's (`kRecyclerHp`) -- the owner's
/// to set in a balance pass.
inline constexpr std::uint16_t kPowerHp = kTankHp;

/// The hull of each of the seven buildings K3 adds: the tank's, a DEFAULT -- the owner's to set.
inline constexpr std::uint16_t kPlacedBuildingHp = kTankHp;

/// ROUND 19, L1: EVERY PLACEABLE BUILDING IS FOUR TIMES AS WIDE AND LONG AS IT WAS. The owner,
/// 2026-11-13: "a 'tile' is actually about four tank lengths. Can we make all buildings four times
/// as wide, long, and tall? ... The buildings seem... puny.  So, 1 x 1 becomes 4 x 4.  2 x 1
/// becomes 8 x 4."  The factor is written ONCE, here, and the table below is the figure the owner
/// reads (1x1 -> 4x4) times it, so a number in the table is still the number he said.
///
/// ROUND 19, L2 (the owner: "I'm afraid we also need to scale the factory and recycler, including a
/// deployed recycler"): the DEPLOYED RECYCLER (`kDeployedRecyclerFootprint`) and the FACTORY in
/// BOTH states -- raised by a Constructor or spawned by a scenario -- scale with the rest. They
/// exist in recorded battles, so a bigger footprint changes what those battles do (a unit that
/// walks round the recycler walks round a bigger one): a stated RE-RECORD, each one named in its
/// test with the number it had.
inline constexpr int kBuildingFootprintScale = 4;

/// A footprint as the owner reads it off the game (in the old, small tiles) made
/// `kBuildingFootprintScale` times as wide and long.
[[nodiscard]] constexpr FootprintSize scaled_footprint(int width, int height) noexcept {
    return FootprintSize{width * kBuildingFootprintScale, height * kBuildingFootprintScale};
}

/// POWER's footprint: ONE tile, 1x1 (the owner's ruling, round 18, K1: "I think Power should take
/// up only 1 x 1.  At least that's what their footprint seems to be in BattleZone 2."), now four
/// times that: 4x4. A footprint is measured in TILES (his word for it was "block"). An EVEN side
/// has a corner for a middle, so a building stands at its rectangle's centre (`place_building`).
inline constexpr FootprintSize kPowerFootprint = scaled_footprint(1, 1);

/// The nine buildings' footprints (the owner read them off the game, 2026-11-12), in tiles, times
/// four (L1). RELAY BUNKER and GUN TOWER are PROVISIONAL 1x1 (so 4x4): he did not name them.
/// TRAINING CTR. and TECH CENTRE are the two RECTANGLES, 2x1 (so 8x4).
inline constexpr FootprintSize kFactoryFootprint = scaled_footprint(2, 2);
inline constexpr FootprintSize kRelayBunkerFootprint = scaled_footprint(1, 1); // PROVISIONAL
inline constexpr FootprintSize kArmoryFootprint = scaled_footprint(1, 1);
inline constexpr FootprintSize kServiceBayFootprint = scaled_footprint(2, 2);
inline constexpr FootprintSize kGunTowerFootprint = scaled_footprint(1, 1); // PROVISIONAL
inline constexpr FootprintSize kTrainingCentreFootprint = scaled_footprint(2, 1);
inline constexpr FootprintSize kTechCentreFootprint = scaled_footprint(2, 1);
inline constexpr FootprintSize kBomberBayFootprint = scaled_footprint(2, 2);

/// The ALIEN Builder's six footprints. THE OWNER'S (2026-11-13), no longer provisional for the
/// three he corrected: STRONGHOLD 4x4, KILN 8x8, ANTENNA 8x8. The GUN SPIRE, DOWER and JAMMER
/// stay as chosen by the job each does on the human side (gun tower 1x1, service bay 2x2, a small
/// 1x1) -- still the assistant's, not his. AN UPGRADE DOES NOT CHANGE THE FOOTPRINT (his
/// correction): the Forge is the Kiln at 8x8 and the Overseer Array is the Antenna at 8x8, so a
/// footprint belongs to the BUILDING and an upgrade replaces it with one of the same size. ALL SIX
/// ARE SQUARE (his belief; that side has no overhead view to measure from), so turning changes
/// nothing. (Each times `kBuildingFootprintScale`.)
inline constexpr FootprintSize kKilnFootprint = scaled_footprint(2, 2);
inline constexpr FootprintSize kGunSpireFootprint = scaled_footprint(1, 1);
inline constexpr FootprintSize kAntennaFootprint = scaled_footprint(2, 2);
inline constexpr FootprintSize kDowerFootprint = scaled_footprint(2, 2);
inline constexpr FootprintSize kStrongholdFootprint = scaled_footprint(1, 1);
inline constexpr FootprintSize kJammerFootprint = scaled_footprint(1, 1);

/// A kind that is BUILT WITH A POWER LUNG (N3): the six alien buildings. Completing one completes
/// its Lung -- no separate placement, no extra cost -- and losing the Lung disables it. (The
/// Matriarch is not one of these: it is a deployed unit, not a Builder's building. The Forge's and
/// the Overseer Array's SECOND lung belongs to the upgrade, which is not built.)
[[nodiscard]] constexpr bool needs_lung(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::Kiln:
    case UnitKind::GunSpire:
    case UnitKind::Antenna:
    case UnitKind::Dower:
    case UnitKind::Stronghold:
    case UnitKind::Jammer:
        return true;
    default:
        return false;
    }
}

/// A kind a CONSTRUCTOR places (`orders::Place`): the nine buildings of its panel, the Factory
/// included. The deployed recycler has a footprint too but is made by a deploy, never placed.
[[nodiscard]] constexpr bool is_placeable(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::Power:
    case UnitKind::Factory:
    case UnitKind::RelayBunker:
    case UnitKind::Armory:
    case UnitKind::ServiceBay:
    case UnitKind::GunTower:
    case UnitKind::TrainingCentre:
    case UnitKind::TechCentre:
    case UnitKind::BomberBay:
    case UnitKind::Kiln:
    case UnitKind::GunSpire:
    case UnitKind::Antenna:
    case UnitKind::Dower:
    case UnitKind::Stronghold:
    case UnitKind::Jammer:
        return true;
    default:
        return false;
    }
}

/// Whether THIS unit is one of the SCALED buildings: a kind that stands on a footprint (since round
/// 19, L2 that is every placeable kind and the deployed recycler too).
[[nodiscard]] constexpr bool is_scaled_building(const Unit& unit) noexcept {
    return has_footprint(unit.kind);
}

/// Whether THIS unit's MODEL is drawn at `kBuildingFootprintScale` times its authored size: a
/// scaled building, and the wheeled RECYCLER -- a vehicle with no footprint, but the same machine
/// the deployed one is (L2). Everything that draws or picks at the larger size asks this.
[[nodiscard]] constexpr bool is_scaled_model(const Unit& unit) noexcept {
    return is_scaled_building(unit) || unit.kind == UnitKind::Recycler;
}

/// The deployed recycler's footprint: 2x2 tiles (his ruling, 2026-10-26: "2x2 tiles -- a building
/// should not be the same size as a tank"), four times that since round 19, L2: 8x8.
inline constexpr FootprintSize kDeployedRecyclerFootprint = scaled_footprint(2, 2);

/// THE TABLE: the size of the footprint a kind stands on, 0x0 for a kind that has none (it covers
/// no tile). The Factory's is the same whoever raised it. `test_footprint.cpp` pins the whole table
/// so an edit is deliberate, never a drift.
[[nodiscard]] constexpr FootprintSize footprint_of(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::DeployedRecycler:
        return kDeployedRecyclerFootprint;
    case UnitKind::Power:
        return kPowerFootprint;
    case UnitKind::Factory:
        return kFactoryFootprint;
    case UnitKind::RelayBunker:
        return kRelayBunkerFootprint;
    case UnitKind::Armory:
        return kArmoryFootprint;
    case UnitKind::ServiceBay:
        return kServiceBayFootprint;
    case UnitKind::GunTower:
        return kGunTowerFootprint;
    case UnitKind::TrainingCentre:
        return kTrainingCentreFootprint;
    case UnitKind::TechCentre:
        return kTechCentreFootprint;
    case UnitKind::BomberBay:
        return kBomberBayFootprint;
    case UnitKind::Kiln:
        return kKilnFootprint;
    case UnitKind::GunSpire:
        return kGunSpireFootprint;
    case UnitKind::Antenna:
        return kAntennaFootprint;
    case UnitKind::Dower:
        return kDowerFootprint;
    case UnitKind::Stronghold:
        return kStrongholdFootprint;
    case UnitKind::Jammer:
        return kJammerFootprint;
    default:
        return FootprintSize{};
    }
}

/// The tiles a building stands on: the `width` x `height` rectangle whose NORTH-WEST (lowest x,
/// lowest y) tile is (`x`, `y`). The building itself stands at the rectangle's centre, which for an
/// even side is the corner its middle tiles share -- a whole-tile position, like a spawn's.
struct Footprint {
    int x{};
    int y{};
    int width{};
    int height{};
    [[nodiscard]] constexpr bool covers(int tile_x, int tile_y) const noexcept {
        return tile_x >= x && tile_x < x + width && tile_y >= y && tile_y < y + height;
    }
    /// The one place that walks "which tiles does this building stand on": true when `ok(tx, ty)`
    /// holds for every tile of the rectangle.
    template <typename Predicate>
    [[nodiscard]] constexpr bool all_tiles(const Predicate& ok) const {
        for (int dy = 0; dy < height; ++dy) {
            for (int dx = 0; dx < width; ++dx) {
                if (!ok(x + dx, y + dy)) {
                    return false;
                }
            }
        }
        return true;
    }
    /// The building's position, in whole tiles: the rectangle's centre.
    [[nodiscard]] constexpr int centre_x() const noexcept { return x + width / 2; }
    [[nodiscard]] constexpr int centre_y() const noexcept { return y + height / 2; }
};

/// The footprint a placed building stands on: its kind's rectangle, with width and height swapped
/// when it was turned a quarter.
[[nodiscard]] constexpr FootprintSize footprint_of(const Unit& unit) noexcept {
    const FootprintSize size = footprint_of(unit.kind);
    return unit.turned ? FootprintSize{size.height, size.width} : size;
}

/// The footprint of `size` that a placement aimed at tile (`tile_x`, `tile_y`) builds: that tile is
/// its north-west corner, moved in from the east and south edges just far enough that the whole
/// rectangle is on the map. Only a tile ON the map is clipped: a deploy aimed off it is refused
/// (`site_ok`) before this is asked, never pulled back onto the map.
[[nodiscard]] constexpr Footprint footprint_at(FootprintSize size, int tile_x,
                                               int tile_y) noexcept {
    const int last_x = kMapTiles - size.width; ///< the last north-west tile, per axis
    const int last_y = kMapTiles - size.height;
    return Footprint{tile_x > last_x ? last_x : tile_x, tile_y > last_y ? last_y : tile_y,
                     size.width, size.height};
}

/// The deploy order's footprint: the deployed recycler's, at the aimed tile.
[[nodiscard]] constexpr Footprint footprint_at(int tile_x, int tile_y) noexcept {
    return footprint_at(kDeployedRecyclerFootprint, tile_x, tile_y);
}

/// The footprint of a building of `size` standing at (`x`, `y`): the rectangle centred there (the
/// inverse of `Footprint::centre_x`/`centre_y`).
[[nodiscard]] constexpr Footprint footprint_around(FootprintSize size, Fixed x, Fixed y) noexcept {
    return Footprint{x.floor_int() - size.width / 2, y.floor_int() - size.height / 2, size.width,
                     size.height};
}

/// The footprint of the placed building `unit`: its kind's rectangle, turned if it was.
[[nodiscard]] constexpr Footprint footprint_around(const Unit& unit) noexcept {
    return footprint_around(footprint_of(unit), unit.x, unit.y);
}

/// The footprint of the building `kind` standing at (`x`, `y`).
[[nodiscard]] constexpr Footprint footprint_around(UnitKind kind, Fixed x, Fixed y) noexcept {
    return footprint_around(footprint_of(kind), x, y);
}

/// THE DRAWN BOX (N5). A building's body -- what blocks a unit, and what stops a bolt -- is the box
/// it is DRAWN as, which is the box the pick ray tests (`game::pick`), and the game reads it from
/// here so the picture, the pick and the sim cannot drift. The box is as far from the building's
/// centre as the pick reaches: `kBoxReachTiles` (the pick radius, three quarters of a tile, times
/// the model scale), or the footprint's own half-extent where that is shorter. So a four-wide
/// building is drawn to its whole footprint, and an eight-wide one is six wide: the outer tile on
/// each side is a RING a unit may drive on, and two eight-wide buildings that touch leave a
/// two-tile corridor between their boxes. It is a BOX; a kind that declares a `SolidMask` (M4, the
/// Gun Spire) is solid on the mask instead (`building_solid_at`), and the box is what a kind
/// with no mask stays.
inline constexpr int kBoxReachTiles = 3;

/// The extent of the box along a footprint side of `side` tiles.
[[nodiscard]] constexpr int drawn_extent(int side) noexcept {
    return side < 2 * kBoxReachTiles ? side : 2 * kBoxReachTiles;
}

/// The tiles the box covers: centred on the footprint, `drawn_extent` along each side (the
/// footprint sides are multiples of four, so the margin is a whole number of tiles).
[[nodiscard]] constexpr Footprint drawn_box(const Footprint& whole) noexcept {
    const int w = drawn_extent(whole.width);
    const int h = drawn_extent(whole.height);
    return Footprint{whole.x + (whole.width - w) / 2, whole.y + (whole.height - h) / 2, w, h};
}

/// The box of the placed building `unit` (turned if it was).
[[nodiscard]] constexpr Footprint drawn_box(const Unit& unit) noexcept {
    return drawn_box(footprint_around(unit));
}

/// World heights are whole units of a 64th of a tile (`world::Tile::height`); a bolt's height and
/// vertical speed are in the same units, in Q16.16.
inline constexpr std::int32_t kHeightUnitsPerTile = 64;
/// A tile is TWO METRES across (`game::kMetresPerTile`, which asserts it equals this), so 32
/// height units are a metre.
inline constexpr std::int32_t kTileMetres = 2;
static_assert(kPostureTileMetres == kTileMetres && kPostureTileRaw == Fixed::kOne,
              "the leash's metres (posture.hpp) are the map's");
/// GRAVITY (G7): 9.81 m/s^2, in raw (Q16.16 tiles) a tick a tick -- 9.81 m/s^2 / (2 m a tile) /
/// (30 ticks a second)^2 * 65536 = 357.17. Not a game constant: the Earth's, in this world's
/// units. (The jump's `kJumpGravity` is a different, chosen number -- 1 height unit a tick^2 is
/// 28 m/s^2, 2.9 g: see volume.hpp, and the G7 report.)
inline constexpr Acceleration kGravity{std::int64_t{981} * Fixed::kOne,
                                       std::int64_t{100}
                                           * kTileMetres* kTicksPerSecond* kTicksPerSecond};
/// GRAVITY IN HEIGHT (G8): the same g, as the vertical speed a falling body gains a tick, in Q16.16
/// height units a tick^2 -- `kGravity` (raw tiles) times `kHeightUnitsPerTile`: 357.17 * 64 =
/// 22858.9, rounded to 22859 (0.3488 height units a tick^2; 9.81 m/s^2 at 32 units a metre and 30
/// ticks a second). The rounding is 4 parts in a million. Not chosen: the Earth's, again.
inline constexpr std::int32_t kGravityHeightRaw = static_cast<std::int32_t>(
    ((kGravity.num * kHeightUnitsPerTile * 2) + kGravity.den) / (2 * kGravity.den));
static_assert(kGravityHeightRaw == 22859, "g in height units moved: restate it");
/// How high above the ground under it a unit's body starts (its hover) and how tall it is, in
/// height units: 0.25 m and 1.8 m (4.5 m for a factory) at 32 units to the metre. A bolt hurts a
/// unit only while it is between the two (`body_top`). G16: what a VOLUME stops is asked of the
/// kind's own drawn height instead (`body_height_of`, below); the bolt's band is still this one for
/// every kind, which is taller than every vehicle drawn but the walker -- reported, not changed.
/// G18: the ride height is where a GROUND unit's span starts; an aircraft's starts at its flight
/// altitude instead (`span_floor_of`, below). The bolt's band does not know that yet: a bolt still
/// hits a bomber between 8 and 65.6, as if it were on the ground -- reported, not changed.
inline constexpr Fixed kRideHeight = Fixed::from_raw(8 * Fixed::kOne);
inline constexpr Fixed kBodyHeight = Fixed::from_raw(576 * Fixed::kOne / 10); ///< 57.6 units
inline constexpr Fixed kFactoryBodyHeight = Fixed::from_raw(144 * Fixed::kOne);

/// A height given in MILLIMETRES, in height units (Q16.16): 32 units to the metre
/// (`kHeightUnitsPerTile` over `kTileMetres`), so a millimetre is 32/1000 of a unit. Truncated to
/// the raw unit, a 1/65536 of a height unit -- far below a millimetre.
[[nodiscard]] constexpr Fixed height_of_mm(std::int64_t mm) noexcept {
    return Fixed::from_raw(
        static_cast<std::int32_t>(mm * (kHeightUnitsPerTile / kTileMetres) * Fixed::kOne / 1000));
}

/// HOW TALL A VEHICLE IS (G16): the height of `kind`'s body, from its ride height (`kRideHeight`,
/// the hover gap under every hull, the same for every kind) to the top of the machine, in height
/// units. A unit with `lift` above the ground occupies [kRideHeight + lift, kRideHeight + lift +
/// body_height_of(kind)); a volume stops it where that span overlaps the volume's (`volume_stops`).
///
/// WHERE EVERY NUMBER COMES FROM: THE DRAWING. Each vehicle's is the top of the machine it is
/// drawn as (`game::shape_extent(kind).up_max`, metres above the hull's base, which the driven
/// hull stands at the ride height), in millimetres, rounded to the nearest one. The elevating
/// barrels and the walker's gun arm are not in the shape and are not counted: a barrel raised
/// high can reach above its kind's height (reported in G16, not modelled). The game layer checks
/// every authored kind against its shape (test_vehicle_height.cpp), so a model redrawn taller than
/// this table fails a test, not a player. G17: the mortar bike's collar and the walker's legs were
/// REDRAWN (the bike 140 mm under the APC, the walker 210 mm over this table's recycler), and these
/// two numbers followed the drawing. THE RECYCLER is not an authored shape: its number is its cab
/// roof, 1.25 m at the tank's scale (`kCabRoof` in `build_recycler`), at `kRecyclerScale` (2):
/// 2.5 m. G17 MEASURED ITS MESH: the mobile recycler is ALSO drawn at `kBuildingModelScale` (4,
/// `is_scaled_model`), so its drawn top was 10.03 m, and the 2.5 m was not its drawing. G26 REDREW
/// it smaller (`game::kRecyclerScale` 2.0 to 1.4: the hatch top is 1.254 m x 1.4 x 4 = 7.022 m) and
/// this number now IS its drawing (test_scene.cpp measures the mesh against it). So the recycler is
/// the tallest mover, and `tallest_body` -- the map's hatch -- is its 7.02 m (was the
/// walker's 2.71).
///
/// G36: the DEPLOYED SCAVENGER's is its drawn 6.2 m (the Factory's hall and stack, which it is
/// drawn as), and it is solid at that height (`volume_of`).
///
/// A kind that NEVER MOVES (every building, the deployed recycler, the deployed
/// turret aside, the Power Lung) never asks the height rule as a mover: it keeps the body it had,
/// `kBodyHeight` (`kFactoryBodyHeight` for the Factory). Its OWN solid is its `volume_of`, not
/// this.
[[nodiscard]] constexpr Fixed body_height_of(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::Tank:
        return height_of_mm(1300); // the turret's roof
    case UnitKind::Turret:
    case UnitKind::DeployedTurret:
        return height_of_mm(1800); // one shape for both
    case UnitKind::HoverTank:
        return height_of_mm(1100); // the dorsal fin
    case UnitKind::MortarBike:
        return height_of_mm(960); // the collar, on its 45 degree tube (0.95962 m; G17, was 1101)
    case UnitKind::RocketTank:
        return height_of_mm(1150);
    case UnitKind::Scavenger:
        return height_of_mm(1786); // the boom (1.7856 m); the alien harvester is drawn otherwise
    case UnitKind::Recycler:
        return height_of_mm(7022); // G26: the drawn hatch top (was 2500, the drawing 10.03 m)
    case UnitKind::Scout:
        return height_of_mm(1300);
    case UnitKind::AssaultTank:
        return height_of_mm(1580);
    case UnitKind::Walker:
        return height_of_mm(2710); // the roof panel over the hips (G17: hips 2.0 m, was 2410)
    case UnitKind::Apc:            // the turret's roof
    case UnitKind::Bomber:         // both 1.1 m, each its own drawn top
        return height_of_mm(1100);
    case UnitKind::MslScout:
        return height_of_mm(1240); // the rack's noses
    case UnitKind::Tug:
        return height_of_mm(1100);
    case UnitKind::Constructor:
        return height_of_mm(1400);
    case UnitKind::ServiceTruck:
        return height_of_mm(1200);
    case UnitKind::ServicePod:
        return height_of_mm(850);
    case UnitKind::DeployedScavenger:
        return height_of_mm(
            6200); // G36: the extractor's drawn top (the stack, 6.2 m); test_scene.cpp
    case UnitKind::Factory:
        return kFactoryBodyHeight;
    default:
        return kBodyHeight;
    }
}

/// THE FLIGHT ALTITUDE (G18). Harri: "the Bomber should fly over pretty much everything. I can't
/// think of anything that could be blocking a bomber." An aircraft is not a tall tank: it CROSSES
/// the terrain rather than driving on it, so what it has is an ALTITUDE, not a taller body.
///
/// WHAT IT IS: how far above THE GROUND UNDER IT an aircraft's body starts, in height units (32 to
/// the metre) -- the same frame every volume's base and top and every unit's ride height are
/// measured in (volume.hpp), so it follows the terrain the way a ground unit's ride height does.
/// ZERO for every kind that is not an aircraft: those drive on the ground, at `kRideHeight`.
///
/// THE ONE AIRCRAFT TODAY IS THE BOMBER: 20 m (640 units). WHAT IT CLEARS AND BY HOW MUCH: the
/// tallest authored thing in the game is the Factory's roof (`volume_of(Factory).top`, 584 units,
/// 18.25 m), and the map's heightless solid ground is given that same top (`kSolidGround`,
/// volume.hpp): 640 - 584 = 56 units, 1.75 m, over both. Every other building's roof is 238.4
/// (7.45 m), 401.6 under it; the Proving Ground's kerb is 40. The static_assert in volume.hpp
/// keeps the altitude above the tallest roof, and test_bomber_flies.cpp prints the whole table.
/// These are the SIM's roofs. The drawn buildings are taller than their roofs (four times their
/// authored models): of the fourteen test_building_scale measures, the tallest, the Antenna, is
/// drawn 18.18 m, under the altitude; the Factory's drawing has not been measured against it.
[[nodiscard]] constexpr Fixed flight_altitude_of(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::Bomber:
        return height_of_mm(20000);
    default:
        return Fixed::zero();
    }
}

/// Whether `kind` is an AIRCRAFT: it has a flight altitude (`flight_altitude_of`).
[[nodiscard]] constexpr bool flies(UnitKind kind) noexcept {
    return flight_altitude_of(kind).raw > 0;
}

/// WHERE A UNIT'S SPAN STARTS (G18), above the ground under it and before any `lift` (a jump): the
/// ride height for every ground kind, the FLIGHT ALTITUDE for an aircraft. This is the whole of
/// what flying changes. The height rule is still the one rule (`volume_stops`): a unit occupies
/// [floor + lift, floor + lift + body) and a volume stops it where that overlaps the volume's
/// span. An aircraft's span simply STARTS at its altitude instead of at the ground -- no second
/// rule, and nothing in the mover names a kind.
[[nodiscard]] constexpr Fixed span_floor_of(UnitKind kind) noexcept {
    return flies(kind) ? flight_altitude_of(kind) : kRideHeight;
}

/// The TALLEST body of any kind that MOVES (`body_height_of`, over the kinds `profile` calls
/// mobile): what a question with no unit in it asks -- "does this volume refuse SOME vehicle on the
/// ground here", the map's hatch (`game::volume_stops_grounded`). Computed from the table, so it
/// follows it. Defined in sim.cpp, beside `profile`.
[[nodiscard]] Fixed tallest_body() noexcept;
/// THE SOLID MASK (M4): a bitmap of IMPASSABLE tiles in the frame of whatever carries it -- one
/// concept, two frames. A BUILDING carries one in its OWN frame (`solid_mask_of`: tile (0, 0) is
/// the mask's north-west corner, whichever way the building is turned), so the shape travels with
/// the building when it is placed, turned or deployed. A WORLD-anchored shape is the same type
/// placed at a world tile (`solid_placed` with `turned` false and the origin a map tile): that is
/// the room author-placed impassable ground will use. (The map file that would carry it is a later
/// slice; today the only world-frame impassable ground is the Crater, `tile_passable`.)
///
/// `bits` is row-major, bit `ly * width + lx`; at most 64 tiles (8 x 8).
struct SolidMask {
    int width{};
    int height{};
    std::uint64_t bits{};

    /// A mask with no tiles declared: its owner keeps the old rule (the drawn box).
    [[nodiscard]] constexpr bool empty() const noexcept { return width <= 0 || height <= 0; }

    /// Whether mask tile (`lx`, `ly`) is solid; false outside the mask.
    [[nodiscard]] constexpr bool solid(int lx, int ly) const noexcept {
        return lx >= 0 && ly >= 0 && lx < width && ly < height
               && ((bits >> static_cast<unsigned>(ly * width + lx)) & 1U) != 0;
    }

    /// Whether WORLD tile (`tx`, `ty`) is solid when the mask stands with its north-west corner on
    /// (`x`, `y`). `turned` is a quarter turn the way the picture turns a building (what faced
    /// south faces east: local (dx, dy) lands on world (dy, -dx)), so the placed rectangle is
    /// `height` wide and `width` tall.
    [[nodiscard]] constexpr bool solid_placed(int x, int y, bool turned, int tx,
                                              int ty) const noexcept {
        const int wx = tx - x;
        const int wy = ty - y;
        return turned ? solid(width - 1 - wy, wx) : solid(wx, wy);
    }
};

/// Rows of a mask, top (north) row first, one bit per tile with bit 0 the west-most:
/// `rows<4>({...})`.
template <std::size_t N>
[[nodiscard]] constexpr SolidMask mask_of_rows(int width, const std::array<unsigned, N>& rows) {
    std::uint64_t bits = 0;
    for (std::size_t ly = 0; ly < N; ++ly) {
        bits |= static_cast<std::uint64_t>(rows.at(ly)) << (ly * static_cast<std::size_t>(width));
    }
    return SolidMask{width, static_cast<int>(N), bits};
}

/// The GUN SPIRE's mask: two PRONGS, the outer columns of its 4 x 4 footprint, standing the whole
/// depth, with a two-tile gap between them that a unit may drive through. AUTHORED, not derived
/// from the model: the model's prongs are blades in the air (2.2 to 3.5 m up) and its ground
/// silhouette is one root disc (3.2 tiles across), so reading the ground shape off the model would
/// give back a block. The footprint is four tiles wide, which holds two prongs and a gap; three
/// prongs with a gap between each would need five. Symmetric under a half turn, so an enemy's
/// model (drawn turned a half turn further) and a player's are one shape.
inline constexpr SolidMask kGunSpireMask = mask_of_rows<4>(4, {0b1001U, 0b1001U, 0b1001U, 0b1001U});

/// THE DEPLOYED RECYCLER'S MASK (G14, "I can still drive through a recycler, and you can still
/// shoot right through a recycler"): the ground plan of the hull it is DRAWN as. It is the wheeled
/// recycler parked square on its site, 4.72 tiles across (x) and 10.4 tiles long (y)
/// (test_scene.cpp, RecyclerScale). Across, it sits in the six middle columns of the 8 x 8
/// footprint. Along, it runs past both ends, so every row is solid. The outer columns carry no
/// hull, so they stay the ring N5 gave every eight-wide building.
///
/// Before G14 the recycler declared no mask, so it was solid on the generic drawn box (6 x 6). The
/// footprint's first and last rows, the plow and the tail, were drawn hull on open ground: a tank
/// drove into either end and a bolt crossing one flew through. The 2.4 m of hull past each end of
/// the footprint still has no body. A mask is never larger than its footprint, and making that
/// overhang solid needs a ruling on the footprint or the drawing (`TheDrawnDeployedHullIsInsideThe
/// SimsVolume` pins that the overhang is the only part left open).
inline constexpr SolidMask kDeployedRecyclerMask
    = mask_of_rows<8>(8, {0x7EU, 0x7EU, 0x7EU, 0x7EU, 0x7EU, 0x7EU, 0x7EU, 0x7EU});

/// THE WHEELED RECYCLER'S BODY (G26, the owner, 2026-11-29: "I can still go right through at least
/// an undeployed recycler" and "you should not be able to shoot through an undeployed recycler").
/// Until G26 a recycler on wheels -- and one COUNTING DOWN to deploy -- was an ordinary vehicle to
/// the sim: a 0.75-tile body gap, a half-tile bolt circle up to 2 m, and nothing at all to the
/// strafe or to a shove's carry. It was drawn 9.4 m across and 20.8 m long.
///
/// Now it is SOLID IN THE GROUND, as its deployed form is, so every path that asks the ground
/// (`WorldGround::factor`: the driven move, the strafe, a shove's carry, a jump's landing, the
/// route planner) and the bolt (`for_each_solid_rect`) are refused by the one shape. The sim keeps
/// no heading for it (only a turn-limited machine has one), and the drawing turns with the way it
/// drives, so the shape is the one that holds the hull at EVERY heading: a DISC, this radius round
/// its centre, solid on every tile it touches (`wheeled_recycler_solid_at`). The radius is half its
/// deployed footprint's side, 4 tiles: the wheeled and the deployed recycler are one machine, and
/// the disc is the circle its square site is drawn round. The hull is drawn to fit inside it (the
/// redraw, `game::kRecyclerScale`; test_scene.cpp pins every vertex on a solid tile at many
/// headings). The disc is round and the hull is long, so beside its flanks a unit stops short of
/// the drawn side (about 2.3 tiles at worst): the body never smaller than the drawing, as the brief
/// rules, at the cost of a gap the sim cannot close without a heading.
inline constexpr int kRecyclerBodyRadiusTiles = kDeployedRecyclerFootprint.width / 2;

/// Whether the WHEELED recycler `unit` (moving, or counting down to deploy) is solid on tile
/// (`tile_x`, `tile_y`): the tile comes inside its body's disc -- the tile's nearest point to the
/// recycler's centre is less than `kRecyclerBodyRadiusTiles` away. So a unit standing on a tile
/// that is NOT solid is at least the radius from the centre, and every drawn point (each within the
/// radius) is on a solid tile.
[[nodiscard]] constexpr bool wheeled_recycler_solid_at(const Unit& unit, int tile_x,
                                                       int tile_y) noexcept {
    const auto gap = [](std::int64_t at, int tile) {
        const std::int64_t lo = static_cast<std::int64_t>(tile) * Fixed::kOne;
        const std::int64_t hi = lo + Fixed::kOne;
        return at < lo ? lo - at : (at > hi ? at - hi : 0);
    };
    const std::int64_t dx = gap(unit.x.raw, tile_x);
    const std::int64_t dy = gap(unit.y.raw, tile_y);
    const std::int64_t radius = static_cast<std::int64_t>(kRecyclerBodyRadiusTiles) * Fixed::kOne;
    return (dx * dx) + (dy * dy) < radius * radius;
}

/// THE EXTRACTOR'S BODY (G36, the owner: "I can drive right through the centre of a deployed
/// scavenger. I shouldn't be able to."). `DeployedScavenger` is not in `has_footprint` and was
/// never given a solid, so the mover never refused it and a bolt flew through it: the second
/// two-form pair after the recycler (G26). It is NOT given a footprint: an extractor SITS ON A
/// BIOMETAL POOL, and a building's footprint (8 x 8 and more) would shut the tiles round the
/// pool that the scavengers coming to it drive over. Its body is a SOLID the size of its DRAWN
/// hull instead, as G26 gave the wheeled recycler: the extractor is drawn as a 1.2 m square
/// (`build_factory`'s `kHullHalfMetres`, 0.6 m a side from its centre, 0.3 tile; test_scene.cpp
/// measures the mesh against this number), so its body is the tiles that square touches --
/// ONE tile for an extractor standing on its pool's middle (the 2 m tile is 0.8 m wider than the
/// drawing, a tile being the finest ground there is), four for one stood on a tile's corner.
inline constexpr std::int32_t kExtractorBodyHalfRaw = 3 * Fixed::kOne / 10;

/// Whether `unit` is an EXTRACTOR'S BODY: a deployed scavenger, or a scavenger COUNTING DOWN to
/// deploy on its pool (`deploy_ticks != 0`, `scavenger_deploy_step`). The counting form is the
/// extractor-to-be, standing still on its pool for `scavenger_deploy_ticks`: before G36 it was no
/// body to anything (`vehicle_in_the_way` skips a unit deploying, and it had no solid). A
/// scavenger on wheels is an ordinary vehicle (a shoved body, not a wall) and is none of this.
[[nodiscard]] constexpr bool extractor_body(const Unit& unit) noexcept {
    return unit.kind == UnitKind::DeployedScavenger
           || (unit.kind == UnitKind::Scavenger && unit.deploy_ticks != 0);
}

/// Whether the extractor body `unit` is solid on tile (`tile_x`, `tile_y`): the tile comes inside
/// the square `kExtractorBodyHalfRaw` round the unit's centre (open at the edges, so a hull that
/// only touches a tile's edge does not take it).
[[nodiscard]] constexpr bool extractor_solid_at(const Unit& unit, int tile_x, int tile_y) noexcept {
    const auto inside = [](std::int64_t at, int tile) {
        const std::int64_t lo = static_cast<std::int64_t>(tile) * Fixed::kOne;
        return at + kExtractorBodyHalfRaw > lo && at - kExtractorBodyHalfRaw < lo + Fixed::kOne;
    };
    return inside(unit.x.raw, tile_x) && inside(unit.y.raw, tile_y);
}

/// A kind with a SOLID BODY IN THE GROUND (G26): every kind on a footprint, the wheeled recycler,
/// and (G36) the deployed scavenger. What the mover (`building_stops_units`) and the bolt
/// (`advance_projectiles`) ask of the ground's solids, so each is the same thing to both in every
/// form. A scavenger COUNTING DOWN is solid too but is not solid BY KIND (the wheeled form is an
/// ordinary vehicle): ask the unit's own, below.
[[nodiscard]] constexpr bool has_solid_body(UnitKind kind) noexcept {
    return has_footprint(kind) || kind == UnitKind::Recycler || kind == UnitKind::DeployedScavenger;
}

/// Whether THIS unit has a solid body now: its kind's, or a scavenger counting down (G36).
[[nodiscard]] constexpr bool has_solid_body(const Unit& unit) noexcept {
    return has_solid_body(unit.kind) || extractor_body(unit);
}

/// The solid mask of `kind`, in the building's own frame; EMPTY for a kind that declares none,
/// which is then as solid as its drawn box (`drawn_box`), exactly as before M4. A declared mask is
/// the size of the kind's footprint (a test pins it).
[[nodiscard]] constexpr SolidMask solid_mask_of(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::GunSpire:
        return kGunSpireMask;
    case UnitKind::DeployedRecycler:
        return kDeployedRecyclerMask;
    default:
        return SolidMask{};
    }
}

/// THE ONE GEOMETRY (M4): whether the placed building `unit` is solid on tile (`tile_x`, `tile_y`).
/// What stops a unit (`building_stops_units`) and what stops a bolt (`for_each_solid_rect`) both
/// read it, so what may pass and what is hit are the same shape. A kind with no mask is solid on
/// its drawn box; one with a mask, on the mask's solid tiles, placed on the footprint and turned
/// with the building. Never outside the footprint. G26: and a WHEELED recycler, which has no
/// footprint, on its body's disc (`wheeled_recycler_solid_at`) -- moving or counting down alike.
/// G36: and an extractor's body (`extractor_body`), on the tiles its drawn hull touches.
[[nodiscard]] constexpr bool building_solid_at(const Unit& unit, int tile_x, int tile_y) noexcept {
    if (unit.kind == UnitKind::Recycler) {
        return wheeled_recycler_solid_at(unit, tile_x, tile_y);
    }
    if (extractor_body(unit)) {
        return extractor_solid_at(unit, tile_x, tile_y);
    }
    const SolidMask mask = solid_mask_of(unit.kind);
    if (mask.empty()) {
        return drawn_box(unit).covers(tile_x, tile_y);
    }
    const Footprint whole = footprint_around(unit);
    return whole.covers(tile_x, tile_y)
           && mask.solid_placed(whole.x, whole.y, unit.turned, tile_x, tile_y);
}

/// The rectangle of tiles `building_solid_at` may answer yes on, for a kind that is solid tile by
/// tile (a mask, or the wheeled recycler's disc): the footprint, or the square round the disc.
[[nodiscard]] constexpr Footprint solid_region(const Unit& unit) noexcept {
    if (unit.kind == UnitKind::Recycler) {
        constexpr int kSide = (2 * kRecyclerBodyRadiusTiles) + 2;
        return Footprint{unit.x.floor_int() - kRecyclerBodyRadiusTiles - 1,
                         unit.y.floor_int() - kRecyclerBodyRadiusTiles - 1, kSide, kSide};
    }
    if (extractor_body(unit)) {
        return Footprint{unit.x.floor_int() - 1, unit.y.floor_int() - 1, 3, 3}; // hull < 1 tile
    }
    return footprint_around(unit);
}

/// Whether the unit's solid shape is ONE box (`drawn_box`): a building that declares no mask. The
/// wheeled recycler and an extractor's body (G36) are tile by tile, like a mask.
[[nodiscard]] constexpr bool solid_is_one_box(const Unit& unit) noexcept {
    return unit.kind != UnitKind::Recycler && !extractor_body(unit)
           && solid_mask_of(unit.kind).empty();
}

/// Calls `visit(Footprint)` for each rectangle that together make up the building's solid shape:
/// the one drawn box for a kind with no mask, else one rectangle per solid tile. The very tiles
/// `building_solid_at` answers for.
template <typename Visitor>
constexpr void for_each_solid_rect(const Unit& unit, const Visitor& visit) {
    if (solid_is_one_box(unit)) {
        visit(drawn_box(unit));
        return;
    }
    const Footprint whole = solid_region(unit);
    for (int ty = whole.y; ty < whole.y + whole.height; ++ty) {
        for (int tx = whole.x; tx < whole.x + whole.width; ++tx) {
            if (building_solid_at(unit, tx, ty)) {
                visit(Footprint{tx, ty, 1, 1});
            }
        }
    }
}

/// The smallest rectangle holding every tile `building_solid_at` makes solid: the drawn box for a
/// kind with no mask, the mask's solid tiles' bounds for one with. What a "distance from the wall"
/// is measured to (`within_recycle_reach`), so it moves with the shape and is not a copy of it.
[[nodiscard]] constexpr Footprint solid_bounds(const Unit& unit) noexcept {
    if (solid_is_one_box(unit)) {
        return drawn_box(unit);
    }
    const Footprint whole = solid_region(unit);
    int x0 = whole.x + whole.width;
    int y0 = whole.y + whole.height;
    int x1 = whole.x - 1;
    int y1 = whole.y - 1;
    for (int ty = whole.y; ty < whole.y + whole.height; ++ty) {
        for (int tx = whole.x; tx < whole.x + whole.width; ++tx) {
            if (building_solid_at(unit, tx, ty)) {
                x0 = tx < x0 ? tx : x0;
                y0 = ty < y0 ? ty : y0;
                x1 = tx > x1 ? tx : x1;
                y1 = ty > y1 ? ty : y1;
            }
        }
    }
    return x1 < x0 ? Footprint{whole.centre_x(), whole.centre_y(), 0, 0}
                   : Footprint{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
}

/// Per-kind constants, exposed so that the tests (and later the balance pass) can assert on
/// them instead of restating them. The weapon's three are the kind's OWN gun's for a kind and,
/// G199, the gun's that is on it for a unit.
struct UnitProfile {
    std::uint16_t hp{};
    Fixed max_speed{};    ///< tiles per tick
    Fixed weapon_range{}; ///< tiles; zero means unarmed
    std::uint16_t damage{};
    std::uint16_t cooldown_ticks{};
    bool mobile{};
    std::uint16_t turn_decidegrees{}; ///< tenths of a degree a tick; zero turns at once
};
[[nodiscard]] UnitProfile profile(UnitKind kind) noexcept;
[[nodiscard]] UnitProfile profile(const Unit& unit) noexcept;

/// 1 = full speed on Flat, 0 = cannot enter. Craters are impassable, ridges are slow.
[[nodiscard]] Fixed terrain_speed_factor(world::Terrain terrain) noexcept;

/// G132: THE UNIT CAP -- the units a side may HAVE, at any moment, either side (his ruling: "up to
/// ten groups of up to ten units"; it is the COUNT that is capped, not the groups: the worked
/// examples carry eleven). It binds what a side opens with (the scenario parser refuses more) and
/// what it makes: a producer at the cap idles (`production_step`) and a `Place` is refused
/// (`order_is_valid`), both asking `at_unit_cap`. One number for both sides; no per-side override.
/// WHAT counts against it is `is_commandable` (spec.hpp, G147): what he can command, no building.
inline constexpr int kMaxSideUnits = 100;

/// THE ONE PREDICATE: a side holding `count` units may make no more.
[[nodiscard]] constexpr bool at_unit_cap(int count) noexcept { return count >= kMaxSideUnits; }

} // namespace protekt::sim

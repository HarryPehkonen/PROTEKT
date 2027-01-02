#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "protekt/sim/objective.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/outcome.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/side_tally.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/steering.hpp"
#include "protekt/sim/step_aside.hpp"
#include "protekt/sim/timings.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/sim/volume.hpp"

namespace protekt::sim {

/// One unit to place at the start of a battle.
struct Spawn {
    UnitKind kind{};
    Side side{};
    int tile_x{}; ///< whole tiles; converted internally
    int tile_y{};
    /// The hit points it starts with; zero (the default) is the kind's full complement, and a
    /// larger number than that is clamped to it. A battle that begins with a wounded unit is the
    /// only way a repair can be told apart from a unit that was never hurt.
    std::uint16_t hp{};
    /// A SERVICE TRUCK's facing at the start (AJ): a direction, in whole numbers and any length
    /// (only the direction counts). Zero in both (the default) is +Y, which is how a hull that has
    /// never moved is drawn. Like `hp`, a fixture: the replay format does not carry it.
    int face_x{};
    int face_y{};
    /// G124: the unit's posture (`posture.hpp`), as the scenario's `stance` resolves for it (its
    /// group's, else its side's if it is armed, else its kind's). None: its KIND's
    /// (`default_posture`, G165). Like `hp`, the replay format does not carry it: a dump re-reads
    /// it from the scenario text it carries.
    std::optional<Posture> posture{};
    /// G125: the group's `leash` (raw), `flee_on` (per cent; none: its kind's, `default_flee_on`),
    /// and whether the GROUP wrote the stance (`Unit::posture_written`). Scenario text, like
    /// `posture`: the replay re-reads them.
    std::int32_t leash_raw{leash_raw_of(kDefaultLeashMetres)};
    std::optional<std::uint8_t> flee_on{};
    bool posture_written{};
    /// G163: the unit's `target`, resolved like `posture` (its group's, else its side's).
    TargetChoice target_choice{};
    /// G199: the gun on it (`Unit::weapon`); none is the kind's own, and so is one its hull may not
    /// carry (the parser refuses that by name).
    WeaponId weapon{};
};

/// A battle is a seed plus its starting units. Everything else is derived.
struct Scenario {
    std::uint64_t seed{};
    std::vector<Spawn> spawns{};
    /// The litter the battle OPENS with (C0), placed by whoever built the scenario -- `skirmish`
    /// lays a field near each base. Empty for a battle assembled by hand, so a rig starts on clean
    /// ground exactly as it did before there was a field at all.
    std::vector<Scrap> scrap{};
    /// G109: NEUTRAL PILES at map tiles (`[[scrap]]`), laid by `Sim::create` AFTER the litter above
    /// has settled, each by the wreck's rule and then settled where a hauler can reach it from the
    /// pile's own tile. No side. Empty (every battle there ever was) lays nothing.
    std::vector<ScrapPile> piles{};
    /// The biometal pools the map has: fixed places, laid by whoever built the scenario (`skirmish`
    /// lays them from the seed). Empty for a battle assembled by hand, which then has nowhere for a
    /// scavenger to deploy. Scenario data, never hashed.
    std::vector<Pool> pools{};
    /// The WORLD-ANCHORED VOLUMES the map has (M5): walls, lips, bridges, ramps' raised sections --
    /// terrain a unit may or may not pass AT ITS HEIGHT (`volume_stops`), and a bolt is stopped by
    /// the same shape. Empty for every battle assembled by hand and for `skirmish`, so those play
    /// exactly as before. Scenario data, never hashed.
    std::vector<PlacedVolume> volumes{};
    /// How much each side's scrap store CAN hold before any scavenger has deployed
    /// (`kStoreStartCapacity`): the ceiling, not the contents (that is `start_ore`).
    std::uint16_t store_capacity{kStoreStartCapacity};
    /// What the PLAYER's bank holds at tick 0. Zero unless a scenario file says `bank` (G108); a
    /// rig that tests a press against the bank sets it, so it need not farm scrap first. Never
    /// above `store_capacity`: the store clamps the bank to that each tick.
    std::uint16_t start_ore{0};
    /// G108: the same for the ENEMY (alien) side's bank.
    std::uint16_t start_ore_enemy{0};
    /// The conditions the war is decided by (OBJ), in the order they are asked. Defaulted to the
    /// built-in rule so that a battle assembled by hand is the war the game ships with, and a
    /// mission is a battle that names its own.
    std::vector<Objective> objectives = built_in_objectives();
    /// The two base centres `skirmish` chose -- the tile each side's groups are laid round, as a
    /// map's `[[spawn]]` names them -- so a map written from a seed (`protekt-map gen`) can name
    /// the very bases the seed's own game plays. Zero for a battle assembled by hand. Never hashed.
    std::array<std::array<int, 2>, 2> bases{}; ///< [0] the player's (x, y), [1] the enemy's
    /// G99: the SPAWN (an index into `spawns`, hence a unit's place in the table) each side's file
    /// marked `player = true`, or -1 for none. [0] the player's, [1] the enemy's. Never hashed.
    std::array<int, 2> seats{-1, -1};
    /// G124: the posture a unit a PRODUCER makes during the battle takes: its side's `stance`
    /// ([0] the player's, [1] the enemy's). None unless the file said one: each kind's
    /// own (`posture_under_side`). Never hashed.
    std::array<std::optional<Posture>, 2> postures{};
    /// G163: the same for its `target`.
    std::array<TargetChoice, 2> target_choices{};
    /// G86: THE KNOWLEDGE MODEL (`sight.hpp`), `[fog] enabled`. False (the default) is the sim as
    /// it was: no side's knowledge is kept and `observe` marks nothing. It changes no unit, order
    /// or hash either way -- only what `Sim::sighting` and `observe` report -- so it is not
    /// replayed.
    bool sight{false};
};

/// The channel every commander writes into: the human's input layer, the scripted opponent, an AI,
/// and a replay being replayed. Orders are stamped with the tick they take effect on.
///
/// The sim CANNOT tell who issued an order, so it does not filter by side: it accepts any order
/// that is valid in itself (a living unit; for Attack, a living hostile target) whatever side that
/// unit is on. A commander is responsible for ordering only the units it owns.
class OrderSink {
public:
    virtual ~OrderSink() = default;
    virtual void enqueue(const Order& order) = 0;

protected:
    // Copying or moving through the interface would slice the derived commander or sim, so only
    // the derived classes may copy and move it.
    OrderSink() = default;
    OrderSink(const OrderSink&) = default;
    OrderSink& operator=(const OrderSink&) = default;
    OrderSink(OrderSink&&) = default;
    OrderSink& operator=(OrderSink&&) = default;
};

/// True when the TERRAIN lets a unit stand on the tile: inside the map and not a crater. The
/// ground's half of the question the mover asks, answered for a caller that is not the mover; a
/// building's footprint is the other half (`building_blocks`), and it is never folded in here.
[[nodiscard]] bool tile_passable(std::uint64_t seed, int tile_x, int tile_y) noexcept;

/// G124: WHETHER A POSTURE MOVES THIS UNIT -- the one answer the sim's posture step and a
/// commander standing aside for it both ask. True when the row moves (`Approach`, woken by
/// `Always` or `Radar`) and the kind can drive AND fight: a side's `stance` reaches its guns and
/// leaves its scavengers, recyclers and trucks at their work (since G166 a scavenger or truck told
/// so itself goes after its work, and since G167 stands by an armed friend on `defend`). `Stand` is
/// never.
[[nodiscard]] bool posture_governs(UnitKind kind, Posture posture) noexcept;

/// G125: the posture a unit ACTS on now: its own (`Unit::posture`), except THE POSTED SCAVENGER --
/// one sent to a biometal pool whose posture nobody WROTE for it acts as `withdraw` by default.
/// Public since G126 so the stance menu and the HUD readout name what the unit really does, and
/// not the field: a menu that says STAND over a scavenger that will run is a menu that lies.
[[nodiscard]] Posture acting_posture(const Unit& unit) noexcept;

/// G126: THE ONE POSTURE SETTER. The scenario's `stance` (at spawn, and for what a producer makes)
/// and the stance menu's `orders::SetPosture` both go through it, so the two paths cannot set a
/// posture differently. The unit takes `posture` WHERE IT STANDS: its old posture's return-leg
/// state is dropped (never `provoked`, which is for the battle), an errand of the old posture's own
/// (a walk to a sighting, the return leg, a flight) is halted, the leg is free -- so a unit an
/// order took for good (`PostureLeg::Ordered`) answers to a posture again once its order is done --
/// and a posture with a post (`posture_has_post`) is posted here. `written` is whether it was said
/// for THIS unit (its group's stance, or his menu), which is what turns a posted scavenger's
/// `withdraw` default off. For a fresh unit it is exactly what the spawn path always did.
///
/// G187: A TURRET HAS NO STANCE (Harri: "default to "stand" when built"). Plain or deployed, it is
/// on `Stand` whatever `posture` says, so no side, group, save or order can send one looking for
/// the enemy; it shoots what comes into its reach. What it was asked is kept for the trace
/// (`Unit::posture_ignored`).
void take_posture(Unit& unit, Posture posture, bool written) noexcept;

/// G126: THE ONE `flee_on` SETTER, for the file's `flee_on` and the menu's `orders::SetFleeOn`:
/// a whole per cent, clamped to `kMinFleeOn..kMaxFleeOn`.
void take_flee_on(Unit& unit, int per_cent) noexcept;

/// THE ROLL, readable (G7): the velocity (raw units per tick) a unit nobody drives gains in its
/// FIRST tick at rest at (`x`, `y`) on the seed's ground -- gravity past friction, which is its
/// acceleration from rest in raw a tick^2 (`slide_tick`). Zero wherever friction holds (25.6 a tile
/// and gentler), for every unit alike: gravity pulls every mass the same, so it takes no step.
[[nodiscard]] Step slide_at(std::uint64_t seed, Fixed x, Fixed y) noexcept;

/// THE PRESS, readable: the whole force (raw units per tick) the slope puts on a unit of full step
/// `thrust` at (`x`, `y`) on the seed's ground (`press_of`): the same fraction of every unit's own
/// step on this tile's terrain. What a DRIVEN unit feels of it is its component along its heading
/// and what is past its grip across it (`driven_press`).
[[nodiscard]] Step press_at(std::uint64_t seed, Fixed x, Fixed y,
                            std::int64_t thrust = kTankSpeedRaw) noexcept;

/// True when a living building of either side stands on the tile (its `Footprint` covers it): the
/// ground is OCCUPIED. THE one answer to "may something be placed here": every spawn, every
/// placement and the deploy site's own check ask it, so nothing is placed inside any building --
/// a drivable platform (`has_drivable_footprint`) included.
[[nodiscard]] bool building_blocks(std::span<const Unit> units, int tile_x, int tile_y) noexcept;

/// True when a building on the tile stops UNITS driving over it: the tile is SOLID in a building's
/// own shape (`building_solid_at`, M4: the kind's `SolidMask` where it declares one -- the Gun
/// Spire's prongs, with a gap to drive through -- else its DRAWN BOX, `drawn_box`, N5; never the
/// whole footprint, whose outer ring a unit may drive on), less a
/// standing building whose footprint is a drivable platform (N1: the Service Bay, the Dower). The
/// mover and the route planner ask THIS; a platform under construction is solid like any site.
///
/// M5: asked AT A HEIGHT. `lift` is how far above the ground the asking unit's body is raised
/// (`Unit::lift`); the building's volume (`volume_of`) stops it only if their heights overlap
/// (`volume_stops`). The default, zero, is the unit on the ground: the answer every caller had
/// before there was a jump. G16: and OF A HEIGHT, `body` (`body_height_of` the asker's kind; the
/// mover always passes its own). The default is the tallest vehicle's (`tallest_body`): with no
/// unit named, the question is whether the building refuses SOME vehicle there. Every building's
/// volume stands on the ground, so for a grounded unit the answer is the same at any body height.
/// G18: and FROM A FLOOR, `floor` (`span_floor_of` the asker's kind): the ride height by default,
/// an aircraft's flight altitude for an aircraft -- which is above every roof, so no building
/// stops one.
///
/// G26: and OF WHOM, `asker` (the unit asking; none by default). The WHEELED recycler is a solid
/// too now (`has_solid_body`), and it MOVES, so two things follow that no building ever needed:
///   * a recycler is not stopped by ITS OWN body (`Asker::id`);
///   * a unit that finds itself INSIDE a wheeled recycler's body (a scenario stood it there, or the
///     recycler's own drive brought its body over it -- `vehicle_in_the_way` meets a vehicle at
///     the disc's edge, but a tile corner reaches past it) is not held there: it may enter any tile
///     of that body whose centre is no nearer the recycler's centre than its own tile's is -- out,
///     never further in.
/// G164: and a unit WALKING OUT (`leaving`) of a body it is inside of, whatever its kind, is not
/// stopped by that body at all: its own tile is one of the body's, and a step is a fraction of a
/// tile. Only the walk out itself asks so (`walk_out`, sim.cpp), and it heads for the nearest way.
struct Asker {
    bool named{};
    UnitId id{};
    Fixed x{};
    Fixed y{};
    bool leaving{};
};
/// The unit whose body refuses it: the first (by id) that `building_stops_units` is true for, or
/// null.
[[nodiscard]] const Unit* building_blocker(std::span<const Unit> units, int tile_x, int tile_y,
                                           Fixed lift, Fixed body, Fixed floor,
                                           Asker asker) noexcept;
[[nodiscard]] bool building_stops_units(std::span<const Unit> units, int tile_x, int tile_y,
                                        Fixed lift = Fixed::zero(), Fixed body = tallest_body(),
                                        Fixed floor = kRideHeight, Asker asker = {}) noexcept;

/// The living Constructor of `site`'s own side that is within `kBuildReachTiles` of its footprint
/// (the nearest point of the rectangle), lowest id first; null when there is none. THE one answer
/// to "is this site being built": the sim counts the build down while it is non-null, and the
/// scene draws the beam from the Constructor it names -- the drawing reads the sim's rule and
/// never keeps one of its own.
[[nodiscard]] const Unit* site_builder(std::span<const Unit> units, const Unit& site) noexcept;

/// G156: whether `builder` is a Constructor BUSY BUILDING: it was sent to a site of its side
/// (`Stance::Build`, `Unit::target`) that is still under construction -- on its way there or at it
/// -- or, sent nowhere, it is working one in reach. False from the tick that building is finished,
/// or cancelled. THE one answer to "may this Constructor be told to start another": the `Place`
/// gate refuses on it and the CONSTRUCT panel says so on it. One builder's question, never its
/// side's: another Constructor is asked for itself.
[[nodiscard]] bool builder_busy(std::span<const Unit> units, const Unit& builder) noexcept;

/// The Power Lung built into `host` (N3), living or dead; null when `host` needs none, or the Lung
/// has not been built yet (a site still rising).
[[nodiscard]] const Unit* lung_of(std::span<const Unit> units, const Unit& host) noexcept;

/// Whether `structure` is DISABLED (N3): it needs a Lung and its OWN Lung is dead. Nothing else
/// is asked -- no grid, no tether, nothing connected to it can keep it running (his rule: "no
/// matter what is connected to it"). The structure itself is untouched: still standing, still
/// owned, still repairable. A site still rising has no Lung yet and is not disabled.
[[nodiscard]] bool structure_disabled(std::span<const Unit> units, const Unit& structure) noexcept;

/// SETTLES WRECKAGE (see sim.cpp): moves each of `scraps[first..]` onto a tile a hauler can stand
/// on and, when `home_x >= 0`, onto one a hauler could DRIVE to from the wreck's tile (`home_x/y`)
/// -- a bounded flood fill, so a piece is never left on a tile ringed by craters. `home_x < 0` is a
/// scenario's own pile: placed on standable ground, with no connectivity check.
void settle_litter(std::vector<Scrap>& scraps, std::size_t first, std::uint64_t seed,
                   std::span<const Unit> units, int home_x, int home_y) noexcept;

/// Where a relocating unit (`scoots`) goes after a shot at `target` fired on `tick`.
struct ScootSpot {
    Fixed x{};
    Fixed y{};
};

/// THE SPOT a mortar bike scoots to: a point on the circle round `target` that is `kScootMarginRaw`
/// inside the weapon's range, one or two sectors (`kScootSectorSteps`) round from where the bike
/// stands. Which of the four hops is the first tried comes from a hash of (seed, the bike's id,
/// `tick`) -- no runtime randomness, so the same battle scoots the same way and two bikes do not
/// choose alike. A hop onto ground nobody can stand on is skipped for the next; empty only when
/// all four are, and then the bike stays. Not kept off another unit's tile: two bikes of one side
/// that pick one spot step aside for each other (G13; they used to shove each other apart), as
/// every pair of friends does.
[[nodiscard]] std::optional<ScootSpot> scoot_spot(std::uint64_t seed, std::span<const Unit> units,
                                                  const Unit& bike, const Unit& target,
                                                  Tick tick) noexcept;

/// THE SPOT an attacker with no line goes to: the tile centre nearest the unit, within
/// `kFiringSpotReachTiles` of it, that can be stood on, is inside the weapon's range of `target`
/// and from which `has_line_from` holds. Nearest by squared distance from where the unit stands;
/// a tie goes to the lowest row and then the lowest column. Integer only and a pure function of the
/// state, so the same battle chooses the same spot. Empty when the unit has no such tile within
/// reach (it then stays), and for a kind that cannot move.
[[nodiscard]] std::optional<ScootSpot> firing_spot(std::uint64_t seed, std::span<const Unit> units,
                                                   const Unit& shooter,
                                                   const Unit& target) noexcept;

/// G84: whether `unit` can get to tile (`tile_x`, `tile_y`) and be held there. The route is the
/// planner's own (`plan_route`, unbounded, over this unit's ground: its body height, the slopes,
/// the buildings in `units` and the map's `volumes`) -- the one a unit follows when ordered there.
enum class HoldGround : std::uint8_t {
    Ok,      ///< a route exists and the tile can be stood on and held
    NoStand, ///< the tile is a slope no unit holds, a building's tile, or the unit cannot move
    NoRoute, ///< the planner searched every tile the unit can reach: none leads to the tile
};
[[nodiscard]] HoldGround hold_ground(std::uint64_t seed, std::span<const Unit> units,
                                     std::span<const PlacedVolume> volumes, const Unit& unit,
                                     int tile_x, int tile_y);

/// G151: whether a unit of `kind` that got to tile (`from_x`, `from_y`) could stand and be held on
/// tile (`tile_x`, `tile_y`) near it instead: the planner's own route from the one to the other
/// (`plan_route`, no more than `kDetourBudgetBuilding` tiles: it is asked of neighbours).
[[nodiscard]] bool seat_reached(std::uint64_t seed, std::span<const Unit> units,
                                std::span<const PlacedVolume> volumes, UnitKind kind, int from_x,
                                int from_y, int tile_x, int tile_y);

/// Whether a deploy aimed at tile (`tile_x`, `tile_y`) has somewhere to stand: the tile is on the
/// map, and every tile of `footprint_at(tile_x, tile_y)` is ground a unit may enter
/// (`tile_passable`) and inside no other building's footprint (`building_blocks`). Asked when the
/// order is enqueued, when it is applied, and on every tick of its countdown.
[[nodiscard]] bool deploy_site_ok(std::uint64_t seed, std::span<const Unit> units, int tile_x,
                                  int tile_y) noexcept;

/// The same rules for a footprint of any `size` (a rectangle: width and height are separate):
/// the aimed tile is on the map, and every tile of `footprint_at(size, tile_x, tile_y)` is
/// standable. `deploy_site_ok` is this with the deployed recycler's size.
[[nodiscard]] bool site_ok(std::uint64_t seed, std::span<const Unit> units, FootprintSize size,
                           int tile_x, int tile_y) noexcept;

/// Whether a Constructor may place a building of `kind`, `turned` or not, with its footprint's
/// north-west tile at (`tile_x`, `tile_y`): the kind is placeable (`is_placeable`), `turned` swaps
/// the footprint's width and height, and the site is `site_ok` for that rectangle -- on the map, on
/// ground a unit may enter, inside no other building's footprint -- with no living unit standing
/// on any of its tiles. The ONE answer: the sim asks it when the order is enqueued and applied, and
/// the game's preview draws from it, so green means SPACE will place.
[[nodiscard]] bool place_ok(std::uint64_t seed, std::span<const Unit> units, UnitKind kind,
                            bool turned, int tile_x, int tile_y) noexcept;

/// The simulation. Deterministic by construction: no floating point, no unseeded randomness,
/// no time, no iteration over unordered storage.
///
/// A tick runs in THIS order (fixed, because the outcome depends on it):
///   1. every order enqueued since the last step is applied in the order it was enqueued;
///      an order naming a unit that does not exist, is dead, or belongs to the other side is
///      dropped without effect;
///   2. units act in ascending unit-id order: an idle scavenger takes the nearest scrap inside
///      its radar, once a `kScavengeIntervalTicks`, and the bank is credited in the same tick --
///      it neither walks to the scrap nor carries it anywhere (C2; any order outranks it); a
///      recycler under a Deploy order whose site has stopped being usable (`deploy_site_ok`) drops
///      the order and stands, an idle recycler, and one that is standing at its site counts one
///      tick and, on the `kDeployTicks`th, becomes a `DeployedRecycler` where the site's centre is
///      -- same id, same hit points -- and does not move; a turret under a Deploy or Defend order
///      drives to its spot (or to within weapon range of its enemy) and on the
///      `kTurretDeployTicks`th tick there becomes a `DeployedTurret`, and a deployed turret told to
///      leave (an Undeploy, or any order that goes somewhere) counts `kTurretUndeployTicks` and
///      becomes a plain `Turret` again -- the one kind that changes both ways
///      (`turret_deploy_step`); then a mobile unit with a MoveTo/GuardAt/Patrol/Deploy stance
///      steers towards its goal, then every unit's position moves by its velocity; map bounds
///      clamp, and a unit may not enter an impassable tile -- a crater or a building's footprint;
///   2b. every SITE still being built (`Unit::build_left`) with a friendly Constructor within reach
///      has one tick less to build (K2); it stands on the tick the count reaches zero;
///   3. every projectile already in the air advances, in spawn order; one that reaches a living
///      hostile lands its damage there (see advance_projectiles), so a unit killed here does not
///      fire this tick;
///   4. units fire in ascending unit-id order: a unit under an Attack order fires at its named
///      target while that target is alive and in range -- an explicit order outranks
///      auto-engagement -- and otherwise at the nearest hostile in range (distance is
///      squared fixed-point; ties go to the lowest id), or the nearest ARMED or UNARMED one first
///      when its `Unit::target_choice` says so (G163). A target the gun has no line to (see
///      `has_line`) is not a target: a gun does not shoot a hill, costs no bolt and is not
///      reported as having fired -- except the one the trigger named, which is the player's call.
///      Firing spawns a projectile aimed at the
///      target's position NOW plus the gun's learned aim estimate (see `launch`); the damage
///      arrives when the projectile does. Damage is exact:
///      there is no spread, so the sim needs no RNG;
///   4a. THE KICK (A3): every shot this tick made -- the orders' in step 1 and the guns' in step 4,
///      in the order they were made -- kicks its shooter by its weapon's class (`kick_step`): a
///      HEAVY weapon's hull is carried `KickSpec::hull_back` straight back from the line it fired
///      along, where a shove could carry it, and a LIGHT weapon's is not touched at all;
///   5. every living unit within `kRepairRadiusTiles` of a standing friendly SERVICE BAY mends 1 hp
///      on the global repair beat (`tick % kRepairTickInterval`), after the shooting, so repair
///      never undoes a kill. A factory mends nothing (G155);
///   5b. every friendly SERVICE TRUCK mends the hurt units within `kServiceRepairRadiusTiles`, each
///      by `max_hp / kServiceRepairTicks` a tick at the truck's own spot, falling linearly in the
///      squared distance to half that at the radius, the trucks adding (`service_repair_step`);
///      then each truck takes its facing, the axis of its cone: the way it drove, or, standing,
///      one step of a turn toward its patient (G195, `aim_truck`);
///      A standing SERVICE BAY or DOWER mends, at the truck's own full rate, every hurt unit of its
///      own side whose centre is inside its footprint -- a platform units drive onto (N1). The
///      bay's beat (5) is beside this, so a unit ON a bay has both;
///   6. every unit this tick's damage killed leaves its wreckage on the ground (C1): scrap pieces
///      around the tile it stood on, in ascending victim id, so the litter is a function of the
///      battle and not of the order the bolts happened to fly in;
///   6b. THE STORE (POOLS): each side's bank is clamped to its capacity (`capacity`: the scenario's
///      store plus 20 per living deployed scavenger), so a deployed scavenger killed this tick has
///      already taken its 20 and the scrap above the new capacity; then each side holding a
///      deployed scavenger extracts ONE unit on the `kPoolFastIntervalTicks` beat, however many
///      pools it holds, into whatever room is left. (In step 2 a scavenger under a `Deploy` order
///      drives to its pool, counts `scavenger_deploy_ticks` and becomes a `DeployedScavenger`; a
///      full store stops its collecting of litter.)
///   7. every PRODUCER's build queue runs, in ascending id (BUILD-QUEUE): the front entry waits for
///      its scrap -- the one `ore` bank, paused and never cancelled while it is short -- pays its
///      whole cost on the tick it starts, counts its build time down, and on the last tick its
///      unit appears beside the producer, never inside a building's footprint;
///   8. the tick counter advances.
/// THE DETOUR METER (G24): what every bounded plan round a friend (`climb_detour_tiers` over
/// `kDetourTiers`) came to. `found_at[i]` counts the ways round found at tier i -- a nonzero
/// `found_at[1]` is a way the old single budget gave up on -- `no_way` the climbs that found NO way
/// (`NoRoute`: no bigger budget would help, so none was tried), and `over_budget` the climbs still
/// out of budget at the top tier (the bound held: the unit drives on its unbounded plan instead).
struct DetourTally {
    std::array<std::uint32_t, kDetourTiers.size()> found_at{};
    std::uint32_t no_way{};
    std::uint32_t over_budget{};
    /// G62: what the climbs COST -- the searches they ran and the tiles those closed. Output, as
    /// the rest of the meter is: a climb that finds its way at the top tier has paid for every
    /// search of the tier below it, and this is the number that says how much that was.
    std::uint64_t searches{};
    std::uint64_t expanded{};
};

struct BuildNote;
struct DeployNote;

/// The planner's cost meters, carried through a step: output, never state.
struct PlanMeter {
    std::uint32_t plans{}; ///< A* plans run (`Sim::route_plans`)
    DetourTally detours{};
    /// The sim's tick, for the one thing a plan reads it for: when a shun lapses (G32).
    std::uint32_t tick{};
    /// Where the mover writes the steps it refuses (G30, `Sim::trace`). Null unless the unit being
    /// moved is being traced: the mover then pays a pointer test on a refusal, and nothing else.
    StepRefusals* refusals{nullptr};
    /// G142: where a builder that gives up says so (`Sim::build_notes`). Null: nobody listens.
    const std::function<void(const BuildNote&)>* build_notes{nullptr};
    /// G144: where a turret whose drive to its deploy spot failed says so (`Sim::deploy_notes`).
    const std::function<void(const DeployNote&)>* deploy_notes{nullptr};
};

/// ONE TRACED UNIT, ONE TICK (G30): what `Sim::trace` hands its sink after the tick has run. Plain
/// data, output and never state -- the unit as it ended the tick, where it moved to, every step the
/// mover refused with its tile and reason, and what the planner thought of the way to the
/// waypoint the unit was driving at.
struct UnitTick {
    std::uint32_t tick{};   ///< the tick this record is the result of (`Sim::tick()` before it ran)
    Unit unit{};            ///< as the tick left it
    std::int32_t moved_x{}; ///< raw (1/65536 tile) the tick carried it, all causes
    std::int32_t moved_y{};
    bool replanned{false}; ///< the route was planned afresh this tick
    bool had_start{false}; ///< `moved_*` is measured from a start this trace saw
    /// THE PLANNER'S VIEW of the leg the unit is on: -1 no route being followed, 0 the straight
    /// leg from the unit's tile to the waypoint `route.next` names is SHUT (`route_leg_open`:
    /// what makes `update_route` re-plan), 1 open.
    std::int8_t leg{-1};
    bool mover_asked{false}; ///< the mover was given a velocity to carry out this tick
    StepRefusals refusals{};
};
using TraceSink = std::function<void(const UnitTick&)>;

/// G133: WHAT A SCAVENGER SAYS ABOUT A PILE IT CANNOT TAKE. Two kinds, each told once: `Waiting`,
/// the tick its trip reaches `kScavengeTryBeats` without a pickup (what the sim measures about why
/// not), and `Took`, the tick it takes the piece by emergency reach. Distances are in TENTHS of a
/// tile, integers. An observer's: never hashed, never replayed, nothing reads it back.
struct ScavengeNote {
    enum class Kind : std::uint8_t { Waiting, Took };
    Kind kind{Kind::Waiting};
    std::uint32_t tick{};
    UnitId unit{};
    std::uint8_t pile_x{};
    std::uint8_t pile_y{};
    std::uint16_t tenths{};         ///< the unit's own distance to the piece
    bool pile_standable{true};      ///< the pile's tile is ground a unit may stand on
    UnitId holder{};                ///< another unit standing on the pile's tile (invalid: none)
    bool route_failed{false};       ///< the planner has said it found no route to the pile's tile
    bool in_emergency_reach{false}; ///< inside `kScavengeEmergencyRadiusRaw`
};
using ScavengeSink = std::function<void(const ScavengeNote&)>;

/// G137: WHAT A DEPLOY SAYS WHEN IT IS REFUSED. A deployer (a turret, a recycler) may not stand on
/// ground another unit's footprint -- or another deployer's site, counting -- already covers
/// (`claimed_ground`). `Moved`: a turret found its spot taken and went on to the nearest free one
/// (`tile_x`/`tile_y`, new). `NoRoom`: nothing free within `kDeployReachTiles` (or, for a recycler,
/// its site is taken): the order ends, the unit stands idle. `blocker` is the unit whose footprint
/// is in the way (invalid when the ground itself is the reason). Told ONCE per refusal, the tick
/// it happens. An observer's: never hashed, never replayed, nothing reads it back.
///
/// G144 adds the drive's own endings. `Retry`: the drive had failed (`why`), the turret waited
/// `kDeployRetryTicks` and is planning again, for the `tries`th time in a row. `GaveUp`: all
/// `kDeployRetries` are spent and the drive failed again. `GroundGone`: the spot is no longer (or
/// never was) ground a turret can stand on -- a building over it (`blocker`), a tile no unit
/// enters, or a slope that throws a unit off (`steep`). The last two end the order. In all three
/// `blocked_*` is the SPOT and `at_*` the tile the turret is on.
///
/// G164: `Waits`: a scavenger at its pool, or a recycler at its site, whose ground `blocker` stands
/// on. The order is kept, and it deploys when the ground is clear. Told once a BEAT for as long as
/// it lasts, not once. `blocked_*` is the pool's tile (a site's middle one).
struct DeployNote {
    enum class Kind : std::uint8_t { Moved, NoRoom, Retry, GaveUp, GroundGone, Waits };
    Kind kind{Kind::Moved};
    std::uint32_t tick{};
    UnitId unit{};
    UnitId blocker{};
    std::uint16_t blocked_x{}; ///< the tile (or, for a site, its north-west tile) that was taken
    std::uint16_t blocked_y{};
    std::uint16_t new_x{}; ///< `Moved`: the free tile it goes to instead
    std::uint16_t new_y{};
    std::uint16_t at_x{};
    std::uint16_t at_y{};
    RouteFailure why{RouteFailure::None};
    std::uint8_t tries{};
    bool steep{false};
};
using DeploySink = std::function<void(const DeployNote&)>;

/// G142: A BUILDER THAT GAVE UP. A Constructor on a build order could not reach its site: its
/// route was planned again `replans` times and it came no nearer for `no_progress` ticks, so the
/// order ended (`RouteFailure::NoRoute`). The site STANDS -- it is the player's to cancel. `site`
/// is the site's centre tile, `blocked` the last tile the mover refused it (`blocked_known` false:
/// none was refused). Told ONCE, the tick it happens. An observer's: never hashed, never replayed.
struct BuildNote {
    std::uint32_t tick{};
    UnitId unit{};
    UnitId site{};
    std::uint16_t site_x{};
    std::uint16_t site_y{};
    bool blocked_known{false};
    std::uint16_t blocked_x{};
    std::uint16_t blocked_y{};
    std::uint16_t replans{};
    std::uint16_t no_progress{};
};
using BuildSink = std::function<void(const BuildNote&)>;

/// G187: A TURRET THAT WAS ASKED TO TAKE A STANCE, and stands (`take_posture`): `asked` is what its
/// group's `stance` said (`group`), or its side's. Told ONCE a turret, at the end of the first tick
/// it is on the board with a sink set. An observer's: never hashed, never replayed.
struct StanceNote {
    std::uint32_t tick{};
    UnitId unit{};
    Posture asked{};
    bool group{false};
};
using StanceSink = std::function<void(const StanceNote&)>;

/// G195: A STANDING TRUCK BEGAN TO TURN TO A PATIENT, and it is not the one it last turned to. Told
/// once per change of patient, the tick the turn begins. An observer's: never hashed, never
/// replayed.
struct RepairNote {
    std::uint32_t tick{};
    UnitId truck{};
    UnitId patient{};
    UnitKind patient_kind{};
};
using RepairSink = std::function<void(const RepairNote&)>;

class Sim final : public OrderSink {
public:
    [[nodiscard]] static Sim create(const Scenario& scenario);

    void enqueue(const Order& order) override;
    /// `timings`, when given, is filled with where this step's time went (N7); the state the step
    /// computes is identical with or without it.
    void step(StepTimings* timings = nullptr);

    [[nodiscard]] std::uint32_t tick() const noexcept;
    /// The seed the ground comes from.
    [[nodiscard]] std::uint64_t seed() const noexcept;
    [[nodiscard]] const std::vector<Unit>& units() const noexcept;
    [[nodiscard]] const Unit* find(UnitId id) const noexcept;

    /// The shots in the air, in the order they were fired.
    [[nodiscard]] const std::vector<Projectile>& projectiles() const noexcept;

    /// The wreckage on the ground, in the order it was made (C1). Litter, not an actor: a scavenger
    /// walks to it and carries it home (C2), and its own state is hashed with the rest.
    [[nodiscard]] const std::vector<Scrap>& scraps() const noexcept;

    /// How many loads a side has delivered to its own factory (C3). The war's ledger: the only
    /// currency, spent by a producer's queue. A count, so repair stays free.
    [[nodiscard]] std::uint16_t ore(Side side) const noexcept;
    /// How many pieces of biometal a side's store has TAKEN IN over the battle: litter a scavenger
    /// picked up and the pool extraction a deployed scavenger banks. A tally for the statistics
    /// screen -- output, not state: never spent, never hashed, and nothing in the sim reads it. A
    /// recycle's refund and a cancelled build's refund are not collecting and are not counted.
    [[nodiscard]] std::uint32_t collected(Side side) const noexcept;
    /// How much a side's store can hold now: the scenario's `store_capacity` plus 20 per living
    /// DEPLOYED scavenger (`store_capacity`). The bank never exceeds it.
    [[nodiscard]] std::uint16_t capacity(Side side) const noexcept;
    /// The GOLD band of that store: the room the side's deployed scavengers added (`capacity` minus
    /// the scenario's base). The bank fills at the fast pool rate while its level is inside it.
    [[nodiscard]] std::uint16_t fast_band(Side side) const noexcept;
    /// The biometal pools of this battle, in the order the scenario listed them.
    [[nodiscard]] const std::vector<Pool>& pools() const noexcept;
    /// The terrain volumes of this battle (`Scenario::volumes`), as the scenario listed them. Read
    /// by the scene to DRAW them (G9, `game::ground_blocked`); scenario data, never hashed.
    [[nodiscard]] const std::vector<PlacedVolume>& volumes() const noexcept;
    /// The bolts that landed during the most recent step. Output, not state: it is rebuilt by every
    /// step and is not part of the hash.
    [[nodiscard]] const std::vector<Impact>& impacts() const noexcept;
    /// G127: HOW OFTEN THIS SIDE HAS BEEN HIT, over the battle: one per hit of `impacts()` whose
    /// victim is of `side` and whose shooter is of the other side (a kill is a hit; a friend's
    /// stray bolt is none), saturating. What a plan's `when = "attacked"` waits on. DERIVED from
    /// the impacts every step, so a replay -- a dump -- rebuilds it tick for tick from the scenario
    /// and the command log, as it rebuilds `knowledge`; NOT hashed, so no battle hashes otherwise.
    [[nodiscard]] std::uint32_t hits_taken(Side side) const noexcept {
        return hits_taken_.at(static_cast<std::size_t>(side));
    }
    /// G162: the other things a side's plan may wait on, counted over the battle. Derived every
    /// step and NOT hashed, exactly as `hits_taken`.
    [[nodiscard]] const SideTally& tally(Side side) const noexcept {
        return tally_.at(static_cast<std::size_t>(side));
    }

    /// The shots this step made: the firing unit and the unit it was aimed at, or an invalid target
    /// for a shot fired at nothing. Cleared at the start of every step, like `impacts()`, and NOT
    /// part of `state_hash()`: it describes a step, not a state.
    ///
    /// A3 (RECOIL): a shot also says WHICH WEAPON fired it -- the hull's own, or the carried one a
    /// trigger order names (the mortar's lob, the shotgun's fan, the rocket) -- and the line it
    /// left along in the map plane. The sim's heavy kick reads both (`Sim::step` 4a), and the
    /// presentation reads the same record for the shot's sound and its look (`game/kick.hpp`), so
    /// the two cannot disagree about what fired. The line need not be normalised; zero is "no
    /// line" and kicks nothing.
    struct Shot {
        UnitId shooter{};
        UnitId target{}; ///< invalid for a shot at nothing (`orders::FireTowards`)
        WeaponId weapon{};
        std::int32_t line_x{}; ///< raw: the map-plane direction the shot left along
        std::int32_t line_y{};
    };
    [[nodiscard]] const std::vector<Shot>& shots() const noexcept;

    /// The shells that came down during the most recent step (see `Landing`). Observation output,
    /// not state: cleared at the start of every step like `impacts()` and `shots()`, and NOT part
    /// of `state_hash()`.
    [[nodiscard]] const std::vector<Landing>& landings() const noexcept;

    /// Every command that was enqueued and accepted, in order. A replay is this list.
    [[nodiscard]] const std::vector<Command>& command_log() const noexcept;

    /// How many A* route plans this battle has run. Output, not state: a cost meter, not hashed.
    [[nodiscard]] std::uint32_t route_plans() const noexcept;

    /// What the bounded plans round a friend came to, tier by tier (G24, `DetourTally`). Output,
    /// not state: a meter, not hashed.
    [[nodiscard]] const DetourTally& detour_tally() const noexcept;

    /// HAS THIS SIDE LOST EVERY UNIT OF THIS KIND? True when the side was given at least one `kind`
    /// and none of them is alive now. The one predicate the war's conditions are written in:
    /// `war_outcome` asks the same question about each side's recycler -- counting the vehicle and
    /// the building it deploys into as one, because deploying changes the kind of the same unit --
    /// and a mission's own conditions (an escort's APC, say) are meant to ask it about theirs
    /// rather than restate it. DERIVED, never
    /// stored and never hashed: a read over the unit table, in which a dead unit stays as an entry.
    ///
    /// A side that NEVER HAD a unit of the kind has not lost one, so this is false for it. That
    /// guard is what keeps a test rig whose scenario spawns no recycler from reading as a defeat on
    /// tick zero.
    [[nodiscard]] bool kind_wiped_out(Side side, UnitKind kind) const noexcept;

    /// HOW THE WAR STANDS. The player WINS when the enemy's recycler (the alien team's matriarch),
    /// deployed or not, is dead, whatever else the enemy has left, and LOSES when the player's own
    /// is dead, whatever
    /// else the player has left: instantly and completely. If both are dead the player has lost.
    /// Anything else, including a battle in which no recycler was ever spawned, is Undecided.
    /// DERIVED, never stored and never hashed: a battle that nobody asks produces exactly the
    /// state it did before this existed. This REPLACES C8's attrition verdict (no gun and no
    /// factory able to build one), which Harri retired on 2026-10-24. Whether the game shows the
    /// outcome, and how, is the game layer's business: the sim only answers the question.
    /// G189: a battle with a MISSION's objectives asks those first, and its first verdict stands.
    [[nodiscard]] WarOutcome war_outcome() const noexcept;

    /// G189: the conditions the war is decided by, in the order they are asked.
    [[nodiscard]] const std::vector<Objective>& objectives() const noexcept {
        return scenario_.objectives;
    }
    /// G189: how many ticks of `objectives().at(index)` are banked: a hold's ticks on end up to
    /// now, zero again the tick it is not held; a survive's, the battle's own ticks. Never past the
    /// objective's `ticks`, and it stands still once the war is decided. Zero for a destroy.
    [[nodiscard]] Tick objective_ticks(std::size_t index) const noexcept;
    /// G189: who stands on a hold's ground now.
    [[nodiscard]] GroundHeld ground_held(const Objective& objective) const noexcept;
    /// G189: whether `side` has a living recycler, on its wheels or deployed.
    [[nodiscard]] bool has_recycler(Side side) const noexcept;
    /// G189: whether any objective is a mission's own.
    [[nodiscard]] bool has_mission_objectives() const noexcept;
    /// G189: the objective that decided a mission's war, once one has (an index into
    /// `objectives()`); nothing in a battle with none of a mission's own.
    [[nodiscard]] std::optional<std::size_t> decided_by() const noexcept { return decided_by_; }
    /// G189: from now on `sink` is handed each `ObjectiveNote`. Writes nothing to the state, so the
    /// battle is the same with it as without. An empty `sink` turns it off.
    void objective_notes(ObjectiveSink sink) { objective_sink_ = std::move(sink); }

    /// THE TRACE (G30): from now on, after each tick, `sink` is handed a `UnitTick` for `only` (or
    /// for every unit when `only` is invalid) from tick `from_tick` on. An instrument: it reads the
    /// state and writes nothing to it, so the battle -- every position, every `state_hash` -- is
    /// the same with a trace as without. With no sink the cost is a null test per unit per tick
    /// and, on a step the mover refuses, a pointer test. An empty `sink` turns it off.
    void trace(TraceSink sink, UnitId only = UnitId{}, std::uint32_t from_tick = 0);

    /// G133: from now on `sink` is handed each `ScavengeNote`, the tick it happens. Writes nothing
    /// to the state, so the battle is the same with it as without. An empty `sink` turns it off.
    void scavenge_notes(ScavengeSink sink) { scavenge_sink_ = std::move(sink); }

    /// G137: from now on `sink` is handed each `DeployNote`, the tick it happens. Writes nothing to
    /// the state, so the battle is the same with it as without. An empty `sink` turns it off.
    void deploy_notes(DeploySink sink) { deploy_sink_ = std::move(sink); }

    /// G142: from now on `sink` is handed each `BuildNote`, the tick a builder gives up its site.
    /// Writes nothing to the state. An empty `sink` turns it off.
    void build_notes(BuildSink sink) { build_sink_ = std::move(sink); }

    /// G187: from now on `sink` is handed each `StanceNote`. Writes nothing a rule reads. An empty
    /// `sink` turns it off.
    void stance_notes(StanceSink sink) { stance_sink_ = std::move(sink); }

    /// G195: from now on `sink` is handed each `RepairNote`. Writes nothing a rule reads. An empty
    /// `sink` turns it off.
    void repair_notes(RepairSink sink) { repair_sink_ = std::move(sink); }

    /// G190: from now on `sink` is handed each `DoorNote`. Writes nothing a rule reads. An empty
    /// `sink` turns it off.
    void door_notes(DoorSink sink) { door_sink_ = std::move(sink); }

    /// A hash of the ENTIRE simulation state that can be replayed (units, projectiles and tick).
    /// The determinism oracle: a replay must reproduce it exactly, on any machine.
    [[nodiscard]] std::uint64_t state_hash() const noexcept;

    /// G86: whether the knowledge model is on (`Scenario::sight`).
    [[nodiscard]] bool sight_enabled() const noexcept { return scenario_.sight; }
    /// G99: the spawn `side`'s scenario marked as its seat, or -1 (`Scenario::seats`).
    [[nodiscard]] int seat_spawn(Side side) const noexcept {
        return scenario_.seats.at(static_cast<std::size_t>(side));
    }
    /// What `side` knows of the enemy unit `id` now. With the model off, nothing is known: callers
    /// ask `sight_enabled` first and treat everything as seen when it is false.
    [[nodiscard]] Sighting sighting(Side side, UnitId id) const noexcept {
        return knowledge_.at(static_cast<std::size_t>(side)).sighting(id, tick_);
    }
    [[nodiscard]] const SideKnowledge& knowledge(Side side) const noexcept {
        return knowledge_.at(static_cast<std::size_t>(side));
    }

private:
    Scenario scenario_{};
    /// G86: each side's memory of the other, indexed by `Side`. Empty with the model off. Derived
    /// from the units every tick, so a replay rebuilds it; not hashed.
    std::array<SideKnowledge, 2> knowledge_{};
    void refresh_sight();
    std::vector<Unit> units_{};
    std::vector<Projectile> projectiles_{};
    std::vector<Scrap> scraps_{};
    /// The scrap banked per side, indexed by `Side` (C3): credited the tick a scavenger takes a
    /// piece, or a unit is recycled. Hashed only when either side has any, so a battle with no
    /// scavenger hashes exactly as before.
    std::array<std::uint16_t, 2> ore_{};
    std::vector<Impact> impacts_{};
    /// G127: `hits_taken`, indexed by `Side`. Derived from `impacts_`; not hashed.
    std::array<std::uint32_t, 2> hits_taken_{};
    /// G162: `tally`, indexed by `Side`. Derived from `impacts_` and the producers' step; not
    /// hashed.
    std::array<SideTally, 2> tally_{};
    std::vector<Shot> shots_{};
    std::vector<Landing> landings_{};
    std::vector<Order> pending_{};
    std::vector<Command> log_{};
    /// THE ONE UNIT THE PLAYER IS DRIVING, learned from a `TakeControl` order and invalid until
    /// one arrives. The sim carries it because step 4's auto-engagement skips exactly this unit: a
    /// hull under the player's hand fires when the trigger says so and not before. An order rather
    /// than a call into the sim, so a replay's recorded order stream is the whole input and a
    /// replayed battle cannot diverge from the live one. Never cleared: unit ids are not reused,
    /// and the skip tests `unit.id == driven_` only for a living unit, so a dead helm excludes no
    /// one.
    UnitId driven_{};
    /// How many lone builds have been given a batch id (BUILD-QUEUE): the next is
    /// `kFirstLoneBatch + lone_batches_`. Hashed only once non-zero.
    std::uint32_t lone_batches_{};
    std::uint32_t tick_{};
    std::uint32_t next_id_{1};
    PlanMeter meter_{};
    /// The trace (G30): the sink, whom it follows, from when. Never hashed, never copied into a
    /// replay: an observer's.
    TraceSink trace_sink_{};
    ScavengeSink scavenge_sink_{};   ///< G133: an observer's, as the trace is
    DeploySink deploy_sink_{};       ///< G137: likewise
    BuildSink build_sink_{};         ///< G142: likewise
    StanceSink stance_sink_{};       ///< G187: likewise
    DoorSink door_sink_{};           ///< G190: likewise
    RepairSink repair_sink_{};       ///< G195: likewise
    ObjectiveSink objective_sink_{}; ///< G189: likewise
    /// G189: what each of `scenario_.objectives` has banked (`objective_ticks`), and the one that
    /// decided the war. Both empty, for ever, and not hashed, in a battle with no mission's own.
    std::vector<Tick> banked_{};
    std::optional<std::size_t> decided_by_{};
    /// G189: a mission's objectives at the end of a tick: the clocks, the verdict, the notes.
    void judge_objectives();
    [[nodiscard]] bool objective_met(std::size_t index) const noexcept;
    void note_ignored_stances();
    UnitId trace_only_{};
    std::uint32_t trace_from_{};
    /// `collected`'s tally, per `Side`. Not hashed.
    std::array<std::uint32_t, 2> collected_{};
};

/// G168: THE WORK AN IDLE WORKER WOULD FIND BY ITSELF: a pool to deploy on, or a hurt friend to
/// mend, or neither.
struct AutoWork {
    std::optional<Pool> pool{};
    UnitId patient{};
};

/// G168: what `unit` would go to now, being idle with its work its own to find (`work_from`,
/// `WorkFrom::Auto`), by the searches the sim itself uses:
///   - a SCAVENGER, with no scrap on its radar: the nearest free pool there (`auto_deploy_step`'s
///     own test);
///   - a SERVICE TRUCK, not running and not cornered: the nearest hurt friend on its own radar
///     (`next_patient`), but not one standing where it has just been refused the way.
/// A question only. `observe` puts the answer in the unit's view, and the player's side makes the
/// orders of it (`Interaction::tend`).
[[nodiscard]] AutoWork auto_work(const Sim& sim, const Unit& unit) noexcept;

} // namespace protekt::sim

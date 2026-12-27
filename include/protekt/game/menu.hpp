#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protekt/game/faction.hpp"
#include "protekt/game/targets.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

/// THE NUMBERED COMMAND MENU (RB0): the rows along the left of the frame, as a pure function of
/// what is selected and what is armed.
///
/// This is the MODEL and nothing else. It draws nothing, reads no input, and never touches the sim:
/// the caller says what it knows -- which thing is selected, whose it is, what command is armed,
/// what the cursor is over and how much scrap is banked -- and gets back the rows to draw. So the
/// table is unit-tested on a machine with no window, and the renderer's rigs stay cheap.
///
/// Three things about the real menu are structural, and this model exists to keep them from being
/// flattened into a list of strings:
///
///  * A row is a {key, verb} PAIR, and the keys are NOT CONTIGUOUS. The harvester's menu reads
///    1 2 3 4 5, then a visible GAP where 6, 7 and 8 would be, then 9 and 0. Numbering rows by
///    their position in the list is therefore wrong, and the row order is not key order.
///  * A key's verb is CONTEXT-DEPENDENT: `3` is Deploy on a recycler, Scavenge on a harvester and
///    GUARDIAN on a deployed recycler's build list. One key, three verbs -- so the rows cannot be
///    a table indexed by key either.
///  * The TOP row is LIVE STATE, not a binding. It is recomputed every time the menu is built from
///    what is armed and what the cursor is over: `SPACE SELECT` when a command is armed on
///    something selectable, `SPACE Deploy` once `3` has armed the deploy, and just `SPACE` when
///    neither applies. It is a READOUT -- pressing SPACE does whatever the row currently names --
///    and it is never a second binding for an action that also has a key of its own.
///
/// The dimming carries two meanings under one look, which is why a row carries the reason and not
/// just a flag: a build row dims because it is UNAFFORDABLE (there is not enough scrap banked for
/// it), and an action row like `Select Unit` or `Pick Me Up` dims because it DOES NOT APPLY to this
/// selection. Same ink, two causes, and a test can tell them apart only if the model says which.
///
/// A menu is a MODE. Inside it the digits are the verbs; in normal mode they address buildings
/// (`1` recycler, `2` factory, `3` armory) once those exist. RB0 routes no input and knows nothing
/// about the mode -- it hands back rows, and whether they are drawn is the caller's question --
/// so the two meanings of a digit can never be conflated in one place.
namespace protekt::game {

/// What the menu is about: the thing that is selected.
///
/// Only the subjects whose menus have been READ off the reference (the user's own BattleZone II
/// captures, 2026-10-24) exist here. A thing with no verbs of its own -- a lone deployed turret --
/// still gets a menu, but it collapses to the state row alone (see `menu_rows`). A subject that is
/// not listed is `None`: no menu at all, which is what a selection-less frame must get.
enum class MenuSubject : std::uint8_t {
    None = 0,   ///< nothing is selected: no menu, and no rows
    Recycler,   ///< a recycler / matriarch that is not yet deployed
    Harvester,  ///< a harvester / scavenger
    Deployment, ///< a DEPLOYED recycler: the build list (and `~ DROP OFF`)
    Factory,    ///< a factory: `~ DROP OFF` and the FACTORY's own, shorter build list
    /// A turret, plain or deployed (TURRET-CMD, Harri 2026-11-01: "follow me", "defend", `SPACE
    /// Deploy`, "and other usual commands"). It had no verbs of its own, so its menu was the state
    /// row alone; now it carries the vehicle's rows and two of its own, `6 Defend` and `7 Undeploy`
    /// (in the gap the vehicle's table leaves).
    Turret,
    /// A selected VEHICLE -- a tank, hover tank, mortar bike, rocket tank or scout. The plan's
    /// measured shape (2026-10-26) is ONE table for every vehicle kind: only the state row's
    /// default verb differs between a tank and a scout, and this model leaves that to the caller's
    /// target readout.
    Vehicle,
    /// A selected SERVICE TRUCK (AC, Harri: "The left side menu should be different for service
    /// truckes. '3 Repair'"). The vehicle's table with the one row its unarmed hull cannot use
    /// turned into its own: `3` is `Repair`, which opens the list of the wounded, where the
    /// ordinary vehicle's `3` is `Attack`.
    ServiceTruck,
    /// A selected CONSTRUCTOR (round 17, J1). The vehicle's table with `3` turned from `Attack` to
    /// `Construct`, which opens the nine-row CONSTRUCT panel (`construct_items`). The Constructor
    /// owns a menu of its own exactly as the Service Truck does; the reference reads the row
    /// `3 Build`, and ours reads `Construct` to match the panel's heading and to keep `Build` for
    /// the producers' queue rows.
    Constructor,
    /// A selected SITE: a building still under construction (G114), pointed at and picked with
    /// SPACE like any own unit. It takes one command, `1 Cancel Site`, which removes it and returns
    /// what it cost. It is chosen from the unit's STATE (`under_construction`), not its kind, so a
    /// Factory site gets this menu and not the Factory's build list; the finished building is
    /// whatever its kind says. Not `Recycle`, which is a unit's `0` and refunds half.
    Site,
};

/// The command that is currently armed, if any. Arming is a two-key flow: the menu's own row picks
/// the command, and SPACE confirms it -- `3` arms the deploy, the player points at a good spot,
/// SPACE places it. So the armed command is an INPUT to the model (the state row names it) and
/// never a verb of its own.
enum class MenuCommand : std::uint8_t {
    None = 0, ///< nothing armed: SPACE selects, or does nothing
    Deploy,   ///< `3 Deploy` is armed: SPACE deploys the recycler at the ground under the reticle
    Build,    ///< a build row is armed (see `ArmedCommand::item`): SPACE places that item
};

/// What is armed, and -- for a build row -- the item it named.
struct ArmedCommand {
    MenuCommand command{MenuCommand::None};
    /// `MenuCommand::Build` only: the item the pressed build row named, as drawn on that row. The
    /// state row then names what SPACE will place, the same rule as DEPLOY. The user's capture
    /// resolved the key and the state there but not the wording, so the row re-reads the item the
    /// player just pressed rather than inventing a word for it. Ignored for every other command.
    std::string_view item{};
};

/// What is under the cursor, which is what the state row reads when no command is armed.
enum class MenuTarget : std::uint8_t {
    None = 0,   ///< nothing at all
    Ground,     ///< bare ground: a left click would fire, SPACE would not select
    Selectable, ///< something of your own that SPACE can select
    Hostile,    ///< an enemy: the TRIGGER is what a mark there is for, not SPACE
};

/// One row of the nav list (AX): the mark's nav slot digit (`nav_slot_digit`: 1-9, then 0) and how
/// far its tile is, in whole metres (`nav_metres`), both read when `2 Go to Nav` opened the list.
struct NavRow {
    int key{};
    int metres{};
};

/// THE CONSTRUCTOR'S NINE BUILDINGS, in panel (key) order: the value is the row's index. A building
/// is named here whether or not the sim can stand one yet (only POWER and the factory have a kind
/// today), because the requirement table is written in these names.
enum class ConstructBuilding : std::uint8_t {
    Power = 0,
    Factory,
    RelayBunker,
    Armory,
    ServiceBay,
    GunTower,
    TrainingCentre,
    TechCentre,
    BomberBay,
};
inline constexpr std::size_t kConstructBuildingCount = 9;

/// THE ALIEN BUILDER'S BUILDINGS, in panel (key) order, then the two UPGRADED forms the
/// requirements are written in: the value is the slot in `StandingBuildings` (and the bit in a
/// requirement), read under the ALIEN faction. The human `ConstructBuilding` and this enum index
/// the SAME array, never at once: which one a slot means is the faction's (`construct_requirement`
/// takes it). A FORGE is the Kiln upgraded in place and an OVERSEER is the Antenna upgraded in
/// place. The six Builder buildings are kinds (K6) and `standing_buildings` counts them under the
/// ALIEN faction; a FORGE and an OVERSEER are UPGRADES, none is built and none is a kind, so those
/// two slots always read zero and the Stronghold and Jammer requirements cannot be met today --
/// correctly.
enum class AlienBuilding : std::uint8_t {
    Kiln = 0,
    GunSpire,
    Antenna,
    Dower,
    Stronghold,
    Jammer,
    Forge,
    Overseer,
};
inline constexpr std::size_t kAlienConstructRows = 6;

/// How many of each building a side has STANDING, indexed by `ConstructBuilding`.
using StandingBuildings = std::array<int, kConstructBuildingCount>;

/// POWER ARITHMETIC (the owner: "Each Power unit supplies three units of power"; the factory, the
/// relay bunker and the gun tower each need one). PROVISIONAL: "one unit of power" is read as ONE
/// SPARE UNIT OF CAPACITY at build time. What happens to a building whose Power is destroyed is
/// NOT ruled and nothing here decides it.
inline constexpr int kPowerSuppliedPerPlant = 3;

/// THE ONE FUNCTION that answers "how many spare units of power has this side": three per standing
/// POWER, less one for each standing FACTORY, RELAY BUNKER and GUN TOWER. May be negative.
[[nodiscard]] int spare_power(const StandingBuildings& standing) noexcept;

/// POWER MUST REACH THE BUILDING (round 18, K4; the owner: "I generally put all power units near
/// the deployed recycler ... I then place relay bunkers near any entrance ... I can construct Gun
/// Towers next to relay bunkers, touching the relay bunkers so power can be transferred").
///
/// One standing building of a side, as the network sees it: its kind and the tiles it stands on.
struct NetworkBuilding {
    sim::UnitKind kind{};
    sim::Footprint footprint{};
};

/// TOUCHING means sharing an EDGE of positive length. A corner alone does not touch (nothing could
/// pass between two buildings that meet at a point). The one place the word is defined.
[[nodiscard]] bool touches(const sim::Footprint& a, const sim::Footprint& b) noexcept;

/// THE ONE CONNECTION RULE: which of `buildings` are powered. A POWER plant is a SOURCE (always
/// powered). The deployed RECYCLER (the hub) and the RELAY BUNKER are CONDUCTORS: powered when they
/// touch a powered source or conductor, and they pass it on, so a chain of bunkers carries power
/// across a gap. Every other building is a TERMINAL: powered when it touches a powered source or
/// conductor, and it passes nothing on. The answer is index-for-index with `buildings`. Nothing is
/// stored: it is computed from what stands.
[[nodiscard]] std::vector<bool> powered_buildings(std::span<const NetworkBuilding> buildings);

/// Would a building placed on `site` be CONNECTED (round 19, L5): does `site` touch a hub (the
/// deployed recycler or a relay bunker) of `network`, or any building that touches one? Touching
/// only; power is not asked. The exempt kinds are `placement_connected`'s business.
[[nodiscard]] bool site_connected(std::span<const NetworkBuilding> network,
                                  const sim::Footprint& site);

/// `side`'s standing (not under construction) buildings that stand on a footprint, for the rule.
[[nodiscard]] std::vector<NetworkBuilding> network_of(const sim::Sim& sim, sim::Side side);

/// Whether ANY powered building of `side` stands that a new building could touch: what the panel's
/// power rows are weighed against (`MenuInput::powered_node`).
[[nodiscard]] bool power_stands(const sim::Sim& sim, sim::Side side);

/// Whether a NEW building of `kind` must touch the connected network (round 19, L5): every human
/// construct building except the Relay Bunker. False for the recycler and the alien kinds.
[[nodiscard]] bool needs_connection(sim::UnitKind kind) noexcept;

/// Whether placing the building `kind` draws power from the network (the Factory, Relay Bunker and
/// Gun Tower): read from `construct_requirement`, the owner's tree, so it is not restated.
[[nodiscard]] bool draws_power(sim::UnitKind kind) noexcept;

/// What `side` has standing, counted from the sim's living units (nothing is stored). Under the
/// HUMAN faction the slots are `ConstructBuilding`s; under the ALIEN faction they are
/// `AlienBuilding`s (the six kinds the Builder places; the Forge and Overseer slots read zero, no
/// upgrade exists). Each faction reads only its OWN kinds: a human Power or Factory the side
/// happens to own is not a Kiln or a Gun Spire, and an alien Kiln is not a human Power.
[[nodiscard]] StandingBuildings standing_buildings(const sim::Sim& sim, sim::Side side,
                                                   Faction faction = Faction::Human);

/// What a panel row needs besides its own scrap: a SET of buildings (a bitmask, bit = the
/// `ConstructBuilding` value) and, or, one spare unit of power.
struct ConstructRequirement {
    std::uint16_t buildings{};
    bool power{false};
};

/// The requirement of panel row `row` of `faction`'s Constructor (human 0 = POWER .. 8 = BOMBER
/// BAY; alien 0 = KILN .. 5 = JAMMER): the owner's trees, in ONE function. The alien rule is a
/// BUILDING, never power. A later slice adds rows HERE and nowhere else.
[[nodiscard]] ConstructRequirement construct_requirement(Faction faction, std::size_t row) noexcept;

/// G126: THE STANCE MENU (protekt-plan/SCRIPT-LANGUAGE.md, the stance table). A selected unit's
/// menu carries `8 Stance`, which opens the STANCE panel: the postures its kind is offered (G165,
/// `offers_stance`) as numbered rows, and `8 Flee On`, which opens the six `flee_on` choices. A
/// number, never a text box.
///
/// THE NUMBERS, as the brief wrote them: 1 STAND, 2 SEEK, 3 HUNT, 4 LEASH, 5 RETALIATE, 6 DEFEND,
/// 7 WITHDRAW, and (G165) 9 BOLT: `8` was `Flee On` before there was an eighth posture and still is
/// on every unit, so no key means one thing on a tank and another on a truck. For the same reason a
/// row a kind is not offered leaves a GAP: the rows after it keep their numbers. NOT the table's
/// own order (`kPostures`, which is its rows' history), so the panel reads THIS list and the choice
/// is sent as the `sim::Posture` it names.
struct StanceKey {
    int digit{};
    sim::Posture posture{};
};
inline constexpr std::array<StanceKey, sim::kPostures.size()> kStanceLadder{{
    {1, sim::Posture::Stand},
    {2, sim::Posture::Seek},
    {3, sim::Posture::Hunt},
    {4, sim::Posture::Leash},
    {5, sim::Posture::Retaliate},
    {6, sim::Posture::Defend},
    {7, sim::Posture::Withdraw},
    {9, sim::Posture::Bolt},
}};
/// The panel's `8 Flee On`.
inline constexpr int kFleeOnDigit = 8;
/// Every row of the table is on the ladder once, on a key of its own that is not `8`'s. A posture
/// added to the table and forgotten here does not build.
[[nodiscard]] constexpr bool ladder_covers_the_table() noexcept {
    for (const sim::PostureRow& row : sim::kPostures) {
        int seen = 0;
        for (const StanceKey& key : kStanceLadder) {
            seen += key.posture == row.posture ? 1 : 0;
        }
        if (seen != 1) {
            return false;
        }
    }
    int last = 0;
    for (const StanceKey& key : kStanceLadder) {
        if (key.digit <= last || key.digit > 9 || key.digit == kFleeOnDigit) {
            return false;
        }
        last = key.digit;
    }
    return true;
}
static_assert(ladder_covers_the_table(), "every posture has a key of its own");

/// G165: whether a unit of `kind` is OFFERED `posture` in the panel. A row that means nothing to a
/// kind is hidden, not drawn inert: an armed unit has no `bolt` (it has a gun to answer with); a
/// Constructor and a wheeled recycler have `stand` and `withdraw` only; a service pod and a tug,
/// which have no work to go after (G166), those and `bolt`; the scavenger and the service truck
/// have every row. It is the MENU's question: a scenario file may name any row for any unit.
[[nodiscard]] bool offers_stance(sim::UnitKind kind, sim::Posture posture) noexcept;
/// The `flee_on` choices, per cent of the hull, in key order: 1 is 10, 5 is 100 (the coward), and
/// 6 is NEVER (G148) -- last, so the five he knew kept their keys.
inline constexpr std::array<int, 6> kFleeOnChoices{10, 25, 50, 75, 100, sim::kFleeOnNever};
static_assert(std::all_of(kFleeOnChoices.begin(), kFleeOnChoices.end(), [](int choice) {
    return choice >= sim::kMinFleeOn && choice <= sim::kMaxFleeOn;
}));

/// "25%", and "NEVER" for 0 (G148): a `flee_on` as HE reads it, in the panels and the notice. A
/// "0%" would look like a bug rather than a decision.
[[nodiscard]] std::string flee_on_text(int per_cent);

/// G168: what a unit he put where it stands reads (`sim::Unit::placed`): over its head, after its
/// posture, and at the right of `8 Stance` when the whole selection is.
inline constexpr std::string_view kPlaced = "PLACED";

/// What the selection's units stand on, for the `8 Stance` row and the two panels. Counted over
/// the units a stance can be set for: the selection's living units of the player's side that take
/// a stance (`takes_stance`), and NEVER the driven craft -- he drives that one by hand.
struct StanceSummary {
    int units{};                                           ///< how many were counted
    std::array<int, sim::kPostures.size()> postures{};     ///< by `sim::Posture` value
    std::array<int, kFleeOnChoices.size()> flee_choices{}; ///< by `kFleeOnChoices` index
    /// The `flee_on` every counted unit shares, or none when they differ (or none was counted).
    std::optional<int> flee_on{};
    /// G165: the postures SOME counted unit is not offered (`offers_stance`), by `sim::Posture`
    /// value: the panel draws only what every one of them may take.
    std::array<bool, sim::kPostures.size()> hidden{};
    int placed{}; ///< G168: how many stand where he put them (`sim::Unit::placed`)
};

/// The summary of `selected` (ids not in the sim, dead, the enemy's, the driven one and kinds
/// that take no stance are not counted). The posture counted is the one each ACTS on
/// (`sim::acting_posture`), so a posted scavenger reads WITHDRAW, which is what it will do.
[[nodiscard]] StanceSummary
stance_summary(const sim::Sim& sim, std::span<const sim::UnitId> selected, sim::UnitId driven);

/// Whether a unit of `kind` is offered a stance: anything that can drive (a stance moves a hull or
/// nothing). Buildings, sites and a deployed scavenger (which takes no order at all) are not.
[[nodiscard]] bool takes_stance(sim::UnitKind kind) noexcept;

/// A posture as the menu and the HUD write it: the file's word in capitals, "LEASH".
[[nodiscard]] std::string posture_word(sim::Posture posture);

/// G126: THE POSTURE READOUT -- the word the HUD writes over a pointed-at unit (requirement 5),
/// or empty. Only for the VIEWER's own units (an enemy's posture is not his to read) and only when
/// it is not `stand`. G165: a worker's default is a word like any other (WITHDRAW, BOLT: it says
/// why the unit will run); and a kind no stance moves, a building, wears none. G168: a worker he
/// put where it stands reads PLACED after it ("WITHDRAW PLACED"), whatever its posture.
[[nodiscard]] std::string posture_readout(const sim::Unit& unit, sim::Side viewer);

/// Everything the rows are a function of. No file, no clock, no sim: the caller derives each field
/// from what it already holds (the selection, `Interaction`'s armed state, the banked scrap and
/// what the cursor is over).
struct MenuInput {
    MenuSubject subject{MenuSubject::None};
    /// Which FACTION's selection it is. It picks the build list's item names and costs: the same
    /// kind is a Harvester to the aliens and a Scavenger to the humans, so a single table of
    /// strings cannot serve both. Never the side: a story mission may have the player play the
    /// aliens.
    Faction faction{Faction::Human};
    ArmedCommand armed{};
    MenuTarget target{MenuTarget::None};
    /// Scrap banked, in the loads C3 counts and a queue spends. Weighed against each build row's
    /// own cost; nothing else in the menu reads it.
    int ore{};
    /// The armed command's distance to the ground under the reticle, whole metres (`nav_metres`),
    /// drawn at the state row's right: `SPACE DEPLOY 68m`. Absent -- nothing armed, or the reticle
    /// off the ground -- draws nothing there.
    std::optional<int> metres{};
    /// SPACE would attack the hostile asset the crosshair is on (`attack_target`): the state row
    /// reads `SPACE Attack`. Ignored while a command is armed -- the armed command owns SPACE. A
    /// selection with no menu of its own (a mixed one) still gets that single row, because the
    /// offer is about the crosshair and the weapons, not about the subject.
    bool attack{false};
    /// SPACE would send a selected service truck to mend the damaged friendly the crosshair is on
    /// (`repair_target`): the state row reads `SPACE Repair`. A CONTEXTUAL prompt like `attack`,
    /// never a permanent row, and the attack's mirror: ignored while a command is armed or an
    /// attack is offered, which own SPACE.
    bool repair{false};
    /// Whether MORE THAN ONE unit is selected. It decides one row's ink and nothing else: `~
    /// Select Unit` applies to a group and not to a lone unit (the plan's measured dim rule), so a
    /// single selection draws it dimmed. Defaulted, so a caller that does not know still compiles.
    bool group{false};
    /// SPACE would deploy: a lone scavenger is pointing at a pool, or turrets are pointing at bare
    /// ground (`deploy_offer`). The state row reads `SPACE Deploy`. It is a CONTEXTUAL prompt like
    /// `attack`, never a permanent row: with it false there is no `Deploy` anywhere on a
    /// scavenger's menu. Ignored while a command is armed or an attack is offered -- those own
    /// SPACE.
    bool deploy{false};
    /// SPACE would send the selection to the ground under the crosshair (`go_here_offer`): the
    /// state row reads `SPACE Go Here`. Another CONTEXTUAL prompt, never a permanent row, and the
    /// last in line: ignored while a command is armed, an attack is offered or the deploy is
    /// offered.
    bool go_here{false};
    /// SPACE would follow the friendly the crosshair is on (`follow_target`, G110): the state row
    /// reads `SPACE Follow`. The last contextual prompt, after go here -- ignored wherever any of
    /// the offers before it, or an armed command, owns SPACE.
    bool follow{false};
    /// G141: NOTHING IS SELECTED and the crosshair is on one of the player's own sites under
    /// construction (`site_under_mark`): the menu offers `1 Cancel Site` for THAT site. Honoured
    /// only for an empty selection (`MenuSubject::None`): a selection that owns a menu owns its `1`
    /// (Follow Me, ...), and a selected site already has the row -- so it is never offered twice.
    bool site_mark{false};
    /// A selected turret is DEPLOYED: `7 Undeploy` applies. False draws the row dimmed
    /// (`DoesNotApply`), like `5 Pick Me Up` when you are not outside a vehicle.
    bool deployed{false};
    /// THE REPAIR LIST, once `3 Repair` has opened it (AC): the wounded friends nearest the driven
    /// craft, keyed 1-9 then 0, as `nearest_wounded` made them. While it is non-null and not empty
    /// the menu IS the list -- `TAB Close Menu`, then one row per entry -- and nothing else: the
    /// list replaces the menu rather than sitting beside it. Not owned. Null is the ordinary menu.
    const std::vector<TargetRow>* repair_list{nullptr};
    /// The hull the player is DRIVING (G12). Read by the repair list ALONE: its row for this unit
    /// reads `My Vehicle` (`kVerbMyVehicle`) instead of the kind's name. No other list or row looks
    /// at it. Invalid by default: nothing is named as his.
    sim::UnitId driven{};
    /// THE UNIT LIST (AV), once `~` on a function key has opened it: that key's units, in the
    /// health bars' order, keyed 1-9 then 0. Handled exactly as `repair_list` is -- while non-null
    /// and not empty the menu IS the list -- but its rows read no distance. Not owned.
    const std::vector<TargetRow>* unit_list{nullptr};
    /// THE ATTACK LIST (AW), once `3 Attack` has opened it: the nearest hostiles, keyed 1-9 then 0.
    /// Handled as the other two lists are (the menu IS the list), but its rows are named by THIS
    /// input's `faction` -- the caller sets it to the enemy's, since they are the hostiles -- and
    /// they draw no leader line: green says "yours". Before AW the list was its own glass plate in
    /// its own drawing code; now it is rows of the one menu. Not owned.
    const std::vector<TargetRow>* attack_list{nullptr};
    /// THE NAV LIST (AX), once `2 Go to Nav` has opened it: every mark the player has set, keyed by
    /// its nav slot digit, each reading its distance. Handled as the other lists are (the menu IS
    /// the list), but a mark is a place and names no unit, so its rows carry no health or
    /// ammunition lines. Not owned.
    const std::vector<NavRow>* nav_list{nullptr};
    /// THE CONSTRUCT PANEL (round 17, J1), once the Constructor's `3 Construct` has opened it: the
    /// menu IS the panel -- `TAB Close Menu`, a greyed `~ Rotate Buildings`, the `CONSTRUCT`
    /// heading and the nine keyed rows -- and nothing else. Honoured only for the Constructor's own
    /// subject; any other subject draws its ordinary menu.
    bool construct_panel{false};
    /// A building is ARMED in the panel (`Interaction::placing`): `~ Rotate Buildings` is live.
    /// Greyed (`DoesNotApply`) otherwise.
    bool placing{false};
    /// What the side has STANDING (`standing_buildings`), which the panel's rows are weighed
    /// against alongside the bank. Zero by default: a caller that does not know draws every
    /// requirement as unmet.
    StandingBuildings standing{};
    /// Some POWERED building stands (`power_stands`): the thing a new consumer has to touch. False
    /// by default, like `standing`: a caller that does not know draws every power row as unreached.
    bool powered_node{false};
    /// G126: what the selection stands on (`stance_summary`). Read by `8 Stance` (its right column
    /// names the posture, or MIXED; dim with nothing counted) and by the two panels. Zero by
    /// default: a caller that does not know draws the row dimmed.
    StanceSummary stance{};
    /// G126: the STANCE panel is open (`8 Stance` opened it): the menu IS the panel. Honoured only
    /// for a subject that carries `8 Stance`.
    bool stance_panel{false};
    /// G126: the FLEE ON panel is open (the stance panel's `8 Flee On`): the menu IS that panel.
    bool flee_panel{false};
};

/// WHY a row is dimmed. The values are exhaustive on purpose: `None` means the row is NOT dimmed,
/// so `enabled` and `reason` can never disagree. This is the ONE place that decides why: the dim
/// look reads `enabled`, and the refusal's sentence is `refusal_message` of the same row.
///
/// The last three are the owner's other asks (round 16: "A building? Power? An upgrade in the case
/// of the alien faction?"). NeedsBuilding and NeedsPower are produced by the CONSTRUCT panel since
/// round 17 J4; NeedsUpgrade is still produced by nothing (`reason_occurs_today`).
enum class MenuDim : std::uint8_t {
    None = 0,        ///< not dimmed: the row is live
    Unaffordable,    ///< a build row whose cost is more than is banked
    DoesNotApply,    ///< an action row that this selection cannot do
    NeedsBuilding,   ///< a panel row whose required building(s) do not stand (`MenuRow::missing`)
    NeedsPower,      ///< a panel row that needs a spare unit of power and the grid has none
    NeedsConnection, ///< a power row, and no powered building stands for the new one to TOUCH
    NeedsUpgrade,    ///< UNREACHABLE TODAY: a build row (the aliens') whose upgrade is not bought
};
/// How many `MenuDim` values there are, for the test that walks them all. Keep it equal to the
/// last value + 1 (a test checks the last value's mapping is not left out).
inline constexpr std::size_t kMenuDimCount = 7;

/// One row of the menu, as drawn: the key pressed and the verb it names, side by side.
struct MenuRow {
    /// The KEY COLUMN, exactly as it is drawn: "SPACE", "TAB", "~", "1".."9", "0". A label, not a
    /// scancode -- `input/bindings.hpp` owns keys and this model routes none of them -- and a VIEW
    /// rather than an owned string: every key is a literal or a `BuildItem`'s own key, both static,
    /// so a drawn row owns nothing it could dangle from.
    std::string_view key{};
    /// The VERB COLUMN, exactly as it is drawn. A build row carries its cost here ("SCOUT 45"),
    /// because the cost is drawn on the row: the name and the number are composed once, in the
    /// model, so the renderer draws two columns of text and never formats a price. Owned, because
    /// that one string IS composed -- it is the only row text that does not come from a table.
    /// Empty is a real state: the state row with nothing to name shows the key alone.
    std::string verb{};
    /// False is the dim ink. Exactly `reason != MenuDim::None`.
    bool enabled{true};
    /// Why it is dimmed. `MenuDim::None` exactly when `enabled`.
    MenuDim reason{MenuDim::None};
    /// The RIGHT COLUMN, exactly as it is drawn: a distance in metres ("17m") on the nav chain's
    /// rows (MENU-NAV), in a column of its own past the widest verb. Empty on every other row, and
    /// then nothing is drawn there.
    std::string right{};
    /// The asset a LIST row names (the repair list's patient), or none for every other row. The
    /// scene draws a leader from a row that has one to the asset it names.
    sim::UnitId unit{};
    /// Whether a list row draws its green leader line to `unit`. Every list row that names a friend
    /// does; an attack row names a hostile and does not (AW). The health and ammunition lines read
    /// `unit` either way.
    bool leads{true};
    /// G130: the nav slot (0-9, `NavMarks::Mark::slot`) a NAV row names, or -1 for every other
    /// row. A mark is no unit, so it cannot ride in `unit`; the scene draws a yellow leader from
    /// a row that has one to where that mark is drawn.
    int mark{-1};
    /// A SECTION HEADING (`CONSTRUCT`): drawn like a row but pressed by no key -- its key is empty
    /// and it is never `enabled`-gated. Only the construct panel has one today.
    bool heading{false};

    /// A BUILD row only: what the item costs and what was banked when the row was made, so the
    /// refusal can say how short it is (`refusal_message`) from the row alone. Zero on every other
    /// row, which never reads them.
    int cost{};
    int banked{};
    /// A panel row only: the buildings it needs that do NOT stand (bit = `ConstructBuilding`),
    /// every one of them, so a refusal can name them all. Non-zero exactly for `NeedsBuilding`.
    std::uint16_t missing{};
    /// Whose building names `missing` bits are in (a panel row only; the human list otherwise).
    Faction faction{Faction::Human};

    MenuRow() = default;
    MenuRow(std::string_view key_in, std::string verb_in, bool enabled_in, MenuDim reason_in)
        : key(key_in), verb(std::move(verb_in)), enabled(enabled_in), reason(reason_in) {}
    /// `MenuRow{std::string{...}, ...}` reads fine and is a view into a temporary that dies at the
    /// semicolon -- which the compiler will not mention, because the conversion to `string_view` is
    /// as ordinary as anything. Deleted so it is a COMPILE error instead: every key is a literal or
    /// a `BuildItem`'s own key, and both outlive the row.
    MenuRow(std::string&&, std::string, bool, MenuDim) = delete;
};

/// The sentence a press on a dimmed `row` is refused with, a function of the row's own `reason`
/// (and, for scrap, its `cost` and `banked`): "Add 6 scrap (have 44, costs 50)". Empty for a row
/// that is not dimmed and for `DoesNotApply`, whose refusals keep their own wording. Switch-
/// complete: a new `MenuDim` that is not mapped here does not compile.
[[nodiscard]] std::string refusal_message(const MenuRow& row);

/// Whether anything in this tree can dim a build row for `reason` today. False only for
/// `NeedsUpgrade`, which no row claims until the aliens' upgrades exist.
[[nodiscard]] constexpr bool reason_occurs_today(MenuDim reason) noexcept {
    switch (reason) {
    case MenuDim::None:
    case MenuDim::Unaffordable:
    case MenuDim::DoesNotApply:
    case MenuDim::NeedsBuilding:
    case MenuDim::NeedsPower:
    case MenuDim::NeedsConnection:
        return true;
    case MenuDim::NeedsUpgrade:
        return false;
    }
    return false;
}

/// One row of a deployed recycler's build list. The cost is scrap, the same currency the factory
/// spends (each item's `cost`), and it is what affordability is weighed against.
struct BuildItem {
    std::string_view key{};   ///< the key pressed to choose it, "1".."7"
    std::string_view label{}; ///< the item's name as drawn
    int cost{};               ///< scrap it spends when it is built
    /// The unit kind the row builds, or none for an item the sim cannot build yet (the Turret and
    /// Guardian, which need a structure-placement feature, and the Hauler/Tug, Builder/Constructor,
    /// Healer/Service Truck and Service Pod, which no `UnitKind` is): such a row is drawn and its
    /// key does nothing. A row that names a
    /// kind takes its `cost` FROM the sim's spec table, so the price drawn and the price charged
    /// are one number.
    std::optional<sim::UnitKind> kind{};
};

/// A producer's build list, in key order: what a `faction`'s selected `subject` builds. A
/// DEPLOYMENT (the recycler) builds its faction's seven rows -- the HUMAN list and the ALIEN list,
/// which name and price the same roles differently; a FACTORY builds its own eight; every other
/// subject builds nothing, so its list is empty. The faction, never the side, picks the list: an
/// alien producer draws the alien rows whoever is playing it.
[[nodiscard]] std::span<const BuildItem> build_items(Faction faction, MenuSubject subject) noexcept;

/// The Constructor's nine buildings, in key order: `1 POWER 30` .. `9 BOMBER BAY 100`, every cost
/// CONFIRMED off the owner's own captures (2026-11-11). Name rows only: no `UnitKind` names a
/// structure yet, so `kind` is empty on every row. Two labels differ from the reference ON
/// PURPOSE (the owner's Canadian spelling): `TECH CENTRE`, and `TRAINING CTR.` for the Training
/// Centre, because the full name does not fit the panel.
[[nodiscard]] std::span<const BuildItem> construct_items(Faction faction = Faction::Human) noexcept;

/// The verbs of the rows that ACT today (RB-DIGITS), written once so the table that draws them
/// (`menu.cpp`) and the layer that routes their digit (`Interaction`) cannot drift apart: a row is
/// identified by its verb, because the same KEY names a different verb on another subject (`1` is
/// Follow Me on a recycler and Harvester on a deployment).
inline constexpr std::string_view kVerbFollowMe{"Follow Me"};
inline constexpr std::string_view kVerbHold{"Hold"};
/// `3 Deploy` on an un-deployed recycler, and the state row's verb once it has armed the deploy.
inline constexpr std::string_view kVerbDeploy{"Deploy"};
/// The state row's verb when SPACE would send the selection to the ground it is pointed at.
inline constexpr std::string_view kVerbGoHere{"Go Here"};
inline constexpr std::string_view kVerbFollow{"Follow"};
/// The nav chain's state row's verb while the player is choosing where the beacon would go.
inline constexpr std::string_view kVerbGetNav{"GET NAV"};
/// The selected-vehicle rows that act (RECYCLE and its neighbours), written once so the table and
/// the layer that routes a digit cannot drift apart.
inline constexpr std::string_view kVerbGoToNav{"Go to Nav"};
/// The name a nav mark's row carries, on the nav chain's menu and on the nav list alike.
inline constexpr std::string_view kVerbNav{"NAV"};
inline constexpr std::string_view kVerbAttack{"Attack"};
/// The state row's verb when SPACE would send a service truck to a damaged friendly.
inline constexpr std::string_view kVerbRepair{"Repair"};
/// The repair list's row for the hull the player is DRIVING (G12, Harri: "'My Vehicle' does not
/// show up in the list"): named as his, not as one more tank among the patients.
inline constexpr std::string_view kVerbMyVehicle{"My Vehicle"};
inline constexpr std::string_view kVerbRecycle{"Recycle"};
/// A selected SITE's one row (G114): the whole price back, as far as the store holds it. Named so
/// it cannot be taken for `Recycle`, which refunds HALF of a finished unit.
inline constexpr std::string_view kVerbCancelSite{"Cancel Site"};
/// Drawn on a vehicle's menu; `Pick Me Up` and `Bailout` are inert in this slice: the row is the
/// reference's, the behaviour is not built. (`Scavenge` acts: see `Interaction`.) Written here so
/// the table reads as one list and not a run of literals.
inline constexpr std::string_view kVerbSelectUnit{"Select Unit"};
inline constexpr std::string_view kVerbPickMeUp{"Pick Me Up"};
inline constexpr std::string_view kVerbBailout{"Bailout"};
inline constexpr std::string_view kVerbScavenge{"Scavenge"};
inline constexpr std::string_view kVerbRotateBuildings{"Rotate Buildings"};
inline constexpr std::string_view kVerbDropOff{"Drop Off"};
/// The Constructor's `3`, which opens the CONSTRUCT panel (the reference reads it `Build`), and the
/// panel's heading.
inline constexpr std::string_view kVerbConstruct{"Construct"};
inline constexpr std::string_view kConstructHeading{"CONSTRUCT"};
/// A turret's own two rows (TURRET-CMD). Harri's words, both: "defend" and "un-deploy".
inline constexpr std::string_view kVerbDefend{"Defend"};
inline constexpr std::string_view kVerbUndeploy{"Undeploy"};
/// G126: the stance menu's words. `8` is the key: the one digit no selection's menu drew (the
/// reference's gap was 6, 7 and 8, and the turret took 6 and 7).
inline constexpr std::string_view kStanceKey{"8"};
inline constexpr std::string_view kVerbStance{"Stance"};
inline constexpr std::string_view kVerbFleeOn{"Flee On"};
inline constexpr std::string_view kStanceHeading{"STANCE"};
inline constexpr std::string_view kFleeOnHeading{"FLEE ON"};
/// The right column of `8 Stance` / `8 Flee On` when the counted units do not agree.
inline constexpr std::string_view kStanceMixed{"MIXED"};
/// The right column of a panel row every counted unit already holds.
inline constexpr std::string_view kStanceNow{"NOW"};

/// A distance as a row's RIGHT column draws it: whole metres and an `m`, "68m". The one spelling,
/// for the nav chain's rows, the armed deploy's state row and the attack list alike.
[[nodiscard]] std::string metres_text(int metres);

/// The words every left menu shares, written once for the selection menus here and the nav chain
/// (`nav_marks.hpp`): the state row's key, its `Select`, and the `TAB Close Menu` row.
inline constexpr std::string_view kRowKeySpace{"SPACE"};
inline constexpr std::string_view kRowKeyTab{"TAB"};
inline constexpr std::string_view kVerbSelect{"Select"};
inline constexpr std::string_view kVerbCloseMenu{"Close Menu"};

/// The menu a kind of unit owns, or `None` when its menu was never captured. The sim's `Factory`
/// plays BattleZone II's DEPLOYED recycler (it is the base that builds), so `Deployment` is exact
/// and not a stretch. This is the kind half of the mapping from a selection to a subject;
/// `menu_subject_of` is the selection half.
[[nodiscard]] MenuSubject menu_subject_of_kind(sim::UnitKind kind) noexcept;

/// What the command menu is about, from the selection: the ONE rule from selection to subject, for
/// the frame that draws the menu and the layer that routes its digits alike. Ids that are not in
/// the sim, or not alive, are ignored: a selection is the living ones. Every living selected unit
/// must be the SAME kind and that kind must have a captured menu (a Factory, a Recycler, a
/// Scavenger or a Turret); a mixed selection, an empty one and every other kind get
/// `MenuSubject::None`, because a menu is never invented.
[[nodiscard]] MenuSubject menu_subject_of(const sim::Sim& sim,
                                          std::span<const sim::UnitId> selected) noexcept;

/// The menu a player sees for `in`, from the state row down. Empty when nothing is selected, so a
/// layer that draws these rows draws NOTHING in the state a frame without a menu is in.
///
/// The rows are in DRAWN order, which is not key order and not even ascending by key: the state row
/// and `TAB Close Menu` come first, then the selection's own rows in the reference's order, in
/// which `9` and `0` sit below `5` with the gap above them left open.
[[nodiscard]] std::vector<MenuRow> menu_rows(const MenuInput& in);

} // namespace protekt::game

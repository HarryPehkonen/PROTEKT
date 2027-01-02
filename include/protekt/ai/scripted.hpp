#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"

namespace protekt::ai {

/// G127, G162: the side's own count that a fact waits to see grow (`attacked`, `unit_built`,
/// `unit_destroyed`, `base_hit`); none for a fact that is not a count.
[[nodiscard]] std::optional<std::uint32_t> cause_count(const sim::Observation& observation,
                                                       sim::Fact fact);

/// The trivial opponent M2 ships with, and the baseline any cleverer commander must beat.
/// Frozen rules, so it is testable without asserting anything about the sim:
///   - it does nothing except on ticks where tick % period_ticks == 0;
///   - for each of its own living COMBATANTS (tank, hover tank, mortar
///     bike, rocket tank: `ai::is_combatant`) it orders an Attack on the nearest living enemy, ties
///     to the lowest id (its own position is the reference point) -- or, for a unit whose `target`
///     (G163) is not `nearest`, on the nearest of the kind it shoots first, when one is in its
///     gun's range with a line;
///   - for each of its own TURRETS it orders GuardAt its current tile, so it holds the line;
///   - it never orders a factory, and never orders a unit it does not own.
///
/// G80, WITH A SCRIPT (`set_script`): the combatants are NOT all sent. A unit in a wave is left
/// alone until the wave's tick (the first think at or after it), then ordered once to the wave's
/// named point (GuardAt: go there, hold, engage what comes) -- or, for `to = "enemy"`, Attack on
/// the nearest enemy at every think, as above. A combatant in no wave is ordered ONCE to GuardAt
/// the tile it opened on, and defends its base. Turrets are as above. Without `set_script`, or with
/// an empty script, none of this applies and the commander is exactly what it was.
///
/// G82, THE ECONOMY (`Script::economy`): the same orders the player gives, asked for by the script,
/// every think, from the Observation alone (it reads its own bank and its own queues, nobody's
/// else):
///   - DEPLOY: the side's first living `Recycler` that holds no order is sent `Deploy` to the named
///     point. If the sim drops it (the site went bad: the recycler stays idle and wheeled) it is
///     asked again, at most `kDeployTries` times in all, then left alone -- never a loop;
///   - MINE: each idle `Scavenger` is sent `Deploy` onto the nearest biometal pool no deployed
///     scavenger holds and no other scavenger of ours is already driving to (ties: the lowest
///     pool). A pool never runs dry in this sim, so what "ends" a mine is only its scavenger
///     dying: the pool is then free and the next idle scavenger takes it. A scavenger with no
///     free pool is left idle, and the sim's own litter pickup keeps it earning;
///   - BUILD: the living `Factory`, if its queue is EMPTY (a `DeployedRecycler` only while no
///     factory stands: one bank pays every queue, lowest id first, so a second producer only
///     starves), is given the next kind of the script's list (round and round) whose price fits the
///     store
///     (`Observation::capacity`). The order is then WAITED on, never dropped: the sim holds the
///     front entry, unpaid, until the bank holds its price, and the commander queues nothing
///     behind it (a queue is one batch of one kind). A kind that could never fit the store as it
///     stands is skipped, not waited on, or a tank at 55 would starve a side with one scavenger
///     fewer than it needs;
///   - MAINTAIN (G169, `Script::maintain`): the minimums, asked before the list. A producer whose
///     queue is empty is given the first line that is SHORT: fewer than its count, what stands in
///     either form (`asset_kind`) and what this side's queues already hold both counted, orders of
///     this very think included. A line whose unit still waits for its scrap is waited for: no
///     line below it, and nothing of the list, is ordered while the bank cannot pay for both
///     (one bank pays every queue, so a cheaper kind at a second producer would spend it for
///     ever). A kind dearer than the store is passed over, as the list does. The list runs only
///     when no line is short. A producer still being built is none. With no line written, none of
///     this runs;
///   - HOLDS (G84, `Script::holds`): a unit that fills a slot of a hold is ordered ONCE to the
///     hold's named point and stays. A slot takes a unit of its kind that no wave has taken: the
///     opening ones first, then built ones as they appear, and holds are served BEFORE waves. A
///     turret `Deploy`s on the point's tile (it crawls there at a quarter of a tank's speed, puts
///     its gun up over `kTurretDeployTicks` and is rooted: a deployed turret leaves only on an
///     order, and nothing here gives one); any other kind `GuardAt`s it (it drives there, then
///     defends it and never leaves to chase). A slot whose unit dies is refilled by the next such
///     unit. A hold with a `from` wave gives no order until that wave has been sent;
///   - G95, `when = "alien_seen"`: the wave is due at the first think at which `sights_human` holds
///     (a `Seen` human unit; with the model off, any living one) -- ONCE, and not before
///     `kSeenCooldownTicks` after the last wave sent this way. `Stale` is not a sighting.
///   - G127, `when = "attacked"`: the wave is due at the first think at which the side's hit
///     tally (`Observation::hits_taken`) is past what it was when the wave was loaded (by
///     `set_script`, or by a `reload` that rebuilt it) -- ONCE, no cooldown. Which unit was hit,
///     and by whom, is not asked.
///   - G162, `unit_built`, `unit_destroyed`, `base_hit`: the same rule on the side's other counts
///     (`Observation::tally`), each its own.
///   - G162, `wave_lost`: due once every unit sent by the wave (or waves: a reload may send a name
///     again) called `after` is dead -- a built wave's units it HOLDS are not sent yet. If they
///     were all dead when this wave was loaded, that loss is not its cause: it waits for a later
///     one.
///   - G162, `plan_done`: due at the second think running at which `plan_lack` finds nothing
///     missing: every wave has gone, every hold is standing (each slot a living unit already given
///     its post, a turret with its gun up) and nothing the plan SENT is moving -- the waves' units,
///     the holds', the recycler bound for its site, a scavenger bound for its pool. A scavenger out
///     for litter, a scout, or a guard with no wave was sent nowhere, and never stops the plan
///     being done. Two thinks, so a unit held up for an instant has not arrived. What itself waits
///     for the plan to be done (such a wave, one `after` it, a hold `from` it) is not waited for.
///   - BUILT WAVES (`ScriptWave::built`): units that appear and match a built wave are CLAIMED by
///     it, held, and sent when it is due and at least one is alive; a unit no built wave wants
///     defends where it stands, as an unwaved combatant always did.
///
/// G170, ONE OWNER PER UNIT, AND TASK GROUPS (`Script::groups`; not the player's F1-F10 groups). At
/// any think a unit belongs to one hold, one task group, one wave that named `units`, or THE
/// RESERVE, which is everybody else (`owner_of`, the one answer):
///   - once a think, after the holds and before the built waves, each empty slot of each group, in
///     the order written, takes the lowest-id reserve unit of its kind; never another owner's;
///   - a member is sent ONCE to its own seat at `home` (GuardAt), or with no home to guard where it
///     stood when it was claimed;
///   - a wave with a `who` sends the group's living members, short if it must, but not with nobody.
///     They stay the group's; it is OUT, and takes nobody, until all of them are dead or a new plan
///     is live. A later wave may send the same group on. With `every`, it goes again once the time
///     is up and every slot is full.
///
/// G87, GO AND LOOK (only with `Observation::fog`; off, none of this runs and the orders are
/// byte-for-byte what they were). A side that knows only what its radars reach:
///   - TARGETS: a SEEN enemy is attacked as ever (the nearest Seen one wins over any memory); a
///     STALE one (remembered, not reached now) is only MOVED TOWARD, at the place it was last seen,
///     and is never the target of an `Attack`; an Unseen one does not exist. This is enforced in
///     one place, `engage_order`, which every attack the commander gives goes through;
///   - SCOUTING: with no Seen enemy, ONE unit -- the cheapest FAST combatant (faster than a tank)
///     that is in no hold and on no sent wave's errand, ties to the lowest id -- is sent, by
///     `MoveTo`, to the best unscouted AREA. The map is `kScoutGrid` x `kScoutGrid` areas of
///     `kScoutAreaTiles`. An area is SCOUTED at tick T when the radar of any unit of ours reached
///     its centre at T (the commander tracks this itself, each think); it is wanted again when
///     `kRescoutTicks` have passed, or when a stale sighting lies in it that nobody has looked at
///     since. SCORE (lower wins; ties the lowest area): the scout's Manhattan distance to the
///     area's centre, in tiles, `+ kEdgePenalty` on the map's rim, `- kStaleSightBonus` with an
///     unlooked-at stale sighting inside. A goal is dropped when its area is scouted, or when the
///     scout is idle again (arrived, or the sim refused the route: looked, or tried);
///   - REPORTING needs no channel: the scout's radar reaching an enemy makes it Seen for the whole
///     side (`SideKnowledge`), so at the very next think every combatant's `engage_order` sees it,
///     the scout is released (it fights, or goes home to guard) and the army attacks.
///
/// G94, WHERE IS THAT COMING FROM (only with `Observation::fog`; off, nothing here runs or is
/// kept). A combatant (not a turret, not the scout on its errand, not a unit still held for its
/// wave or hold) whose hp fell since the last think SEARCHES, when no enemy is Seen, the one that
/// hurt it (the enemy this side reached since the last think, nearest to it) is still alive, and
/// the wound is at most `kSearchWoundTicks` old:
///   - LEG 0 is the place it was hurt from (where that enemy was; its own tile when none is known);
///   - then SQUARE RINGS about that place, counter-clockwise from east, at 12, 24 and 36 tiles
///     (Chebyshev), 8 points a ring (4 corners, 4 edge middles). Integer offsets only; a ring is
///     a closed circuit the eye reads as circling, the radius grows past a radar's 40 so the
///     last ring looks out to 76, and no trigonometry or square root is needed. A point that is
///     off the map or on impassable ground is skipped;
///   - one `MoveTo` per leg; the next goes out when the unit is within `kSearchArriveTiles` of
///     the goal, has stood still two thinks running, is idle, or `kSearchLegTicks` have passed;
///   - IT ENDS when an enemy is Seen (the unit is then an ordinary unit that very think: it
///     attacks), when `kSearchTicks` (150 s) have passed, when all 24 ring legs are done (a tank:
///     about 3150 ticks, 105 s), or when it is hurt more than `kSearchNewTiles` from the centre
///     (the search starts over from there). On ending, its post is given again (guard, hold, home).
/// With a trace set, each start, leg and end is one line: `unit 12 search_nearby: ...`.
///
/// G124, A STANCE MOVES IT (`sim::posture_governs`: a unit whose scenario `stance` is anything but
/// `stand` -- `hunt`, `seek`, and since G125 `leash`, `retaliate`, `defend` and `withdraw`). None
/// of the rules above gives such a unit an order of its own -- no Attack, no guard post, no answer,
/// no search, no scouting -- because the sim's posture step moves it, and any order would outrank
/// its stance for good. The script's own orders still reach it: a wave or a hold that has it orders
/// it as it would any unit, and one held for its moment is first told to Stop, once, so it waits
/// where it is. G125: a hold's order is a GuardAt, which POSTS the unit there (`Unit::post`) rather
/// than ending its stance, so a `leash` tank in a hold chases from the hold and comes back to it.
/// With no `stance` in the file nothing here runs.
class ScriptedCommander final : public sim::ICommander {
public:
    /// G87: the scouting grid and its score, integers.
    static constexpr int kScoutAreaTiles = 32;
    static constexpr int kScoutGrid = 8; ///< the map is 256 tiles: 8 areas a side
    static constexpr int kRescoutTicks = 3600;
    static constexpr int kStaleSightBonus = 96;
    static constexpr int kEdgePenalty = 32;
    /// G88: how far from its post a guard answers a known enemy, in tiles (a radar's reach is 40; a
    /// guard does not cross the map for what it was shot by).
    static constexpr int kDefendTiles = 30;
    /// G172: a held unit this near its seat stands at it. A guard's drive ends within a tile of its
    /// spot, or beside it when a friend is in the way.
    static constexpr int kSeatTiles = 2;
    /// G88: where a wave sent to "enemy" looks when it knows nothing: the last enemy base it ever
    /// learned of, else the map's centre.
    static constexpr int kMapCentreTiles = kScoutGrid * kScoutAreaTiles / 2;

    /// G94, WHERE IS THAT COMING FROM (fog only). A combatant that took damage, with no enemy
    /// Seen and the one that hurt it still alive, goes to the place it was hurt from and SWEEPS
    /// OUT from there in square rings, counter-clockwise (see the class comment). All integers.
    static constexpr int kSearchRingTiles = 12; ///< ring r is r * 12 tiles out (Chebyshev)
    static constexpr int kSearchRings = 3;      ///< 12, 24, 36: past a radar's 40 with the unit
    static constexpr int kSearchSlots = 8;      ///< a ring: 4 corners and 4 edge middles
    static constexpr int kSearchLegs = 1 + kSearchRings * kSearchSlots; ///< the hurt place + rings
    static constexpr sim::Tick kSearchTicks = 4500;   ///< the whole search: 150 s, then it gives up
    static constexpr sim::Tick kSearchLegTicks = 450; ///< one leg: 15 s, then on to the next
    static constexpr sim::Tick kSearchWoundTicks = 300; ///< a wound older than 10 s starts nothing
    static constexpr int kSearchArriveTiles = 2;        ///< a leg is done within this of its goal
    static constexpr int kSearchNewTiles = 8;           ///< hurt this far from the centre: "new"

    explicit ScriptedCommander(std::uint32_t period_ticks = 30) noexcept;
    void think(const sim::Observation& observation, std::vector<sim::Order>& out) override;
    /// Whether `think` does anything at `tick`: so a caller can skip building an observation nobody
    /// would read. A period of zero means "never": there is no tick it is a multiple of.
    [[nodiscard]] bool thinks_at(sim::Tick tick) const noexcept {
        return period_ticks_ != 0 && tick % period_ticks_ == 0;
    }

    /// Binds a script to the units of the side, as the tick-0 observation shows them: the wave
    /// units are the LAST ones the side spawned (`skirmish` puts them after everything else), in
    /// the order the waves are written. An empty script leaves the commander unscripted.
    void set_script(const sim::Script& script, const sim::Observation& opening);

    /// G81: A NEW SCRIPT, MID-BATTLE. Called between ticks (before `think` of tick `now.tick`),
    /// and the new script governs that very think. The rules, all frozen:
    ///   - a wave already SENT becomes a RECORD (G174): its units keep the orders they have, and
    ///     its name stays resolvable, so the new script's `after` may name it (the sent tick is
    ///     real) and `wave_lost` may ask after its units. It claims nobody and sends nobody again,
    ///     whatever `every` it had. A wave of the same name in the new script is a new wave, with
    ///     its own clock; `after` means that one when it is written earlier;
    ///   - a wave NOT yet sent is dropped. Its living units, and those a sent `built` wave had
    ///     claimed and not let go, are HELD again; the new script's waves take their units
    ///     from those, in the order written, each unit asked for by KIND (a wave of "tank, scout"
    ///     takes the first held tank and the first held scout), and a repeating wave then takes
    ///     every other built one of its kinds. A reload creates no unit: a wave asking for more
    ///     than is held is sent short, and the shortfall is returned. Held units no new wave wants
    ///     defend where they stand;
    ///   - G170: EVERY UNIT NOBODY OWNS NOW IS IN THE RESERVE -- the survivors of the waves just
    ///     retired, the units of holds and task groups that are gone -- and keeps the order it has
    ///     until something claims it: a reload recalls nobody. The new plan's holds and groups may
    ///     claim any of them, its built waves any built one that is not out in the field. A task
    ///     group of the same name, and a hold at the same point, keep the units that fit; a group
    ///     that was out is at home again, so what is left of it goes to the new plan's `home`;
    ///   - G128: the economy follows what the plan WROTE. No `[script.economy]` table keeps the
    ///     live economy (deploy site, mine, build list) as it is; a table replaces it whole, so
    ///     `build = []` stops the producer queue; and the trace says which, once;
    ///   - G169: `[script.maintain]` likewise, by itself: no table keeps the live minimums, a table
    ///     replaces them whole, an empty one stops them;
    ///   - an `at` that is already past is sent at this very think, not skipped;
    ///   - G174: `delay` with no `after` counts from `now.tick`, the tick the script goes live
    ///     (from the opening's, tick 0, in `set_script`);
    ///   - an `after` names a wave written earlier in the NEW script, else a wave already sent; a
    ///     name that is neither refuses the reload (nothing changes) and says which.
    /// Returns an empty string and sets `unfilled` on success; otherwise the reason, the commander
    /// untouched.
    [[nodiscard]] std::string reload(const sim::Script& script, const sim::Observation& now,
                                     int* unfilled = nullptr);

    /// G81: the names of the waves already sent, which a reloaded script may come `after`.
    [[nodiscard]] std::vector<std::string> sent_wave_names() const;

    /// G83: WHAT THE COMMANDER PLANS, read-only, for the situation report. It copies state and
    /// changes none: reading it cannot move a battle.
    struct PlanWave {
        std::string name{};
        bool sent{false};
        /// The tick it is (or was) due: `at`, a lone `delay` after its plan went live, or its
        /// predecessor's real sent tick plus `delay`; absent while it comes `after` a wave not yet
        /// sent.
        std::optional<sim::Tick> due{};
        std::string after{}; ///< the predecessor's name, empty for an `at` or a `delay` alone
        std::string to{};    ///< a point's name, or "enemy"
        bool built{false};
        /// Its own units alive (held, or sent: a built wave, claimed so far). G170: with a `who`,
        /// the group's, until it is sent.
        std::size_t units{};
        std::string who{}; ///< G170: the task group it sends, empty for none
        std::string why{}; ///< G170: its author's one line, empty for none
    };
    struct PlanHold {
        std::string at{};     ///< the point's name
        std::string from{};   ///< the wave it waits for, empty for none
        std::size_t slots{};  ///< how many units it asks for
        std::size_t filled{}; ///< how many of those are alive and claimed
        bool active{false};   ///< its orders have gone out (its `from` wave, if any, was sent)
        std::vector<sim::UnitId> units{}; ///< G170: those units
        /// G172: how many of them stand at their seats: within `kSeatTiles`, a turret with its gun
        /// up.
        std::size_t standing{};
    };
    /// G170: a task group as it stands.
    struct PlanGroup {
        std::string name{};
        std::size_t slots{};              ///< how many units it asks for
        std::vector<sim::UnitId> units{}; ///< its living members, in slot order
        bool out{false};                  ///< a wave has sent it: it is not refilled
    };
    /// G171: one minimum of `[script.maintain]`, and how many STAND, in either form (`asset_kind`);
    /// what is queued is not one yet, as in the trace.
    struct PlanMinimum {
        sim::UnitKind kind{};
        int have{};
        int want{};
        sim::WeaponId weapon{}; ///< G199: the gun they carry, none the kind's own
    };
    struct Plan {
        bool scripted{false};
        std::vector<PlanHold> holds{};
        std::vector<PlanGroup> groups{};
        std::vector<PlanMinimum> maintain{}; ///< G171: in written order
        /// G171: the side's units that nothing owns (`owner_of`), counted as the cap counts
        /// (`is_commandable`): a building is in no reserve.
        std::size_t reserve{};
        std::vector<sim::ScriptPoint> points{};
        std::vector<PlanWave> waves{};
        sim::ScriptEconomy economy{};
        int deploy_tries{};
        bool deploy_gave_up{};
    };
    [[nodiscard]] Plan plan(const sim::Observation& observation) const;

    /// G175: WHAT THE LIVE PLAN HAS DONE, for the manager: its own waves, never an earlier plan's.
    struct PlanEvents {
        std::size_t sent{}; ///< its waves that have gone
        std::size_t lost{}; ///< of those, the ones that sent units and have none alive now
        bool done{false};   ///< `plan_done`, as the last think judged it
    };
    [[nodiscard]] PlanEvents plan_events(const sim::Observation& observation) const;

    /// G170: WHO OWNS A UNIT. One of the live plan's holds, task groups or waves that named
    /// `units`; or nobody, and then it is in THE RESERVE. A wave an earlier plan sent owns nobody.
    struct Owner {
        enum class What : std::uint8_t { Reserve, Hold, Group, Wave };
        What what{What::Reserve};
        std::size_t index{}; ///< which hold, group or wave, in the commander's lists
        [[nodiscard]] bool reserve() const noexcept { return what == What::Reserve; }
    };
    /// THE ONE ANSWER: every claim asks it first, and every order below is given by it.
    [[nodiscard]] Owner owner_of(sim::UnitId unit) const;
    /// How many of them list `unit`. Never more than one: that is what the tests assert.
    [[nodiscard]] std::size_t owner_count(sim::UnitId unit) const;

    /// G82: how many times a recycler may be sent to its deploy site before the commander
    /// stops asking.
    static constexpr int kDeployTries = 3;
    /// G82: the commander has asked `kDeployTries` times and the recycler is still on wheels.
    [[nodiscard]] bool deploy_gave_up() const noexcept { return deploy_gave_up_; }
    /// G82: how many times the deploy order has been issued so far.
    [[nodiscard]] int deploy_tries() const noexcept { return deploy_tries_; }
    /// G90: WHY NOTHING HAPPENED. With a stream set, every think of a scripted commander writes
    /// one plain line per script thing -- each wave, each hold, the economy's deploy, mine and
    /// build -- saying what it is waiting for, in the order the script wrote them, integers only:
    ///     [4140] wave "the flank" after "first probe" blocked: that wave has not started
    /// The reasons are the ones `think_scripted` and `think_economy` themselves stored when they
    /// decided (the trace re-derives nothing). A thing that has reached its end (a wave sent, a
    /// wave whose units all died, a hold full, the recycler deployed) says so ONCE. A reload and a
    /// refused reload are noted (`trace_note`). Null (the default) writes nothing; the stores the
    /// decisions make for it are a few integers a think, read by nothing else, so the orders of a
    /// battle are the same with the trace on or off. The stream outlives the commander.
    void set_trace(std::ostream* trace) noexcept { trace_ = trace; }
    /// G90: one free-standing line at `tick` (a refused reload: the file is not the live script).
    void trace_note(sim::Tick tick, std::string_view text) const;

    /// G87: the unit now scouting (value 0: none) and the area it is bound for (-1: none).
    [[nodiscard]] sim::UnitId scout_unit() const noexcept { return scout_; }
    [[nodiscard]] int scout_goal() const noexcept { return scout_goal_; }

private:
    struct WaveState {
        std::string name{};
        std::vector<sim::UnitId> ids{};
        sim::Tick at{};
        int after{-1}; ///< index of the wave this one follows, -1 for a tick known at loading
        sim::Tick delay{};
        bool to_enemy{false};
        sim::Fixed x{};
        sim::Fixed y{};
        bool sent{false};
        sim::Tick sent_tick{};
        std::string to{}; ///< G83: the destination as written, for the report
        std::string after_name{};
        // G82: a wave sourced from what the producers make.
        bool built{false};
        sim::Tick every{};
        sim::Tick next_send{};
        std::vector<sim::UnitKind> kinds{};  ///< the kinds it claims, as written
        std::vector<sim::UnitId> released{}; ///< claimed units already let go (repeating waves)
        // G90: why the last think did not send it (stored where that was decided), and what the
        // trace has already said once.
        enum class Why : std::uint8_t {
            None,
            At,
            AfterNotStarted,
            AfterDelay,
            NoUnits,
            SeenNothing,    // G95: no human unit is Seen
            SeenRemembered, // G95: none Seen, some only remembered (Stale)
            SeenCooldown,   // G95: Seen, but another sighting's wave went less than a cooldown ago
            NotCounted,     // G127, G162: what it counts has not happened since it was loaded
            LostNobodySent, // G162: the wave it names went with no unit, so it cannot be lost
            LostAlive,      // G162: the wave it names has units alive (`lost_alive`)
            LostBefore,     // G162: the wave it names was lost before this one was loaded
            PlanWave,       // G162: a wave of the plan has not gone
            PlanHold,       // G162: a hold of the plan is not standing
            PlanMoving      // G162: something the plan sent is moving, or was a think ago
        };
        Why why{Why::None};
        sim::Tick due_tick{}; ///< At / AfterDelay / SeenCooldown: the tick it waits for
        /// G95/G127/G162: what sends it -- a clock (`Tick`) or a cause.
        sim::WaveWhen when{sim::WaveWhen::Tick};
        /// G127: the count its cause reads (`cause_count`) when the wave was loaded; it is due once
        /// the count has grown past this. G162: for `wave_lost`, how many units of the wave it
        /// names had been sent, if all of them were dead by then; zero if not.
        std::uint32_t mark{};
        std::size_t lost_alive{}; ///< G162: LostAlive: how many
        /// G162: `wave_lost` / `plan_done`: it has happened. Kept, because either may stop being so
        /// (the lost wave sends again) while a built wave still has no unit to go with.
        bool happened{false};
        [[nodiscard]] bool caused() const noexcept { return when != sim::WaveWhen::Tick; }
        /// Whether `after` names a wave: one it follows by the clock, or (G162) one to be lost.
        [[nodiscard]] bool names_wave() const noexcept {
            return !caused() || when == sim::WaveWhen::WaveLost;
        }
        /// G162: the units it has let go. A built wave's `ids` may hold more, waiting.
        [[nodiscard]] const std::vector<sim::UnitId>& sent_ids() const noexcept {
            return built ? released : ids;
        }
        bool told_sent{false};
        bool told_dead{false};
        // G170
        std::string who{};     ///< the task group it sends, as written; `ids` is whom it has sent
        int group{-1};         ///< that group in `groups_`, -1 for none
        std::string because{}; ///< the plan's `why`, for the trace and the report alone
        std::size_t went{};    ///< of a group: how many went at its last sending ...
        std::size_t asked{};   ///< ... of how many slots
        sim::Tick went_tick{}; ///< ... and when
        bool retired{false};   ///< an earlier plan's: a record that owns and steers nobody
        /// Whether `unit`, one of `ids`, has not been let go yet.
        [[nodiscard]] bool holds_back(sim::UnitId unit) const;
    };
    /// G84: a hold's bound state. `ids` has one entry per slot (an id of zero is a slot not
    /// filled).
    struct HoldState {
        std::string at{};
        std::string from{};
        std::vector<sim::HoldSeat> seats{}; ///< G151: where each slot's unit goes: never one point
        std::vector<sim::UnitKind> kinds{};
        std::vector<sim::UnitId> ids{};
        std::vector<std::uint32_t> ordered{}; ///< ids already given their one order here
        // G90
        bool point_found{true}; ///< `at` named a point of the script when it was bound
        std::string sent_now{}; ///< the orders given this think, for the trace line
        bool told_full{false};
    };
    /// G170: one slot of a task group.
    struct Member {
        sim::UnitId id{}; ///< zero: nobody
        sim::Fixed x{};   ///< its place at home: its seat, or with no home where it was claimed
        sim::Fixed y{};
        bool posted{false}; ///< it has been sent there: once
    };
    struct GroupState {
        std::string name{};
        std::vector<sim::UnitKind> kinds{};
        std::vector<Member> members{};      ///< one per entry of `kinds`
        std::vector<sim::HoldSeat> seats{}; ///< the same, at `home`; empty with no home
        int out{-1};        ///< the wave whose errand it is on; -1 at home, where it is refilled
        std::string told{}; ///< the trace's last line about it: said again only on change
    };
    /// G170: WHAT A RESERVE UNIT WAS LAST TOLD, by the owner a reload took it from. It keeps that
    /// order until something claims it, and is given it again after a search (G94).
    struct Errand {
        sim::UnitId unit{};
        bool to_enemy{false}; ///< it attacks the nearest, every think; otherwise it guards (x, y)
        sim::Fixed x{};
        sim::Fixed y{};
        bool sent{false}; ///< a wave sent it: it is in the field, not standing at a post
    };
    struct Claim {
        sim::UnitId scavenger{};
        std::size_t pool{};
    };
    struct Home {
        sim::UnitId unit{};
        std::int32_t x{};
        std::int32_t y{};
    };
    void think_scripted(const sim::Observation& observation, std::vector<sim::Order>& out);
    /// G162: whether a wave with a cause (`WaveState::caused`) is due now; stores its `why`.
    [[nodiscard]] bool cause_due(WaveState& wave, const sim::Observation& observation) const;
    [[nodiscard]] bool sighting_due(WaveState& wave, const sim::Observation& observation) const;
    /// G162: what the waves called `name` have sent, and how many of those live.
    struct Sent {
        bool went{false};
        std::uint32_t units{};
        std::uint32_t alive{};
    };
    [[nodiscard]] static Sent sent_by(const std::vector<WaveState>& waves, const std::string& name,
                                      const sim::Observation& observation);
    /// G162: `mark` for a `wave_lost` wave loaded now, beside `waves`.
    static void mark_loss(WaveState& wave, const std::vector<WaveState>& waves,
                          const sim::Observation& now);
    /// G162: what keeps the plan from being done at this instant; `None`: nothing.
    [[nodiscard]] WaveState::Why plan_lack(const sim::Observation& observation) const;
    [[nodiscard]] bool waits_for_plan(const WaveState& wave) const;
    [[nodiscard]] bool sent_is_moving(const sim::Observation& observation) const;
    void think_economy(const sim::Observation& observation, std::vector<sim::Order>& out);
    void think_build(const sim::Observation& observation, std::vector<sim::Order>& out);
    /// G169: what the side has of each kind (`asset_kind`), by kind.
    /// G199: by kind AND gun (`slot_of`), so a rocket turret is never one of the two with guns.
    static constexpr std::size_t kStockSlots
        = static_cast<std::size_t>(sim::kUnitKindCount) * sim::kWeaponCount;
    struct Stock {
        std::array<int, kStockSlots> living{};
        std::array<int, kStockSlots> queued{}; ///< in its queues, this think's included
        std::array<int, kStockSlots> unpaid{}; ///< of those, still waiting for their scrap
    };
    [[nodiscard]] static Stock stock_of(const sim::Observation& observation);
    /// G169: what the minimums ask of one idle producer.
    struct Ask {
        enum class What : std::uint8_t {
            Kept, ///< no line is short: the list may run
            Wait, ///< an earlier line is waiting for scrap: nothing may be ordered
            Build ///< a unit of `line`
        };
        What what{What::Kept};
        sim::ScriptMinimum line{};
    };
    [[nodiscard]] Ask ask_minimums(const sim::Observation& observation, const Stock& stock) const;
    /// G169: notes for the trace which line is not kept yet, and what it waits for.
    void note_minimums(const sim::Observation& observation, const Stock& stock, bool producer);
    /// G87: fog only. Notes what our radars reach, picks and steers the scout; returns it (id 0:
    /// none) so the caller leaves it out of the attack and guard rules this think.
    [[nodiscard]] sim::UnitId think_scout(const sim::Observation& observation,
                                          std::vector<sim::Order>& out);
    [[nodiscard]] int best_area(const sim::Observation& observation,
                                const sim::UnitView& scout) const;
    [[nodiscard]] bool on_mission(sim::UnitId unit) const;
    void claim_built(const sim::Observation& observation);
    /// Holds and task groups, whose places are seated together so that no two share one. A hold at
    /// the same point as before, and a group of the same name, keep the living units that fit.
    void bind_posts(const sim::Script& script, const sim::Observation& now);
    static void keep_hold(HoldState& hold, const HoldState& old, const sim::Observation& now);
    static void keep_group(GroupState& group, const GroupState& old, const sim::Observation& now);
    void fill_holds(const sim::Observation& observation);
    void fill_groups(const sim::Observation& observation);
    /// G84: the hold `unit` fills, or null.
    [[nodiscard]] HoldState* hold_of(sim::UnitId unit);
    /// G170: every live owner that lists `unit` is counted; the first is the answer.
    [[nodiscard]] Owner find_owner(sim::UnitId unit, std::size_t& count) const;
    /// G170: the reserve unit of `kind` with the lowest id, or null.
    [[nodiscard]] const sim::UnitView* lowest_reserve(const sim::Observation& observation,
                                                      sim::UnitKind kind) const;
    /// G170: `unit` leaves the reserve: what it was told before is over. The caller lists it.
    void claim(sim::UnitId unit, Owner::What by);
    [[nodiscard]] const Errand* errand_of(sim::UnitId unit) const;
    [[nodiscard]] static Errand errand_from(const WaveState& wave, sim::UnitId unit);
    /// G170: every living unit's order as the plan now ending left it, for `errands_`.
    void keep_errands(const sim::Observation& now);
    /// G170: the wave whose errand `unit` is on or waits for, or null.
    [[nodiscard]] const WaveState* wave_of(const Owner& owner) const;
    /// Whether `unit` is kept for a moment that has not come.
    [[nodiscard]] bool held_back(const Owner& owner, sim::UnitId unit) const;
    [[nodiscard]] bool awaits_wave(std::size_t group) const;
    void send_group(WaveState& wave, std::size_t index, const std::vector<sim::UnitId>& ready,
                    sim::Tick tick);
    [[nodiscard]] static bool at_seat(const sim::UnitView& unit, const sim::HoldSeat& seat);
    [[nodiscard]] bool hold_active(const HoldState& hold) const;
    void bind_economy(const sim::Script& script, bool keep);
    void trace_reload(const sim::Script& script, sim::Tick tick, bool had_minimums) const;
    [[nodiscard]] WaveState make_wave(const sim::Script& script, const sim::ScriptWave& wave,
                                      const sim::Observation& now) const;
    [[nodiscard]] bool already_ordered(sim::UnitId unit) const;
    void note_base(const sim::Observation& observation);
    // G94
    struct SearchMemo {
        std::uint32_t id{};
        std::uint16_t hp{};
        bool wounded{false}; ///< hurt, and not yet answered
        sim::Tick wound_tick{};
        std::int32_t wound_x{};
        std::int32_t wound_y{};
        std::uint32_t shooter{}; ///< the enemy that hurt it, 0: not known
        bool searching{false};
        std::int32_t cx{};
        std::int32_t cy{};
        sim::Tick start{};
        int leg{-1};
        sim::Tick leg_tick{};
        std::int32_t tx{}; ///< the leg's goal
        std::int32_t ty{};
        int still{0}; ///< consecutive thinks the unit has stood motionless on this leg
    };
    void note_wounds(const sim::Observation& observation);
    /// G124: a unit its stance moves (`sim::posture_governs`): true when a wave or a hold has it,
    /// so the script's own orders reach it below; one held for its moment is first told to Stop,
    /// once. False: the stance has it and the commander gives it nothing.
    [[nodiscard]] bool think_script_claim(const sim::UnitView& unit, std::vector<sim::Order>& out);
    /// Fog only. True when the unit is on a search this think (its orders are given here).
    [[nodiscard]] bool think_search(const sim::Observation& observation, const sim::UnitView& unit,
                                    std::vector<sim::Order>& out);
    void end_search(SearchMemo& memo, const sim::Observation& observation, std::string_view why);
    void trace_things(const sim::Observation& observation);
    /// Each returns the line to write ("" when the thing has nothing new to say).
    [[nodiscard]] std::string wave_line(WaveState& wave, const sim::Observation& observation);
    [[nodiscard]] std::string hold_line(HoldState& hold, const sim::Observation& observation);
    [[nodiscard]] std::string group_line(GroupState& group) const;
    void trace_economy(const sim::Observation& observation);
    void trace_maintain(const sim::Observation& observation);
    [[nodiscard]] std::ostream& trace_at(sim::Tick tick) const;

    std::uint32_t period_ticks_;
    bool scripted_{false};
    std::vector<WaveState> waves_{};
    // G95: the tick the last wave went out ON A SIGHTING (the cooldown's clock), when one has.
    bool seen_fired_{false};
    sim::Tick seen_fired_tick_{};
    // G162: `plan_lack` at the last think, and whether it found nothing at the one before.
    WaveState::Why plan_lack_{WaveState::Why::PlanMoving};
    bool plan_rested_{false};
    std::vector<Home> homes_{};
    std::vector<std::uint32_t> ordered_{};    ///< ids given their one GuardAt
    std::vector<std::uint32_t> responding_{}; ///< G88: guards out answering a known enemy
    std::vector<SearchMemo> memos_{};         ///< G94: by unit id, ascending
    std::vector<std::uint32_t> stilled_{};    ///< G124: postured units told to Stop for a wave
    std::int32_t last_base_x_{kMapCentreTiles};
    std::int32_t last_base_y_{kMapCentreTiles};
    // G82
    sim::ScriptEconomy economy_{};
    std::vector<sim::ScriptMinimum> maintain_{}; ///< G169
    std::vector<sim::ScriptPoint> points_{};     ///< G83: the script's named points, for the report
    bool has_site_{false};
    std::int32_t site_x_{};
    std::int32_t site_y_{};
    int deploy_tries_{0};
    bool deploy_gave_up_{false};
    bool deploy_done_{false};
    std::size_t next_build_{0};
    std::vector<Claim> claims_{};
    std::vector<HoldState> holds_{};       ///< G84
    std::vector<GroupState> groups_{};     ///< G170: in written order
    std::vector<Errand> errands_{};        ///< G170: reserve units only
    std::vector<std::uint32_t> opening_{}; ///< every id the side opened with
    std::vector<std::uint32_t> seen_{};    ///< built units already matched against the waves
    // G87: when each area was last in our radar (never: far in the past); the scout and its goal.
    std::vector<std::int64_t> covered_{};
    sim::UnitId scout_{};
    int scout_goal_{-1};
    sim::Tick goal_tick_{};
    // G90: the trace, and what the economy's decisions leave for it.
    std::ostream* trace_{nullptr};
    int version_{1};
    bool told_deploy_done_{false};
    bool deploy_idle_recycler_{false};
    int mine_idle_{0};  ///< idle scavengers this think
    int mine_sent_{0};  ///< of those, sent to a pool
    int build_idle_{0}; ///< producers that were eligible this think
    int build_busy_{0}; ///< producers whose queue held an entry
    bool build_no_fit_{false};
    sim::UnitKind build_kind_{sim::UnitKind::Tank};
    bool build_ordered_{false};
    bool build_capped_{false}; ///< G132: the side holds `kMaxSideUnits`: no build is ordered
    bool told_capped_{false};  ///< G132: the trace has said so for this crossing
    // G169: the first line whose units do not all stand yet, and why.
    enum class MinimumWhy : std::uint8_t {
        Kept,
        KeptButPassed, ///< all but a kind the store cannot hold
        Capped,
        NoProducer,
        Scrap, ///< in a queue, and the bank cannot pay for it yet
        Building,
        Producer ///< in no queue: the producers are at something else
    };
    MinimumWhy minimum_why_{MinimumWhy::Kept};
    sim::ScriptMinimum minimum_{};
    int minimum_living_{0};
    bool build_withheld_{false};             ///< the list had a producer and waited for a minimum
    std::string told_minimum_{};             ///< the last line said: said again only on change
    std::vector<std::size_t> told_passed_{}; ///< slots said to be dearer than the store
};

} // namespace protekt::ai

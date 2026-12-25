#pragma once

#include <cstdint>
#include <vector>

#include "protekt/sim/commander.hpp"
#include "protekt/sim/units.hpp"

/// A commander that decides from the state of the battlefield rather than from a script.
///
/// The scripted opponent attacks whatever is nearest, from any distance, at any health -- so its
/// tanks walk the length of the map one at a time and leave the base undefended. This decides from
/// what a unit can actually see, how hurt it is, and what it is supposed to be guarding.
///
/// Two rules shape it.
///
/// **Decisions are integers.** The AI needs a total order over a handful of options, not physical
/// accuracy, and integer arithmetic keeps every tie-break exact: two runs of the same battle cannot
/// disagree about which of two equidistant enemies dies first. No floats anywhere in a decision.
///
/// **Posture is a gate, not a tug of war.** A hurt tank withdraws; it does not weigh withdrawing
/// against shooting and lose because an enemy happens to be close. If the two competed on one
/// scale, the retreat threshold in the tuning would not describe the behaviour, and a constant
/// nobody can read off the outcome is a constant nobody can tune.
namespace protekt::ai {

/// What a unit means to do this cycle. Named and exposed, because an unused selling point is an
/// untestable one: "why is that tank going home?" is answerable only if the reason is a value
/// somebody can read.
enum class Intent : std::uint8_t {
    Hold = 0,       ///< nothing to do: keep the post, keep firing
    Engage = 1,     ///< attack the target it has chosen
    Reposition = 2, ///< nothing to shoot at: go back to the base area. Also a step aside to get a
                    ///< line to a target the terrain hides (`target` is kept).
    Retreat = 3,    ///< hurt: withdraw to the nearest service bay or truck, whatever is in front of
                    ///< it (its own spot when the side has neither)
    Advance = 4,    ///< nothing in range and a war to go to: close the distance. Also a target in
                    ///< range with no line to it and no step aside that gives one.
    Mend = 5, ///< a service truck with nothing to do: drive to the nearest hurt friend (`target`)
};
inline constexpr int kIntentCount = 6;

/// The numbers, in one place, because they are balance rather than logic. Whole tiles and hit
/// points.
struct UtilityTuning {
    int engage_range_tiles{14}; ///< what a tank will consider engaging
    int retreat_hp{20};         ///< at or below this, a tank withdraws
    int return_hp{80};          ///< the upper end of the withdraw band: below this, a tank that is
                                ///< already at a service bay or truck stays and keeps healing
    int station_radius_tiles{
        8};                  ///< how far from the base a tank will stray with nothing to shoot at
    int cycle_ticks{15};     ///< half a second at 30 Hz. Slow is the design, not a limitation.
    int advance_percent{50}; ///< how far along home->enemy-base a tank with nothing to shoot at
                             ///< will push. 50 stages both sides on the same midpoint, which is
                             ///< what makes two of these commanders actually meet.
    int sidestep_tiles{3};   ///< how far to step aside, per try, when the target is behind a rise
    int sidestep_reach{4};   ///< how many such steps, each farther than the last, to try
    // There is no `mend_hp`: a friend is worth a truck's trip below the line a unit is "still
    // healing" at (`return_hp`, capped at its own full health) -- the number that
    // already keeps a hurt unit at a service bay.
    int deploy_claim_ticks{1800}; ///< how long a pool stays spoken for once a scavenger is sent to
                                  ///< it (60 s): long enough to drive across the map and deploy
};

/// Which way a vehicle last moved: the facing the sim does not keep (a unit has a velocity, never a
/// heading). Remembered by the commander, exactly as the presentation layer remembers it, so a
/// vehicle that has stopped still points where it was going.
struct Facing {
    sim::UnitId unit{};
    std::int32_t vx{}; ///< Q16.16 tiles a tick
    std::int32_t vy{};
};

/// A pool this commander has sent a scavenger to, so it does not send a second while the first is
/// on its way.
struct DeployClaim {
    sim::UnitId scavenger{};
    int pool_x{};
    int pool_y{};
    sim::Tick tick{};
};

/// Whether `vehicle`, facing `facing`, POINTS AT the pool and can see it: the pool lies within the
/// vehicle's own radar (`sim::radar_radius_tiles`) and within `sim::kPointingConeDegrees` of the
/// line it faces -- the same cone as the player's assist. The ordering vehicle's perception is the
/// test, never the scavenger's. Integer arithmetic only: no float in a decision.
[[nodiscard]] bool vehicle_points_at(const sim::UnitView& vehicle, const Facing& facing,
                                     const sim::Pool& pool) noexcept;

/// One unit's decision, kept separate from the order it becomes: the interesting claims are about
/// the reason ("it withdrew because it was hurt"), and an order only ever shows the consequence.
struct Decision {
    sim::UnitId unit{};
    Intent intent{Intent::Hold};
    int x{}; ///< Reposition / Retreat: the tile it is heading for
    int y{};
    sim::UnitId target{}; ///< Engage, and a move made to get a line: what it intends to kill
    std::int32_t score{}; ///< the score that won, for a debug overlay and for the tests
};

/// What a unit is FOR, which decides how it moves. FRONTLINE units close on the enemy and fight
/// where the fight is: the tank and hover tank by definition, and the rocket tank because its 3x
/// damage at 5x the cooldown only pays when it is in the same fight as the tanks. A STANDOFF unit
/// (the mortar bike) fights from the edge of its own range, never closes past it, and needs no
/// line because its shell lobs. It does not stand there either: the sim has a bike that is engaging
/// move to another spot after every shot. None: a turret or factory -- a post, not a soldier.
enum class Role : std::uint8_t { None = 0, Frontline = 1, Standoff = 2 };

[[nodiscard]] Role role_of(sim::UnitKind kind) noexcept;

/// Combatants fight, retreat, hold and obey; this is the gate. Frontline-vs-standoff is the
/// behaviour that differs.
[[nodiscard]] bool is_combatant(sim::UnitKind kind) noexcept;

/// How dangerous a kind is. Tanks shoot back and move; factories do neither.
[[nodiscard]] int threat_of(sim::UnitKind kind) noexcept;

/// What a unit is worth shooting, from `self`'s tile. Higher is better; ties are broken by the
/// caller keeping the first best, and the observation is ordered by unit id, so ties go to the
/// lower id. `100 * threat - 5 * distance`, so a tank twelve tiles away beats the factory next to
/// you.
[[nodiscard]] std::int32_t score_engage(const sim::UnitView& self,
                                        const sim::UnitView& enemy) noexcept;

/// Squared Euclidean distance in whole tiles. Squared, because a comparison is all that is needed
/// and a square root would introduce a rounding the tie-breaks then depend on.
[[nodiscard]] std::int64_t distance_squared(const sim::UnitView& a,
                                            const sim::UnitView& b) noexcept;

/// The base a side falls back to: its lowest-id living factory, or nullptr if it has none left.
[[nodiscard]] const sim::UnitView* home_factory(const sim::Observation& observation) noexcept;

/// G155: THE PLACE A HURT UNIT IS MENDED: the nearest service bay (a finished one) or service truck
/// of its own side (`sim::is_mender`), never itself, ties to the lower id; nullptr when the side
/// has neither. A factory is not one.
[[nodiscard]] const sim::UnitView* nearest_mender(const sim::UnitView& self,
                                                  const sim::Observation& observation) noexcept;

/// G155: whether `unit` stands within `mender`'s mending reach (`kRepairRadiusTiles` of a bay,
/// `kServiceRepairRadiusTiles` of a truck).
[[nodiscard]] bool in_mending_reach(const sim::UnitView& mender,
                                    const sim::UnitView& unit) noexcept;

/// `home_factory` for the other side: its lowest-id living factory, or nullptr. A commander that
/// cannot name the enemy's base cannot go there, and an opponent that never leaves its own half
/// never fights -- measured, before this existed: 0 shots in 2400 ticks with a utility commander on
/// each side, because neither of them ever closed the distance.
[[nodiscard]] const sim::UnitView* enemy_factory(const sim::Observation& observation) noexcept;

/// The enemy worth attacking, or nullptr if there is none in range. Posture is decided elsewhere;
/// this only answers "which one".
[[nodiscard]] const sim::UnitView* choose_target(const sim::UnitView& self,
                                                 const sim::Observation& observation,
                                                 const UtilityTuning& tuning) noexcept;

/// The most hit points a unit of `kind` is asked to have before it counts as mended: `return_hp`,
/// capped at the kind's own full health (a mortar bike is built at 40, and an absolute 80 would
/// read it as forever hurt). Below it, a unit at a bay or truck stays and heals, and a unit
/// anywhere is worth a service truck's trip. One definition for both.
[[nodiscard]] int topped_up_hp(sim::UnitKind kind, const UtilityTuning& tuning) noexcept;

/// The friend an idle `truck` should be sent to, or nullptr: the NEAREST (lower id on a tie) other
/// unit of its side, inside the truck's own radar, hurt below `topped_up_hp`, and not already in
/// reach of a service bay of the side's (it is being healed there). Nothing for a truck that
/// holds an order: it finishes its patient, it does not trade up.
[[nodiscard]] const sim::UnitView* choose_patient(const sim::UnitView& truck,
                                                  const sim::Observation& observation,
                                                  const UtilityTuning& tuning) noexcept;

/// The whole decision for one unit, in one pure function, so the policy can be read without reading
/// the loop that applies it.
[[nodiscard]] Decision decide(const sim::UnitView& self, const sim::Observation& observation,
                              const UtilityTuning& tuning) noexcept;

/// The utility opponent. Deterministic: same observation in, same decisions out, no hidden state
/// beyond the tuning and the last decisions it reported.
class UtilityCommander final : public sim::ICommander {
public:
    explicit UtilityCommander(UtilityTuning tuning = {}) noexcept;

    void think(const sim::Observation& observation, std::vector<sim::Order>& out) override;

    /// What it decided last time it thought, whether or not the decision became an order. An AI
    /// that can only be observed through its orders cannot be debugged.
    [[nodiscard]] const std::vector<Decision>& decisions() const noexcept;

    [[nodiscard]] const UtilityTuning& tuning() const noexcept;

private:
    /// ENEMY-SIDE POOL DEPLOYMENT. Any enemy vehicle pointing at a free pool it can see sends a
    /// scavenger to deploy there -- unless the side has litter worth collecting in reach. The
    /// player's side is never touched: its scavengers deploy on the player's command and only then.
    void deploy_scavengers(const sim::Observation& observation, std::vector<sim::Order>& out);
    void remember_facings(const sim::Observation& observation);

    UtilityTuning tuning_{};
    std::vector<Decision> decisions_{};
    std::vector<Facing> facings_{};
    std::vector<DeployClaim> claims_{};
};

} // namespace protekt::ai

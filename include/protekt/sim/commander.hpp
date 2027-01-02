#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "protekt/sim/orders.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/side_tally.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/sim/volume.hpp"

namespace protekt::sim {

class Sim;

/// What a commander is allowed to see. Deliberately a plain data snapshot rather than the sim
/// itself, so a commander cannot reach around behind the interface -- the human, the scripted
/// opponent and (later) the AI all get exactly this and nothing else.
struct UnitView {
    UnitId id{};
    UnitKind kind{};
    Side side{};
    std::int32_t x{};
    std::int32_t y{}; ///< tile-floor of the unit's fixed-point position
    std::uint16_t hp{};
    std::int32_t raw_x{}; ///< the same position in Q16.16, for questions the tile cannot answer
    std::int32_t raw_y{};
    bool mounted{true}; ///< `is_mounted` passed through: false only for a turret still redeploying
    std::int32_t raw_vx{}; ///< the velocity in Q16.16 tiles a tick: the direction a vehicle faces
    std::int32_t raw_vy{};
    /// `unit.stance == Stance::Idle`: it holds no order. The one fact about a unit's own errand a
    /// commander needs to avoid re-sending a truck that is already on its way to a patient. Last,
    /// and true by default, so a hand-built view is an idle unit.
    bool idle{true};
    /// G82: how many entries this unit's build queue holds, the one under way included -- a
    /// producer's own, so a commander may ask it of its OWN units and no other. Zero for every
    /// kind that has no queue. Last, and zero by default, so a hand-built view has an empty queue.
    std::uint8_t queued{};
    /// G124: the unit's posture (`posture.hpp`) -- for an OWN unit only; an enemy's view says
    /// `Stand`, because a side does not know what the other's file told its units. Last, and
    /// `Stand` by default, so a hand-built view stands.
    Posture posture{};
    /// G151: a building stood turned (`Unit::turned`): which way its footprint lies.
    bool turned{false};
    /// G155: a site still being built (`under_construction`): a service bay that mends nothing yet.
    bool building{false};
    /// G163: the unit's `target` (`target_choice.hpp`) -- for an OWN unit only, like `posture`.
    TargetChoice target_choice{};
    /// G168: THE WORK AN IDLE WORKER WOULD FIND BY ITSELF (`auto_work`) -- for an OWN unit only:
    /// the pool a scavenger would take, or the hurt friend a truck would mend. Neither for a unit
    /// on an errand, one he placed, one on `stand` and one its stance sends to work. Last, and
    /// empty by default, so a hand-built view has nothing to do.
    std::optional<Pool> free_pool{};
    UnitId patient{};
    bool keeps_wheels{};  ///< G168: `Unit::keeps_wheels`, for an own unit only
    bool taking_pool{};   ///< G168: a scavenger as good as spent: on its way to a pool, or posted
    bool order_refused{}; ///< G168: its last errand ended for want of a way there
    /// G169: WHAT THIS PRODUCER'S QUEUE HOLDS -- for an OWN unit only, like `posture`: the kinds of
    /// its first `queued` entries, in order, and whether the front one has started (it pays on the
    /// tick it starts, so one that has not is still waiting for its scrap). Last, and empty by
    /// default, so a hand-built view names nothing.
    std::array<UnitKind, kBuildQueueDepth> queue{};
    bool queue_started{};
    /// G199: THE GUN ON IT (`Unit::weapon`: none is its kind's own) and the guns its queue's
    /// entries are built with -- for an OWN unit only, like `posture`.
    WeaponId weapon{};
    std::array<WeaponId, kBuildQueueDepth> queue_weapons{};
};

struct Observation {
    Tick tick{};
    std::vector<UnitView> own{};
    std::vector<UnitView> enemy{};
    /// The ground, when the observer knows it: the seed that `sim::can_see` and
    /// `sim::tile_passable` answer from. Empty for a hand-built observation, and then nothing is
    /// hidden behind anything.
    std::optional<std::uint64_t> terrain{};
    /// The biometal pools and the litter on the ground, as the sim holds them: what a vehicle that
    /// can see them could tell its side.
    std::vector<Pool> pools{};
    std::vector<Scrap> scrap{};
    /// G82: THE OBSERVER'S OWN BANK -- the scrap the side has banked (`Sim::ore`) and the most its
    /// store holds now (`Sim::capacity`). Its own ledger, which a side may read as the player reads
    /// the gauge; the other side's is not here. Zero for a hand-built observation.
    std::uint16_t ore{};
    std::uint16_t capacity{};
    /// G86: THE KNOWLEDGE MODEL, as flags and NEVER as a filter. `enemy` is still every living
    /// enemy, true to the tick -- the sim stays honest -- and, when the model is on (`fog`),
    /// `sightings[i]` says what this side knows of `enemy[i]`: reached by one of its radars now
    /// (Seen), reached within `kSightMemoryTicks` and not since (Stale, its `remembered[i]` the
    /// place it was), or neither (Unseen). Both vectors are empty and `fog` false with the model
    /// off, so an observation is then exactly what it was. The VIEW filters; a commander that
    /// wants to be fair to the other side reads these (`known_enemies`).
    bool fog{false};
    std::vector<Sighting> sightings{};
    std::vector<UnitView> remembered{};
    /// G127: THE OBSERVER'S OWN HITS -- `Sim::hits_taken` for this side: how many times the other
    /// side has hit one of its units so far in the battle. A side knows when it is shot (nothing
    /// says by whom or where: that is the knowledge model's business). Zero for a hand-built one.
    std::uint32_t hits_taken{};
    /// G151: the rest of THE GROUND (`terrain`): the map's volumes, which stop a unit too tall for
    /// them. Empty for a hand-built one.
    std::vector<PlacedVolume> volumes{};
    /// G162: THE OBSERVER'S OWN EVENTS -- `Sim::tally` for this side: how often one of its
    /// producers finished a unit, one of its units died, and one of its buildings was hit. What its
    /// plan's `when` causes count, beside `hits_taken`. Zero for a hand-built one.
    SideTally tally{};
};

/// G86: the enemy units this observation's side KNOWS, as it knows them: every one when the model
/// is off; otherwise a Seen one as it is and a Stale one as it was when last reached; an Unseen one
/// is left out. In `enemy`'s order.
[[nodiscard]] std::vector<UnitView> known_enemies(const Observation& observation);

/// The one interface every commander implements: perception in, orders out. A human's input layer,
/// the scripted opponent and a future AI are interchangeable behind it.
///
/// It lives WITH THE SIM, not with any commander, because the sim is what calls it: `run_battle`
/// drives a battle through this interface, so the sim defines the contract it requires and the
/// implementations live above it (`ai/`, `cmd/`, `game/`). Declaring it in `ai/` put the dependency
/// the wrong way round -- `sim/observer.hpp` had to include the AI's header to name a parameter
/// type.
class ICommander {
public:
    virtual ~ICommander() = default;
    virtual void think(const Observation& observation, std::vector<Order>& out) = 0;

protected:
    // Copying or moving through the interface would slice the derived commander, so only the
    // derived classes may copy and move it.
    ICommander() = default;
    ICommander(const ICommander&) = default;
    ICommander& operator=(const ICommander&) = default;
    ICommander(ICommander&&) = default;
    ICommander& operator=(ICommander&&) = default;
};

/// Living units only, in ascending id order. The sim builds this -- it decides what a commander may
/// know -- which is why it is declared here and not in the AI's header.
[[nodiscard]] Observation observe(const Sim& sim, Side side);

/// How many of its own units the view's side has against the unit cap (G147): `side_unit_count`
/// asked of a view, whose `own` lists the living. The same `is_commandable`, so the two agree.
[[nodiscard]] constexpr int own_unit_count(const Observation& observation) noexcept {
    int count = 0;
    for (const UnitView& unit : observation.own) {
        count += is_commandable(unit.kind) ? 1 : 0;
    }
    return count;
}

} // namespace protekt::sim

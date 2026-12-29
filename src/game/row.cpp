#include "protekt/game/row.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "protekt/sim/spec.hpp"

namespace protekt::game {
namespace {

/// The building key a kind sits on, if it is one: `1` the deployed recycler, `2` the factory. Every
/// other kind is a vehicle, and vehicles sit only on F1..F10.
[[nodiscard]] std::optional<std::size_t> building_slot(sim::UnitKind kind) noexcept {
    switch (kind) {
    case sim::UnitKind::DeployedRecycler:
        return 1;
    case sim::UnitKind::Factory:
        return 2;
    case sim::UnitKind::Tank:
    case sim::UnitKind::Turret:
    case sim::UnitKind::HoverTank:
    case sim::UnitKind::MortarBike:
    case sim::UnitKind::RocketTank:
    case sim::UnitKind::Scavenger:
    case sim::UnitKind::Recycler:
    case sim::UnitKind::Scout:
    case sim::UnitKind::AssaultTank:
    case sim::UnitKind::Walker:
    case sim::UnitKind::Apc:
    case sim::UnitKind::Bomber:
    case sim::UnitKind::MslScout:
    case sim::UnitKind::Tug:
    case sim::UnitKind::Constructor:
    case sim::UnitKind::ServiceTruck:
    case sim::UnitKind::ServicePod:
    case sim::UnitKind::DeployedScavenger: // on no key at all: see `keyless`
    case sim::UnitKind::Power:             // a placed building: on no key either, see `keyless`
    case sim::UnitKind::RelayBunker:
    case sim::UnitKind::Armory:
    case sim::UnitKind::ServiceBay:
    case sim::UnitKind::GunTower:
    case sim::UnitKind::TrainingCentre:
    case sim::UnitKind::TechCentre:
    case sim::UnitKind::BomberBay:
    case sim::UnitKind::Kiln:
    case sim::UnitKind::GunSpire:
    case sim::UnitKind::Antenna:
    case sim::UnitKind::Dower:
    case sim::UnitKind::Stronghold:
    case sim::UnitKind::Jammer:
    case sim::UnitKind::PowerLung:      // a component, on no key at all: see `keyless`
    case sim::UnitKind::DeployedTurret: // a turret that is standing: it keeps its F key
        break;
    }
    return std::nullopt;
}

/// A kind selectable by NO key: the deployed scavenger (his correction, 2026-10-24: "there is no
/// key that can select the deployed scavenger"). Not a building key and not an F key, so it is
/// neither dealt a slot nor kept in one.
[[nodiscard]] bool keyless(sim::UnitKind kind) noexcept {
    return kind == sim::UnitKind::DeployedScavenger
           || kind == sim::UnitKind::PowerLung // N3: a component of a structure, never a unit to
                                               // select
           || (sim::is_placeable(kind)
               && kind != sim::UnitKind::Factory); // J3/K3: nothing selects a placed building yet
}

/// Whether the opening force keeps `kind` off the F keys: the buildings only. The undeployed
/// recycler is NOT here: it moves, it is selected by an F key until it deploys (and the headless
/// `--key` cannot press `1`), so it is a vehicle kind of its own at the start. Nor is the turret
/// (Harri, 2026-11-02): "all turrets should always appear under a function key".
[[nodiscard]] bool off_the_f_row_at_start(sim::UnitKind kind) noexcept {
    return building_slot(kind).has_value();
}

/// The first group slot holding nothing, or `end` when all ten keys are taken.
[[nodiscard]] std::array<RowSlot, kRowSlots>::iterator
first_empty_group(std::array<RowSlot, kRowSlots>& slots) {
    return std::find_if(slots.begin() + kRowFirstGroup, slots.end(), [](const RowSlot& slot) {
        return slot.units.empty() && slot.held_for.empty();
    });
}

[[nodiscard]] bool holds(const std::vector<sim::UnitId>& units, sim::UnitId id) {
    return std::find(units.begin(), units.end(), id) != units.end();
}

/// Whether any slot already holds `id`.
bool is_held(const std::array<RowSlot, kRowSlots>& slots, sim::UnitId id) {
    return std::any_of(slots.begin(), slots.end(), [id](const RowSlot& slot) {
        return std::find(slot.units.begin(), slot.units.end(), id) != slot.units.end();
    });
}

/// Whether a GROUP slot (F1..F10) holds `id`: the building keys are refilled from the sim every
/// frame and are not the player's to rearrange.
bool is_held_in_group(const std::array<RowSlot, kRowSlots>& slots, sim::UnitId id) {
    return std::any_of(slots.begin() + kRowFirstGroup, slots.end(), [id](const RowSlot& slot) {
        return std::find(slot.units.begin(), slot.units.end(), id) != slot.units.end();
    });
}

/// The batch id a producer's queue is building right now, or 0 when it is idle: its front entry's.
/// A shift run's is the token its gesture carried; a LONE build's is the id the sim numbered it
/// with (`sim::kFirstLoneBatch` and up), so a lone build is a batch of one and is held a key just
/// as a run is. A queue is one batch, so the front names it.
[[nodiscard]] std::uint32_t building_token(const sim::Unit& unit) noexcept {
    return unit.queue.count == 0 ? 0U : unit.queue.entries.at(0).batch;
}

/// The kind a key is OF: a turret is one machine, on its wheels or standing.
[[nodiscard]] sim::UnitKind key_kind(sim::UnitKind kind) noexcept {
    return kind == sim::UnitKind::DeployedTurret ? sim::UnitKind::Turret : kind;
}

/// Whether `slot` can hold `kind`: every unit in it, and every batch it is held for, is of it. An
/// empty key takes any.
[[nodiscard]] bool takes_kind(const sim::Sim& sim, const RowSlot& slot, sim::UnitKind kind) {
    const sim::UnitKind wanted = key_kind(kind);
    return std::all_of(slot.units.begin(), slot.units.end(),
                       [&sim, wanted](sim::UnitId id) {
                           const sim::Unit* unit = sim.find(id);
                           return unit == nullptr || !unit->alive || key_kind(unit->kind) == wanted;
                       })
           && std::all_of(
               slot.held_for.begin(), slot.held_for.end(),
               [wanted](const ComingBatch& coming) { return key_kind(coming.kind) == wanted; });
}

/// The units `slot` is promised: those still to come of every batch it is held for.
[[nodiscard]] std::size_t promised(const RowSlot& slot) {
    std::size_t units = 0;
    for (const ComingBatch& coming : slot.held_for) {
        units += coming.count;
    }
    return units;
}

[[nodiscard]] bool is_empty(const RowSlot& slot) {
    return slot.units.empty() && slot.held_for.empty();
}

/// Number the keys that have been opened since the last call, and forget the ones that are empty.
void number_openings(RowState& row) {
    for (std::size_t index = kRowFirstGroup; index < kRowSlots; ++index) {
        std::uint32_t& serial = row.opened.at(index);
        if (is_empty(row.slots.at(index))) {
            serial = 0;
        } else if (serial == 0) {
            serial = ++row.openings;
        }
    }
}

/// THE SEAT RULE (G186), for `count` vehicles of `kind` that go under one key: the OLDEST key that
/// is already of the kind and has room for all of them, else the first empty key, else null.
[[nodiscard]] RowSlot* seat_for(const sim::Sim& sim, RowState& row, sim::UnitKind kind,
                                std::size_t count) {
    number_openings(row);
    RowSlot* oldest = nullptr;
    std::uint32_t oldest_serial = 0;
    for (std::size_t index = kRowFirstGroup; index < kRowSlots; ++index) {
        RowSlot& slot = row.slots.at(index);
        const std::uint32_t serial = row.opened.at(index);
        if (serial != 0 && takes_kind(sim, slot, kind)
            && slot.units.size() + promised(slot) + count <= kRowKeyCapacity
            && (oldest == nullptr || serial < oldest_serial)) {
            oldest = &slot;
            oldest_serial = serial;
        }
    }
    if (oldest != nullptr) {
        return oldest;
    }
    const auto free_slot = first_empty_group(row.slots);
    return free_slot == row.slots.end() ? nullptr : &*free_slot;
}

/// The batches of `side` still being built, off its producers' queues, and last the one he is still
/// typing. (The sim numbers a lone build and a shift gesture its token, so no two producers share
/// one; were they to, it is one batch.)
[[nodiscard]] std::vector<ComingBatch> coming_batches(const sim::Sim& sim, sim::Side side,
                                                      const ComingBatch& reserved) {
    std::vector<ComingBatch> coming;
    const auto add = [&coming](const ComingBatch& more) {
        const auto same = std::find_if(coming.begin(), coming.end(), [&](const ComingBatch& other) {
            return other.batch == more.batch;
        });
        if (same == coming.end()) {
            coming.push_back(more);
        } else {
            same->count += more.count;
        }
    };
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side == side && unit.alive) {
            if (const std::uint32_t token = building_token(unit); token != 0) {
                add({token, unit.queue.entries.at(0).kind, unit.queue.count});
            }
        }
    }
    if (reserved.batch != 0) {
        add(reserved);
    }
    return coming;
}

/// The key held for `batch`, or null.
[[nodiscard]] RowSlot* key_held_for(std::array<RowSlot, kRowSlots>& slots, std::uint32_t batch) {
    const auto held
        = std::find_if(slots.begin() + kRowFirstGroup, slots.end(), [batch](const RowSlot& slot) {
              return std::any_of(slot.held_for.begin(), slot.held_for.end(),
                                 [batch](const ComingBatch& own) { return own.batch == batch; });
          });
    return held == slots.end() ? nullptr : &*held;
}

/// THE BATCH KEY (BATCH-PLATE), after the frame's units are seated: every batch still being built
/// keeps the key it has, and one that has none is given one by the seat rule, whole. A batch leaves
/// its key only for a key that takes ALL of it, and only while none of it stands there; or when its
/// key is full of built units, as a batch of more than ten makes it. With no key to give, its units
/// are seated as they arrive.
void hold_keys_for_batches(const sim::Sim& sim, RowState& row,
                           const std::vector<ComingBatch>& coming) {
    // Who was where, then every hold let go: what is given back below is this frame's.
    std::vector<RowSlot*> had;
    had.reserve(coming.size());
    for (const ComingBatch& batch : coming) {
        had.push_back(key_held_for(row.slots, batch.batch));
    }
    for (RowSlot& slot : row.slots) {
        slot.held_for.clear();
    }
    std::vector<ComingBatch> unplaced;
    for (std::size_t i = 0; i < coming.size(); ++i) {
        const ComingBatch& batch = coming.at(i);
        RowSlot* key = had.at(i);
        if (key != nullptr && key->units.size() < kRowKeyCapacity) {
            const bool started
                = std::any_of(key->units.begin(), key->units.end(), [&sim, &batch](sim::UnitId id) {
                      const sim::Unit* unit = sim.find(id);
                      return unit != nullptr && unit->batch == batch.batch;
                  });
            if (started || is_empty(*key)
                || key->units.size() + promised(*key) + batch.count <= kRowKeyCapacity) {
                key->held_for.push_back(batch);
                continue;
            }
        }
        unplaced.push_back(batch);
    }
    for (const ComingBatch& batch : unplaced) {
        RowSlot* key = seat_for(sim, row, batch.kind, batch.count);
        if (key == nullptr) { // no key takes it whole: the one with any room for its first
            key = seat_for(sim, row, batch.kind, 1);
        }
        if (key != nullptr) {
            key->held_for.push_back(batch);
        }
    }
    number_openings(row);
}

} // namespace

bool RowState::swap_driven(const sim::Sim& sim, sim::UnitId vacated, sim::UnitId entered) {
    const sim::Unit* left = sim.find(vacated);
    const bool needs_key = left != nullptr && left->alive && !keyless(left->kind)
                           && !building_slot(left->kind).has_value() && !is_held(slots, vacated)
                           && !holds(unkeyed, vacated);
    // The entered vehicle's key is given up first: when it was alone on that key, the key is the
    // free one the vehicle being left takes. All of it is undone if there is still none.
    const RowState before = *this;
    for (RowSlot& slot : slots) {
        std::erase(slot.units, entered);
    }
    if (needs_key) {
        RowSlot* seat = seat_for(sim, *this, left->kind, 1);
        if (seat == nullptr) {
            *this = before;
            return false;
        }
        seat->units.push_back(vacated);
    }
    number_openings(*this);
    return true;
}

void RowState::update(const sim::Sim& sim, sim::Side side, std::size_t marks, sim::UnitId driven,
                      const ComingBatch& reserved) {
    nav_marks = marks;
    // A group key loses its dead, the vehicle the player sits in (he commands the rest, not that
    // one), and a vehicle that has become a building (a recycler that has deployed): its F key
    // goes blank where it stands and is never re-packed.
    for (RowSlot& slot : slots) {
        std::erase_if(slot.units, [&sim, driven](sim::UnitId id) {
            const sim::Unit* unit = sim.find(id);
            return unit == nullptr || !unit->alive || id == driven
                   || building_slot(unit->kind).has_value() || keyless(unit->kind);
        });
    }
    // The building keys are not remembered: they hold whatever of the thing is alive.
    for (std::size_t index = 0; index < kRowFirstGroup; ++index) {
        slots.at(index).units.clear();
    }
    // What each hold is still promised, now that the sim has stepped. A batch whose last unit has
    // just been built has nothing more to come, and keeps its key until that unit is on it.
    const std::vector<ComingBatch> coming = coming_batches(sim, side, reserved);
    for (RowSlot& slot : slots) {
        for (ComingBatch& own : slot.held_for) {
            const auto still
                = std::find_if(coming.begin(), coming.end(), [&own](const ComingBatch& other) {
                      return other.batch == own.batch;
                  });
            own.count = still == coming.end() ? 0 : still->count;
        }
    }
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side != side || !unit.alive || keyless(unit.kind) || unit.id == driven) {
            continue;
        }
        if (const std::optional<std::size_t> key = building_slot(unit.kind); key.has_value()) {
            slots.at(*key).units.push_back(unit.id);
            continue;
        }
        // Units come in id order, so a slot's occupants stay in spawn order. A unit that finds no
        // seat is simply unseen: it is offered one again every frame.
        if (is_held(slots, unit.id) || holds(unkeyed, unit.id)) {
            continue;
        }
        // A shift-built batch shares ONE key: the one held for it, wherever the units of it that
        // are already built have been moved. Full (a batch of more than ten), or none: the rule.
        RowSlot* seat = unit.batch == 0 ? nullptr : key_held_for(slots, unit.batch);
        if (seat == nullptr || seat->units.size() >= kRowKeyCapacity
            || !takes_kind(sim, *seat, unit.kind)) {
            seat = seat_for(sim, *this, unit.kind, 1);
        }
        if (seat != nullptr) {
            seat->units.push_back(unit.id);
        }
    }
    hold_keys_for_batches(sim, *this, coming);
}

void RowState::start_unkeyed(const sim::Sim& sim, sim::Side side, std::size_t marks,
                             sim::UnitId driven) {
    *this = RowState{};
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side == side && unit.alive) {
            unkeyed.push_back(unit.id);
        }
    }
    update(sim, side, marks, driven);
}

void RowState::seed_from_start(const sim::Sim& sim, sim::Side side, std::size_t marks,
                               sim::UnitId driven) {
    *this = RowState{};
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side != side || !unit.alive || unit.id == driven
            || unit.kind == sim::UnitKind::PowerLung) { // a component is never seated (N3)
            continue;
        }
        if (off_the_f_row_at_start(unit.kind)) {
            continue; // the building keys are refilled by `update`
        }
        // One key per kind, ten to a key, as everything that appears later is seated.
        if (RowSlot* seat = seat_for(sim, *this, unit.kind, 1); seat != nullptr) {
            seat->units.push_back(unit.id);
        }
    }
    update(sim, side, marks, driven);
}

bool RowState::occupied(std::size_t index) const {
    return index == 0 ? nav_marks > 0 : !is_empty(slots.at(index));
}

RowMove RowState::move_into(const sim::Sim& sim, std::span<const sim::UnitId> units,
                            int group_key) {
    if (group_key < 1 || group_key > kRowGroups) {
        return RowMove::NoSuchKey;
    }
    const std::size_t target = group_slot(group_key);

    // Who moves: the living, that a group slot holds, once each.
    std::vector<sim::UnitId> moving;
    for (const sim::UnitId id : units) {
        const sim::Unit* unit = sim.find(id);
        const bool seatable = unit != nullptr && unit->alive && !keyless(unit->kind)
                              && !building_slot(unit->kind).has_value();
        if (seatable && (is_held_in_group(slots, id) || holds(unkeyed, id)) && !holds(moving, id)) {
            moving.push_back(id);
        }
    }
    if (moving.empty()) {
        return RowMove::NothingToMove;
    }
    const sim::UnitKind kind = sim.find(moving.front())->kind;
    const bool one_kind = std::all_of(moving.begin(), moving.end(), [&sim, kind](sim::UnitId id) {
        return key_kind(sim.find(id)->kind) == key_kind(kind);
    });
    if (!one_kind) {
        return RowMove::MixedKinds;
    }
    std::vector<sim::UnitId>& into = slots.at(target).units;
    // (A key held for a batch will hold that batch's kind, though nothing of it is built yet.)
    if (!takes_kind(sim, slots.at(target), kind)) {
        return RowMove::DifferentKind;
    }
    const auto living
        = static_cast<std::size_t>(std::count_if(into.begin(), into.end(), [&sim](sim::UnitId id) {
              const sim::Unit* unit = sim.find(id);
              return unit != nullptr && unit->alive;
          }));
    const auto arriving = static_cast<std::size_t>(std::count_if(
        moving.begin(), moving.end(), [&into](sim::UnitId id) { return !holds(into, id); }));
    if (arriving != 0 && living + promised(slots.at(target)) + arriving > kRowKeyCapacity) {
        return RowMove::KeyFull;
    }

    for (std::size_t index = kRowFirstGroup; index < kRowSlots; ++index) {
        if (index == target) {
            continue;
        }
        std::erase_if(slots.at(index).units,
                      [&moving](sim::UnitId id) { return holds(moving, id); });
    }
    std::erase_if(unkeyed, [&moving](sim::UnitId id) { return holds(moving, id); });
    for (const sim::UnitId id : moving) {
        if (!holds(into, id)) {
            into.push_back(id);
        }
    }
    number_openings(*this);
    return RowMove::Moved;
}

std::string_view move_refusal_message(RowMove outcome) noexcept {
    switch (outcome) {
    case RowMove::NothingToMove:
        return "Select the units to move first.";
    case RowMove::MixedKinds:
        return "A key holds one kind; select one kind to move.";
    case RowMove::DifferentKind:
        return "That key holds a different kind.";
    case RowMove::KeyFull:
        return "That key would hold more than ten.";
    case RowMove::Moved:
    case RowMove::NoSuchKey:
        break;
    }
    return {};
}

std::optional<SlotReading> read_slot(const sim::Sim& sim, const RowSlot& slot) {
    std::optional<SlotReading> reading;
    for (const sim::UnitId id : slot.units) {
        const sim::Unit* unit = sim.find(id);
        if (unit == nullptr || !unit->alive) {
            continue;
        }
        if (!reading.has_value()) {
            reading = SlotReading{unit->kind, 0, 0, 0, {}, {}};
        }
        const std::uint16_t ceiling = sim::profile(unit->kind).hp;
        ++reading->count;
        reading->hp = static_cast<std::uint16_t>(reading->hp + unit->hp);
        reading->max_hp = static_cast<std::uint16_t>(reading->max_hp + ceiling);
        reading->fractions.push_back(
            ceiling == 0 ? 0.0F : static_cast<float>(unit->hp) / static_cast<float>(ceiling));
        reading->units.push_back(id);
    }
    return reading;
}

std::vector<TargetRow> unit_list_rows(const sim::Sim& sim, const RowSlot& slot) {
    std::vector<TargetRow> rows;
    const std::optional<SlotReading> reading = read_slot(sim, slot);
    if (!reading.has_value()) {
        return rows;
    }
    rows.reserve(std::min(reading->units.size(), kAttackListRows));
    for (const sim::UnitId id : reading->units) {
        if (rows.size() == kAttackListRows) {
            break;
        }
        // The tenth row is the key `0`: the digit the player would press, not its position.
        rows.push_back(TargetRow{static_cast<int>((rows.size() + 1U) % kAttackListRows),
                                 sim.find(id)->kind, id, 0});
    }
    return rows;
}

std::vector<std::size_t> picked_ticks(const SlotReading& reading,
                                      std::span<const sim::UnitId> selected) {
    std::vector<std::size_t> picked;
    for (std::size_t i = 0; i < reading.units.size(); ++i) {
        if (std::find(selected.begin(), selected.end(), reading.units.at(i)) != selected.end()) {
            picked.push_back(i);
        }
    }
    if (picked.size() == reading.units.size()) {
        picked.clear(); // all of them is the whole group, not an individual
    }
    return picked;
}

std::optional<BatchReading> read_batch(const sim::Sim& sim, sim::Side side, const RowSlot& slot) {
    std::optional<BatchReading> reading;
    for (const sim::Unit& producer : sim.units()) {
        const std::uint32_t token
            = producer.side == side && producer.alive ? building_token(producer) : 0U;
        if (token == 0
            || std::none_of(slot.held_for.begin(), slot.held_for.end(),
                            [token](const ComingBatch& own) { return own.batch == token; })) {
            continue;
        }
        const sim::BuildEntry& front = producer.queue.entries.at(0);
        if (!reading.has_value()) {
            const float total = static_cast<float>(sim::spec_of(front.kind).build_ticks);
            reading = BatchReading{front.kind, 0, 0.0F};
            if (producer.queue.left > 0 && total > 0.0F) {
                reading->fill = std::clamp(1.0F - (static_cast<float>(producer.queue.left) / total),
                                           0.0F, 1.0F);
            }
        }
        reading->queued += producer.queue.count;
    }
    return reading;
}

std::vector<BarSegment> bar_segments(std::span<const float> fractions) {
    // The ramp's anchors, lowest first: near-black, red, yellow, bright green.
    constexpr std::array<float, 4> kAt{0.0F, 0.33F, 0.66F, 1.0F};
    constexpr std::array<std::array<float, 3>, 4> kRgb{{{0.12F, 0.05F, 0.05F},
                                                        {1.00F, 0.15F, 0.10F},
                                                        {1.00F, 0.85F, 0.10F},
                                                        {0.15F, 0.95F, 0.25F}}};
    std::vector<BarSegment> segments;
    segments.reserve(fractions.size());
    for (const float raw : fractions) {
        const float fraction = std::clamp(raw, 0.0F, 1.0F);
        std::size_t upper = 1;
        while (upper + 1 < kAt.size() && fraction > kAt.at(upper)) {
            ++upper;
        }
        const float t = (fraction - kAt.at(upper - 1)) / (kAt.at(upper) - kAt.at(upper - 1));
        BarSegment segment{fraction, {}};
        for (std::size_t c = 0; c < 3; ++c) {
            // std::lerp is exact at both ends, so an anchor reads as exactly its own colour.
            segment.rgb.at(c) = std::lerp(kRgb.at(upper - 1).at(c), kRgb.at(upper).at(c), t);
        }
        segments.push_back(segment);
    }
    return segments;
}

sim::UnitId building_key_holder(const sim::Sim& sim, sim::Side side, int key) {
    if (key < 1) {
        return sim::UnitId{};
    }
    const std::size_t slot = static_cast<std::size_t>(key);
    const bool recycler_key = slot == building_slot(sim::UnitKind::DeployedRecycler);
    sim::UnitId undeployed{};
    for (const sim::Unit& unit : sim.units()) {
        if (!unit.alive || unit.side != side) {
            continue;
        }
        if (const std::optional<std::size_t> held = building_slot(unit.kind);
            held.has_value() && *held == slot) {
            return unit.id;
        }
        if (recycler_key && unit.kind == sim::UnitKind::Recycler && !undeployed.valid()) {
            undeployed = unit.id;
        }
    }
    return undeployed;
}

std::string_view row_key_label(std::size_t index) noexcept {
    static constexpr std::array<std::string_view, kRowSlots> kLabels{
        "~", "1", "2", "3", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10"};
    return index < kRowSlots ? kLabels.at(index) : std::string_view{};
}

namespace {
/// A name that differs by faction: the same machine is a Scavenger to the humans and a Harvester
/// to the aliens, and a name that does not differ is simply written once in `kind_label`.
constexpr std::string_view by_faction(Faction faction, std::string_view human,
                                      std::string_view alien) noexcept {
    return faction == Faction::Alien ? alien : human;
}
} // namespace

std::string_view kind_label(sim::UnitKind kind, Faction faction) noexcept {
    switch (kind) {
    case sim::UnitKind::Tank:
        return "TANK";
    case sim::UnitKind::HoverTank:
        return "HOVER";
    case sim::UnitKind::MortarBike:
        return "MORTAR BIKE";
    case sim::UnitKind::RocketTank:
        return "ROCKET TANK";
    case sim::UnitKind::Turret:
    case sim::UnitKind::DeployedTurret:
        return by_faction(faction, "TURRET", "GUARDIAN");
    case sim::UnitKind::Factory:
        return "FACTORY";
    case sim::UnitKind::Scavenger:
        return by_faction(faction, "SCAVENGER", "HARVESTER");
    case sim::UnitKind::DeployedScavenger: // BZ2's name for a deployed miner, BOTH factions
        return "EXTRACTOR";
    case sim::UnitKind::Scout:
        return "SCOUT";
    case sim::UnitKind::AssaultTank:
        return "ASSAULT TANK";
    case sim::UnitKind::Walker:
        return "WALKER";
    case sim::UnitKind::Apc:
        return "APC";
    case sim::UnitKind::Bomber:
        return "BOMBER";
    case sim::UnitKind::MslScout:
        return "MSL SCOUT";
    case sim::UnitKind::Tug:
        return by_faction(faction, "TUG", "HAULER");
    case sim::UnitKind::Constructor:
        return by_faction(faction, "CONSTRUCTOR", "BUILDER");
    case sim::UnitKind::ServiceTruck:
        return "SERVICE TRUCK";
    case sim::UnitKind::ServicePod:
        return "SERVICE POD";
    case sim::UnitKind::Recycler:
    case sim::UnitKind::DeployedRecycler:
        return "RECYCLER";
    case sim::UnitKind::Power:
        return "POWER";
    case sim::UnitKind::RelayBunker:
        return "RELAY BUNKER";
    case sim::UnitKind::Armory:
        return "ARMORY";
    case sim::UnitKind::ServiceBay:
        return "SERVICE BAY";
    case sim::UnitKind::GunTower:
        return "GUN TOWER";
    case sim::UnitKind::TrainingCentre:
        return "TRAINING CTR.";
    case sim::UnitKind::TechCentre:
        return "TECH CENTRE";
    case sim::UnitKind::BomberBay:
        return "BOMBER BAY";
    case sim::UnitKind::Kiln:
        return "KILN";
    case sim::UnitKind::GunSpire:
        return "GUN SPIRE";
    case sim::UnitKind::Antenna:
        return "ANTENNA";
    case sim::UnitKind::Dower:
        return "DOWER";
    case sim::UnitKind::Stronghold:
        return "STRONGHOLD";
    case sim::UnitKind::Jammer:
        return "JAMMER";
    case sim::UnitKind::PowerLung:
        return "POWER LUNG";
    }
    return "UNIT";
}

namespace {
constexpr std::array<std::string_view, kRowGroups> kEmpty{
    "You have no group F1.", "You have no group F2.", "You have no group F3.",
    "You have no group F4.", "You have no group F5.", "You have no group F6.",
    "You have no group F7.", "You have no group F8.", "You have no group F9.",
    "You have no group F10."};
} // namespace

std::string_view empty_key_message(int key) noexcept {
    return key >= 1 && key <= kRowGroups ? kEmpty.at(static_cast<std::size_t>(key - 1))
                                         : std::string_view{};
}

} // namespace protekt::game

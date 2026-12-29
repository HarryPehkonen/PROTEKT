// ROW-SLOTS: the command row -- `~`, `1`, `2`, `3`, `F1`..`F10`. Fourteen fixed positions; a key
// that holds nothing is not drawn and the row does not close up. The F keys hold GROUPS OF
// VEHICLES (not kinds): a new unit takes the first empty group slot, a group that dies leaves its
// slot empty where it was, and the digit row selects nothing.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "one_per_key.hpp"
#include "protekt/game/faction.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/kind_icon.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace protekt::game {
namespace {

using input::InputFrame;
using input::KeyEvent;
using sim::Side;
using sim::Spawn;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr Extent kExtent{1280, 720};

[[nodiscard]] InputFrame key_frame(std::int32_t scancode) {
    InputFrame frame{};
    frame.keys.push_back(KeyEvent{scancode, true, false});
    return frame;
}

/// The F-key `n` (1-10) as the window reports it: USB HID 58 is F1. After K2 the pool's keys are
/// the function row; the digit row answers marks and attack-list rows and selects nothing.
[[nodiscard]] InputFrame group_key(int n) { return key_frame(input::kKeyF1 + n - 1); }

struct Rig {
    sim::Sim sim;
    SceneOptions options;
    std::vector<UnitId> own; ///< the player's units, in spawn order
    RowState row;            ///< the command row over `sim`, as the app would hold it
};

[[nodiscard]] std::vector<UnitId> own_ids(const sim::Sim& sim) {
    std::vector<UnitId> ids;
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side == Side::Player) {
            ids.push_back(unit.id);
        }
    }
    return ids;
}

/// Camera at tile (40,30) looking down +Z. Own units, in spawn order: tank at (40,40), tank at
/// (44,41), a tank at (40,2) far BEHIND the camera, a mortar bike at (60,41), a turret at (36,41)
/// -- so F1..F5 each hold one of them. One enemy tank, in front.
[[nodiscard]] Rig make_rig(std::vector<Spawn> extra = {}) {
    Rig rig{};
    std::vector<Spawn> spawns{
        {UnitKind::Tank, Side::Player, 40, 40},   {UnitKind::Tank, Side::Player, 44, 41},
        {UnitKind::Tank, Side::Player, 40, 2},    {UnitKind::MortarBike, Side::Player, 60, 41},
        {UnitKind::Turret, Side::Player, 36, 41}, {UnitKind::Tank, Side::Enemy, 38, 60}};
    spawns.insert(spawns.end(), extra.begin(), extra.end());
    rig.sim = sim::Sim::create(sim::Scenario{kSeed, spawns});
    rig.own = own_ids(rig.sim);
    rig.options.seed = kSeed;
    rig.options.extent = kExtent;
    rig.options.camera = Camera{80.0F, height_metres(kSeed, 40, 40) + 3.0F, 60.0F, 0.0F, -0.12F};
    rig.options.viewer_unit = rig.own.at(0);
    rig.options.aim = Aim{640.0F, 360.0F};
    lay_out_one_per_key(rig.row, rig.sim, Side::Player);
    rig.options.row = &rig.row;
    return rig;
}

/// Whether ANY pixel of the frame, on a grid, picks `id`: the mouse could find it from here.
[[nodiscard]] bool mouse_could_find(const Rig& rig, UnitId id) {
    for (float y = 0.0F; y < 720.0F; y += 6.0F) {
        for (float x = 0.0F; x < 1280.0F; x += 6.0F) {
            if (pick(rig.sim, rig.options, x, y).unit == id) {
                return true;
            }
        }
    }
    return false;
}

void aim_at_unit(Rig& rig, UnitId unit) {
    const sim::Unit* u = rig.sim.find(unit);
    const float x
        = static_cast<float>(u->x.raw) / static_cast<float>(sim::Fixed::kOne) * kMetresPerTile;
    const float z
        = static_cast<float>(u->y.raw) / static_cast<float>(sim::Fixed::kOne) * kMetresPerTile;
    const float ground = height_metres(kSeed, u->x.floor_int(), u->y.floor_int());
    const Projected p = project(rig.options.camera, kExtent, x, ground + 0.9F, z);
    rig.options.aim = Aim{p.x, p.y};
}

[[nodiscard]] std::vector<UnitId> selected(const Interaction& player) {
    const auto units = player.selection().units();
    return {units.begin(), units.end()};
}

// ------------------------------------------------------------------ the slot model

/// The units of F`n`, or empty.
[[nodiscard]] std::vector<UnitId> group_of(const RowState& row, int n) {
    return row.slots.at(group_slot(n)).units;
}

/// A layout where the MIDDLE group dies: a tank far off in the corner (F1), a turret at (44,41)
/// in front of three enemy tanks (F2), a mortar bike far off (F3). With `late`, a rocket tank
/// (spawned last, so with the highest id) is in the sim too: the unit that arrives after the death.
[[nodiscard]] std::vector<Spawn> middle_dies(bool late) {
    std::vector<Spawn> spawns{
        {UnitKind::Tank, Side::Player, 4, 4},       {UnitKind::Turret, Side::Player, 44, 41},
        {UnitKind::MortarBike, Side::Player, 8, 4}, {UnitKind::Tank, Side::Enemy, 45, 41},
        {UnitKind::Tank, Side::Enemy, 46, 42},      {UnitKind::Tank, Side::Enemy, 45, 40}};
    if (late) {
        spawns.push_back({UnitKind::RocketTank, Side::Player, 12, 4});
    }
    return spawns;
}

/// Step until `id` is dead (or give up, and say so).
void step_until_dead(sim::Sim& sim, UnitId id) {
    for (int tick = 0; tick < 8000 && sim.find(id)->alive; ++tick) {
        sim.step();
    }
    ASSERT_FALSE(sim.find(id)->alive) << "the unit outlived the test, so nothing is proved";
}

TEST(RowSlots, EveryVehicleIsItsOwnGroupInSpawnOrderFromF1) {
    const Rig rig = make_rig();
    for (std::size_t i = 0; i < rig.own.size(); ++i) {
        EXPECT_EQ(rig.row.slots.at(kRowFirstGroup + i).units, (std::vector<UnitId>{rig.own.at(i)}))
            << "F" << i + 1;
    }
    for (std::size_t i = rig.own.size(); i < kRowGroups; ++i) {
        EXPECT_FALSE(rig.row.occupied(kRowFirstGroup + i)) << "F" << i + 1;
    }
}

TEST(RowSlots, TheFixedPositionsAreTheRulersOrder) {
    EXPECT_EQ(kRowSlots, 14U);
    EXPECT_EQ(group_slot(1), 4U) << "F1 is slot 4";
    EXPECT_EQ(group_slot(10), 13U) << "F10 is slot 13";
    const std::vector<std::string_view> labels{"~",  "1",  "2",  "3",  "F1", "F2", "F3",
                                               "F4", "F5", "F6", "F7", "F8", "F9", "F10"};
    for (std::size_t i = 0; i < kRowSlots; ++i) {
        EXPECT_EQ(row_key_label(i), labels.at(i));
    }
    EXPECT_EQ(row_slot_kind(0), RowSlotKind::Navs);
    EXPECT_EQ(row_slot_kind(1), RowSlotKind::RecyclerKey);
    EXPECT_EQ(row_slot_kind(2), RowSlotKind::FactoryKey);
    EXPECT_EQ(row_slot_kind(3), RowSlotKind::ArmoryKey);
    for (std::size_t i = 4; i < kRowSlots; ++i) {
        EXPECT_EQ(row_slot_kind(i), RowSlotKind::Group);
    }
}

TEST(RowSlots, ANewUnitTakesTheLowestEmptySlotAndASecondOneTheNext) {
    // The same scenario with units appended: the ids already in it are unchanged, so the second sim
    // is "the first one, later, with new arrivals".
    const std::vector<Spawn> base{{UnitKind::Tank, Side::Player, 10, 10},
                                  {UnitKind::Turret, Side::Player, 12, 10}};
    std::vector<Spawn> one_more = base;
    one_more.push_back({UnitKind::MortarBike, Side::Player, 14, 10});
    std::vector<Spawn> two_more = one_more;
    two_more.push_back({UnitKind::RocketTank, Side::Player, 16, 10});

    RowState row;
    row.update(sim::Sim::create(sim::Scenario{kSeed, base}), Side::Player, 0);
    EXPECT_TRUE(row.occupied(group_slot(2)));
    EXPECT_FALSE(row.occupied(group_slot(3)));

    const sim::Sim with_one = sim::Sim::create(sim::Scenario{kSeed, one_more});
    row.update(with_one, Side::Player, 0);
    EXPECT_EQ(group_of(row, 3), (std::vector<UnitId>{with_one.units().at(2).id}));
    EXPECT_FALSE(row.occupied(group_slot(4)));

    const sim::Sim with_two = sim::Sim::create(sim::Scenario{kSeed, two_more});
    row.update(with_two, Side::Player, 0);
    EXPECT_EQ(group_of(row, 3), (std::vector<UnitId>{with_two.units().at(2).id}))
        << "a unit keeps the slot it was given";
    EXPECT_EQ(group_of(row, 4), (std::vector<UnitId>{with_two.units().at(3).id}));
}

TEST(RowSlots, AGroupThatDiesLeavesItsSlotEmptyAndNothingMoves) {
    sim::Sim sim = sim::Sim::create(sim::Scenario{kSeed, middle_dies(false)});
    RowState row;
    row.update(sim, Side::Player, 0);
    const UnitId first = sim.units().at(0).id;
    const UnitId middle = sim.units().at(1).id;
    const UnitId last = sim.units().at(2).id;
    ASSERT_EQ(group_of(row, 2), (std::vector<UnitId>{middle}));

    step_until_dead(sim, middle);
    row.update(sim, Side::Player, 0);
    EXPECT_FALSE(row.occupied(group_slot(2))) << "the dead group's key is empty";
    EXPECT_EQ(group_of(row, 1), (std::vector<UnitId>{first}));
    EXPECT_EQ(group_of(row, 3), (std::vector<UnitId>{last})) << "F3 did not close up into F2";
    EXPECT_FALSE(row.occupied(group_slot(4)));

    // And pressing the dead key says so, while the live ones still select.
    SceneOptions options;
    options.row = &row;
    Interaction player{first};
    player.handle(group_key(2), sim, options);
    EXPECT_TRUE(player.selection().empty());
    EXPECT_EQ(player.message(), "You have no group F2.");
    player.handle(group_key(3), sim, options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{last}));
}

TEST(RowSlots, TheNextNewUnitFillsTheMiddleGapBeforeAnythingAfterIt) {
    sim::Sim sim = sim::Sim::create(sim::Scenario{kSeed, middle_dies(true)});
    // The row has seen the sim before the late tank existed: it is the same sim without it.
    RowState row;
    row.update(sim::Sim::create(sim::Scenario{kSeed, middle_dies(false)}), Side::Player, 0);
    const UnitId first = sim.units().at(0).id;
    const UnitId middle = sim.units().at(1).id;
    const UnitId last = sim.units().at(2).id;
    const UnitId late = sim.units().at(6).id;
    ASSERT_EQ(sim.find(late)->side, Side::Player);
    ASSERT_EQ(group_of(row, 2), (std::vector<UnitId>{middle}));

    step_until_dead(sim, middle);
    row.update(sim, Side::Player, 0);
    EXPECT_EQ(group_of(row, 1), (std::vector<UnitId>{first}));
    EXPECT_EQ(group_of(row, 2), (std::vector<UnitId>{late})) << "the gap is the first free slot";
    EXPECT_EQ(group_of(row, 3), (std::vector<UnitId>{last}));
    EXPECT_FALSE(row.occupied(group_slot(4)));
}

TEST(RowSlots, AnUnseenUnitWithEveryGroupSlotFullIsLeftOutNotLost) {
    // Eleven kinds: one a key, since a key holds one kind (G186), so the eleventh has none.
    constexpr std::array<UnitKind, 11> kKinds{
        UnitKind::Tank,   UnitKind::HoverTank,   UnitKind::MortarBike, UnitKind::RocketTank,
        UnitKind::Scout,  UnitKind::Walker,      UnitKind::Apc,        UnitKind::Tug,
        UnitKind::Turret, UnitKind::Constructor, UnitKind::AssaultTank};
    std::vector<Spawn> spawns;
    spawns.reserve(kKinds.size());
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
        spawns.push_back({kKinds.at(i), Side::Player, 10 + (5 * static_cast<int>(i)), 10});
    }
    const sim::Sim sim = sim::Sim::create(sim::Scenario{kSeed, spawns});
    RowState row;
    row.update(sim, Side::Player, 0);
    for (int n = 1; n <= kRowGroups; ++n) {
        EXPECT_EQ(group_of(row, n), (std::vector<UnitId>{sim.units().at(n - 1).id})) << "F" << n;
    }
    std::size_t held = 0;
    for (const RowSlot& slot : row.slots) {
        held += slot.units.size();
    }
    EXPECT_EQ(held, 10U) << "the eleventh has no key to sit under yet";
}

TEST(RowSlots, UpdatingTwiceChangesNothing) {
    Rig rig = make_rig();
    const RowState once = rig.row;
    rig.row.update(rig.sim, Side::Player, 0);
    for (std::size_t i = 0; i < kRowSlots; ++i) {
        EXPECT_EQ(rig.row.slots.at(i).units, once.slots.at(i).units) << "slot " << i;
    }
}

TEST(RowSlots, OnlyTheSidesOwnUnitsAreHeld) {
    Rig rig = make_rig();
    for (const RowSlot& slot : rig.row.slots) {
        for (const UnitId id : slot.units) {
            EXPECT_EQ(rig.sim.find(id)->side, Side::Player);
        }
    }
    RowState theirs;
    theirs.update(rig.sim, Side::Enemy, 0);
    ASSERT_TRUE(theirs.occupied(group_slot(1)));
    EXPECT_EQ(rig.sim.find(group_of(theirs, 1).front())->side, Side::Enemy);
    EXPECT_FALSE(theirs.occupied(group_slot(2)));
}

TEST(RowSlots, TheFactoryIsOnKeyTwoAndNeverUnderAnFKey) {
    Rig rig = make_rig({{UnitKind::Factory, Side::Player, 30, 30}});
    const UnitId factory = rig.own.back();
    ASSERT_EQ(rig.sim.find(factory)->kind, UnitKind::Factory);
    EXPECT_EQ(rig.row.slots.at(2).units, (std::vector<UnitId>{factory}));
    EXPECT_TRUE(rig.row.occupied(2));
    for (std::size_t i = kRowFirstGroup; i < kRowSlots; ++i) {
        for (const UnitId id : rig.row.slots.at(i).units) {
            EXPECT_NE(id, factory) << "a building under F" << i - kRowFirstGroup + 1;
        }
    }
    EXPECT_FALSE(rig.row.occupied(group_slot(6))) << "the five vehicles still fill F1..F5 only";
}

TEST(RowSlots, TheBuildingKeysAppearOnlyWhenTheThingExists) {
    const Rig rig = make_rig(); // no factory in this rig
    EXPECT_FALSE(rig.row.occupied(2)) << "no factory, no key 2";
    EXPECT_FALSE(rig.row.occupied(1)) << "the deployed recycler has no kind yet";
    EXPECT_FALSE(rig.row.occupied(3)) << "the armory has no kind yet";
}

TEST(RowSlots, TheRecyclerIsAVehicleOnItsFKeyUntilItDeploysThenItsKeyGoesBlankAndOneShowsIt) {
    // DEPLOY flips what ROW-SLOTS could only promise: the recycler sits on an F key while it is a
    // vehicle, and the moment it is a building that key goes blank IN PLACE -- nothing re-packs --
    // and key 1 shows it. The skirmish's recycler is the player's tenth vehicle: F10 (HAULER: the
    // scavenger took the ninth).
    sim::Sim sim = sim::Sim::create(sim::skirmish(kSeed));
    RowState row;
    lay_out_one_per_key(row, sim, Side::Player);
    EXPECT_FALSE(row.occupied(1)) << "key 1 is for the DEPLOYED recycler";
    ASSERT_TRUE(row.occupied(2)) << "the skirmish has a factory";
    EXPECT_EQ(sim.find(row.slots.at(2).units.front())->kind, UnitKind::Factory);
    const std::optional<SlotReading> last = read_slot(sim, row.slots.at(group_slot(10)));
    ASSERT_TRUE(last.has_value()) << "F10 holds the recycler";
    if (!last.has_value()) {
        return; // unreachable once the ASSERT above has passed: for the analyzer, not the test
    }
    EXPECT_EQ(last->kind, UnitKind::Recycler);
    // HAULER: ten vehicles and ten group keys -- the row is exactly full, and F10 is the last key
    // there is, so the recycler sits on the row's final slot.
    EXPECT_EQ(group_slot(10) + 1, kRowSlots) << "F10 is the row's last group key";
    const UnitId recycler = row.slots.at(group_slot(10)).units.front();
    std::array<RowSlot, kRowSlots> before = row.slots;

    // Deployed near where it stands: the nearest 8 x 8 site (round 19, L2: it was the 2 x 2 it
    // stood on, and the 8 x 8 round it is not clear -- the skirmish's factory is beside it).
    const sim::Unit* vehicle = sim.find(recycler);
    int corner_x = -1;
    int corner_y = -1;
    int best = 1 << 30;
    for (int y = vehicle->y.floor_int() - 20; y <= vehicle->y.floor_int() + 20; ++y) {
        for (int x = vehicle->x.floor_int() - 20; x <= vehicle->x.floor_int() + 20; ++x) {
            const int d = ((x + 4 - vehicle->x.floor_int()) * (x + 4 - vehicle->x.floor_int()))
                          + ((y + 4 - vehicle->y.floor_int()) * (y + 4 - vehicle->y.floor_int()));
            if (d < best && sim::deploy_site_ok(kSeed, sim.units(), x, y)) {
                best = d;
                corner_x = x;
                corner_y = y;
            }
        }
    }
    ASSERT_GE(corner_x, 0) << "the skirmish recycler has an 8 x 8 site within twenty tiles";
    sim.enqueue(sim::Order{recycler, sim::orders::Deploy{corner_x, corner_y}});
    // It drives to the site first (the count starts on arrival): step to one tick short of done.
    for (int tick = 0; tick < 3000 && sim.find(recycler)->deploy_ticks < sim::kDeployTicks - 1;
         ++tick) {
        sim.step();
    }
    ASSERT_EQ(sim.find(recycler)->deploy_ticks, sim::kDeployTicks - 1);
    row.update(sim, Side::Player, 0);
    EXPECT_EQ(sim.find(recycler)->kind, UnitKind::Recycler) << "one tick short";
    EXPECT_EQ(row.slots, before) << "still on F10, and key 1 still blank";

    sim.step();
    row.update(sim, Side::Player, 0);
    ASSERT_EQ(sim.find(recycler)->kind, UnitKind::DeployedRecycler);
    EXPECT_FALSE(row.occupied(group_slot(10))) << "its F key is blank";
    ASSERT_TRUE(row.occupied(1)) << "and key 1 shows the deployed recycler";
    EXPECT_EQ(row.slots.at(1).units, (std::vector<UnitId>{recycler}));
    for (std::size_t index = kRowFirstGroup; index < kRowSlots; ++index) {
        if (index != group_slot(10)) {
            EXPECT_EQ(row.slots.at(index), before.at(index))
                << row_key_label(index) << ": nothing else moved, nothing re-packed";
        }
    }
    EXPECT_EQ(row.slots.at(2), before.at(2)) << "the factory keeps key 2";
}

TEST(RowSlots, ADeployedRecyclerIsNeverSeatedInAnFGroup) {
    // Spawned already deployed, beside a vehicle: key 1 holds it, and no F key ever does -- however
    // many frames the row is updated, and however many group slots stand empty.
    sim::Sim sim
        = sim::Sim::create(sim::Scenario{kSeed,
                                         {{UnitKind::DeployedRecycler, Side::Player, 40, 40},
                                          {UnitKind::Tank, Side::Player, 46, 40}}});
    RowState row;
    for (int frame = 0; frame < 3; ++frame) {
        row.update(sim, Side::Player, 0);
        sim.step();
    }
    const UnitId building = sim.units().front().id;
    EXPECT_EQ(row.slots.at(1).units, (std::vector<UnitId>{building}));
    for (std::size_t index = kRowFirstGroup; index < kRowSlots; ++index) {
        EXPECT_EQ(std::count(row.slots.at(index).units.begin(), row.slots.at(index).units.end(),
                             building),
                  0)
            << row_key_label(index);
    }
    ASSERT_TRUE(row.occupied(group_slot(1))) << "the tank took F1, the first empty group";
    EXPECT_EQ(sim.find(row.slots.at(group_slot(1)).units.front())->kind, UnitKind::Tank);
}

TEST(RowSlots, TheNavKeyIsOnTheScreenExactlyWhenThereIsAMark) {
    Rig rig = make_rig();
    EXPECT_FALSE(rig.row.occupied(0));
    rig.row.update(rig.sim, Side::Player, 1);
    EXPECT_TRUE(rig.row.occupied(0));
    EXPECT_EQ(rig.row.nav_marks, 1U);
    rig.row.update(rig.sim, Side::Player, 0);
    EXPECT_FALSE(rig.row.occupied(0)) << "the last mark cleared";
}

TEST(RowSlots, AReadingCountsTheLivingUnitsAndSumsTheirHitPoints) {
    Rig rig = make_rig();
    // A batch of the first two tanks under F1 (arranged by hand: nothing builds a batch yet).
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1)};
    const std::optional<SlotReading> reading = read_slot(rig.sim, rig.row.slots.at(group_slot(1)));
    ASSERT_TRUE(reading.has_value()) << "F1 holds the batch";
    if (!reading.has_value()) {
        return; // unreachable once the ASSERT above has passed: for the analyzer, not the test
    }
    EXPECT_EQ(reading->kind, UnitKind::Tank);
    EXPECT_EQ(reading->count, 2U);
    EXPECT_EQ(reading->max_hp, 2 * sim::profile(UnitKind::Tank).hp);
    EXPECT_EQ(reading->hp, rig.sim.find(rig.own.at(0))->hp + rig.sim.find(rig.own.at(1))->hp);
    EXPECT_FALSE(read_slot(rig.sim, RowSlot{}).has_value()) << "an empty slot reads as nothing";
}

TEST(RowSlots, TheGroupsHitPointsFollowDamage) {
    // Two enemy tanks beside the second own tank: it takes damage before anything else does.
    Rig rig
        = make_rig({{UnitKind::Tank, Side::Enemy, 47, 41}, {UnitKind::Tank, Side::Enemy, 47, 42}});
    const UnitId hurt = rig.own.at(1);
    const std::optional<SlotReading> first = read_slot(rig.sim, rig.row.slots.at(group_slot(2)));
    ASSERT_TRUE(first.has_value());
    if (!first.has_value()) {
        return; // unreachable once the ASSERT above has passed: for the analyzer, not the test
    }
    bool lower = false;
    for (int tick = 0; tick < 600 && !lower; ++tick) {
        rig.sim.step();
        const std::optional<SlotReading> now = read_slot(rig.sim, rig.row.slots.at(group_slot(2)));
        if (now.has_value() && now->hp < first->hp) {
            lower = true;
            EXPECT_EQ(now->hp, rig.sim.find(hurt)->hp);
            EXPECT_EQ(now->max_hp, first->max_hp) << "the ceiling does not move with damage";
        }
    }
    EXPECT_TRUE(lower) << "nothing was hurt, so nothing is proved";
}

TEST(RowSlots, SlotReadingExposesOneFractionPerLivingVehicle) {
    // Two enemy tanks beside the second own tank: it is hurt, then killed, while the others live.
    Rig rig
        = make_rig({{UnitKind::Tank, Side::Enemy, 47, 41}, {UnitKind::Tank, Side::Enemy, 47, 42}});
    const UnitId hurt = rig.own.at(1);
    // The hurt one first: a key's order is the player's (a move appends), and an order that read
    // the same backwards would not show the reading keeps it.
    const RowSlot slot{{hurt, rig.own.at(0), rig.own.at(2)}};
    const auto fraction_of = [&rig](UnitId id) {
        return static_cast<float>(rig.sim.find(id)->hp)
               / static_cast<float>(sim::profile(UnitKind::Tank).hp);
    };
    for (int tick = 0; tick < 600 && rig.sim.find(hurt)->hp == sim::profile(UnitKind::Tank).hp;
         ++tick) {
        rig.sim.step();
    }
    ASSERT_LT(rig.sim.find(hurt)->hp, sim::profile(UnitKind::Tank).hp) << "nothing was hurt";
    ASSERT_TRUE(rig.sim.find(hurt)->alive);
    const std::optional<SlotReading> hurt_reading = read_slot(rig.sim, slot);
    ASSERT_TRUE(hurt_reading.has_value());
    if (!hurt_reading.has_value()) {
        return; // unreachable once the ASSERT above has passed: for the analyzer, not the test
    }
    EXPECT_EQ(hurt_reading->fractions,
              (std::vector<float>{fraction_of(hurt), fraction_of(rig.own.at(0)),
                                  fraction_of(rig.own.at(2))}))
        << "one per vehicle, in slot order";
    ASSERT_FALSE(hurt_reading->fractions.empty());
    EXPECT_LT(hurt_reading->fractions.front(), hurt_reading->fractions.back())
        << "the far tank is untouched, so the order is visible";

    step_until_dead(rig.sim, hurt);
    // The anchor: the corpse is still in the sim's table, so skipping it is the reading's doing.
    ASSERT_NE(rig.sim.find(hurt), nullptr);
    const std::optional<SlotReading> dead_reading = read_slot(rig.sim, slot);
    ASSERT_TRUE(dead_reading.has_value());
    if (!dead_reading.has_value()) {
        return; // unreachable once the ASSERT above has passed: for the analyzer, not the test
    }
    EXPECT_EQ(dead_reading->fractions,
              (std::vector<float>{fraction_of(rig.own.at(0)), fraction_of(rig.own.at(2))}))
        << "the corpse contributes none";
    EXPECT_EQ(dead_reading->fractions.size(), dead_reading->count);
}

TEST(RowSlots, ADeadUnitDoesNotReadEvenBeforeTheRowIsUpdated) {
    sim::Sim sim = sim::Sim::create(sim::Scenario{kSeed, middle_dies(false)});
    RowState row;
    row.update(sim, Side::Player, 0);
    step_until_dead(sim, sim.units().at(1).id);
    EXPECT_FALSE(read_slot(sim, row.slots.at(group_slot(2))).has_value())
        << "a stale row must not show a dead key";
}

TEST(RowSlots, TheLabelsAreTheShortNames) {
    EXPECT_EQ(kind_label(UnitKind::Tank, Faction::Human), "TANK");
    EXPECT_EQ(kind_label(UnitKind::HoverTank, Faction::Human), "HOVER");
    EXPECT_EQ(kind_label(UnitKind::MortarBike, Faction::Human), "MORTAR BIKE");
    EXPECT_EQ(kind_label(UnitKind::RocketTank, Faction::Human), "ROCKET TANK");
    EXPECT_EQ(kind_label(UnitKind::Turret, Faction::Human), "TURRET");
    EXPECT_EQ(kind_label(UnitKind::Factory, Faction::Human), "FACTORY");
    EXPECT_EQ(kind_label(UnitKind::Recycler, Faction::Human), "RECYCLER");
    EXPECT_EQ(kind_label(UnitKind::Scout, Faction::Human), "SCOUT");
    EXPECT_EQ(kind_label(UnitKind::MslScout, Faction::Human), "MSL SCOUT");
}

// THE NAME TABLE IS KEYED BY (KIND, FACTION) (REQUIREMENTS.md section 9). The human and the alien
// build lists already name the same kinds differently; the readout, the command row and the attack
// list now read the same table. The deployed scavenger is an EXTRACTOR to BOTH (Harri, BZ2,
// 2026-11-05).
TEST(RowSlots, AnAlienMinerIsAHarvesterAndAHumanOneIsAScavenger) {
    EXPECT_EQ(kind_label(UnitKind::Scavenger, Faction::Human), "SCAVENGER");
    EXPECT_EQ(kind_label(UnitKind::Scavenger, Faction::Alien), "HARVESTER");
}

TEST(RowSlots, ADeployedMinerIsAnExtractorWhicheverFactionOwnsIt) {
    EXPECT_EQ(kind_label(UnitKind::DeployedScavenger, Faction::Human), "EXTRACTOR");
    EXPECT_EQ(kind_label(UnitKind::DeployedScavenger, Faction::Alien), "EXTRACTOR");
}

TEST(RowSlots, TheAliensNameTheirTurretAndTugAsTheirBuildListDoes) {
    EXPECT_EQ(kind_label(UnitKind::Turret, Faction::Human), "TURRET");
    EXPECT_EQ(kind_label(UnitKind::Turret, Faction::Alien), "GUARDIAN");
    EXPECT_EQ(kind_label(UnitKind::DeployedTurret, Faction::Human), "TURRET");
    EXPECT_EQ(kind_label(UnitKind::DeployedTurret, Faction::Alien), "GUARDIAN");
    EXPECT_EQ(kind_label(UnitKind::Tug, Faction::Human), "TUG");
    EXPECT_EQ(kind_label(UnitKind::Tug, Faction::Alien), "HAULER");
}

TEST(RowSlots, AKindWithOneNameKeepsItForBothFactions) {
    for (const Faction faction : {Faction::Human, Faction::Alien}) {
        EXPECT_EQ(kind_label(UnitKind::Tank, faction), "TANK");
        EXPECT_EQ(kind_label(UnitKind::Recycler, faction), "RECYCLER");
        EXPECT_EQ(kind_label(UnitKind::Scout, faction), "SCOUT");
    }
}

// Harri: "EXTRACTOR ... is the correct BattleZone 2 name of a deployed scavenger". The name is the
// kind's own, read from `kind_label`; the scavenger on wheels keeps its name and nothing else
// moves.
TEST(RowSlots, ADeployedScavengerIsAnExtractorAndTheScavengerOnWheelsIsNot) {
    EXPECT_EQ(kind_label(UnitKind::DeployedScavenger, Faction::Human), "EXTRACTOR");
    EXPECT_EQ(kind_label(UnitKind::Scavenger, Faction::Human), "SCAVENGER");
    EXPECT_NE(kind_label(UnitKind::DeployedScavenger, Faction::Human),
              kind_label(UnitKind::Scavenger, Faction::Human));
    EXPECT_EQ(static_cast<int>(UnitKind::DeployedScavenger), 15) << "the identity did not move";
    EXPECT_EQ(kind_label(UnitKind::DeployedRecycler, Faction::Human), "RECYCLER");
    EXPECT_EQ(kind_label(UnitKind::DeployedTurret, Faction::Human), "TURRET");
}

// ------------------------------------------------------------------ the bar's look (BAR-LOOK)

constexpr std::array<float, 3> kBrightGreen{0.15F, 0.95F, 0.25F};
constexpr std::array<float, 3> kYellow{1.00F, 0.85F, 0.10F};
constexpr std::array<float, 3> kRed{1.00F, 0.15F, 0.10F};
constexpr std::array<float, 3> kNearBlack{0.12F, 0.05F, 0.05F};
constexpr float kColourTolerance = 1e-4F;

/// The one segment `fraction` alone makes.
[[nodiscard]] std::array<float, 3> ramp(float fraction) {
    const std::array<float, 1> one{fraction};
    const std::vector<BarSegment> segments = bar_segments(one);
    EXPECT_EQ(segments.size(), 1U);
    return segments.empty() ? std::array<float, 3>{-1.0F, -1.0F, -1.0F} : segments.front().rgb;
}

void expect_colour(const std::array<float, 3>& got, const std::array<float, 3>& want) {
    for (std::size_t c = 0; c < 3; ++c) {
        EXPECT_NEAR(got.at(c), want.at(c), kColourTolerance) << "channel " << c;
    }
}

TEST(BarLook, OneSegmentPerVehicleInSlotOrder) {
    const std::array<float, 4> fractions{1.0F, 0.5F, 0.2F, 0.9F};
    const std::vector<BarSegment> segments = bar_segments(fractions);
    ASSERT_EQ(segments.size(), fractions.size());
    for (std::size_t i = 0; i < fractions.size(); ++i) {
        EXPECT_FLOAT_EQ(segments.at(i).fraction, fractions.at(i)) << "segment " << i;
        EXPECT_EQ(segments.at(i).rgb, ramp(fractions.at(i))) << "segment " << i;
    }
}

TEST(BarLook, HealthyIsBrightGreen) { expect_colour(ramp(1.0F), kBrightGreen); }

TEST(BarLook, AtTwoThirdsIsYellow) { expect_colour(ramp(0.66F), kYellow); }

TEST(BarLook, AtOneThirdIsRed) { expect_colour(ramp(0.33F), kRed); }

TEST(BarLook, AtZeroIsNearlyBlackButNotBlack) {
    const std::array<float, 3> floor = ramp(0.0F);
    expect_colour(floor, kNearBlack);
    for (std::size_t c = 0; c < 3; ++c) {
        // The plate behind the bar is black: a black segment would read as no vehicle at all.
        EXPECT_GT(floor.at(c), 0.0F) << "channel " << c;
    }
}

TEST(BarLook, InterpolatesBetweenAnchors) {
    // Strictly between its two anchors on every channel where they differ.
    const auto between
        = [](float fraction, const std::array<float, 3>& low, const std::array<float, 3>& high) {
              const std::array<float, 3> got = ramp(fraction);
              for (std::size_t c = 0; c < 3; ++c) {
                  const float lo = std::min(low.at(c), high.at(c));
                  const float hi = std::max(low.at(c), high.at(c));
                  if (lo == hi) {
                      EXPECT_NEAR(got.at(c), lo, kColourTolerance) << fraction << " channel " << c;
                  } else {
                      EXPECT_GT(got.at(c), lo) << fraction << " channel " << c;
                      EXPECT_LT(got.at(c), hi) << fraction << " channel " << c;
                  }
              }
          };
    between(0.5F, kRed, kYellow);
    between(0.83F, kYellow, kBrightGreen);
    between(0.165F, kNearBlack, kRed);
}

TEST(BarLook, NoVehiclesGivesNoSegments) { EXPECT_TRUE(bar_segments({}).empty()); }

// ------------------------------------------------------------------ the keys

TEST(RowKeys, F1SelectsItsGroupFromWhereItCannotBeSeen) {
    Rig rig = make_rig();
    const UnitId behind = rig.own.at(2);
    ASSERT_FALSE(mouse_could_find(rig, behind))
        << "the third tank is behind the camera: the mouse must not be able to pick it";
    Interaction player{rig.own.at(0)};
    player.handle(group_key(3), rig.sim, rig.options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{behind}));
    EXPECT_TRUE(player.message().empty());
}

TEST(RowKeys, AGroupOfSeveralSelectsAllOfThem) {
    Rig rig = make_rig();
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1), rig.own.at(2)};
    Interaction player{rig.own.at(0)};
    player.handle(group_key(1), rig.sim, rig.options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{rig.own.at(0), rig.own.at(1), rig.own.at(2)}));
}

TEST(RowKeys, TheDigitRowSelectsNothing) {
    Rig rig = make_rig();
    Interaction player{rig.own.at(0)};
    player.handle(key_frame(input::kKey1), rig.sim, rig.options);
    EXPECT_TRUE(selected(player).empty()) << "a digit is a mark key, never a group key";
    // `1` is the BUILDING key now (tests/test_building_keys.cpp): the rig has no recycler, so the
    // digit says that rather than selecting some vehicle's group.
    EXPECT_EQ(player.message(), "You have no recycler.");
}

TEST(RowKeys, SpaceSelectsTheOneUnitThePlayerIsLookingAt) {
    Rig rig = make_rig();
    Interaction player{rig.own.at(0)};
    aim_at_unit(rig,
                rig.own.at(3)); // the mortar bike alone: no group key needed, just the crosshair
    player.handle(key_frame(input::kKeySpace), rig.sim, rig.options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{rig.own.at(3)}));
}

TEST(RowKeys, TheSelectedGroupObeysFollowWithNoNewPlumbing) {
    Rig rig = make_rig();
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1), rig.own.at(2)};
    Interaction player{rig.own.at(0)};
    player.handle(group_key(1), rig.sim, rig.options); // three tanks
    aim_at_unit(rig, rig.own.at(3));                   // the mortar bike, which is NOT in the group
    player.handle(key_frame(input::kKeyF), rig.sim, rig.options);
    // Two orders, not three: the tank the player is SITTING IN is not sent anywhere, and it is
    // own.at(0). So the group order reaches the rest of the group and leaves the driven one alone.
    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 2U) << "one order per unit of the group, less the one being driven";
    for (const sim::Order& order : orders) {
        EXPECT_TRUE(order.unit == rig.own.at(1) || order.unit == rig.own.at(2));
        const auto* follow = std::get_if<sim::orders::Follow>(&order.payload);
        ASSERT_NE(follow, nullptr);
        EXPECT_EQ(follow->target, rig.own.at(3));
    }
}

TEST(RowKeys, EveryKeySelectsItsOwnSlotAndReplacesTheLast) {
    Rig rig = make_rig();
    Interaction player{rig.own.at(0)};
    player.handle(group_key(1), rig.sim, rig.options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{rig.own.at(0)}));
    player.handle(group_key(4), rig.sim, rig.options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{rig.own.at(3)})) << "the mortar bike alone";
    player.handle(group_key(5), rig.sim, rig.options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{rig.own.at(4)})) << "the turret alone";
}

TEST(RowKeys, AnEmptyKeyLeavesTheSelectionAloneAndSaysSo) {
    Rig rig = make_rig(); // five vehicles: F6..F10 are empty
    Interaction player{rig.own.at(0)};
    player.handle(group_key(1), rig.sim, rig.options);
    ASSERT_EQ(selected(player).size(), 1U);
    player.handle(group_key(7), rig.sim, rig.options);
    EXPECT_EQ(selected(player), (std::vector<UnitId>{rig.own.at(0)}));
    EXPECT_EQ(player.message(), "You have no group F7.");
    EXPECT_EQ(empty_key_message(7), "You have no group F7.");
    EXPECT_EQ(empty_key_message(10), "You have no group F10.");
}

TEST(RowKeys, AFrameWithNoRowHasNoGroups) {
    Rig rig = make_rig();
    rig.options.row = nullptr;
    Interaction player{rig.own.at(0)};
    player.handle(group_key(1), rig.sim, rig.options);
    EXPECT_TRUE(selected(player).empty());
    EXPECT_EQ(player.message(), "You have no group F1.");
}

// ------------------------------------------------------------------ the drawing

/// One vertex of the row's own geometry, back in frame pixels.
struct Px {
    float x{};
    float y{};
    std::array<float, 3> colour{};
    float depth{}; ///< along the ray: nearer is smaller, as the renderer's depth test reads it
};

constexpr float kMarginPx = 6.0F;
constexpr float kGapPx = 6.0F;
constexpr float kSlotPx = 72.0F; ///< the design width: 14 of them and their gaps fit 1280 easily
/// The plate ends at 6 + 34 = 40; the icon's reserved 72 px square hangs under it (1 px gap), and
/// the ticks start 1 px under that: 40 + 1 + 72 + 1 = 114.
constexpr float kTickTopPx = 114.0F;
constexpr float kTickBottomPx = kTickTopPx + 14.0F;
constexpr float kTickWidthPx = 4.0F;
constexpr float kTickPitchPx = 7.0F; ///< 4 wide and 3 apart

[[nodiscard]] float slot_left(std::size_t index) {
    return kMarginPx + (static_cast<float>(index) * (kSlotPx + kGapPx));
}

/// What `options.row` added to the frame, as pixels: the frame with the row, less the same frame
/// without. The HUD block is contiguous, so the added vertices are one run.
[[nodiscard]] std::vector<Px> row_pixels(const sim::Sim& sim, SceneOptions options,
                                         std::span<const UnitId> chosen = {}) {
    RowState* row = options.row;
    options.row = nullptr;
    const Scene base = build_scene(sim, options, chosen);
    options.row = row;
    const Scene with = build_scene(sim, options, chosen);
    std::vector<Px> out;
    if (with.vertices.size() < base.vertices.size()) {
        ADD_FAILURE() << "the row removed geometry";
        return out;
    }
    const std::size_t added = with.vertices.size() - base.vertices.size();
    // Members, not bytes: SceneVertex has padding, so its object representation is not unique and a
    // memcmp of ONE vertex is unsound (clang-tidy's suspicious-memory-comparison -- which the
    // repo's buffer-wide memcmps in test_scene.cpp do not trigger, because the check matches a
    // single object's size).
    const auto same_vertex = [](const SceneVertex& a, const SceneVertex& b) {
        return a.position == b.position && a.colour == b.colour && a.alpha == b.alpha && a.u == b.u
               && a.v == b.v;
    };
    std::size_t first = 0;
    while (first < base.vertices.size()
           && same_vertex(base.vertices.at(first), with.vertices.at(first))) {
        ++first;
    }
    for (std::size_t i = first + added; i < with.vertices.size(); ++i) {
        EXPECT_TRUE(same_vertex(base.vertices.at(i - added), with.vertices.at(i)))
            << "the row's vertices are one contiguous run";
    }
    for (std::size_t i = first; i < first + added; ++i) {
        const SceneVertex& v = with.vertices.at(i);
        const Projected p
            = project(options.camera, options.extent, v.position[0], v.position[1], v.position[2]);
        out.push_back(Px{p.x, p.y, v.colour, p.depth});
    }
    return out;
}

/// How far past a key's own edges a pixel still belongs to it: the first tick's outline is one
/// pixel (`kStripTickOutlinePixels`) outside its box, which stands on the key's left edge, plus
/// half a pixel of slack for the projection. The keys are 6 px apart, so nothing is ambiguous.
constexpr float kSlotReachPx = 1.5F;

/// The slot a pixel belongs to, or -1 for the gaps between them (nothing but an outline's pixel is
/// ever drawn there).
[[nodiscard]] int slot_at(float x) {
    const int index
        = static_cast<int>(std::floor((x - kMarginPx + kSlotReachPx) / (kSlotPx + kGapPx)));
    if (index < 0 || index >= static_cast<int>(kRowSlots)) {
        return -1;
    }
    return x <= slot_left(static_cast<std::size_t>(index)) + kSlotPx + kSlotReachPx ? index : -1;
}

[[nodiscard]] std::vector<int> drawn_slots(const std::vector<Px>& pixels) {
    std::vector<int> slots;
    for (const Px& p : pixels) {
        const int slot = slot_at(p.x);
        EXPECT_GE(slot, 0) << "geometry in a gap or off the row at x=" << p.x;
        if (slot >= 0 && std::find(slots.begin(), slots.end(), slot) == slots.end()) {
            slots.push_back(slot);
        }
    }
    std::sort(slots.begin(), slots.end());
    return slots;
}

TEST(RowDrawing, OnlyTheOccupiedKeysAreDrawnEachInItsOwnFixedSpot) {
    Rig rig = make_rig();
    EXPECT_EQ(drawn_slots(row_pixels(rig.sim, rig.options)), (std::vector<int>{4, 5, 6, 7, 8}))
        << "F1..F5, and nothing for ~ 1 2 3 or F6..F10";
}

TEST(RowDrawing, TheRowIsNotDrawnWithoutOne) {
    Rig rig = make_rig();
    const Scene with = build_scene(rig.sim, rig.options);
    rig.options.row = nullptr;
    EXPECT_LT(build_scene(rig.sim, rig.options).vertices.size(), with.vertices.size());
}

TEST(RowDrawing, AnEmptyRowDrawsNothingAtAll) {
    // No dim ink, no placeholder, no zero: not one vertex differs from a frame with no row.
    Rig rig = make_rig();
    RowState empty;
    rig.options.row = &empty;
    const Scene with_empty = build_scene(rig.sim, rig.options);
    rig.options.row = nullptr;
    const Scene without = build_scene(rig.sim, rig.options);
    ASSERT_EQ(with_empty.vertices.size(), without.vertices.size());
    EXPECT_EQ(std::memcmp(with_empty.vertices.data(), without.vertices.data(),
                          without.vertices.size() * sizeof(SceneVertex)),
              0);
}

TEST(RowDrawing, AnEmptiedSlotLeavesABlankSpaceAndTheOthersDoNotMove) {
    Rig rig = make_rig();
    const std::vector<Px> full = row_pixels(rig.sim, rig.options);
    rig.row.slots.at(group_slot(2)).units.clear(); // F2's group is gone
    const std::vector<Px> gapped = row_pixels(rig.sim, rig.options);
    EXPECT_EQ(drawn_slots(gapped), (std::vector<int>{4, 6, 7, 8})) << "F2's space stays blank";
    const auto in_slot = [](const std::vector<Px>& pixels, int slot) {
        std::vector<Px> mine;
        std::copy_if(pixels.begin(), pixels.end(), std::back_inserter(mine),
                     [slot](const Px& p) { return slot_at(p.x) == slot; });
        return mine;
    };
    for (const int slot : {4, 6, 7, 8}) {
        const std::vector<Px> before = in_slot(full, slot);
        const std::vector<Px> after = in_slot(gapped, slot);
        ASSERT_EQ(before.size(), after.size()) << "slot " << slot;
        for (std::size_t i = 0; i < before.size(); ++i) {
            EXPECT_EQ(before.at(i).x, after.at(i).x) << "slot " << slot << " moved";
        }
    }
}

TEST(RowDrawing, TheFactoryIsDrawnOnKeyTwoAndTheNavKeyOnlyWithAMark) {
    Rig rig = make_rig({{UnitKind::Factory, Side::Player, 30, 30}});
    EXPECT_EQ(drawn_slots(row_pixels(rig.sim, rig.options)), (std::vector<int>{2, 4, 5, 6, 7, 8}))
        << "the factory on 2, the five vehicles on F1..F5";
    rig.row.update(rig.sim, Side::Player, 3);
    EXPECT_EQ(drawn_slots(row_pixels(rig.sim, rig.options)),
              (std::vector<int>{0, 2, 4, 5, 6, 7, 8}))
        << "~ appears with the marks";
}

/// The tick's ink: anything in the ticks' rows that is not their dark track, the white frame or the
/// plate's black face. The ticks' colours are a continuous ramp, so they are found by what they
/// are not.
[[nodiscard]] bool is_fill(const Px& p) {
    return p.colour != kStripTickOutline && p.colour != std::array<float, 3>{0.95F, 0.95F, 0.95F}
           && p.colour != std::array<float, 3>{0.0F, 0.0F, 0.0F};
}

/// One drawn tick of a slot's row, measured off the frame.
struct TickRun {
    float top{};
    float bottom{};
    float left{};
    float right{};
    std::array<float, 3> colour{};
};

constexpr float kEdgeTolerance = 0.05F;

/// The slot's ticks, left to right. They hang below the icon's square, so they are found below it;
/// each tick is a quad with two distinct x edges, and they are 3 px apart, so the sorted distinct
/// edges pair off one tick at a time.
[[nodiscard]] std::vector<TickRun> tick_runs(const std::vector<Px>& pixels, int slot) {
    std::vector<Px> fill;
    std::copy_if(pixels.begin(), pixels.end(), std::back_inserter(fill), [slot](const Px& p) {
        return slot_at(p.x) == slot && p.y >= kTickTopPx - 0.1F && is_fill(p);
    });
    std::vector<float> edges;
    for (const Px& p : fill) {
        if (std::none_of(edges.begin(), edges.end(),
                         [&p](float x) { return std::abs(x - p.x) < kEdgeTolerance; })) {
            edges.push_back(p.x);
        }
    }
    std::sort(edges.begin(), edges.end());
    std::vector<TickRun> runs;
    if (edges.size() % 2 != 0) {
        ADD_FAILURE() << "slot " << slot << ": an odd number of tick edges";
        return runs;
    }
    for (std::size_t i = 0; i < edges.size(); i += 2) {
        TickRun run{1.0e9F, -1.0e9F, edges.at(i), edges.at(i + 1), {}};
        bool first = true;
        for (const Px& p : fill) {
            if (p.x < run.left - kEdgeTolerance || p.x > run.right + kEdgeTolerance) {
                continue;
            }
            run.top = std::min(run.top, p.y);
            run.bottom = std::max(run.bottom, p.y);
            if (first) {
                run.colour = p.colour;
                first = false;
            }
            EXPECT_EQ(p.colour, run.colour) << "slot " << slot << ": a tick is one colour";
        }
        runs.push_back(run);
    }
    return runs;
}

/// A row of upright ticks: the first on the key's own left edge, each 4 px wide and 14 tall and 7
/// px from the one before, clear of the icon's square above -- the same size whatever the group
/// holds and however hurt it is, so a tick is taller than it is wide.
void expect_ticks(const std::vector<TickRun>& runs, int slot) {
    ASSERT_FALSE(runs.empty());
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const float left
            = slot_left(static_cast<std::size_t>(slot)) + (kTickPitchPx * static_cast<float>(i));
        EXPECT_NEAR(runs.at(i).left, left, kEdgeTolerance) << "tick " << i;
        EXPECT_NEAR(runs.at(i).right - runs.at(i).left, kTickWidthPx, kEdgeTolerance)
            << "tick " << i;
        EXPECT_NEAR(runs.at(i).top, kTickTopPx, kEdgeTolerance) << "tick " << i;
        EXPECT_NEAR(runs.at(i).bottom, kTickBottomPx, kEdgeTolerance) << "tick " << i;
        EXPECT_GT(runs.at(i).bottom - runs.at(i).top, 2.0F * (runs.at(i).right - runs.at(i).left))
            << "tick " << i << " is upright, not a square";
    }
}

TEST(RowDrawing, AVehicleKeyHasAFullTickAtFullHealth) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const std::vector<TickRun> runs = tick_runs(pixels, 4);
    ASSERT_EQ(runs.size(), 1U) << "one vehicle, one tick";
    expect_ticks(runs, 4);
    EXPECT_EQ(runs.front().colour, (std::array<float, 3>{0.15F, 0.95F, 0.25F})) << "bright green";
}

// Harri: "Enemy ships' health bar is always red. They need to be easy to distinguish from my own
// ships' health." Red for them, the ramp for mine: the pair is the whole point.
TEST(RowDrawing, AnEnemysReadoutBarIsRedAtFullHealthWhileMyRowBarIsGreen) {
    Rig rig = make_rig();
    UnitId enemy{};
    for (const sim::Unit& unit : rig.sim.units()) {
        if (unit.side == Side::Enemy) {
            enemy = unit.id;
        }
    }
    ASSERT_TRUE(enemy.valid());
    ASSERT_EQ(rig.sim.find(enemy)->hp, sim::profile(UnitKind::Tank).hp) << "a full-health enemy";

    SceneOptions plain = rig.options;
    plain.row = nullptr;
    const Scene bare = build_scene(rig.sim, plain);
    plain.attack_target = enemy;
    const Scene with = build_scene(rig.sim, plain);
    ASSERT_GT(with.vertices.size(), bare.vertices.size()) << "the readout was not drawn";
    // The readout is the run of vertices `with` has that `bare` does not: cut the common tail away,
    // and the bar's fill is the last quad of what is left.
    const auto same_vertex = [](const SceneVertex& a, const SceneVertex& b) {
        return a.position == b.position && a.colour == b.colour && a.alpha == b.alpha && a.u == b.u
               && a.v == b.v;
    };
    std::size_t tail = 0;
    while (tail < bare.vertices.size()
           && same_vertex(bare.vertices.at(bare.vertices.size() - 1 - tail),
                          with.vertices.at(with.vertices.size() - 1 - tail))) {
        ++tail;
    }
    const std::array<float, 3> fill = with.vertices.at(with.vertices.size() - tail - 1).colour;
    EXPECT_EQ(fill, kEnemyBarRed) << "an enemy's bar is red";
    const std::array<float, 3> friendly
        = tick_runs(row_pixels(rig.sim, rig.options), 4).front().colour;
    EXPECT_EQ(friendly, bar_segments(std::array<float, 1>{1.0F}).front().rgb)
        << "and mine, at full health, is still the green end of the ramp";
    EXPECT_NE(fill, friendly);
}

TEST(RowDrawing, TheTicksAreOnePerVehicleColouredNotShrunkByItsHealth) {
    Rig rig
        = make_rig({{UnitKind::Tank, Side::Enemy, 47, 41}, {UnitKind::Tank, Side::Enemy, 47, 42}});
    // F2's tank is the one under fire. Group it with the healthy first tank, F2 left blank.
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1)};
    rig.row.slots.at(group_slot(2)).units.clear();
    const std::vector<TickRun> healthy = tick_runs(row_pixels(rig.sim, rig.options), 4);
    for (int tick = 0;
         tick < 600 && rig.sim.find(rig.own.at(1))->hp == sim::profile(UnitKind::Tank).hp; ++tick) {
        rig.sim.step();
    }
    ASSERT_LT(rig.sim.find(rig.own.at(1))->hp, sim::profile(UnitKind::Tank).hp)
        << "nothing was hurt, so nothing is proved";
    const std::vector<TickRun> hurt = tick_runs(row_pixels(rig.sim, rig.options), 4);
    ASSERT_EQ(hurt.size(), 2U) << "x2, two ticks";
    expect_ticks(hurt, 4);
    ASSERT_EQ(healthy.size(), hurt.size());
    for (std::size_t i = 0; i < hurt.size(); ++i) {
        EXPECT_NEAR(hurt.at(i).top, healthy.at(i).top, kEdgeTolerance) << "size, not colour";
        EXPECT_NEAR(hurt.at(i).bottom, healthy.at(i).bottom, kEdgeTolerance) << "size, not colour";
        EXPECT_NEAR(hurt.at(i).left, healthy.at(i).left, kEdgeTolerance) << "size, not colour";
        EXPECT_NEAR(hurt.at(i).right, healthy.at(i).right, kEdgeTolerance) << "size, not colour";
    }
    EXPECT_EQ(hurt.at(0).colour, healthy.at(0).colour) << "the unhurt tick did not change";
    EXPECT_NE(hurt.at(1).colour, healthy.at(1).colour) << "exactly the hurt vehicle's tick changed";
    // Each vehicle's own hit points, straight off the sim, in F1's order.
    std::vector<float> fractions;
    for (const UnitId id : rig.row.slots.at(group_slot(1)).units) {
        fractions.push_back(static_cast<float>(rig.sim.find(id)->hp)
                            / static_cast<float>(sim::profile(UnitKind::Tank).hp));
    }
    const std::vector<BarSegment> want = bar_segments(fractions);
    ASSERT_EQ(want.size(), hurt.size());
    for (std::size_t i = 0; i < hurt.size(); ++i) {
        EXPECT_EQ(hurt.at(i).colour, want.at(i).rgb) << "tick " << i << " is its own vehicle's";
    }
    EXPECT_NE(hurt.at(1).colour, hurt.at(0).colour) << "the hurt one reads differently";
}

/// Harri: the colours go "green -> yellow -> red -> black with gradual changes, not stepped or
/// quantized". Whole 8-bit levels are what the frame can hold, so two hit-point counts that differ
/// by `kFewHp` must land on pixel values at least `kVisibleLevels` apart, at every part of the
/// ramp.
TEST(RowDrawing, TwoVehiclesAFewHitPointsApartAreVisiblyDifferentColours) {
    constexpr int kFewHp = 3;
    constexpr float kVisibleLevels = 4.0F;
    const float ceiling = static_cast<float>(sim::profile(UnitKind::Tank).hp);
    for (const float base : {0.95F, 0.80F, 0.55F, 0.40F, 0.25F, 0.10F, 0.02F}) {
        const float other = base + (static_cast<float>(kFewHp) / ceiling);
        const std::array<float, 2> pair{base, other};
        const std::vector<BarSegment> two = bar_segments(pair);
        float most = 0.0F;
        for (std::size_t c = 0; c < 3; ++c) {
            most = std::max(most, std::abs(two.at(0).rgb.at(c) - two.at(1).rgb.at(c)) * 255.0F);
        }
        EXPECT_GE(most, kVisibleLevels) << base << " vs " << other << ": a few hp must show";
    }
    // And through the drawing: one tank is hurt a few hp more than the other and the two ticks'
    // pixel colours differ, the vertex colour reaching the frame unbanded.
    Rig rig
        = make_rig({{UnitKind::Tank, Side::Enemy, 47, 41}, {UnitKind::Tank, Side::Enemy, 47, 42}});
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1)};
    rig.row.slots.at(group_slot(2)).units.clear();
    const std::uint16_t full = sim::profile(UnitKind::Tank).hp;
    for (int tick = 0; tick < 4000 && rig.sim.find(rig.own.at(1))->hp > full - 12; ++tick) {
        rig.sim.step();
    }
    const std::uint16_t hp_now = rig.sim.find(rig.own.at(1))->hp;
    ASSERT_LT(hp_now, full) << "nothing was hurt, so nothing is proved";
    const std::array<float, 3> first = tick_runs(row_pixels(rig.sim, rig.options), 4).at(1).colour;
    for (int tick = 0; tick < 4000 && rig.sim.find(rig.own.at(1))->hp + kFewHp > hp_now; ++tick) {
        rig.sim.step();
    }
    ASSERT_LE(rig.sim.find(rig.own.at(1))->hp + kFewHp, hp_now);
    const std::array<float, 3> later = tick_runs(row_pixels(rig.sim, rig.options), 4).at(1).colour;
    EXPECT_NE(first, later) << "a few hit points did not move the drawn colour";
}

TEST(RowDrawing, ThreeVehiclesStandInARowOfThreeSameSizedTicks) {
    Rig rig = make_rig();
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1), rig.own.at(2)};
    const std::vector<TickRun> runs = tick_runs(row_pixels(rig.sim, rig.options), 4);
    ASSERT_EQ(runs.size(), 3U);
    expect_ticks(runs, 4);
    // Left to right, not top to bottom: the positions differ HORIZONTALLY and the sizes are equal.
    // A column layout fails this, the point of the row.
    for (std::size_t i = 1; i < runs.size(); ++i) {
        EXPECT_GT(runs.at(i).left, runs.at(i - 1).right) << "tick " << i << " is to the right";
        EXPECT_NEAR(runs.at(i).top, runs.at(0).top, kEdgeTolerance) << "tick " << i << " same row";
        EXPECT_NEAR(runs.at(i).right - runs.at(i).left, runs.at(0).right - runs.at(0).left,
                    kEdgeTolerance)
            << "tick " << i << " same width";
        EXPECT_NEAR(runs.at(i).bottom - runs.at(i).top, runs.at(0).bottom - runs.at(0).top,
                    kEdgeTolerance)
            << "tick " << i << " same height";
    }
    EXPECT_NEAR(runs.front().left, slot_left(4), kEdgeTolerance) << "left-justified on the key";
    // A third vehicle adds a tick on the right and moves neither of the others.
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1)};
    const std::vector<TickRun> two = tick_runs(row_pixels(rig.sim, rig.options), 4);
    ASSERT_EQ(two.size(), 2U);
    for (std::size_t i = 0; i < two.size(); ++i) {
        EXPECT_NEAR(runs.at(i).left, two.at(i).left, kEdgeTolerance) << "tick " << i;
        EXPECT_NEAR(runs.at(i).top, two.at(i).top, kEdgeTolerance) << "tick " << i;
    }
}

TEST(RowDrawing, ADeadVehiclesTickIsRemovedAndTheRestCloseUpToTheLeft) {
    Rig rig
        = make_rig({{UnitKind::Tank, Side::Enemy, 47, 41}, {UnitKind::Tank, Side::Enemy, 47, 42}});
    // The one under fire is in the MIDDLE of the row, so its neighbour on the right must move.
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1), rig.own.at(2)};
    rig.row.slots.at(group_slot(2)).units.clear();
    ASSERT_EQ(tick_runs(row_pixels(rig.sim, rig.options), 4).size(), 3U);
    step_until_dead(rig.sim, rig.own.at(1));
    // The row is NOT updated: the corpse is still in F1, and still the tick does not draw it.
    ASSERT_EQ(rig.row.slots.at(group_slot(1)).units.size(), 3U);
    const std::vector<TickRun> runs = tick_runs(row_pixels(rig.sim, rig.options), 4);
    ASSERT_EQ(runs.size(), 2U) << "removed, not drawn black";
    expect_ticks(runs, 4); // at 0 and 7 px: closed up, with no hole at 7 and a tick at 14
    const std::array<float, 2> survivors{static_cast<float>(rig.sim.find(rig.own.at(0))->hp)
                                             / static_cast<float>(sim::profile(UnitKind::Tank).hp),
                                         static_cast<float>(rig.sim.find(rig.own.at(2))->hp)
                                             / static_cast<float>(sim::profile(UnitKind::Tank).hp)};
    const std::vector<BarSegment> want = bar_segments(survivors);
    EXPECT_EQ(runs.at(0).colour, want.at(0).rgb);
    EXPECT_EQ(runs.at(1).colour, want.at(1).rgb) << "the third vehicle's tick moved into the gap";
}

TEST(RowDrawing, AnAbsurdGroupFillsTheRowsRoomOfTenAndStops) {
    // More tanks than the row has room for (ten).
    constexpr int kCrowd = 14;
    std::vector<Spawn> crowd;
    crowd.reserve(kCrowd);
    for (int i = 0; i < kCrowd; ++i) {
        crowd.push_back({UnitKind::Tank, Side::Player, 10 + (i % 7), 10 + (i / 7)});
    }
    Rig rig = make_rig(crowd);
    std::vector<UnitId> tanks;
    for (const UnitId id : rig.own) {
        if (rig.sim.find(id)->kind == UnitKind::Tank) {
            tanks.push_back(id);
        }
    }
    ASSERT_GT(tanks.size(), 10U);
    rig.row.slots.at(group_slot(1)).units = tanks;
    const std::vector<TickRun> runs = tick_runs(row_pixels(rig.sim, rig.options), 4);
    ASSERT_EQ(runs.size(), 10U) << "as many as fit, left to right";
    expect_ticks(runs, 4);
    EXPECT_LT(runs.back().right, slot_left(4) + kSlotPx) << "ten fit inside their own key";
}

/// The right edge of the notice's yellow plate in `options`, in pixels. The row's own pixels
/// exclude the notice (it is in the frame without the row too), so it is read off the whole frame
/// -- and something yellow MUST be found, or a comparison against it proves nothing.
[[nodiscard]] float notice_right_px(const sim::Sim& sim, const SceneOptions& options) {
    constexpr std::array<float, 3> kNoticeYellow{1.0F, 0.85F, 0.10F};
    const Scene scene = build_scene(sim, options);
    float right = -1.0e9F;
    std::size_t yellow = 0;
    for (const SceneVertex& v : scene.vertices) {
        if (v.colour == kNoticeYellow) {
            const Projected p = project(options.camera, options.extent, v.position[0],
                                        v.position[1], v.position[2]);
            right = std::max(right, p.x);
            ++yellow;
        }
    }
    EXPECT_GT(yellow, 0U) << "no notice was drawn, so nothing is proved";
    return right;
}

TEST(RowDrawing, ANoticeStartsBelowTheWholeStripSoNothingOfTheRowIsEverCovered) {
    // The strip hangs 128 px now (plate, a 72 px icon, the ticks), so the notice, which used to sit
    // under the plates, is drawn below the ticks. A long one reaches under the keys by width and
    // still covers nothing: every tick of the crowd is drawn, none cut, none moved.
    constexpr int kCrowd = 8;
    std::vector<Spawn> crowd;
    crowd.reserve(kCrowd);
    for (int i = 0; i < kCrowd; ++i) {
        crowd.push_back({UnitKind::Tank, Side::Player, 10 + (i % 7), 10 + (i / 7)});
    }
    Rig rig = make_rig(crowd);
    std::vector<UnitId> tanks;
    for (const UnitId id : rig.own) {
        if (rig.sim.find(id)->kind == UnitKind::Tank) {
            tanks.push_back(id);
        }
    }
    tanks.resize(kCrowd);
    rig.row.slots.at(group_slot(1)).units = tanks;
    const std::vector<TickRun> clear = tick_runs(row_pixels(rig.sim, rig.options), 4);
    ASSERT_EQ(clear.size(), static_cast<std::size_t>(kCrowd)) << "eight ticks with no notice";
    rig.options.notice = "THIS NOTICE REACHES UNDER KEY F1";
    ASSERT_GT(notice_right_px(rig.sim, rig.options), slot_left(4))
        << "the notice must reach under the key by width";
    constexpr std::array<float, 3> kNoticeYellow{1.0F, 0.85F, 0.10F};
    std::vector<Px> ticks_only;
    float notice_top = 1.0e9F;
    const Scene scene = build_scene(rig.sim, rig.options);
    for (const SceneVertex& v : scene.vertices) {
        if (v.colour == kNoticeYellow) {
            const Projected p = project(rig.options.camera, rig.options.extent, v.position[0],
                                        v.position[1], v.position[2]);
            notice_top = std::min(notice_top, p.y);
        }
    }
    EXPECT_GE(notice_top, kStripBottomPixels) << "the notice is under the strip's bottom edge";
    for (const Px& p : row_pixels(rig.sim, rig.options)) {
        if (p.colour != kNoticeYellow) {
            ticks_only.push_back(p);
        }
    }
    const std::vector<TickRun> after = tick_runs(ticks_only, 4);
    ASSERT_EQ(after.size(), clear.size()) << "no tick was cut short by the notice";
    for (std::size_t i = 0; i < clear.size(); ++i) {
        EXPECT_NEAR(after.at(i).left, clear.at(i).left, kEdgeTolerance) << "a tick moved";
    }
}

TEST(RowDrawing, TheNavKeyHasNoTickAndTheFactoryDoes) {
    Rig rig = make_rig({{UnitKind::Factory, Side::Player, 30, 30}});
    rig.row.update(rig.sim, Side::Player, 1);
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_TRUE(tick_runs(pixels, 0).empty()) << "marks have no hit points";
    const std::vector<TickRun> factory = tick_runs(pixels, 2);
    ASSERT_EQ(factory.size(), 1U) << "a building is one tick";
    expect_ticks(factory, 2);
    EXPECT_EQ(factory.front().colour, (std::array<float, 3>{0.15F, 0.95F, 0.25F}));
}

TEST(RowDrawing, TheRowTouchesNoSimAndTwoSameSeedFramesAreByteIdentical) {
    const auto run = [] {
        Rig rig = make_rig();
        rig.options.notice = "You have no group F7.";
        Interaction player{rig.own.at(0)};
        player.handle(group_key(1), rig.sim, rig.options);
        for (int i = 0; i < 30; ++i) {
            rig.sim.step();
        }
        rig.row.update(rig.sim, Side::Player, 0);
        const std::vector<UnitId> chosen = selected(player);
        return std::make_pair(chosen, build_scene(rig.sim, rig.options, chosen));
    };
    const auto a = run();
    const auto b = run();
    EXPECT_EQ(a.first, b.first);
    ASSERT_EQ(a.second.vertices.size(), b.second.vertices.size());
    EXPECT_EQ(std::memcmp(a.second.vertices.data(), b.second.vertices.data(),
                          a.second.vertices.size() * sizeof(a.second.vertices[0])),
              0);

    Rig rig = make_rig();
    const std::uint64_t hash = rig.sim.state_hash();
    static_cast<void>(build_scene(rig.sim, rig.options));
    EXPECT_EQ(rig.sim.state_hash(), hash);
}

// ------------------------------------------------------- a batch of built units on one key

constexpr std::uint16_t kPlenty = 1000; ///< scrap for any batch below

/// A player's factory with `ore` in the bank, and three mortar bikes standing by: a kind the
/// factory is not asked for here, so what it builds never joins their keys (G186). It makes a
/// BATCH: units the sim BUILT, which arrive carrying the batch their order named, rather than units
/// the scenario placed, which belong to no batch.
[[nodiscard]] sim::Scenario batch_battle(std::uint16_t ore) {
    sim::Scenario s;
    s.seed = kSeed;
    s.objectives = {};
    s.store_capacity = 1000;
    s.start_ore = ore;
    s.spawns = {sim::Spawn{UnitKind::Factory, Side::Player, 52, 45},
                sim::Spawn{UnitKind::MortarBike, Side::Player, 48, 47},
                sim::Spawn{UnitKind::MortarBike, Side::Player, 48, 51},
                sim::Spawn{UnitKind::MortarBike, Side::Player, 48, 55}};
    return s;
}

[[nodiscard]] UnitId the_factory(const sim::Sim& sim) {
    for (const sim::Unit& unit : sim.units()) {
        if (unit.kind == UnitKind::Factory) {
            return unit.id;
        }
    }
    return UnitId{};
}

[[nodiscard]] sim::Order queue_one(UnitId producer, std::uint32_t batch) {
    return sim::Order{producer, sim::orders::Build{UnitKind::Scavenger, batch}};
}

/// Steps until `wanted` units exist past `first`, or gives up: what the queue produced.
[[nodiscard]] std::vector<UnitId> run_until_built(sim::Sim& sim, UnitId first, std::size_t wanted) {
    constexpr int kBudget = 4000;
    for (int i = 0; i < kBudget; ++i) {
        std::vector<UnitId> made;
        for (const sim::Unit& unit : sim.units()) {
            if (unit.id.value > first.value) {
                made.push_back(unit.id);
            }
        }
        if (made.size() >= wanted) {
            return made;
        }
        sim.step();
    }
    return {};
}

/// Which group key holds `id`, or kRowGroups + 1 if the row does not hold it at all.
[[nodiscard]] int key_holding(const RowState& row, UnitId id) {
    for (int n = 1; n <= kRowGroups; ++n) {
        const std::vector<UnitId> units = group_of(row, n);
        if (std::find(units.begin(), units.end(), id) != units.end()) {
            return n;
        }
    }
    return kRowGroups + 1;
}

TEST(RowBatch, TheUnitsOfOneBatchShareTheKeyTheFirstOfThemTook) {
    // THE RULING: a shift-built batch occupies ONE function key. The row cannot see the gesture --
    // it sees the batch the units arrived with, and gives a batch the slot its first member takes.
    // Two haulers built under one token must therefore sit together under a single key.
    sim::Sim sim = sim::Sim::create(batch_battle(kPlenty));
    const UnitId factory = the_factory(sim);
    const UnitId first = sim.units().back().id;
    sim.enqueue(queue_one(factory, 9));
    sim.enqueue(queue_one(factory, 9));
    const std::vector<UnitId> made = run_until_built(sim, first, 2);
    ASSERT_EQ(made.size(), 2U) << "the queue never produced the batch";

    RowState row;
    row.update(sim, Side::Player, 0);
    const int key_a = key_holding(row, made.at(0));
    const int key_b = key_holding(row, made.at(1));
    EXPECT_LT(key_a, kRowGroups + 1) << "a built unit has to be on the row at all";
    EXPECT_EQ(key_a, key_b)
        << "one batch, one key: the second member joins the first member's slot";
    EXPECT_EQ(group_of(row, key_a).size(), 2U) << "and that key holds the batch, no one else";
}

TEST(RowBatch, TwoLoneBuildsOfOneKindShareTheKeyOfTheirKind) {
    // G186 (Harri: "a function key can only hold up to ten vehicles", and a key is one kind): the
    // second lone build joins the first's key while there is room. Until then a lone build always
    // opened a key of its own.
    sim::Sim sim = sim::Sim::create(batch_battle(kPlenty));
    const UnitId factory = the_factory(sim);
    const UnitId first = sim.units().back().id;
    sim.enqueue(queue_one(factory, 0));
    ASSERT_EQ(run_until_built(sim, first, 1).size(), 1U) << "the first lone build never arrived";
    // The producer is busy until it has: a second lone press is only taken once the first is done.
    while (sim.find(factory)->queue.count > 0) {
        sim.step();
    }
    sim.enqueue(queue_one(factory, 0));
    const std::vector<UnitId> made = run_until_built(sim, first, 2);
    ASSERT_EQ(made.size(), 2U) << "the queue never produced the two lone builds";

    RowState row;
    row.update(sim, Side::Player, 0);
    const int key_a = key_holding(row, made.at(0));
    const int key_b = key_holding(row, made.at(1));
    EXPECT_LT(key_b, kRowGroups + 1) << "both have to be on the row";
    EXPECT_EQ(key_a, key_b) << "a half-empty key of its own kind comes before a fresh one";
    EXPECT_EQ(group_of(row, key_a).size(), 2U) << "and it is no other kind's";
}

TEST(RowBatch, TwoBatchesOfOneKindShareAKeyWhileBothFitWhole) {
    // G186: token 9's pair and token 4's pair are one kind and four in all, so one key holds both.
    // (Until then each batch had a key of its own. Two that do NOT fit together still do: see
    // RowRoster.ABatchThatDoesNotFitWholeTakesAKeyOfItsOwn.)
    sim::Sim sim = sim::Sim::create(batch_battle(kPlenty));
    const UnitId factory = the_factory(sim);
    const UnitId first = sim.units().back().id;
    sim.enqueue(queue_one(factory, 9));
    sim.enqueue(queue_one(factory, 9));
    ASSERT_EQ(run_until_built(sim, first, 2).size(), 2U) << "the first batch never arrived";
    while (sim.find(factory)->queue.count > 0) { // the second batch waits for the first to be done
        sim.step();
    }
    sim.enqueue(queue_one(factory, 4));
    sim.enqueue(queue_one(factory, 4));
    const std::vector<UnitId> made = run_until_built(sim, first, 4);
    ASSERT_EQ(made.size(), 4U) << "the queue never produced both batches";

    RowState row;
    row.update(sim, Side::Player, 0);
    const int a = key_holding(row, made.at(0)); // token 9's first
    const int b = key_holding(row, made.at(2)); // token 4's first
    EXPECT_LT(b, kRowGroups + 1);
    EXPECT_EQ(key_holding(row, made.at(1)), a) << "token 9's second member joins token 9's key";
    EXPECT_EQ(key_holding(row, made.at(3)), b) << "token 4's second member joins token 4's key";
    EXPECT_EQ(a, b) << "four of one kind are one key";
    EXPECT_EQ(group_of(row, a).size(), 4U);
}

// ------------------------------------------------------------------ the vehicle-type icon

/// The kinds a vehicle key can hold: every kind but the two buildings, which hang on the numbered
/// keys and have masks of their own, and the deployed scavenger and POWER (round 17, J3), which no
/// key selects -- a placed building has no key yet. The deployed
/// turret IS held by a key, but wears the turret's mask on purpose (one plate, either state), so it
/// is not asked for a mask of its own.
[[nodiscard]] std::vector<UnitKind> vehicle_kinds() {
    std::vector<UnitKind> kinds;
    kinds.reserve(sim::kUnitKindCount);
    for (int i = 0; i < sim::kUnitKindCount; ++i) {
        const UnitKind kind = static_cast<UnitKind>(i);
        if (kind != UnitKind::Factory && kind != UnitKind::DeployedRecycler
            && kind != UnitKind::DeployedScavenger && kind != UnitKind::DeployedTurret
            && kind != UnitKind::PowerLung // N3: a component, on no key at all
            && !sim::is_placeable(kind)) { // K3: all nine placed buildings, POWER among them
            kinds.push_back(kind);
        }
    }
    return kinds;
}

/// The icon-ink pixels of one slot, as the frame shows them.
[[nodiscard]] std::vector<Px> icon_pixels(const std::vector<Px>& pixels, int slot) {
    std::vector<Px> out;
    std::copy_if(pixels.begin(), pixels.end(), std::back_inserter(out),
                 [slot](const Px& p) { return slot_at(p.x) == slot && p.colour == kStripIconInk; });
    return out;
}

TEST(KindIcon, EveryKindAVehicleKeyCanHoldHasItsOwnMask) {
    const std::vector<UnitKind> kinds = vehicle_kinds();
    ASSERT_EQ(kinds.size(), 17U) << "the kinds a key holds, less the two buildings";
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const IconMask& mask = kind_icon(kinds.at(i));
        EXPECT_NE(&mask, &fallback_icon())
            << kind_label(kinds.at(i), Faction::Human) << " fell back";
        for (std::size_t j = 0; j < i; ++j) {
            EXPECT_NE(mask, kind_icon(kinds.at(j)))
                << kind_label(kinds.at(i), Faction::Human) << " and "
                << kind_label(kinds.at(j), Faction::Human) << " are one mask";
        }
    }
}

TEST(KindIcon, AnUnknownKindDrawsTheFallback) {
    EXPECT_EQ(&kind_icon(static_cast<UnitKind>(200)), &fallback_icon());
}

/// Every mask a plate can show, buildings and armory included.
[[nodiscard]] std::vector<const IconMask*> all_masks() {
    std::vector<const IconMask*> masks{&fallback_icon(), &armory_icon(),
                                       &kind_icon(UnitKind::Factory),
                                       &kind_icon(UnitKind::DeployedRecycler)};
    for (const UnitKind kind : vehicle_kinds()) {
        masks.push_back(&kind_icon(kind));
    }
    return masks;
}

TEST(KindIcon, TheThreeBuildingsEachHaveAMaskOfTheirOwn) {
    const std::vector<const IconMask*> masks = all_masks();
    const std::array<const IconMask*, 3> buildings{&kind_icon(UnitKind::DeployedRecycler),
                                                   &kind_icon(UnitKind::Factory), &armory_icon()};
    for (const IconMask* building : buildings) {
        EXPECT_NE(building, &fallback_icon()) << "a building fell back";
        EXPECT_EQ(std::count_if(masks.begin(), masks.end(),
                                [building](const IconMask* other) { return *other == *building; }),
                  1)
            << "a building's mask is also another kind's";
    }
}

TEST(KindIcon, TheArmoryHasAMissileStandingOnEachSideOfIt) {
    // Harri: "the one with a missile on each side of it". The structure, not the exact pixels: a
    // pointed nose over a body in the outer columns of each side, a clear gap between each missile
    // and the building, and the whole mask its own mirror.
    constexpr std::size_t kMissileLeft = 8; // the missile body's columns, [8, 14)
    constexpr std::size_t kMissileRight = 14;
    constexpr std::size_t kBuildingLeft = 18; // the bunker starts here: four clear columns between
    const IconMask& mask = armory_icon();
    const std::string_view nose = mask.at(kIconGround - 54);
    EXPECT_NE(nose.find('#'), std::string_view::npos) << "a pointed nose well above the bunker";
    EXPECT_LT(nose.find('#'), kMissileLeft + 4);
    EXPECT_LT(std::count(nose.begin(), nose.end(), '#'), 8) << "narrow at the tip, two noses";
    for (std::size_t row = kIconGround - 40; row < kIconGround - 2; ++row) {
        const std::string_view line = mask.at(row);
        for (std::size_t col = kMissileLeft; col < kMissileRight; ++col) {
            EXPECT_EQ(line.at(col), '#') << "left missile, row " << row << " col " << col;
            EXPECT_EQ(line.at(kIconCells - 1 - col), '#') << "right missile, row " << row;
        }
        for (std::size_t col = kMissileRight; col < kBuildingLeft; ++col) {
            EXPECT_EQ(line.at(col), '.') << "a gap between a missile and the building, row " << row;
            EXPECT_EQ(line.at(kIconCells - 1 - col), '.');
        }
        if (row >= kIconGround - 32) {
            EXPECT_NE(line.substr(kBuildingLeft, kIconCells - (2 * kBuildingLeft)).find('#'),
                      std::string_view::npos)
                << "the building between them, row " << row;
        }
    }
    for (const std::string_view line : mask) {
        std::string mirrored(line);
        std::reverse(mirrored.begin(), mirrored.end());
        EXPECT_EQ(mirrored, line) << "the same missile on both sides";
    }
}

TEST(KindIcon, EveryMaskIsAKIconCellsSquareOfDotsAndHashesWithSomethingLit) {
    for (const IconMask* mask : all_masks()) {
        std::size_t lit = 0;
        for (const std::string_view row : *mask) {
            ASSERT_EQ(row.size(), kIconCells);
            EXPECT_EQ(row.find_first_not_of(".#"), std::string_view::npos);
            lit += static_cast<std::size_t>(std::count(row.begin(), row.end(), '#'));
        }
        EXPECT_GT(lit, 600U) << "a silhouette, not a speck";
        EXPECT_LT(lit, kIconCells * kIconCells) << "not a filled square either";
    }
}

TEST(KindIconDrawing, TheIconFillsTheReservedBoxAndTheTicksStartUnderIt) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const IconBox box = key_icon_box(slot_left(4), kMarginPx, 1.0F, kSlotPx);
    EXPECT_NEAR(box.left, slot_left(4), kEdgeTolerance) << "left-justified on the key";
    EXPECT_GT(box.size, 0.0F);
    EXPECT_NEAR(box.top + box.size + 1.0F, kTickTopPx, kEdgeTolerance)
        << "the ticks start one gap under the box the icon is drawn in";
    EXPECT_GE(box.left, slot_left(4));
    EXPECT_LE(box.left + box.size, slot_left(4) + kSlotPx) << "inside the key's own width";

    // F1 is a tank: its mask's lit extent, placed in the box a cell a pixel.
    const IconMask& mask = kind_icon(UnitKind::Tank);
    float want_left = 1.0e9F;
    float want_right = -1.0e9F;
    float want_top = 1.0e9F;
    float want_bottom = -1.0e9F;
    for (std::size_t row = 0; row < kIconCells; ++row) {
        const std::size_t first = mask.at(row).find('#');
        if (first == std::string_view::npos) {
            continue;
        }
        want_left = std::min(want_left, box.left + static_cast<float>(first));
        want_right
            = std::max(want_right, box.left + static_cast<float>(mask.at(row).rfind('#') + 1));
        want_top = std::min(want_top, box.top + static_cast<float>(row));
        want_bottom = std::max(want_bottom, box.top + static_cast<float>(row + 1));
    }
    const std::vector<Px> icon = icon_pixels(pixels, 4);
    ASSERT_FALSE(icon.empty()) << "a vacuous pass: nothing was drawn";
    float left = 1.0e9F;
    float right = -1.0e9F;
    float top = 1.0e9F;
    float bottom = -1.0e9F;
    for (const Px& p : icon) {
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
    EXPECT_NEAR(left, want_left, kEdgeTolerance);
    EXPECT_NEAR(right, want_right, kEdgeTolerance);
    EXPECT_NEAR(top, want_top, kEdgeTolerance);
    EXPECT_NEAR(bottom, want_bottom, kEdgeTolerance);
    EXPECT_GE(left, box.left - kEdgeTolerance);
    EXPECT_LE(right, box.left + box.size + kEdgeTolerance);
    EXPECT_GE(top, box.top - kEdgeTolerance);
    EXPECT_LE(bottom, box.top + box.size + kEdgeTolerance);
}

/// The slot's pixels that belong to neither the icon's ink nor the plate above it nor the ticks'
/// dark track (which is drawn from its own edges, so it would hide a tick drawn off them): the
/// ticks themselves, found by where they are and what they are not, never by where they are
/// SUPPOSED to be. `floor` is a y above which nothing of the tick row can start; the icon's lit top
/// is far enough above any plausible mis-derivation and far enough below the plate.
[[nodiscard]] std::vector<Px> drawn_tick_pixels(const std::vector<Px>& pixels, int slot,
                                                float floor) {
    std::vector<Px> out;
    std::copy_if(pixels.begin(), pixels.end(), std::back_inserter(out), [slot, floor](const Px& p) {
        return slot_at(p.x) == slot && p.y >= floor && p.colour != kStripIconInk
               && p.colour != kStripIconOutline && is_fill(p);
    });
    return out;
}

TEST(StripLayout, TheIconIsSeventyTwoPixelsAndFourAndAHalfTimesTheOldSixteen) {
    // Harri: "I would estimate width and height should be four to five times the current lengths"
    // of the 16 px icon, and his BZ2 capture shows 65-75 px under a ~65 px keycap.
    EXPECT_EQ(kIconCells, std::size_t{72});
    EXPECT_GE(kStripIconPixels / 16.0F, 4.0F);
    EXPECT_LE(kStripIconPixels / 16.0F, 5.0F);
    const IconBox box = key_icon_box(slot_left(4), kMarginPx, 1.0F, kSlotPx);
    EXPECT_FLOAT_EQ(box.size, 72.0F);
    EXPECT_FLOAT_EQ(box.size, kSlotPx) << "the icon is as wide as the keycap it hangs under";
    // The plate: 72 x 34, slots 78 apart.
    EXPECT_FLOAT_EQ(kStripSlotWidthPixels, 72.0F);
    EXPECT_FLOAT_EQ(kStripSlotHeightPixels, 34.0F);
    EXPECT_FLOAT_EQ(kStripSlotWidthPixels + kStripSlotGapPixels, 78.0F);
    EXPECT_FLOAT_EQ(kStripBottomPixels, 128.0F) << "6 + 34 + 1 + 72 + 1 + 14";
}

TEST(KindIconDrawing, TheIconIsOutlinedInNearBlackAndTheOutlineStaysInsideItsBox) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const IconBox box = key_icon_box(slot_left(4), kMarginPx, 1.0F, kSlotPx);
    std::size_t outline = 0;
    for (const Px& p : pixels) {
        if (slot_at(p.x) != 4 || p.y < box.top - 0.01F || p.colour != kStripIconOutline) {
            continue;
        }
        ++outline;
        EXPECT_GE(p.x, box.left - kEdgeTolerance);
        EXPECT_LE(p.x, box.left + box.size + kEdgeTolerance);
        EXPECT_LE(p.y, box.top + box.size + kEdgeTolerance);
    }
    EXPECT_GT(outline, std::size_t{100}) << "an outline round a silhouette, not a speck";
    // It is a ring round the ink, never on it: the lit cells and the outline cells are disjoint.
    const std::size_t ink = icon_pixels(pixels, 4).size() / 6U;
    EXPECT_GT(ink, std::size_t{20}) << "the ink is drawn too";
}

TEST(StripLayout, ANarrowFrameNarrowsTheKeyAndTheIconNeverSpillsOutOfIt) {
    // 14 keys of 72 and their gaps need 1098 px; at 960 wide the keys narrow, and the icon with
    // them.
    const float slot = (960.0F - 12.0F + 6.0F) / 14.0F - 6.0F;
    ASSERT_LT(slot, kStripSlotWidthPixels);
    const IconBox box = key_icon_box(6.0F, 6.0F, 1.0F, slot);
    EXPECT_FLOAT_EQ(box.size, slot);
    EXPECT_LE(box.left + box.size, 6.0F + slot + 0.001F);
}

TEST(StripLayout, TheWholeStripAndTheRowsUnderItStayClearOfTheRadarAndTheLedger) {
    // The radar is bottom-left, the strip top-left: at 720 the strip ends at 128 and its notice
    // row under it at ~150, so the corner has hundreds of pixels of room. Measured against the
    // radar's real panel, not a fraction.
    Rig rig = make_rig();
    const RadarPanel panel = radar_panel(rig.options.extent);
    const float scale = static_cast<float>(rig.options.extent.height) / 720.0F;
    EXPECT_GT(panel.y, (kMenuTopPixels + 250.0F) * scale)
        << "room for the strip, the notice and the tallest menu above the radar's top edge";
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    for (const Px& p : pixels) {
        // The ticks' outline hangs ONE pixel past the ticks' own bottom (round 10), into the 6 px
        // margin the notice's plate stays clear of; nothing else does.
        const float reach = p.colour == kStripTickOutline ? 1.0F * scale : 0.0F;
        EXPECT_LE(p.y, (kStripBottomPixels * scale) + reach + kEdgeTolerance)
            << "the row is above its bottom";
    }
}

TEST(KindIconDrawing,
     TheDrawnTicksHangFromTheDrawnIconsBottomByTheSameGapTheIconHangsFromThePlate) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const std::vector<Px> icon = icon_pixels(pixels, 4);
    ASSERT_FALSE(icon.empty()) << "a vacuous pass: nothing was drawn";
    float lit_left = 1.0e9F;
    float lit_top = 1.0e9F;
    float lit_bottom = -1.0e9F;
    for (const Px& p : icon) {
        lit_left = std::min(lit_left, p.x);
        lit_top = std::min(lit_top, p.y);
        lit_bottom = std::max(lit_bottom, p.y);
    }
    // F1 is a tank. The box the icon is drawn in is the lit extent plus the unlit cells of its
    // mask (a cell a pixel), so it is read off the DRAWN pixels and the mask, not off the code's
    // own box.
    const IconMask& mask = kind_icon(UnitKind::Tank);
    std::size_t first_row = kIconCells;
    std::size_t last_row = 0;
    std::size_t first_col = kIconCells;
    for (std::size_t row = 0; row < kIconCells; ++row) {
        const std::size_t first = mask.at(row).find('#');
        if (first != std::string_view::npos) {
            first_row = std::min(first_row, row);
            last_row = std::max(last_row, row);
            first_col = std::min(first_col, first);
        }
    }
    ASSERT_LT(first_row, kIconCells);
    const float box_left = lit_left - static_cast<float>(first_col);
    const float box_top = lit_top - static_cast<float>(first_row);
    const float box_bottom = lit_bottom + static_cast<float>(kIconCells - 1 - last_row);

    // The plate's drawn bottom and left edges: the outermost vertices of the slot above the box.
    float plate_bottom = -1.0e9F;
    float plate_left = 1.0e9F;
    for (const Px& p : pixels) {
        if (slot_at(p.x) == 4 && p.y < box_top - 0.01F) {
            plate_bottom = std::max(plate_bottom, p.y);
            plate_left = std::min(plate_left, p.x);
        }
    }
    const std::vector<Px> ticks = drawn_tick_pixels(pixels, 4, lit_top);
    ASSERT_FALSE(ticks.empty()) << "a vacuous pass: no tick was drawn";
    float tick_top = 1.0e9F;
    float tick_left = 1.0e9F;
    for (const Px& p : ticks) {
        tick_top = std::min(tick_top, p.y);
        tick_left = std::min(tick_left, p.x);
    }

    const float gap_above = box_top - plate_bottom;
    const float gap_below = tick_top - box_bottom;
    EXPECT_NEAR(gap_above, 1.0F, kEdgeTolerance) << "the icon hangs one gap under the plate";
    EXPECT_NEAR(gap_below, gap_above, kEdgeTolerance)
        << "the ticks hang from the icon's drawn bottom by the same gap: " << tick_top
        << " against the box's bottom " << box_bottom;
    EXPECT_NEAR(tick_left, plate_left, kEdgeTolerance)
        << "the ticks start on the plate's left edge";
    EXPECT_NEAR(box_left, plate_left, kEdgeTolerance) << "and so does the icon";
}

TEST(KeycapDrawing, TheBevelTheFaceAndTheOutlineAreThreeDifferentThingsOnTheDrawnPlate) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const IconBox box = key_icon_box(slot_left(4), kMarginPx, 1.0F, kSlotPx);
    // The plate is what the slot draws above the icon's box.
    std::vector<Px> plate;
    std::copy_if(pixels.begin(), pixels.end(), std::back_inserter(plate),
                 [&box](const Px& p) { return slot_at(p.x) == 4 && p.y < box.top - 0.01F; });
    ASSERT_FALSE(plate.empty());
    float left = 1.0e9F;
    float right = -1.0e9F;
    float top = 1.0e9F;
    float bottom = -1.0e9F;
    for (const Px& p : plate) {
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
    const float centre_x = (left + right) * 0.5F;
    const float centre_y = (top + bottom) * 0.5F;
    const auto luma = [](const std::array<float, 3>& c) {
        return (0.2126F * c.at(0)) + (0.7152F * c.at(1)) + (0.0722F * c.at(2));
    };

    // The face: the colour of the fan's centre vertex, the one vertex that sits at the plate's
    // centre and nowhere else.
    std::vector<std::array<float, 3>> centre_colours;
    for (const Px& p : plate) {
        if (std::abs(p.x - centre_x) < kEdgeTolerance
            && std::abs(p.y - centre_y) < kEdgeTolerance) {
            centre_colours.push_back(p.colour);
        }
    }
    ASSERT_FALSE(centre_colours.empty()) << "the face fan has a centre vertex";
    const std::array<float, 3> face = centre_colours.front();
    for (const auto& c : centre_colours) {
        EXPECT_EQ(c, face) << "one face colour at the centre";
    }

    // The rim's colours: those whose EVERY vertex lies within 4 px of the plate's box (the 2 px
    // frame and the 1 px bevel inside it, which at a rounded corner runs a little deeper along
    // the diagonal). The label's ink reaches deeper in, so the frame (which shares the ink's
    // colour) is not among them; the outline and the two bevel bands are.
    constexpr float kRimDepth = 4.0F;
    struct Group {
        std::array<float, 3> colour;
        float sum_x{};
        float sum_y{};
        std::size_t count{};
        bool rim{true};
    };
    std::vector<Group> groups;
    for (const Px& p : plate) {
        auto found = std::find_if(groups.begin(), groups.end(),
                                  [&p](const Group& g) { return g.colour == p.colour; });
        if (found == groups.end()) {
            groups.push_back(Group{p.colour});
            found = groups.end() - 1;
        }
        found->sum_x += p.x;
        found->sum_y += p.y;
        ++found->count;
        const float depth = std::min({p.x - left, right - p.x, p.y - top, bottom - p.y});
        found->rim = found->rim && depth <= kRimDepth;
    }
    std::vector<Group> rim;
    std::copy_if(groups.begin(), groups.end(), std::back_inserter(rim),
                 [](const Group& g) { return g.rim; });
    ASSERT_EQ(rim.size(), 3U) << "an outline and a light and a dark bevel, and nothing else hugs "
                                 "the rim: a flat panel has none";
    const Group* light = nullptr;
    const Group* dark = nullptr;
    const Group* outline = nullptr;
    for (const Group& g : rim) {
        const float mean_x = g.sum_x / static_cast<float>(g.count);
        const float mean_y = g.sum_y / static_cast<float>(g.count);
        if (mean_x < centre_x - 1.0F && mean_y < centre_y - 1.0F) {
            light = &g; // its weight is on the top and left
        } else if (mean_x > centre_x + 1.0F && mean_y > centre_y + 1.0F) {
            dark = &g; // its weight is on the bottom and right
        } else {
            outline = &g; // all the way round: its centre of weight is the plate's
        }
    }
    ASSERT_NE(light, nullptr) << "a band along the top and left";
    ASSERT_NE(dark, nullptr) << "a band along the bottom and right";
    ASSERT_NE(outline, nullptr) << "a ring all the way round";
    EXPECT_GT(luma(light->colour), luma(face)) << "the lit edge is lighter than the face";
    EXPECT_LT(luma(dark->colour), luma(face)) << "the shaded edge is darker than the face";
    EXPECT_LT(luma(outline->colour), luma(face)) << "the outline is darker than the face";
    EXPECT_NE(outline->colour, dark->colour) << "the outline is not just the shaded band";
    EXPECT_NE(light->colour, face);
    EXPECT_NE(dark->colour, face);
    EXPECT_NE(outline->colour, face);

    // The outline is the outermost ring: its vertices reach the plate's own edge.
    float outline_left = 1.0e9F;
    for (const Px& p : plate) {
        if (p.colour == outline->colour) {
            outline_left = std::min(outline_left, p.x);
        }
    }
    EXPECT_NEAR(outline_left, left, kEdgeTolerance) << "the outline is outside the bevel";
}

TEST(KindIconDrawing, EveryLivingVehicleKeyHasAnIconAndNothingElseDoes) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    for (const int slot : {4, 5, 6, 7, 8}) {
        EXPECT_FALSE(icon_pixels(pixels, slot).empty()) << "F" << slot - 3;
    }
    for (int slot = 0; slot < static_cast<int>(kRowSlots); ++slot) {
        if (slot < 4 || slot > 8) {
            EXPECT_TRUE(icon_pixels(pixels, slot).empty()) << "slot " << slot << " holds nothing";
        }
    }
}

TEST(KindIconDrawing, ADifferentKindDrawsADifferentSilhouetteInTheSameBox) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    // F1 is a tank, F4 a mortar bike, F5 a turret: three silhouettes, three vertex sets.
    const auto count = [&](int slot) { return icon_pixels(pixels, slot).size(); };
    EXPECT_NE(count(4), count(7));
    EXPECT_NE(count(7), count(8));
    EXPECT_NE(count(4), count(8));
}

TEST(KindIconDrawing, AKeyWhoseVehiclesAllDieDrawsNoIconAtAll) {
    Rig rig
        = make_rig({{UnitKind::Tank, Side::Enemy, 47, 41}, {UnitKind::Tank, Side::Enemy, 47, 42}});
    ASSERT_FALSE(icon_pixels(row_pixels(rig.sim, rig.options), 5).empty()) << "alive: has one";
    step_until_dead(rig.sim, rig.own.at(1));
    // The row is NOT updated: the corpse is still F2's, and still no icon is drawn for it.
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_TRUE(icon_pixels(pixels, 5).empty());
    EXPECT_FALSE(icon_pixels(pixels, 4).empty()) << "its neighbour's icon stays";
}

// ------------------------------------------------------------------ the plate carries three things

/// A plate as drawn: its box, and the label's ink inside it (the frame's colour, deeper than any
/// part of the rim or its rounded corners can reach). Read off the vertices, never off the
/// constants the code placed them with.
struct DrawnPlate {
    float left{1.0e9F};
    float right{-1.0e9F};
    float top{1.0e9F};
    float bottom{-1.0e9F};
    std::vector<Px> ink;
};

constexpr float kInkDepthPx = 6.0F;
constexpr std::array<float, 3> kFrameInk{0.95F, 0.95F, 0.95F};

[[nodiscard]] DrawnPlate drawn_plate(const std::vector<Px>& pixels, int slot) {
    DrawnPlate plate;
    const IconBox box
        = key_icon_box(slot_left(static_cast<std::size_t>(slot)), kMarginPx, 1.0F, kSlotPx);
    for (const Px& p : pixels) {
        if (slot_at(p.x) == slot && p.y < box.top - 0.01F) {
            plate.left = std::min(plate.left, p.x);
            plate.right = std::max(plate.right, p.x);
            plate.top = std::min(plate.top, p.y);
            plate.bottom = std::max(plate.bottom, p.y);
        }
    }
    for (const Px& p : pixels) {
        if (slot_at(p.x) == slot && p.y < box.top - 0.01F && p.colour == kFrameInk
            && std::min({p.x - plate.left, plate.right - p.x, p.y - plate.top, plate.bottom - p.y})
                   > kInkDepthPx) {
            plate.ink.push_back(p);
        }
    }
    return plate;
}

/// Every key at once: ~ 1 2 3 and F1..F10, all holding something.
[[nodiscard]] Rig full_row_rig() {
    std::vector<Spawn> extra{{UnitKind::Factory, Side::Player, 30, 30},
                             {UnitKind::DeployedRecycler, Side::Player, 26, 30}};
    for (int i = 0; i < 5; ++i) {
        extra.push_back({UnitKind::Tank, Side::Player, 20 + (i * 3), 45});
    }
    Rig rig = make_rig(extra);
    rig.row.update(rig.sim, Side::Player, 2);
    // The armory is not buildable yet, so nothing seats a unit on `3`; put one there by hand to
    // see what the key would draw the moment the game can.
    rig.row.slots.at(3).units = {rig.own.at(0)};
    return rig;
}

TEST(PlateContent, TheKeyLabelIsCentredOnThePlateOnEveryKeyIncludingF10) {
    Rig rig = full_row_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    for (int slot = 0; slot < static_cast<int>(kRowSlots); ++slot) {
        const DrawnPlate plate = drawn_plate(pixels, slot);
        ASSERT_FALSE(plate.ink.empty()) << "a vacuous pass: slot " << slot << " drew no label";
        float left = 1.0e9F;
        float right = -1.0e9F;
        float top = 1.0e9F;
        float bottom = -1.0e9F;
        for (const Px& p : plate.ink) {
            left = std::min(left, p.x);
            right = std::max(right, p.x);
            top = std::min(top, p.y);
            bottom = std::max(bottom, p.y);
        }
        EXPECT_NEAR((left + right) * 0.5F, (plate.left + plate.right) * 0.5F, 1.0F)
            << row_key_label(static_cast<std::size_t>(slot)) << " across";
        EXPECT_NEAR((top + bottom) * 0.5F, (plate.top + plate.bottom) * 0.5F, 1.0F)
            << row_key_label(static_cast<std::size_t>(slot)) << " down";
    }
}

/// The lit cells of `text` in the HUD's 5x5 font, as (column, row) with `column` counted across
/// the whole word (a glyph is five cells and a blank column).
[[nodiscard]] std::vector<std::pair<int, int>> text_cells(std::string_view text) {
    std::vector<std::pair<int, int>> cells;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(text.at(i))));
        const std::vector<float> coverage = glyph_coverage(upper, 5, 5);
        if (coverage.empty()) {
            continue; // the font has no such glyph and draws it blank (no `Z`)
        }
        for (int row = 0; row < 5; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (coverage.at((static_cast<std::size_t>(row) * 5U)
                                + static_cast<std::size_t>(col))
                    > 0.5F) {
                    cells.emplace_back((static_cast<int>(i) * 6) + col, row);
                }
            }
        }
    }
    return cells;
}

[[nodiscard]] bool has_ink_corner(const DrawnPlate& plate, float x, float y) {
    return std::any_of(plate.ink.begin(), plate.ink.end(), [x, y](const Px& p) {
        return std::abs(p.x - x) < kEdgeTolerance && std::abs(p.y - y) < kEdgeTolerance;
    });
}

TEST(PlateContent, NeitherTheKindNameNorTheCountIsDrawnOnAnyPlate) {
    // F1 holds two tanks: its plate used to say TANK in the lower half and x2 at the top right.
    Rig rig = make_rig();
    rig.row.slots.at(group_slot(1)).units = {rig.own.at(0), rig.own.at(1)};
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const DrawnPlate plate = drawn_plate(pixels, 4);

    // Not vacuous: the label IS drawn, and the search below finds it where it is.
    const std::vector<std::pair<int, int>> label = text_cells("F1");
    ASSERT_FALSE(plate.ink.empty());
    constexpr float kCell = 2.0F;
    int first_col = 99;
    int last_col = 0;
    for (const auto& [col, row] : label) {
        first_col = std::min(first_col, col);
        last_col = std::max(last_col, col + 1);
    }
    const float label_left
        = slot_left(4) + ((kSlotPx - (static_cast<float>(first_col + last_col) * kCell)) * 0.5F);
    const float label_top = kMarginPx + ((34.0F - (5.0F * kCell)) * 0.5F);
    for (const auto& [col, row] : label) {
        EXPECT_TRUE(has_ink_corner(plate, label_left + (static_cast<float>(col) * kCell),
                                   label_top + (static_cast<float>(row) * kCell)))
            << "the label's own cell (" << col << "," << row << ") is not where it should be";
    }
    // Every drawn ink vertex belongs to the label: a quad a lit cell, so nothing else is on it.
    EXPECT_EQ(plate.ink.size(), label.size() * 6U) << "ink on the plate that is not the label";

    // And the old text's cells, where it used to be: the kind at the lower left, the count at the
    // right of the top row (kind cell 2, right-aligned in the plate less its 3 px of padding).
    const float kind_left = slot_left(4) + 3.0F;
    const float kind_top = kMarginPx + 3.0F + 10.0F + 3.0F;
    for (const auto& [col, row] : text_cells("TANK")) {
        EXPECT_FALSE(has_ink_corner(plate, kind_left + (static_cast<float>(col) * kCell),
                                    kind_top + (static_cast<float>(row) * kCell)))
            << "kind text cell (" << col << "," << row << ")";
    }
    // (The old count read "x2"; the font had no `x` until G25, so its cells are now checked too.)
    const float count_left = slot_left(4) + kSlotPx - 3.0F - (11.0F * kCell);
    const float count_top = kMarginPx + 3.0F + 5.0F - 5.0F;
    for (const auto& [col, row] : text_cells("x2")) {
        EXPECT_FALSE(has_ink_corner(plate, count_left + (static_cast<float>(col) * kCell),
                                    count_top + (static_cast<float>(row) * kCell)))
            << "count cell (" << col << "," << row << ")";
    }
    // The plate's centre is not blank: the label is drawn over it.
    EXPECT_TRUE(std::any_of(plate.ink.begin(), plate.ink.end(), [&plate](const Px& p) {
        return std::abs(p.x - ((plate.left + plate.right) * 0.5F)) < 12.0F
               && std::abs(p.y - ((plate.top + plate.bottom) * 0.5F)) < 6.0F;
    }));
}

TEST(PlateContent, EveryKeyShowsOnlyItsLabelOverAnIconOverTicks) {
    Rig rig = full_row_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    for (int slot = 0; slot < static_cast<int>(kRowSlots); ++slot) {
        const std::string_view key = row_key_label(static_cast<std::size_t>(slot));
        const DrawnPlate plate = drawn_plate(pixels, slot);
        EXPECT_EQ(plate.ink.size(), text_cells(key).size() * 6U)
            << "slot " << key << ": the plate carries its label and nothing more";
        if (slot == 0) {
            EXPECT_TRUE(icon_pixels(pixels, slot).empty()) << "~ has no icon";
            EXPECT_TRUE(tick_runs(pixels, slot).empty()) << "~ has no ticks";
        } else {
            EXPECT_FALSE(icon_pixels(pixels, slot).empty()) << key << " has an icon";
            EXPECT_FALSE(tick_runs(pixels, slot).empty()) << key << " has a tick";
        }
    }
}

/// The quads an icon is drawn as: one per horizontal run of lit cells in `mask`.
[[nodiscard]] std::size_t mask_runs(const IconMask& mask) {
    std::size_t runs = 0;
    for (const std::string_view line : mask) {
        for (std::size_t col = 0; col < line.size(); ++col) {
            if (line.at(col) == '#' && (col == 0 || line.at(col - 1) != '#')) {
                ++runs;
            }
        }
    }
    return runs;
}

TEST(PlateContent, TheBuildingKeysDrawTheirOwnMasksUnderTheirLabels) {
    Rig rig = full_row_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    ASSERT_EQ(row_slot_kind(1), RowSlotKind::RecyclerKey);
    const std::array<std::pair<int, const IconMask*>, 3> keys{
        std::pair{1, &kind_icon(UnitKind::DeployedRecycler)},
        std::pair{2, &kind_icon(UnitKind::Factory)}, std::pair{3, &armory_icon()}};
    for (const auto& [slot, mask] : keys) {
        EXPECT_EQ(icon_pixels(pixels, slot).size(), mask_runs(*mask) * 6U)
            << "key " << slot << " draws its building's own silhouette";
        const IconBox box
            = key_icon_box(slot_left(static_cast<std::size_t>(slot)), kMarginPx, 1.0F, kSlotPx);
        float lowest = -1.0e9F;
        for (const Px& p : icon_pixels(pixels, slot)) {
            lowest = std::max(lowest, p.y);
        }
        // The ink stands one cell above the box's floor and its outline is that cell: the icon,
        // outline included, stands on the floor.
        const float outline_cell = box.size / static_cast<float>(kIconCells);
        EXPECT_NEAR(lowest + outline_cell, box.top + box.size, kEdgeTolerance)
            << "standing on the box's floor";
        const std::vector<TickRun> ticks = tick_runs(pixels, slot);
        ASSERT_EQ(ticks.size(), 1U) << "a building is one thing: one tick";
        EXPECT_NEAR(ticks.front().top, kTickTopPx, kEdgeTolerance);
    }
}

// ------------------------------------------------------------------ the batch plate (BATCH-PLATE)
//
// Harri, 2026-11-03: "When I start a batch build of scavengers, there should be some kind of
// indication that that's what I'm doing under a new function key, and the count should show up as
// blank health bars. As each item is being built, there could be something 'filling' in the icon."
// The queue the sim already keeps (`Unit::queue`) is the whole source: nothing new is stored there.

constexpr std::uint32_t kToken = 9; ///< a shift gesture's token (any value up to kMaxBatchToken)

/// How many group keys are on the screen (a held key counts, as it is drawn).
[[nodiscard]] std::size_t batch_keys_in_use(const RowState& row) {
    std::size_t used = 0;
    for (std::size_t slot = kRowFirstGroup; slot < kRowSlots; ++slot) {
        used += row.occupied(slot) ? 1U : 0U;
    }
    return used;
}

[[nodiscard]] UnitId first_player_of(const sim::Sim& sim, UnitKind kind) {
    for (const sim::Unit& unit : sim.units()) {
        if (unit.side == Side::Player && unit.kind == kind) {
            return unit.id;
        }
    }
    return UnitId{};
}

struct BatchRig {
    sim::Sim sim;
    SceneOptions options;
    RowState row;
    UnitId factory;
};

/// A factory, three mortar bikes (F1, F2, F3: laid out one a key) and `ore` in the bank to pay for
/// the build; none means the queue never starts.
[[nodiscard]] BatchRig make_batch_rig(std::uint16_t ore, std::vector<Spawn> extra = {}) {
    sim::Scenario scenario = batch_battle(ore);
    scenario.spawns.insert(scenario.spawns.end(), extra.begin(), extra.end());
    BatchRig rig{sim::Sim::create(scenario), SceneOptions{}, RowState{}, UnitId{}};
    rig.factory = the_factory(rig.sim);
    rig.options.seed = kSeed;
    rig.options.extent = kExtent;
    rig.options.camera = Camera{80.0F, height_metres(kSeed, 40, 40) + 3.0F, 60.0F, 0.0F, -0.12F};
    rig.options.aim = Aim{640.0F, 360.0F};
    lay_out_one_per_key(rig.row, rig.sim, Side::Player);
    rig.options.row = &rig.row;
    return rig;
}

/// One frame of the game: the sim steps, then the row is updated, as the app does.
void tick(BatchRig& rig) {
    rig.sim.step();
    rig.row.update(rig.sim, Side::Player, 0);
}

void queue_batch(BatchRig& rig, int n, std::uint32_t token = kToken) {
    for (int i = 0; i < n; ++i) {
        rig.sim.enqueue(queue_one(rig.factory, token));
    }
    tick(rig);
}

/// The slot reserved for `token`, or kRowSlots when none is.
[[nodiscard]] std::size_t reserved_slot(const RowState& row, std::uint32_t token = kToken) {
    for (std::size_t slot = kRowFirstGroup; slot < kRowSlots; ++slot) {
        const std::vector<ComingBatch>& held = row.slots.at(slot).held_for;
        if (std::any_of(held.begin(), held.end(),
                        [token](const ComingBatch& own) { return own.batch == token; })) {
            return slot;
        }
    }
    return kRowSlots;
}

/// Ticks until `done` is true or the budget runs out; true if it came true.
template <typename Done> [[nodiscard]] bool tick_until(BatchRig& rig, Done done) {
    for (int i = 0; i < 6000; ++i) {
        if (done()) {
            return true;
        }
        tick(rig);
    }
    return done();
}

[[nodiscard]] std::size_t scavengers_made(const BatchRig& rig) {
    std::size_t made = 0;
    for (const sim::Unit& unit : rig.sim.units()) {
        made += (unit.batch == kToken && unit.alive) ? 1U : 0U;
    }
    return made;
}

TEST(BatchPlate, AShiftBatchTakesAKeyOfItsOwnBeforeAnyUnitHasArrived) {
    BatchRig rig = make_batch_rig(0);
    ASSERT_EQ(batch_keys_in_use(rig.row), 3U) << "the three mortar bikes: F1, F2, F3";
    queue_batch(rig, 5);
    const std::size_t slot = reserved_slot(rig.row);
    EXPECT_EQ(slot, group_slot(4)) << "the first EMPTY group key, as any new thing takes";
    ASSERT_LT(slot, kRowSlots);
    EXPECT_TRUE(rig.row.slots.at(slot).units.empty()) << "nothing has been built yet";
    EXPECT_TRUE(rig.row.occupied(slot)) << "and the key is on the screen all the same";
    EXPECT_EQ(batch_keys_in_use(rig.row), 4U);
}

TEST(BatchPlate, ItReadsTheQueuedCountTheKindAndNoFillWhileItWaitsForScrap) {
    BatchRig rig = make_batch_rig(0);
    queue_batch(rig, 5);
    const std::optional<BatchReading> reading
        = read_batch(rig.sim, Side::Player, rig.row.slots.at(reserved_slot(rig.row)));
    ASSERT_TRUE(reading.has_value());
    EXPECT_EQ(reading.value_or(BatchReading{}).queued, 5U);
    EXPECT_EQ(reading.value_or(BatchReading{}).kind, UnitKind::Scavenger);
    EXPECT_FLOAT_EQ(reading.value_or(BatchReading{}).fill, 0.0F)
        << "a build that has not started has nothing in its icon";
}

TEST(BatchPlate, TheUnitsLandOnTheReservedKeyAndTheQueuedCountFallsAsTheyDo) {
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 3);
    const std::size_t slot = reserved_slot(rig.row);
    ASSERT_EQ(slot, group_slot(4));
    ASSERT_TRUE(tick_until(rig, [&] { return scavengers_made(rig) == 1; })) << "never built";
    EXPECT_EQ(reserved_slot(rig.row), slot) << "still held: two more are queued";
    EXPECT_EQ(rig.row.slots.at(slot).units.size(), 1U) << "the first landed on the reserved key";
    EXPECT_EQ(
        read_batch(rig.sim, Side::Player, rig.row.slots.at(slot)).value_or(BatchReading{}).queued,
        2U);

    ASSERT_TRUE(tick_until(rig, [&] { return scavengers_made(rig) == 3; })) << "never built";
    EXPECT_EQ(rig.row.slots.at(slot).units.size(), 3U) << "the whole batch shares the key";
    EXPECT_TRUE(rig.row.slots.at(slot).held_for.empty())
        << "and the queue is done: the hold is let go";
    EXPECT_FALSE(read_batch(rig.sim, Side::Player, rig.row.slots.at(slot)).has_value());
    EXPECT_EQ(batch_keys_in_use(rig.row), 4U) << "no key was taken twice";
}

TEST(BatchPlate, TheFillIsTheCountdownRunAsAShareOfTheBuildTime) {
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 2);
    ASSERT_TRUE(tick_until(rig, [&] { return rig.sim.find(rig.factory)->queue.left > 0; }));
    const float total = static_cast<float>(sim::spec_of(UnitKind::Scavenger).build_ticks);
    float last = -1.0F;
    for (int i = 0; i < 5; ++i) {
        const float left = static_cast<float>(rig.sim.find(rig.factory)->queue.left);
        const std::optional<BatchReading> reading
            = read_batch(rig.sim, Side::Player, rig.row.slots.at(reserved_slot(rig.row)));
        ASSERT_TRUE(reading.has_value());
        const float fill = reading.value_or(BatchReading{}).fill;
        EXPECT_NEAR(fill, 1.0F - (left / total), 1.0e-6F);
        EXPECT_GT(fill, last) << "it only rises while the unit is on the line";
        last = fill;
        tick(rig);
    }
}

TEST(BatchPlate, AKeyThatWillHoldScavengersTakesNoOtherKind) {
    BatchRig rig = make_batch_rig(0, {Spawn{UnitKind::Tank, Side::Player, 30, 30}});
    queue_batch(rig, 2);
    const std::size_t slot = reserved_slot(rig.row);
    ASSERT_LT(slot, kRowSlots);
    const UnitId tank = first_player_of(rig.sim, UnitKind::Tank);
    const std::vector<UnitId> moved{tank};
    EXPECT_EQ(rig.row.move_into(rig.sim, moved, static_cast<int>(slot - kRowFirstGroup) + 1),
              RowMove::DifferentKind);
}

// ---- the drawing

/// The blank ticks of a slot, as the frame shows them: each is four thin bars in the blank edge
/// colour, 24 vertices.
[[nodiscard]] std::vector<Px> blank_pixels(const std::vector<Px>& pixels, int slot) {
    std::vector<Px> out;
    std::copy_if(pixels.begin(), pixels.end(), std::back_inserter(out), [slot](const Px& p) {
        return slot_at(p.x) == slot && p.y >= kTickTopPx - 0.1F && p.colour == kStripBlankTickEdge;
    });
    return out;
}

/// The health ticks of a slot that carry a colour: neither the dark track nor a blank's edge.
[[nodiscard]] std::size_t health_tick_quads(const std::vector<Px>& pixels, int slot) {
    std::size_t vertices = 0;
    for (const Px& p : pixels) {
        if (slot_at(p.x) == slot && p.y >= kTickTopPx - 0.1F && is_fill(p)
            && p.colour != kStripBlankTickEdge) {
            ++vertices;
        }
    }
    return vertices / 6;
}

TEST(BatchPlateDrawing, ABatchOfFiveShowsFiveBlankTicksAndNoHealthTick) {
    BatchRig rig = make_batch_rig(0);
    queue_batch(rig, 5);
    const int slot = static_cast<int>(reserved_slot(rig.row));
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_EQ(blank_pixels(pixels, slot).size(), 5U * 24U) << "five blanks, four bars each";
    EXPECT_EQ(health_tick_quads(pixels, slot), 0U) << "nothing has been built to be hurt";
    float left = 1.0e9F;
    float right = -1.0e9F;
    for (const Px& p : blank_pixels(pixels, slot)) {
        left = std::min(left, p.x);
        right = std::max(right, p.x);
    }
    EXPECT_NEAR(left, slot_left(static_cast<std::size_t>(slot)), kEdgeTolerance)
        << "left-justified, as the health ticks are";
    EXPECT_NEAR(right,
                slot_left(static_cast<std::size_t>(slot)) + (4.0F * kTickPitchPx) + kTickWidthPx,
                kEdgeTolerance)
        << "at the same pitch";
}

TEST(BatchPlateDrawing, EachBlankFillsWithAHealthTickAsItsUnitCompletes) {
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 5);
    const int slot = static_cast<int>(reserved_slot(rig.row));
    ASSERT_TRUE(tick_until(rig, [&] { return scavengers_made(rig) == 2; })) << "never built";
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_EQ(health_tick_quads(pixels, slot), 2U) << "two built: two health ticks";
    EXPECT_EQ(blank_pixels(pixels, slot).size(), 3U * 24U) << "three still to come: three blanks";
}

TEST(BatchPlateDrawing, TheIconFillsFromTheBottomAsTheBuildRuns) {
    // Sampled a third of the way in: the fill line then cuts through the silhouette, and the fill
    // and its complement (0.7) draw visibly different ink.
    constexpr float kBuilt = 0.3F;
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 2);
    const std::size_t slot = reserved_slot(rig.row);
    const float total = static_cast<float>(sim::spec_of(UnitKind::Scavenger).build_ticks);
    ASSERT_TRUE(tick_until(rig, [&] {
        return 1.0F - (static_cast<float>(rig.sim.find(rig.factory)->queue.left) / total) > kBuilt
               && rig.sim.find(rig.factory)->queue.left > 0;
    })) << "never reached the sampled point";
    // The share built, read off the sim's own countdown and not off `read_batch`, so the drawing is
    // held to the build and not to the function that reads it.
    const float built = 1.0F - (static_cast<float>(rig.sim.find(rig.factory)->queue.left) / total);
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const IconBox box = key_icon_box(slot_left(slot), kMarginPx, 1.0F, kSlotPx);
    const float cell = box.size / static_cast<float>(kIconCells);
    const float first_filled_row
        = static_cast<float>(kIconCells) - std::round(built * static_cast<float>(kIconCells));
    std::vector<Px> ink = icon_pixels(pixels, static_cast<int>(slot));
    ASSERT_FALSE(ink.empty()) << "part of the icon is filled";
    float top_of_ink = 1.0e9F;
    for (const Px& p : ink) {
        top_of_ink = std::min(top_of_ink, p.y);
    }
    // The ink starts at the first row of the scavenger's mask, from the fill line down, that has a
    // lit cell: exactly there, so too little fill and too much both fail.
    const IconMask& mask = kind_icon(UnitKind::Scavenger);
    std::size_t first_lit = static_cast<std::size_t>(first_filled_row);
    while (first_lit < kIconCells && mask.at(first_lit).find('#') == std::string_view::npos) {
        ++first_lit;
    }
    ASSERT_LT(first_lit, kIconCells);
    EXPECT_NEAR(top_of_ink, box.top + (static_cast<float>(first_lit) * cell), kEdgeTolerance)
        << "the ink stands below the fill line and reaches up to it";
    std::size_t ghosts = 0;
    for (const Px& p : pixels) {
        ghosts += (slot_at(p.x) == static_cast<int>(slot) && p.colour == kStripIconGhost) ? 1U : 0U;
    }
    EXPECT_GT(ghosts, 0U) << "and the unfilled part of the silhouette is still there, dimmed";
}

TEST(BatchPlateDrawing, TheIconIsEmptyWhileTheBuildHasNotStarted) {
    BatchRig rig = make_batch_rig(0);
    queue_batch(rig, 2);
    const int slot = static_cast<int>(reserved_slot(rig.row));
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_TRUE(icon_pixels(pixels, slot).empty()) << "no ink at all";
    EXPECT_FALSE(std::none_of(pixels.begin(), pixels.end(), [slot](const Px& p) {
        return slot_at(p.x) == slot && p.colour == kStripIconGhost;
    })) << "only the ghost of the silhouette";
}

TEST(BatchPlateDrawing, AnOrdinaryKeyDrawsNoBlankTickAndNoGhost) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    for (const Px& p : pixels) {
        EXPECT_NE(p.colour, kStripBlankTickEdge);
        EXPECT_NE(p.colour, kStripIconGhost);
    }
}

TEST(BatchPlateDrawing, AReservedKeyIsStillJustThreeThingsAndTheRowDoesNotCloseUp) {
    BatchRig rig = make_batch_rig(0);
    queue_batch(rig, 3);
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_EQ(drawn_slots(pixels), (std::vector<int>{2, 4, 5, 6, 7}))
        << "the factory's 2, F1..F3 and the batch's F4; the empty keys are not drawn";
}

// ---- round 16, slice L: a LONE build takes its key and starts filling at once
//
// Harri, 2026-11-11: "When there IS enough scrap, and I press a number to build something, the same
// visual queue that something is happening as with a batch build: the new icon for the vehicle
// should display with the 'filling' visual queue immediately." A lone build's queue entry carries
// an id of the sim's own (above every token an order can carry); that id is its token.

/// The batch id the producer's front entry carries: a lone build's own.
[[nodiscard]] std::uint32_t front_token(const BatchRig& rig) {
    return rig.sim.find(rig.factory)->queue.entries.at(0).batch;
}

TEST(BatchPlateLone, ALonePressTakesItsKeyAndShowsTheIconFillingOnceItsEntryStarts) {
    BatchRig rig = make_batch_rig(kPlenty);
    rig.sim.enqueue(queue_one(rig.factory, 0));
    tick(rig);
    ASSERT_GT(rig.sim.find(rig.factory)->queue.count, 0U) << "it is queued";
    ASSERT_GT(front_token(rig), sim::kMaxBatchToken) << "a lone build: the sim's own id";
    const std::size_t slot = reserved_slot(rig.row, front_token(rig));
    ASSERT_EQ(slot, group_slot(4)) << "the first empty group key, taken the moment it is pressed";
    EXPECT_TRUE(rig.row.occupied(slot));
    EXPECT_EQ(batch_keys_in_use(rig.row), 4U);
    ASSERT_TRUE(tick_until(rig, [&] { return rig.sim.find(rig.factory)->queue.left > 0; }));
    const std::optional<BatchReading> reading
        = read_batch(rig.sim, Side::Player, rig.row.slots.at(slot));
    ASSERT_TRUE(reading.has_value());
    EXPECT_EQ(reading.value_or(BatchReading{}).kind, UnitKind::Scavenger) << "the right icon";
    EXPECT_EQ(reading.value_or(BatchReading{}).queued, 1U);
    tick(rig);
    EXPECT_GT(
        read_batch(rig.sim, Side::Player, rig.row.slots.at(slot)).value_or(BatchReading{}).fill,
        0.0F)
        << "once the entry has started the icon is filling";
    const float total = static_cast<float>(sim::spec_of(UnitKind::Scavenger).build_ticks);
    ASSERT_TRUE(tick_until(rig, [&] {
        return 1.0F - (static_cast<float>(rig.sim.find(rig.factory)->queue.left) / total) > 0.3F;
    })) << "never a third in";
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_FALSE(icon_pixels(pixels, static_cast<int>(slot)).empty()) << "ink in the key's icon";
    EXPECT_EQ(blank_pixels(pixels, static_cast<int>(slot)).size(), 24U) << "one blank tick";
}

TEST(BatchPlateLone, ALonePressWhoseEntryHasNotStartedShowsThePlateWithAFillOfExactlyZero) {
    // No scrap: the entry waits at the front and never starts. (A lone build closes its queue, so
    // it can never sit behind another entry: not-yet-started is the only way to be at zero.)
    BatchRig rig = make_batch_rig(0);
    rig.sim.enqueue(queue_one(rig.factory, 0));
    tick(rig);
    const std::size_t slot = reserved_slot(rig.row, front_token(rig));
    ASSERT_EQ(slot, group_slot(4));
    const std::optional<BatchReading> reading
        = read_batch(rig.sim, Side::Player, rig.row.slots.at(slot));
    ASSERT_TRUE(reading.has_value());
    EXPECT_EQ(reading.value_or(BatchReading{}).fill, 0.0F);
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_TRUE(icon_pixels(pixels, static_cast<int>(slot)).empty()) << "no ink yet";
    EXPECT_EQ(blank_pixels(pixels, static_cast<int>(slot)).size(), 24U);
}

TEST(BatchPlateLone, AShiftedPressIsHeldWithNoPlateAndShowsItWithNoFillOnceShiftGoesUp) {
    BatchRig rig = make_batch_rig(0);
    const std::size_t before = batch_keys_in_use(rig.row);
    // Held: shift is down, so the order is still in the interaction and the sim has seen nothing.
    tick(rig);
    EXPECT_EQ(batch_keys_in_use(rig.row), before) << "nothing queued, nothing drawn";
    // Shift goes up: the run reaches the queue under its token, and the plate shows, unfilled.
    queue_batch(rig, 2);
    const std::size_t slot = reserved_slot(rig.row);
    ASSERT_LT(slot, kRowSlots);
    EXPECT_EQ(
        read_batch(rig.sim, Side::Player, rig.row.slots.at(slot)).value_or(BatchReading{}).fill,
        0.0F);
}

TEST(BatchPlateLone, ThePlateIsReadFromTheProducersQueueSoTakingItAwayRemovesTheKey) {
    BatchRig rig = make_batch_rig(0);
    rig.sim.enqueue(queue_one(rig.factory, 0));
    tick(rig);
    const std::size_t slot = reserved_slot(rig.row, front_token(rig));
    ASSERT_EQ(slot, group_slot(4));
    ASSERT_TRUE(rig.row.occupied(slot));
    rig.sim.enqueue(sim::Order{rig.factory, sim::orders::CancelBuild{}});
    tick(rig);
    EXPECT_EQ(rig.sim.find(rig.factory)->queue.count, 0U);
    EXPECT_FALSE(read_batch(rig.sim, Side::Player, rig.row.slots.at(slot)).has_value());
    EXPECT_FALSE(rig.row.occupied(slot)) << "the queue no longer holds it: the key is let go";
    EXPECT_EQ(batch_keys_in_use(rig.row), 3U);
}

TEST(BatchPlateLone, AFinishedLoneBuildLandsOnTheKeyItWasHeld) {
    BatchRig rig = make_batch_rig(kPlenty);
    rig.sim.enqueue(queue_one(rig.factory, 0));
    tick(rig);
    const std::size_t slot = reserved_slot(rig.row, front_token(rig));
    ASSERT_EQ(slot, group_slot(4));
    ASSERT_TRUE(tick_until(rig, [&] { return rig.sim.find(rig.factory)->queue.count == 0; }));
    EXPECT_EQ(rig.row.slots.at(slot).units.size(), 1U) << "the unit landed on its key";
    EXPECT_TRUE(rig.row.slots.at(slot).held_for.empty()) << "and the hold is let go";
    EXPECT_FALSE(read_batch(rig.sim, Side::Player, rig.row.slots.at(slot)).has_value());
    EXPECT_EQ(batch_keys_in_use(rig.row), 4U) << "no key was taken twice";
}

// ---- round 10: the tick outline and the build gauge (Harri, 2026-11-05)

/// The quads of one colour in a slot, between two heights, as screen boxes with their depth. Every
/// quad is six vertices in emission order, so the matching vertices chunk into them.
struct QuadBox {
    float left{};
    float top{};
    float right{};
    float bottom{};
    float depth{};
};

[[nodiscard]] std::vector<QuadBox> quads_of(const std::vector<Px>& pixels, int slot,
                                            const std::array<float, 3>& colour, float from_y,
                                            float to_y) {
    std::vector<Px> mine;
    std::copy_if(pixels.begin(), pixels.end(), std::back_inserter(mine), [&](const Px& p) {
        return slot_at(p.x) == slot && p.colour == colour && p.y >= from_y && p.y <= to_y;
    });
    std::vector<QuadBox> out;
    if (mine.size() % 6 != 0) {
        ADD_FAILURE() << "vertices of one colour are not whole quads: " << mine.size();
        return out;
    }
    for (std::size_t i = 0; i < mine.size(); i += 6) {
        QuadBox box{1.0e9F, 1.0e9F, -1.0e9F, -1.0e9F, mine.at(i).depth};
        for (std::size_t j = i; j < i + 6; ++j) {
            box.left = std::min(box.left, mine.at(j).x);
            box.right = std::max(box.right, mine.at(j).x);
            box.top = std::min(box.top, mine.at(j).y);
            box.bottom = std::max(box.bottom, mine.at(j).y);
        }
        out.push_back(box);
    }
    return out;
}

constexpr float kAnyY = 1.0e9F;

TEST(TickOutline, EveryTickIsRingedInDarkGreyOnePixelOutsideItsBoxAndBehindIt) {
    // Two units built and three blanks to come: five ticks of both kinds.
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 5);
    const int slot = static_cast<int>(reserved_slot(rig.row));
    ASSERT_TRUE(tick_until(rig, [&] { return scavengers_made(rig) == 2; })) << "never built";
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const std::vector<QuadBox> rings
        = quads_of(pixels, slot, kStripTickOutline, kTickTopPx - 2.0F, kAnyY);
    ASSERT_EQ(rings.size(), 5U) << "one outline a tick, health and blank alike";
    for (std::size_t i = 0; i < rings.size(); ++i) {
        // Literals: 1 px at 720 outside a 4 x 14 box that starts on the key's left edge, 7 px
        // apart.
        const float left
            = slot_left(static_cast<std::size_t>(slot)) + (7.0F * static_cast<float>(i));
        EXPECT_NEAR(rings.at(i).left, left - 1.0F, kEdgeTolerance) << "tick " << i;
        EXPECT_NEAR(rings.at(i).right, left + 4.0F + 1.0F, kEdgeTolerance) << "tick " << i;
        EXPECT_NEAR(rings.at(i).top, 114.0F - 1.0F, kEdgeTolerance) << "tick " << i;
        EXPECT_NEAR(rings.at(i).bottom, 128.0F + 1.0F, kEdgeTolerance) << "tick " << i;
    }
    for (std::size_t i = 1; i < rings.size(); ++i) {
        EXPECT_NEAR(rings.at(i).left - rings.at(i - 1).right, 1.0F, kEdgeTolerance)
            << "two outlines leave one pixel of the world between the ticks";
    }
    // Dark grey: equal channels, neither black nor light.
    EXPECT_FLOAT_EQ(kStripTickOutline.at(0), kStripTickOutline.at(1));
    EXPECT_FLOAT_EQ(kStripTickOutline.at(1), kStripTickOutline.at(2));
    EXPECT_GE(kStripTickOutline.at(0), 0.2F) << "not black";
    EXPECT_LE(kStripTickOutline.at(0), 0.45F) << "not light";
    // Behind: every other thing in the tick row is nearer than the outline.
    float nearest_ring = 1.0e9F;
    for (const QuadBox& ring : rings) {
        nearest_ring = std::min(nearest_ring, ring.depth);
    }
    for (const Px& p : pixels) {
        if (slot_at(p.x) == slot && p.y >= kTickTopPx - 0.1F && p.colour != kStripTickOutline) {
            EXPECT_LT(p.depth, nearest_ring) << "the outline lies under the tick, never over it";
        }
    }
}

TEST(TickOutline, NoSingleDarkTrackRunsBehindTheWholeRowAnyMore) {
    Rig rig = make_rig();
    for (const Px& p : row_pixels(rig.sim, rig.options)) {
        EXPECT_NE(p.colour, (std::array<float, 3>{0.25F, 0.25F, 0.25F}))
            << "the row's old shared track";
    }
}

TEST(TickOutline, AKeyWithOneVehicleHasExactlyOneOutline) {
    Rig rig = make_rig();
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    EXPECT_EQ(quads_of(pixels, 4, kStripTickOutline, kTickTopPx - 2.0F, kAnyY).size(), 1U);
}

/// The icon's lit extent across, in cells: the glyph is narrower than its square, which is the
/// whole reason the gauge has to be the plate's and not the glyph's.
[[nodiscard]] std::size_t lit_width(const IconMask& mask) {
    std::size_t left = kIconCells;
    std::size_t right = 0;
    for (const std::string_view row : mask) {
        const std::size_t first = row.find('#');
        const std::size_t last = row.rfind('#');
        if (first != std::string_view::npos) {
            left = std::min(left, first);
            right = std::max(right, last + 1);
        }
    }
    return right > left ? right - left : 0;
}

TEST(BuildGauge, TheFillRisesAcrossTheWholeSquareAndNotOnlyWhereTheGlyphIs) {
    // Harri: "It only affects the part of the icon that is visible. Some icons are not that tall,
    // and you can't tell how close to the end the build is."
    constexpr float kBuilt = 0.3F;
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 2);
    const std::size_t slot = reserved_slot(rig.row);
    const float total = static_cast<float>(sim::spec_of(UnitKind::Scavenger).build_ticks);
    ASSERT_TRUE(tick_until(rig, [&] {
        return 1.0F - (static_cast<float>(rig.sim.find(rig.factory)->queue.left) / total) > kBuilt
               && rig.sim.find(rig.factory)->queue.left > 0;
    })) << "never reached the sampled point";
    const float built = 1.0F - (static_cast<float>(rig.sim.find(rig.factory)->queue.left) / total);
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const IconBox box = key_icon_box(slot_left(slot), kMarginPx, 1.0F, kSlotPx);
    ASSERT_LT(static_cast<float>(lit_width(kind_icon(UnitKind::Scavenger))), box.size)
        << "the glyph does not fill its square, or this test proves nothing";

    const std::vector<QuadBox> fill
        = quads_of(pixels, static_cast<int>(slot), kStripBuildFill, 0.0F, kTickTopPx);
    ASSERT_EQ(fill.size(), 1U) << "one rectangle";
    const float rows = std::round(built * static_cast<float>(kIconCells));
    EXPECT_NEAR(fill.front().left, box.left, kEdgeTolerance) << "from the square's left edge";
    EXPECT_NEAR(fill.front().right, box.left + box.size, kEdgeTolerance)
        << "to its right edge: the width of the plate, not of the glyph";
    EXPECT_NEAR(fill.front().bottom, box.top + box.size, kEdgeTolerance) << "up from the bottom";
    EXPECT_NEAR(fill.front().top, box.top + box.size - rows, kEdgeTolerance)
        << "to the share built, a cell row at a time";
}

TEST(BuildGauge, TheWholeSquareIsTheTrackSoTheRemainingBuildCanBeRead) {
    BatchRig rig = make_batch_rig(0);
    queue_batch(rig, 2);
    const std::size_t slot = reserved_slot(rig.row);
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const IconBox box = key_icon_box(slot_left(slot), kMarginPx, 1.0F, kSlotPx);
    const std::vector<QuadBox> track
        = quads_of(pixels, static_cast<int>(slot), kStripBuildTrack, 0.0F, kTickTopPx);
    ASSERT_EQ(track.size(), 1U);
    EXPECT_NEAR(track.front().left, box.left, kEdgeTolerance);
    EXPECT_NEAR(track.front().right, box.left + box.size, kEdgeTolerance);
    EXPECT_NEAR(track.front().top, box.top, kEdgeTolerance);
    EXPECT_NEAR(track.front().bottom, box.top + box.size, kEdgeTolerance);
    EXPECT_TRUE(quads_of(pixels, static_cast<int>(slot), kStripBuildFill, 0.0F, kTickTopPx).empty())
        << "nothing built yet, nothing filled";
}

TEST(BuildGauge, ItLiesUnderTheGlyphAndTheFillLiesOverTheTrack) {
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 2);
    const std::size_t slot = reserved_slot(rig.row);
    const float total = static_cast<float>(sim::spec_of(UnitKind::Scavenger).build_ticks);
    ASSERT_TRUE(tick_until(rig, [&] {
        const std::uint32_t left = rig.sim.find(rig.factory)->queue.left;
        return left > 0 && 1.0F - (static_cast<float>(left) / total) > 0.3F;
    })) << "never reached a build with something in the gauge";
    const std::vector<Px> pixels = row_pixels(rig.sim, rig.options);
    const int s = static_cast<int>(slot);
    const std::vector<QuadBox> fill = quads_of(pixels, s, kStripBuildFill, 0.0F, kTickTopPx);
    const std::vector<QuadBox> track = quads_of(pixels, s, kStripBuildTrack, 0.0F, kTickTopPx);
    ASSERT_EQ(fill.size(), 1U);
    ASSERT_EQ(track.size(), 1U);
    // Depth is along the camera's axis, so it varies across a quad as the ray slants: compare the
    // two at ONE screen point, the square's bottom-left corner, where both have a vertex.
    const auto depth_at_corner = [&](const std::array<float, 3>& colour) {
        const IconBox box = key_icon_box(slot_left(slot), kMarginPx, 1.0F, kSlotPx);
        for (const Px& p : pixels) {
            if (p.colour == colour && std::abs(p.x - box.left) < kEdgeTolerance
                && std::abs(p.y - (box.top + box.size)) < kEdgeTolerance) {
                return p.depth;
            }
        }
        ADD_FAILURE() << "no vertex on the square's bottom-left corner";
        return 0.0F;
    };
    EXPECT_LT(depth_at_corner(kStripBuildFill), depth_at_corner(kStripBuildTrack))
        << "the fill is over the track";
    for (const Px& p : pixels) {
        if (slot_at(p.x) == s && (p.colour == kStripIconInk || p.colour == kStripIconGhost)) {
            EXPECT_LT(p.depth, fill.front().depth) << "the glyph is over the fill";
        }
    }
}

TEST(BuildGauge, AnOrdinaryKeyAndAFinishedBatchDrawNeitherTrackNorFill) {
    Rig plain = make_rig();
    for (const Px& p : row_pixels(plain.sim, plain.options)) {
        EXPECT_NE(p.colour, kStripBuildFill);
        EXPECT_NE(p.colour, kStripBuildTrack);
    }
    // "The visual effect can then go away once the build is complete."
    BatchRig rig = make_batch_rig(kPlenty);
    queue_batch(rig, 2);
    const std::size_t slot = reserved_slot(rig.row);
    ASSERT_TRUE(tick_until(rig, [&] { return scavengers_made(rig) == 2; })) << "never built";
    ASSERT_FALSE(read_batch(rig.sim, Side::Player, rig.row.slots.at(slot)).has_value())
        << "the batch is done";
    for (const Px& p : row_pixels(rig.sim, rig.options)) {
        EXPECT_NE(p.colour, kStripBuildFill);
        EXPECT_NE(p.colour, kStripBuildTrack);
    }
}

} // namespace
} // namespace protekt::game

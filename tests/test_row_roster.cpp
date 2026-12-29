// G186, THE ROSTER (Harri): a function key holds ONE KIND and at most TEN vehicles; a batch goes
// under one key whole; a newcomer joins the oldest key of its kind with room before it opens
// another; shift + a function key moves only what is built, and the rest of a batch still arrives
// on the key the batch had; and a LOADED battle starts with no keys, because a save has none in it.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "protekt/game/row.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::game {
namespace {

using sim::Side;
using sim::Spawn;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr std::uint32_t kToken = 9; ///< a shift gesture's

[[nodiscard]] std::vector<UnitId> group_of(const RowState& row, int n) {
    return row.slots.at(group_slot(n)).units;
}

/// `count` of `kind` in a row of tiles at `y`, six apart.
void add(std::vector<Spawn>& spawns, UnitKind kind, int count, int y) {
    for (int i = 0; i < count; ++i) {
        spawns.push_back({kind, Side::Player, 10 + (6 * i), y});
    }
}

[[nodiscard]] sim::Sim standing(const std::vector<Spawn>& spawns) {
    return sim::Sim::create(sim::Scenario{kSeed, spawns});
}

/// The machine a key is of: a turret is the same machine standing or on its wheels.
[[nodiscard]] UnitKind machine(UnitKind kind) {
    return kind == UnitKind::DeployedTurret ? UnitKind::Turret : kind;
}

/// THE RULE, over every F key: one kind, ten at most, and no vehicle under two keys. Empty when it
/// holds, else what broke it.
[[nodiscard]] std::string broken_rule(const sim::Sim& sim, const RowState& row) {
    std::vector<UnitId> seen;
    for (int n = 1; n <= kRowGroups; ++n) {
        const std::vector<UnitId> units = group_of(row, n);
        if (units.size() > kRowKeyCapacity) {
            return "F" + std::to_string(n) + " holds " + std::to_string(units.size());
        }
        for (const UnitId id : units) {
            const UnitKind kind = sim.find(id)->kind;
            const UnitKind first = sim.find(units.front())->kind;
            if (machine(kind) != machine(first)) {
                return "F" + std::to_string(n) + " holds a " + std::string(sim::to_string(first))
                       + " and a " + std::string(sim::to_string(kind));
            }
            if (std::find(seen.begin(), seen.end(), id) != seen.end()) {
                return "unit " + std::to_string(id.value) + " is under two keys";
            }
            seen.push_back(id);
        }
    }
    return {};
}

[[nodiscard]] std::size_t keyed(const RowState& row) {
    std::size_t units = 0;
    for (int n = 1; n <= kRowGroups; ++n) {
        units += group_of(row, n).size();
    }
    return units;
}

/// The F key of `id`, or 0.
[[nodiscard]] int key_of(const RowState& row, UnitId id) {
    for (int n = 1; n <= kRowGroups; ++n) {
        const std::vector<UnitId> units = group_of(row, n);
        if (std::find(units.begin(), units.end(), id) != units.end()) {
            return n;
        }
    }
    return 0;
}

// --------------------------------------------------------------------------- a loaded battle

TEST(RowRoster, ALoadedBattleHasNoUnitOnAnyFKeyAndNoFrameSeatsOne) {
    const sim::Sim sim = sim::Sim::create(sim::skirmish(kSeed));
    RowState fresh;
    fresh.seed_from_start(sim, Side::Player, 0);
    ASSERT_GT(keyed(fresh), 0U) << "a fresh battle still seeds by kind";

    RowState row;
    row.start_unkeyed(sim, Side::Player, 2);
    EXPECT_EQ(keyed(row), 0U);
    EXPECT_EQ(row.nav_marks, 2U);
    row.update(sim, Side::Player, 0);
    EXPECT_EQ(keyed(row), 0U) << "the next frame must not find them new";
}

TEST(RowRoster, ALoadedUnitTakesAKeyWhenHePutsItOnOneAndWhatIsNewTakesOneItself) {
    std::vector<Spawn> spawns{{UnitKind::Factory, Side::Player, 60, 60}};
    add(spawns, UnitKind::Tank, 3, 10);
    const sim::Sim sim = standing(spawns);
    const UnitId first = sim.units().at(1).id;
    const UnitId second = sim.units().at(2).id;
    const UnitId third = sim.units().at(3).id;
    const std::vector<UnitId> factory_only{sim.units().at(0).id};
    RowState row;
    row.start_unkeyed(sim, Side::Player, 0);
    EXPECT_EQ(row.slots.at(2).units, factory_only) << "the building keys are the sim's, as ever";
    EXPECT_EQ(row.move_into(sim, factory_only, 4), RowMove::NothingToMove);

    const std::vector<UnitId> pair{first, second};
    EXPECT_EQ(row.move_into(sim, pair, 4), RowMove::Moved);
    EXPECT_EQ(group_of(row, 4), pair);

    spawns.push_back({UnitKind::MortarBike, Side::Player, 40, 40});
    const sim::Sim later = standing(spawns);
    row.update(later, Side::Player, 0);
    EXPECT_EQ(group_of(row, 1), std::vector<UnitId>{later.units().back().id});
    EXPECT_EQ(group_of(row, 4), pair);
    EXPECT_EQ(key_of(row, third), 0) << "nothing invents a key for it";
}

TEST(RowRoster, LeavingALoadedVehicleOpensNoKeyForIt) {
    std::vector<Spawn> spawns;
    add(spawns, UnitKind::Tank, 2, 10);
    const sim::Sim sim = standing(spawns);
    const UnitId driven = sim.units().at(0).id;
    const UnitId other = sim.units().at(1).id;
    RowState row;
    row.start_unkeyed(sim, Side::Player, 0, driven);
    EXPECT_TRUE(row.swap_driven(sim, driven, other));
    row.update(sim, Side::Player, 0, other);
    EXPECT_EQ(keyed(row), 0U);
}

// --------------------------------------------------------------------------- ten to a key

TEST(RowRoster, TenTanksShareAKeyAndTheEleventhOpensASecond) {
    std::vector<Spawn> spawns{{UnitKind::MortarBike, Side::Player, 40, 40}};
    add(spawns, UnitKind::Tank, 10, 10);
    RowState row;
    row.update(standing(spawns), Side::Player, 0);
    ASSERT_EQ(group_of(row, 1).size(), 1U) << "the bike";
    EXPECT_EQ(group_of(row, 2).size(), 10U);
    EXPECT_FALSE(row.occupied(group_slot(3)));

    add(spawns, UnitKind::Tank, 1, 20);
    const sim::Sim sim = standing(spawns);
    row.update(sim, Side::Player, 0);
    EXPECT_EQ(group_of(row, 2).size(), 10U);
    EXPECT_EQ(group_of(row, 3), std::vector<UnitId>{sim.units().back().id});
    EXPECT_EQ(group_of(row, 1).size(), 1U) << "never on a key of another kind";
}

TEST(RowRoster, TheOpeningForceIsTenToAKeyToo) {
    std::vector<Spawn> spawns;
    add(spawns, UnitKind::Tank, 23, 10);
    const sim::Sim sim = standing(spawns);
    RowState row;
    row.seed_from_start(sim, Side::Player, 0);
    EXPECT_EQ(group_of(row, 1).size(), 10U);
    EXPECT_EQ(group_of(row, 2).size(), 10U);
    EXPECT_EQ(group_of(row, 3).size(), 3U);
}

TEST(RowRoster, WithEveryKeyTakenTheEleventhIsUnseenUntilThereIsRoom) {
    constexpr std::array<UnitKind, 9> kOthers{
        UnitKind::HoverTank, UnitKind::MortarBike, UnitKind::RocketTank,
        UnitKind::Scout,     UnitKind::Walker,     UnitKind::Apc,
        UnitKind::Tug,       UnitKind::Turret,     UnitKind::AssaultTank};
    std::vector<Spawn> spawns;
    add(spawns, UnitKind::Tank, 11, 10);
    for (std::size_t i = 0; i < kOthers.size(); ++i) {
        spawns.push_back({kOthers.at(i), Side::Player, 10 + (6 * static_cast<int>(i)), 30});
    }
    const sim::Sim sim = standing(spawns);
    const UnitId eleventh = sim.units().at(10).id;
    RowState row;
    row.seed_from_start(sim, Side::Player, 0, eleventh); // he is in it, so ten and nine kinds
    row.update(sim, Side::Player, 0);
    EXPECT_EQ(group_of(row, 1).size(), 10U);
    EXPECT_EQ(key_of(row, eleventh), 0);

    const UnitId leaver = group_of(row, 1).front();
    row.update(sim, Side::Player, 0, leaver); // he takes one of the ten
    EXPECT_EQ(key_of(row, eleventh), 1) << "room on its own kind's key is room for it";
}

TEST(RowRoster, AMoveThatWouldMakeElevenIsRefusedAndNothingChanges) {
    std::vector<Spawn> spawns;
    add(spawns, UnitKind::Tank, 12, 10);
    const sim::Sim sim = standing(spawns);
    RowState row;
    row.update(sim, Side::Player, 0);
    ASSERT_EQ(group_of(row, 1).size(), 10U);
    ASSERT_EQ(group_of(row, 2).size(), 2U);
    const std::vector<UnitId> pair = group_of(row, 2);
    const std::vector<UnitId> two_of_ten{group_of(row, 1).at(0), group_of(row, 1).at(1)};
    const RowState before = row;

    EXPECT_EQ(row.move_into(sim, pair, 1), RowMove::KeyFull);
    EXPECT_EQ(row.slots, before.slots) << "all or nothing";
    EXPECT_FALSE(move_refusal_message(RowMove::KeyFull).empty());

    // Units already under the target take no second seat, so his own ten onto their key is fine.
    EXPECT_EQ(row.move_into(sim, before.slots.at(group_slot(1)).units, 1), RowMove::Moved);
    EXPECT_EQ(row.slots, before.slots);
    // And eight and two is ten: the most a key takes.
    ASSERT_EQ(row.move_into(sim, two_of_ten, 5), RowMove::Moved);
    EXPECT_EQ(row.move_into(sim, pair, 1), RowMove::Moved);
    EXPECT_EQ(group_of(row, 1).size(), 10U);
}

// --------------------------------------------------------------------------- its own kind first

TEST(RowRoster, ANewcomerJoinsTheOldestKeyOfItsKindAndNotTheLowest) {
    std::vector<Spawn> spawns;
    add(spawns, UnitKind::Tank, 2, 10);
    RowState row;
    row.update(standing(spawns), Side::Player, 0);
    const std::vector<UnitId> first{group_of(row, 1).at(0)};
    const std::vector<UnitId> second{group_of(row, 1).at(1)};
    ASSERT_EQ(row.move_into(standing(spawns), first, 7), RowMove::Moved);
    ASSERT_EQ(row.move_into(standing(spawns), second, 3), RowMove::Moved);

    add(spawns, UnitKind::Tank, 1, 20);
    row.update(standing(spawns), Side::Player, 0);
    EXPECT_EQ(group_of(row, 7).size(), 2U) << "F7 was opened before F3";
    EXPECT_EQ(group_of(row, 3), second);
    EXPECT_FALSE(row.occupied(group_slot(1)));
}

TEST(RowRoster, ATurretStandingAndATurretOnItsWheelsAreOneKind) {
    std::vector<Spawn> spawns;
    add(spawns, UnitKind::Turret, 2, 10);
    sim::Sim sim = standing(spawns);
    const UnitId standing_one = sim.units().at(0).id;
    RowState row;
    row.update(sim, Side::Player, 0);
    sim.enqueue(sim::Order{standing_one, sim::orders::Deploy{10, 10}});
    for (int i = 0; i < 600 && sim.find(standing_one)->kind == UnitKind::Turret; ++i) {
        sim.step();
    }
    ASSERT_EQ(sim.find(standing_one)->kind, UnitKind::DeployedTurret);
    row.update(sim, Side::Player, 0);
    const std::vector<UnitId> both = group_of(row, 1);
    ASSERT_EQ(both.size(), 2U);
    EXPECT_EQ(row.move_into(sim, both, 6), RowMove::Moved) << "a key he may hold, he may move";
}

// --------------------------------------------------------------------------- a batch

/// A factory with the scrap to work, and `scavengers` of the player's own on F1.
struct Yard {
    sim::Sim sim;
    RowState row;
    UnitId factory{};

    explicit Yard(int scavengers) {
        sim::Scenario s;
        s.seed = kSeed;
        s.objectives = {};
        s.spawns = {Spawn{UnitKind::Factory, Side::Player, 52, 45}};
        for (int i = 0; i < scavengers; ++i) {
            s.spawns.push_back(
                Spawn{UnitKind::Scavenger, Side::Player, 46 + (i / 4), 47 + (i % 4)});
        }
        const sim::Fixed half = sim::Fixed::from_raw(sim::Fixed::kOne / 2);
        for (int i = 0; i < 120; ++i) {
            s.scrap.push_back(
                sim::Scrap{sim::fixed_add(sim::Fixed::from_int(42 + (i % 10)), half),
                           sim::fixed_add(sim::Fixed::from_int(34 + (i / 10)), half)});
        }
        sim = sim::Sim::create(s);
        factory = sim.units().front().id;
        row.update(sim, Side::Player, 0);
    }
    void frame() {
        sim.step();
        row.update(sim, Side::Player, 0);
    }
    void queue(int n) {
        for (int i = 0; i < n; ++i) {
            sim.enqueue(sim::Order{factory, sim::orders::Build{UnitKind::Scavenger, kToken}});
        }
        frame();
    }
    [[nodiscard]] std::vector<UnitId> made() const {
        std::vector<UnitId> units;
        for (const sim::Unit& unit : sim.units()) {
            if (unit.batch == kToken) {
                units.push_back(unit.id);
            }
        }
        return units;
    }
    /// Frames until `n` of the batch are built. False: they never were.
    [[nodiscard]] bool build(std::size_t n) {
        for (int i = 0; i < 9000 && made().size() < n; ++i) {
            frame();
        }
        return made().size() >= n;
    }
    /// The F key whose plate shows the batch still being built, or 0.
    [[nodiscard]] int plate() const {
        int found = 0;
        for (int n = 1; n <= kRowGroups; ++n) {
            if (read_batch(sim, Side::Player, row.slots.at(group_slot(n))).has_value()) {
                EXPECT_EQ(found, 0) << "two plates show one batch: F" << found << " and F" << n;
                found = n;
            }
        }
        return found;
    }
};

TEST(RowRoster, AHalfFullKeyTakesTheNextBatchOfItsKind) {
    Yard yard(5);
    ASSERT_EQ(group_of(yard.row, 1).size(), 5U);
    yard.queue(4);
    EXPECT_EQ(yard.plate(), 1) << "before any of it is built";
    ASSERT_TRUE(yard.build(4));
    for (const UnitId id : yard.made()) {
        EXPECT_EQ(key_of(yard.row, id), 1);
    }
    EXPECT_FALSE(yard.row.occupied(group_slot(2)));
}

TEST(RowRoster, ABatchThatDoesNotFitWholeTakesAKeyOfItsOwn) {
    Yard yard(8);
    yard.queue(4);
    EXPECT_EQ(yard.plate(), 2) << "every unit of a batch goes under one key";
    ASSERT_TRUE(yard.build(4));
    for (const UnitId id : yard.made()) {
        EXPECT_EQ(key_of(yard.row, id), 2);
    }
    EXPECT_EQ(group_of(yard.row, 1).size(), 8U);
}

TEST(RowRoster, MovingABatchsBuiltUnitsLeavesTheRestUnderItsOwnKey) {
    // The batch is held F2; its first two are moved DOWN the row to F1, then (another yard) UP to
    // F9, and whichever way they went the rest arrive on F2.
    for (const int target : {1, 9}) {
        Yard yard(8);
        ASSERT_EQ(yard.row.move_into(yard.sim, group_of(yard.row, 1), 8), RowMove::Moved);
        // F1 is empty now; a mark of its own keeps the batch off it.
        const std::vector<UnitId> one{group_of(yard.row, 8).front()};
        ASSERT_EQ(yard.row.move_into(yard.sim, one, 1), RowMove::Moved);
        yard.queue(10);
        ASSERT_EQ(yard.plate(), 2);
        ASSERT_EQ(yard.row.move_into(yard.sim, one, 8), RowMove::Moved); // F1 is free again

        ASSERT_TRUE(yard.build(2));
        const std::vector<UnitId> built = yard.made();
        ASSERT_EQ(group_of(yard.row, 2), built);
        ASSERT_EQ(yard.row.move_into(yard.sim, built, target), RowMove::Moved);
        yard.frame();
        EXPECT_EQ(yard.plate(), 2) << "the batch keeps its key";
        ASSERT_TRUE(yard.build(4));
        EXPECT_EQ(group_of(yard.row, target), built) << "the moved ones stay where he put them";
        const std::vector<UnitId> all = yard.made();
        for (std::size_t i = built.size(); i < all.size(); ++i) {
            EXPECT_EQ(key_of(yard.row, all.at(i)), 2)
                << "the rest of the batch, moved to F" << target;
        }
    }
}

TEST(RowRoster, SeatsPromisedToABatchAreNotGivenAway) {
    Yard yard(8);
    const std::vector<UnitId> all = group_of(yard.row, 1);
    const std::vector<UnitId> three(all.begin(), all.begin() + 3);
    ASSERT_EQ(yard.row.move_into(yard.sim, three, 6), RowMove::Moved);
    yard.queue(5); // F1 holds five and is promised five
    ASSERT_EQ(yard.plate(), 1);
    const RowState before = yard.row;
    EXPECT_EQ(yard.row.move_into(yard.sim, three, 1), RowMove::KeyFull);
    EXPECT_EQ(yard.row.slots, before.slots);
}

TEST(RowRoster, ARunStillBeingTypedMovesToAKeyThatTakesItWholeAsItGrows) {
    std::vector<Spawn> spawns;
    add(spawns, UnitKind::Tank, 7, 10);
    const sim::Sim sim = standing(spawns);
    RowState row;
    row.update(sim, Side::Player, 0);
    for (std::size_t presses = 1; presses <= 10; ++presses) {
        row.update(sim, Side::Player, 0, {}, ComingBatch{kToken, UnitKind::Tank, presses});
        const std::vector<ComingBatch> run{{kToken, UnitKind::Tank, presses}};
        const int want = presses <= 3 ? 1 : 2; // seven stand on F1
        EXPECT_EQ(row.slots.at(group_slot(want)).held_for, run) << presses;
        EXPECT_TRUE(row.slots.at(group_slot(3 - want)).held_for.empty()) << presses;
    }
    row.update(sim, Side::Player, 0); // Tab: called off
    EXPECT_FALSE(row.occupied(group_slot(2)));
    EXPECT_EQ(group_of(row, 1).size(), 7U);
}

TEST(RowRoster, TheVehicleHeLeavesJoinsItsOwnKindsKeyToo) {
    std::vector<Spawn> spawns{{UnitKind::MortarBike, Side::Player, 40, 40}};
    add(spawns, UnitKind::Tank, 3, 10);
    const sim::Sim sim = standing(spawns);
    const UnitId bike = sim.units().at(0).id;
    const UnitId driven = sim.units().at(1).id;
    RowState row;
    row.seed_from_start(sim, Side::Player, 0, driven);
    ASSERT_EQ(group_of(row, 2).size(), 2U);
    ASSERT_TRUE(row.swap_driven(sim, driven, bike)); // F1 is free now, and the tanks are on F2
    EXPECT_EQ(key_of(row, driven), 2);
    EXPECT_FALSE(row.occupied(group_slot(1)));
}

// --------------------------------------------------------------------------- the invariant

/// Two producers with scrap in the bank for a long build list, and no enemy to end it.
[[nodiscard]] sim::Sim busy_yard() {
    sim::Scenario s;
    s.seed = kSeed;
    s.objectives = {};
    s.store_capacity = 9000;
    s.start_ore = 9000;
    s.spawns = {Spawn{UnitKind::Factory, Side::Player, 52, 45},
                Spawn{UnitKind::Recycler, Side::Player, 64, 52},
                Spawn{UnitKind::Turret, Side::Player, 40, 40},
                Spawn{UnitKind::Turret, Side::Player, 40, 46},
                Spawn{UnitKind::Tank, Side::Player, 34, 40}};
    return sim::Sim::create(s);
}

TEST(RowRoster, OverALongBattleNoKeyEverHoldsTwoKindsOrMoreThanTen) {
    // 20,000 ticks: the player's producers build every kind they are asked for,
    // lone and in batches; turrets, scavengers and the recycler deploy; and at random he moves
    // units about the row, half the time badly.
    sim::Sim sim = busy_yard();
    RowState row;
    row.seed_from_start(sim, Side::Player, 0);
    std::mt19937 dice(186); // NOLINT(cert-msc32-c,cert-msc51-cpp): the same battle every run
    const auto roll = [&dice](std::size_t below) { return dice() % below; };
    std::uint32_t token = 0;
    std::array<int, 5> outcomes{}; // Moved, NothingToMove, MixedKinds, DifferentKind, KeyFull
    std::size_t deployed = 0;
    const std::size_t opening = sim.units().size();
    for (int i = 0; i < 20'000; ++i) {
        if (i % 150 == 0) {
            const std::size_t standing_units = sim.units().size();
            for (std::size_t u = 0; u < standing_units; ++u) {
                const sim::Unit unit = sim.units().at(u);
                if (unit.side != Side::Player || !unit.alive) {
                    continue;
                }
                if (sim::is_producer(unit.kind) && unit.queue.count == 0) {
                    constexpr std::array<UnitKind, 6> kAsk{
                        UnitKind::Scavenger, UnitKind::Tank,      UnitKind::Turret,
                        UnitKind::Scout,     UnitKind::Scavenger, UnitKind::MortarBike};
                    const UnitKind kind = kAsk.at(roll(kAsk.size()));
                    const std::size_t run = 1 + roll(3);
                    ++token;
                    for (std::size_t n = 0; n < run; ++n) {
                        sim.enqueue(
                            sim::Order{unit.id, sim::orders::Build{kind, run == 1 ? 0U : token}});
                    }
                } else if ((unit.kind == UnitKind::Turret && roll(8) == 0)
                           || unit.kind == UnitKind::Recycler) {
                    sim.enqueue(sim::Order{
                        unit.id, sim::orders::Deploy{unit.x.floor_int(), unit.y.floor_int()}});
                } else if (unit.kind == UnitKind::DeployedTurret) {
                    ++deployed;
                    if (roll(4) == 0) {
                        sim.enqueue(sim::Order{unit.id, sim::orders::Undeploy{}});
                    }
                }
            }
        }
        sim.step();
        row.update(sim, Side::Player, 0);
        ASSERT_EQ(broken_rule(sim, row), "") << "tick " << sim.tick();
        if (i % 40 == 0) {
            std::vector<UnitId> hand = group_of(row, 1 + static_cast<int>(roll(kRowGroups)));
            if (roll(4) == 0) {
                const std::vector<UnitId> more
                    = group_of(row, 1 + static_cast<int>(roll(kRowGroups)));
                hand.insert(hand.end(), more.begin(), more.end());
            }
            const RowState before = row;
            const RowMove outcome
                = row.move_into(sim, hand, 1 + static_cast<int>(roll(kRowGroups)));
            ++outcomes.at(outcome == RowMove::Moved           ? 0
                          : outcome == RowMove::NothingToMove ? 1
                          : outcome == RowMove::MixedKinds    ? 2
                          : outcome == RowMove::DifferentKind ? 3
                                                              : 4);
            if (outcome != RowMove::Moved) {
                ASSERT_EQ(row.slots, before.slots) << "a refusal changes nothing";
            }
            ASSERT_EQ(broken_rule(sim, row), "") << "a move at tick " << sim.tick();
        }
    }
    EXPECT_GT(sim.units().size(), opening + 30) << "the rig must build";
    EXPECT_GT(deployed, 0U) << "and deploy";
    EXPECT_GT(outcomes.at(0), 20) << "and move";
    EXPECT_GT(outcomes.at(2) + outcomes.at(3), 20) << "and be refused";
}

TEST(RowRoster, TheBuildingKeysAreRefilledFromTheSimAsEver) {
    std::vector<Spawn> spawns{{UnitKind::Factory, Side::Player, 60, 60},
                              {UnitKind::DeployedRecycler, Side::Player, 70, 60}};
    add(spawns, UnitKind::Tank, 1, 10);
    const sim::Sim sim = standing(spawns);
    const std::vector<UnitId> factory{sim.units().at(0).id};
    const std::vector<UnitId> recycler{sim.units().at(1).id};
    for (const bool loaded : {false, true}) {
        RowState row;
        if (loaded) {
            row.start_unkeyed(sim, Side::Player, 0);
        } else {
            row.seed_from_start(sim, Side::Player, 0);
        }
        EXPECT_EQ(row.slots.at(1).units, recycler);
        EXPECT_EQ(row.slots.at(2).units, factory);
        EXPECT_TRUE(row.slots.at(3).units.empty());
    }
}

} // namespace
} // namespace protekt::game

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "protekt/sim/fixed.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/world.hpp"

/// G133, EMERGENCY REACH: a scavenger that has tried for `kScavengeTryTicks` may take a piece from
/// `kScavengeEmergencyRadiusRaw` when the piece's own tile is one another unit holds (or no unit
/// can stand on).
///
/// THE RIGS. (1) WEDGED: a block of craters seven tiles across, a scenario pile inside it (settled
/// by `settle_litter` to the nearest standable tile, the block's rim) and a scavenger coming from
/// the west. MEASURED: it parks 1.05 tiles from the pile -- a hair outside the one-tile collect
/// radius -- in `Fetch`, no route failure, and stays so for the whole `kFetchGiveUpBeats`. That is
/// the symptom in Harri's dump. (2) HELD: the same, with an unarmed enemy constructor on the pile's
/// tile. (3) FAR: open ground, the scavenger 38 tiles out.
///
/// (A scenario cannot lay a pile on a dead tile -- the settle moves it at creation -- so "not
/// standable" is not reachable from a rig; the holder is the other half of the same clause.)
namespace {

using protekt::sim::Fixed;
using protekt::sim::ScavengeNote;
using protekt::sim::Scenario;
using protekt::sim::Scrap;
using protekt::sim::Side;
using protekt::sim::Sim;
using protekt::sim::Spawn;
using protekt::sim::Unit;
using protekt::sim::UnitKind;
using protekt::world::Terrain;

bool crater(std::uint64_t seed, int x, int y) {
    return protekt::world::sample(seed, x, y).terrain == Terrain::Crater;
}

struct Spot {
    std::uint64_t seed{0};
    int x{}; ///< the pile's block centre (where the scenario lays it)
    int y{};
    int sx{}; ///< the scavenger
    int sy{};
    int tx{}; ///< the tile the pile SETTLES on
    int ty{};
};

Fixed centre(int tile) { return Fixed::from_raw((tile * Fixed::kOne) + (Fixed::kOne / 2)); }

Scenario rig(const Spot& spot, int scavengers, bool holder) {
    Scenario s;
    s.seed = spot.seed;
    s.objectives = {};
    s.spawns.push_back(Spawn{UnitKind::Recycler, Side::Player, spot.sx, spot.sy - 8});
    for (int i = 0; i < scavengers; ++i) {
        s.spawns.push_back(Spawn{UnitKind::Scavenger, Side::Player, spot.sx, spot.sy + (3 * i)});
    }
    if (holder) {
        s.spawns.push_back(Spawn{UnitKind::Constructor, Side::Enemy, spot.tx, spot.ty});
    }
    s.scrap.push_back(Scrap{centre(spot.x), centre(spot.y)});
    return s;
}

/// A 7x7 block of craters with four open tiles west of it, found once; where its pile settles.
Spot find_wedge_uncached() {
    for (std::uint64_t seed = 1; seed < 400; ++seed) {
        for (int y = 50; y < 190; ++y) {
            for (int x = 50; x < 190; ++x) {
                bool all = true;
                for (int dy = -3; dy <= 3 && all; ++dy) {
                    for (int dx = -3; dx <= 3 && all; ++dx) {
                        all = crater(seed, x + dx, y + dy);
                    }
                }
                bool open = all;
                for (int k = 0; k < 4 && open; ++k) {
                    open = protekt::sim::tile_passable(seed, x - 4 - k, y);
                }
                if (open) {
                    Spot spot{seed, x, y, x - 7, y, 0, 0};
                    const Sim sim = Sim::create(rig(spot, 1, false));
                    spot.tx = sim.scraps().front().x.floor_int();
                    spot.ty = sim.scraps().front().y.floor_int();
                    // Keep only a block whose rig really wedges: nobody takes the pile in 40 s
                    // and the unit is still in `Fetch` on it, short of the collect radius.
                    Sim probe = Sim::create(rig(spot, 1, false));
                    for (int i = 0; i < 40 * protekt::sim::kTicksPerSecond; ++i) {
                        probe.step();
                    }
                    if (!probe.scraps().empty()
                        && probe.units().at(1).stance == protekt::sim::Stance::Fetch) {
                        return spot;
                    }
                }
            }
        }
    }
    return Spot{};
}

const Spot& wedge() {
    static const Spot spot = find_wedge_uncached();
    return spot;
}

/// 38 open tiles west of a pile on open ground.
Spot find_far() {
    constexpr std::uint64_t seed = 1;
    for (int y = 60; y < 190; ++y) {
        for (int x = 100; x < 190; ++x) {
            bool open = true;
            for (int k = -38; k <= 1 && open; ++k) {
                for (int dy = -2; dy <= 2 && open; ++dy) {
                    open = protekt::sim::tile_passable(seed, x + k, y + dy);
                }
            }
            if (open) {
                return Spot{seed, x, y, x - 38, y, x, y};
            }
        }
    }
    return Spot{};
}

struct Outcome {
    std::vector<ScavengeNote> notes;
    int took_tick{-1};
    Sim sim;
};

Outcome play(const Spot& spot, int scavengers, bool holder, int ticks) {
    Outcome out{{}, -1, Sim::create(rig(spot, scavengers, holder))};
    out.sim.scavenge_notes([&out](const ScavengeNote& note) { out.notes.push_back(note); });
    for (int i = 0; i < ticks; ++i) {
        out.sim.step();
        if (out.took_tick < 0 && out.sim.scraps().empty()) {
            out.took_tick = i;
        }
    }
    return out;
}

const ScavengeNote* first_of(const Outcome& out, ScavengeNote::Kind kind) {
    for (const ScavengeNote& note : out.notes) {
        if (note.kind == kind) {
            return &note;
        }
    }
    return nullptr;
}

constexpr int kSecond = protekt::sim::kTicksPerSecond;

} // namespace

TEST(EmergencyReach, TheWedgeRigParksAScavengerJustOutsideTheCollectRadiusAndNothingIsTaken) {
    ASSERT_NE(wedge().seed, 0U) << "no 7x7 crater block with open ground west of it";
    // Nobody holds the tile: the pile's tile is standable, so the last resort does not apply and
    // the unit waits until it gives the pile up (kFetchGiveUpBeats beats), taking nothing.
    const Outcome result = play(wedge(), 1, false, 58 * kSecond);
    EXPECT_EQ(result.took_tick, -1) << "taken, with nothing to say the clause is met";
    EXPECT_EQ(first_of(result, ScavengeNote::Kind::Took), nullptr);
    const ScavengeNote* waiting = first_of(result, ScavengeNote::Kind::Waiting);
    ASSERT_NE(waiting, nullptr) << "a unit wedged for the try period says so";
    EXPECT_TRUE(waiting->pile_standable);
    EXPECT_EQ(waiting->holder.value, 0U);
    EXPECT_GE(waiting->tenths, 10);
    EXPECT_LE(waiting->tenths, 30);
}

TEST(EmergencyReach, APileOnAHeldTileIsTakenFromBeyondOneTileAndTheTraceSaysSo) {
    ASSERT_NE(wedge().seed, 0U);
    const Outcome result = play(wedge(), 1, true, 20 * kSecond);
    ASSERT_GE(result.took_tick, 0) << "the scavenger waited at the holder for ever";
    EXPECT_GE(result.took_tick, protekt::sim::kScavengeTryTicks)
        << "the last resort is not the ordinary path: it waits the try period";
    const ScavengeNote* took = first_of(result, ScavengeNote::Kind::Took);
    ASSERT_NE(took, nullptr) << "the pile went, and nobody said how";
    EXPECT_GE(took->tenths, 10) << "taken from beyond the ordinary one-tile reach";
    EXPECT_LE(took->tenths, 30);
    EXPECT_NE(took->holder.value, 0U);
    EXPECT_EQ(result.sim.collected(Side::Player), 1U);
    const std::string line = protekt::sim::scavenge_note_line(*took);
    EXPECT_NE(line.find("emergency reach"), std::string::npos) << line;
    EXPECT_NE(line.find(std::to_string(took->tenths) + " tenths"), std::string::npos) << line;
}

TEST(EmergencyReach, ThePileIsNotTakenFromBeyondThreeTiles) {
    const Spot far = find_far();
    ASSERT_NE(far.seed, 0U);
    // The pile's tile is held (the clause is met) but the unit is 38 tiles out, past the try
    // period still on the road.
    const Outcome result = play(far, 1, true, protekt::sim::kScavengeTryTicks + 40);
    const Unit& scavenger = result.sim.units().at(1);
    const std::int64_t dx = static_cast<std::int64_t>(scavenger.x.raw) - centre(far.x).raw;
    const std::int64_t dy = static_cast<std::int64_t>(scavenger.y.raw) - centre(far.y).raw;
    ASSERT_GT((dx * dx) + (dy * dy), std::int64_t{35} * 35 * Fixed::kOne * Fixed::kOne / 100)
        << "the rig must be 3.5 tiles off";
    EXPECT_EQ(result.took_tick, -1) << "taken from out of reach";
    EXPECT_EQ(first_of(result, ScavengeNote::Kind::Took), nullptr);
}

TEST(EmergencyReach, AReachablePileUsesTheOrdinaryRuleAndSaysNothing) {
    const Spot far = find_far();
    ASSERT_NE(far.seed, 0U);
    const Outcome result = play(far, 1, false, 40 * kSecond);
    ASSERT_GE(result.took_tick, 0);
    EXPECT_EQ(first_of(result, ScavengeNote::Kind::Took), nullptr) << "no emergency";
}

TEST(EmergencyReach, TheWaitingLineIsToldOncePerCrossingAndNamesTheDistance) {
    const Spot far = find_far();
    ASSERT_NE(far.seed, 0U);
    const Outcome result = play(far, 1, true, 12 * kSecond);
    std::size_t waiting = 0;
    const ScavengeNote* seen = nullptr;
    for (const ScavengeNote& note : result.notes) {
        if (note.kind == ScavengeNote::Kind::Waiting) {
            ++waiting;
            seen = &note;
        }
    }
    ASSERT_EQ(waiting, 1U) << "once per crossing, not per beat";
    EXPECT_GT(seen->tenths, 35);
    EXPECT_FALSE(seen->in_emergency_reach);
    const std::string line = protekt::sim::scavenge_note_line(*seen);
    EXPECT_NE(line.find(std::to_string(seen->tenths) + " tenths"), std::string::npos) << line;
}

TEST(EmergencyReach, TwoScavengersDoNotBothTakeOnePiece) {
    ASSERT_NE(wedge().seed, 0U);
    const Outcome result = play(wedge(), 2, true, 25 * kSecond);
    std::size_t took = 0;
    for (const ScavengeNote& note : result.notes) {
        took += note.kind == ScavengeNote::Kind::Took ? 1U : 0U;
    }
    EXPECT_EQ(took, 1U);
    EXPECT_EQ(result.sim.collected(Side::Player), 1U);
}

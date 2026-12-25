// G144: A TURRET THAT COULD NOT DEPLOY TRIES AGAIN. Harri, 2026-12-23: "I still see only two
// turrets at mouth_north and mouth_south. There should be three." His trace: unit 23 drove at its
// post for 2,166 ticks, its route failed ONCE, and it stood idle for the 222,094 ticks that were
// left.
//
// His dump is not in the tree. The crowd rigs are three turrets sent to one point of the same map
// (seed 42), one of them at his own tile, (129,235); each left a turret standing down before.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "protekt/sim/orders.hpp"
#include "protekt/sim/route.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kBlockW = 40;
constexpr int kBlockH = 20;
constexpr int kPlantSide
    = 4; ///< a plant's footprint: four tiles square, from the tile it is asked at

constexpr int kMasons = 9; ///< the ring's eight plants, and one over the post

struct Tile {
    int x{};
    int y{};
};

[[nodiscard]] Tile open_block() {
    for (int by = 20; by < 200; by += 2) {
        for (int bx = 20; bx < 200; bx += 2) {
            bool clear = true;
            for (int dy = 0; dy < kBlockH && clear; ++dy) {
                for (int dx = 0; dx < kBlockW && clear; ++dx) {
                    clear = tile_passable(kSeed, bx + dx, by + dy);
                }
            }
            if (clear) {
                return Tile{bx, by};
            }
        }
    }
    return Tile{-1, -1};
}

struct Rig {
    Sim sim;
    std::vector<DeployNote> notes;
    Tile post;
    UnitId turret{};
    std::vector<UnitId> masons; ///< G156: one site a builder, so one mason a plant
    std::size_t placed{};

    void run(int ticks) {
        for (int t = 0; t < ticks; ++t) {
            sim.step();
        }
    }
    [[nodiscard]] const Unit& unit() const { return *sim.find(turret); }
    [[nodiscard]] std::size_t count(DeployNote::Kind kind) const {
        return static_cast<std::size_t>(std::count_if(
            notes.begin(), notes.end(), [kind](const DeployNote& n) { return n.kind == kind; }));
    }
    void deploy() { sim.enqueue(Order{turret, orders::Deploy{post.x, post.y}}); }
    void place(int x, int y) {
        const UnitId mason = masons.at(placed++);
        sim.enqueue(Order{mason, orders::Place{UnitKind::Power, x, y, false}});
        sim.enqueue(Order{mason, orders::Stop{}}); // it stays in its corner: the site is a wall
        sim.step();
    }
    void open_the_ring() {
        for (const Unit& u : sim.units()) {
            if (u.alive && u.kind == UnitKind::Power) {
                sim.enqueue(Order{u.id, orders::CancelSite{}});
            }
        }
    }
};

/// What the sites stand round, all the way: nothing, the turret, or its post. Either way there is
/// no route until they are cancelled. Round the TURRET is the cheap one (its own search is sixteen
/// tiles); round the post, the first plan searches the whole map to say so.
enum class Walled : std::uint8_t { Nothing, Turret, Post };

[[nodiscard]] std::unique_ptr<Rig> make_rig(Walled walled) {
    const Tile b = open_block();
    const Tile hole{b.x + 10, b.y + 8}; // where the ring's middle plant would be asked
    const Tile inside{hole.x + 2, hole.y + 2};
    const Tile outside{b.x + 28, b.y + 9};
    const Tile from = walled == Walled::Turret ? inside : outside;
    Scenario scenario{kSeed, {{UnitKind::Turret, Side::Player, from.x, from.y}}};
    for (int i = 0; i < kMasons; ++i) {
        scenario.spawns.push_back(
            {UnitKind::Constructor, Side::Player, b.x + 38 - i, b.y + kBlockH - 1});
    }
    scenario.start_ore = 1000;
    scenario.store_capacity = 1000;
    auto rig = std::make_unique<Rig>();
    rig->sim = Sim::create(scenario);
    rig->post = walled == Walled::Turret ? outside : inside;
    rig->turret = rig->sim.units().at(0).id;
    for (std::size_t i = 1; i <= std::size_t{kMasons}; ++i) {
        rig->masons.push_back(rig->sim.units().at(i).id);
    }
    Rig* raw = rig.get();
    raw->sim.deploy_notes([raw](const DeployNote& n) { raw->notes.push_back(n); });
    for (int dy = -kPlantSide; walled != Walled::Nothing && dy <= kPlantSide; dy += kPlantSide) {
        for (int dx = -kPlantSide; dx <= kPlantSide; dx += kPlantSide) {
            if (dx != 0 || dy != 0) {
                raw->place(hole.x + dx, hole.y + dy);
            }
        }
    }
    return rig;
}

[[nodiscard]] std::string tile_text(Tile t) {
    return "(" + std::to_string(t.x) + "," + std::to_string(t.y) + ")";
}

} // namespace

TEST(DeployRetry, ATurretWhoseFirstRouteFailsPlansAgainAndDeploysOnTheRetry) {
    auto rig = make_rig(Walled::Turret);
    rig->deploy();
    rig->run(5);
    ASSERT_EQ(rig->unit().route.failure, RouteFailure::NoRoute) << "the rig: the first plan fails";
    EXPECT_EQ(rig->unit().stance, Stance::Deploy) << "a failed route does not end a deploy order";
    rig->open_the_ring();
    rig->run(3000);
    EXPECT_EQ(rig->unit().kind, UnitKind::DeployedTurret);
    EXPECT_LE(std::abs(rig->unit().x.floor_int() - rig->post.x), 1); // it stops within a tile
    EXPECT_LE(std::abs(rig->unit().y.floor_int() - rig->post.y), 1);
    EXPECT_EQ(rig->count(DeployNote::Kind::Retry), 1U) << "one retry was enough";
}

TEST(DeployRetry, TheTraceNamesEachReplan) {
    auto rig = make_rig(Walled::Turret);
    rig->deploy();
    rig->run((kDeployRetryTicks * 3) + 10);
    ASSERT_EQ(rig->notes.size(), 3U) << "one line per plan made again, and no other line";
    for (std::size_t i = 0; i < 3; ++i) {
        const DeployNote& note = rig->notes.at(i);
        EXPECT_EQ(note.kind, DeployNote::Kind::Retry);
        EXPECT_EQ(note.why, RouteFailure::NoRoute);
        const std::string line = deploy_note_line(note);
        EXPECT_NE(line.find("deploy retry " + std::to_string(i + 1) + " of "
                            + std::to_string(kDeployRetries) + ": unit "
                            + std::to_string(rig->turret.value)),
                  std::string::npos)
            << line;
        EXPECT_NE(line.find(tile_text(rig->post)), std::string::npos) << line;
        EXPECT_NE(line.find("no_route"), std::string::npos) << line;
        if (i > 0) {
            EXPECT_GE(note.tick - rig->notes.at(i - 1).tick, kDeployRetryTicks) << "the patience";
        }
    }
}

TEST(DeployRetry, APostBuiltOverEndsTheOrderWithTheReasonOnce) {
    auto rig = make_rig(Walled::Nothing);
    rig->deploy();
    rig->run(30);
    rig->place(rig->post.x - 1, rig->post.y - 1); // a plant, over the post
    rig->run(1500);
    EXPECT_EQ(rig->unit().stance, Stance::Idle);
    ASSERT_EQ(rig->notes.size(), 1U) << "written once, not once a tick";
    EXPECT_EQ(rig->notes.front().kind, DeployNote::Kind::GroundGone);
    EXPECT_NE(rig->notes.front().blocker.value, 0U);
    const std::string line = deploy_note_line(rig->notes.front());
    EXPECT_NE(line.find("deploy refused: "), std::string::npos) << line;
    EXPECT_NE(line.find(tile_text(rig->post)), std::string::npos) << line;
    EXPECT_NE(line.find("built over by unit "), std::string::npos) << line;
    EXPECT_NE(line.find("the order ends"), std::string::npos) << line;
}

// A post built over WHILE the turret waits ends the wait: it does not sit the patience out.
TEST(DeployRetry, APostBuiltOverDuringTheWaitEndsTheOrderToo) {
    auto rig = make_rig(Walled::Turret);
    rig->deploy();
    rig->run(50);
    ASSERT_EQ(rig->unit().stance, Stance::Deploy);
    rig->place(rig->post.x - 1, rig->post.y - 1);
    rig->run(5);
    EXPECT_EQ(rig->unit().stance, Stance::Idle);
    ASSERT_EQ(rig->notes.size(), 1U);
    EXPECT_EQ(rig->notes.front().kind, DeployNote::Kind::GroundGone);
}

// ...and a post that is sealed off costs ONE search of the whole map (about a second), not one a
// retry: `sealed_off` answers for the rest.
TEST(DeployRetry, ItDoesNotRetryForEverNorSearchTheMapEachTime) {
    auto rig = make_rig(Walled::Post);
    rig->deploy();
    rig->run(5);
    const std::uint32_t plans = rig->sim.route_plans();
    rig->run((kDeployRetryTicks + 2) * (kDeployRetries + 2));
    EXPECT_EQ(rig->unit().stance, Stance::Idle);
    EXPECT_EQ(rig->count(DeployNote::Kind::Retry), std::size_t{kDeployRetries});
    ASSERT_EQ(rig->count(DeployNote::Kind::GaveUp), 1U);
    ASSERT_EQ(rig->notes.size(), std::size_t{kDeployRetries} + 1U);
    EXPECT_EQ(rig->sim.route_plans(), plans);
    const std::string line = deploy_note_line(rig->notes.back());
    EXPECT_NE(line.find("deploy refused: "), std::string::npos) << line;
    EXPECT_NE(line.find("no_route"), std::string::npos) << line;
    EXPECT_NE(line.find("the order ends"), std::string::npos) << line;
}

TEST(DeployRetry, RealProgressGivesTheRetriesBackAndPacingDoesNot) {
    constexpr std::int64_t kTile = Fixed::kOne;
    DeployPatience patience{};
    deploy_progress(patience, 10 * kTile);
    patience.retries = 5;
    deploy_progress(patience, 14 * kTile); // away
    deploy_progress(patience, 10 * kTile); // and back
    deploy_progress(patience, (9 * kTile) + 1);
    EXPECT_EQ(patience.retries, 5) << "to and fro is not nearer";
    deploy_progress(patience, 9 * kTile);
    EXPECT_EQ(patience.retries, 0) << "a whole tile nearer than ever";
}

TEST(DeployRetry, TheCounterResetsInTheBattleOnceTheTurretGetsNearer) {
    auto rig = make_rig(Walled::Turret);
    rig->deploy();
    rig->run((kDeployRetryTicks * 2) + 10);
    ASSERT_EQ(rig->unit().patience.retries, 3) << "two plans made again, the third one waited for";
    rig->open_the_ring();
    rig->run(kDeployRetryTicks + 150);
    ASSERT_EQ(rig->unit().kind, UnitKind::Turret) << "still on its way";
    EXPECT_EQ(rig->unit().patience.retries, 0);
}

TEST(DeployRetry, ANewOrderStartsThePatienceAfresh) {
    auto rig = make_rig(Walled::Turret);
    rig->deploy();
    rig->run((kDeployRetryTicks * 2) + 10);
    ASSERT_GT(rig->unit().patience.retries, 0);
    rig->sim.enqueue(Order{rig->turret, orders::MoveTo{rig->unit().x, rig->unit().y}});
    rig->run(2);
    // G145: a move to the spot it stands on is over at once (it used to stay a MoveTo for ever).
    EXPECT_EQ(rig->unit().stance, Stance::Idle);
    EXPECT_EQ(rig->unit().patience.retries, 0);
    EXPECT_EQ(rig->unit().patience.wait, 0);
}

// HIS ACCEPTANCE: three turrets sent to a point end up three deployed turrets, on three tiles.
TEST(DeployRetry, EveryTurretOfAGroupOfThreeIsDeployedGivenTime) {
    struct Group {
        Tile post;
        std::array<Tile, 3> from;
    };
    const std::vector<Group> groups{
        // His mouth_north, from three sides. The first group left one standing on a taken tile; in
        // the second a drive ended `no_route` 11 tiles short, in the third `no_progress`.
        {{129, 235}, {{{116, 225}, {118, 221}, {115, 223}}}},
        {{129, 235}, {{{142, 242}, {140, 240}, {146, 240}}}},
        {{129, 235}, {{{112, 246}, {118, 247}, {113, 249}}}},
        {{105, 79}, {{{101, 65}, {100, 65}, {98, 69}}}},
        {{226, 167}, {{{214, 178}, {213, 182}, {214, 181}}}},
        {{40, 226}, {{{48, 213}, {49, 212}, {47, 216}}}},
    };
    std::ptrdiff_t retried = 0;
    for (const Group& group : groups) {
        SCOPED_TRACE(tile_text(group.post));
        Scenario scenario{};
        scenario.seed = kSeed;
        for (const Tile& at : group.from) {
            scenario.spawns.push_back({UnitKind::Turret, Side::Player, at.x, at.y});
        }
        Sim sim = Sim::create(scenario);
        std::vector<DeployNote> notes;
        sim.deploy_notes([&notes](const DeployNote& n) { notes.push_back(n); });
        for (std::size_t i = 0; i < 3; ++i) {
            sim.enqueue(Order{sim.units().at(i).id, orders::Deploy{group.post.x, group.post.y}});
        }
        for (int t = 0; t < 6000; ++t) {
            sim.step();
        }
        std::set<std::pair<int, int>> tiles;
        for (const Unit& u : sim.units()) {
            EXPECT_EQ(u.kind, UnitKind::DeployedTurret) << "unit " << u.id.value;
            tiles.emplace(u.x.floor_int(), u.y.floor_int());
        }
        EXPECT_EQ(tiles.size(), 3U);
        retried += std::count_if(notes.begin(), notes.end(), [](const DeployNote& n) {
            return n.kind == DeployNote::Kind::Retry;
        });
        for (const DeployNote& note : notes) {
            EXPECT_NE(note.kind, DeployNote::Kind::NoRoom)
                << "forty-odd tiles round it are free: " << deploy_note_line(note);
        }
    }
    EXPECT_GT(retried, 0) << "no drive failed here: these groups no longer test the retry";
}

} // namespace protekt::sim

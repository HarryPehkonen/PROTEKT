// G114: A BUILDER BUILDS ONE SITE AT A TIME, and a cancelled site gives its scrap back.
//
// Harri: "A builder builds one site at a time. If I have two builders, one is building something,
// and another builder walks by, there is no difference when compared to having just the one builder
// build." And: "If a build is cancelled, ALL of the scrap is refunded, except if it exceeds my
// storage, that extra scrap is lost. For example, if I have room for 40 units and I hold 20, and I
// get a refund of 60, I only get 20 of it so I possess 40, which is my maximum at the time -- I
// lose the 40."
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string_view>
#include <vector>

#include "protekt/app/player_view.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

namespace protekt {
namespace {

using sim::Fixed;
using sim::Side;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr int kBlockW = 16;
constexpr int kBlockH = 14;
const std::uint16_t kPowerTicks = sim::spec_of(UnitKind::Power).build_ticks;
const std::uint16_t kPowerCost = sim::spec_of(UnitKind::Power).cost();

struct Block {
    int x{};
    int y{};
};

[[nodiscard]] Block open_block() {
    for (int by = 20; by < 200; by += 2) {
        for (int bx = 20; bx < 200; bx += 2) {
            bool clear = true;
            for (int dy = 0; dy < kBlockH && clear; ++dy) {
                for (int dx = 0; dx < kBlockW && clear; ++dx) {
                    clear = sim::tile_passable(kSeed, bx + dx, by + dy);
                }
            }
            if (clear) {
                return Block{bx, by};
            }
        }
    }
    return Block{-1, -1};
}

/// TWO POWER SITES, ONE TILE APART: A on x 5..8, B on x 10..13 (a Power is 4x4), the gap column
/// x = 9 between them. A unit standing in the gap is within one tile of BOTH.
constexpr int kAx = 5;
constexpr int kBx = 10;
constexpr int kRow = 5;
constexpr int kGapX = 9;

struct Yard {
    sim::Sim sim;
    Block block;
    std::vector<sim::UnitId> builders;
    sim::UnitId mason; ///< `make_shared_yard` only
};

[[nodiscard]] Yard make_yard(int builders, std::uint16_t ore = 100, std::uint16_t cap = 400,
                             bool recycler = false, bool scavenger = false) {
    Yard y{};
    y.block = open_block();
    sim::Scenario scenario{kSeed, {}};
    for (int i = 0; i < builders; ++i) {
        scenario.spawns.push_back(
            sim::Spawn{UnitKind::Constructor, Side::Player, y.block.x + kGapX, y.block.y + 6 + i});
    }
    if (recycler) {
        scenario.spawns.push_back(
            sim::Spawn{UnitKind::Recycler, Side::Player, y.block.x + 1, y.block.y + 12});
    }
    if (scavenger) {
        scenario.pools.push_back(sim::Pool{y.block.x + 1, y.block.y + 1});
        scenario.spawns.push_back(
            sim::Spawn{UnitKind::Scavenger, Side::Player, y.block.x + 1, y.block.y + 1});
    }
    scenario.spawns.push_back(sim::Spawn{UnitKind::Factory, Side::Enemy, 220, 220});
    scenario.store_capacity = cap;
    scenario.start_ore = ore;
    y.sim = sim::Sim::create(scenario);
    for (int i = 0; i < builders; ++i) {
        y.builders.push_back(y.sim.units().at(static_cast<std::size_t>(i)).id);
    }
    return y;
}

[[nodiscard]] sim::Order place_at(sim::UnitId who, const Block& b, int x) {
    return sim::Order{who, sim::orders::Place{UnitKind::Power, b.x + x, b.y + kRow, false}};
}

/// A yard for TWO sites. A Constructor starts one site of its own (G156), and none while it is in
/// reach of somebody else's, so the other site is raised by a second Constructor, the mason, which
/// stays far from both. The builder starts `dx`, `dy` tiles into the block.
[[nodiscard]] Yard make_shared_yard(int dx, int dy) {
    Yard y{};
    y.block = open_block();
    sim::Scenario scenario{kSeed,
                           {{UnitKind::Constructor, Side::Player, y.block.x + dx, y.block.y + dy},
                            {UnitKind::Constructor, Side::Player, y.block.x + 1, y.block.y + 13},
                            {UnitKind::Factory, Side::Enemy, 220, 220}}};
    scenario.store_capacity = 400;
    scenario.start_ore = 100;
    y.sim = sim::Sim::create(scenario);
    y.builders.push_back(y.sim.units().at(0).id);
    y.mason = y.sim.units().at(1).id;
    return y;
}

void mason_places(Yard& y, int x) {
    y.sim.enqueue(place_at(y.mason, y.block, x));
    y.sim.enqueue(sim::Order{y.mason, sim::orders::Stop{}});
}

/// Whether `unit` is within the build reach of the 4x4 whose north-west tile is `x` of the row.
[[nodiscard]] bool reaches(const sim::Unit& unit, const Block& b, int x) {
    const auto off = [](Fixed at, int low) {
        const double p = static_cast<double>(at.raw) / Fixed::kOne;
        return p - std::clamp(p, static_cast<double>(low), static_cast<double>(low + 4));
    };
    return std::hypot(off(unit.x, b.x + x), off(unit.y, b.y + kRow)) <= sim::kBuildReachTiles;
}

[[nodiscard]] std::vector<const sim::Unit*> sites(const sim::Sim& s) {
    std::vector<const sim::Unit*> out;
    for (const sim::Unit& u : s.units()) {
        if (u.alive && u.kind == UnitKind::Power && sim::under_construction(u)) {
            out.push_back(&u);
        }
    }
    return out;
}

[[nodiscard]] int progress(const sim::Unit& site) { return kPowerTicks - site.build_left; }

void run(sim::Sim& s, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        s.step();
    }
}

} // namespace

// ------------------------------------------------------------------------- one builder, one site

TEST(OneSite, ABuilderSentToTheSecondSiteRaisesOnlyThatOneWithBothInReach) {
    Yard y = make_shared_yard(6, 11); // south of A: it drives past A's corner to reach B
    mason_places(y, kAx);
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kBx)); // its own: it is SENT there
    run(y.sim, 150);
    const auto s = sites(y.sim);
    ASSERT_EQ(s.size(), 2U);
    ASSERT_TRUE(reaches(*y.sim.find(y.builders.at(0)), y.block, kAx)) << "the rig: A in reach";
    ASSERT_TRUE(reaches(*y.sim.find(y.builders.at(0)), y.block, kBx)) << "the rig: B in reach";
    EXPECT_EQ(progress(*s.at(0)), 0) << "site A was in reach but is not the one it was sent to";
    EXPECT_GT(progress(*s.at(1)), 80) << "site B is the one it works";
}

TEST(OneSite, ABuilderSentToTheFirstSiteRaisesOnlyThatOne) {
    Yard y = make_shared_yard(12, 3);                        // north of B: past its corner to A
    mason_places(y, kBx);                                    // placed first: the lower id
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kAx)); // placed last: where it is sent
    run(y.sim, 150);
    const auto s = sites(y.sim);
    ASSERT_EQ(s.size(), 2U);
    ASSERT_TRUE(reaches(*y.sim.find(y.builders.at(0)), y.block, kAx)) << "the rig: A in reach";
    ASSERT_TRUE(reaches(*y.sim.find(y.builders.at(0)), y.block, kBx)) << "the rig: B in reach";
    EXPECT_EQ(progress(*s.at(0)), 0) << "the other site, in reach, waits";
    EXPECT_GT(progress(*s.at(1)), 80);
}

TEST(OneSite, AnIdleBuilderBetweenTwoSitesHelpsOnlyTheNearerOne) {
    Yard y = make_shared_yard(kGapX, 6);
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kBx));
    y.sim.enqueue(sim::Order{y.builders.at(0), sim::orders::Stop{}}); // no errand: just standing
    mason_places(y, kAx); // the nearer one has the higher id: nearness decides, not the table
    run(y.sim, 100);
    const auto s = sites(y.sim);
    ASSERT_EQ(s.size(), 2U);
    // The gap column touches A's east edge (distance 0) and is one tile off B's west edge.
    EXPECT_GT(progress(*s.at(1)), 80) << "the nearer site";
    EXPECT_EQ(progress(*s.at(0)), 0) << "the other waits for a builder of its own";
}

// ------------------------------------------------------------------------------ no stacking

TEST(OneSite, TwoBuildersOnOneSiteAreNoFasterThanOne) {
    Yard one = make_yard(1);
    Yard two = make_yard(2);
    one.sim.enqueue(place_at(one.builders.at(0), one.block, kAx));
    two.sim.enqueue(place_at(two.builders.at(0), two.block, kAx));
    run(one.sim, 200);
    run(two.sim, 200);
    ASSERT_EQ(sites(one.sim).size(), 1U);
    ASSERT_EQ(sites(two.sim).size(), 1U);
    EXPECT_GT(progress(*sites(one.sim).at(0)), 150);
    EXPECT_EQ(progress(*sites(two.sim).at(0)), progress(*sites(one.sim).at(0)))
        << "stacking is deliberately off";
}

// -------------------------------------------------------------------------- the refund's number

TEST(OneSite, HarrisExampleRoomForFortyHoldingTwentyRefundOfSixtyLeavesFortyAndLosesForty) {
    const std::uint16_t after = sim::store_credit(20, 60, 40);
    EXPECT_EQ(after, 40U) << "he possesses his maximum";
    EXPECT_EQ(20 + 60 - after, 40) << "the forty that did not fit is lost";
    EXPECT_EQ(sim::store_credit(10, 30, 40), 40U) << "it fits exactly: nothing lost";
    EXPECT_EQ(sim::store_credit(0, 30, 40), 30U) << "it fits with room to spare";
    EXPECT_EQ(sim::store_credit(50, 30, 40), 50U) << "a bank over capacity is not raised";
}

// ----------------------------------------------------------------------------- cancelling a site

TEST(OneSite, CancellingAFreshSiteReturnsTheWholeCostAndFreesTheFootprint) {
    Yard y = make_yard(1, 100, 400);
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kAx));
    y.sim.step();
    ASSERT_EQ(y.sim.ore(Side::Player), 100U - kPowerCost);
    ASSERT_TRUE(sim::building_blocks(y.sim.units(), y.block.x + kAx, y.block.y + kRow));
    const sim::UnitId site = sites(y.sim).at(0)->id;
    y.sim.enqueue(sim::Order{site, sim::orders::CancelSite{}});
    y.sim.step();
    EXPECT_EQ(y.sim.ore(Side::Player), 100U) << "ALL of it comes back";
    EXPECT_FALSE(y.sim.find(site)->alive);
    EXPECT_TRUE(sites(y.sim).empty());
    EXPECT_FALSE(sim::building_blocks(y.sim.units(), y.block.x + kAx, y.block.y + kRow))
        << "the footprint is free";
    // and free to build on again
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kAx));
    y.sim.step();
    EXPECT_EQ(sites(y.sim).size(), 1U);
}

TEST(OneSite, CancellingAHalfBuiltSiteReturnsTheWholeCostNotWhatIsLeft) {
    Yard y = make_yard(1, 100, 400);
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kAx));
    run(y.sim, 300);
    const sim::Unit* site = sites(y.sim).at(0);
    ASSERT_GT(progress(*site), 200);
    ASSERT_LT(progress(*site), kPowerTicks);
    const sim::UnitId id = site->id;
    y.sim.enqueue(sim::Order{id, sim::orders::CancelSite{}});
    y.sim.step();
    EXPECT_EQ(y.sim.ore(Side::Player), 100U);
}

TEST(OneSite, ARefundThatExceedsTheStoreIsClampedAndTheRestIsLost) {
    // The store holds 40 (the default). 40 scrap, a Power paid for: 10 left. The recycler's
    // trickle brings the bank up while the site waits (the builder is sent away), and the cancel
    // then refunds the whole cost into a store with room for less.
    Yard y = make_yard(1, 40, 40, /*recycler=*/true);
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kAx));
    y.sim.enqueue(sim::Order{y.builders.at(0), sim::orders::MoveTo{Fixed::from_int(y.block.x),
                                                                   Fixed::from_int(y.block.y)}});
    y.sim.step();
    ASSERT_EQ(sites(y.sim).size(), 1U) << "ore " << y.sim.ore(Side::Player);
    int guard = 0;
    while (y.sim.ore(Side::Player) < 25U && guard++ < 20000) {
        y.sim.step();
    }
    ASSERT_GE(y.sim.ore(Side::Player), 25U);
    ASSERT_GT(sites(y.sim).at(0)->build_left, kPowerTicks / 2) << "it is still a site, unbuilt";
    const unsigned held = y.sim.ore(Side::Player);
    ASSERT_GT(held + kPowerCost, 40U) << "the refund must not fit";
    y.sim.enqueue(sim::Order{sites(y.sim).at(0)->id, sim::orders::CancelSite{}});
    y.sim.step();
    EXPECT_EQ(y.sim.ore(Side::Player), 40U)
        << "held " << held << " + " << kPowerCost << " refund, capped at the store";
}

TEST(OneSite, TheCapacityThatCountsIsTheOneAtTheTickOfTheCancel) {
    // Placed with a store of 40; a scavenger deploys afterwards and the store becomes 60. The
    // refund is judged against 60: with 40 it would have been cut short.
    Yard y = make_yard(1, 40, 40, /*recycler=*/false, /*scavenger=*/true);
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kAx));
    y.sim.enqueue(sim::Order{y.builders.at(0), sim::orders::MoveTo{Fixed::from_int(y.block.x),
                                                                   Fixed::from_int(y.block.y)}});
    int guard = 0;
    while (y.sim.capacity(Side::Player) < 60U && guard++ < 3000) {
        y.sim.step();
    }
    ASSERT_EQ(y.sim.capacity(Side::Player), 60U) << "the scavenger deployed";
    guard = 0;
    while (y.sim.ore(Side::Player) < 40U && guard++ < 6000) {
        y.sim.step();
    }
    ASSERT_GE(y.sim.ore(Side::Player), 40U);
    y.sim.enqueue(sim::Order{sites(y.sim).at(0)->id, sim::orders::CancelSite{}});
    y.sim.step();
    EXPECT_EQ(y.sim.ore(Side::Player), 60U) << "40 + 30 refund, capped at the store AS IT IS NOW";
}

TEST(OneSite, AFinishedBuildingCannotBeCancelledAndStillRecyclesForHalf) {
    Yard y = make_yard(1, 100, 400);
    y.sim.enqueue(place_at(y.builders.at(0), y.block, kAx));
    run(y.sim, kPowerTicks + 200);
    const sim::Unit* power = nullptr;
    for (const sim::Unit& u : y.sim.units()) {
        if (u.alive && u.kind == UnitKind::Power) {
            power = &u;
        }
    }
    ASSERT_NE(power, nullptr);
    ASSERT_FALSE(sim::under_construction(*power));
    const unsigned bank = y.sim.ore(Side::Player);
    const sim::UnitId id = power->id;
    y.sim.enqueue(sim::Order{id, sim::orders::CancelSite{}});
    y.sim.step();
    EXPECT_TRUE(y.sim.find(id)->alive) << "a finished building is not a site";
    EXPECT_EQ(y.sim.ore(Side::Player), bank);
    // The recycle rule is untouched: half the cost, as it was.
    EXPECT_EQ(sim::recycle_refund(UnitKind::Power),
              std::max<int>(kPowerCost / sim::kRecycleRefundDivisor, sim::kRecycleOre));
}

// ------------------------------------------------------------------------------ the key

namespace {

[[nodiscard]] input::InputFrame key_frame(std::int32_t scancode) {
    input::InputFrame frame{};
    frame.keys.push_back(input::KeyEvent{scancode, true, false});
    return frame;
}

} // namespace

TEST(OneSite, ASelectedSiteOffersCancelSiteOnKeyOneAndNotRecycle) {
    // A Power site 40 m ahead of the camera, a tank to drive, a Constructor held far away.
    sim::Scenario scenario{kSeed,
                           {{UnitKind::Tank, Side::Player, 36, 44},
                            {UnitKind::Constructor, Side::Player, 36, 58},
                            {UnitKind::Factory, Side::Enemy, 150, 150}}};
    scenario.start_ore = 40;
    sim::Sim sim = sim::Sim::create(scenario);
    sim.enqueue(
        sim::Order{sim.units().at(1).id, sim::orders::Place{UnitKind::Power, 38, 58, false}});
    sim.enqueue(sim::Order{sim.units().at(1).id, sim::orders::Stop{}});
    sim.step();
    ASSERT_EQ(sites(sim).size(), 1U);
    const sim::UnitId site = sites(sim).at(0)->id;

    game::SceneOptions options;
    options.seed = kSeed;
    options.extent = game::Extent{1280, 720};
    const sim::Unit* s = sim.find(site);
    options.camera
        = game::Camera{80.0F, game::ground_metres(kSeed, s->x, s->y) + 0.9F, 80.0F, 0.0F, 0.0F};
    options.aim = game::Aim{640.0F, 360.0F};
    game::RowState row;
    row.update(sim, Side::Player, 0);
    options.row = &row;

    game::Interaction player{sim.units().at(0).id};
    player.handle(key_frame(input::kKeySpace), sim, options);
    ASSERT_EQ(player.selection().size(), 1U) << "SPACE over the site selects it";
    ASSERT_EQ(player.selection().units().front(), site);

    game::MenuInput in;
    in.subject = game::menu_subject_of(sim, player.selection().units());
    ASSERT_EQ(in.subject, game::MenuSubject::Site);
    bool cancel = false;
    for (const game::MenuRow& r : game::menu_rows(in)) {
        EXPECT_NE(r.verb, game::kVerbRecycle) << "a site is not a finished unit";
        if (r.verb == game::kVerbCancelSite) {
            cancel = true;
            EXPECT_EQ(r.key, "1");
        }
    }
    EXPECT_TRUE(cancel) << "the HUD names the row";

    player.handle(key_frame(input::kKey1), sim, options);
    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, site);
    EXPECT_EQ(orders.front().kind(), sim::OrderKind::CancelSite);
    sim.enqueue(orders.front());
    sim.step();
    EXPECT_FALSE(sim.find(site)->alive);
    EXPECT_TRUE(player.selection().empty()) << "a completed command closes the menu";
}

// ------------------------------------------------- G184: the SELECTION offers it, never the
// crosshair (G141 offered it from the crosshair, and he cancelled two builds by accident)

namespace {

/// A world with one Power SITE (or, `finished`, one standing Power) 40 m ahead of the camera, and
/// the camera aimed at it. `enemy_site` puts an ENEMY Constructor's site there instead; `kind` is
/// the building; `base` gives him a deployed recycler, out of the picture, for `1` to bring up.
struct MarkRig {
    sim::Sim sim;
    game::SceneOptions options;
    game::RowState row;
    sim::UnitId subject; // the site (or the finished building) under the mark
};

[[nodiscard]] std::unique_ptr<MarkRig> mark_rig(bool finished, bool enemy_site = false,
                                                UnitKind kind = UnitKind::Power,
                                                bool base = false) {
    auto r = std::make_unique<MarkRig>();
    const Side owner = enemy_site ? Side::Enemy : Side::Player;
    sim::Scenario scenario{kSeed,
                           {{UnitKind::Tank, Side::Player, 36, 44},
                            {UnitKind::Constructor, owner, 36, 58},
                            {UnitKind::Factory, Side::Enemy, 150, 150}}};
    if (base) {
        scenario.spawns.push_back(sim::Spawn{UnitKind::DeployedRecycler, Side::Player, 36, 90});
    }
    if (kind == UnitKind::Factory) { // it draws a unit of power
        scenario.spawns.push_back(sim::Spawn{UnitKind::Power, Side::Player, 60, 90});
    }
    if (finished) {
        scenario.spawns.push_back(sim::Spawn{kind, Side::Player, 38, 58});
    }
    scenario.start_ore = 40;
    scenario.start_ore_enemy = 40; // an enemy Constructor can pay for its own site
    if (kind == UnitKind::Factory) {
        scenario.store_capacity = 100; // it costs more than the plain store holds
        scenario.start_ore = 100;
    }
    r->sim = sim::Sim::create(scenario);
    if (!finished) {
        r->sim.enqueue(
            sim::Order{r->sim.units().at(1).id, sim::orders::Place{kind, 38, 58, false}});
        r->sim.enqueue(sim::Order{r->sim.units().at(1).id, sim::orders::Stop{}});
        r->sim.step();
    }
    for (const sim::Unit& u : r->sim.units()) {
        if (u.alive && u.kind == kind && u.side == owner) {
            r->subject = u.id;
        }
    }
    EXPECT_TRUE(r->subject.valid()) << "the rig raised no building";
    const sim::Unit* s = r->sim.find(r->subject);
    if (s == nullptr) {
        return r;
    }
    r->options.seed = kSeed;
    r->options.extent = game::Extent{1280, 720};
    r->options.camera
        = game::Camera{80.0F, game::ground_metres(kSeed, s->x, s->y) + 0.9F, 80.0F, 0.0F, 0.0F};
    r->options.aim = game::Aim{640.0F, 360.0F};
    r->row.update(r->sim, Side::Player, 0);
    r->options.row = &r->row;
    return r;
}

[[nodiscard]] int cancel_rows(const MarkRig& r, const game::Session& session) {
    int n = 0;
    for (const game::MenuRow& row : app::menu_for(r.sim, session, r.options, false)) {
        if (row.verb == game::kVerbCancelSite) {
            EXPECT_EQ(row.key, "1");
            EXPECT_TRUE(row.enabled);
            ++n;
        }
    }
    return n;
}

[[nodiscard]] std::vector<sim::Order> press(game::Session& session, MarkRig& r,
                                            std::int32_t scancode) {
    std::vector<sim::Order> all;
    session.frame(key_frame(scancode), r.sim, r.options, all);
    // The session also posts the driven hull's own per-frame orders; the menu's are the cancels.
    std::vector<sim::Order> out;
    std::copy_if(all.begin(), all.end(), std::back_inserter(out),
                 [](const sim::Order& o) { return o.kind() == sim::OrderKind::CancelSite; });
    return out;
}

/// Any key, and EVERY order it made.
[[nodiscard]] std::vector<sim::Order> handle(game::Interaction& player, const MarkRig& r,
                                             std::int32_t scancode) {
    player.handle(key_frame(scancode), r.sim, r.options);
    return player.take_orders();
}

[[nodiscard]] std::vector<game::MenuRow> rows_of(const MarkRig& r,
                                                 const game::Interaction& player) {
    game::MenuInput in;
    in.subject = game::menu_subject_of(r.sim, player.selection().units());
    in.ore = 999;
    return game::menu_rows(in);
}

constexpr std::string_view kCancelledNotice
    = "site cancelled: its scrap is back, as far as the store holds it.";

} // namespace

TEST(OneSite, WithNothingSelectedOneOverHisSiteBringsUpTheRecyclerAndTheSiteStands) {
    // HIS ACCIDENT, twice: he goes to build with the recycler, the mark rests on a site, `1`.
    auto r = mark_rig(false, false, UnitKind::Power, /*base=*/true);
    ASSERT_TRUE(sim::under_construction(*r->sim.find(r->subject)));
    game::Session session{r->sim.units().at(0).id};
    ASSERT_TRUE(session.selection().empty());

    const std::vector<sim::Order> orders = press(session, *r, input::kKey1);
    EXPECT_TRUE(orders.empty()) << "`1` is the building key, whatever the mark is on";
    EXPECT_NE(session.message(), kCancelledNotice);
    ASSERT_EQ(session.selection().size(), 1U);
    EXPECT_EQ(r->sim.find(session.selection().units().front())->kind, UnitKind::DeployedRecycler);
    EXPECT_EQ(game::menu_subject_of(r->sim, session.selection().units()),
              game::MenuSubject::Deployment)
        << "the build list is up";

    // ... and the second `1`, a building's row, is still no cancel with the mark still on the site.
    for (const sim::Order& o : press(session, *r, input::kKey1)) {
        r->sim.enqueue(o);
    }
    r->sim.step();
    EXPECT_TRUE(r->sim.find(r->subject)->alive);
}

TEST(OneSite, WithNothingSelectedASiteUnderTheMarkDrawsNoMenu) {
    auto r = mark_rig(false);
    const game::Session session{r->sim.units().at(0).id};
    EXPECT_TRUE(app::menu_for(r->sim, session, r->options, false).empty())
        << "nothing selected, nothing offered";
    r->options.aim.reset(); // the frame with no mark at all: the same, no rows
    EXPECT_TRUE(app::menu_for(r->sim, session, r->options, false).empty());
}

TEST(OneSite, SpaceSelectsASiteAndOnlyThenDoesOneCancelIt) {
    auto r = mark_rig(false, false, UnitKind::Power, /*base=*/true);
    game::Session session{r->sim.units().at(0).id};
    EXPECT_TRUE(press(session, *r, input::kKeySpace).empty()) << "selecting cancels nothing";
    EXPECT_NE(session.message(), kCancelledNotice);
    ASSERT_EQ(session.selection().size(), 1U);
    ASSERT_EQ(session.selection().units().front(), r->subject);
    EXPECT_EQ(cancel_rows(*r, session), 1);

    const unsigned bank = r->sim.ore(Side::Player);
    const std::vector<sim::Order> orders = press(session, *r, input::kKey1);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, r->subject);
    EXPECT_EQ(session.message(), kCancelledNotice);
    EXPECT_TRUE(session.selection().empty()) << "a completed command closes the menu";
    r->sim.enqueue(orders.front());
    r->sim.step();
    EXPECT_FALSE(r->sim.find(r->subject)->alive);
    EXPECT_EQ(r->sim.ore(Side::Player), bank + kPowerCost) << "the existing refund";
    EXPECT_FALSE(sim::building_blocks(r->sim.units(), 38, 58)) << "the ground is free again";
}

TEST(OneSite, ALeftClickOnASiteIsTheTriggerAndSelectsNothingAsOnAnyUnitOfHis) {
    // The left button FIRES (README, "How to play"); SPACE is the selector, for every kind.
    for (const bool finished : {false, true}) {
        auto r = mark_rig(finished);
        game::Interaction player{r->sim.units().at(0).id};
        input::InputFrame frame{};
        frame.clicks.push_back(input::Click{640, 360, input::MouseButton::Left, true});
        player.handle(frame, r->sim, r->options);
        const std::vector<sim::Order> orders = player.take_orders();
        ASSERT_EQ(orders.size(), 1U);
        EXPECT_EQ(orders.front().kind(), sim::OrderKind::FireTowards);
        EXPECT_TRUE(player.selection().empty());
    }
}

TEST(OneSite, AFinishedBuildingUnderTheMarkDoesNotOfferCancelSite) {
    auto r = mark_rig(true);
    ASSERT_FALSE(sim::under_construction(*r->sim.find(r->subject)));
    game::Session session{r->sim.units().at(0).id};
    EXPECT_EQ(cancel_rows(*r, session), 0) << "a finished building is recycled, not cancelled";
    EXPECT_TRUE(press(session, *r, input::kKeySpace).empty());
    EXPECT_EQ(cancel_rows(*r, session), 0) << "selected or not";
    EXPECT_TRUE(press(session, *r, input::kKey1).empty()) << "and the key does not cancel it";
}

TEST(OneSite, AnEnemySiteIsNeitherSelectedNorCancelled) {
    auto r = mark_rig(false, /*enemy_site=*/true);
    ASSERT_TRUE(r->sim.find(r->subject) != nullptr);
    ASSERT_EQ(r->sim.find(r->subject)->side, Side::Enemy);
    ASSERT_TRUE(sim::under_construction(*r->sim.find(r->subject)));
    game::Session session{r->sim.units().at(0).id};
    EXPECT_TRUE(press(session, *r, input::kKeySpace).empty());
    EXPECT_TRUE(session.selection().empty());
    EXPECT_EQ(cancel_rows(*r, session), 0);
    EXPECT_TRUE(press(session, *r, input::kKey1).empty()) << "and the key does not cancel it";
}

TEST(OneSite, ASelectedFactorySiteOffersItsCancelAndNoneOfTheFactorysBuildRows) {
    auto r = mark_rig(false, false, UnitKind::Factory);
    ASSERT_TRUE(sim::under_construction(*r->sim.find(r->subject)));
    game::Interaction player{r->sim.units().at(0).id};
    EXPECT_TRUE(handle(player, *r, input::kKeySpace).empty());
    ASSERT_EQ(player.selection().size(), 1U);
    ASSERT_EQ(player.selection().units().front(), r->subject);

    int digits = 0;
    for (const game::MenuRow& row : rows_of(*r, player)) {
        if (row.key.size() == 1 && row.key.front() >= '0' && row.key.front() <= '9') {
            ++digits;
            EXPECT_EQ(row.key, "1");
            EXPECT_EQ(row.verb, game::kVerbCancelSite);
        }
    }
    EXPECT_EQ(digits, 1) << "one command, and no build list";
    EXPECT_TRUE(handle(player, *r, input::kKey1 + 1).empty()) << "a build row's key builds nothing";
    const std::vector<sim::Order> orders = handle(player, *r, input::kKey1);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().kind(), sim::OrderKind::CancelSite);
}

TEST(OneSite, AMixedSelectionOfASiteAndATankCancelsTheSiteOnly) {
    // No key of his makes this selection today (SPACE takes one unit, a function key seats no
    // site), so the row is seated by hand: whatever comes to make one must not lose him a tank.
    auto r = mark_rig(false);
    const sim::UnitId tank = r->sim.units().at(0).id;
    r->row.slots.at(game::group_slot(1)).units = {tank, r->subject};
    game::Interaction player{r->sim.units().at(1).id}; // he sits in the Constructor
    EXPECT_TRUE(handle(player, *r, input::kKeyF1).empty());
    ASSERT_EQ(player.selection().size(), 2U);

    int cancels = 0;
    for (const game::MenuRow& row : rows_of(*r, player)) {
        cancels += row.verb == game::kVerbCancelSite && row.enabled ? 1 : 0;
        EXPECT_NE(row.verb, game::kVerbRecycle) << "no row here ends the tank";
    }
    EXPECT_EQ(cancels, 1) << "the row says SITE";
    const std::vector<sim::Order> orders = handle(player, *r, input::kKey1);
    ASSERT_EQ(orders.size(), 1U) << "the site's cancel, and nothing for the tank";
    EXPECT_EQ(orders.front().unit, r->subject);
    EXPECT_EQ(orders.front().kind(), sim::OrderKind::CancelSite);
    EXPECT_EQ(player.message(), kCancelledNotice);
    r->sim.enqueue(orders.front());
    r->sim.step();
    EXPECT_FALSE(r->sim.find(r->subject)->alive);
    EXPECT_TRUE(r->sim.find(tank)->alive);
}

TEST(OneSite, ASelectionThatOwnsKeyOneKeepsItWhileTheMarkIsOnASite) {
    // A vehicle selected: its `1` is Follow Me, whatever the mark is on.
    auto r = mark_rig(false);
    const sim::UnitId builder = r->sim.units().at(1).id;
    r->row.slots.at(game::group_slot(1)).units = {builder};
    game::Interaction player{r->sim.units().at(0).id};
    EXPECT_TRUE(handle(player, *r, input::kKeyF1).empty());
    const std::vector<sim::Order> orders = handle(player, *r, input::kKey1);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, builder);
    EXPECT_EQ(orders.front().kind(), sim::OrderKind::Follow);
}

} // namespace protekt

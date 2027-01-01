// G168: IDLE WORKERS WORK, ONE HE PLACED STAYS PUT, AND RETALIATE WORKS ON UNDER FIRE.
//
// Harri: "I like BOLT. Yes to all, but 'hold' it something should make it refrain, to stay in the
// spot I put it." THE RULE (`work_from`, units.hpp): order > the spot he put it > a stance he chose
// > auto-work > nothing. His acceptance: a new scavenger goes to work by itself; one he drives
// somewhere stays there until he says otherwise; a truck on `retaliate` keeps mending while it is
// shot at. One test per rule, on level ground.
//
// `Play` is his side as the game runs it: `Interaction::tend` before every step, which is where the
// auto-work's orders come from. A test that steps the sim alone is about the sim's own rule.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRow = 128;
/// Ample for a drive of twenty tiles, the beat that sees the work and the whole deploy.
constexpr int kLong = 1500;

[[nodiscard]] Spawn at(UnitKind kind, int x, int y = kRow, Side side = Side::Player) {
    return Spawn{kind, side, x, y};
}

[[nodiscard]] Spawn on(UnitKind kind, int x, Posture posture) {
    Spawn spawn = at(kind, x);
    spawn.posture = posture;
    spawn.posture_written = true; // as a group's `stance`, or the menu's
    return spawn;
}

[[nodiscard]] Spawn hurt_tank(int x) {
    Spawn spawn = at(UnitKind::Tank, x);
    spawn.hp = 30;
    return spawn;
}

[[nodiscard]] Scrap pile(int x) {
    const Fixed half = Fixed::from_raw(Fixed::kOne / 2);
    return Scrap{fixed_add(Fixed::from_int(x), half), fixed_add(Fixed::from_int(kRow), half)};
}

[[nodiscard]] orders::MoveTo to(int x) {
    return orders::MoveTo{Fixed::from_int(x), Fixed::from_int(kRow)};
}

[[nodiscard]] int tile_x(const Unit& unit) { return unit.x.floor_int(); }

/// His side in play. Unit 1 is always the tank he drives, parked far from everything.
class Play {
public:
    explicit Play(const std::vector<Spawn>& spawns, std::vector<Scrap> scrap = {},
                  std::vector<Pool> pools = {})
        : sim(Sim::create(scenario(spawns, std::move(scrap), std::move(pools)))),
          player(UnitId{1}) {}

    /// The unit of `spawns[index]`.
    [[nodiscard]] const Unit& unit(std::size_t index) const { return sim.units().at(index + 1); }

    void order(std::size_t index, const OrderPayload& payload) {
        his.push_back(Order{unit(index).id, payload});
    }

    void run(int ticks) {
        for (int t = 0; t < ticks; ++t) {
            player.handle(input::InputFrame{}, sim, game::SceneOptions{}); // no hands: a new frame
            player.tend(observe(sim, Side::Player));
            if (!player.message().empty()) {
                said.emplace_back(player.message());
            }
            for (const Order& order : player.take_orders()) {
                given.push_back(order);
                sim.enqueue(order);
            }
            for (const Order& order : std::exchange(his, {})) {
                sim.enqueue(order);
            }
            sim.step();
        }
    }

    [[nodiscard]] std::ptrdiff_t gave(OrderKind kind) const {
        return std::count_if(given.begin(), given.end(),
                             [&](const Order& order) { return order.kind() == kind; });
    }

    Sim sim;
    game::Interaction player;
    std::vector<Order> his;        ///< what he orders at the next tick
    std::vector<Order> given;      ///< what the input layer ordered by itself
    std::vector<std::string> said; ///< what it put on the notice line, a frame at a time

private:
    [[nodiscard]] static Scenario scenario(const std::vector<Spawn>& spawns,
                                           std::vector<Scrap> scrap, std::vector<Pool> pools) {
        Scenario out{};
        out.seed = kSeed;
        out.spawns = {at(UnitKind::Tank, 20, 20)};
        out.spawns.insert(out.spawns.end(), spawns.begin(), spawns.end());
        out.scrap = std::move(scrap);
        out.pools = std::move(pools);
        out.bases = {{{10, kRow}, {245, kRow}}};
        return out;
    }
};

// --- THE SPOT HE PUT IT -------------------------------------------------------------------------

TEST(Placed, AScavengerHeMovedStaysThereWithScrapBesideItAndStopSetsItWorking) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 60)}, {pile(104), pile(110)});
    play.order(0, to(100));
    play.run(kLong);
    EXPECT_EQ(play.sim.scraps().size(), 2U) << "it went to work from the spot he put it on";
    EXPECT_NEAR(tile_x(play.unit(0)), 100, 1);
    EXPECT_EQ(play.unit(0).stance, Stance::Idle);
    play.order(0, orders::Stop{}); // `3 Scavenge`
    play.run(kLong);
    EXPECT_TRUE(play.sim.scraps().empty()) << "told to scavenge, it did not";
}

TEST(Placed, AScavengerHeMovedDoesNotTakeThePoolBesideIt) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 60), at(UnitKind::Scavenger, 200)}, {}, {Pool{106, kRow}});
    play.order(0, to(100));
    play.run(kLong);
    EXPECT_EQ(play.unit(0).kind, UnitKind::Scavenger) << "a pool is for ever, and he said here";
    EXPECT_NEAR(tile_x(play.unit(0)), 100, 1);
}

TEST(Placed, AGuardedSpotIsOneToo) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 60)}, {pile(104)});
    play.order(0, orders::GuardAt{Fixed::from_int(100), Fixed::from_int(kRow)});
    play.run(kLong);
    EXPECT_EQ(play.sim.scraps().size(), 1U);
    EXPECT_NEAR(tile_x(play.unit(0)), 100, 1);
    EXPECT_NE(game::posture_readout(play.unit(0), Side::Player).find("PLACED"), std::string::npos);
}

TEST(Placed, ATruckHeMovedDoesNotGoToAHurtFriendAndStopSendsIt) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::ServiceTruck, 60), hurt_tank(125)});
    play.order(0, to(100));
    play.run(kLong);
    EXPECT_NEAR(tile_x(play.unit(0)), 100, 1);
    EXPECT_EQ(play.unit(1).hp, 30);
    play.order(0, orders::Stop{});
    play.run(kLong);
    EXPECT_GT(play.unit(1).hp, 30);
}

TEST(Placed, AStanceThatMeansWorkIsNotPlacedByAMoveAndWorksFromTheNewSpot) {
    const world::ScopedGround level(testing::level_ground());
    for (const Posture posture : {Posture::Leash, Posture::Seek, Posture::Retaliate}) {
        Play play({on(UnitKind::Scavenger, 40, posture)}, {pile(106)});
        play.order(0, to(100));
        play.run(kLong);
        EXPECT_TRUE(play.sim.scraps().empty()) << posture_row(posture).name;
        EXPECT_NEAR(tile_x(play.unit(0)), 100, 2) << "it works round the spot, and comes back";
    }
}

TEST(Placed, ChoosingAStanceLiftsIt) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 60)}, {pile(106)});
    play.order(0, to(100));
    play.run(kLong);
    ASSERT_EQ(play.sim.scraps().size(), 1U);
    play.order(0, orders::SetPosture{Posture::Seek});
    play.run(kLong);
    EXPECT_TRUE(play.sim.scraps().empty());
}

TEST(Placed, HitItRunsAndComesBackToTheSameSpotEachTimeAndIsStillPlaced) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::ServiceTruck, 40), at(UnitKind::ServiceBay, 16, kRow - 4),
               at(UnitKind::Tank, 200, kRow, Side::Enemy), hurt_tank(75)});
    play.order(0, to(60));
    play.run(600);
    const Unit spot = play.unit(0);
    ASSERT_NEAR(tile_x(spot), 60, 1);
    const std::ptrdiff_t before = play.gave(OrderKind::Repair); // at tick 0, still idle
    for (int time = 0; time < 2; ++time) {
        play.order(2, orders::Attack{play.unit(0).id});
        int waited = 0;
        while (play.unit(0).posture_leg != PostureLeg::Flee && waited < 6000) {
            play.run(1);
            ++waited;
        }
        ASSERT_LT(waited, 6000) << "a placed worker still flees by its default";
        play.order(2, to(230));
        play.run(5000);
        ASSERT_TRUE(play.unit(0).alive);
        EXPECT_NEAR(play.unit(0).x.raw, spot.x.raw, Fixed::kOne) << "flight " << time;
        EXPECT_NEAR(play.unit(0).y.raw, spot.y.raw, Fixed::kOne) << "flight " << time;
    }
    EXPECT_EQ(play.gave(OrderKind::Repair), before) << "back on the spot, it is placed as it was";
}

TEST(Placed, TheReadoutSaysSoAndOnlyThen) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 90)});
    const auto readout = [&] { return game::posture_readout(play.unit(0), Side::Player); };
    EXPECT_EQ(readout(), "WITHDRAW");
    play.order(0, to(100));
    play.run(5);
    EXPECT_EQ(readout(), "WITHDRAW") << "on its way it is under an order, and not there yet";
    play.run(600);
    EXPECT_EQ(readout(), "WITHDRAW PLACED");
    EXPECT_EQ(game::posture_readout(play.unit(0), Side::Enemy), "");
    play.order(0, orders::Stop{});
    play.run(2);
    EXPECT_EQ(readout(), "WITHDRAW");
}

// --- STAND --------------------------------------------------------------------------------------

TEST(StandWorker, DoesNoWorkAtAll) {
    const world::ScopedGround level(testing::level_ground());
    Play play({on(UnitKind::Scavenger, 100, Posture::Stand),
               on(UnitKind::ServiceTruck, 60, Posture::Stand), hurt_tank(80)},
              {pile(104)}, {Pool{96, kRow}});
    play.run(kLong);
    EXPECT_EQ(play.sim.scraps().size(), 1U) << "it fetched";
    EXPECT_EQ(play.unit(0).kind, UnitKind::Scavenger) << "it deployed";
    EXPECT_EQ(tile_x(play.unit(0)), 100);
    EXPECT_EQ(tile_x(play.unit(1)), 60);
    EXPECT_EQ(play.unit(2).hp, 30) << "it went to mend";
    // A pool with nothing to pick up in sight is no work for it either.
    Play pool({on(UnitKind::Scavenger, 100, Posture::Stand), at(UnitKind::Scavenger, 200)}, {},
              {Pool{104, kRow}});
    pool.run(kLong);
    EXPECT_EQ(pool.unit(0).kind, UnitKind::Scavenger);
}

TEST(StandWorker, ChosenAtWorkItEndsTheTripInHandAndAnOrderedRepairIsNotFollowedByAnother) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 100), on(UnitKind::ServiceTruck, 60, Posture::Stand),
               hurt_tank(66), hurt_tank(74)},
              {pile(120)});
    play.run(60);
    ASSERT_EQ(play.unit(0).stance, Stance::Fetch);
    play.order(0, orders::SetPosture{Posture::Stand});
    play.order(1, orders::Repair{play.unit(2).id});
    play.run(kLong);
    EXPECT_EQ(play.sim.scraps().size(), 1U);
    EXPECT_EQ(play.unit(2).hp, profile(UnitKind::Tank).hp) << "an order outranks it";
    EXPECT_EQ(play.unit(1).stance, Stance::Idle);
    EXPECT_LE(tile_x(play.unit(1)), 66) << "it went on to the next by itself";
}

// --- AUTO-WORK ----------------------------------------------------------------------------------

TEST(AutoWork, AnIdleScavengerTakesAPoolByOrderAndTheLastOneDoesNotAndHeIsToldOnce) {
    const world::ScopedGround level(testing::level_ground());
    // Side by side, so that both would go in the same second.
    Play play({at(UnitKind::Scavenger, 100), at(UnitKind::Scavenger, 101, kRow + 4)}, {},
              {Pool{106, kRow}, Pool{94, kRow}, Pool{100, kRow + 10}});
    play.run(2 * kLong);
    const int deployed = (play.unit(0).kind == UnitKind::DeployedScavenger ? 1 : 0)
                         + (play.unit(1).kind == UnitKind::DeployedScavenger ? 1 : 0);
    EXPECT_EQ(deployed, 1) << "one of them, and never the last";
    EXPECT_EQ(play.gave(OrderKind::Deploy), 1) << "an order, in the command log";
    EXPECT_EQ(play.said, std::vector<std::string>{"last scavenger kept for scrap"});
}

TEST(AutoWork, TheOneKeptStillFetchesAndIsSpentOnceItIsNotTheLast) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 100), at(UnitKind::Scavenger, 60, 60)}, {},
              {Pool{106, kRow}});
    // The other is his, placed far away: with it on wheels, the first may go.
    play.order(1, orders::MoveTo{Fixed::from_int(60), Fixed::from_int(50)});
    play.run(kLong);
    EXPECT_EQ(play.unit(0).kind, UnitKind::DeployedScavenger);
    EXPECT_TRUE(play.said.empty());

    Play last({at(UnitKind::Scavenger, 100)}, {pile(104)}, {Pool{96, kRow}});
    last.run(kLong);
    EXPECT_TRUE(last.sim.scraps().empty()) << "kept FOR SCRAP: it does fetch";
    EXPECT_EQ(last.unit(0).kind, UnitKind::Scavenger);
    // His own word spends it all the same.
    last.order(0, orders::Deploy{96, kRow});
    last.run(kLong);
    EXPECT_EQ(last.unit(0).kind, UnitKind::DeployedScavenger);
}

TEST(AutoWork, ScrapOnItsRadarComesBeforeAPool) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 100), at(UnitKind::Scavenger, 220)}, {pile(120)},
              {Pool{98, kRow}});
    play.run(100);
    EXPECT_EQ(play.unit(0).stance, Stance::Fetch);
    play.run(2 * kLong);
    EXPECT_TRUE(play.sim.scraps().empty());
    EXPECT_EQ(play.unit(0).kind, UnitKind::DeployedScavenger) << "and then the pool";
}

TEST(AutoWork, AnIdleTruckMendsTheNearestHurtFriendOnItsRadar) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::ServiceTruck, 100), hurt_tank(120), hurt_tank(84)});
    play.run(60);
    ASSERT_EQ(play.unit(0).stance, Stance::Repair);
    EXPECT_EQ(play.unit(0).target, play.unit(2).id) << "the nearer of the two";
    play.run(3 * kLong);
    EXPECT_EQ(play.unit(1).hp, profile(UnitKind::Tank).hp);
    EXPECT_EQ(play.unit(2).hp, profile(UnitKind::Tank).hp);
    EXPECT_LE(play.gave(OrderKind::Repair), 2) << "one order a friend, not one a tick";
    Play far({at(UnitKind::ServiceTruck, 100), hurt_tank(150)});
    far.run(300);
    EXPECT_EQ(far.gave(OrderKind::Repair), 0) << "past its radar";
}

TEST(AutoWork, AFriendItCannotReachIsNotPlannedToOverAndOver) {
    world::MapGround ground = testing::level_ground();
    for (int y = kRow - 12; y <= kRow + 12; ++y) { // a box of rock round the hurt tank
        for (int x = 113; x <= 137; ++x) {
            if (x == 113 || x == 137 || y == kRow - 12 || y == kRow + 12) {
                ground.solid.at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    = 1;
            }
        }
    }
    const world::ScopedGround walled(ground);
    // Two of them, so that leaving out the one just refused is not enough.
    Play play({at(UnitKind::ServiceTruck, 100), hurt_tank(122), hurt_tank(130)});
    play.run(600);
    EXPECT_GE(play.gave(OrderKind::Repair), 1);
    EXPECT_LE(play.gave(OrderKind::Repair), 1) << "every order there is a search of the whole map";
}

TEST(AutoWork, HisOwnDrivenTruckIsNotSentAnywhere) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::ServiceTruck, 100), hurt_tank(120)});
    play.player = game::Interaction(play.unit(0).id);
    play.run(120);
    EXPECT_EQ(play.gave(OrderKind::Repair), 0);
}

TEST(AutoWork, WhatHeOrdersInTheSameFrameIsNotOverruled) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::ServiceTruck, 100), hurt_tank(120)});
    game::RowState row;
    row.slots.at(game::kRowFirstGroup).units = {play.unit(0).id};
    game::SceneOptions options;
    options.row = &row;
    options.driven_unit = UnitId{1};
    const auto press = [&](std::int32_t scancode) {
        input::InputFrame frame{};
        frame.keys.push_back(input::KeyEvent{scancode, true, false});
        play.player.handle(frame, play.sim, options);
    };
    press(input::kKeyF1);
    press(input::kKey1 + 7);                           // `8 Stance`
    press(input::kKey1);                               // STAND
    play.player.tend(observe(play.sim, Side::Player)); // the truck's view is still an idle one's
    const std::vector<Order> orders = play.player.take_orders();
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().kind(), OrderKind::SetPosture);
}

TEST(AutoWork, TheMenuRowSaysPlacedForTheWholeSelection) {
    const world::ScopedGround level(testing::level_ground());
    Play play({at(UnitKind::Scavenger, 90), at(UnitKind::Scavenger, 120)});
    play.order(0, to(100));
    play.run(600);
    const std::vector<UnitId> one{play.unit(0).id};
    const std::vector<UnitId> both{play.unit(0).id, play.unit(1).id};
    const auto right = [&](const std::vector<UnitId>& selected) {
        game::MenuInput in;
        in.subject = game::menu_subject_of(play.sim, selected);
        in.group = selected.size() > 1;
        in.stance = game::stance_summary(play.sim, selected, UnitId{1});
        for (const game::MenuRow& row : game::menu_rows(in)) {
            if (row.key == game::kStanceKey) {
                return row.right;
            }
        }
        return std::string{"no row"};
    };
    EXPECT_EQ(right(one), "PLACED");
    EXPECT_EQ(right(both), "WITHDRAW") << "not all of them are";
}

// --- UNDER FIRE ---------------------------------------------------------------------------------

/// A truck at 100 beside a hurt friend at 104, a bay at 40 to run to, and a gun that shoots the
/// TRUCK. Whether it ran within `ticks` of being hit, and whether it was still mending then.
struct Shelled {
    bool mending{false}; ///< before the first shot: under `Repair`
    bool hit{false};
    bool ran{false};
    bool provoked{false}; ///< it carries the guns' latch
    int mended_after{0};  ///< hit points the friend gained after the first hit
};

[[nodiscard]] Shelled shell(const Spawn& truck, int ticks = 240) {
    const world::ScopedGround level(testing::level_ground());
    Spawn friend_tank = hurt_tank(104);
    friend_tank.kind = UnitKind::Scout; // it does not matter who: somebody to mend
    friend_tank.hp = 5;
    Play play({truck, friend_tank, at(UnitKind::ServiceBay, 40),
               at(UnitKind::Tank, 100, kRow + 40, Side::Enemy)});
    if (!works_on(truck.kind, truck.posture.value_or(Posture::Withdraw))) {
        play.order(0, orders::Repair{play.unit(1).id}); // a stance that means work needs no order
    }
    play.run(120); // at work
    Shelled out;
    out.mending = play.unit(0).stance == Stance::Repair;
    play.order(3, orders::Attack{play.unit(0).id});
    int hp = 0;
    int left = 3000;
    while (left > 0 && play.unit(0).alive) {
        play.run(1);
        --left;
        const bool now = std::any_of(play.sim.impacts().begin(), play.sim.impacts().end(),
                                     [&](const Impact& i) { return i.victim == play.unit(0).id; });
        if (now && !out.hit) {
            out.hit = true;
            hp = play.unit(1).hp;
            left = ticks;
        }
        out.ran = out.ran || play.unit(0).posture_leg == PostureLeg::Flee;
        out.provoked = out.provoked || play.unit(0).provoked;
        out.mended_after = out.hit ? play.unit(1).hp - hp : 0;
    }
    return out;
}

TEST(UnderFire, ATruckAtItsWorkRunsFromAHitOnItsDefault) {
    const Shelled truck = shell(at(UnitKind::ServiceTruck, 100));
    ASSERT_TRUE(truck.mending && truck.hit);
    EXPECT_TRUE(truck.ran) << "sent to mend, it never ran: withdraw and retaliate are one word";
}

TEST(UnderFire, RetaliateWorksOnThroughAHitThatMakesWithdrawRun) {
    const Shelled withdraw = shell(on(UnitKind::ServiceTruck, 100, Posture::Withdraw));
    ASSERT_TRUE(withdraw.mending && withdraw.hit);
    EXPECT_TRUE(withdraw.ran);
    const Shelled retaliate = shell(on(UnitKind::ServiceTruck, 100, Posture::Retaliate), 90);
    ASSERT_TRUE(retaliate.mending && retaliate.hit);
    EXPECT_FALSE(retaliate.ran);
    EXPECT_FALSE(retaliate.provoked) << "the latch is a gun's: this one is at its work already";
    EXPECT_GT(retaliate.mended_after, 0) << "HIS ACCEPTANCE: it keeps mending while it is shot at";
    Spawn coward = on(UnitKind::ServiceTruck, 100, Posture::Retaliate);
    coward.flee_on = 100;
    EXPECT_FALSE(shell(coward, 90).ran) << "whatever flee_on says";
}

TEST(UnderFire, RetaliateGoesAfterItsWorkAsSeekDoesBeforeAnybodyHitsIt) {
    const world::ScopedGround level(testing::level_ground());
    Play play({on(UnitKind::Scavenger, 100, Posture::Retaliate)}, {pile(120)});
    play.run(kLong);
    EXPECT_TRUE(play.sim.scraps().empty());
    EXPECT_NEAR(tile_x(play.unit(0)), 100, 2) << "and home again";
}

// --- THE OTHER SIDE, AND OLD BATTLES ------------------------------------------------------------

TEST(ScriptedSide, WithMineOffItSendsNobodyToAPool) {
    const world::ScopedGround level(testing::level_ground());
    for (const bool mine : {false, true}) {
        Scenario scenario{};
        scenario.seed = kSeed;
        // Out of the scavengers' own radar: inside it the SIM's idle rule takes a pool for either
        // side, as it has since 2026-11-01 (test_auto_deploy), and that is no commander's sending.
        scenario.pools = {Pool{160, kRow}};
        scenario.spawns
            = {at(UnitKind::Tank, 20, 20), at(UnitKind::Scavenger, 100, kRow, Side::Enemy),
               at(UnitKind::Scavenger, 96, kRow, Side::Enemy)};
        Sim sim = Sim::create(scenario);
        Script script;
        script.economy.mine = mine;
        script.economy.build = {UnitKind::Scout}; // keeps the script live
        ai::ScriptedCommander enemy;
        enemy.set_script(script, observe(sim, Side::Enemy));
        game::Interaction player(UnitId{1});
        int sent = 0;
        for (int t = 0; t < kLong; ++t) {
            std::vector<Order> all;
            player.tend(observe(sim, Side::Player)); // his layer never speaks for the other side
            for (const Order& order : player.take_orders()) {
                all.push_back(order);
            }
            enemy.think(observe(sim, Side::Enemy), all);
            for (const Order& order : all) {
                sent += order.kind() == OrderKind::Deploy ? 1 : 0;
                sim.enqueue(order);
            }
            sim.step();
        }
        EXPECT_EQ(sent > 0, mine);
    }
}

/// A battle with two scavengers and a truck of his, and an enemy, for the dump.
[[nodiscard]] std::string file() {
    return R"([[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[human.group]]
kind = "scavenger"
count = 2
dx = 4
dy = 4

[[human.group]]
kind = "service_truck"
count = 1
dx = 6
dy = 6

[[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

)";
}

TEST(PlacedDump, ABattleWithAPlacedWorkerDumpedAndReplayedIsTheSameBattle) {
    const std::string text = file();
    const app::ScenarioParse parse = app::load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    Sim sim = Sim::create(skirmish(kSeed, parse.data));
    const auto miner = std::find_if(sim.units().begin(), sim.units().end(),
                                    [](const Unit& u) { return u.kind == UnitKind::Scavenger; });
    ASSERT_NE(miner, sim.units().end());
    const UnitId id = miner->id;
    game::Interaction player(UnitId{1});
    const std::uint64_t before = sim.state_hash();
    sim.enqueue(Order{id, orders::MoveTo{miner->x, miner->y}});
    for (int t = 0; t < 600; ++t) {
        player.tend(observe(sim, Side::Player));
        for (const Order& order : player.take_orders()) {
            sim.enqueue(order);
        }
        sim.step();
    }
    EXPECT_NE(sim.state_hash(), before);
    app::DumpContext context;
    context.scenario = app::DumpSource{"placed.toml", text};
    const std::string written = app::write_dump(sim, context);
    EXPECT_NE(written.find(" placed 1"), std::string::npos) << "the bit is in the dump, when set";
    EXPECT_EQ(written.find(" placed 0"), std::string::npos) << "and only then";
    std::string error;
    const std::optional<app::Dump> dump = app::parse_dump(written, &error);
    ASSERT_TRUE(dump.has_value()) << error;
    const app::Dump read = dump.value_or(app::Dump{});
    const app::DumpReplay replay = app::replay_dump(read);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, sim.state_hash());
    EXPECT_EQ(replay.state, read.state) << app::first_difference(read.state, replay.state);
}

TEST(PlacedDump, ABattleFromBeforeThisSliceInWhichNoWorkerWasMovedReplaysToItsOwnHash) {
    // The sim alone, as a replay runs it: idle scavengers fetching and taking pools by the sim's
    // own rule -- the LAST one too, which only the input layer keeps back -- beside a truck and a
    // moved TANK. The hashes were printed by this test on 4f35210, the commit before the slice.
    // G195 MOVED THEM, and nothing else did: the standing truck now turns to the hurt tank four
    // tiles abeam of it and mends it until it has driven out of reach. With `aim_truck` not called
    // the three hashes of 4f35210 come back (12962264970681163523, 11612786039907946909,
    // 2372751118823728396).
    const world::ScopedGround level(testing::level_ground());
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = {at(UnitKind::Tank, 20, 20), at(UnitKind::Scavenger, 100),
                       at(UnitKind::Scavenger, 130, kRow, Side::Enemy),
                       at(UnitKind::ServiceTruck, 60), hurt_tank(64)};
    scenario.scrap = {pile(104), pile(126)};
    scenario.pools = {Pool{96, kRow}, Pool{136, kRow}};
    Sim sim = Sim::create(scenario);
    sim.enqueue(Order{UnitId{5}, to(68)});
    std::vector<std::uint64_t> hashes;
    for (int t = 1; t <= 1200; ++t) {
        sim.step();
        if (t % 400 == 0) {
            hashes.push_back(sim.state_hash());
        }
    }
    EXPECT_EQ(sim.find(UnitId{2})->kind, UnitKind::DeployedScavenger);
    EXPECT_EQ(hashes, (std::vector<std::uint64_t>{12331158192130245367U, 2140092100409550733U,
                                                  13658610614798317564U}));
}

} // namespace
} // namespace protekt::sim

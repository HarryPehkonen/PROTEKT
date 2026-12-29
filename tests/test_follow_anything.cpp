// G105: ANYTHING CAN FOLLOW ANYTHING. Harri, 2026-12-19: "I just went to get a service truck to
// 'SPACE Follow' a turret, but it didn't come up! ... I think everything could follow anything."
// SPACE over ANY friendly unit, with something selected and nothing better to offer, is a Follow
// order (the sim already accepts any living target); an enemy under the mark is still the attack.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <variant>
#include <vector>

#include "one_per_key.hpp"
#include "protekt/app/player_view.hpp"
#include "protekt/game/go_here_aim.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace protekt::game {
namespace {

using input::InputFrame;
using input::KeyEvent;
using sim::Side;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;

struct Field {
    sim::Sim sim;
    SceneOptions options;
    RowState row;
    UnitId driven;
    UnitId follower;
    UnitId subject; ///< the thing 40 m ahead of the camera
};

/// A follower of `follower_kind` at (30,30), `subject_kind` of `subject_side` dead ahead.
[[nodiscard]] Field make_field(UnitKind follower_kind, UnitKind subject_kind,
                               Side subject_side = Side::Player) {
    Field f{};
    f.sim = sim::Sim::create(sim::Scenario{kSeed,
                                           {{UnitKind::Tank, Side::Player, 36, 44},
                                            {follower_kind, Side::Player, 30, 30},
                                            {subject_kind, subject_side, 40, 60},
                                            {UnitKind::Factory, Side::Enemy, 150, 150}}});
    const auto ids = f.sim.units();
    f.driven = ids[0].id;
    f.follower = ids[1].id;
    f.subject = ids[2].id;
    const sim::Unit* target = f.sim.find(f.subject);
    f.options.seed = kSeed;
    f.options.extent = Extent{1280, 720};
    f.options.camera
        = Camera{80.0F, ground_metres(kSeed, target->x, target->y) + 0.9F, 80.0F, 0.0F, 0.0F};
    f.options.aim = Aim{640.0F, 360.0F};
    lay_out_one_per_key(f.row, f.sim, Side::Player);
    f.options.row = &f.row;
    return f;
}

[[nodiscard]] InputFrame key_frame(std::int32_t scancode) {
    InputFrame frame{};
    frame.keys.push_back(KeyEvent{scancode, true, false});
    return frame;
}

/// Select the follower (Space over it from empty is not possible: it is far away), then SPACE on
/// the subject. Returns the orders that came out.
[[nodiscard]] std::vector<sim::Order> space_on_subject(Field& f, Interaction& player) {
    player.handle(key_frame(input::kKeyF1 + 1), f.sim, f.options); // F2: the follower
    EXPECT_EQ(player.selection().size(), 1U);
    player.handle(key_frame(input::kKeySpace), f.sim, f.options);
    return player.take_orders();
}

void expect_follow(Field& f) {
    Interaction player{f.driven};
    const std::vector<sim::Order> orders = space_on_subject(f, player);
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, f.follower);
    ASSERT_EQ(orders.front().kind(), sim::OrderKind::Follow);
    EXPECT_EQ(std::get<sim::orders::Follow>(orders.front().payload).target, f.subject);
    EXPECT_EQ(player.message(), "SPACE Follow") << "the notice and the order are the same thing";
}

} // namespace

TEST(FollowAnything, AServiceTruckFollowsADeployedTurretWhichIsNotDamaged) {
    Field f = make_field(UnitKind::ServiceTruck, UnitKind::DeployedTurret);
    ASSERT_EQ(f.sim.find(f.subject)->hp, sim::spec_of(UnitKind::DeployedTurret).hp)
        << "no damage, so no repair: the truck's only offer is the follow";
    expect_follow(f);
}

TEST(FollowAnything, ATankFollowsAScavenger) {
    Field f = make_field(UnitKind::Tank, UnitKind::Scavenger);
    expect_follow(f);
}

TEST(FollowAnything, ATankStillFollowsATank) {
    Field f = make_field(UnitKind::Tank, UnitKind::Tank);
    expect_follow(f);
}

TEST(FollowAnything, AServiceTruckFollowsAFactory) {
    Field f = make_field(UnitKind::ServiceTruck, UnitKind::Factory);
    expect_follow(f);
}

TEST(FollowAnything, AnEnemyUnderTheMarkIsTheAttackNotAFollow) {
    Field f = make_field(UnitKind::Tank, UnitKind::Tank, Side::Enemy);
    Interaction player{f.driven};
    const std::vector<sim::Order> orders = space_on_subject(f, player);
    for (const sim::Order& order : orders) {
        EXPECT_NE(order.kind(), sim::OrderKind::Follow);
    }
    EXPECT_EQ(player.message(), "SPACE Attack");
}

// G110: THE PROMPT HE NEVER SAW. The order worked; the row never named it. Harri: "There is no
// 'SPACE Follow' or anything similar." The row and the key read ONE function, `follow_target`.
namespace {

/// The state row's verb with the follower selected (F2), as the app draws it.
[[nodiscard]] std::string row_verb(Field& f, Session& session) {
    std::vector<sim::Order> orders;
    session.frame(key_frame(input::kKeyF1 + 1), f.sim, f.options, orders);
    EXPECT_EQ(session.selection().size(), 1U);
    const std::vector<MenuRow> rows = app::menu_for(f.sim, session, f.options, false);
    return rows.empty() ? std::string{} : rows.front().verb;
}

} // namespace

TEST(FollowOffer, ATruckOverAFriendlyTurretIsOfferedFollowBeforeAnyPress) {
    Field f = make_field(UnitKind::ServiceTruck, UnitKind::DeployedTurret);
    Session session{f.driven};
    EXPECT_EQ(row_verb(f, session), "Follow");
    EXPECT_EQ(app::follow_offer(f.sim, session, f.options), f.subject);
}

TEST(FollowOffer, AScoutOverAFriendlyIsOfferedFollow) {
    Field f = make_field(UnitKind::Tank, UnitKind::DeployedTurret);
    Session session{f.driven};
    EXPECT_EQ(row_verb(f, session), "Follow");
}

TEST(FollowOffer, AnEnemyUnderTheMarkIsOfferedAttackNeverFollow) {
    Field f = make_field(UnitKind::Tank, UnitKind::Tank, Side::Enemy);
    Session session{f.driven};
    EXPECT_EQ(row_verb(f, session), "Attack");
    EXPECT_FALSE(app::follow_offer(f.sim, session, f.options).valid());
}

TEST(FollowOffer, BareGroundStillOffersGoHere) {
    Field f = make_field(UnitKind::Tank, UnitKind::Tank);
    f.options.camera.yaw = 1.2F; // away from the subject, onto ground
    Session session{f.driven};
    EXPECT_EQ(row_verb(f, session), "Go Here");
    EXPECT_FALSE(app::follow_offer(f.sim, session, f.options).valid());
}

TEST(FollowOffer, TheRowAndTheKeyAgree) {
    Field f = make_field(UnitKind::ServiceTruck, UnitKind::DeployedTurret);
    Session session{f.driven};
    ASSERT_EQ(row_verb(f, session), "Follow");
    std::vector<sim::Order> orders;
    session.frame(key_frame(input::kKeySpace), f.sim, f.options, orders);
    // `Session::frame` also lets the wingmen `tend`, so look for the Follow rather than count.
    const auto follow = std::find_if(orders.begin(), orders.end(), [&f](const sim::Order& order) {
        return order.unit == f.follower && order.kind() == sim::OrderKind::Follow;
    });
    EXPECT_TRUE(follow != orders.end());
}

} // namespace protekt::game

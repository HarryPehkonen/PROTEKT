// TURRET COMMANDS and the PLAYER'S SCAVENGER DEPLOY in the game layer (Harri, 2026-11-01).
//
//  * SCAVENGER: "select a single scavenger, point at the pool within the narrow arc, and hit SPACE
//    Deploy. Deploy is only shown when a scavenger is selected and you're pointing approximately at
//    a pool." One scavenger, a pool under the pointing cone (the AI's own 4 degrees), a prompt that
//    exists only there.
//  * TURRETS: `1 Follow Me`, `6 Defend`, `SPACE Deploy` at the spot pointed at, `7 Undeploy`, and
//  the
//    vehicle's usual rows.
// One test per rule, each isolating its own number, so a red names the rule that broke.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

#include "one_per_key.hpp"
#include "protekt/app/player_view.hpp"
#include "protekt/cmd/command.hpp"
#include "protekt/game/assist.hpp"
#include "protekt/game/deploy_aim.hpp"
#include "protekt/game/go_here_aim.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/nav_marks.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/math/math.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::game {
namespace {

using input::InputFrame;
using input::KeyEvent;
using sim::Side;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr Extent kExtent{1280, 720};
constexpr float kRadiansPerDegree = math::kPi / 180.0F;
constexpr float kCone = static_cast<float>(sim::kPointingConeDegrees);

constexpr int kPoolX = 40;
constexpr int kPoolY = 60;

struct Field {
    sim::Sim sim;
    SceneOptions options;
    RowState row;
    UnitId driven;
    UnitId scav_a;
    UnitId scav_b;
    UnitId turret_a;
    UnitId turret_b;
    UnitId enemy;
};

/// The camera stands 20 tiles short of the pool's middle at the height of the ground there,
/// looking straight at it (yaw 0 is +Z), so a yaw of `d` puts the pool exactly `d` off the
/// crosshair with the ray level: the angle is the yaw. Two pools, so "the nearer to the ray wins"
/// has something to choose between; the second is far to the east, out of any cone.
[[nodiscard]] Field make_field() {
    Field f{};
    sim::Scenario scenario;
    scenario.seed = kSeed;
    scenario.pools = {sim::Pool{kPoolX, kPoolY}, sim::Pool{kPoolX + 30, kPoolY}};
    scenario.spawns = {{UnitKind::Tank, Side::Player, kPoolX - 4, kPoolY - 16},
                       {UnitKind::Scavenger, Side::Player, 36, 50},
                       {UnitKind::Scavenger, Side::Player, 37, 50},
                       {UnitKind::Turret, Side::Player, 34, 50},
                       {UnitKind::Turret, Side::Player, 35, 50},
                       {UnitKind::Tank, Side::Enemy, 60, 62}};
    f.sim = sim::Sim::create(scenario);
    const auto& units = f.sim.units();
    f.driven = units[0].id;
    f.scav_a = units[1].id;
    f.scav_b = units[2].id;
    f.turret_a = units[3].id;
    f.turret_b = units[4].id;
    f.enemy = units[5].id;
    f.options.seed = kSeed;
    f.options.extent = kExtent;
    f.options.driven_unit = f.driven;
    f.options.viewer_unit = f.driven;
    f.options.camera = Camera{
        (static_cast<float>(kPoolX) + 0.5F) * kMetresPerTile,
        ground_metres(kSeed, static_cast<float>(kPoolX) + 0.5F, static_cast<float>(kPoolY) + 0.5F),
        (static_cast<float>(kPoolY) + 0.5F - 20.0F) * kMetresPerTile, 0.0F, 0.0F};
    f.options.aim = Aim{640.0F, 360.0F};
    f.options.row = &f.row;
    lay_out_one_per_key(f.row, f.sim, Side::Player);
    return f;
}

[[nodiscard]] InputFrame key_frame(std::int32_t scancode) {
    InputFrame frame{};
    frame.keys.push_back(KeyEvent{scancode, true, false});
    return frame;
}

[[nodiscard]] std::optional<DeployOffer> offered(const Field& f, std::vector<UnitId> selected) {
    return deploy_offer(f.sim, f.options, selected, f.driven);
}

/// Look at the ground instead of at the pool: raised well clear of the terrain (the pool rig's
/// level camera can sit under a rise) and pitched down, so the ray meets bare terrain ahead, with
/// nothing standing there.
void look_at_ground(Field& f) {
    f.options.camera.y = ground_metres(kSeed, f.options.camera.x / kMetresPerTile,
                                       f.options.camera.z / kMetresPerTile)
                         + 30.0F;
    f.options.camera.pitch = -0.6F;
}

/// Select `id` through its F key, the way the player does. The slot is whatever the row says.
[[nodiscard]] Interaction select(Field& f, UnitId id) {
    Interaction player{f.driven};
    for (std::size_t slot = kRowFirstGroup; slot < kRowSlots; ++slot) {
        const auto& units = f.row.slots.at(slot).units;
        if (std::find(units.begin(), units.end(), id) != units.end()) {
            player.handle(
                key_frame(input::kKeyF1 + static_cast<std::int32_t>(slot - kRowFirstGroup)), f.sim,
                f.options);
            break;
        }
    }
    return player;
}

// ============================================================ the scavenger's prompt (SPACE
// Deploy)

TEST(ScavengerDeployPrompt, TheConeIsTheAIsConeAndNoSecondArcExists) {
    EXPECT_EQ(kAssistConeDegrees, static_cast<float>(sim::kPointingConeDegrees))
        << "the player's arc IS the one the AI's deploy points with";
    EXPECT_EQ(sim::kPointingConeDegrees, 4);
}

TEST(ScavengerDeployPrompt, OneScavengerPointingAtAPoolIsOffered) {
    Field f = make_field();
    const std::optional<DeployOffer> offer = offered(f, {f.scav_a});
    ASSERT_TRUE(offer.has_value());
    EXPECT_EQ(offer.value_or(DeployOffer{}).site, DeploySite::Pool);
    EXPECT_EQ(offer.value_or(DeployOffer{}).tile_x, kPoolX);
    EXPECT_EQ(offer.value_or(DeployOffer{}).tile_y, kPoolY);
}

TEST(ScavengerDeployPrompt, AGroupOfScavengersIsNeverOfferedIt) {
    Field f = make_field();
    EXPECT_FALSE(offered(f, {f.scav_a, f.scav_b}).has_value());
}

TEST(ScavengerDeployPrompt, ScavengerWithNoPoolUnderTheConeIsOfferedNothing) {
    Field f = make_field();
    f.options.camera.yaw = (kCone + 0.5F) * kRadiansPerDegree;
    EXPECT_FALSE(offered(f, {f.scav_a}).has_value()) << "just outside the cone";
    f.options.camera.yaw = -(kCone + 0.5F) * kRadiansPerDegree;
    EXPECT_FALSE(offered(f, {f.scav_a}).has_value()) << "and on the other side";
}

TEST(ScavengerDeployPrompt, AnEdgeInsideTheConeIsOfferedOnBothSides) {
    Field f = make_field();
    f.options.camera.yaw = (kCone - 0.5F) * kRadiansPerDegree;
    EXPECT_TRUE(offered(f, {f.scav_a}).has_value());
    f.options.camera.yaw = -(kCone - 0.5F) * kRadiansPerDegree;
    EXPECT_TRUE(offered(f, {f.scav_a}).has_value());
}

TEST(ScavengerDeployPrompt, ThePoolHasToBeInTheRadarsReach) {
    Field f = make_field();
    // The viewer is taken 90 tiles away from the pool: beyond a tank's 40-tile radar.
    f.sim = [&] {
        sim::Scenario scenario;
        scenario.seed = kSeed;
        scenario.pools = {sim::Pool{kPoolX, kPoolY}};
        scenario.spawns = {{UnitKind::Tank, Side::Player, kPoolX, kPoolY - 90},
                           {UnitKind::Scavenger, Side::Player, 36, 50}};
        return sim::Sim::create(scenario);
    }();
    f.driven = f.sim.units()[0].id;
    f.scav_a = f.sim.units()[1].id;
    f.options.driven_unit = f.driven;
    f.options.viewer_unit = f.driven;
    EXPECT_FALSE(offered(f, {f.scav_a}).has_value()) << "the player cannot see it to point at it";
}

TEST(ScavengerDeployPrompt, APoolAScavengerHoldsIsNotOfferedAgain) {
    Field f = make_field();
    // The sim's own rule: one deployed scavenger per pool, either side's.
    sim::Scenario scenario;
    scenario.seed = kSeed;
    scenario.pools = {sim::Pool{kPoolX, kPoolY}};
    scenario.spawns = {{UnitKind::Tank, Side::Player, kPoolX - 4, kPoolY - 16},
                       {UnitKind::Scavenger, Side::Player, 36, 50},
                       {UnitKind::DeployedScavenger, Side::Enemy, kPoolX, kPoolY}};
    f.sim = sim::Sim::create(scenario);
    f.driven = f.sim.units()[0].id;
    f.scav_a = f.sim.units()[1].id;
    f.options.driven_unit = f.driven;
    f.options.viewer_unit = f.driven;
    EXPECT_FALSE(offered(f, {f.scav_a}).has_value());
}

TEST(ScavengerDeployPrompt, TheDrivenScavengerCannotBeOrderedSoItIsNotOffered) {
    Field f = make_field();
    f.driven = f.scav_a;
    EXPECT_FALSE(offered(f, {f.scav_a}).has_value());
}

TEST(ScavengerDeployPrompt, WithNoCrosshairThereIsNothingToPointWith) {
    Field f = make_field();
    f.options.aim.reset();
    EXPECT_FALSE(offered(f, {f.scav_a}).has_value());
}

TEST(ScavengerDeployPrompt, NothingElseSelectedIsOfferedThePoolDeploy) {
    Field f = make_field();
    EXPECT_FALSE(offered(f, {f.driven}).has_value());
    EXPECT_FALSE(offered(f, {}).has_value());
    // A tank cannot deploy onto a pool, so pointing a tank at one offers nothing.
    sim::Scenario scenario;
    scenario.seed = kSeed;
    scenario.pools = {sim::Pool{kPoolX, kPoolY}};
    scenario.spawns = {{UnitKind::Tank, Side::Player, kPoolX - 4, kPoolY - 16},
                       {UnitKind::Tank, Side::Player, 36, 50}};
    f.sim = sim::Sim::create(scenario);
    f.driven = f.sim.units()[0].id;
    f.options.driven_unit = f.driven;
    f.options.viewer_unit = f.driven;
    EXPECT_FALSE(offered(f, {f.sim.units()[1].id}).has_value());
}

TEST(ScavengerDeployPrompt, TheNearerPoolToTheRayWins) {
    Field f = make_field();
    sim::Scenario scenario;
    scenario.seed = kSeed;
    scenario.pools = {sim::Pool{kPoolX + 2, kPoolY}, sim::Pool{kPoolX, kPoolY}};
    scenario.spawns = {{UnitKind::Tank, Side::Player, kPoolX - 4, kPoolY - 16},
                       {UnitKind::Scavenger, Side::Player, 36, 50}};
    f.sim = sim::Sim::create(scenario);
    f.driven = f.sim.units()[0].id;
    f.scav_a = f.sim.units()[1].id;
    f.options.driven_unit = f.driven;
    f.options.viewer_unit = f.driven;
    const std::optional<DeployOffer> offer = offered(f, {f.scav_a});
    ASSERT_TRUE(offer.has_value());
    EXPECT_EQ(offer.value_or(DeployOffer{}).tile_x, kPoolX)
        << "the dead-ahead pool, though it is listed second";
}

TEST(ScavengerDeployPrompt, TheMenuShowsDeployOnlyInThatContext) {
    Field f = make_field();
    game::Session session{f.driven};
    std::vector<sim::Order> orders;
    session.frame(key_frame(input::kKeyF1 + 1), f.sim, f.options, orders); // F2: scavenger A
    ASSERT_EQ(session.selection().size(), 1U);

    std::vector<MenuRow> rows = app::menu_for(f.sim, session, f.options, false);
    ASSERT_FALSE(rows.empty());
    EXPECT_EQ(rows.front().key, "SPACE");
    EXPECT_EQ(rows.front().verb, "Deploy") << "a scavenger selected, a pool under the cone";

    f.options.camera.yaw = (kCone + 0.5F) * kRadiansPerDegree;
    rows = app::menu_for(f.sim, session, f.options, false);
    for (const MenuRow& row : rows) {
        EXPECT_NE(row.verb, "Deploy")
            << "no pool under the cone: no Deploy anywhere, key " << row.key;
    }
}

TEST(ScavengerDeployPrompt, AGroupGetsNoDeployPromptInTheMenu) {
    Field f = make_field();
    ASSERT_EQ(f.row.move_into(f.sim, std::vector<UnitId>{f.scav_a, f.scav_b}, 2), RowMove::Moved);
    game::Session session{f.driven};
    std::vector<sim::Order> orders;
    session.frame(key_frame(input::kKeyF1 + 1), f.sim, f.options, orders);
    ASSERT_EQ(session.selection().size(), 2U);
    for (const MenuRow& row : app::menu_for(f.sim, session, f.options, false)) {
        EXPECT_NE(row.verb, "Deploy") << "key " << row.key;
    }
}

TEST(ScavengerDeployPrompt, SpaceSendsTheScavengerToThePoolAndEndsTheCommand) {
    Field f = make_field();
    Interaction player = select(f, f.scav_a);
    ASSERT_EQ(player.selection().size(), 1U);

    player.handle(key_frame(input::kKeySpace), f.sim, f.options);

    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, f.scav_a);
    ASSERT_EQ(orders.front().kind(), sim::OrderKind::Deploy);
    EXPECT_EQ(std::get<sim::orders::Deploy>(orders.front().payload).tile_x, kPoolX);
    EXPECT_EQ(std::get<sim::orders::Deploy>(orders.front().payload).tile_y, kPoolY);
    EXPECT_TRUE(player.selection().empty()) << "a finished command clears the selection";
}

TEST(ScavengerDeployPrompt, SpaceOutsideTheConeDeploysNothingAndSendsItThereInstead) {
    // Out of the cone the prompt reads `SPACE Go Here` (2026-11-03), and that is all SPACE does:
    // a move, never a deploy. What the menu does not offer, SPACE does not do.
    Field f = make_field();
    Interaction player = select(f, f.scav_a);
    f.options.camera.yaw = (kCone + 0.5F) * kRadiansPerDegree;
    player.handle(key_frame(input::kKeySpace), f.sim, f.options);
    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().kind(), sim::OrderKind::MoveTo);
    EXPECT_TRUE(player.selection().empty()) << "the command is done";
}

TEST(ScavengerDeployPrompt, TheOrderTheKeyGivesIsOneTheSimTakesAndTheScavengerThenDeploys) {
    Field f = make_field();
    Interaction player = select(f, f.scav_a);
    player.handle(key_frame(input::kKeySpace), f.sim, f.options);
    for (const sim::Order& order : player.take_orders()) {
        f.sim.enqueue(order);
    }
    ASSERT_EQ(f.sim.command_log().size(), 1U) << "the sim accepted it";
    for (std::uint32_t i = 0; i < 400; ++i) {
        f.sim.step();
    }
    EXPECT_EQ(f.sim.find(f.scav_a)->kind, UnitKind::DeployedScavenger);
}

// ====================================================================== the turret's commands

TEST(TurretCommands, TurretsPointedAtBareGroundAreOfferedTheDeployThere) {
    Field f = make_field();
    look_at_ground(f);
    const Pick picked = pick(f.sim, f.options, 640.0F, 360.0F);
    ASSERT_TRUE(picked.has_tile());
    ASSERT_FALSE(picked.has_unit());
    const std::optional<DeployOffer> one = offered(f, {f.turret_a});
    ASSERT_TRUE(one.has_value());
    EXPECT_EQ(one.value_or(DeployOffer{}).site, DeploySite::Spot);
    EXPECT_EQ(one.value_or(DeployOffer{}).tile_x, picked.tile_x);
    EXPECT_EQ(one.value_or(DeployOffer{}).tile_y, picked.tile_y);
    EXPECT_TRUE(offered(f, {f.turret_a, f.turret_b}).has_value()) << "a group of turrets too";
}

TEST(TurretCommands, NoGroundNoOfferAndNotForANonTurret) {
    Field f = make_field();
    look_at_ground(f);
    f.options.camera.pitch = 0.5F; // looking up at the sky, from well above the terrain
    ASSERT_FALSE(pick(f.sim, f.options, 640.0F, 360.0F).has_tile());
    EXPECT_FALSE(offered(f, {f.turret_a}).has_value()) << "the sky is not ground";
    look_at_ground(f);
    EXPECT_FALSE(offered(f, {f.turret_a, f.scav_a}).has_value()) << "a scavenger among them";
    EXPECT_FALSE(offered(f, {f.driven}).has_value());
    f.options.aim.reset();
    EXPECT_FALSE(offered(f, {f.turret_a}).has_value());
}

TEST(TurretCommands, AUnitUnderTheCrosshairIsNotBareGround) {
    Field f = make_field();
    // The enemy tank, dead ahead of a level camera.
    const sim::Unit* tank = f.sim.find(f.enemy);
    f.options.camera
        = Camera{static_cast<float>(tank->x.raw) / 65536.0F * kMetresPerTile,
                 ground_metres(kSeed, tank->x, tank->y) + 0.9F,
                 (static_cast<float>(tank->y.raw) / 65536.0F - 20.0F) * kMetresPerTile, 0.0F, 0.0F};
    ASSERT_TRUE(pick(f.sim, f.options, 640.0F, 360.0F).has_unit());
    EXPECT_FALSE(offered(f, {f.turret_a}).has_value());
}

TEST(TurretCommands, SpaceSendsEveryTurretToTheSpotAndEndsTheCommand) {
    Field f = make_field();
    ASSERT_EQ(f.row.move_into(f.sim, std::vector<UnitId>{f.turret_a, f.turret_b}, 4),
              RowMove::Moved);
    look_at_ground(f);
    Interaction player{f.driven};
    player.handle(key_frame(input::kKeyF1 + 3), f.sim, f.options);
    ASSERT_EQ(player.selection().size(), 2U);
    const Pick picked = pick(f.sim, f.options, 640.0F, 360.0F);

    player.handle(key_frame(input::kKeySpace), f.sim, f.options);

    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 2U);
    EXPECT_LT(orders.at(0).unit, orders.at(1).unit) << "ascending id, as every verb emits";
    for (const sim::Order& order : orders) {
        ASSERT_EQ(order.kind(), sim::OrderKind::Deploy);
        EXPECT_EQ(std::get<sim::orders::Deploy>(order.payload).tile_x, picked.tile_x);
        EXPECT_EQ(std::get<sim::orders::Deploy>(order.payload).tile_y, picked.tile_y);
    }
    EXPECT_TRUE(player.selection().empty());
}

// G199: what he reads on the order is the gun each turret will raise; any other kind as before.
TEST(TurretCommands, SpaceSaysWhichGunTheTurretWillRaise) {
    Field f = make_field();
    look_at_ground(f);
    Interaction player = select(f, f.turret_a);
    player.handle(key_frame(input::kKeySpace), f.sim, f.options);
    EXPECT_EQ(player.message(), "deploying the turretgun.");

    Field g = make_field();
    Interaction other = select(g, g.scav_a);
    other.handle(key_frame(input::kKeySpace), g.sim, g.options);
    EXPECT_EQ(other.message(), "deploying.");
}

TEST(TurretCommands, TheMenuOffersSpaceDeployOverGroundAndTheAttackWinsOverIt) {
    Field f = make_field();
    look_at_ground(f);
    game::Session session{f.driven};
    std::vector<sim::Order> orders;
    session.frame(key_frame(input::kKeyF1 + 3), f.sim, f.options, orders); // F4: turret A
    ASSERT_EQ(session.selection().size(), 1U);
    std::vector<MenuRow> rows = app::menu_for(f.sim, session, f.options, false);
    ASSERT_FALSE(rows.empty());
    EXPECT_EQ(rows.front().key, "SPACE");
    EXPECT_EQ(rows.front().verb, "Deploy");

    // Aimed at the hostile tank instead, the state row is the attack: it owns SPACE first.
    const sim::Unit* tank = f.sim.find(f.enemy);
    f.options.camera
        = Camera{static_cast<float>(tank->x.raw) / 65536.0F * kMetresPerTile,
                 ground_metres(kSeed, tank->x, tank->y) + 0.9F,
                 (static_cast<float>(tank->y.raw) / 65536.0F - 8.0F) * kMetresPerTile, 0.0F, 0.0F};
    rows = app::menu_for(f.sim, session, f.options, false);
    ASSERT_FALSE(rows.empty());
    EXPECT_EQ(rows.front().verb, "Attack");
}

TEST(TurretCommands, FollowMeSendsTheTurretsAfterTheDrivenCraft) {
    Field f = make_field();
    Interaction player = select(f, f.turret_a);
    ASSERT_EQ(player.selection().size(), 1U);
    player.handle(key_frame(input::kKey1), f.sim, f.options);
    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, f.turret_a);
    ASSERT_EQ(orders.front().kind(), sim::OrderKind::Follow);
    EXPECT_EQ(std::get<sim::orders::Follow>(orders.front().payload).target, f.driven);
    EXPECT_TRUE(player.selection().empty());
}

TEST(TurretCommands, TheUsualVehicleCommandsWorkOnATurretToo) {
    Field f = make_field();
    Interaction hold = select(f, f.turret_a);
    hold.handle(key_frame(input::kKey1 + 3), f.sim, f.options); // 4 Hold
    const std::vector<sim::Order> posted = hold.take_orders();
    ASSERT_EQ(posted.size(), 1U);
    EXPECT_EQ(posted.front().kind(), sim::OrderKind::GuardAt);

    Interaction recycle = select(f, f.turret_b);
    recycle.handle(key_frame(input::kKey0), f.sim, f.options); // 0 Recycle: no recycler here
    EXPECT_TRUE(recycle.take_orders().empty());
    EXPECT_EQ(recycle.message(), "There is no recycler to recycle at.");
}

TEST(TurretCommands, DefendSendsEachTurretAtTheNearestHostileItCanSee) {
    Field f = make_field();
    Interaction player = select(f, f.turret_a);
    player.handle(key_frame(input::kKey1 + 5), f.sim, f.options); // 6 Defend
    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, f.turret_a);
    ASSERT_EQ(orders.front().kind(), sim::OrderKind::Defend);
    EXPECT_EQ(std::get<sim::orders::Defend>(orders.front().payload).target, f.enemy);
    EXPECT_TRUE(player.selection().empty()) << "the command is done";
    for (const sim::Order& order : orders) {
        f.sim.enqueue(order);
    }
    EXPECT_EQ(f.sim.command_log().size(), 1U) << "and the sim takes it";
}

TEST(TurretCommands, DefendWithNoEnemyInSightIsRefusedAloud) {
    Field f = make_field();
    sim::Scenario scenario;
    scenario.seed = kSeed;
    scenario.spawns
        = {{UnitKind::Tank, Side::Player, 36, 44}, {UnitKind::Turret, Side::Player, 34, 50}};
    f.sim = sim::Sim::create(scenario);
    f.driven = f.sim.units()[0].id;
    f.options.driven_unit = f.driven;
    f.options.viewer_unit = f.driven;
    f.row.update(f.sim, Side::Player, 0);
    Interaction player = select(f, f.sim.units()[1].id);
    ASSERT_EQ(player.selection().size(), 1U);
    player.handle(key_frame(input::kKey1 + 5), f.sim, f.options);
    EXPECT_TRUE(player.take_orders().empty());
    EXPECT_EQ(player.message(), "no enemies within radar range.");
    EXPECT_EQ(player.selection().size(), 1U) << "a refusal keeps the selection";
}

TEST(TurretCommands, UndeployTakesDownADeployedTurretAndRefusesAPlainOne) {
    Field f = make_field();
    Interaction plain = select(f, f.turret_a);
    plain.handle(key_frame(input::kKey1 + 6), f.sim, f.options); // 7 Undeploy: nothing is deployed
    EXPECT_TRUE(plain.take_orders().empty());

    // Deploy turret B in the sim, then press 7 on it.
    f.sim.enqueue(
        sim::Order{f.turret_b, sim::orders::Deploy{f.sim.find(f.turret_b)->x.floor_int(),
                                                   f.sim.find(f.turret_b)->y.floor_int()}});
    for (std::uint32_t i = 0; i < sim::kTurretDeployTicks + 5; ++i) {
        f.sim.step();
    }
    ASSERT_EQ(f.sim.find(f.turret_b)->kind, UnitKind::DeployedTurret);
    f.row.update(f.sim, Side::Player, 0);
    Interaction standing = select(f, f.turret_b);
    ASSERT_EQ(standing.selection().size(), 1U) << "a deployed turret is still on its F key";
    standing.handle(key_frame(input::kKey1 + 6), f.sim, f.options);
    const std::vector<sim::Order> orders = standing.take_orders();
    ASSERT_EQ(orders.size(), 1U);
    EXPECT_EQ(orders.front().unit, f.turret_b);
    EXPECT_EQ(orders.front().kind(), sim::OrderKind::Undeploy);
    EXPECT_TRUE(standing.selection().empty());
}

TEST(TurretCommands, TheDeployedTurretKeepsItsIdAndItsFKeyThereAndBack) {
    // The kind changes BOTH WAYS for the first time, so the row must follow it: the same unit stays
    // on the same F key through plain -> deployed -> plain -> deployed.
    Field f = make_field();
    const auto slot_of = [&f](UnitId id) -> int {
        for (std::size_t slot = 0; slot < kRowSlots; ++slot) {
            const auto& units = f.row.slots.at(slot).units;
            if (std::find(units.begin(), units.end(), id) != units.end()) {
                return static_cast<int>(slot);
            }
        }
        return -1;
    };
    const int slot = slot_of(f.turret_a);
    ASSERT_GE(slot, static_cast<int>(kRowFirstGroup));
    const auto step = [&f](std::uint32_t ticks) {
        for (std::uint32_t i = 0; i < ticks; ++i) {
            f.sim.step();
        }
        f.row.update(f.sim, Side::Player, 0);
    };
    const int tx = f.sim.find(f.turret_a)->x.floor_int();
    const int ty = f.sim.find(f.turret_a)->y.floor_int();
    f.sim.enqueue(sim::Order{f.turret_a, sim::orders::Deploy{tx, ty}});
    step(sim::kTurretDeployTicks + 5);
    ASSERT_EQ(f.sim.find(f.turret_a)->kind, UnitKind::DeployedTurret);
    EXPECT_EQ(slot_of(f.turret_a), slot) << "deployed: same key";
    ASSERT_TRUE(read_slot(f.sim, f.row.slots.at(static_cast<std::size_t>(slot))).has_value());
    EXPECT_EQ(read_slot(f.sim, f.row.slots.at(static_cast<std::size_t>(slot)))
                  .value_or(SlotReading{})
                  .kind,
              UnitKind::DeployedTurret);

    f.sim.enqueue(sim::Order{f.turret_a, sim::orders::Undeploy{}});
    step(sim::kTurretUndeployTicks + 2);
    ASSERT_EQ(f.sim.find(f.turret_a)->kind, UnitKind::Turret);
    EXPECT_EQ(slot_of(f.turret_a), slot) << "and back: still the same key";
    EXPECT_EQ(read_slot(f.sim, f.row.slots.at(static_cast<std::size_t>(slot)))
                  .value_or(SlotReading{})
                  .kind,
              UnitKind::Turret);
    EXPECT_EQ(f.sim.find(f.turret_a)->id, f.turret_a);

    f.sim.enqueue(sim::Order{f.turret_a, sim::orders::Deploy{tx, ty}});
    step(sim::kTurretDeployTicks + 5);
    EXPECT_EQ(f.sim.find(f.turret_a)->kind, UnitKind::DeployedTurret);
    EXPECT_EQ(slot_of(f.turret_a), slot) << "round the loop and the key has not moved";
    // ...and no other key picked it up on the way.
    int holders = 0;
    for (const RowSlot& each : f.row.slots) {
        holders += static_cast<int>(std::count(each.units.begin(), each.units.end(), f.turret_a));
    }
    EXPECT_EQ(holders, 1);
}

TEST(TurretCommands, ADeployedTurretCanBeSelectedAndOrderedThroughItsKey) {
    Field f = make_field();
    f.sim.enqueue(
        sim::Order{f.turret_a, sim::orders::Deploy{f.sim.find(f.turret_a)->x.floor_int(),
                                                   f.sim.find(f.turret_a)->y.floor_int()}});
    for (std::uint32_t i = 0; i < sim::kTurretDeployTicks + 5; ++i) {
        f.sim.step();
    }
    f.row.update(f.sim, Side::Player, 0);
    Interaction player = select(f, f.turret_a);
    ASSERT_EQ(player.selection().size(), 1U);
    EXPECT_EQ(menu_subject_of(f.sim, player.selection().units()), MenuSubject::Turret);
    player.handle(key_frame(input::kKey1), f.sim,
                  f.options); // Follow Me: it undeploys, then follows
    ASSERT_EQ(player.take_orders().size(), 1U);
}

// ======================================================================= the verbs, in cmd::

TEST(TurretCommands, TheCmdVerbsEmitOneOrderPerUnitInAscendingIdOrder) {
    const std::vector<UnitId> roster{UnitId{7}, UnitId{3}};
    const std::vector<sim::Order> deploy = cmd::deploy(roster, 12, 34);
    ASSERT_EQ(deploy.size(), 2U);
    EXPECT_EQ(deploy.at(0).unit.value, 3U);
    EXPECT_EQ(std::get<sim::orders::Deploy>(deploy.at(0).payload).tile_x, 12);
    EXPECT_EQ(std::get<sim::orders::Deploy>(deploy.at(0).payload).tile_y, 34);
    const std::vector<sim::Order> defend = cmd::defend(roster, UnitId{9});
    ASSERT_EQ(defend.size(), 2U);
    EXPECT_EQ(std::get<sim::orders::Defend>(defend.at(1).payload).target.value, 9U);
    EXPECT_EQ(cmd::undeploy(roster).size(), 2U);
}

TEST(TurretCommands, TheCmdVerbsDropAnImpossibleOrderRatherThanRepairIt) {
    const std::vector<UnitId> roster{UnitId{3}};
    EXPECT_TRUE(cmd::deploy(roster, -1, 5).empty());
    EXPECT_TRUE(cmd::deploy(roster, 5, sim::kMapTiles).empty());
    EXPECT_TRUE(cmd::defend(roster, UnitId{}).empty());
}

// ============================================== the white line from SPACE Deploy to the pool

namespace {

[[nodiscard]] std::vector<MenuRow> deploy_rows() {
    MenuInput in;
    in.subject = MenuSubject::Harvester;
    in.deploy = true;
    return menu_rows(in);
}

/// The vertices the deploy line added to a scene: the scene with the option, less the same scene
/// without, found as the run from the first vertex that differs.
[[nodiscard]] std::vector<SceneVertex> added_by_deploy_line(const Field& f,
                                                            const std::vector<MenuRow>& rows,
                                                            std::optional<DeployLineTarget> to) {
    SceneOptions options = f.options;
    options.show_menu = true;
    options.menu = &rows;
    const Scene base = build_scene(f.sim, options);
    options.deploy_pool = to;
    const Scene with = build_scene(f.sim, options);
    std::vector<SceneVertex> added;
    if (with.vertices.size() < base.vertices.size()) {
        ADD_FAILURE() << "the line removed geometry";
        return added;
    }
    const auto same = [](const SceneVertex& a, const SceneVertex& b) {
        return a.position == b.position && a.colour == b.colour && a.alpha == b.alpha;
    };
    std::size_t first = 0;
    while (first < base.vertices.size() && same(base.vertices.at(first), with.vertices.at(first))) {
        ++first;
    }
    for (std::size_t i = first; i < first + (with.vertices.size() - base.vertices.size()); ++i) {
        added.push_back(with.vertices.at(i));
    }
    return added;
}

[[nodiscard]] std::array<float, 2> pixel_of(const SceneOptions& options, const SceneVertex& v) {
    const Projected p
        = project(options.camera, options.extent, v.position[0], v.position[1], v.position[2]);
    return {p.x, p.y};
}

/// A session whose selection is `id`, reached through its F key the way the player does.
[[nodiscard]] game::Session session_selecting(Field& f, UnitId id) {
    game::Session session{f.driven};
    std::vector<sim::Order> orders;
    for (std::size_t slot = kRowFirstGroup; slot < kRowSlots; ++slot) {
        const auto& units = f.row.slots.at(slot).units;
        if (std::find(units.begin(), units.end(), id) != units.end()) {
            session.frame(
                key_frame(input::kKeyF1 + static_cast<std::int32_t>(slot - kRowFirstGroup)), f.sim,
                f.options, orders);
            break;
        }
    }
    return session;
}

} // namespace

TEST(DeployLine, AThinWhiteLineRunsFromTheSpaceDeployRowToTheCentreOfThePool) {
    Field f = make_field();
    const std::vector<MenuRow> rows = deploy_rows();
    const std::vector<SceneVertex> added
        = added_by_deploy_line(f, rows, DeployLineTarget{kPoolX, kPoolY});
    ASSERT_EQ(added.size(), 6U) << "one slanted quad, and nothing else";
    for (const SceneVertex& v : added) {
        EXPECT_EQ(v.colour, kDeployLineInk) << "white";
    }
    // emit_quad's winding: a b c, a c d. a and d are the start edge, b and c the end edge.
    const std::array<float, 2> a = pixel_of(f.options, added.at(0));
    const std::array<float, 2> b = pixel_of(f.options, added.at(1));
    const std::array<float, 2> c = pixel_of(f.options, added.at(2));
    const std::array<float, 2> d = pixel_of(f.options, added.at(5));
    const std::array<float, 2> start{(a.at(0) + d.at(0)) * 0.5F, (a.at(1) + d.at(1)) * 0.5F};
    const std::array<float, 2> end{(b.at(0) + c.at(0)) * 0.5F, (b.at(1) + c.at(1)) * 0.5F};

    const float px = static_cast<float>(f.options.extent.height) / 720.0F;
    const MenuLayout layout = menu_layout(rows, 6.0F * px, kMenuTopPixels * px, 2.0F * px);
    const std::array<float, 2> origin = attack_line_origin(layout);
    EXPECT_NEAR(start.at(0), origin.at(0), 0.05F) << "it leaves the SPACE Deploy bar's right edge";
    EXPECT_NEAR(start.at(1), origin.at(1), 0.05F) << "at the bar's vertical middle";

    const float tile_x = static_cast<float>(kPoolX) + 0.5F;
    const float tile_y = static_cast<float>(kPoolY) + 0.5F;
    const Projected centre = project(f.options.camera, f.options.extent, tile_x * kMetresPerTile,
                                     ground_metres(kSeed, tile_x, tile_y), tile_y * kMetresPerTile);
    EXPECT_NEAR(end.at(0), centre.x, 0.05F) << "and ends on the pool's centre";
    EXPECT_NEAR(end.at(1), centre.y, 0.05F);
    // A literal, not the constant: one pixel at 720 is what "thin" was ruled to be, and a test
    // that read the constant back could not fail when the constant changed.
    EXPECT_NEAR(std::hypot(a.at(0) - d.at(0), a.at(1) - d.at(1)), 1.0F * px, 0.05F)
        << "thin: one pixel, half the menu's own leader";
}

TEST(DeployLine, ThereIsNoLineWithoutAPoolOrWithoutTheDeployRow) {
    Field f = make_field();
    EXPECT_TRUE(added_by_deploy_line(f, deploy_rows(), std::nullopt).empty()) << "no pool offered";
    MenuInput in;
    in.subject = MenuSubject::Harvester; // SPACE with no verb of its own
    EXPECT_TRUE(added_by_deploy_line(f, menu_rows(in), DeployLineTarget{kPoolX, kPoolY}).empty())
        << "a line never points from a menu that is not offering the deploy";
}

TEST(DeployLine, TheAppNamesThePoolExactlyWhenTheDeployPromptShows) {
    Field f = make_field();
    game::Session session = session_selecting(f, f.scav_a);
    ASSERT_EQ(session.selection().size(), 1U);
    const std::optional<DeployLineTarget> target
        = app::deploy_line_target(f.sim, session, f.options);
    ASSERT_TRUE(target.has_value());
    EXPECT_EQ(target.value_or(DeployLineTarget{}).tile_x, kPoolX);
    EXPECT_EQ(target.value_or(DeployLineTarget{}).tile_y, kPoolY);
    EXPECT_EQ(app::menu_for(f.sim, session, f.options, false).front().verb, "Deploy");

    f.options.camera.yaw = (kCone + 0.5F) * kRadiansPerDegree;
    EXPECT_FALSE(app::deploy_line_target(f.sim, session, f.options).has_value())
        << "out of the cone the prompt goes, and the line with it";
}

TEST(DeployLine, TurretsDeployingOnBareGroundGetTheLineToTheSpot) {
    // G79: Harri, "when I tell a turret to go to a spot there is no white line". SPACE Deploy over
    // bare ground IS the turret's go-to order, so its white line runs to the tile it would crawl
    // to.
    Field f = make_field();
    look_at_ground(f);
    game::Session session = session_selecting(f, f.turret_a);
    ASSERT_EQ(session.selection().size(), 1U);
    EXPECT_EQ(app::menu_for(f.sim, session, f.options, false).front().verb, "Deploy");
    const std::optional<DeployOffer> offer
        = deploy_offer(f.sim, f.options, session.selection().units(), f.driven);
    ASSERT_TRUE(offer.has_value());
    ASSERT_EQ(offer.value_or(DeployOffer{}).site, DeploySite::Spot);
    const std::optional<DeployLineTarget> line = app::deploy_line_target(f.sim, session, f.options);
    ASSERT_TRUE(line.has_value()) << "the prompt shows, so the line does";
    EXPECT_EQ(line.value_or(DeployLineTarget{}).tile_x, offer.value_or(DeployOffer{}).tile_x)
        << "the tile SPACE would send it to, and no other";
    EXPECT_EQ(line.value_or(DeployLineTarget{}).tile_y, offer.value_or(DeployOffer{}).tile_y);
}

TEST(DeployLine, ALoneScavengerPointingAtAPoolIsOfferedDeployNeverGoHere) {
    Field f = make_field();
    EXPECT_FALSE(
        go_here_offer(f.sim, f.options, std::vector<UnitId>{f.scav_a}, f.driven).has_value())
        << "the pool is the deploy's, so Go Here steps aside";
}

// ============================================ the white line from SPACE Go Here to the ground

namespace {

[[nodiscard]] std::vector<MenuRow> go_here_rows() {
    MenuInput in;
    in.subject = MenuSubject::Vehicle;
    in.go_here = true;
    return menu_rows(in);
}

/// The vertices a scene gains when `set` fills one of its leader options: the same run-from-the-
/// first-difference reading `added_by_deploy_line` takes, for any option.
template <typename Set>
[[nodiscard]] std::vector<SceneVertex>
added_by_leader(const Field& f, const std::vector<MenuRow>& rows, const Set& set) {
    SceneOptions options = f.options;
    options.show_menu = true;
    options.menu = &rows;
    const Scene base = build_scene(f.sim, options);
    set(options);
    const Scene with = build_scene(f.sim, options);
    std::vector<SceneVertex> added;
    if (with.vertices.size() < base.vertices.size()) {
        ADD_FAILURE() << "the line removed geometry";
        return added;
    }
    const auto same = [](const SceneVertex& a, const SceneVertex& b) {
        return a.position == b.position && a.colour == b.colour && a.alpha == b.alpha;
    };
    std::size_t first = 0;
    while (first < base.vertices.size() && same(base.vertices.at(first), with.vertices.at(first))) {
        ++first;
    }
    for (std::size_t i = first; i < first + (with.vertices.size() - base.vertices.size()); ++i) {
        added.push_back(with.vertices.at(i));
    }
    return added;
}

} // namespace

TEST(GoHereLine, AThinWhiteLineRunsFromTheSpaceGoHereRowToTheSpotOnTheGround) {
    // Harri, round 10 (2026-11-05): "a white line from SPACE Go Here to the spot on the ground",
    // the Deploy line's own white, one pixel wide at 720, to the middle of the tile SPACE sends
    // the selection to.
    Field f = make_field();
    const std::vector<MenuRow> rows = go_here_rows();
    ASSERT_EQ(rows.front().verb, "Go Here");
    constexpr int kSpotX = 44;
    constexpr int kSpotY = 52;
    const std::vector<SceneVertex> added = added_by_leader(
        f, rows, [](SceneOptions& o) { o.go_here_spot = DeployLineTarget{kSpotX, kSpotY}; });
    ASSERT_EQ(added.size(), 6U) << "one slanted quad, and nothing else";
    for (const SceneVertex& v : added) {
        EXPECT_EQ(v.colour, (std::array<float, 3>{1.0F, 1.0F, 1.0F})) << "white";
    }
    const std::array<float, 2> a = pixel_of(f.options, added.at(0));
    const std::array<float, 2> b = pixel_of(f.options, added.at(1));
    const std::array<float, 2> c = pixel_of(f.options, added.at(2));
    const std::array<float, 2> d = pixel_of(f.options, added.at(5));
    const std::array<float, 2> start{(a.at(0) + d.at(0)) * 0.5F, (a.at(1) + d.at(1)) * 0.5F};
    const std::array<float, 2> end{(b.at(0) + c.at(0)) * 0.5F, (b.at(1) + c.at(1)) * 0.5F};

    const float px = static_cast<float>(f.options.extent.height) / 720.0F;
    const MenuLayout layout = menu_layout(rows, 6.0F * px, kMenuTopPixels * px, 2.0F * px);
    const std::array<float, 2> origin = attack_line_origin(layout);
    EXPECT_NEAR(start.at(0), origin.at(0), 0.05F) << "it leaves the SPACE Go Here bar's right edge";
    EXPECT_NEAR(start.at(1), origin.at(1), 0.05F) << "at the bar's vertical middle";
    const float tile_x = static_cast<float>(kSpotX) + 0.5F;
    const float tile_y = static_cast<float>(kSpotY) + 0.5F;
    const Projected centre = project(f.options.camera, f.options.extent, tile_x * kMetresPerTile,
                                     ground_metres(kSeed, tile_x, tile_y), tile_y * kMetresPerTile);
    EXPECT_NEAR(end.at(0), centre.x, 0.05F) << "and ends on the spot's middle";
    EXPECT_NEAR(end.at(1), centre.y, 0.05F);
    EXPECT_NEAR(std::hypot(a.at(0) - d.at(0), a.at(1) - d.at(1)), 1.0F * px, 0.05F)
        << "thin: one pixel";
}

TEST(GoHereLine, ThereIsNoLineWithoutASpotOrOutsideTheGoHereRow) {
    Field f = make_field();
    const auto spot = [](SceneOptions& o) { o.go_here_spot = DeployLineTarget{44, 52}; };
    EXPECT_TRUE(added_by_leader(f, go_here_rows(), [](SceneOptions&) {}).empty())
        << "no spot offered";
    EXPECT_TRUE(added_by_leader(f, deploy_rows(), spot).empty())
        << "a line never points from a menu that is offering the deploy";
    MenuInput in;
    in.subject = MenuSubject::Vehicle; // SPACE with no verb of its own
    EXPECT_TRUE(added_by_leader(f, menu_rows(in), spot).empty()) << "nor from one with no SPACE";
    EXPECT_TRUE(added_by_leader(f, go_here_rows(),
                                [](SceneOptions& o) { o.deploy_pool = DeployLineTarget{44, 52}; })
                    .empty())
        << "the pool's own option is the Deploy row's alone";
}

TEST(GoHereLine, TheAppNamesTheSpotExactlyWhenTheGoHerePromptShows) {
    Field f = make_field();
    look_at_ground(f);
    game::Session session = session_selecting(f, f.scav_a);
    ASSERT_EQ(session.selection().size(), 1U);
    ASSERT_EQ(app::menu_for(f.sim, session, f.options, false).front().verb, "Go Here");
    const std::optional<GoHereOffer> offer
        = go_here_offer(f.sim, f.options, session.selection().units(), f.driven);
    ASSERT_TRUE(offer.has_value());
    const std::optional<DeployLineTarget> spot
        = app::go_here_line_target(f.sim, session, f.options);
    ASSERT_TRUE(spot.has_value());
    EXPECT_EQ(spot.value_or(DeployLineTarget{}).tile_x, offer.value_or(GoHereOffer{}).tile_x)
        << "the tile SPACE would send it to, and no other";
    EXPECT_EQ(spot.value_or(DeployLineTarget{}).tile_y, offer.value_or(GoHereOffer{}).tile_y);

    f.options.aim.reset();
    EXPECT_NE(app::menu_for(f.sim, session, f.options, false).front().verb, "Go Here");
    EXPECT_FALSE(app::go_here_line_target(f.sim, session, f.options).has_value())
        << "no crosshair: the prompt goes, and the line with it";
}

TEST(GoHereLine, ThereIsNoSpotWhereTheDeployOrTheAttackOwnsSpace) {
    Field f = make_field();
    game::Session scavenger = session_selecting(f, f.scav_a);
    ASSERT_EQ(app::menu_for(f.sim, scavenger, f.options, false).front().verb, "Deploy")
        << "the rig points at the pool";
    EXPECT_FALSE(app::go_here_line_target(f.sim, scavenger, f.options).has_value())
        << "the pool is the deploy's, so Go Here steps aside, line and all";
    game::Session nobody{f.driven};
    look_at_ground(f);
    EXPECT_FALSE(app::go_here_line_target(f.sim, nobody, f.options).has_value())
        << "nothing selected, nothing to send";
}

// ============================================ the white line from SPACE GET NAV to the spot

namespace {

[[nodiscard]] std::vector<MenuRow> get_nav_rows(const Field& f, int tile_x, int tile_y) {
    const NavMarks marks;
    return nav_menu_rows(NavState::Placing, marks, NavAim{tile_x, tile_y, 10}, f.options.camera);
}

} // namespace

TEST(GetNavLine, AThinWhiteLineRunsFromTheSpaceGetNavRowToTheSpotTheBeaconWouldGo) {
    // Harri, round 12: "a thin white line going to the spot where the nav beacon would go" -- the
    // Deploy and Go Here lines' own white, one pixel at 720, leaving the state row where they do.
    Field f = make_field();
    constexpr int kSpotX = 44;
    constexpr int kSpotY = 52;
    const std::vector<MenuRow> rows = get_nav_rows(f, kSpotX, kSpotY);
    ASSERT_EQ(rows.size(), 1U);
    ASSERT_EQ(rows.front().verb, kVerbGetNav);
    const std::vector<SceneVertex> added = added_by_leader(
        f, rows, [](SceneOptions& o) { o.nav_spot = DeployLineTarget{kSpotX, kSpotY}; });
    ASSERT_EQ(added.size(), 6U) << "one slanted quad, and nothing else";
    for (const SceneVertex& v : added) {
        EXPECT_EQ(v.colour, (std::array<float, 3>{1.0F, 1.0F, 1.0F})) << "white";
    }
    const std::array<float, 2> a = pixel_of(f.options, added.at(0));
    const std::array<float, 2> b = pixel_of(f.options, added.at(1));
    const std::array<float, 2> c = pixel_of(f.options, added.at(2));
    const std::array<float, 2> d = pixel_of(f.options, added.at(5));
    const std::array<float, 2> start{(a.at(0) + d.at(0)) * 0.5F, (a.at(1) + d.at(1)) * 0.5F};
    const std::array<float, 2> end{(b.at(0) + c.at(0)) * 0.5F, (b.at(1) + c.at(1)) * 0.5F};
    const float px = static_cast<float>(f.options.extent.height) / 720.0F;
    const MenuLayout layout = menu_layout(rows, 6.0F * px, kMenuTopPixels * px, 2.0F * px);
    const std::array<float, 2> origin = attack_line_origin(layout);
    EXPECT_NEAR(start.at(0), origin.at(0), 0.05F);
    EXPECT_NEAR(start.at(1), origin.at(1), 0.05F);
    const float tile_x = static_cast<float>(kSpotX) + 0.5F;
    const float tile_y = static_cast<float>(kSpotY) + 0.5F;
    const Projected centre = project(f.options.camera, f.options.extent, tile_x * kMetresPerTile,
                                     ground_metres(kSeed, tile_x, tile_y), tile_y * kMetresPerTile);
    EXPECT_NEAR(end.at(0), centre.x, 0.05F);
    EXPECT_NEAR(end.at(1), centre.y, 0.05F);
    EXPECT_NEAR(std::hypot(a.at(0) - d.at(0), a.at(1) - d.at(1)), 1.0F * px, 0.05F);
}

TEST(GetNavLine, ThereIsNoLineWithoutASpotOrOutsideTheGetNavRow) {
    Field f = make_field();
    const auto spot = [](SceneOptions& o) { o.nav_spot = DeployLineTarget{44, 52}; };
    EXPECT_TRUE(added_by_leader(f, get_nav_rows(f, 44, 52), [](SceneOptions&) {}).empty());
    EXPECT_TRUE(added_by_leader(f, go_here_rows(), spot).empty())
        << "not from a menu offering Go Here";
    EXPECT_TRUE(added_by_leader(f, get_nav_rows(f, 44, 52),
                                [](SceneOptions& o) { o.go_here_spot = DeployLineTarget{44, 52}; })
                    .empty())
        << "Go Here's own option is not this row's";
}

TEST(GetNavLine, TheAppNamesTheSpotExactlyWhileTheRowIsOffered) {
    Field f = make_field();
    const NavMarks marks;
    const NavAim on{31, 47, 9};
    const std::optional<DeployLineTarget> spot = app::nav_line_target(NavState::Placing, on);
    ASSERT_TRUE(spot.has_value());
    EXPECT_EQ(spot.value_or(DeployLineTarget{}).tile_x, 31) << "the tile SPACE would mark";
    EXPECT_EQ(spot.value_or(DeployLineTarget{}).tile_y, 47);
    ASSERT_EQ(nav_menu_rows(NavState::Placing, marks, on, f.options.camera).size(), 1U);

    const NavAim off{};
    EXPECT_TRUE(nav_menu_rows(NavState::Placing, marks, off, f.options.camera).empty());
    EXPECT_FALSE(app::nav_line_target(NavState::Placing, off).has_value())
        << "reticle off the ground: no row, no line";
    EXPECT_FALSE(app::nav_line_target(NavState::Closed, on).has_value());
    EXPECT_FALSE(app::nav_line_target(NavState::Menu, on).has_value());
}

} // namespace
} // namespace protekt::game

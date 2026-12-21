// G122: WHERE THE BOUNCER LANDED. A bouncer that comes to rest leaves a tiny yellow dot on the
// radar for six seconds. Display only: the dot is remembered by the radar's own presentation state
// from what the sim already publishes (`Sim::projectiles()`), and nothing here is hashed.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

namespace {

using protekt::game::BouncerRest;
using protekt::game::Extent;
using protekt::game::kBouncerRestHoldTicks;
using protekt::game::kBouncerRestSlots;
using protekt::game::radar_marks;
using protekt::game::radar_panel;
using protekt::game::radar_rests;
using protekt::game::RadarActivity;
using protekt::game::RadarMark;
using protekt::game::RadarTone;
using protekt::sim::Fixed;
using protekt::sim::Projectile;
using protekt::sim::Round;
using protekt::sim::Side;
using protekt::sim::Tick;
using protekt::sim::Unit;
using protekt::sim::UnitId;

/// A bouncer on the step it came to rest: resting, and `rested` still 0 (the next step makes it 1).
Projectile resting_at(int tile_x, int tile_y, Side side = Side::Player, std::uint32_t rested = 0) {
    Projectile bolt{};
    bolt.x = Fixed::from_raw((tile_x * Fixed::kOne) + (Fixed::kOne / 2));
    bolt.y = Fixed::from_raw((tile_y * Fixed::kOne) + (Fixed::kOne / 2));
    bolt.side = side;
    bolt.round = Round::Bounce;
    bolt.resting = true;
    bolt.rested = rested;
    return bolt;
}

void observe(RadarActivity& radar, const std::vector<Projectile>& bolts, Side side, Tick tick) {
    radar.observe_rests(bolts, side, tick);
}

TEST(BouncerRestDot, ARestEventAtATileMakesExactlyOneDotAtThatTile) {
    RadarActivity radar;
    observe(radar, {resting_at(70, 33)}, Side::Player, 100);
    const std::vector<BouncerRest> dots = radar.rests(100);
    ASSERT_EQ(dots.size(), 1U);
    EXPECT_EQ(dots.front().tile_x, 70);
    EXPECT_EQ(dots.front().tile_y, 33);
    EXPECT_EQ(dots.front().tick, 100U);
}

TEST(BouncerRestDot, ABouncerThatHasBeenSpinningForAWhileIsNotANewRest) {
    // Only the step it STOPS on counts (rested == 0), so a spinning bouncer seen on every later
    // step does not re-mark itself, and a flying one is not a rest at all.
    RadarActivity radar;
    observe(radar, {resting_at(70, 33, Side::Player, 1)}, Side::Player, 101);
    Projectile flying = resting_at(71, 33);
    flying.resting = false;
    observe(radar, {flying}, Side::Player, 102);
    EXPECT_TRUE(radar.rests(102).empty());
}

TEST(BouncerRestDot, ACommonShellThatStoppedIsNoBouncer) {
    RadarActivity radar;
    Projectile shell = resting_at(70, 33);
    shell.round = Round::Contact;
    observe(radar, {shell}, Side::Player, 100);
    EXPECT_TRUE(radar.rests(100).empty());
}

TEST(BouncerRestDot, TheDotIsPresentBeforeTheExpiryAndGoneAtIt) {
    RadarActivity radar;
    observe(radar, {resting_at(70, 33)}, Side::Player, 100);
    EXPECT_EQ(kBouncerRestHoldTicks, 6 * protekt::sim::kTicksPerSecond) << "six seconds";
    EXPECT_EQ(radar.rests(100).size(), 1U);
    EXPECT_EQ(radar.rests(100 + kBouncerRestHoldTicks - 1).size(), 1U) << "the last tick it holds";
    EXPECT_TRUE(radar.rests(100 + kBouncerRestHoldTicks).empty()) << "forgotten after six seconds";
}

TEST(BouncerRestDot, AnEnemyBouncerMakesNone) {
    RadarActivity radar;
    observe(radar, {resting_at(70, 33, Side::Enemy)}, Side::Player, 100);
    EXPECT_TRUE(radar.rests(100).empty()) << "an enemy landing is not his to see for free";
}

TEST(BouncerRestDot, TheRingKeepsItsBoundUnderABurstAndKeepsTheNewest) {
    RadarActivity radar;
    std::vector<Projectile> burst;
    const int count = static_cast<int>(kBouncerRestSlots) * 3;
    burst.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        burst.push_back(resting_at(10 + i, 20));
    }
    observe(radar, burst, Side::Player, 200);
    const std::vector<BouncerRest> dots = radar.rests(200);
    ASSERT_EQ(dots.size(), kBouncerRestSlots) << "a burst cannot grow the list";
    EXPECT_EQ(dots.front().tile_x, 10 + count - static_cast<int>(kBouncerRestSlots))
        << "the oldest are the ones dropped";
    EXPECT_EQ(dots.back().tile_x, 10 + count - 1);
}

// --- the seam: a real flight ---------------------------------------------------------------------

TEST(BouncerRestDot, ARealFlightRestsOnExactlyOneStepAndThatStepMarksItsTile) {
    constexpr std::uint64_t kSeed = 42;
    Unit shooter{};
    shooter.id = UnitId{1};
    shooter.kind = protekt::sim::UnitKind::Tank;
    shooter.side = Side::Player;
    shooter.alive = true;
    shooter.x = Fixed::from_int(60);
    shooter.y = Fixed::from_int(60);
    std::vector<Unit> units{shooter};
    std::vector<Projectile> shells{
        protekt::sim::launch_lob(shooter, Fixed::from_int(1), Fixed::zero(),
                                 Fixed::from_raw(static_cast<std::int32_t>(Fixed::kOne * 0.8)),
                                 UnitId{}, 0, kSeed, Round::Bounce)};
    std::vector<protekt::sim::Impact> impacts;
    RadarActivity radar;
    int rest_steps = 0;
    Tick marked_at = 0;
    for (Tick tick = 1; tick < 1000 && !shells.empty(); ++tick) {
        protekt::sim::advance_projectiles(shells, units, impacts, kSeed);
        const std::size_t before = radar.rests(tick).size();
        radar.observe_rests(shells, Side::Player, tick);
        if (radar.rests(tick).size() != before) {
            ++rest_steps;
            marked_at = tick;
            ASSERT_FALSE(shells.empty());
            const std::vector<BouncerRest> dots = radar.rests(tick);
            EXPECT_EQ(dots.back().tile_x, static_cast<int>(shells.front().x.raw >> 16));
            EXPECT_EQ(dots.back().tile_y, static_cast<int>(shells.front().y.raw >> 16));
        }
    }
    EXPECT_EQ(rest_steps, 1) << "it rests once, and the dot is made once (last at " << marked_at
                             << ")";
    EXPECT_TRUE(shells.empty()) << "and the bouncer itself vanishes after its rest";
}

// --- the radar draws it -------------------------------------------------------------------------

std::vector<Unit> viewer_alone() {
    Unit viewer{};
    viewer.id = UnitId{1};
    viewer.kind = protekt::sim::UnitKind::Tank;
    viewer.side = Side::Player;
    viewer.alive = true;
    viewer.x = Fixed::from_raw((100 * Fixed::kOne) + (Fixed::kOne / 2)); // the middle of tile 100
    viewer.y = Fixed::from_raw((100 * Fixed::kOne) + (Fixed::kOne / 2));
    return {viewer};
}

TEST(BouncerRestDot, TheRadarMarkIsTinyYellowAndWhereAUnitOnThatTileWouldBe) {
    const std::vector<Unit> units = viewer_alone();
    const protekt::game::RadarPanel panel = radar_panel(Extent{1280, 720});
    const std::array<BouncerRest, 1> dots{BouncerRest{100, 120, 5}};
    const std::vector<RadarMark> marks = radar_rests(dots, units, UnitId{1}, 0.0F, panel);
    ASSERT_EQ(marks.size(), 1U);
    EXPECT_EQ(marks.front().tone, RadarTone::Rest);
    // Twenty tiles dead ahead: straight up from the middle of the panel.
    EXPECT_NEAR(marks.front().px, panel.width * 0.5F, 0.5F);
    EXPECT_LT(marks.front().py, panel.height * 0.5F);
    // Smaller than the smallest unit blip, so it cannot be mistaken for one.
    Unit other = units.front();
    other.id = UnitId{2};
    other.side = Side::Enemy;
    other.y = Fixed::from_int(110);
    const std::vector<Unit> both{units.front(), other};
    const std::vector<RadarMark> blips = radar_marks(both, UnitId{1}, 0.0F, panel);
    ASSERT_EQ(blips.size(), 2U);
    EXPECT_LT(marks.front().half, blips.at(1).half);
    // Outside the radar's reach it is not drawn at all.
    const std::array<BouncerRest, 1> far{
        BouncerRest{100, 100 + protekt::game::kRadarRadiusTiles + 5, 5}};
    EXPECT_TRUE(radar_rests(far, units, UnitId{1}, 0.0F, panel).empty());
    EXPECT_TRUE(radar_rests(dots, units, UnitId{}, 0.0F, panel).empty()) << "no viewer, no centre";
}

TEST(BouncerRestDot, TheSceneDrawsOneYellowQuadForOneDotAndNothingElseChanges) {
    const auto sim = protekt::sim::Sim::create(protekt::sim::skirmish(42));
    UnitId player{};
    for (const Unit& unit : sim.units()) {
        if (unit.side == Side::Player && unit.kind == protekt::sim::UnitKind::Tank) {
            player = unit.id;
            break;
        }
    }
    const Unit* viewer = sim.find(player);
    ASSERT_NE(viewer, nullptr);
    protekt::game::SceneOptions options;
    options.seed = 42;
    options.radius_tiles = 8;
    options.camera.x = static_cast<float>(viewer->x.raw) / static_cast<float>(Fixed::kOne);
    options.camera.z = static_cast<float>(viewer->y.raw) / static_cast<float>(Fixed::kOne);
    options.camera.y = 8.0F;
    options.show_ship_gauge = false;
    options.show_ledger = false;
    options.viewer_unit = player;

    RadarActivity none;
    options.radar_activity = &none;
    const protekt::game::Scene before = protekt::game::build_scene(sim, options);

    RadarActivity with_dot;
    const int tile_x = static_cast<int>(viewer->x.raw / Fixed::kOne) + 3;
    const int tile_y = static_cast<int>(viewer->y.raw / Fixed::kOne) + 4;
    with_dot.observe_rests(std::vector<Projectile>{resting_at(tile_x, tile_y)}, Side::Player,
                           sim.tick());
    options.radar_activity = &with_dot;
    const protekt::game::Scene after = protekt::game::build_scene(sim, options);

    ASSERT_EQ(after.vertices.size(), before.vertices.size() + 6U) << "one quad, six vertices";
    // The dot is drawn LAST of the marks, so it never hides a blip: find the new yellow quad.
    const auto is_yellow = [](const protekt::game::SceneVertex& v) {
        return v.colour.at(0) > 0.9F && v.colour.at(1) > 0.8F && v.colour.at(2) < 0.3F;
    };
    const auto yellow = [&](const protekt::game::Scene& scene) {
        return std::count_if(scene.vertices.begin(), scene.vertices.end(), is_yellow);
    };
    EXPECT_EQ(yellow(before), 0) << "nothing on the radar is yellow today";
    EXPECT_EQ(yellow(after), 6);
}

} // namespace

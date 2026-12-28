// The radar: what it shows near you, and -- the part that matters -- what it refuses to show.
//
// These are pure geometry over a span of units, so they run anywhere, with no sim and no display.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp" // kMetresPerTile and height_metres: what a metre is, in tiles
#include "protekt/sim/sim.hpp"

namespace {

using protekt::game::Extent;
using protekt::game::kRadarAspect;
using protekt::game::kRadarBlipFadeTicks;
using protekt::game::kRadarElevationRadians;
using protekt::game::kRadarRadiusTiles;
using protekt::game::kRadarSweepIntervalTicks;
using protekt::game::kScoutRadarRadiusTiles;
using protekt::game::radar_blip_alpha;
using protekt::game::radar_compass;
using protekt::game::radar_detect;
using protekt::game::radar_detections;
using protekt::game::radar_litter;
using protekt::game::radar_marks;
using protekt::game::radar_panel;
using protekt::game::radar_pools;
using protekt::game::radar_project;
using protekt::game::radar_sweeping;
using protekt::game::RadarDetection;
using protekt::game::RadarLetter;
using protekt::game::RadarMark;
using protekt::game::RadarPanel;
using protekt::game::RadarPoint;
using protekt::game::RadarShape;
using protekt::game::RadarTone;
using protekt::game::viewer_radar_radius;
using protekt::sim::Fixed;
using protekt::sim::Scenario;
using protekt::sim::Side;
using protekt::sim::Sim;
using protekt::sim::Spawn;
using protekt::sim::Unit;
using protekt::sim::UnitId;
using protekt::sim::UnitKind;

constexpr float kTolerance = 0.01F;

Unit unit_at(std::uint32_t id, float tile_x, float tile_y, Side side,
             UnitKind kind = UnitKind::Tank) {
    Unit u{};
    u.id = UnitId{id};
    u.kind = kind;
    u.side = side;
    u.x.raw = static_cast<std::int32_t>(tile_x * static_cast<float>(Fixed::kOne));
    u.y.raw = static_cast<std::int32_t>(tile_y * static_cast<float>(Fixed::kOne));
    u.alive = true;
    return u;
}

/// The viewer sits at the origin of a tidy little world, so every offset below reads as a compass
/// direction rather than as arithmetic.
constexpr float kViewerTile = 100.0F;

std::vector<Unit> with_viewer(std::vector<Unit> others, UnitKind viewer_kind = UnitKind::Tank) {
    std::vector<Unit> units;
    units.push_back(unit_at(1, kViewerTile, kViewerTile, Side::Player, viewer_kind));
    for (Unit& u : others) {
        u.x.raw += static_cast<std::int32_t>(kViewerTile * static_cast<float>(Fixed::kOne));
        u.y.raw += static_cast<std::int32_t>(kViewerTile * static_cast<float>(Fixed::kOne));
        units.push_back(u);
    }
    return units;
}

/// A unit `tiles` from the viewer, `degrees` clockwise from straight ahead, so tests can say
/// "twenty tiles dead ahead" and "ten tiles to my right" without doing trigonometry twice.
Unit at_bearing(std::uint32_t id, float tiles, float degrees, Side side,
                UnitKind kind = UnitKind::Tank) {
    const float radians = degrees * 3.14159265F / 180.0F;
    return unit_at(id, std::sin(radians) * tiles, std::cos(radians) * tiles, side, kind);
}

const RadarPanel kPanel = radar_panel(Extent{1280, 720});

/// The mark for the viewer: always first, so a test can find it without a magic index.
const RadarMark& viewer_mark(const std::vector<RadarMark>& marks) {
    EXPECT_FALSE(marks.empty());
    EXPECT_EQ(marks.front().tone, RadarTone::You);
    return marks.front();
}

float panel_middle(const RadarPanel& panel) { return panel.width * 0.5F; }
float panel_middle_y(const RadarPanel& panel) { return panel.height * 0.5F; }

/// Pixels per tile on the panel's x axis, and on its y axis: the tilt squeezes y by sin(elevation).
float pixels_per_tile(const RadarPanel& panel) {
    return panel.width / (2.0F * static_cast<float>(kRadarRadiusTiles));
}
float squeeze() { return std::sin(kRadarElevationRadians); }

/// Where a point sits against the oval face, 1 on the rim: the ellipse equation, semi-axes in
/// pixels.
float ellipse_value(const RadarPanel& panel, float px, float py, float inset = 0.0F) {
    const float a = (panel.width * 0.5F) - inset;
    const float b = (panel.height * 0.5F) - inset;
    const float x = (px - panel_middle(panel)) / a;
    const float y = (py - panel_middle_y(panel)) / b;
    return (x * x) + (y * y);
}

// ---------------------------------------------------------------- the panel in the frame

TEST(RadarPanel, SitsInTheBottomLeftCornerWithAMargin) {
    const RadarPanel panel = radar_panel(Extent{1280, 720});
    EXPECT_FLOAT_EQ(panel.x, protekt::game::kPanelMarginPixels);
    EXPECT_FLOAT_EQ(panel.y + panel.height + protekt::game::kPanelMarginPixels, 720.0F);
    EXPECT_GT(panel.width, 100.0F);
}

TEST(RadarPanel, IsBZ2sWideShallowOval) {
    // Measured off the user's own screenshots: the disc is 0.258 of the frame wide and 0.358 as
    // tall as it is wide -- a circular ground disc seen from 21 degrees up.
    const RadarPanel panel = radar_panel(Extent{1280, 720});
    EXPECT_NEAR(panel.width, 0.258F * 1280.0F, 1.0F);
    EXPECT_NEAR(panel.height, 118.0F, 1.0F);
    EXPECT_NEAR(panel.height / panel.width, kRadarAspect, 0.003F);
    EXPECT_NEAR(kRadarAspect, std::sin(kRadarElevationRadians), 0.001F)
        << "the oval is the ground circle seen at this elevation";
}

TEST(RadarPanel, FollowsTheFrameWidthAndIsClampedAtBothEnds) {
    // A small window still gets a usable radar, a huge one does not get an absurd one.
    const float small = radar_panel(Extent{640, 360}).width;
    const float wide = radar_panel(Extent{1280, 720}).width;
    const float huge = radar_panel(Extent{3840, 2160}).width;
    EXPECT_FLOAT_EQ(small, protekt::game::kRadarMinPixels);
    EXPECT_GT(wide, small);
    EXPECT_FLOAT_EQ(huge, protekt::game::kRadarMaxPixels);
    // And in every case the panel fits inside the frame it was asked about.
    for (const Extent extent : {Extent{640, 360}, Extent{1280, 720}, Extent{3840, 2160}}) {
        const RadarPanel panel = radar_panel(extent);
        EXPECT_GE(panel.x, 0.0F);
        EXPECT_GE(panel.y, 0.0F);
        EXPECT_LE(panel.y + panel.height, static_cast<float>(extent.height));
        EXPECT_LE(panel.x + panel.width, static_cast<float>(extent.width));
        EXPECT_NEAR(panel.height, panel.width * kRadarAspect, 0.01F);
    }
}

TEST(RadarPanel, ShrinksToFitAWindowTooSmallForTheUsualSize) {
    const RadarPanel panel = radar_panel(Extent{400, 200});
    EXPECT_LE(panel.y + panel.height, 200.0F);
    EXPECT_GT(panel.width, 0.0F);
    EXPECT_NEAR(panel.height, panel.width * kRadarAspect, 0.01F);
}

// ---------------------------------------------------------------- you, at the centre

TEST(RadarYou, SitsAtTheMiddlePointingUp) {
    const std::vector<Unit> units = with_viewer({});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    const RadarMark& you = viewer_mark(marks);
    EXPECT_NEAR(you.px, panel_middle(kPanel), kTolerance);
    EXPECT_NEAR(you.py, panel_middle_y(kPanel), kTolerance);
    EXPECT_EQ(you.shape, RadarShape::Triangle);
    EXPECT_FLOAT_EQ(you.angle, 0.0F); // heading-up: you always point up
}

TEST(RadarYou, IsDrawnOnceAndItsOwnUnitIsNotMarkedTwice) {
    const std::vector<Unit> units = with_viewer({});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    EXPECT_EQ(marks.size(), 1U);
}

TEST(RadarYou, WithoutAViewerUnitThereIsNothingAtAll) {
    // A radar with no centre would be a lie about where the tank is. An invalid id, a missing unit
    // mean the same thing: no panel. (A dead one is different: see RadarYou.)
    const std::vector<Unit> units = with_viewer({});
    EXPECT_TRUE(radar_marks(units, UnitId{}, 0.0F, kPanel).empty());
    EXPECT_TRUE(radar_marks(units, UnitId{999}, 0.0F, kPanel).empty());
}

TEST(RadarYou, ADeadViewerIsStillTheCentreAndTheLivingAreStillMarked) {
    // Death leaves a spectator, not a blank screen.
    std::vector<Unit> units = with_viewer(
        {at_bearing(2, 10.0F, 0.0F, Side::Enemy),
         at_bearing(3, static_cast<float>(kRadarRadiusTiles) + 5.0F, 0.0F, Side::Enemy)});
    units.front().alive = false;
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U) << "the viewer and the one living unit in radius";
    EXPECT_NEAR(viewer_mark(marks).px, panel_middle(kPanel), kTolerance);
    EXPECT_LT(marks.at(1).py, panel_middle_y(kPanel));
}

TEST(RadarYou, ARadiusOfZeroDrawsNothingRatherThanEverything) {
    const std::vector<Unit> units = with_viewer({});
    EXPECT_TRUE(radar_marks(units, UnitId{1}, 0.0F, kPanel, 0).empty());
}

// ---------------------------------------------------------------- directions

TEST(RadarDirections, StraightAheadIsUpOnThePanel) {
    // The first mark after "you" is twenty tiles dead ahead: it must be ABOVE the middle, and the
    // panel's y runs from the top, so that means a smaller py.
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 0.0F, Side::Enemy)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U);
    EXPECT_NEAR(marks.at(1).px, panel_middle(kPanel), kTolerance);
    EXPECT_LT(marks.at(1).py, panel_middle_y(kPanel));
    EXPECT_EQ(marks.at(1).tone, RadarTone::Hostile);
}

TEST(RadarDirections, ToYourRightIsRightOnThePanel) {
    // At yaw 0 the camera looks down +Z and its right is +X, so the world's +X is on the RIGHT of
    // the panel -- the same side of the screen the projection draws it on (the oracle in
    // test_math).
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 90.0F, Side::Enemy)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U);
    EXPECT_NEAR(marks.at(1).py, panel_middle_y(kPanel), kTolerance);
    EXPECT_GT(marks.at(1).px, panel_middle(kPanel));
}

TEST(RadarDirections, ThePanelTurnsWithTheTank) {
    // The same unit, seen at two headings. Heading-up means it moves on the panel when you turn,
    // which is what makes "turn towards it" readable at a glance.
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 0.0F, Side::Enemy)});
    const RadarMark ahead = radar_marks(units, UnitId{1}, 0.0F, kPanel).at(1);
    const RadarMark turned = radar_marks(units, UnitId{1}, 1.57079632F, kPanel).at(1);
    EXPECT_LT(ahead.py, panel_middle_y(kPanel)); // dead ahead: up
    EXPECT_NEAR(ahead.px, panel_middle(kPanel), kTolerance);
    EXPECT_NEAR(turned.py, panel_middle_y(kPanel),
                kTolerance);                    // a quarter turn later: level with you
    EXPECT_NE(turned.px, panel_middle(kPanel)); // ...and off to one side
    EXPECT_NE(turned.px, ahead.px);
}

TEST(RadarDirections, DistanceIsToScale) {
    // Twice the distance is twice the offset from the middle -- the one thing a radar must get
    // right, because it is how "how far away is it" is read. (Kept well inside the oval, where a
    // mark is not pinned.)
    const std::vector<Unit> units = with_viewer(
        {at_bearing(2, 10.0F, 0.0F, Side::Enemy), at_bearing(3, 20.0F, 0.0F, Side::Enemy)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 3U);
    const float middle = panel_middle_y(kPanel);
    const float near_offset = middle - marks.at(1).py;
    const float far_offset = middle - marks.at(2).py;
    EXPECT_NEAR(far_offset, 2.0F * near_offset, 0.5F);
    EXPECT_GT(far_offset, 0.0F);
}

// ---------------------------------------------------------------- the radius is a promise

TEST(RadarRange, AHostileInsideTheRadiusIsMarked) {
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, static_cast<float>(kRadarRadiusTiles), 30.0F, Side::Enemy)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U);
    EXPECT_EQ(marks.at(1).tone, RadarTone::Hostile);
    EXPECT_EQ(marks.at(1).shape, RadarShape::Square);
}

TEST(RadarRange, AHostileJustOutsideTheRadiusIsNotMarkedAtAll) {
    // This is the whole design. Not dimmed, not on the rim, not an arrow: absent. A player must not
    // be able to see an enemy asset he has no business knowing about.
    const std::vector<Unit> units = with_viewer(
        {at_bearing(2, static_cast<float>(kRadarRadiusTiles) + 0.5F, 30.0F, Side::Enemy)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    EXPECT_EQ(marks.size(), 1U); // just you
}

TEST(RadarRange, AFarAwayHostileIsStillNotMarkedWhenItIsAlmostInRange) {
    const std::vector<Unit> units = with_viewer(
        {at_bearing(2, static_cast<float>(kRadarRadiusTiles) * 3.0F, 200.0F, Side::Enemy)});
    EXPECT_EQ(radar_marks(units, UnitId{1}, 0.0F, kPanel).size(), 1U);
}

TEST(RadarRange, YourOwnUnitsOutsideTheRadiusAreDroppedToo) {
    // Symmetry, and a readable panel: the radar is not a free roster of your own spread.
    const std::vector<Unit> units = with_viewer(
        {at_bearing(2, static_cast<float>(kRadarRadiusTiles) + 1.0F, 0.0F, Side::Player)});
    EXPECT_EQ(radar_marks(units, UnitId{1}, 0.0F, kPanel).size(), 1U);
}

TEST(RadarRange, DeadUnitsAreNotMarked) {
    std::vector<Unit> units = with_viewer({at_bearing(2, 5.0F, 0.0F, Side::Enemy)});
    units.at(1).alive = false;
    EXPECT_EQ(radar_marks(units, UnitId{1}, 0.0F, kPanel).size(), 1U);
}

TEST(RadarRange, AHostileSittingOnTopOfYouIsMarkedAndDoesNotDivideByZero) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 0.0F, 0.0F, Side::Enemy)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U);
    for (const RadarMark& mark : marks) {
        EXPECT_TRUE(std::isfinite(mark.px));
        EXPECT_TRUE(std::isfinite(mark.py));
    }
}

// ------------------------------------------ a factory is a dot, and the arrow is the recycler's
//
// G181 (2026-12-27). Harri: "can we get rid of the square around a factory, please?" and, of the
// rim arrow a factory out of range used to get: "We should keep that, but it should point at the
// recycler." The rules below are his ruling; the old marks were not a bug.

/// The one arrow among `marks`, or none; two is a failure whoever asks.
const RadarMark* the_arrow(const std::vector<RadarMark>& marks) {
    const RadarMark* found = nullptr;
    for (const RadarMark& mark : marks) {
        if (mark.shape == RadarShape::Arrow) {
            EXPECT_EQ(found, nullptr) << "one arrow, never two";
            found = &mark;
        }
    }
    return found;
}

TEST(RadarBase, YourFactoryInRangeIsADotLikeAnyOtherUnit) {
    // It was a big hollow square until he asked for the square to go (G181).
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 10.0F, 45.0F, Side::Player, UnitKind::Factory),
                       at_bearing(3, 10.0F, 200.0F, Side::Player)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 3U);
    EXPECT_EQ(marks.at(1).shape, RadarShape::Square) << "filled: no outline";
    EXPECT_EQ(marks.at(1).tone, RadarTone::Yours);
    EXPECT_NEAR(marks.at(1).half, kPanel.width * 0.007F, 1.0e-4F) << "a dot, as a literal";
    EXPECT_FLOAT_EQ(marks.at(1).half, marks.at(2).half) << "the tank's own size";
}

TEST(RadarBase, YourFactoryOutOfRangeIsNotDrawnAtAll) {
    // The arrow is the recycler's now, so a far factory is dropped as any far unit of yours is.
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 120.0F, 0.0F, Side::Player, UnitKind::Factory)});
    EXPECT_EQ(radar_marks(units, UnitId{1}, 0.0F, kPanel).size(), 1U) << "you, and nothing else";
}

TEST(RadarBase, YourRecyclerOutOfRangeBecomesAnArrowAtTheRim) {
    // The one thing the player is never lost about. A hundred and twenty tiles away: past the edge
    // of the panel, so the mark is placed at the rim, still inside it, pointing the way to turn.
    // It was the factory's arrow until he said to point it at the recycler (G181).
    for (const UnitKind kind : {UnitKind::Recycler, UnitKind::DeployedRecycler}) {
        const std::vector<Unit> units
            = with_viewer({at_bearing(2, 120.0F, 0.0F, Side::Player, kind)});
        const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
        ASSERT_EQ(marks.size(), 2U);
        const RadarMark& arrow = marks.at(1);
        EXPECT_EQ(arrow.shape, RadarShape::Arrow);
        EXPECT_EQ(arrow.tone, RadarTone::Yours);
        EXPECT_EQ(arrow.unit, UnitId{2});

        const float middle = panel_middle(kPanel);
        EXPECT_NEAR(arrow.px, middle, 1.0F);         // dead ahead
        EXPECT_LT(arrow.py, panel_middle_y(kPanel)); // so the arrow is above the middle
        EXPECT_GT(arrow.py - arrow.half, 0.0F);      // and wholly inside the panel
        EXPECT_LT(arrow.py + arrow.half, kPanel.height);
        EXPECT_FLOAT_EQ(arrow.angle, 0.0F); // pointing straight up: turn forwards
    }
}

TEST(RadarBase, YourRecyclerInRangeIsADotAndThereIsNoArrow) {
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 10.0F, 0.0F, Side::Player, UnitKind::DeployedRecycler)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U);
    EXPECT_EQ(marks.at(1).shape, RadarShape::Square);
    EXPECT_NEAR(marks.at(1).half, kPanel.width * 0.007F, 1.0e-4F);
}

TEST(RadarBase, TheArrowPicksTheDeployedRecyclerAndThenTheLowestId) {
    const auto arrow_unit = [](std::vector<Unit> others) {
        const std::vector<Unit> units = with_viewer(std::move(others));
        const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
        const RadarMark* arrow = the_arrow(marks);
        return arrow != nullptr ? arrow->unit : UnitId{};
    };
    const auto far = [](std::uint32_t id, UnitKind kind, Side side = Side::Player) {
        return at_bearing(id, 120.0F, 30.0F * static_cast<float>(id), side, kind);
    };
    EXPECT_EQ(arrow_unit({far(2, UnitKind::Recycler), far(3, UnitKind::DeployedRecycler)}),
              UnitId{3})
        << "the deployed one, though its id is higher";
    EXPECT_EQ(arrow_unit({far(3, UnitKind::DeployedRecycler), far(2, UnitKind::Recycler)}),
              UnitId{3})
        << "in whichever order the table holds them";
    EXPECT_EQ(arrow_unit({far(4, UnitKind::Recycler), far(3, UnitKind::Recycler)}), UnitId{3})
        << "none deployed: the lowest id";
    EXPECT_EQ(arrow_unit({far(5, UnitKind::DeployedRecycler), far(4, UnitKind::DeployedRecycler)}),
              UnitId{4})
        << "two deployed: the lowest id again";
    Unit dead = far(2, UnitKind::DeployedRecycler);
    dead.alive = false;
    EXPECT_EQ(arrow_unit({dead, far(3, UnitKind::Recycler)}), UnitId{3}) << "the living only";
    EXPECT_EQ(arrow_unit({dead}), UnitId{}) << "no recycler left: no arrow";
    EXPECT_EQ(arrow_unit({far(2, UnitKind::DeployedRecycler, Side::Enemy)}), UnitId{})
        << "never at the enemy's";
}

TEST(RadarBase, TheChosenRecyclerInRangeLeavesNoArrowForTheOther) {
    // One recycler is chosen, then asked whether it is in range: a second one far off gets nothing.
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 10.0F, 0.0F, Side::Player, UnitKind::DeployedRecycler),
                       at_bearing(3, 120.0F, 90.0F, Side::Player, UnitKind::Recycler)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U);
    EXPECT_EQ(marks.at(1).unit, UnitId{2});
    EXPECT_EQ(marks.at(1).shape, RadarShape::Square);
}

TEST(RadarBase, AViewerThatIsTheRecyclerGetsNoArrow) {
    // It is the chosen one, and it must not point at itself -- nor at a second one on wheels.
    for (const UnitKind kind : {UnitKind::Recycler, UnitKind::DeployedRecycler}) {
        const std::vector<Unit> units
            = with_viewer({at_bearing(2, 120.0F, 90.0F, Side::Player, UnitKind::Recycler)}, kind);
        const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
        ASSERT_EQ(marks.size(), 1U);
        EXPECT_EQ(marks.front().shape, RadarShape::Triangle);
    }
    // On wheels while another stands deployed, the chosen one is the other: a real direction.
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 120.0F, 90.0F, Side::Player, UnitKind::DeployedRecycler)},
                      UnitKind::Recycler);
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    const RadarMark* arrow = the_arrow(marks);
    ASSERT_NE(arrow, nullptr);
    EXPECT_EQ(arrow->unit, UnitId{2});
}

TEST(RadarBase, AnArrowPointsTheWayToTurn) {
    // Ninety degrees clockwise from ahead: the arrow must sit on the panel's side, not above or
    // below, and it must still be inside the panel.
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 200.0F, 90.0F, Side::Player, UnitKind::Recycler)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 2U);
    const RadarMark& arrow = marks.at(1);
    const float middle = panel_middle(kPanel);
    EXPECT_NEAR(arrow.py, panel_middle_y(kPanel), 1.0F);
    EXPECT_NE(arrow.px, middle);
    EXPECT_GE(arrow.px - arrow.half, 0.0F);
    EXPECT_LE(arrow.px + arrow.half, kPanel.width);
}

TEST(RadarBase, AFarAwayRecyclerIsNotLostWhenYouTurn) {
    // The arrow is a direction, so it must survive the panel turning: it stays at the same distance
    // from the middle, in a different place.
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 120.0F, 0.0F, Side::Player, UnitKind::Recycler)});
    const RadarMark ahead = radar_marks(units, UnitId{1}, 0.0F, kPanel).at(1);
    const RadarMark turned = radar_marks(units, UnitId{1}, 3.14159265F, kPanel).at(1);
    const float middle = panel_middle(kPanel);
    EXPECT_NEAR(std::hypot(ahead.px - middle, ahead.py - panel_middle_y(kPanel)),
                std::hypot(turned.px - middle, turned.py - panel_middle_y(kPanel)), 0.5F);
    EXPECT_GT(turned.py, panel_middle_y(kPanel)); // half a turn later it is behind you: below
}

TEST(RadarBase, AnEnemyBaseOutOfRangeIsNotMarkedJustBecauseItIsABase) {
    // Their factories are assets, exactly like their tanks: outside the radius, nothing.
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, 120.0F, 0.0F, Side::Enemy, UnitKind::Factory)});
    EXPECT_EQ(radar_marks(units, UnitId{1}, 0.0F, kPanel).size(), 1U);
}

TEST(RadarBase, AnEnemyFactoryInRangeIsARedDotLikeAnyEnemy) {
    // AK made it a big red outline so that it matched yours. Yours is a dot since he asked for the
    // square to go (G181), and theirs still matches it: a hostile dot like their tanks'.
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 10.0F, 45.0F, Side::Enemy, UnitKind::Factory),
        at_bearing(3, 10.0F, 200.0F, Side::Enemy),
    });
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 3U);
    EXPECT_EQ(marks.at(1).shape, RadarShape::Square);
    EXPECT_EQ(marks.at(1).tone, RadarTone::Hostile);
    EXPECT_NEAR(marks.at(1).half, kPanel.width * 0.007F, 1.0e-4F);
    EXPECT_FLOAT_EQ(marks.at(1).half, marks.at(2).half);
}

// ---------------------------------------------------------------- the panel's own frame

TEST(RadarMarks, EveryMarkLiesInsideThePanel) {
    // A mark outside the panel is a mark drawn over the world with no panel under it, which is how
    // one ended up in the frame's top-left corner once. The panel's rectangle is the contract.
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 5.0F, 10.0F, Side::Enemy),
        at_bearing(3, 39.0F, 200.0F, Side::Player),
        at_bearing(4, 500.0F, 300.0F, Side::Player, UnitKind::Recycler), // the rim arrow
        at_bearing(5, 1.0F, 355.0F, Side::Player, UnitKind::Turret),
    });
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.7F, kPanel);
    EXPECT_EQ(marks.size(), 5U);
    for (const RadarMark& mark : marks) {
        EXPECT_GE(mark.px - mark.half, 0.0F);
        EXPECT_LE(mark.px + mark.half, kPanel.width);
        EXPECT_GE(mark.py - mark.half, 0.0F);
        EXPECT_LE(mark.py + mark.half, kPanel.height);
    }
}

TEST(RadarMarks, EveryMarkBoxLiesInsideTheOvalAndItsBorder) {
    // The oval, not the rectangle, is the contract: the corners of a mark's box must be on the face
    // or on the border ring, whatever the heading and however far out the unit is.
    // (The recycler is the rim arrow; the four headings below put it at four places on the rim.)
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 40.0F, 0.0F, Side::Enemy),
        at_bearing(3, 40.0F, 90.0F, Side::Enemy),
        at_bearing(4, 39.0F, 135.0F, Side::Enemy, UnitKind::Factory),
        at_bearing(5, 40.0F, 180.0F, Side::Player),
        at_bearing(6, 500.0F, 300.0F, Side::Player, UnitKind::Recycler),
    });
    const float border = protekt::game::kRadarBorderPixels;
    for (const float yaw : {0.0F, 0.7F, 2.0F, -1.3F}) {
        for (const RadarMark& mark : radar_marks(units, UnitId{1}, yaw, kPanel)) {
            for (const float dx : {-mark.half, mark.half}) {
                for (const float dy : {-mark.half, mark.half}) {
                    EXPECT_LE(ellipse_value(kPanel, mark.px + dx, mark.py + dy, -border), 1.0F)
                        << "yaw " << yaw << " shape " << static_cast<int>(mark.shape);
                }
            }
        }
    }
}

// ---------------------------------------------------------------- the tilted plane

TEST(RadarProject, TheMiddleOfThePanelIsTheViewer) {
    const RadarPoint p = radar_project(kPanel, 0.0F, 0.0F);
    EXPECT_NEAR(p.px, panel_middle(kPanel), kTolerance);
    EXPECT_NEAR(p.py, panel_middle_y(kPanel), kTolerance);
}

TEST(RadarProject, ForwardIsUpTheVerticalCentreLine) {
    const RadarPoint p = radar_project(kPanel, 0.0F, 20.0F);
    EXPECT_NEAR(p.px, panel_middle(kPanel), kTolerance);
    EXPECT_NEAR(p.py, panel_middle_y(kPanel) - (20.0F * pixels_per_tile(kPanel) * squeeze()),
                0.01F);
    EXPECT_LT(p.py, panel_middle_y(kPanel)) << "above the centre";
}

TEST(RadarProject, SidewaysIsAlongTheHorizontalCentreLineAtFullScale) {
    const RadarPoint p = radar_project(kPanel, 20.0F, 0.0F);
    EXPECT_NEAR(p.py, panel_middle_y(kPanel), kTolerance);
    EXPECT_NEAR(p.px, panel_middle(kPanel) + (20.0F * pixels_per_tile(kPanel)), 0.01F);
}

TEST(RadarProject, TheRadiusLandsOnTheRimOfTheEllipseInEveryDirection) {
    const float radius = static_cast<float>(kRadarRadiusTiles);
    for (const float degrees : {0.0F, 30.0F, 90.0F, 150.0F, 180.0F, 250.0F, 315.0F}) {
        const float r = degrees * 3.14159265F / 180.0F;
        const RadarPoint p = radar_project(kPanel, std::sin(r) * radius, std::cos(r) * radius);
        EXPECT_NEAR(ellipse_value(kPanel, p.px, p.py), 1.0F, 0.01F) << degrees << " degrees";
    }
}

TEST(RadarProject, TwiceTheDistanceIsTwiceAsFarInXAndForeshortenedInY) {
    // The tilt as a ratio a test can hold: along x a tile is `s` pixels, along y it is only
    // `s * sin(elevation)` -- 0.358 as many.
    const RadarPoint one = radar_project(kPanel, 10.0F, 10.0F);
    const RadarPoint two = radar_project(kPanel, 20.0F, 20.0F);
    const float dx1 = one.px - panel_middle(kPanel);
    const float dx2 = two.px - panel_middle(kPanel);
    const float dy1 = panel_middle_y(kPanel) - one.py;
    const float dy2 = panel_middle_y(kPanel) - two.py;
    EXPECT_NEAR(dx2, 2.0F * dx1, 0.01F);
    EXPECT_NEAR(dy2, 2.0F * dy1, 0.01F);
    EXPECT_NEAR(dy1 / dx1, kRadarAspect, 0.001F) << "a tile ahead is 0.358 of a tile across";
}

TEST(RadarProject, ARadiusOfZeroDoesNotDivideByZero) {
    const RadarPoint p = radar_project(kPanel, 5.0F, 5.0F, 0);
    EXPECT_TRUE(std::isfinite(p.px));
    EXPECT_TRUE(std::isfinite(p.py));
}

TEST(RadarMarks, ADueNorthMarkIsAboveTheCentreOnTheVerticalLineByTheProjection) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 25.0F, 0.0F, Side::Enemy)});
    const RadarMark m = radar_marks(units, UnitId{1}, 0.0F, kPanel).at(1);
    EXPECT_NEAR(m.px, panel_middle(kPanel), kTolerance);
    EXPECT_NEAR(panel_middle_y(kPanel) - m.py, 25.0F * pixels_per_tile(kPanel) * squeeze(), 0.05F);
}

TEST(RadarMarks, ADueEastMarkIsOnTheHorizontalCentreLine) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 25.0F, 90.0F, Side::Enemy)});
    const RadarMark m = radar_marks(units, UnitId{1}, 0.0F, kPanel).at(1);
    EXPECT_NEAR(m.py, panel_middle_y(kPanel), kTolerance);
    EXPECT_NEAR(m.px - panel_middle(kPanel), 25.0F * pixels_per_tile(kPanel), 0.05F);
}

TEST(RadarMarks, TwiceTheDistanceMovesTwiceAsFarInXAndAsFarTimesTheAspectInY) {
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 8.0F, 45.0F, Side::Enemy),
        at_bearing(3, 16.0F, 45.0F, Side::Enemy),
    });
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    const float dx1 = marks.at(1).px - panel_middle(kPanel);
    const float dx2 = marks.at(2).px - panel_middle(kPanel);
    const float dy1 = panel_middle_y(kPanel) - marks.at(1).py;
    const float dy2 = panel_middle_y(kPanel) - marks.at(2).py;
    EXPECT_NEAR(dx2, 2.0F * dx1, 0.05F);
    EXPECT_NEAR(dy2, 2.0F * dy1, 0.05F);
    EXPECT_NEAR(dy1 / dx1, kRadarAspect, 0.002F)
        << "at 45 degrees ahead and across are equal tiles";
}

TEST(RadarMarks, AMarkAtTheRadiusIsPinnedJustInsideTheRimNotPastIt) {
    // The projection puts it ON the rim; its box would then stick out of the oval, so it is drawn
    // pulled in by its own size -- the same pin the nav marks have always had.
    const std::vector<Unit> units
        = with_viewer({at_bearing(2, static_cast<float>(kRadarRadiusTiles), 90.0F, Side::Enemy)});
    const RadarMark m = radar_marks(units, UnitId{1}, 0.0F, kPanel).at(1);
    EXPECT_LE(ellipse_value(kPanel, m.px, m.py), 1.0F);
    EXPECT_GT(ellipse_value(kPanel, m.px, m.py), 0.7F)
        << "still out at the rim, not near the middle";
    EXPECT_NEAR(m.py, panel_middle_y(kPanel), kTolerance);
}

TEST(RadarMarks, YouReadBiggerThanATankAndAFactoryDoesNot) {
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 5.0F, 0.0F, Side::Player),
        at_bearing(3, 6.0F, 0.0F, Side::Player, UnitKind::Factory),
    });
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 3U);
    EXPECT_FLOAT_EQ(marks.at(2).half, marks.at(1).half); // a factory reads as a tank does (G181)
    EXPECT_GT(marks.at(0).half, marks.at(1).half);       // and you read bigger than both
}

TEST(RadarMarks, AnAssetBlipIsAtMostTenPixelsAcrossOnTheReferenceFrame) {
    // Harri, 2026-11-02: "Can the green and red dots on the radar be smaller?" They were 14.5 px
    // across (half 0.022 of the 330 px panel at 1280x720). Measured in pixels so it is a number
    // and not a taste: at most 10 px, and still bigger than a piece of litter, which is the
    // specks among the blips.
    const std::vector<Unit> units = with_viewer(
        {at_bearing(2, 20.0F, 30.0F, Side::Enemy), at_bearing(3, 25.0F, 200.0F, Side::Player)});
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 3U);
    for (std::size_t i = 1; i < marks.size(); ++i) {
        EXPECT_EQ(marks.at(i).shape, RadarShape::Square);
        EXPECT_LE(2.0F * marks.at(i).half, 10.0F) << "mark " << i << " is the dot, side to side";
    }
    const protekt::sim::Scrap piece{units.at(1).x, units.at(1).y};
    const std::vector<RadarMark> litter
        = radar_litter(std::span{&piece, 1}, units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(litter.size(), 1U);
    // (A dot was "still more than a speck" until round 10 halved the dots, 2026-11-05: the litter
    // was NOT shrunk with them, Harri having asked for the dots alone, so a piece is now the bigger
    // of the two. `TheLitterIsLeftAtItsOldSizeWhenTheDotsHalve` pins that, and it is reported.)
}

TEST(RadarPools, APoolsOutlineIsLeftAsItWas) {
    // The factory's thin outline (round 11, AD) went with its square (G181). A pool's, drawn by the
    // same code, keeps its 0.5 of a half-size. Literals, so the test cannot follow the constants.
    const std::vector<Unit> units = with_viewer({});
    const protekt::sim::Pool pool{units.front().x.floor_int() + 7, units.front().y.floor_int() + 7};
    const std::vector<RadarMark> pools
        = radar_pools(std::span{&pool, 1}, units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(pools.size(), 1U);
    EXPECT_EQ(pools.front().shape, RadarShape::Hollow);
    EXPECT_NEAR(radar_outline_bar(pools.front()), kPanel.width * 0.011F * 2.0F * 0.5F, 1.0e-4F);
}

TEST(RadarMarks, EverySizeOnTheRadarIsPinnedAndNoneFollowsTheMapsConstants) {
    // Harri, round 11 (AE): "The sizes on the radar view are perfect, so don't change those." The
    // map's dots were made larger in the same slice; this pins every size the radar draws, as a
    // fraction of the panel's width and as a literal, so an edit to a SHARED constant (the radar
    // once scaled with the map's) cannot drag the radar along unseen. The dots and the viewer are
    // also pinned above; this adds the rim arrow, the pool and the nav plus.
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 20.0F, 30.0F, Side::Enemy),
        at_bearing(3, 120.0F, 0.0F, Side::Player, UnitKind::Recycler),
    });
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 3U);
    EXPECT_NEAR(marks.at(0).half, kPanel.width * 0.03F, 1.0e-4F) << "you";
    EXPECT_NEAR(marks.at(1).half, kPanel.width * 0.007F, 1.0e-4F) << "a dot";
    EXPECT_EQ(marks.at(2).shape, RadarShape::Arrow);
    EXPECT_NEAR(marks.at(2).half, kPanel.width * 0.045F, 1.0e-4F) << "the rim arrow";
    const protekt::sim::Pool pool{units.at(1).x.floor_int(), units.at(1).y.floor_int()};
    const std::vector<RadarMark> pools
        = radar_pools(std::span{&pool, 1}, units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(pools.size(), 1U);
    EXPECT_NEAR(pools.front().half, kPanel.width * 0.022F, 1.0e-4F) << "a pool's outline";
    EXPECT_NEAR(radar_nav_half(kPanel), kPanel.width * 0.019F, 1.0e-4F) << "the nav plus";
    // The 330 px panel of a 1280x720 frame, in pixels, so the numbers Harri sees are the ones held.
    EXPECT_NEAR(kPanel.width * 0.007F * 2.0F, 4.62F, 0.01F) << "a dot, side to side";
}

TEST(RadarMarks, TheUnitDotsAreHalfTheWidthAndHeightTheyWere) {
    // Harri, round 10 (2026-11-05): "Maybe half the width and height of the current size." They
    // were 0.014 of the panel's width a side-half (4.6 px at the 330 px panel). Literals, not the
    // constant, so a test that read it back could not fail when it changed; the viewer's
    // triangle is not a dot and keeps its size. A factory IS one since G181.
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 20.0F, 30.0F, Side::Enemy),
        at_bearing(3, 25.0F, 200.0F, Side::Player),
        at_bearing(4, 6.0F, 0.0F, Side::Player, UnitKind::Factory),
    });
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 4U);
    for (std::size_t i = 1; i < 4; ++i) {
        EXPECT_NEAR(marks.at(i).half, kPanel.width * 0.007F, 1.0e-4F) << "mark " << i;
        EXPECT_NEAR(2.0F * marks.at(i).half, 4.62F, 0.01F) << "mark " << i << " side to side, px";
    }
    EXPECT_NEAR(marks.at(0).half, kPanel.width * 0.03F, 1.0e-4F) << "you are not a dot";
}

/// R3b2: a mortar bike and a rocket tank are units like any other -- the same square dot a tank
/// gets, in the same size and tone, with nothing special-cased for them.
TEST(RadarMarks, AMortarBikeAndARocketTankAreMarkedExactlyAsATankIs) {
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 5.0F, 0.0F, Side::Enemy),
        at_bearing(3, 8.0F, 90.0F, Side::Enemy, UnitKind::MortarBike),
        at_bearing(4, 11.0F, 180.0F, Side::Player, UnitKind::RocketTank),
    });
    const std::vector<RadarMark> marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(marks.size(), 4U);
    for (std::size_t i = 2; i < 4; ++i) {
        EXPECT_EQ(marks.at(i).shape, RadarShape::Square) << "mark " << i;
        EXPECT_FLOAT_EQ(marks.at(i).half, marks.at(1).half) << "mark " << i;
    }
    EXPECT_EQ(marks.at(2).tone, RadarTone::Hostile);
    EXPECT_EQ(marks.at(3).tone, RadarTone::Yours);
}

TEST(RadarMarks, TheSameStateGivesTheSameMarksInTheSameOrder) {
    const std::vector<Unit> units = with_viewer({
        at_bearing(2, 5.0F, 10.0F, Side::Enemy),
        at_bearing(3, 15.0F, 200.0F, Side::Player),
    });
    const std::vector<RadarMark> first = radar_marks(units, UnitId{1}, 0.3F, kPanel);
    const std::vector<RadarMark> second = radar_marks(units, UnitId{1}, 0.3F, kPanel);
    ASSERT_EQ(first.size(), second.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        EXPECT_FLOAT_EQ(first.at(i).px, second.at(i).px);
        EXPECT_FLOAT_EQ(first.at(i).py, second.at(i).py);
        EXPECT_EQ(first.at(i).tone, second.at(i).tone);
        EXPECT_EQ(first.at(i).shape, second.at(i).shape);
    }
}

// The compass: N, E, S, W on the ring, true world directions (x east, z north, as the scene and the
// sky define them), placed from the same yaw the marks use.

const RadarLetter& letter(const std::array<RadarLetter, 4>& letters, char glyph) {
    for (const RadarLetter& l : letters) {
        if (l.glyph == glyph) {
            return l;
        }
    }
    ADD_FAILURE() << "no letter " << glyph;
    return letters.at(0);
}

TEST(RadarCompass, FacingNorthPutsNAtTheTopOfTheRing) {
    const auto letters = radar_compass(0.0F, kPanel);
    const float middle = kPanel.width * 0.5F;
    EXPECT_NEAR(letter(letters, 'N').px, middle, kTolerance);
    EXPECT_LT(letter(letters, 'N').py, panel_middle_y(kPanel)); // above the centre: the top
    EXPECT_GT(letter(letters, 'E').px, middle);                 // east is to the right
    EXPECT_NEAR(letter(letters, 'E').py, panel_middle_y(kPanel), kTolerance);
    EXPECT_GT(letter(letters, 'S').py, panel_middle_y(kPanel));
    EXPECT_LT(letter(letters, 'W').px, middle);
}

TEST(RadarCompass, TheLettersSitOnTheEllipseInsetFromTheRim) {
    for (const float yaw : {0.0F, 0.4F, 2.0F}) {
        for (const RadarLetter& l : radar_compass(yaw, kPanel)) {
            EXPECT_NEAR(ellipse_value(kPanel, l.px, l.py, protekt::game::kRadarLetterInsetPixels),
                        1.0F, 0.001F)
                << l.glyph << " at yaw " << yaw;
        }
    }
}

TEST(RadarCompass, TurningTheViewRotatesTheLettersTheOtherWay) {
    // Turned a quarter turn to the right (yaw +90), north is on the viewer's left: the top of the
    // panel is east. This is the same yaw the marks use: a unit due north lands where N does.
    constexpr float kQuarter = 1.57079632F;
    const auto letters = radar_compass(kQuarter, kPanel);
    const float middle = kPanel.width * 0.5F;
    EXPECT_LT(letter(letters, 'N').px, middle);
    EXPECT_NEAR(letter(letters, 'N').py, panel_middle_y(kPanel), kTolerance);
    EXPECT_NEAR(letter(letters, 'E').px, middle, kTolerance);
    EXPECT_LT(letter(letters, 'E').py, panel_middle_y(kPanel));

    // Agreement with the marks: a unit straight north, on the same yaw, is on N's side of the
    // panel.
    const std::vector<Unit> units = with_viewer({unit_at(2, 0.0F, 10.0F, Side::Enemy)});
    const RadarMark north_unit = radar_marks(units, UnitId{1}, 0.7F, kPanel).at(1);
    const auto turned = radar_compass(0.7F, kPanel);
    const RadarLetter& n = letter(turned, 'N');
    // The same bearing: the unit in the tilted plane's own terms (y un-squeezed), the letter in
    // terms of the ellipse it rides (each axis over its own semi-axis).
    const float my = panel_middle_y(kPanel);
    const float inset = protekt::game::kRadarLetterInsetPixels;
    EXPECT_NEAR(std::atan2(north_unit.px - middle, (my - north_unit.py) / kRadarAspect),
                std::atan2((n.px - middle) / (middle - inset), (my - n.py) / (my - inset)), 0.001F);
}

TEST(RadarCompass, ExactlyNESWAndNoDiagonals) {
    const auto letters = radar_compass(0.3F, kPanel);
    std::string glyphs;
    for (const RadarLetter& l : letters) {
        glyphs += l.glyph;
    }
    std::sort(glyphs.begin(), glyphs.end());
    EXPECT_EQ(glyphs, "ENSW");
    // Neighbours are a quarter turn apart: nothing sits at an eighth.
    // (A quarter turn on the ground, so measured with y un-squeezed.)
    const float middle = kPanel.width * 0.5F;
    const float my = panel_middle_y(kPanel);
    const auto bearing = [&](const RadarLetter& l) {
        return std::atan2((l.px - middle) / (middle - protekt::game::kRadarLetterInsetPixels),
                          (my - l.py) / (my - protekt::game::kRadarLetterInsetPixels));
    };
    EXPECT_NEAR(bearing(letter(letters, 'E')) - bearing(letter(letters, 'N')), 1.57079632F, 0.001F);
}

// ---------------------------------------------------------------- the terrain mesh (RADAR3D-2)
//
// The mesh is pure geometry over the world's own height field, so these run anywhere: no sim, no
// display. The pixel acceptance (a mesh-on frame differs from a mesh-off one ONLY inside the oval)
// belongs to the render tests; these pin the geometry that makes it possible.

using protekt::game::kRadarMeshLinePixels;
using protekt::game::kRadarMeshStepTiles;
using protekt::game::radar_mesh;
using protekt::game::RadarSegment;

/// A seed the mesh tests share: any seed would do, but a named one makes a failure reproducible.
constexpr std::uint64_t kMeshSeed = 424242;

/// The mesh's own yaw: straight up the panel, so a test that checks the tilt reads as arithmetic.
constexpr float kMeshYaw = 0.0F;

TEST(RadarMesh, EverySegmentLiesInsideTheOval) {
    // The oval is the contract, exactly as it is for marks: a segment's BOTH ends are on the face.
    // The mesh clips analytically in the panel's unit-disc space, so this must hold at every yaw
    // and at the mesh's own step, without a single line reaching a rectangle corner.
    for (const float yaw : {0.0F, 0.8F, -2.1F, 3.0F}) {
        const std::vector<RadarSegment> segments
            = radar_mesh(kMeshSeed, kViewerTile, kViewerTile, yaw, kPanel);
        ASSERT_FALSE(segments.empty()) << "yaw " << yaw << " drew no mesh at all";
        for (const RadarSegment& segment : segments) {
            EXPECT_LE(ellipse_value(kPanel, segment.a.px, segment.a.py), 1.0001F) << "yaw " << yaw;
            EXPECT_LE(ellipse_value(kPanel, segment.b.px, segment.b.py), 1.0001F) << "yaw " << yaw;
            EXPECT_TRUE(std::isfinite(segment.a.px) && std::isfinite(segment.a.py));
            EXPECT_TRUE(std::isfinite(segment.b.px) && std::isfinite(segment.b.py));
        }
    }
}

TEST(RadarMesh, IsDeterministicForASeedAndViewer) {
    // Same seed, same viewer, same yaw: the same list in the same order. The mesh is rebuilt every
    // frame and must not swim between two frames that changed nothing.
    const std::vector<RadarSegment> first
        = radar_mesh(kMeshSeed, kViewerTile, kViewerTile, 0.37F, kPanel);
    const std::vector<RadarSegment> second
        = radar_mesh(kMeshSeed, kViewerTile, kViewerTile, 0.37F, kPanel);
    ASSERT_EQ(first.size(), second.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        EXPECT_FLOAT_EQ(first.at(i).a.px, second.at(i).a.px);
        EXPECT_FLOAT_EQ(first.at(i).a.py, second.at(i).a.py);
        EXPECT_FLOAT_EQ(first.at(i).b.px, second.at(i).b.px);
        EXPECT_FLOAT_EQ(first.at(i).b.py, second.at(i).b.py);
    }
}

TEST(RadarMesh, EverySampledCornerIsTheWorldsOwnHeightAtThatTile) {
    // The coupling, checked point by point rather than in aggregate: a corner at a known tile is in
    // the mesh exactly where `height_metres` for that tile and `radar_project` put it. If the mesh
    // ignored the terrain, or read some other tile, nothing in it would match this point.
    // Two tiles left of the viewer and dead ahead of it: sampled by the default step, well inside
    // the oval, and its own height is not zero (asserted below, so a flat spot cannot pass).
    const int tile_x = static_cast<int>(kViewerTile) - 2;
    const int tile_z = static_cast<int>(kViewerTile);
    const float h = protekt::game::height_metres(kMeshSeed, tile_x, tile_z);
    const RadarPoint flat = radar_project(kPanel, -2.0F, 0.0F, kRadarRadiusTiles, 0.0F);
    const RadarPoint want = radar_project(kPanel, -2.0F, 0.0F, kRadarRadiusTiles, h);
    EXPECT_GT(std::abs(want.py - flat.py), 1.0e-3F)
        << "this corner is flat in this seed: the test would pass without any relief at all";

    bool found = false;
    for (const RadarSegment& segment :
         radar_mesh(kMeshSeed, kViewerTile, kViewerTile, kMeshYaw, kPanel)) {
        for (const RadarPoint& p : {segment.a, segment.b}) {
            if (std::abs(p.px - want.px) < 1.0e-3F && std::abs(p.py - want.py) < 1.0e-3F) {
                found = true;
            }
        }
    }
    EXPECT_TRUE(found) << "the mesh does not put tile (" << tile_x << "," << tile_z
                       << ") where the world says it is";
}

TEST(RadarMesh, ASeedChangeMovesTheWholePicture) {
    // Aggregate form of the same coupling: the ground is different ground, so the mesh's own extent
    // changes. Clipping means the two seeds need not agree on a COUNT (a hill near the rim clips a
    // segment away), so this compares the shape, which is what a frame shows.
    const std::vector<RadarSegment> first
        = radar_mesh(kMeshSeed, kViewerTile, kViewerTile, kMeshYaw, kPanel);
    const std::vector<RadarSegment> other
        = radar_mesh(kMeshSeed + 1, kViewerTile, kViewerTile, kMeshYaw, kPanel);
    ASSERT_FALSE(first.empty());
    ASSERT_FALSE(other.empty());
    const auto topmost = [](const std::vector<RadarSegment>& segments) {
        float top = 1.0e9F;
        for (const RadarSegment& s : segments) {
            top = std::min({top, s.a.py, s.b.py});
        }
        return top;
    };
    EXPECT_GT(std::abs(topmost(first) - topmost(other)), 1.0F)
        << "two seeds drew the same skyline: the mesh is not reading the terrain";
}

TEST(RadarMesh, TheReliefLiftsTheGroundUpThePanel) {
    // `radar_project`'s height term, measured rather than assumed: a metre is `kMetresPerTile`
    // tiles, so a tile's height in metres becomes `height / kMetresPerTile` tiles of offset, and
    // that offset reads up the tilted plane as `cos(elevation)` of its length. A hill therefore
    // sits HIGHER on the panel (smaller py) than flat ground at the same spot.
    const float h = 6.0F; // metres, about three tiles of hill
    const RadarPoint flat = radar_project(kPanel, 0.0F, 0.0F);
    const RadarPoint lifted = radar_project(kPanel, 0.0F, 0.0F, kRadarRadiusTiles, h);
    const float scale = pixels_per_tile(kPanel);
    const float expected
        = (h / protekt::game::kMetresPerTile) * std::cos(kRadarElevationRadians) * scale;
    EXPECT_NEAR(flat.py - lifted.py, expected, 0.01F);
    EXPECT_LT(lifted.py, flat.py) << "a hill must read above the flat plane, never below it";
}

TEST(RadarMesh, TheStepIsTheFrameCostDial) {
    // The brief's cost dial: step 1 is four times the corners of step 2. Both must draw something,
    // and the coarse mesh must be the cheaper one, or the dial does nothing.
    const std::vector<RadarSegment> fine
        = radar_mesh(kMeshSeed, kViewerTile, kViewerTile, kMeshYaw, kPanel, kRadarRadiusTiles, 1);
    const std::vector<RadarSegment> coarse
        = radar_mesh(kMeshSeed, kViewerTile, kViewerTile, kMeshYaw, kPanel, kRadarRadiusTiles,
                     kRadarMeshStepTiles);
    ASSERT_FALSE(fine.empty());
    ASSERT_FALSE(coarse.empty());
    EXPECT_GT(fine.size(), coarse.size()) << "step " << kRadarMeshStepTiles << " should cost less";
}

TEST(RadarMesh, ARadiusOfZeroDrawsNothingRatherThanEverything) {
    // A degenerate radius must be an empty mesh, not a grid over the whole world.
    EXPECT_TRUE(radar_mesh(kMeshSeed, kViewerTile, kViewerTile, kMeshYaw, kPanel, 0).empty());
    EXPECT_TRUE(
        radar_mesh(kMeshSeed, kViewerTile, kViewerTile, kMeshYaw, kPanel, kRadarRadiusTiles, 0)
            .empty());
    const RadarPanel empty{};
    EXPECT_TRUE(radar_mesh(kMeshSeed, kViewerTile, kViewerTile, kMeshYaw, empty).empty());
}

TEST(RadarMesh, TheLineWidthScalesWithTheFrame) {
    // The width constant is stated at a 720-high frame and scales from there, so the mesh does not
    // fatten on a 1080 window. This pins the constant's own value and its stated reference height.
    EXPECT_FLOAT_EQ(kRadarMeshLinePixels, 1.0F);
    EXPECT_EQ(kRadarMeshStepTiles, 2);
}

// ---------------------------------------------------------------- the reach is the driven kind's

/// The scout's whole reason to exist (VIS): its radar reaches 80 tiles, every other kind's 40.
constexpr std::uint64_t kReachSeed = 42;
constexpr int kReachX = 20; ///< seed 42: this row is clear of craters at +3, +45, +79 and +81
constexpr int kReachY = 40;

/// A sim holding exactly a player `viewer` at (kReachX, kReachY) and one enemy tank `east` tiles
/// due east of it -- or the viewer alone for `east` 0. The positions are asserted, not assumed:
/// the sim moves a spawn off a crater, and a 79 that became an 81 would test nothing.
Sim reach_sim(UnitKind viewer, int east) {
    std::vector<Spawn> spawns{{viewer, Side::Player, kReachX, kReachY}};
    if (east > 0) {
        spawns.push_back({UnitKind::Tank, Side::Enemy, kReachX + east, kReachY});
    }
    Sim sim = Sim::create(Scenario{kReachSeed, spawns});
    EXPECT_EQ(sim.units().at(0).x, Fixed::from_int(kReachX)) << "the viewer was not moved";
    EXPECT_EQ(sim.units().at(0).y, Fixed::from_int(kReachY));
    if (east > 0) {
        EXPECT_EQ(sim.units().at(1).x, Fixed::from_int(kReachX + east))
            << "the enemy was not moved";
        EXPECT_EQ(sim.units().at(1).y, Fixed::from_int(kReachY));
    }
    return sim;
}

/// The hostile blips a `viewer` sees of an enemy `east` tiles away, at the reach the game layer
/// gives the driven unit -- `viewer_radar_radius`, as the scene draws it -- and not a number typed
/// in here.
int hostile_blips(UnitKind viewer, int east) {
    const Sim sim = reach_sim(viewer, east);
    const UnitId you = sim.units().at(0).id;
    const std::vector<RadarMark> marks
        = radar_marks(sim.units(), you, 0.0F, kPanel, viewer_radar_radius(sim, you));
    return static_cast<int>(std::count_if(marks.begin(), marks.end(), [](const RadarMark& mark) {
        return mark.tone == RadarTone::Hostile;
    }));
}

TEST(RadarReach, AScoutSeesEightyTilesAndEveryOtherKindForty) {
    EXPECT_EQ(kRadarRadiusTiles, 40) << "the default every projection is calibrated against";
    EXPECT_EQ(kScoutRadarRadiusTiles, 80);
    const Sim scout = reach_sim(UnitKind::Scout, 0);
    EXPECT_EQ(viewer_radar_radius(scout, scout.units().at(0).id), kScoutRadarRadiusTiles);
    const Sim tank = reach_sim(UnitKind::Tank, 0);
    EXPECT_EQ(viewer_radar_radius(tank, tank.units().at(0).id), kRadarRadiusTiles);
    EXPECT_EQ(viewer_radar_radius(scout, UnitId{}), kRadarRadiusTiles) << "no viewer";
    EXPECT_EQ(viewer_radar_radius(scout, UnitId{99}), kRadarRadiusTiles) << "a missing viewer";
}

TEST(RadarReach, ADeadScoutsRadarFallsBackToForty) {
    // The radar stays up after death; it must not go on claiming the scout's reach.
    Sim sim = Sim::create(Scenario{kReachSeed,
                                   {{UnitKind::Scout, Side::Player, kReachX, kReachY},
                                    {UnitKind::Tank, Side::Enemy, kReachX + 3, kReachY},
                                    {UnitKind::Tank, Side::Enemy, kReachX, kReachY + 3}}});
    const UnitId scout = sim.units().at(0).id;
    ASSERT_EQ(viewer_radar_radius(sim, scout), kScoutRadarRadiusTiles);
    for (int t = 0; t < 900 && sim.find(scout)->alive; ++t) {
        sim.step();
    }
    ASSERT_FALSE(sim.find(scout)->alive) << "two tanks at point blank kill a scout";
    EXPECT_EQ(viewer_radar_radius(sim, scout), kRadarRadiusTiles);
}

TEST(RadarReach, AScoutsRadarShowsAHostileAtSeventyNineTilesAndNotAtEightyOne) {
    EXPECT_EQ(hostile_blips(UnitKind::Scout, 45), 1);
    EXPECT_EQ(hostile_blips(UnitKind::Scout, 79), 1) << "the wider view";
    EXPECT_EQ(hostile_blips(UnitKind::Scout, 81), 0) << "and still a radius, not a map";
}

TEST(RadarReach, ATankInTheSameSeatSeesNoneOfThem) {
    EXPECT_EQ(hostile_blips(UnitKind::Tank, 45), 0) << "past a tank's 40";
    EXPECT_EQ(hostile_blips(UnitKind::Tank, 79), 0);
    EXPECT_EQ(hostile_blips(UnitKind::Tank, 81), 0);
}

// ---------------------------------------------------------------- litter: what a scavenger
// collects

TEST(RadarLitter, TheRadarsReachIsTheSimsNumberNotACopyOfIt) {
    // A scavenger collects from inside the radar's reach, so the two must be one number: the game
    // layer's constants ARE the sim's, and the per-kind rule is the sim's too.
    static_assert(kRadarRadiusTiles == protekt::sim::kRadarRadiusTiles);
    static_assert(kScoutRadarRadiusTiles == protekt::sim::kScoutRadarRadiusTiles);
    const Sim sim = Sim::create(Scenario{
        1, {{UnitKind::Scavenger, Side::Player, 40, 40}, {UnitKind::Scout, Side::Player, 44, 40}}});
    for (const Unit& unit : sim.units()) {
        EXPECT_EQ(viewer_radar_radius(sim, unit.id), protekt::sim::radar_radius_tiles(unit.kind));
    }
}

TEST(RadarLitter, APieceInReachIsASmallWhiteMarkWhereAUnitAtThatSpotWouldBe) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    const protekt::sim::Scrap piece{units.at(1).x, units.at(1).y};
    const std::vector<RadarMark> litter
        = radar_litter(std::span{&piece, 1}, units, UnitId{1}, 0.0F, kPanel);
    const std::vector<RadarMark> unit_marks = radar_marks(units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(litter.size(), 1U);
    ASSERT_EQ(unit_marks.size(), 2U);
    EXPECT_EQ(litter.front().tone, RadarTone::Litter);
    EXPECT_EQ(litter.front().shape, RadarShape::Square);
    EXPECT_NEAR(litter.front().px, unit_marks.at(1).px, kTolerance);
    EXPECT_NEAR(litter.front().py, unit_marks.at(1).py, kTolerance);
    EXPECT_LT(litter.front().half, unit_marks.at(0).half) << "small: smaller than you are";
}

TEST(RadarLitter, TheLitterIsLeftAtItsOldSizeWhenTheDotsHalve) {
    // Round 10 asked for the red and green DOTS at half size and nothing else, so a piece of scrap
    // keeps 0.011 of the panel's width a side-half (3.6 px at 330) -- which makes it larger than a
    // dot now. Pinned as a literal so the next change to either is a decision and not a drift.
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    const protekt::sim::Scrap piece{units.at(1).x, units.at(1).y};
    const std::vector<RadarMark> litter
        = radar_litter(std::span{&piece, 1}, units, UnitId{1}, 0.0F, kPanel);
    ASSERT_EQ(litter.size(), 1U);
    EXPECT_NEAR(litter.front().half, kPanel.width * 0.011F, 1.0e-4F);
}

TEST(RadarLitter, APiecePastTheReachIsNotOnTheRadarAndNoViewerMeansNone) {
    const std::vector<Unit> units = with_viewer({});
    const auto piece_at = [&](float tiles) {
        return protekt::sim::Scrap{
            Fixed::from_raw(units.front().x.raw + static_cast<std::int32_t>(tiles * Fixed::kOne)),
            units.front().y};
    };
    const protekt::sim::Scrap in = piece_at(static_cast<float>(kRadarRadiusTiles) - 1.0F);
    const protekt::sim::Scrap out = piece_at(static_cast<float>(kRadarRadiusTiles) + 1.0F);
    EXPECT_EQ(radar_litter(std::span{&in, 1}, units, UnitId{1}, 0.0F, kPanel).size(), 1U);
    EXPECT_TRUE(radar_litter(std::span{&out, 1}, units, UnitId{1}, 0.0F, kPanel).empty());
    EXPECT_TRUE(radar_litter(std::span{&in, 1}, units, UnitId{}, 0.0F, kPanel).empty());
}

// ---------------------------------------------------------------- biometal pools

TEST(RadarPools, APoolInReachIsAWhiteOutlineWhereAUnitAtItsMiddleWouldBe) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    // The pool whose tile holds that unit: its middle is the tile centre.
    const protekt::sim::Pool pool{units.at(1).x.floor_int(), units.at(1).y.floor_int()};
    const std::vector<RadarMark> marks
        = radar_pools(std::span{&pool, 1}, units, UnitId{1}, 0.0F, kPanel);
    const RadarMark blip = radar_marks(units, UnitId{1}, 0.0F, kPanel).at(1);
    ASSERT_EQ(marks.size(), 1U);
    EXPECT_EQ(marks.front().tone, RadarTone::Litter) << "white: whatever a scavenger can collect";
    EXPECT_EQ(marks.front().shape, RadarShape::Hollow) << "an outline, so it reads as a place";
    EXPECT_NEAR(marks.front().px, blip.px, 1.5F * blip.half);
    EXPECT_NEAR(marks.front().py, blip.py, 1.5F * blip.half);
}

TEST(RadarPools, ThePoolsReachIsTheViewersRadarAndNoViewerMeansNone) {
    const std::vector<Unit> units = with_viewer({});
    const int vx = units.front().x.floor_int();
    const int vy = units.front().y.floor_int();
    const protekt::sim::Pool in{vx + kRadarRadiusTiles - 2, vy};
    const protekt::sim::Pool out{vx + kRadarRadiusTiles + 2, vy};
    EXPECT_EQ(radar_pools(std::span{&in, 1}, units, UnitId{1}, 0.0F, kPanel).size(), 1U);
    EXPECT_TRUE(radar_pools(std::span{&out, 1}, units, UnitId{1}, 0.0F, kPanel).empty());
    EXPECT_TRUE(radar_pools(std::span{&in, 1}, units, UnitId{}, 0.0F, kPanel).empty());
}

// ---------------------------------------------------------------- the detection model
//
// Harri, 2026-11-03: a stationary enemy shows only as a sweep passes and fades within a second; a
// moving one shows at all times; a sweep happens every five seconds.

/// Whether the hostile (the second unit) is on the panel at `tick`, and with what alpha (-1 = no).
float hostile_alpha_at(const std::vector<Unit>& units, protekt::sim::Tick tick) {
    const std::vector<RadarMark> shown
        = radar_detect(radar_marks(units, UnitId{1}, 0.0F, kPanel), units, tick);
    for (const RadarMark& mark : shown) {
        if (mark.tone == RadarTone::Hostile) {
            return mark.alpha;
        }
    }
    return -1.0F;
}

TEST(RadarDetection, ASweepHappensEveryFiveSeconds) {
    EXPECT_EQ(protekt::game::kRadarSweepSeconds, 5);
    EXPECT_EQ(kRadarSweepIntervalTicks, 5U * protekt::sim::kTicksPerSecond);
    EXPECT_TRUE(radar_sweeping(0));
    EXPECT_FALSE(radar_sweeping(kRadarSweepIntervalTicks - 1));
    EXPECT_TRUE(radar_sweeping(kRadarSweepIntervalTicks));
    EXPECT_FALSE(radar_sweeping(kRadarSweepIntervalTicks + 1));
    EXPECT_TRUE(radar_sweeping(3 * kRadarSweepIntervalTicks));
    int sweeps = 0;
    for (protekt::sim::Tick tick = 1; tick <= 10 * protekt::sim::kTicksPerSecond; ++tick) {
        sweeps += radar_sweeping(tick) ? 1 : 0;
    }
    EXPECT_EQ(sweeps, 2) << "two sweeps in ten seconds";
}

TEST(RadarDetection, AStationaryEnemyIsAbsentThenBlipsAtASweepThenIsGoneWithinASecond) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    const protekt::sim::Tick sweep = 2 * kRadarSweepIntervalTicks;
    EXPECT_EQ(hostile_alpha_at(units, sweep - 1), -1.0F) << "between sweeps it is not there";
    EXPECT_EQ(hostile_alpha_at(units, sweep - 70), -1.0F);
    EXPECT_EQ(hostile_alpha_at(units, sweep), 1.0F) << "the sweep shows it at full strength";
    float last = 1.0F;
    for (protekt::sim::Tick after = 1; after < kRadarBlipFadeTicks; ++after) {
        const float alpha = hostile_alpha_at(units, sweep + after);
        EXPECT_GT(alpha, 0.0F) << after;
        EXPECT_LT(alpha, last) << "it fades gradually, a little each tick: " << after;
        last = alpha;
    }
    EXPECT_EQ(hostile_alpha_at(units, sweep + kRadarBlipFadeTicks), -1.0F)
        << "gone within a second";
    EXPECT_EQ(hostile_alpha_at(units, sweep + kRadarSweepIntervalTicks - 1), -1.0F);
    EXPECT_EQ(hostile_alpha_at(units, sweep + kRadarSweepIntervalTicks), 1.0F)
        << "and the next sweep shows it again";
    EXPECT_LE(kRadarBlipFadeTicks, protekt::sim::kTicksPerSecond) << "within a second";
}

TEST(RadarDetection, AMovingEnemyIsOnThePanelAtAllTimes) {
    std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    units.at(1).vy.raw = 1; // any velocity at all is moving
    for (protekt::sim::Tick tick = 0; tick < 3 * kRadarSweepIntervalTicks; ++tick) {
        EXPECT_EQ(hostile_alpha_at(units, tick), 1.0F) << tick;
    }
    units.at(1).vy.raw = 0;
    units.at(1).vx.raw = -1;
    EXPECT_EQ(hostile_alpha_at(units, kRadarSweepIntervalTicks / 2), 1.0F) << "either axis counts";
}

TEST(RadarDetection, OnlyHostilesAreSweptYourOwnAndYouAreAlwaysThere) {
    const std::vector<Unit> units = with_viewer(
        {at_bearing(2, 20.0F, 30.0F, Side::Enemy), at_bearing(3, 15.0F, -40.0F, Side::Player)});
    const std::vector<RadarMark> shown
        = radar_detect(radar_marks(units, UnitId{1}, 0.0F, kPanel), units, 75);
    ASSERT_EQ(shown.size(), 2U) << "you and your friend, but no hostile between sweeps";
    EXPECT_EQ(shown.at(0).tone, RadarTone::You);
    EXPECT_EQ(shown.at(1).tone, RadarTone::Yours);
    EXPECT_EQ(shown.at(1).alpha, 1.0F);
}

TEST(RadarDetection, TheDetectionsAreTheMarksThatSurviveAndNeverReachPastTheRadius) {
    std::vector<Unit> units = with_viewer(
        {at_bearing(2, 20.0F, 30.0F, Side::Enemy), at_bearing(3, 50.0F, 90.0F, Side::Enemy),
         at_bearing(4, 30.0F, 200.0F, Side::Enemy), at_bearing(5, 10.0F, 10.0F, Side::Player)});
    units.at(3).vx.raw = 100; // 30 tiles away, moving
    units.at(2).vx.raw = 100; // 50 tiles away, moving: out of reach
    const std::vector<RadarDetection> seen
        = radar_detections(units, UnitId{1}, kRadarRadiusTiles, 75);
    ASSERT_EQ(seen.size(), 1U) << "only the moving hostile in reach: 20 tiles is between sweeps";
    EXPECT_EQ(seen.front().unit, UnitId{4});
    EXPECT_EQ(seen.front().alpha, 1.0F);
    // On a sweep the same call finds the stationary one too, and the marks agree id for id.
    const std::vector<RadarDetection> swept
        = radar_detections(units, UnitId{1}, kRadarRadiusTiles, kRadarSweepIntervalTicks);
    std::vector<UnitId> from_detections;
    from_detections.reserve(swept.size());
    for (const RadarDetection& d : swept) {
        from_detections.push_back(d.unit);
    }
    std::vector<UnitId> from_marks;
    from_marks.reserve(swept.size());
    for (const RadarMark& mark : radar_detect(radar_marks(units, UnitId{1}, 0.0F, kPanel), units,
                                              kRadarSweepIntervalTicks)) {
        if (mark.tone == RadarTone::Hostile) {
            from_marks.push_back(mark.unit);
        }
    }
    EXPECT_EQ(from_detections, from_marks);
    EXPECT_EQ(from_detections.size(), 2U);
    EXPECT_TRUE(radar_detections(units, UnitId{99}, kRadarRadiusTiles, 0).empty());
    EXPECT_TRUE(radar_detections(units, UnitId{1}, 0, 0).empty());
    units.at(1).alive = false;
    EXPECT_EQ(
        radar_detections(units, UnitId{1}, kRadarRadiusTiles, kRadarSweepIntervalTicks).size(), 1U)
        << "a dead hostile is not detected";
}

TEST(RadarDetection, TheAlphaIsAFunctionOfTheTickAndTheUnitAlone) {
    Unit still = unit_at(2, 10.0F, 10.0F, Side::Enemy);
    EXPECT_EQ(radar_blip_alpha(still, 0), 1.0F);
    EXPECT_EQ(radar_blip_alpha(still, kRadarSweepIntervalTicks), 1.0F);
    EXPECT_FLOAT_EQ(radar_blip_alpha(still, kRadarBlipFadeTicks / 2), 0.5F);
    EXPECT_EQ(radar_blip_alpha(still, kRadarBlipFadeTicks), 0.0F);
}

// ------------------------------------------------ firing counts as moving, and the five-second
// tail
//
// Harri, 2026-11-04: "Yes, firing counts as moving. If they stop firing, let's say they stay on the
// radar for another five seconds, and then become invisible in the radar for as long as they don't
// move or fire again." The tests below that carry a LITERAL tick are the anchors for the tail's
// length: they say 31 and 181 and 182 in plain numbers (30 ticks a second, five seconds, so 150
// ticks after the last active tick, 31 + 150 = 181), and would go red if the constant moved. Tick
// 31 is chosen so that 181 and 182 are both past the sweep at 150 and its one-second fade, which
// would otherwise show the unit by a different rule and prove nothing about the tail.

using protekt::game::RadarActivity;
using Shot = protekt::sim::Sim::Shot;

/// Whether the hostile is on the panel at `tick` as `activity` knows it, and with what alpha.
float hostile_alpha_with(const std::vector<Unit>& units, protekt::sim::Tick tick,
                         const RadarActivity& activity) {
    const std::vector<RadarMark> shown
        = radar_detect(radar_marks(units, UnitId{1}, 0.0F, kPanel), units, tick, &activity);
    for (const RadarMark& mark : shown) {
        if (mark.tone == RadarTone::Hostile) {
            return mark.alpha;
        }
    }
    return -1.0F;
}

/// One sim step at `tick` in which the hostile (unit 2) fired at the viewer and moved not at all.
void fire_at(RadarActivity& activity, const std::vector<Unit>& units, protekt::sim::Tick tick) {
    const std::array<Shot, 1> shots{Shot{UnitId{2}, UnitId{1}}};
    activity.observe(units, shots, tick);
}

TEST(RadarTail, AnEnemyThatFiresButDoesNotMoveIsOnThePanelBetweenSweeps) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    ASSERT_EQ(units.at(1).vx.raw, 0);
    ASSERT_EQ(units.at(1).vy.raw, 0);
    RadarActivity activity;
    // Time runs forward: a shot every 15 ticks from tick 31 to tick 181, never moving, and the
    // radar asked on every tick. Tick 100 is between sweeps.
    for (protekt::sim::Tick tick = 31; tick <= 181; ++tick) {
        if ((tick - 31) % 15 == 0) {
            fire_at(activity, units, tick);
        }
        EXPECT_EQ(hostile_alpha_with(units, tick, activity), 1.0F) << tick;
    }
    // Without the activity (a frame that never heard of it) the same unit is a stationary one.
    EXPECT_EQ(hostile_alpha_at(units, 100), -1.0F);
}

TEST(RadarTail, AMovingEnemyThatStopsStaysForFiveSecondsThenGoesAndStaysGone) {
    std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    RadarActivity activity;
    units.at(1).vx.raw = 1000; // moving on tick 31 and no longer after
    activity.observe(units, {}, 31);
    units.at(1).vx.raw = 0;
    EXPECT_EQ(hostile_alpha_with(units, 31, activity), 1.0F);
    EXPECT_EQ(hostile_alpha_with(units, 100, activity), 1.0F) << "in the tail";
    EXPECT_EQ(hostile_alpha_with(units, 181, activity), 1.0F)
        << "31 + 150: the last tick of the five seconds";
    EXPECT_EQ(hostile_alpha_with(units, 182, activity), -1.0F) << "one tick past it, it is gone";
    // And it stays gone while it neither moves nor fires: observing quiet steps changes nothing.
    for (protekt::sim::Tick tick = 182; tick < 299; ++tick) {
        activity.observe(units, {}, tick);
        EXPECT_EQ(hostile_alpha_with(units, tick, activity), -1.0F) << tick;
    }
}

TEST(RadarTail, AnEnemyThatStopsFiringStaysForFiveSecondsThenGoes) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    RadarActivity activity;
    fire_at(activity, units, 31);
    EXPECT_EQ(hostile_alpha_with(units, 181, activity), 1.0F);
    EXPECT_EQ(hostile_alpha_with(units, 182, activity), -1.0F);
    // The tail runs from the LAST shot, not the first.
    fire_at(activity, units, 100);
    EXPECT_EQ(hostile_alpha_with(units, 182, activity), 1.0F);
    EXPECT_EQ(hostile_alpha_with(units, 250, activity), 1.0F);
    EXPECT_EQ(hostile_alpha_with(units, 251, activity), -1.0F) << "100 + 150 = 250";
}

TEST(RadarTail, AnEnemyThatMovesOrFiresAgainComesBack) {
    std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    RadarActivity activity;
    fire_at(activity, units, 31);
    ASSERT_EQ(hostile_alpha_with(units, 200, activity), -1.0F) << "gone by now";
    units.at(1).vy.raw = -1;
    activity.observe(units, {}, 200);
    units.at(1).vy.raw = 0;
    EXPECT_EQ(hostile_alpha_with(units, 200, activity), 1.0F) << "moving again";
    EXPECT_EQ(hostile_alpha_with(units, 350, activity), 1.0F);
    EXPECT_EQ(hostile_alpha_with(units, 351, activity), -1.0F);
    fire_at(activity, units, 400);
    EXPECT_EQ(hostile_alpha_with(units, 400, activity), 1.0F) << "firing again";
}

TEST(RadarTail, TheTailIsItsOwnConstantAndNotTheSweepsOrTheFades) {
    // Today all of 5 s and 5 s; the point is that they are three names. The tail is pinned in
    // plain numbers here, and its behaviour in plain ticks in the tests above.
    EXPECT_EQ(protekt::game::kRadarActiveTailSeconds, 5);
    EXPECT_EQ(protekt::game::kRadarActiveTailTicks, 150U);
    EXPECT_EQ(kRadarSweepIntervalTicks, 150U);
    EXPECT_EQ(kRadarBlipFadeTicks, 30U);
}

TEST(RadarTail, OnlyTheShootersAndMoversAreRememberedAndOnlyForTheTail) {
    std::vector<Unit> units = with_viewer(
        {at_bearing(2, 20.0F, 30.0F, Side::Enemy), at_bearing(3, 25.0F, 90.0F, Side::Enemy)});
    RadarActivity activity;
    fire_at(activity, units, 31); // unit 2 fires; unit 3 is quiet
    EXPECT_TRUE(activity.recently_active(UnitId{2}, 31));
    EXPECT_FALSE(activity.recently_active(UnitId{3}, 31));
    EXPECT_FALSE(activity.recently_active(UnitId{2}, 30)) << "not before it happened";
    EXPECT_TRUE(activity.recently_active(UnitId{2}, 181));
    EXPECT_FALSE(activity.recently_active(UnitId{2}, 182));
    units.at(2).alive = false;
    units.at(2).vx.raw = 5;
    activity.observe(units, {}, 40);
    EXPECT_FALSE(activity.recently_active(UnitId{3}, 40)) << "a dead unit does not move";
    // Old entries are dropped as they are seen.
    activity.observe(units, {}, 400);
    EXPECT_FALSE(activity.recently_active(UnitId{2}, 31));
}

TEST(RadarTail, TheDetectionsAndTheMarksAgreeAboutAFiringEnemy) {
    const std::vector<Unit> units = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Enemy)});
    RadarActivity activity;
    fire_at(activity, units, 31);
    const std::vector<RadarDetection> seen
        = radar_detections(units, UnitId{1}, kRadarRadiusTiles, 100, &activity);
    ASSERT_EQ(seen.size(), 1U);
    EXPECT_EQ(seen.front().unit, UnitId{2});
    EXPECT_EQ(seen.front().alpha, 1.0F);
    EXPECT_TRUE(radar_detections(units, UnitId{1}, kRadarRadiusTiles, 200, &activity).empty());
    // Your own side is not filtered by it: hostile-only filtering is as it was.
    const std::vector<Unit> mixed = with_viewer({at_bearing(2, 20.0F, 30.0F, Side::Player)});
    const std::vector<RadarMark> shown
        = radar_detect(radar_marks(mixed, UnitId{1}, 0.0F, kPanel), mixed, 200, &activity);
    ASSERT_EQ(shown.size(), 2U);
    EXPECT_EQ(shown.at(1).tone, RadarTone::Yours);
}

} // namespace

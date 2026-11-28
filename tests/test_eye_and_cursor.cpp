// G19, THE EYE AND THE CURSOR: both must know how tall a unit is. His words: "I had to point at
// the BOTTOM of the Walker and hit X. Then, when I was inside it, I could only see the INSIDE of
// the Walker." One cause: the heights landed in the sim (`sim::body_height_of`, the walker 2.71 m)
// and two readers kept a tank-sized number -- the pick box (1.8 m for every vehicle) and the eye
// (2.04 m over the hull for every vehicle, inside the walker's 2.71 m body).
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <optional>
#include <vector>

#include "protekt/app/player_view.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/input/input.hpp"
#include "protekt/math/math.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {
namespace {

using sim::Side;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr game::Extent kExtent{1280, 720};
/// How far in front of a unit the test's eye stands, in metres: well outside every box.
constexpr float kStandOffMetres = 12.0F;
/// How far BESIDE the unit the miss is aimed, in metres: two tiles, past the 1.5 m half-width of
/// a vehicle's box (`kPickUnitRadiusTiles`), so the ray passes the unit by a clear half metre.
constexpr float kBesideMetres = 2.0F * game::kMetresPerTile;

float metres(sim::Fixed value) {
    return static_cast<float>(value.raw) / static_cast<float>(sim::Fixed::kOne)
           * game::kMetresPerTile;
}

/// A tile whose ground is level, so the hull does not lean and the eye's height over the hull is
/// plain subtraction (the lean is test_view_tilt.cpp's).
std::array<int, 2> level_tile(int from_x) {
    for (int ty = 20; ty < 220; ++ty) {
        for (int tx = from_x; tx < 220; ++tx) {
            if (game::ground_normal(kSeed, sim::Fixed::from_int(tx), sim::Fixed::from_int(ty))
                == math::Vec3{0.0F, 1.0F, 0.0F}) {
                return {tx, ty};
            }
        }
    }
    return {from_x, 40};
}

struct Solo {
    sim::Sim sim;
    sim::UnitId id{};
};

/// One unit of `kind`, the player's, alone on level ground.
Solo solo(UnitKind kind) {
    const std::array<int, 2> tile = level_tile(30);
    Solo s{sim::Sim::create(sim::Scenario{kSeed, {{kind, Side::Player, tile[0], tile[1]}}}), {}};
    s.id = s.sim.units().front().id;
    return s;
}

struct Shot {
    bool hit{};
    bool on_screen{};
};

/// A level eye `kStandOffMetres` south of the unit looks north at the world point (`offset_x`
/// metres east of the unit, `height` metres above the ground it is drawn on); the pixel that
/// point projects to is picked. `hit` is whether the pick names this unit.
Shot aim_at(const Solo& s, float offset_x, float height) {
    const sim::Unit& unit = s.sim.units().front();
    const float x = metres(unit.x);
    const float z = metres(unit.y);
    const float ground = game::ground_metres(kSeed, unit.x, unit.y);
    game::SceneOptions options;
    options.seed = kSeed;
    options.extent = kExtent;
    options.camera.x = x;
    options.camera.y = ground + 1.5F;
    options.camera.z = z - kStandOffMetres;
    options.camera.yaw = 0.0F; // +Z, north, at the unit
    options.camera.pitch = 0.0F;
    const game::Projected p
        = game::project(options.camera, kExtent, x + offset_x, ground + height, z);
    const bool on_screen
        = p.depth > 0.0F && p.x >= 0.0F && p.x < 1280.0F && p.y >= 0.0F && p.y < 720.0F;
    const game::Pick picked = game::pick(s.sim, options, p.x, p.y);
    return Shot{picked.unit == s.id, on_screen};
}

constexpr std::array<UnitKind, 3> kKinds{UnitKind::Walker, UnitKind::Turret, UnitKind::Tank};
/// Where up the body the cursor is held, as a fraction of the unit's own height: its middle, the
/// walker's cockpit (three quarters up a 2.71 m walker is 2.03 m, in its hips), and its roof.
constexpr std::array<float, 3> kUp{0.5F, 0.75F, 0.97F};

TEST(G19Pick, ACursorOnAUnitsOwnBodyHitsItAndOneOnTheTileBesideItDoesNot) {
    for (const UnitKind kind : kKinds) {
        const Solo s = solo(kind);
        const float h = game::body_height_metres(kind);
        for (const float up : kUp) {
            const Shot on = aim_at(s, 0.0F, up * h);
            const Shot beside = aim_at(s, kBesideMetres, up * h);
            std::cout << std::format("[ G19 pick ] kind {:2} height {:.3f} m, box {:.3f} m: at "
                                     "{:.3f} m on the body {}, beside it {}\n",
                                     static_cast<int>(kind), h,
                                     game::unit_box_height_metres(s.sim.units().front()), up * h,
                                     on.hit ? "HIT" : "miss", beside.hit ? "HIT" : "miss");
            ASSERT_TRUE(on.on_screen && beside.on_screen) << "the test's own framing";
            EXPECT_TRUE(on.hit) << "kind " << static_cast<int>(kind) << " at " << up * h << " m";
            EXPECT_FALSE(beside.hit)
                << "kind " << static_cast<int>(kind) << " beside, at " << up * h << " m";
        }
    }
}

TEST(G19Pick, TheWalkersBoxIsItsOwnHeightAndNoShortVehiclesBoxShrank) {
    // The box is the unit's own height, the sim's, never less than the old 1.8 m floor.
    EXPECT_FLOAT_EQ(game::unit_box_height_metres(UnitKind::Walker),
                    game::body_height_metres(UnitKind::Walker));
    EXPECT_NEAR(game::unit_box_height_metres(UnitKind::Walker), 2.71F, 0.0005F);
    for (const UnitKind kind :
         {UnitKind::Tank, UnitKind::Turret, UnitKind::MortarBike, UnitKind::Apc,
          UnitKind::HoverTank, UnitKind::Scavenger, UnitKind::Recycler}) {
        EXPECT_FLOAT_EQ(game::unit_box_height_metres(kind), game::kPickBoxFloorMetres)
            << "kind " << static_cast<int>(kind) << " keeps the 1.8 m box it had";
    }
    // Above the walker's roof is not the walker: the box is its height, not a guess over it.
    const Solo s = solo(UnitKind::Walker);
    EXPECT_FALSE(aim_at(s, 0.0F, game::body_height_metres(UnitKind::Walker) + 0.3F).hit);
}

/// The driven eye's height above the hull's base, on level ground, at `position`.
float eye_over_hull(const Solo& s, game::CameraPosition position) {
    game::Session session{s.id};
    sim::Sim sim = s.sim;
    game::SceneOptions options;
    options.seed = kSeed;
    options.extent = kExtent;
    while (session.camera_position() != position) {
        // V, the one way the position turns (the session has no setter).
        input::InputFrame frame;
        frame.keys.push_back(input::KeyEvent{input::kKeyV, true, false});
        std::vector<sim::Order> out;
        session.frame(frame, sim, options, out);
    }
    const game::Camera camera = camera_for(s.sim, session, kSeed, std::nullopt);
    const sim::Unit& unit = s.sim.units().front();
    return camera.y - (game::ground_metres(kSeed, unit.x, unit.y) + game::kRideHeightMetres);
}

constexpr std::array<game::CameraPosition, 3> kPositions{
    game::CameraPosition::Barrel, game::CameraPosition::Chase, game::CameraPosition::HighChase};

TEST(G19Eye, TheDrivenEyeStandsOverItsOwnUnitsRoofForEveryKind) {
    for (const UnitKind kind : kKinds) {
        const Solo s = solo(kind);
        // The roof, above the hull's base: the body is drawn from its base up to its height.
        const float roof = game::body_height_metres(kind);
        for (const game::CameraPosition position : kPositions) {
            const float eye = eye_over_hull(s, position);
            std::cout << std::format("[ G19 eye ] kind {:2} position {}: roof {:.3f} m, eye {:.3f} "
                                     "m over the hull, {:+.3f} m over the roof\n",
                                     static_cast<int>(kind), static_cast<int>(position), roof, eye,
                                     eye - roof);
            EXPECT_GT(eye, roof + 0.5F) << "kind " << static_cast<int>(kind) << " position "
                                        << static_cast<int>(position) << ": the eye is in the hull";
        }
    }
}

TEST(G19Eye, TheTanksEyeIsWhereItWasAtEveryPosition) {
    // The tank's numbers before G19, composed from the same constants they always were.
    const Solo s = solo(UnitKind::Tank);
    EXPECT_NEAR(eye_over_hull(s, game::CameraPosition::Barrel), kEyeAboveHullMetres, 1.0e-4F);
    EXPECT_NEAR(eye_over_hull(s, game::CameraPosition::Chase), kEyeAboveHullMetres, 1.0e-4F);
    EXPECT_NEAR(eye_over_hull(s, game::CameraPosition::HighChase),
                game::kTankBarrelAxisMetres + kHighChaseLiftMetres, 1.0e-4F);
    EXPECT_NEAR(kEyeAboveHullMetres, 2.04F, 1.0e-4F) << "the barrel eye, 2.04 m, as it was";
    // The rule, stated: the eye is the tank's 0.74 m over the DRIVEN unit's roof.
    EXPECT_NEAR(kEyeAboveRoofMetres, 0.74F, 1.0e-4F);
    const Solo walker = solo(UnitKind::Walker);
    EXPECT_NEAR(eye_over_hull(walker, game::CameraPosition::Barrel),
                game::body_height_metres(UnitKind::Walker) + kEyeAboveRoofMetres, 1.0e-4F);
}

TEST(G19Eye, NothingOfTheDrivenWalkerIsDrawnAtOrAboveItsEye) {
    // He saw the walker's INSIDE: the eye was in its body. With the eye over the roof, nothing of
    // the hull drawn round it may come within the near plane of it from below, or stand above it.
    const Solo s = solo(UnitKind::Walker);
    const game::Session session{s.id};
    game::SceneOptions options;
    options.seed = kSeed;
    options.extent = kExtent;
    options.driven_unit = s.id;
    options.camera = camera_for(s.sim, session, kSeed, std::nullopt);
    const game::Scene scene = game::build_scene(s.sim, options);
    const std::size_t world = std::min(scene.world_vertex_count, scene.vertices.size());
    float top = -1.0e9F;
    std::size_t near_eye = 0;
    for (std::size_t i = 0; i < world; ++i) {
        const std::array<float, 3>& v = scene.vertices.at(i).position;
        // Round the eye, and below the sky: the unit's own mesh and the ground under it.
        if (std::abs(v[0] - options.camera.x) < 3.0F && std::abs(v[2] - options.camera.z) < 3.0F
            && v[1] < options.camera.y + 2.0F) {
            top = std::max(top, v[1]);
            ++near_eye;
        }
    }
    std::cout << std::format(
        "[ G19 eye ] walker: eye at {:.3f} m, the highest thing drawn within 3 "
        "m of it at {:.3f} m ({} vertices), {:.3f} m under it\n",
        options.camera.y, top, near_eye, options.camera.y - top);
    ASSERT_GT(near_eye, 0U) << "the walker is drawn round the eye";
    EXPECT_LT(top, options.camera.y - math::kNearPlane) << "the eye is inside the walker";
}

} // namespace
} // namespace protekt::app

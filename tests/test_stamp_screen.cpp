// G40: the build's stamp on the screen. It is OFF in every shared rig (a vertex list carrying the
// commit would move every golden with every commit), and ON in the game.
#include <gtest/gtest.h>

#include <cstddef>

#include "protekt/game/scene.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using protekt::game::Scene;
using protekt::game::SceneOptions;

SceneOptions rig() {
    SceneOptions options;
    options.seed = 42;
    options.radius_tiles = 8;
    options.show_ship_gauge = false;
    options.show_ledger = false;
    return options;
}

TEST(StampScreen, EmitsNothingUnlessAsked) {
    const protekt::sim::Sim sim = protekt::sim::Sim::create(protekt::sim::Scenario{42, {}});
    SceneOptions off = rig();
    EXPECT_FALSE(off.show_stamp); // the default: every golden's rig reads it
    SceneOptions on = rig();
    on.show_stamp = true;
    const Scene without = protekt::game::build_scene(sim, off);
    const Scene with = protekt::game::build_scene(sim, on);
    EXPECT_GT(with.vertices.size(), without.vertices.size());
    // Asked for twice, the same bytes: the stamp is a pure function of the build.
    const Scene again = protekt::game::build_scene(sim, on);
    ASSERT_EQ(again.vertices.size(), with.vertices.size());
    for (std::size_t i = 0; i < with.vertices.size(); ++i) {
        EXPECT_EQ(again.vertices.at(i).position, with.vertices.at(i).position);
    }
}

} // namespace

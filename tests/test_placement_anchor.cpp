// G143: THE OUTLINE IS CENTRED. The owner: "the green or red outline where the building will go
// should be centered at the spot I'm pointing at.  Right now, the spot that I'm pointing at is the
// corner of the building."
//
// The rule: the pointed tile is the footprint's centre tile; an EVEN side has two, and the pointed
// one is the north-west of them (a side of n tiles starts (n - 1) / 2 before the pointed tile).
// The sim's `Place` order still names the north-west corner; the game converts, once.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

#include "protekt/game/deploy_aim.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/nav_marks.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::game {
namespace {

using sim::Footprint;
using sim::FootprintSize;
using sim::Side;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;

void expect_site(const Footprint& got, const Footprint& want) {
    EXPECT_EQ(got.x, want.x);
    EXPECT_EQ(got.y, want.y);
    EXPECT_EQ(got.width, want.width);
    EXPECT_EQ(got.height, want.height);
}

struct Rig {
    sim::Sim sim;
    SceneOptions options;
    RowState row;
    sim::UnitId driven;
    sim::UnitId constructor;
};

[[nodiscard]] Rig make_rig(std::vector<sim::Spawn> extra, Camera camera, Aim aim) {
    std::vector<sim::Spawn> units{{UnitKind::Tank, Side::Player, 60, 60},
                                  {UnitKind::Constructor, Side::Player, 61, 60}};
    units.insert(units.end(), extra.begin(), extra.end());
    sim::Scenario scenario{kSeed, units};
    scenario.store_capacity = 1000;
    scenario.start_ore = 1000;
    Rig r{};
    r.sim = sim::Sim::create(scenario);
    r.driven = r.sim.units().at(0).id;
    r.constructor = r.sim.units().at(1).id;
    r.options.seed = kSeed;
    r.options.extent = Extent{1280, 720};
    r.options.camera = camera;
    r.options.viewer_unit = r.driven;
    r.options.aim = aim;
    r.row.update(r.sim, Side::Player, 0);
    r.options.row = &r.row;
    return r;
}

constexpr Camera kYardCamera{120.0F, 20.0F, 120.0F, 0.0F, 0.0F};
constexpr Aim kYardAim{640.0F, 700.0F};

void press(const Rig& r, Session& session, std::vector<sim::Order>& orders, std::int32_t code) {
    input::InputFrame frame{};
    frame.keys.push_back(input::KeyEvent{code, true, false});
    session.frame(frame, r.sim, r.options, orders);
}

void open_panel(const Rig& r, Session& session, std::vector<sim::Order>& orders) {
    for (int slot = 0; slot < 10; ++slot) {
        if (session.selection().size() == 1U
            && session.selection().units().front() == r.constructor) {
            break;
        }
        press(r, session, orders, input::kKeyF1 + slot);
    }
    press(r, session, orders, input::kKey1 + 2); // `3 Construct`
}

/// The x and z span, in TILES, of the outline's green or red strokes (the ghost is left out).
struct Span {
    float west{1.0e9F};
    float east{-1.0e9F};
    float north{1.0e9F};
    float south{-1.0e9F};
};
[[nodiscard]] Span outline_span(const Rig& r, DeployPreview preview) {
    preview.ghost.reset();
    SceneOptions options = r.options;
    options.deploy_preview = preview;
    const math::Vec3 colour = preview.valid ? kDeployPreviewColour : kDeployPreviewBlockedColour;
    Span span;
    for (const SceneVertex& v : build_scene(r.sim, options).vertices) {
        if (v.colour[0] == colour.at(0) && v.colour[1] == colour.at(1)
            && v.colour[2] == colour.at(2)) {
            span.west = std::min(span.west, v.position.at(0) / kMetresPerTile);
            span.east = std::max(span.east, v.position.at(0) / kMetresPerTile);
            span.north = std::min(span.north, v.position.at(2) / kMetresPerTile);
            span.south = std::max(span.south, v.position.at(2) / kMetresPerTile);
        }
    }
    return span;
}

// --------------------------------------------------------------------------- the rule itself

TEST(PlacementAnchor, ThePointedTileIsTheNorthWestOfTheCentreTilesForEverySize) {
    expect_site(placement_site(FootprintSize{1, 1}, 100, 100), Footprint{100, 100, 1, 1});
    expect_site(placement_site(FootprintSize{2, 2}, 100, 100), Footprint{100, 100, 2, 2});
    expect_site(placement_site(FootprintSize{4, 4}, 100, 100), Footprint{99, 99, 4, 4});
    expect_site(placement_site(FootprintSize{8, 8}, 100, 100), Footprint{97, 97, 8, 8});
    expect_site(placement_site(FootprintSize{8, 4}, 100, 100), Footprint{97, 99, 8, 4});
    expect_site(placement_site(FootprintSize{4, 8}, 100, 100), Footprint{99, 97, 4, 8});
}

// ------------------------------------------------- the outline and the building, one rectangle

struct Case {
    int digit;
    bool turned;
    UnitKind kind;
    FootprintSize size;
};

TEST(PlacementAnchor, TheOutlineIsWhereTheBuildingLands) {
    for (const Case c :
         {Case{1, false, UnitKind::Power, {4, 4}}, Case{2, false, UnitKind::Factory, {8, 8}},
          Case{7, false, UnitKind::TrainingCentre, {8, 4}},
          Case{7, true, UnitKind::TrainingCentre, {4, 8}}}) {
        SCOPED_TRACE(::testing::Message() << "row " << c.digit << (c.turned ? " turned" : ""));
        const Rig bare = make_rig({}, kYardCamera, kYardAim);
        const NavAim aim = nav_aim(bare.sim, bare.options);
        ASSERT_TRUE(aim.on_ground());
        // Everything the tree asks for stands far off; the relay bunker touches the site's east.
        const Footprint want{aim.tile_x - ((c.size.width - 1) / 2),
                             aim.tile_y - ((c.size.height - 1) / 2), c.size.width, c.size.height};
        const Rig r
            = make_rig({{UnitKind::RelayBunker, Side::Player, want.x + want.width, aim.tile_y},
                        {UnitKind::Power, Side::Player, 150, 150},
                        {UnitKind::Power, Side::Player, 160, 150},
                        {UnitKind::Power, Side::Player, 170, 150},
                        {UnitKind::Power, Side::Player, 180, 150},
                        {UnitKind::Factory, Side::Player, 150, 170},
                        {UnitKind::Armory, Side::Player, 170, 170},
                        {UnitKind::GunTower, Side::Player, 180, 170}},
                       kYardCamera, kYardAim);
        Session session{r.driven};
        std::vector<sim::Order> orders;
        open_panel(r, session, orders);
        press(r, session, orders, input::kKey1 + (c.digit - 1));
        if (c.turned) {
            press(r, session, orders, input::kKeyGrave);
        }
        const std::optional<Placing> armed = session.placing();
        ASSERT_TRUE(armed.has_value()) << session.message();
        if (!armed.has_value()) {
            return; // ASSERT_TRUE has already reported it; this line is for the analyser
        }
        const DeployPreview preview = placement_preview(r.sim, *armed, aim.tile_x, aim.tile_y);
        ASSERT_TRUE(preview.valid);
        expect_site(preview.site, want);

        const Span drawn = outline_span(r, preview);
        EXPECT_NEAR(drawn.west, static_cast<float>(want.x), 0.2F);
        EXPECT_NEAR(drawn.east, static_cast<float>(want.x + want.width), 0.2F);
        EXPECT_NEAR(drawn.north, static_cast<float>(want.y), 0.2F);
        EXPECT_NEAR(drawn.south, static_cast<float>(want.y + want.height), 0.2F);

        orders.clear();
        press(r, session, orders, input::kKeySpace);
        sim::Sim after = r.sim;
        std::size_t placed = 0;
        for (const sim::Order& order : orders) {
            if (std::holds_alternative<sim::orders::Place>(order.payload)) {
                after.enqueue(order);
                ++placed;
            }
        }
        ASSERT_EQ(placed, 1U) << session.message();
        after.step();
        const sim::Unit& built = after.units().back();
        ASSERT_EQ(built.kind, c.kind);
        expect_site(sim::footprint_around(built), want);
    }
}

// ------------------------------------------------------------------------------ the map's edge

TEST(PlacementAnchor, AFootprintHangingOffTheMapIsRedAndRefused) {
    const Rig r = make_rig({}, kYardCamera, kYardAim);
    // A RELAY BUNKER asks no connection, so only the rectangle is on trial.
    const Placing bunker{UnitKind::RelayBunker, false, 50,
                         sim::footprint_of(UnitKind::RelayBunker)};
    const auto open = [&](const Footprint& f) {
        return f.all_tiles([&](int x, int y) { return sim::tile_passable(kSeed, x, y); });
    };
    constexpr int kLast = sim::kMapTiles - 4; // the last north-west tile of a 4x4
    int tried = 0;
    for (int along = 8; along < sim::kMapTiles - 8 && tried < 4; ++along) {
        // Each edge: a pointed tile whose footprint hangs one tile over, beside open ground.
        struct Edge {
            int x;
            int y;
            Footprint nearest_on_map;
        };
        for (const Edge e :
             {Edge{kLast + 2, along, {kLast, along - 1, 4, 4}},
              Edge{along, kLast + 2, {along - 1, kLast, 4, 4}},
              Edge{0, along, {0, along - 1, 4, 4}}, Edge{along, 0, {along - 1, 0, 4, 4}}}) {
            if (!open(e.nearest_on_map)) {
                continue;
            }
            ++tried;
            const DeployPreview preview = placement_preview(r.sim, bunker, e.x, e.y);
            EXPECT_FALSE(preview.valid) << e.x << "," << e.y;
            EXPECT_FALSE(placement_fits(r.sim, bunker, preview.site)) << "so: no room";
            expect_site(preview.site, Footprint{e.x - 1, e.y - 1, 4, 4}); // never slid back
        }
    }
    EXPECT_GT(tried, 0) << "no open ground at any edge: the test proved nothing";
}

// ------------------------------------------------------------------------- the picker's tile

TEST(PlacementAnchor, ThePickedTileIsFlooredNotRounded) {
    // Looking straight down three quarters of the way across tile (60, 60).
    const Rig r = make_rig(
        {}, Camera{60.75F * kMetresPerTile, 60.0F, 60.75F * kMetresPerTile, 0.0F, -1.5707F},
        Aim{640.0F, 360.0F});
    const Pick picked = pick(r.sim, r.options, 640.0F, 360.0F);
    ASSERT_TRUE(picked.has_tile());
    EXPECT_EQ(picked.tile_x, 60);
    EXPECT_EQ(picked.tile_y, 60);
}

} // namespace
} // namespace protekt::game
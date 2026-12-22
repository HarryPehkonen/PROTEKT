// G86: WHAT YOUR RADAR REACHES. The knowledge model behind `[fog] enabled`: a side knows an enemy
// while one of its own units' radars reaches it, and for `kSightMemoryTicks` after. The sim stays
// honest (the observation lists every enemy, with flags beside it); the VIEW filters. Off, nothing
// here runs and nothing moves.
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/targets.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/sight.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;

Sim make(std::vector<Spawn> spawns, bool sight) {
    Scenario scenario{kSeed, std::move(spawns)};
    scenario.sight = sight;
    return Sim::create(scenario);
}

game::SceneOptions viewer_of(const Sim& sim, UnitId driven) {
    game::SceneOptions options;
    options.viewer_side = Side::Player;
    options.viewer_unit = driven;
    options.driven_unit = driven;
    options.radius_tiles = 400; // the drawn window is not what is under test
    options.camera = game::Camera{128.0F * game::kMetresPerTile, 20.0F,
                                  128.0F * game::kMetresPerTile, 0.0F, 0.0F};
    (void)sim;
    return options;
}

Unit unit_at(UnitKind kind, Side side, std::uint32_t id, std::int32_t tile_x, std::int32_t tile_y) {
    Unit unit{};
    unit.id = UnitId{id};
    unit.kind = kind;
    unit.side = side;
    unit.alive = true;
    unit.x = Fixed::from_int(tile_x);
    unit.y = Fixed::from_int(tile_y);
    return unit;
}

} // namespace

// --------------------------------------------------------------------------------- the table

TEST(Sight, TheTableIsPinnedSoAnEditIsDeliberate) {
    EXPECT_EQ(sight_radius_tiles(UnitKind::Tank), 40);
    EXPECT_EQ(sight_radius_tiles(UnitKind::Scout), 80);
    EXPECT_EQ(sight_radius_tiles(UnitKind::Recycler), 40);
    EXPECT_EQ(sight_radius_tiles(UnitKind::Turret), 40);
    EXPECT_EQ(sight_radius_tiles(UnitKind::DeployedTurret), 40);
    EXPECT_EQ(sight_radius_tiles(UnitKind::GunTower), 40);
    EXPECT_EQ(sight_radius_tiles(UnitKind::GunSpire), 40);
    EXPECT_EQ(sight_radius_tiles(UnitKind::Factory), 0);
    EXPECT_EQ(sight_radius_tiles(UnitKind::DeployedRecycler), 0);
    EXPECT_EQ(sight_radius_tiles(UnitKind::DeployedScavenger), 0);
    EXPECT_EQ(sight_radius_tiles(UnitKind::PowerLung), 0);
    EXPECT_EQ(kSightMemoryTicks, 900U);
}

TEST(Sight, EveryVehicleLooksAsFarAsItsRadarPanelDraws) {
    for (int k = 0; k < kUnitKindCount; ++k) {
        const auto kind = static_cast<UnitKind>(k);
        if (has_footprint(kind) || is_turret(kind) || kind == UnitKind::DeployedScavenger
            || kind == UnitKind::DeployedRecycler || kind == UnitKind::PowerLung
            || kind == UnitKind::GunTower || kind == UnitKind::GunSpire) {
            continue;
        }
        EXPECT_EQ(sight_radius_tiles(kind), radar_radius_tiles(kind)) << "kind " << k;
    }
}

TEST(Sight, ASentrySeesPastItsGun) {
    EXPECT_GE(static_cast<std::int64_t>(sight_radius_tiles(UnitKind::Turret)) * Fixed::kOne,
              spec_of(UnitKind::Turret).range().raw);
}

TEST(Sight, ASentrysRadarIsItsSidesKnowledgeNotHalfOfIt) {
    // G131: the radar panel draws `radar_radius_tiles`; the knowledge grants `sight_radius_tiles`.
    for (const UnitKind kind :
         {UnitKind::Turret, UnitKind::DeployedTurret, UnitKind::GunTower, UnitKind::GunSpire}) {
        EXPECT_EQ(sight_radius_tiles(kind), radar_radius_tiles(kind)) << "kind " << int(kind);
    }
    EXPECT_EQ(sight_radius_tiles(UnitKind::Power), 0); // a building still sees nothing
}

TEST(Sight, ADeployedTurretAloneKnowsAHostileThirtyTilesOffButNotFortyOne) {
    for (const UnitKind kind :
         {UnitKind::Turret, UnitKind::DeployedTurret, UnitKind::GunTower, UnitKind::GunSpire}) {
        for (const int dist : {30, 40, 41}) {
            const std::vector<Unit> units{unit_at(kind, Side::Player, 1, 50, 50),
                                          unit_at(UnitKind::Tank, Side::Enemy, 2, 50 + dist, 50)};
            SideKnowledge side;
            side.update(units, Side::Player, 1);
            EXPECT_EQ(side.sighting(UnitId{2}, 1).sight, dist <= 40 ? Sight::Seen : Sight::Unseen)
                << "kind " << int(kind) << " at " << dist;
        }
    }
    // in a whole sim: the turret 30 tiles from the hostile, every other friend 200 tiles away
    Sim sim = make({{UnitKind::DeployedTurret, Side::Player, 50, 50},
                    {UnitKind::Tank, Side::Player, 250, 50},
                    {UnitKind::Tank, Side::Enemy, 80, 50}},
                   true);
    EXPECT_EQ(sim.sighting(Side::Player, sim.units()[2].id).sight, Sight::Seen);
    EXPECT_TRUE(game::available_to_viewer(sim, viewer_of(sim, sim.units()[1].id), sim.units()[2]));
}

TEST(Sight, AScoutStillSeesEightyTiles) {
    const std::vector<Unit> units{unit_at(UnitKind::Scout, Side::Player, 1, 50, 50),
                                  unit_at(UnitKind::Tank, Side::Enemy, 2, 130, 50),
                                  unit_at(UnitKind::Tank, Side::Enemy, 3, 131, 50)};
    SideKnowledge side;
    side.update(units, Side::Player, 1);
    EXPECT_EQ(side.sighting(UnitId{2}, 1).sight, Sight::Seen);
    EXPECT_EQ(side.sighting(UnitId{3}, 1).sight, Sight::Unseen);
}

TEST(Sight, TheRimCountsAndOneRawBeyondItDoesNot) {
    const Unit tank = unit_at(UnitKind::Tank, Side::Player, 1, 10, 10);
    Unit on_rim = unit_at(UnitKind::Tank, Side::Enemy, 2, 50, 10);
    EXPECT_TRUE(radar_reaches(tank, on_rim));
    on_rim.x.raw += 1;
    EXPECT_FALSE(radar_reaches(tank, on_rim));
    Unit dead = unit_at(UnitKind::Tank, Side::Enemy, 3, 11, 10);
    dead.alive = false;
    EXPECT_FALSE(radar_reaches(tank, dead));
    EXPECT_FALSE(radar_reaches(unit_at(UnitKind::Factory, Side::Player, 4, 11, 10),
                               unit_at(UnitKind::Tank, Side::Enemy, 5, 11, 10)))
        << "a blind building reaches nothing, even the unit beside it";
}

// -------------------------------------------------------------------------------- the memory

TEST(Sight, AnEnemyReachedIsSeenThenStaleThenForgotten) {
    std::vector<Unit> units{unit_at(UnitKind::Scout, Side::Player, 1, 100, 100),
                            unit_at(UnitKind::Tank, Side::Enemy, 2, 130, 100)};
    SideKnowledge side;
    side.update(units, Side::Player, 10);
    EXPECT_EQ(side.sighting(UnitId{2}, 10).sight, Sight::Seen);

    units[0].x = Fixed::from_int(10); // the scout drives away: 120 tiles off now
    side.update(units, Side::Player, 11);
    EXPECT_EQ(side.sighting(UnitId{2}, 11).sight, Sight::Stale);
    EXPECT_EQ(side.sighting(UnitId{2}, 11).last_seen, 10U);
    units[1].x = Fixed::from_int(200); // it moves meanwhile: the memory is where it WAS
    side.update(units, Side::Player, 10 + kSightMemoryTicks);
    ASSERT_NE(side.find(UnitId{2}), nullptr);
    EXPECT_EQ(side.find(UnitId{2})->then.x, Fixed::from_int(130));
    EXPECT_EQ(side.sighting(UnitId{2}, 10 + kSightMemoryTicks).sight, Sight::Stale);
    side.update(units, Side::Player, 10 + kSightMemoryTicks + 1);
    EXPECT_EQ(side.sighting(UnitId{2}, 10 + kSightMemoryTicks + 1).sight, Sight::Unseen);

    units[0].x = Fixed::from_int(200); // re-seen: fresh again, at its true place
    side.update(units, Side::Player, 2000);
    EXPECT_EQ(side.sighting(UnitId{2}, 2000).sight, Sight::Seen);
}

TEST(Sight, ADeadEnemyIsNotRemembered) {
    std::vector<Unit> units{unit_at(UnitKind::Scout, Side::Player, 1, 100, 100),
                            unit_at(UnitKind::Tank, Side::Enemy, 2, 130, 100)};
    SideKnowledge side;
    side.update(units, Side::Player, 1);
    units[1].alive = false;
    side.update(units, Side::Player, 2);
    EXPECT_EQ(side.sighting(UnitId{2}, 2).sight, Sight::Unseen);
}

// --------------------------------------------------------------------------- the observation

TEST(Sight, OffIsTodaysObservationAndOnKeepsEveryEnemyBesideItsFlags) {
    const std::vector<Spawn> spawns{{UnitKind::Tank, Side::Player, 50, 50},
                                    {UnitKind::Tank, Side::Enemy, 60, 50},
                                    {UnitKind::Tank, Side::Enemy, 200, 200}};
    const Observation off = observe(make(spawns, false), Side::Player);
    EXPECT_FALSE(off.fog);
    EXPECT_TRUE(off.sightings.empty());
    EXPECT_EQ(off.enemy.size(), 2U);
    EXPECT_EQ(known_enemies(off).size(), 2U);

    const Observation on = observe(make(spawns, true), Side::Player);
    EXPECT_TRUE(on.fog);
    ASSERT_EQ(on.enemy.size(), 2U) << "the sim stays honest: the far tank is still listed";
    ASSERT_EQ(on.sightings.size(), 2U);
    EXPECT_EQ(on.sightings[0].sight, Sight::Seen);
    EXPECT_EQ(on.sightings[1].sight, Sight::Unseen);
    ASSERT_EQ(known_enemies(on).size(), 1U);
    EXPECT_EQ(known_enemies(on)[0].x, 60);
}

TEST(Sight, TheModelChangesNothingTheSimDoes) {
    const std::vector<Spawn> spawns{{UnitKind::Tank, Side::Player, 50, 50},
                                    {UnitKind::Scout, Side::Player, 52, 50},
                                    {UnitKind::Tank, Side::Enemy, 70, 50},
                                    {UnitKind::Tank, Side::Enemy, 200, 200}};
    Sim off = make(spawns, false);
    Sim on = make(spawns, true);
    for (int i = 0; i < 200; ++i) {
        off.step();
        on.step();
    }
    EXPECT_EQ(off.state_hash(), on.state_hash());
}

// ------------------------------------------------------------------------------------- the view

TEST(Sight, AnEnemyBeyondEveryFriendlyRadarIsHiddenAndTheSameOneInRangeIsNot) {
    for (const bool near : {true, false}) {
        // the same enemy tank, 30 tiles from the driven tank or 90 tiles from it
        Sim sim = make({{UnitKind::Tank, Side::Player, 50, 50},
                        {UnitKind::Tank, Side::Enemy, near ? 80 : 140, 50}},
                       true);
        const game::SceneOptions options = viewer_of(sim, sim.units()[0].id);
        EXPECT_EQ(game::available_to_viewer(sim, options, sim.units()[1]), near);
        const auto rows
            = game::nearest_enemies(sim, Side::Player, sim.units()[0].id, kMapTiles, &options);
        EXPECT_EQ(rows.size(), near ? 1U : 0U) << "the attack list never names what is not drawn";
    }
}

TEST(Sight, WithNoDrivenUnitTheOldRuleShowedEveryEnemyAndTheModelHidesTheFarOne) {
    // `hidden_by_reach` has always said "not hidden" when the viewer unit is missing; with the
    // model on the SIDE's radars decide, driven or not. (Red against the filter taken out.)
    for (const bool sight : {false, true}) {
        Sim sim
            = make({{UnitKind::Tank, Side::Player, 50, 50}, {UnitKind::Tank, Side::Enemy, 200, 50}},
                   sight);
        const game::SceneOptions options = viewer_of(sim, UnitId{});
        EXPECT_EQ(game::available_to_viewer(sim, options, sim.units()[1]), !sight);
    }
}

TEST(Sight, AScoutOutRevealsWhatTheDrivenTankCannotReach) {
    // The driven tank is 70 tiles from the enemy: past its own 40, inside the scout's 80.
    const auto build = [](bool sight, int scout_x) {
        return make({{UnitKind::Tank, Side::Player, 50, 50},
                     {UnitKind::Scout, Side::Player, scout_x, 50},
                     {UnitKind::Tank, Side::Enemy, 120, 50}},
                    sight);
    };
    const Sim home = build(true, 51);     // the scout sits by the tank: 69 tiles off
    const Sim forward = build(true, 100); // the scout has gone out: 20 tiles off
    const Sim home_off = build(false, 100);
    EXPECT_TRUE(
        game::available_to_viewer(home, viewer_of(home, home.units()[0].id), home.units()[2]))
        << "even by the tank, the scout's 80 reaches 69";
    // Move the scout out of reach: 85 tiles from the enemy.
    const Sim away = build(true, 35);
    EXPECT_FALSE(
        game::available_to_viewer(away, viewer_of(away, away.units()[0].id), away.units()[2]));
    EXPECT_TRUE(game::available_to_viewer(forward, viewer_of(forward, forward.units()[0].id),
                                          forward.units()[2]));
    // G115: off, the radars are SHARED too -- the forward scout's 80 reaches the enemy 20 tiles off
    // though the driven tank (70 away) does not; a scout that has stayed 85 tiles off lends
    // nothing.
    EXPECT_TRUE(game::available_to_viewer(home_off, viewer_of(home_off, home_off.units()[0].id),
                                          home_off.units()[2]));
    const Sim away_off = build(false, 35);
    EXPECT_FALSE(game::available_to_viewer(away_off, viewer_of(away_off, away_off.units()[0].id),
                                           away_off.units()[2]));
}

TEST(Sight, ARememberedEnemyIsNotDrawnWhereItNowStands) {
    Sim sim = make(
        {{UnitKind::Scout, Side::Player, 50, 50}, {UnitKind::Tank, Side::Enemy, 100, 50}}, true);
    const game::SceneOptions options = viewer_of(sim, sim.units()[0].id);
    EXPECT_TRUE(game::available_to_viewer(sim, options, sim.units()[1]));
    // Drive the scout off by order, until the enemy is out of its 80.
    sim.enqueue(Order{sim.units()[0].id, orders::MoveTo{Fixed::from_int(2), Fixed::from_int(50)}});
    for (int i = 0; i < 400; ++i) {
        sim.step();
    }
    ASSERT_GT(sim.units()[1].x.raw - sim.units()[0].x.raw, 80 * Fixed::kOne);
    EXPECT_EQ(sim.sighting(Side::Player, sim.units()[1].id).sight, Sight::Stale);
    EXPECT_FALSE(game::available_to_viewer(sim, options, sim.units()[1]));
}

// ------------------------------------------------------------------------------- the scenario

TEST(Sight, TheScenarioKeyIsOnByDefaultAndSaysOffWhenAsked) {
    const std::string groups = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 0\ndy = 0\n";
    EXPECT_TRUE(app::load_scenario_data(groups).data.sight); // G116: on by default
    EXPECT_TRUE(app::load_scenario_data(groups + "[fog]\nenabled = true\n").data.sight);
    EXPECT_FALSE(app::load_scenario_data(groups + "[fog]\nenabled = false\n").data.sight);
    EXPECT_FALSE(app::load_scenario_data(groups + "[fog]\nenabled = yes\n").ok);
    EXPECT_FALSE(app::load_scenario_data(groups + "[fog]\nrange = 3\n").ok);
    EXPECT_FALSE(app::load_scenario_data(groups + "[fog]\n[fog]\n").ok);
    EXPECT_TRUE(
        skirmish(1, app::load_scenario_data(groups + "[fog]\nenabled = true\n").data).sight);
    EXPECT_TRUE(skirmish(1).sight);
}

} // namespace protekt::sim

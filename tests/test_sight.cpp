// G86: WHAT YOUR RADAR REACHES. The knowledge model behind `[fog] enabled`: a side knows an enemy
// while one of its own units' radars reaches it, and for `kSightMemoryTicks` after. The sim stays
// honest (the observation lists every enemy, with flags beside it); the VIEW filters. Off, nothing
// here runs and nothing moves.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/radar.hpp"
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

// ----------------------------------------------------- G134: the radar panel obeys the knowledge

namespace {

const game::RadarPanel kPanel134{0.0F, 0.0F, 200.0F, 100.0F};

std::vector<game::RadarMark> panel_of(const Sim& sim, UnitId seat) {
    return game::side_radar_marks(sim, Side::Player, seat, 0.0F, kPanel134,
                                  game::viewer_radar_radius(sim, seat), nullptr);
}

std::size_t hostile_marks(const std::vector<game::RadarMark>& marks, bool hollow = false) {
    std::size_t count = 0;
    for (const game::RadarMark& mark : marks) {
        count += (mark.tone == game::RadarTone::Hostile
                  && (mark.shape == game::RadarShape::Hollow) == hollow)
                     ? 1U
                     : 0U;
    }
    return count;
}

/// A BLIND seat (a factory) with a hostile tank `near` tiles east and a friendly scavenger `far`
/// tiles east: the seat's own radar reaches nothing, as the dead seat's reached nothing.
Sim blind_seat(int near_tiles, int scav_tiles, bool sight) {
    std::vector<Spawn> spawns{{UnitKind::Factory, Side::Player, 50, 50},
                              {UnitKind::Tank, Side::Enemy, 50 + near_tiles, 50}};
    if (scav_tiles > 0) {
        spawns.push_back({UnitKind::Scavenger, Side::Player, 50 + scav_tiles, 50});
    }
    Sim sim = make(std::move(spawns), sight);
    sim.step();
    return sim;
}

} // namespace

TEST(RadarKnowledge, AHostileNextToTheSeatNobodySeesIsNotOnThePanel) {
    for (const bool sight : {true, false}) {
        const Sim sim = blind_seat(2, 52, sight); // the nearest friend is 50 from it: out of reach
        const UnitId seat = sim.units()[0].id;
        ASSERT_EQ(game::side_sees(sim, Side::Player, sim.units()[1]), false) << sight;
        EXPECT_EQ(hostile_marks(panel_of(sim, seat)), 0U) << "fog " << sight;
        EXPECT_TRUE(game::hidden_by_reach(sim, viewer_of(sim, seat), sim.units()[1]));
    }
}

TEST(RadarKnowledge, TheSameHostileIsOnThePanelOnceAFriendlyRadarReachesIt) {
    for (const bool sight : {true, false}) {
        const Sim sim = blind_seat(2, 30, sight); // the scavenger's 40 reaches it
        const UnitId seat = sim.units()[0].id;
        ASSERT_TRUE(game::side_sees(sim, Side::Player, sim.units()[1])) << sight;
        EXPECT_EQ(hostile_marks(panel_of(sim, seat)), 1U) << "fog " << sight;
    }
}

TEST(RadarKnowledge, ADeadSeatConjuresNoRadius) {
    for (const bool sight : {true, false}) {
        Sim sim = make({{UnitKind::Tank, Side::Player, 50, 50},
                        {UnitKind::Tank, Side::Enemy, 52, 50},
                        {UnitKind::Tank, Side::Enemy, 52, 52},
                        {UnitKind::Tank, Side::Enemy, 48, 50},
                        {UnitKind::Scavenger, Side::Player, 102, 50}},
                       sight);
        for (std::size_t enemy = 1; enemy <= 3; ++enemy) {
            sim.enqueue(Order{sim.units()[enemy].id, orders::Attack{sim.units()[0].id}});
        }
        for (int i = 0; i < 6000 && sim.units()[0].alive; ++i) {
            sim.step();
        }
        for (int i = 0; i < 1000; ++i) {
            sim.step(); // past the memory (900): nothing is remembered either
        }
        ASSERT_FALSE(sim.units()[0].alive) << "the seat never died";
        const Unit* ghost = nullptr;
        for (const Unit& unit : sim.units()) {
            if (unit.side == Side::Enemy && unit.alive && ghost == nullptr) {
                ghost = &unit;
            }
        }
        ASSERT_NE(ghost, nullptr) << "no enemy survived the seat";
        ASSERT_EQ(game::side_sees(sim, Side::Player, *ghost), false) << sight;
        ASSERT_LE(std::hypot(static_cast<double>(ghost->x.raw - sim.units()[0].x.raw),
                             static_cast<double>(ghost->y.raw - sim.units()[0].y.raw))
                      / Fixed::kOne,
                  40.0)
            << "it stands inside the panel's reach of the corpse";
        // Through a whole sweep, so a stationary ghost has its moment on the old panel too.
        int lit = 0;
        for (int i = 0; i < 1200; ++i) {
            sim.step();
            const std::vector<game::RadarMark> marks = panel_of(sim, sim.units()[0].id);
            ASSERT_EQ(hostile_marks(marks) + hostile_marks(marks, true), 0U)
                << "fog " << sight << " tick " << sim.tick();
            lit += game::radar_blip_alpha(*ghost, sim.tick(), nullptr) > 0.0F ? 1 : 0;
        }
        EXPECT_GT(lit, 0) << "the sweep never lit the ghost: the test could not have failed";
        EXPECT_TRUE(game::hidden_by_reach(sim, viewer_of(sim, sim.units()[0].id), *ghost));
    }
}

TEST(RadarKnowledge, ARememberedContactIsAHollowDotAtWhereItWasNeverASolidOne) {
    Sim sim = make({{UnitKind::Factory, Side::Player, 50, 50},
                    {UnitKind::Tank, Side::Enemy, 85, 50},
                    {UnitKind::Scout, Side::Player, 50, 60}},
                   true);
    sim.step();
    const UnitId seat = sim.units()[0].id;
    ASSERT_EQ(sim.sighting(Side::Player, sim.units()[1].id).sight, Sight::Seen);
    EXPECT_EQ(hostile_marks(panel_of(sim, seat)), 1U);
    sim.enqueue(Order{sim.units()[2].id, orders::MoveTo{Fixed::from_int(2), Fixed::from_int(50)}});
    for (int i = 0; i < 400; ++i) {
        sim.step();
    }
    ASSERT_EQ(sim.sighting(Side::Player, sim.units()[1].id).sight, Sight::Stale);
    const std::vector<game::RadarMark> marks = panel_of(sim, seat);
    EXPECT_EQ(hostile_marks(marks), 0U) << "never a solid dot for what is not seen";
    EXPECT_EQ(hostile_marks(marks, true), 1U) << "a hollow one: remembered";
    for (const game::RadarMark& mark : marks) {
        if (mark.shape == game::RadarShape::Hollow) {
            // G181 took the factory's thin outline away; the remembered dot, which had the same
            // bars, keeps them (0.15 of its half-size) and its size.
            EXPECT_NEAR(mark.half, kPanel134.width * 0.007F, 1.0e-4F);
            EXPECT_NEAR(game::radar_outline_bar(mark), mark.half * 0.15F, 1.0e-5F);
        }
    }
    EXPECT_TRUE(game::hidden_by_reach(sim, viewer_of(sim, seat), sim.units()[1]))
        << "the world draws nothing for Stale, on purpose";
}

TEST(RadarKnowledge, ThePanelAndTheWorldAgreeUnitByUnitOnWhatIsSeen) {
    for (const bool sight : {true, false}) {
        // A blind seat, one scavenger (40): two hostiles in the seat's reach that nobody sees, one
        // that the scavenger sees inside it, one the scavenger sees beyond it, one nobody sees.
        Sim sim = make({{UnitKind::Factory, Side::Player, 50, 50},
                        {UnitKind::Scavenger, Side::Player, 50, 95},
                        {UnitKind::Tank, Side::Enemy, 60, 50},
                        {UnitKind::Tank, Side::Enemy, 55, 70},
                        {UnitKind::Tank, Side::Enemy, 80, 50},
                        {UnitKind::Tank, Side::Enemy, 50, 130},
                        {UnitKind::Tank, Side::Enemy, 120, 120}},
                       sight);
        sim.step();
        const UnitId seat = sim.units()[0].id;
        const game::SceneOptions options = viewer_of(sim, seat);
        const std::vector<game::RadarMark> marks = panel_of(sim, seat);
        int compared = 0;
        for (const Unit& unit : sim.units()) {
            if (unit.side == Side::Player) {
                continue;
            }
            const bool in_world = !game::hidden_by_reach(sim, options, unit);
            const bool on_panel
                = std::any_of(marks.begin(), marks.end(), [&](const game::RadarMark& mark) {
                      return mark.unit == unit.id && mark.shape != game::RadarShape::Hollow;
                  });
            const float dx = static_cast<float>(unit.x.raw - sim.units()[0].x.raw) / Fixed::kOne;
            const float dy = static_cast<float>(unit.y.raw - sim.units()[0].y.raw) / Fixed::kOne;
            const bool in_reach
                = std::hypot(dx, dy) <= static_cast<float>(game::viewer_radar_radius(sim, seat));
            // The panel's reach is its scale; inside it, seen means drawn (a sweep may dim a
            // stationary one: alpha, not presence, is the detection's business) and drawn means
            // seen.
            if (on_panel) {
                EXPECT_TRUE(in_world) << "a dot for a unit the world hides, fog " << sight;
            }
            if (in_world && in_reach && game::radar_blip_alpha(unit, sim.tick(), nullptr) > 0.0F) {
                EXPECT_TRUE(on_panel) << "a seen unit with no dot, fog " << sight;
            }
            ++compared;
        }
        EXPECT_EQ(compared, 5);
        EXPECT_FALSE(game::side_sees(sim, Side::Player, sim.units()[2])) << "the case that bites";
        EXPECT_TRUE(game::side_sees(sim, Side::Player, sim.units()[3]));
    }
}

// G157: THE OBSERVER (`SceneOptions::see_all`) has no fog and no radar, so his PANEL drops no
// hostile that is on its face -- not for want of a sighting, and not between two sweeps.
TEST(RadarKnowledge, AnObserversPanelShowsAHostileNobodySeesAndAPlayersDoesNot) {
    for (const bool sight : {true, false}) {
        // A blind seat and an UNARMED hostile: a tank would shoot the seat, and a shot reveals the
        // shooter, which the side then rightly remembers.
        Sim sim = make({{UnitKind::Factory, Side::Player, 50, 50},
                        {UnitKind::Constructor, Side::Enemy, 53, 50}},
                       sight);
        while (sim.tick() < 200) {
            sim.step(); // between two sweeps, and the hostile stands still
        }
        const Unit& hostile = sim.units()[1];
        ASSERT_EQ(game::radar_blip_alpha(hostile, sim.tick()), 0.0F);
        ASSERT_FALSE(game::side_sees(sim, Side::Player, hostile));
        const auto red_dots = [&sim](const game::SceneOptions& options) {
            constexpr std::array<float, 3> kRed{1.0F, 0.30F, 0.25F}; // the radar's Hostile
            std::size_t count = 0;
            for (const game::SceneVertex& vertex : game::build_scene(sim, options, {}).vertices) {
                count += vertex.colour == kRed ? 1U : 0U;
            }
            return count / 6U;
        };
        game::SceneOptions options = viewer_of(sim, sim.units()[0].id);
        options.radius_tiles = 8;
        const std::vector<game::RadarMark> played = panel_of(sim, sim.units()[0].id);
        ASSERT_EQ(hostile_marks(played) + hostile_marks(played, true), 0U);
        EXPECT_EQ(red_dots(options), 0U) << "a played side's panel, fog " << sight;
        options.see_all = true;
        EXPECT_EQ(red_dots(options), 1U) << "the observer's panel, fog " << sight;
    }
}

TEST(RadarKnowledge, AnObserverSeesARememberedContactWhereItIsNotWhereItWas) {
    Sim sim = make({{UnitKind::Factory, Side::Player, 50, 50},
                    {UnitKind::Tank, Side::Enemy, 85, 50},
                    {UnitKind::Scout, Side::Player, 50, 60}},
                   true);
    sim.step();
    const UnitId seat = sim.units()[0].id;
    sim.enqueue(Order{sim.units()[2].id, orders::MoveTo{Fixed::from_int(2), Fixed::from_int(50)}});
    for (int i = 0; i < 400; ++i) {
        sim.step();
    }
    ASSERT_EQ(sim.sighting(Side::Player, sim.units()[1].id).sight, Sight::Stale);
    const std::vector<game::RadarMark> marks
        = game::side_radar_marks(sim, game::Eyes{Side::Player, true}, seat, 0.0F, kPanel134,
                                 game::viewer_radar_radius(sim, seat), nullptr);
    EXPECT_EQ(hostile_marks(marks), 1U) << "the unit itself, solid";
    EXPECT_EQ(hostile_marks(marks, true), 0U) << "and no memory of it";
}

} // namespace protekt::sim

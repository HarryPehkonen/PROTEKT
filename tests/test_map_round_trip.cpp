// G20: THE MAP ROUND TRIP, and POOLS ON THE MAP (Harri, 2026-11-25: "Yes, pools should be on the
// map."). A map is read, changed and written back by the same code the game reads it with, and a
// map that has not been changed is written back as the very bytes it was loaded from. A `[[pool]]`
// a person writes is a pool the sim has, the game draws, and a scavenger deploys onto -- under the
// one rule that already exists (one deployed scavenger per pool), not a new one.
//
// THE FAULT SHAPE, a third time this week: a concept present in two places and missing from the
// third. The invisible wall (the map tool drew it, the game did not), the height convention (the
// renderer used corners, the sim whole tiles), and now pools: the sim and the renderer knew them,
// the file could not say where one was.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/app/map_file.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace {

namespace app = protekt::app;
namespace sim = protekt::sim;
namespace world = protekt::world;

std::string proving_ground_path() {
    return std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map";
}

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// The Proving Ground's text with `extra` appended: a section a person added at the end.
std::string proving_ground_with(const std::string& extra) {
    return slurp(proving_ground_path()) + extra;
}

/// The 1-based line of the first byte where `a` and `b` differ, or 0 when they are the same.
int first_difference(const std::string& a, const std::string& b) {
    const auto [ia, ib] = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    if (ia == a.end() && ib == b.end()) {
        return 0;
    }
    return 1 + static_cast<int>(std::count(a.begin(), ia, '\n'));
}

// ---- 1. THE ROUND TRIP --------------------------------------------------------------------------

TEST(MapRoundTrip, TheProvingGroundIsSavedAsTheVeryBytesItWasLoadedFrom) {
    const std::string text = slurp(proving_ground_path());
    ASSERT_FALSE(text.empty());
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(parsed.lost_comment_line, 0) << "the shipped map has no comment a save would drop";
    const std::string written = app::write_map(parsed.map);
    EXPECT_EQ(first_difference(written, text), 0)
        << "the first line that differs; the save must be byte for byte the file";
    EXPECT_EQ(written.size(), text.size());
    const app::MapSave saved = app::save_map_text(parsed);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(saved.text, text);
}

TEST(MapRoundTrip, ATileChangedAndSavedIsTheChangeWhenReadBackAndNothingElseMoved) {
    const app::MapParse parsed = app::load_map_file(proving_ground_path());
    ASSERT_TRUE(parsed.ok) << parsed.error;
    app::MapDoc edited = parsed.map;
    // One tile: (5, 60), flat ground at height 0 in the south-west, becomes a rough rise of 37;
    // and one named place is moved a tile east.
    ASSERT_EQ(edited.terrain.at(edited.index(5, 60)), world::Terrain::Flat);
    edited.terrain.at(edited.index(5, 60)) = world::Terrain::Rough;
    edited.heights.at(edited.index(5, 60)) = 37;
    ASSERT_FALSE(edited.places.empty());
    edited.places.front().x += 1;
    const std::string written = app::write_map(edited);
    const app::MapParse back = app::parse_map(written);
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map.terrain.at(back.map.index(5, 60)), world::Terrain::Rough);
    EXPECT_EQ(back.map.heights.at(back.map.index(5, 60)), 37);
    EXPECT_EQ(back.map.places.front().x, parsed.map.places.front().x + 1);
    EXPECT_EQ(back.map, edited) << "the document read back is the document written";
    EXPECT_EQ(back.map.preamble, parsed.map.preamble) << "the header comment survived the edit";
    // A text diff of the two files names exactly the lines that moved: the terrain row, the
    // height row, the place's x -- three lines, and only those.
    std::istringstream a{slurp(proving_ground_path())};
    std::istringstream b{written};
    std::string la;
    std::string lb;
    int changed = 0;
    while (std::getline(a, la) && std::getline(b, lb)) {
        changed += la == lb ? 0 : 1;
    }
    EXPECT_EQ(changed, 3);
}

TEST(MapRoundTrip, AGeneratedMapAndAMapWithEveryPartRoundTripByteForByte) {
    app::MapDoc map = app::generate_map(42, 12);
    map.pools = {sim::Pool{3, 4}, sim::Pool{9, 1}};
    map.places = {{"a \"quoted\" \\ place", 1, 1, 3, 2}};
    map.volumes = {{6, 2, false, 0, 96, 3, 2, 0b110101U, {}},
                   {1, 8, true, 0, 90, 3, 1, 0b101U, {9, 0, 4}},
                   {2, 2, false, 10, 19, 1, 1, 0U, {0}}};
    const std::string once = app::write_map(map);
    const app::MapParse back = app::parse_map(once);
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map, map);
    EXPECT_EQ(app::write_map(back.map), once);
}

TEST(MapRoundTrip, ACommentAfterTheHeaderIsNamedAndTheSaveRefusesToDropIt) {
    const std::string text
        = proving_ground_with("\n# the pool by the ramp\n[[pool]]\nx = 10\ny = 10\n");
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    const int line = static_cast<int>(std::count(text.begin(), text.end(), '\n')) - 3;
    EXPECT_EQ(parsed.lost_comment_line, line);
    const app::MapSave saved = app::save_map_text(parsed);
    EXPECT_FALSE(saved.ok);
    EXPECT_EQ(saved.error, "line " + std::to_string(line)
                               + ": a comment after [map] would be lost by a save (move it into "
                                 "the comment at the top of the file)");
}

TEST(MapRoundTrip, AFileNotInCanonicalFormSavesToTheSameMeaningInCanonicalForm) {
    // No `climate`, keys out of order, no spaces round `=`, CRLF line ends: every one a freedom the
    // reader allows and the writer does not take.
    const std::string text = "[map]\r\nheight=2\r\nwidth=3\r\nseed=5\r\nname=\"tiny\"\r\n"
                             "[terrain]\r\nrows = \"\"\"\r\nfff\r\nfrf\r\n\"\"\"\r\n"
                             "[height]\r\nrows = \"\"\"\r\n0 1 2\r\n3 4 5\r\n\"\"\"\r\n"
                             "[[pool]]\r\ny=1\r\nx=2\r\n";
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    const app::MapSave saved = app::save_map_text(parsed);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_NE(saved.text, text) << "the spelling is the writer's";
    const app::MapParse again = app::parse_map(saved.text);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_EQ(again.map, parsed.map) << "the meaning is the file's";
    EXPECT_EQ(app::save_map_text(again).text, saved.text) << "and canonical text is a fixed point";
}

// ---- 2. A POOL IS AUTHORED ----------------------------------------------------------------------

constexpr int kPoolX = 12;
constexpr int kPoolY = 10;

std::string pool_section(int x, int y) {
    return "\n[[pool]]\nx = " + std::to_string(x) + "\ny = " + std::to_string(y) + "\n";
}

TEST(MapPools, APoolWrittenInTheFileIsInTheDocumentTheScenarioAndTheSim) {
    const app::MapParse parsed = app::parse_map(proving_ground_with(pool_section(kPoolX, kPoolY)));
    ASSERT_TRUE(parsed.ok) << parsed.error;
    const std::vector<sim::Pool> want{sim::Pool{kPoolX, kPoolY}};
    EXPECT_EQ(parsed.map.pools, want);
    const sim::ScenarioData data = app::map_scenario_data(parsed.map, sim::default_data());
    EXPECT_EQ(data.pools, want);
    const world::ScopedGround guard(app::map_ground(parsed.map));
    const sim::Scenario scenario = sim::skirmish(parsed.map.seed, data);
    EXPECT_EQ(scenario.pools, want) << "the map's pools, and no seed-laid ones beside them";
    EXPECT_EQ(sim::Sim::create(scenario).pools(), want);
}

TEST(MapPools, TheProvingGroundWithoutAPoolStillHasTheSeedsPools) {
    const app::MapParse parsed = app::load_map_file(proving_ground_path());
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_TRUE(parsed.map.pools.empty());
    const sim::ScenarioData data = app::map_scenario_data(parsed.map, sim::default_data());
    EXPECT_TRUE(data.pools.empty());
    const world::ScopedGround guard(app::map_ground(parsed.map));
    const sim::Scenario scenario = sim::skirmish(parsed.map.seed, data);
    // The seed's own lay, by the rule that has always laid them: the bases are the two spawns.
    const std::array<sim::Pool, 2> bases{sim::Pool{6, 6}, sim::Pool{57, 57}};
    EXPECT_EQ(scenario.pools,
              sim::lay_pools(parsed.map.seed, sim::pool_count_for(parsed.map.seed), bases));
}

TEST(MapPools, SeveralPoolsKeepTheirFileOrderAndRoundTrip) {
    const std::string text
        = proving_ground_with(pool_section(12, 10) + pool_section(50, 40) + pool_section(3, 60));
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    const std::vector<sim::Pool> want{{12, 10}, {50, 40}, {3, 60}};
    EXPECT_EQ(parsed.map.pools, want);
    const app::MapParse back = app::parse_map(app::write_map(parsed.map));
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map.pools, want);
}

TEST(MapPools, ABadPoolIsRefusedWithItsLine) {
    const std::string base = slurp(proving_ground_path());
    const int first = static_cast<int>(std::count(base.begin(), base.end(), '\n')) + 2;
    const auto refused = [&](const std::string& extra) {
        const app::MapParse p = app::parse_map(base + extra);
        EXPECT_FALSE(p.ok) << extra;
        return p.error;
    };
    EXPECT_EQ(refused(pool_section(64, 3)),
              "line " + std::to_string(first + 1) + ": 'x' wants an integer from 0 to 63");
    EXPECT_EQ(refused("\n[[pool]]\nx = 3\n"),
              "line " + std::to_string(first) + ": [pool] needs 'y'");
    EXPECT_EQ(refused("\n[[pool]]\nx = 3\ny = 3\nsize = 2\n"),
              "line " + std::to_string(first + 3) + ": unknown key 'size' in [pool]");
    EXPECT_EQ(refused("\n[pool]\nx = 3\ny = 3\n"),
              "line " + std::to_string(first) + ": [[pool]] is a repeated table");
    EXPECT_EQ(refused(pool_section(3, 3) + pool_section(3, 3)),
              "line " + std::to_string(first + 4) + ": a pool is already on tile (3, 3)");
    // The Proving Ground's [solid] raster: find a solid tile, and put a pool on it.
    const app::MapParse pg = app::parse_map(base);
    ASSERT_TRUE(pg.ok);
    const auto solid = std::find(pg.map.solid.begin(), pg.map.solid.end(), std::uint8_t{1});
    ASSERT_NE(solid, pg.map.solid.end());
    const auto at = static_cast<int>(solid - pg.map.solid.begin());
    const int sx = at % pg.map.width;
    const int sy = at / pg.map.width;
    EXPECT_EQ(refused(pool_section(sx, sy)),
              "line " + std::to_string(first) + ": a pool on a [solid] tile (" + std::to_string(sx)
                  + ", " + std::to_string(sy) + ") can never be reached");
}

// ---- 3. THE POOL WORKS: the rule that exists, on the pool he wrote -----------------------------

std::size_t deployed(const sim::Sim& s) {
    return static_cast<std::size_t>(
        std::count_if(s.units().begin(), s.units().end(), [](const sim::Unit& u) {
            return u.alive && u.kind == sim::UnitKind::DeployedScavenger;
        }));
}

TEST(MapPools, AScavengerDeploysOnAnAuthoredPoolAndASecondDoesNot) {
    const app::MapParse parsed = app::parse_map(proving_ground_with(pool_section(kPoolX, kPoolY)));
    ASSERT_TRUE(parsed.ok) << parsed.error;
    sim::ScenarioData data = app::map_scenario_data(parsed.map, sim::default_data());
    // Two scavengers a side and nothing else, on clean ground: the player's base is the map's
    // player spawn (6, 6), and the authored pool is six tiles east and four south of it.
    data.groups = {sim::Group{sim::UnitKind::Scavenger, 1, 2, 0},
                   sim::Group{sim::UnitKind::Scavenger, 1, 0, 2}};
    data.scrap_per_side = 0;
    const world::ScopedGround guard(app::map_ground(parsed.map));
    sim::Sim s = sim::Sim::create(sim::skirmish(parsed.map.seed, data));
    ASSERT_EQ(s.pools().size(), 1U);
    const sim::Pool pool = s.pools().front();
    ASSERT_EQ(s.find(sim::UnitId{1})->side, sim::Side::Player);
    ASSERT_EQ(s.find(sim::UnitId{2})->side, sim::Side::Player);
    s.enqueue(sim::Order{sim::UnitId{1}, sim::orders::Deploy{pool.tile_x, pool.tile_y}});
    s.enqueue(sim::Order{sim::UnitId{2}, sim::orders::Deploy{pool.tile_x, pool.tile_y}});
    for (std::uint32_t t = 0; t < sim::kDeployTicks + 900 && deployed(s) == 0; ++t) {
        s.step();
    }
    for (std::uint32_t t = 0; t < sim::kDeployTicks + 300; ++t) {
        s.step();
    }
    EXPECT_EQ(deployed(s), 1U) << "one scavenger deployed on the authored pool, and only one";
    const auto on_pool = std::find_if(s.units().begin(), s.units().end(), [](const sim::Unit& u) {
        return u.alive && u.kind == sim::UnitKind::DeployedScavenger;
    });
    ASSERT_NE(on_pool, s.units().end());
    EXPECT_EQ(on_pool->side, sim::Side::Player);
    EXPECT_TRUE(sim::pool_taken(s.units(), pool));
    // The other one is still a vehicle, and a fresh order to the taken pool is refused outright.
    const std::uint32_t loser = on_pool->id.value == 1U ? 2U : 1U;
    EXPECT_EQ(s.find(sim::UnitId{loser})->kind, sim::UnitKind::Scavenger);
    const std::size_t logged = s.command_log().size();
    s.enqueue(sim::Order{sim::UnitId{loser}, sim::orders::Deploy{pool.tile_x, pool.tile_y}});
    EXPECT_EQ(s.command_log().size(), logged) << "the authored pool is taken";
    // And a scavenger still deploys onto a pool only: one tile off the pool is refused.
    s.enqueue(sim::Order{sim::UnitId{loser}, sim::orders::Deploy{pool.tile_x + 1, pool.tile_y}});
    EXPECT_EQ(s.command_log().size(), logged) << "not a pool";
}

// ---- G29. A MAP WITH NO POOLS: absence is not emptiness -----------------------------------------
// Harri: "Sometimes I would like to start out with no pools. Some maps should not have any."
// A map that says nothing about pools is the seed's lay (above); a map that says NONE has none.

/// The Proving Ground's text with the one header key a map uses to say it has no pools, set after
/// `climate` (where the writer puts it).
std::string proving_ground_saying_none() {
    std::string text = slurp(proving_ground_path());
    const std::size_t at = text.find("climate = ");
    const std::size_t end = text.find('\n', at);
    text.insert(end + 1, "pools = \"none\"\n");
    return text;
}

TEST(MapNoPools, AMapThatSaysNoneHasNoneInTheDocumentTheScenarioAndTheSim) {
    const app::MapParse parsed = app::parse_map(proving_ground_saying_none());
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_TRUE(parsed.map.pools.empty());
    const sim::ScenarioData data = app::map_scenario_data(parsed.map, sim::default_data());
    const world::ScopedGround guard(app::map_ground(parsed.map));
    const sim::Scenario scenario = sim::skirmish(parsed.map.seed, data);
    EXPECT_TRUE(scenario.pools.empty()) << "the seed lays none beside a map that says none";
    sim::Sim s = sim::Sim::create(scenario);
    EXPECT_TRUE(s.pools().empty());
    // The battle runs: the full default skirmish, many ticks, with nothing to deploy onto.
    for (int t = 0; t < 600; ++t) {
        s.step();
    }
    EXPECT_FALSE(s.units().empty());
    EXPECT_EQ(s.tick(), 600U);
}

TEST(MapNoPools, ASaidNoneRoundTripsByteForByteAndIsWrittenOnce) {
    const std::string text = proving_ground_saying_none();
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(app::write_map(parsed.map), text);
    EXPECT_EQ(app::write_map(parsed.map).find("[[pool]]"), std::string::npos);
    // A map that says nothing is NOT the map that says none: they are different documents.
    EXPECT_NE(app::parse_map(slurp(proving_ground_path())).map, parsed.map);
}

TEST(MapNoPools, SayingNoneAndNamingOneIsAContradictionAndRefused) {
    const app::MapParse parsed
        = app::parse_map(proving_ground_saying_none() + pool_section(12, 10));
    EXPECT_FALSE(parsed.ok);
    EXPECT_NE(parsed.error.find("pool"), std::string::npos) << parsed.error;
}

TEST(MapNoPools, AnythingButNoneForPoolsIsRefusedByName) {
    std::string text = slurp(proving_ground_path());
    const std::size_t end = text.find('\n', text.find("climate = "));
    text.insert(end + 1, "pools = \"some\"\n");
    const app::MapParse parsed = app::parse_map(text);
    EXPECT_FALSE(parsed.ok);
    EXPECT_NE(parsed.error.find("pools"), std::string::npos) << parsed.error;
}

// G50: TIME OF DAY is a header key of the map, like `climate`: a map says "dusk" and anybody who
// loads it sees the same dusk. Absent, it is noon and nothing is written, so an old map is the
// same bytes in and out.

/// The Proving Ground's text with `extra` header lines put right after `climate`.
std::string proving_ground_with_header(const std::string& extra) {
    std::string text = slurp(proving_ground_path());
    const std::size_t end = text.find('\n', text.find("climate = "));
    text.insert(end + 1, extra);
    return text;
}

TEST(MapTimeOfDay, ADuskMapRoundTripsAsTheVeryBytesItWasLoadedFrom) {
    const std::string text
        = proving_ground_with_header("time_of_day = \"dusk\"\nday_length_minutes = 15\n");
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(parsed.map.time_of_day, protekt::game::TimeOfDay::Dusk);
    EXPECT_EQ(parsed.map.day_length_minutes, 15);
    EXPECT_EQ(app::write_map(parsed.map), text);
}

TEST(MapTimeOfDay, TheProvingGroundHasNoTimeOfDayAndIsNoonThatNeverMoves) {
    const app::MapParse parsed = app::load_map_file(proving_ground_path());
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(parsed.map.time_of_day, protekt::game::TimeOfDay::Noon);
    EXPECT_EQ(parsed.map.day_length_minutes, 0);
    EXPECT_EQ(app::write_map(parsed.map), slurp(proving_ground_path()))
        << "an old map is not rewritten to carry a key it never had";
}

} // namespace

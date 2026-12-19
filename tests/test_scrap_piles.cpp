// G109: SCRAP WHERE HE SAYS. `[[scrap]]` puts a NEUTRAL pile at an ABSOLUTE map tile: no side, and
// a scavenger of either side banks a piece the moment it reaches it. The parser refuses what it can
// by line (off the map, a bad count); the battle, once built, refuses the rest by line too (a
// crater, a building's footprint, a smaller map's edge).
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/scrap.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace {

using namespace protekt::sim;
using protekt::app::load_scenario_data;
using protekt::app::ScenarioParse;

constexpr std::uint64_t kSeed = 20261023;

/// A bare battle: two tanks (so a game has sides) and the piles asked for, on clean ground.
Scenario battle(std::vector<ScrapPile> piles, const std::vector<Spawn>& extra = {}) {
    Scenario s;
    s.seed = kSeed;
    s.spawns = {Spawn{UnitKind::Tank, Side::Player, 20, 20},
                Spawn{UnitKind::Tank, Side::Enemy, 230, 230}};
    for (const Spawn& spawn : extra) {
        s.spawns.push_back(spawn);
    }
    s.piles = std::move(piles);
    return s;
}

std::string base_composition() { return "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 0\ndy = 0\n"; }

bool names(const ScenarioParse& parse, const std::string& line, const std::string& word) {
    return !parse.ok && parse.error.find(line) != std::string::npos
           && parse.error.find(word) != std::string::npos;
}

int tile_x(const Scrap& piece) { return piece.x.floor_int(); }
int tile_y(const Scrap& piece) { return piece.y.floor_int(); }

} // namespace

TEST(ScrapPiles, APileLaysCountPiecesOnAndAroundItsTileAndNowhereElse) {
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    const Sim sim = Sim::create(battle({ScrapPile{100, 100, 9, 1}}));
    ASSERT_EQ(sim.scraps().size(), 9U) << "count pieces, no more and no fewer";
    bool on_the_tile = false;
    for (std::size_t i = 0; i < sim.scraps().size(); ++i) {
        const Scrap& piece = sim.scraps().at(i);
        EXPECT_LE(std::abs(tile_x(piece) - 100), kScrapScatterRadius) << "piece " << i;
        EXPECT_LE(std::abs(tile_y(piece) - 100), kScrapScatterRadius) << "piece " << i;
        on_the_tile = on_the_tile || (tile_x(piece) == 100 && tile_y(piece) == 100);
        for (std::size_t j = 0; j < i; ++j) {
            const Scrap& other = sim.scraps().at(j);
            EXPECT_FALSE(tile_x(piece) == tile_x(other) && tile_y(piece) == tile_y(other))
                << "two pieces of one pile on one tile";
        }
    }
    EXPECT_TRUE(on_the_tile) << "the coordinate the file wrote has biometal on it";
}

TEST(ScrapPiles, ThreePilesLieAtThreeTilesAndLeaveEverythingElseAlone) {
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    const Sim sim = Sim::create(
        battle({ScrapPile{60, 60, 1, 1}, ScrapPile{120, 80, 4, 5}, ScrapPile{200, 150, 12, 9}}));
    ASSERT_EQ(sim.scraps().size(), 17U);
    const std::array<std::array<int, 2>, 3> where{{{60, 60}, {120, 80}, {200, 150}}};
    for (const Scrap& piece : sim.scraps()) {
        const bool near = std::any_of(where.begin(), where.end(), [&](const auto& at) {
            return std::abs(tile_x(piece) - at[0]) <= kScrapScatterRadius
                   && std::abs(tile_y(piece) - at[1]) <= kScrapScatterRadius;
        });
        EXPECT_TRUE(near) << "a piece at (" << tile_x(piece) << ", " << tile_y(piece) << ")";
    }
}

TEST(ScrapPiles, TheSameSeedLaysTheSamePiecesOnTheSameTiles) {
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    const Sim first = Sim::create(battle({ScrapPile{100, 100, 12, 1}}));
    const Sim second = Sim::create(battle({ScrapPile{100, 100, 12, 1}}));
    ASSERT_EQ(first.scraps().size(), second.scraps().size());
    for (std::size_t i = 0; i < first.scraps().size(); ++i) {
        EXPECT_EQ(first.scraps().at(i).x.raw, second.scraps().at(i).x.raw);
        EXPECT_EQ(first.scraps().at(i).y.raw, second.scraps().at(i).y.raw);
    }
}

TEST(ScrapPiles, NoPieceOfAPileLandsWhereNothingCanDriveTo) {
    // On the seed's REAL ground, with craters in it: a pile of the fullest count at every seventh
    // tile of a stretch of the map. Every piece must be on a tile a unit may enter.
    const std::uint64_t seed = 42;
    int piles_laid = 0;
    for (int y = 30; y < 220; y += 7) {
        for (int x = 30; x < 220; x += 7) {
            if (!tile_passable(seed, x, y)) {
                continue;
            }
            Scenario s;
            s.seed = seed;
            s.spawns = {Spawn{UnitKind::Tank, Side::Player, 20, 20},
                        Spawn{UnitKind::Tank, Side::Enemy, 230, 230}};
            s.piles = {ScrapPile{x, y, kMaxPileCount, 1}};
            const Sim sim = Sim::create(s);
            ++piles_laid;
            for (const Scrap& piece : sim.scraps()) {
                EXPECT_TRUE(tile_passable(seed, tile_x(piece), tile_y(piece)))
                    << "a piece in a crater at (" << tile_x(piece) << ", " << tile_y(piece)
                    << ") of the pile at (" << x << ", " << y << ")";
            }
        }
    }
    EXPECT_GT(piles_laid, 100);
}

TEST(ScrapPiles, APileOffTheMapIsRefusedWithItsLineNotClamped) {
    const ScenarioParse high
        = load_scenario_data("[[scrap]]\nx = 256\ny = 3\n" + base_composition());
    EXPECT_TRUE(names(high, "line 2", "off the map")) << high.error;
    const ScenarioParse low
        = load_scenario_data(base_composition() + "\n[[scrap]]\nx = 3\ny = -1\n");
    EXPECT_TRUE(names(low, "line 9", "off the map")) << low.error;
    EXPECT_TRUE(load_scenario_data("[[scrap]]\nx = 255\ny = 0\n" + base_composition()).ok);
}

TEST(ScrapPiles, ASmallerMapsEdgeIsRefusedWhenTheBattleIsBuiltNamingTheLine) {
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    const Scenario s = battle({ScrapPile{150, 40, 1, 12}});
    const Sim sim = Sim::create(s);
    const std::string why = check_scrap_piles(s.piles, kSeed, sim.units(), 100, 100);
    EXPECT_NE(why.find("off the map"), std::string::npos) << why;
    EXPECT_NE(why.find("line 12"), std::string::npos) << why;
    EXPECT_TRUE(check_scrap_piles(s.piles, kSeed, sim.units(), 256, 256).empty());
}

TEST(ScrapPiles, APileInsideASolidFootprintIsRefusedByNameAndLine) {
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    Scenario s = battle({}, {Spawn{UnitKind::Factory, Side::Player, 100, 100}});
    Sim built = Sim::create(s);
    const Unit* factory = nullptr;
    for (const Unit& unit : built.units()) {
        if (unit.kind == UnitKind::Factory) {
            factory = &unit;
        }
    }
    ASSERT_NE(factory, nullptr);
    const std::vector<ScrapPile> piles{
        ScrapPile{factory->x.floor_int(), factory->y.floor_int(), 3, 7}};
    const std::string why = check_scrap_piles(piles, kSeed, built.units(), 256, 256);
    EXPECT_NE(why.find("factory"), std::string::npos) << "names the building: " << why;
    EXPECT_NE(why.find("line 7"), std::string::npos) << why;
    EXPECT_NE(why.find("footprint"), std::string::npos) << why;
}

TEST(ScrapPiles, APileInACraterIsRefusedByLine) {
    // Real ground: the first crater of the seed's map in the 256 x 256 world.
    const std::uint64_t seed = 42;
    int cx = -1;
    int cy = -1;
    for (int y = 0; y < kMapTiles && cx < 0; ++y) {
        for (int x = 0; x < kMapTiles && cx < 0; ++x) {
            if (!tile_passable(seed, x, y)) {
                cx = x;
                cy = y;
            }
        }
    }
    ASSERT_GE(cx, 0) << "this seed has a crater";
    const std::vector<ScrapPile> piles{ScrapPile{cx, cy, 1, 4}};
    const std::string why = check_scrap_piles(piles, seed, {}, kMapTiles, kMapTiles);
    EXPECT_NE(why.find("crater"), std::string::npos) << why;
    EXPECT_NE(why.find("line 4"), std::string::npos) << why;
}

TEST(ScrapPiles, ABadPileIsRefusedWithItsLine) {
    EXPECT_TRUE(
        names(load_scenario_data("[[scrap]]\nx = 3\ny = 3\ncount = 0\n" + base_composition()),
              "line 4", "count"));
    EXPECT_TRUE(
        names(load_scenario_data("[[scrap]]\nx = 3\ny = 3\ncount = 26\n" + base_composition()),
              "line 4", "1..25"));
    EXPECT_TRUE(
        load_scenario_data("[[scrap]]\nx = 3\ny = 3\ncount = 25\n" + base_composition()).ok);
    EXPECT_TRUE(
        names(load_scenario_data("[[scrap]]\nx = 3\n" + base_composition()), "line 1", "'y'"));
    EXPECT_TRUE(names(load_scenario_data("[[scrap]]\nx = 3\nx = 4\ny = 1\n" + base_composition()),
                      "line 3", "twice"));
    EXPECT_TRUE(
        names(load_scenario_data("[[scrap]]\nx = 3\ny = 1\nside = 1\n" + base_composition()),
              "line 4", "side"));
    EXPECT_TRUE(names(load_scenario_data("[[scrap]]\nx = \"3\"\ny = 1\n" + base_composition()),
                      "line 2", "integer"));
}

TEST(ScrapPiles, AFilesPilesTotalAtMostWhatTheGroundHoldsBesideBothSidesLitter) {
    std::string text;
    for (int i = 0; i < 16; ++i) { // 16 x 24 = 384, the bound
        text += "[[scrap]]\nx = " + std::to_string(10 + i) + "\ny = 10\ncount = 24\n";
    }
    EXPECT_TRUE(load_scenario_data(text + base_composition()).ok);
    const ScenarioParse over
        = load_scenario_data(text + "[[scrap]]\nx = 50\ny = 10\ncount = 1\n" + base_composition());
    EXPECT_FALSE(over.ok);
    EXPECT_NE(over.error.find("total"), std::string::npos) << over.error;
}

TEST(ScrapPiles, AFileWithNoScrapTableSpawnsExactlyTodaysScrap) {
    const ScenarioParse parse = load_scenario_data(base_composition());
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_TRUE(parse.data.piles.empty());
    const Scenario s = skirmish(42, parse.data);
    EXPECT_TRUE(s.piles.empty());
    EXPECT_EQ(Sim::create(s).scraps().size(), 2U * static_cast<std::size_t>(kInitialScrapPerSide));
}

TEST(ScrapPiles, APileIsAddedToTheLitterAndNotInsteadOfIt) {
    const ScenarioParse parse
        = load_scenario_data("[human]\nlitter = 5\n[alien]\nlitter = 3\n[[scrap]]\nx = 120\n"
                             "y = 120\ncount = 4\n"
                             + base_composition());
    ASSERT_TRUE(parse.ok) << parse.error;
    const Sim sim = Sim::create(skirmish(42, parse.data));
    EXPECT_EQ(sim.scraps().size(), 5U + 3U + 4U) << "both sides' litter and the neutral pile";
}

TEST(ScrapPiles, ScavengersOfBothSidesBankANeutralPiece) {
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    // One pile by each side's scavenger; neither pile belongs to anyone.
    Sim sim = Sim::create(battle({ScrapPile{84, 100, 2, 1}, ScrapPile{116, 100, 3, 5}},
                                 {Spawn{UnitKind::Scavenger, Side::Player, 80, 100},
                                  Spawn{UnitKind::Scavenger, Side::Enemy, 120, 100}}));
    ASSERT_EQ(sim.scraps().size(), 5U);
    for (int i = 0; i < 3000 && !sim.scraps().empty(); ++i) {
        sim.step();
    }
    EXPECT_TRUE(sim.scraps().empty()) << "every piece of both piles was taken";
    EXPECT_GT(sim.ore(Side::Player), 0) << "the human's scavenger banked a neutral piece";
    EXPECT_GT(sim.ore(Side::Enemy), 0) << "the alien's scavenger banked a neutral piece";
    EXPECT_EQ(sim.ore(Side::Player) + sim.ore(Side::Enemy), 5);
}

TEST(ScrapPiles, OneNeutralPileFeedsWhicheverSideReachesItFirst) {
    const protekt::world::ScopedGround level(protekt::testing::level_ground());
    // The human's scavenger stands beside the pile, the alien's is far off: only the human banks.
    Sim sim = Sim::create(
        battle({ScrapPile{100, 100, 3, 1}}, {Spawn{UnitKind::Scavenger, Side::Player, 97, 100},
                                             Spawn{UnitKind::Scavenger, Side::Enemy, 200, 200}}));
    for (int i = 0; i < 3000 && !sim.scraps().empty(); ++i) {
        sim.step();
    }
    EXPECT_EQ(sim.ore(Side::Player), 3);
    EXPECT_EQ(sim.ore(Side::Enemy), 0);
    // And the other way about: the same pile, the sides swapped.
    Sim swapped = Sim::create(
        battle({ScrapPile{100, 100, 3, 1}}, {Spawn{UnitKind::Scavenger, Side::Enemy, 97, 100},
                                             Spawn{UnitKind::Scavenger, Side::Player, 200, 200}}));
    for (int i = 0; i < 3000 && !swapped.scraps().empty(); ++i) {
        swapped.step();
    }
    EXPECT_EQ(swapped.ore(Side::Enemy), 3);
    EXPECT_EQ(swapped.ore(Side::Player), 0);
}

TEST(ScrapPiles, TheTemplateShowsThreePilesAndParsesAsWritten) {
    const std::string text = protekt::app::scenario_template();
    EXPECT_NE(text.find("[[scrap]]"), std::string::npos);
    EXPECT_NE(text.find("NEUTRAL"), std::string::npos);
    const ScenarioParse parse = load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_EQ(parse.data.piles.size(), 3U);
    EXPECT_EQ(parse.data.piles.front().count, 1) << "the first pile leaves count out: one piece";
}

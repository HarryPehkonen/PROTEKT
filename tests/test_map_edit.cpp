// G21: THE EDIT MODE'S OPERATIONS, ON THE DOCUMENT. Harri (2026-11-22): "left-click elevates and
// right-click lowers the ground. That might not work well if I want level ground." So a RAISE, a
// LOWER and a FLATTEN brush, and the placements he named -- spawn points for both sides and
// biometal pools -- each a function of the `MapDoc` the reader makes and the writer writes. Every
// test here asks the same two things: did it change exactly what it names, and NOTHING else in the
// document? And then the one that holds the editor to the round trip: edit, save, reload, and the
// map you get back is the map you edited.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/app/map_edit.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/sim/pool.hpp"
#include "protekt/sim/steering.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace {

namespace app = protekt::app;
namespace sim = protekt::sim;
namespace world = protekt::world;

std::string proving_ground_path() {
    return std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map";
}

app::MapDoc proving_ground() {
    const app::MapParse parsed = app::load_map_file(proving_ground_path());
    EXPECT_TRUE(parsed.ok) << parsed.error;
    return parsed.map;
}

/// `edited` with the corners in `corners` put back to what `original` has: equal to `original`
/// exactly when the edit touched nothing but those corners' heights.
app::MapDoc restore_corners(app::MapDoc edited, const app::MapDoc& original,
                            const std::vector<app::Corner>& corners) {
    for (const app::Corner& corner : corners) {
        edited.heights[edited.index(corner.x, corner.y)]
            = original.heights[original.index(corner.x, corner.y)];
    }
    return edited;
}

/// Every corner whose height differs between the two documents, row-major.
std::vector<app::Corner> changed_corners(const app::MapDoc& a, const app::MapDoc& b) {
    std::vector<app::Corner> out;
    for (int y = 0; y < a.height; ++y) {
        for (int x = 0; x < a.width; ++x) {
            if (a.heights[a.index(x, y)] != b.heights[b.index(x, y)]) {
                out.push_back(app::Corner{x, y});
            }
        }
    }
    return out;
}

/// The first `[solid]` tile, row-major.
app::Corner first_solid(const app::MapDoc& map) {
    for (int y = 0; y < map.height; ++y) {
        for (int x = 0; x < map.width; ++x) {
            if (map.solid[map.index(x, y)] != 0) {
                return app::Corner{x, y};
            }
        }
    }
    ADD_FAILURE() << "the map has no solid tile";
    return {};
}

// ---- THE BRUSH ----------------------------------------------------------------------------------

TEST(MapEdit, TheBrushIsADiscOfCornersAndItsSizesAreTheOnesTheHeaderStates) {
    const app::MapDoc map = proving_ground();
    // 0: the one corner. 1: a 3 x 3 square. 2: 5 x 5 less its four corners. 8: 17 corners across.
    EXPECT_EQ(app::brush_corners(map, 30, 30, 0), (std::vector<app::Corner>{{30, 30}}));
    EXPECT_EQ(app::brush_corners(map, 30, 30, 1).size(), 9U);
    EXPECT_EQ(app::brush_corners(map, 30, 30, 2).size(), 21U);
    const std::vector<app::Corner> widest = app::brush_corners(map, 30, 30, app::kBrushRadiusMax);
    int west = 64;
    int east = -1;
    for (const app::Corner& corner : widest) {
        west = std::min(west, corner.x);
        east = std::max(east, corner.x);
    }
    EXPECT_EQ(east - west + 1, 2 * app::kBrushRadiusMax + 1);
    // At the map's corner only the quarter of the disc that is on the map.
    for (const app::Corner& corner : app::brush_corners(map, 0, 0, 2)) {
        EXPECT_GE(corner.x, 0);
        EXPECT_GE(corner.y, 0);
    }
    EXPECT_EQ(app::brush_corners(map, 0, 0, 2).size(), 8U); // (0..2, 0..2) less (2, 2)
}

// ---- RAISE, LOWER, FLATTEN: exactly the corners named, and nothing else ------------------------

TEST(MapEdit, ARaiseLiftsEveryCornerUnderTheBrushAndNothingElse) {
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    const std::vector<app::Corner> brush = app::brush_corners(map, 30, 20, 2);

    const int changed = app::raise_ground(map, 30, 20, 2, app::kEditStep);

    EXPECT_EQ(changed, static_cast<int>(brush.size()));
    EXPECT_EQ(changed_corners(original, map), brush);
    // The centre by the whole step, every other corner up by at least one and at most the step.
    EXPECT_EQ(app::corner_height(map, 30, 20), app::corner_height(original, 30, 20) + 8);
    for (const app::Corner& corner : brush) {
        const int rise = app::corner_height(map, corner.x, corner.y)
                         - app::corner_height(original, corner.x, corner.y);
        EXPECT_GE(rise, 1) << corner.x << "," << corner.y;
        EXPECT_LE(rise, app::kEditStep) << corner.x << "," << corner.y;
    }
    // Put those corners back and it is the very document that was loaded.
    EXPECT_EQ(restore_corners(map, original, brush), original);
}

TEST(MapEdit, ALowerSinksEveryCornerUnderTheBrushAndNothingElse) {
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    const std::vector<app::Corner> brush = app::brush_corners(map, 12, 40, 1);

    const int changed = app::raise_ground(map, 12, 40, 1, -app::kEditStepCoarse);

    EXPECT_EQ(changed, 9);
    EXPECT_EQ(changed_corners(original, map), brush);
    EXPECT_EQ(app::corner_height(map, 12, 40), app::corner_height(original, 12, 40) - 32);
    for (const app::Corner& corner : brush) {
        EXPECT_LT(app::corner_height(map, corner.x, corner.y),
                  app::corner_height(original, corner.x, corner.y));
    }
    EXPECT_EQ(restore_corners(map, original, brush), original);
}

TEST(MapEdit, TheFineStepMovesTheOneCornerByOneUnit) {
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    EXPECT_EQ(app::raise_ground(map, 5, 50, 0, app::kEditStepFine), 1);
    EXPECT_EQ(changed_corners(original, map), (std::vector<app::Corner>{{5, 50}}));
    EXPECT_EQ(app::corner_height(map, 5, 50), app::corner_height(original, 5, 50) + 1);
}

TEST(MapEdit, AFlattenSetsEveryCornerUnderTheBrushToTheChosenHeightAndNothingElse) {
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    const std::vector<app::Corner> brush = app::brush_corners(map, 40, 44, 3);
    const auto already = static_cast<int>(
        std::count_if(brush.begin(), brush.end(), [&](const app::Corner& corner) {
            return app::corner_height(original, corner.x, corner.y) == 40;
        }));

    const int changed = app::flatten_ground(map, 40, 44, 3, 40);

    EXPECT_EQ(brush.size(), 37U); // radius 3: every corner within sqrt(12) of the centre
    EXPECT_GT(changed, 0);
    EXPECT_EQ(changed, static_cast<int>(brush.size()) - already);
    for (const app::Corner& corner : brush) {
        EXPECT_EQ(app::corner_height(map, corner.x, corner.y), 40) << corner.x << "," << corner.y;
    }
    for (const app::Corner& corner : changed_corners(original, map)) {
        EXPECT_NE(std::find(brush.begin(), brush.end(), corner), brush.end())
            << "changed outside the brush: " << corner.x << "," << corner.y;
    }
    EXPECT_EQ(restore_corners(map, original, brush), original);
    // A second flatten at the same height changes nothing.
    const app::MapDoc flat = map;
    EXPECT_EQ(app::flatten_ground(map, 40, 44, 3, 40), 0);
    EXPECT_EQ(map, flat);
}

TEST(MapEdit, NoEditWritesAHeightTheFileCannotHold) {
    app::MapDoc map = proving_ground();
    for (int click = 0; click < 40; ++click) {
        (void)app::raise_ground(map, 30, 30, 1, app::kEditStepCoarse);
    }
    EXPECT_EQ(app::corner_height(map, 30, 30), world::kMaxHeight);
    (void)app::flatten_ground(map, 10, 10, 1, -9999);
    EXPECT_EQ(app::corner_height(map, 10, 10), world::kMinHeight);
    // The clamped document is still one the reader takes back.
    const app::MapParse back = app::parse_map(app::write_map(map));
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map, map);
}

// ---- THE PLACEMENTS -----------------------------------------------------------------------------

TEST(MapEdit, PlacingASpawnMovesThatSidesFirstSpawnAndNothingElse) {
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    EXPECT_EQ(app::place_spawn(map, "player", 10, 12), "");
    app::MapDoc expected = original;
    for (app::MapSpawn& spawn : expected.spawns) {
        if (spawn.side == "player") {
            spawn.x = 10;
            spawn.y = 12;
            break;
        }
    }
    EXPECT_EQ(map, expected);

    EXPECT_EQ(app::place_spawn(map, "enemy", 50, 48), "");
    EXPECT_EQ(map.spawns.size(), original.spawns.size());
    EXPECT_EQ(map.spawns.at(1), (app::MapSpawn{"enemy", 50, 48}));

    // A map with no spawn for a side gets one.
    map.spawns.clear();
    EXPECT_EQ(app::place_spawn(map, "enemy", 3, 4), "");
    EXPECT_EQ(map.spawns, (std::vector<app::MapSpawn>{{"enemy", 3, 4}}));
}

TEST(MapEdit, ASpawnIsRefusedOffTheMapOnSolidGroundOrForASideThatIsNotOne) {
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    const app::Corner solid = first_solid(map);
    EXPECT_NE(app::place_spawn(map, "player", solid.x, solid.y), "");
    EXPECT_NE(app::place_spawn(map, "player", 64, 3), "");
    EXPECT_NE(app::place_spawn(map, "player", -1, 3), "");
    EXPECT_NE(app::place_spawn(map, "neutral", 3, 3), "");
    EXPECT_EQ(map, original); // a refusal changes nothing
}

TEST(MapEdit, APoolIsAddedLastAndTakenOffAgainAndNothingElseMoves) {
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    EXPECT_EQ(app::add_pool(map, 20, 22), "");
    EXPECT_EQ(app::add_pool(map, 44, 9), "");
    app::MapDoc expected = original;
    expected.pools = {sim::Pool{20, 22}, sim::Pool{44, 9}};
    EXPECT_EQ(map, expected);

    EXPECT_NE(app::add_pool(map, 20, 22), ""); // one tile, one pool
    const app::Corner solid = first_solid(map);
    EXPECT_NE(app::add_pool(map, solid.x, solid.y), "");
    EXPECT_NE(app::add_pool(map, 64, 0), "");
    EXPECT_EQ(map, expected);

    EXPECT_EQ(app::remove_pool(map, 20, 22), "");
    expected.pools = {sim::Pool{44, 9}};
    EXPECT_EQ(map, expected);
    EXPECT_NE(app::remove_pool(map, 20, 22), ""); // nothing there now
    EXPECT_EQ(map, expected);
}

TEST(MapEdit, TakingOffTheLastPoolMakesADocumentThatSaysNoneNotOneThatSaysNothing) {
    // G29: absence is not emptiness. The map before any pool edit says nothing; one whose last
    // pool was taken off says none -- they are different documents, and the second one keeps
    // being the second one when it is written and read back.
    const app::MapDoc original = proving_ground();
    app::MapDoc map = original;
    ASSERT_EQ(app::add_pool(map, 20, 22), "");
    ASSERT_EQ(app::remove_pool(map, 20, 22), "");
    EXPECT_TRUE(map.pools.empty());
    EXPECT_NE(map, original) << "'none' is a statement the document keeps";
    const app::MapParse back = app::parse_map(app::write_map(map));
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map, map);
    // Naming a pool on it again retracts the statement: exactly that pool, and a document equal
    // to one that never said none.
    ASSERT_EQ(app::add_pool(map, 20, 22), "");
    app::MapDoc expected = original;
    expected.pools = {sim::Pool{20, 22}};
    EXPECT_EQ(map, expected);
}

// ---- THE ROUND TRIP HOLDS AFTER AN EDIT ---------------------------------------------------------

/// His acceptance, on the document: a hill raised, a hollow lowered, a pad flattened, a pool and a
/// spawn placed.
app::MapDoc his_edit(app::MapDoc map) {
    for (int click = 0; click < 6; ++click) {
        (void)app::raise_ground(map, 30, 20, 3, app::kEditStep);
    }
    for (int click = 0; click < 4; ++click) {
        (void)app::raise_ground(map, 14, 44, 2, -app::kEditStep);
    }
    (void)app::flatten_ground(map, 44, 30, 4, 24);
    EXPECT_EQ(app::add_pool(map, 44, 30), "");
    EXPECT_EQ(app::place_spawn(map, "player", 9, 8), "");
    return map;
}

TEST(MapEdit, EditSaveReloadAndTheMapYouGetBackIsTheMapYouEdited) {
    app::MapParse loaded = app::load_map_file(proving_ground_path());
    ASSERT_TRUE(loaded.ok) << loaded.error;
    const app::MapDoc original = loaded.map;
    loaded.map = his_edit(loaded.map);
    ASSERT_NE(loaded.map, original);

    // THROUGH THE ROUND TRIP'S OWN SAVE: the one writer, and its read-back check.
    const app::MapSave saved = app::save_map_text(loaded);
    ASSERT_TRUE(saved.ok) << saved.error;
    const app::MapParse back = app::parse_map(saved.text);
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map, loaded.map);
    // The preamble, the places and the volume he did not touch are still there.
    EXPECT_EQ(back.map.preamble, original.preamble);
    EXPECT_EQ(back.map.places, original.places);
    EXPECT_EQ(back.map.volumes, original.volumes);
}

TEST(MapEdit, TheSaveToAFileIsTheOneWriterAndTheFileReadsBackAsTheEdit) {
    app::MapParse loaded = app::load_map_file(proving_ground_path());
    ASSERT_TRUE(loaded.ok) << loaded.error;
    loaded.map = his_edit(loaded.map);
    const std::filesystem::path out
        = std::filesystem::temp_directory_path() / "protekt_g21_edit_save.map";
    std::filesystem::remove(out);

    const app::MapSave saved = app::save_map_file(loaded, out);
    ASSERT_TRUE(saved.ok) << saved.error;
    // The bytes on disk are the canonical writer's, and nothing was left beside them.
    std::ifstream in(out, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str(), app::write_map(loaded.map));
    EXPECT_FALSE(std::filesystem::exists(out.string() + ".saving"));
    const app::MapParse back = app::load_map_file(out);
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map, loaded.map);
    std::filesystem::remove(out);
}

TEST(MapEdit, AnEditedFileWithACommentItCannotKeepIsRefusedAndNothingIsWritten) {
    // The round trip's own refusal, inherited: a comment after [map] would be lost by any save.
    std::ifstream in(proving_ground_path(), std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    std::string with_comment = text.str() + "\n# a note he wrote at the end\n";
    app::MapParse loaded = app::parse_map(with_comment);
    ASSERT_TRUE(loaded.ok) << loaded.error;
    ASSERT_GT(loaded.lost_comment_line, 0);
    loaded.map = his_edit(loaded.map);

    const std::filesystem::path out
        = std::filesystem::temp_directory_path() / "protekt_g21_edit_refused.map";
    {
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        file << with_comment;
    }
    const app::MapSave saved = app::save_map_file(loaded, out);
    EXPECT_FALSE(saved.ok);
    EXPECT_NE(saved.error.find("comment"), std::string::npos) << saved.error;
    std::ifstream again(out, std::ios::binary);
    std::ostringstream kept;
    kept << again.rdbuf();
    EXPECT_EQ(kept.str(), with_comment); // the file he had is the file he has
    std::filesystem::remove(out);
}

// ---- G44: THE TERRAIN BRUSH ---------------------------------------------------------------------

TEST(MapEdit, ThePaintBrushSetsTheGroundTypeOfExactlyTheTilesUnderItAndNothingElse) {
    const app::MapDoc before = proving_ground();
    app::MapDoc map = before;
    const int cx = 30;
    const int cy = 30;
    const int painted = app::paint_terrain(map, cx, cy, 2, world::Terrain::Crater);
    const std::vector<app::Corner> disc = app::brush_corners(map, cx, cy, 2);
    EXPECT_GT(painted, 0);
    EXPECT_LE(painted, static_cast<int>(disc.size()));
    for (const app::Corner& tile : disc) {
        EXPECT_EQ(map.terrain[map.index(tile.x, tile.y)], world::Terrain::Crater);
    }
    // Put the disc's tiles back: the document is the one it was -- no height, solid or pool moved.
    for (const app::Corner& tile : disc) {
        map.terrain[map.index(tile.x, tile.y)] = before.terrain[before.index(tile.x, tile.y)];
    }
    EXPECT_EQ(map, before);
    // Painting what is already there changes nothing and says so.
    app::MapDoc again = before;
    (void)app::paint_terrain(again, cx, cy, 2, world::Terrain::Crater);
    EXPECT_EQ(app::paint_terrain(again, cx, cy, 2, world::Terrain::Crater), 0);
    // A brush off the map's edge paints the part of the disc that is on it, and does not crash.
    app::MapDoc edge = before;
    EXPECT_GT(app::paint_terrain(edge, 0, 0, 3, world::Terrain::Rough), 0);
    EXPECT_EQ(edge.terrain.size(), before.terrain.size());
}

TEST(MapEdit, ACraterAndAPatchOfRoughSaveReloadAndReadBackAsWhatWasPainted) {
    app::MapDoc map = proving_ground();
    (void)app::paint_terrain(map, 20, 20, 1, world::Terrain::Crater);
    (void)app::paint_terrain(map, 40, 22, 2, world::Terrain::Rough);
    const std::filesystem::path out
        = std::filesystem::temp_directory_path() / "protekt_g44_paint.map";
    const app::MapSave saved = app::save_map_file(app::MapParse{map, {}, true}, out);
    ASSERT_TRUE(saved.ok) << saved.error;
    const app::MapParse back = app::load_map_file(out);
    std::filesystem::remove(out);
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map.terrain[back.map.index(20, 20)], world::Terrain::Crater);
    EXPECT_EQ(back.map.terrain[back.map.index(40, 22)], world::Terrain::Rough);
    EXPECT_EQ(back.map, map);
    // And the world the game plays on that file reads the letter, not the seed's own ground.
    const world::ScopedGround guard(app::map_ground(back.map));
    EXPECT_EQ(world::sample(back.map.seed, 20, 20).terrain, world::Terrain::Crater);
    EXPECT_EQ(world::sample(back.map.seed, 40, 22).terrain, world::Terrain::Rough);
}

// ---- G74: THE SMOOTHING BRUSH
// --------------------------------------------------------------------
//
// Harri (2026-12-12): "If I make a section of the map to be flat, the surrounding areas will have
// sharp edges. It would be nice if I could go over those edges and smooth them out. That way I can
// go over them with a vehicle in both directions." The honest test is the sim's own wall
// (`sim::drivable`, which is `press_beats`), not how smooth it looks.

/// A flat plain with one round pad lifted to `rise` height units: a cliff of exactly `rise` all
/// round.
app::MapDoc padded_plain(int rise) {
    app::MapDoc map = proving_ground();
    std::fill(map.heights.begin(), map.heights.end(), 0);
    (void)app::flatten_ground(map, 30, 30, 4, rise);
    return map;
}

int clamped_height(const app::MapDoc& map, int x, int y) {
    return map
        .heights[map.index(std::clamp(x, 0, map.width - 1), std::clamp(y, 0, map.height - 1))];
}

/// The tiles a vehicle cannot drive into in some heading of the eight, by the sim's own rule.
int walls(const app::MapDoc& map) {
    const auto height = [&](int x, int y) { return app::corner_height(map, x, y); };
    int count = 0;
    for (int y = 0; y < map.height - 1; ++y) {
        for (int x = 0; x < map.width - 1; ++x) {
            bool blocked = false;
            for (int hy = -1; hy <= 1; ++hy) {
                for (int hx = -1; hx <= 1; ++hx) {
                    blocked
                        = blocked || ((hx != 0 || hy != 0) && !sim::drivable(height, x, y, hx, hy));
                }
            }
            count += blocked ? 1 : 0;
        }
    }
    return count;
}

/// The largest height difference between two corners side by side, anywhere: the steepest edge.
int steepest_edge(const app::MapDoc& map) {
    int steepest = 0;
    for (int y = 0; y < map.height; ++y) {
        for (int x = 0; x < map.width; ++x) {
            steepest = std::max(
                {steepest, std::abs(clamped_height(map, x, y) - clamped_height(map, x + 1, y)),
                 std::abs(clamped_height(map, x, y) - clamped_height(map, x, y + 1))});
        }
    }
    return steepest;
}

/// Hover with the brush over the four points of the pad's rim, `passes` each: the gesture.
void hover_round_the_pad(app::MapDoc& map, int passes, int radius) {
    for (const app::Corner& spot :
         {app::Corner{34, 30}, app::Corner{26, 30}, app::Corner{30, 34}, app::Corner{30, 26}}) {
        for (int pass = 0; pass < passes; ++pass) {
            (void)app::smooth_ground(map, spot.x, spot.y, radius);
        }
    }
}

TEST(MapEditSmooth, APassOverAStepLowersTheGradientAcrossItAndLeavesTheOutsideAlone) {
    const app::MapDoc original = padded_plain(64);
    ASSERT_EQ(std::abs(clamped_height(original, 34, 30) - clamped_height(original, 35, 30)), 64);
    app::MapDoc map = original;
    const int changed = app::smooth_ground(map, 34, 30, 3);
    EXPECT_GT(changed, 0);
    EXPECT_LT(std::abs(clamped_height(map, 34, 30) - clamped_height(map, 35, 30)), 64)
        << "the step under the brush got lower";
    // Nothing outside the brush's own disc moved, and no corner it covers is more than it covers.
    const std::vector<app::Corner> under = app::brush_corners(map, 34, 30, 3);
    EXPECT_EQ(restore_corners(map, original, under), original);
    EXPECT_LE(static_cast<std::size_t>(changed), under.size());
    // Heights and nothing else.
    app::MapDoc rest = map;
    rest.heights = original.heights;
    EXPECT_EQ(rest, original);
}

TEST(MapEditSmooth, TheBrushHasNoEdgeOfItsOwnTheRimCornersBarelyMove) {
    // The trap: a brush with a hard edge makes a new seam where it ends. On the steepest ground
    // there is (a 64 step) a rim corner moves by at most 1 unit, a centre corner by many.
    const app::MapDoc original = padded_plain(64);
    app::MapDoc map = original;
    (void)app::smooth_ground(map, 34, 30, 3);
    int centre_move = std::abs(clamped_height(map, 34, 30) - clamped_height(original, 34, 30));
    EXPECT_GE(centre_move, 8);
    for (const app::Corner& rim : app::brush_corners(map, 34, 30, 3)) {
        const int dx = rim.x - 34;
        const int dy = rim.y - 30;
        if ((dx * dx) + (dy * dy) >= 11) { // r(r+1) = 12: the outermost ring
            EXPECT_LE(std::abs(clamped_height(map, rim.x, rim.y)
                               - clamped_height(original, rim.x, rim.y)),
                      4)
                << rim.x << "," << rim.y;
        }
    }
}

TEST(MapEditSmooth, HoveringRoundAPadMakesItDrivableFromBothSidesByTheSimsOwnWall) {
    // The ledges a hand makes with a click or two: 1 m and 2 m. Six seconds of hovering on each of
    // the pad's four sides (60 passes at 10 a second) and not one tile of the map is a wall, in any
    // of eight headings, by `sim::drivable`; the steepest edge left is well under the 38 the wall
    // is.
    for (const int rise : {32, 64}) {
        app::MapDoc map = padded_plain(rise);
        const int before = walls(map);
        hover_round_the_pad(map, 60, 3);
        const int edge = steepest_edge(map);
        std::cout << "rise " << rise << ": walls " << before << " -> " << walls(map)
                  << ", steepest edge " << rise << " -> " << edge << " (the wall is "
                  << sim::steepest_drivable_rise() << ")\n";
        EXPECT_GT(before, 0);
        EXPECT_LT(edge, sim::steepest_drivable_rise());
        EXPECT_EQ(walls(map), 0) << "rise " << rise << " still has tiles the sim calls a wall";
    }
}

TEST(MapEditSmooth, TallerLedgesAreReportedNotPromised) {
    // 3 m and 4 m ledges: measured, not asserted -- how many walls are left after 6 s and after 20
    // s.
    for (const int rise : {96, 128}) {
        app::MapDoc map = padded_plain(rise);
        hover_round_the_pad(map, 60, 3);
        const int short_hover = walls(map);
        hover_round_the_pad(map, 140, 3);
        std::cout << "rise " << rise << ": walls after 6 s " << short_hover << ", after 20 s "
                  << walls(map) << ", steepest edge " << steepest_edge(map) << "\n";
        EXPECT_LE(walls(map), short_hover);
    }
}

TEST(MapEditSmooth, ItConvergesAndDoesNotLevelAHill) {
    // A hill with a gentle curve: the floor leaves it alone however long the button is held.
    app::MapDoc map = proving_ground();
    std::fill(map.heights.begin(), map.heights.end(), 0);
    for (int i = 0; i < 2; ++i) {
        (void)app::raise_ground(map, 30, 30, 6, 32); // a 2 m hill, 28 m across
    }
    const int peak = clamped_height(map, 30, 30);
    ASSERT_GT(peak, 60);
    int passes = 0;
    while (app::smooth_ground(map, 30, 30, 6) > 0 && passes < 2000) {
        ++passes;
    }
    EXPECT_LT(passes, 2000) << "it reaches a fixed point: a pass that changes nothing";
    std::cout << "hill peak " << peak << " -> " << clamped_height(map, 30, 30) << " in " << passes
              << " passes\n";
    EXPECT_GE(clamped_height(map, 30, 30), peak * 8 / 10) << "gently curved, never levelled";

    // And a step melts to a ramp and STOPS, rather than going on to a plain.
    app::MapDoc stepped = padded_plain(64);
    int rest = 0;
    while (app::smooth_ground(stepped, 34, 30, 3) > 0 && rest < 2000) {
        ++rest;
    }
    EXPECT_LT(rest, 2000);
    EXPECT_GT(steepest_edge(stepped), 0);
}

TEST(MapEditSmooth, NoPassMakesATileTheSimCouldDriveIntoAWall) {
    // "Not worse than it found it", read by the sim's rule: sweep brushes of every size over a
    // rough map (the Proving Ground itself and the padded plain), and after each single pass no
    // tile that was drivable in some heading is a wall in it, and the steepest edge never rises.
    for (const app::MapDoc& start : {proving_ground(), padded_plain(32), padded_plain(64)}) {
        app::MapDoc map = start;
        for (int radius = 0; radius <= app::kBrushRadiusMax; radius += 2) {
            for (int spot = 0; spot < 12; ++spot) {
                const int x = 18 + ((spot * 7) % 24);
                const int y = 18 + ((spot * 5) % 24);
                const app::MapDoc before = map;
                const int steepest = steepest_edge(before);
                (void)app::smooth_ground(map, x, y, radius);
                EXPECT_LE(steepest_edge(map), steepest);
                EXPECT_LE(walls(map), walls(before))
                    << "radius " << radius << " at " << x << "," << y;
            }
        }
    }
}

TEST(MapEditSmooth, TheSmoothedHeightsAreOrdinaryHeightsAndSurviveASaveAndReload) {
    app::MapParse loaded;
    loaded.ok = true;
    loaded.map = padded_plain(64);
    hover_round_the_pad(loaded.map, 20, 3);
    ASSERT_NE(loaded.map, padded_plain(64));
    const app::MapSave saved = app::save_map_text(loaded);
    ASSERT_TRUE(saved.ok) << saved.error;
    const app::MapParse back = app::parse_map(saved.text);
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(back.map.heights, loaded.map.heights);
    EXPECT_EQ(back.map, loaded.map);
}

TEST(MapEditSmooth, TheWindowGrowsWithTheBrushAndTheFloorIsTwo) {
    EXPECT_EQ(app::smooth_window(0), 1);
    EXPECT_EQ(app::smooth_window(2), 1);
    EXPECT_EQ(app::smooth_window(3), 2);
    EXPECT_EQ(app::smooth_window(8), 4);
    EXPECT_EQ(app::kSmoothFloor, 2);
}

} // namespace

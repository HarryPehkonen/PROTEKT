// G43: ONE SEED, ONE MAP. `protekt-game --seed N` plays the world `sim::kMapTiles` wide; the map
// `protekt-map gen --seed N` writes, played with `--mapfile`, must be that same world -- not a
// sixteenth of it -- and the game must SAY what size it loaded. Every size here is a relation
// against `sim::kMapTiles`, never a literal, so the two cannot drift apart again.
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/app/dump.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace {

// G46: the real game initialises Vulkan (lavapipe), which races inside itself under ThreadSanitizer
// and cannot be instrumented. Same rule, same idiom as the RenderTest / GameCliTest tests: skip
// under tsan, RUN everywhere else (`tests`, `asan`, release).
#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace fs = std::filesystem;
namespace app = protekt::app;
namespace sim = protekt::sim;
namespace world = protekt::world;

constexpr std::uint64_t kSeed = 42;

std::string slurp(const fs::path& path) {
    std::ifstream in(path);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// Runs `command` through the shell, both streams into the returned text.
std::string run(const std::string& command, int& code) {
    static int counter = 0;
    const fs::path file = fs::path(::testing::TempDir())
                          / ("g43-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
    const int status = std::system((command + " >" + file.string() + " 2>&1").c_str());
    code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    std::string text = slurp(file);
    std::error_code ignored;
    fs::remove(file, ignored);
    return text;
}

/// The state hash of the battle `skirmish(seed)` makes -- with `map` installed as the world and
/// wired in, exactly as the game builds one, or the seed's own world when null -- after `ticks`.
std::uint64_t played_hash(const app::MapDoc* map, sim::Tick ticks) {
    sim::ScenarioData data = sim::default_data();
    std::optional<world::ScopedGround> ground;
    if (map != nullptr) {
        ground.emplace(app::map_ground(*map));
        data = app::map_scenario_data(*map, std::move(data));
    }
    sim::Sim battle = sim::Sim::create(sim::skirmish(kSeed, data));
    for (sim::Tick t = 0; t < ticks; ++t) {
        battle.step();
    }
    return battle.state_hash();
}

} // namespace

// The relation itself: the tool's default is the world's side, and the map's largest side is too.
TEST(OneSeedOneMap, TheDefaultMapIsTheWorldTheGamePlays) {
    EXPECT_EQ(app::kDefaultMapSide, sim::kMapTiles);
    EXPECT_EQ(app::kMapMaxSide, sim::kMapTiles);
    const app::MapDoc map = app::generate_map(kSeed, app::kDefaultMapSide);
    EXPECT_EQ(map.width, sim::kMapTiles);
    EXPECT_EQ(map.height, sim::kMapTiles);
    // A request for more than the world is the world, not a quiet 64.
    EXPECT_EQ(app::generate_map(kSeed, sim::kMapTiles + 50).width, sim::kMapTiles);
}

// The red of today: `gen` with no --size, as a real process, then read back.
TEST(OneSeedOneMap, GenWithNoSizeWritesTheWorldSide) {
    const fs::path path
        = fs::path(::testing::TempDir()) / ("g43-gen-" + std::to_string(::getpid()));
    int code = 0;
    run(std::string{PROTEKT_MAP} + " gen --seed 42 --out " + path.string(), code);
    ASSERT_EQ(code, 0);
    const app::MapParse parsed = app::load_map_file(path);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(parsed.map.width, sim::kMapTiles);
    EXPECT_EQ(parsed.map.height, sim::kMapTiles);
    // ... and --size 256 spelled out is no longer clamped to a chunk.
    run(std::string{PROTEKT_MAP} + " gen --seed 42 --size " + std::to_string(sim::kMapTiles)
            + " --out " + path.string(),
        code);
    EXPECT_EQ(app::load_map_file(path).map.width, sim::kMapTiles);
    fs::remove(path);
}

// `--help` and the docs state the default, from the sim's number.
TEST(OneSeedOneMap, TheHelpAndTheDocsStateTheDefault) {
    int code = 0;
    const std::string help = run(std::string{PROTEKT_MAP} + " --help", code);
    const std::string side = std::to_string(sim::kMapTiles);
    EXPECT_NE(help.find("default " + side), std::string::npos) << help;
    const std::string docs = slurp(fs::path(PROTEKT_SOURCE_DIR) / "docs" / "MAPS.md");
    EXPECT_NE(docs.find("`gen` writes the whole world, " + side + " x " + side), std::string::npos);
}

// The point: the map `gen` writes IS the seed's world -- same ground far past the old 64, same
// bases, so the same battle, tick for tick.
TEST(OneSeedOneMap, TheGeneratedMapIsTheSeedsWorld) {
    const app::MapDoc map = app::generate_map(kSeed, app::kDefaultMapSide);
    for (const int tile : {0, 63, 64, 100, sim::kMapTiles / 2, sim::kMapTiles - 1}) {
        const world::Tile seeded = world::sample(kSeed, tile, sim::kMapTiles - 1 - tile);
        EXPECT_EQ(map.heights[map.index(tile, sim::kMapTiles - 1 - tile)], seeded.height) << tile;
        EXPECT_EQ(map.terrain[map.index(tile, sim::kMapTiles - 1 - tile)], seeded.terrain) << tile;
    }
    EXPECT_EQ(played_hash(&map, 0), played_hash(nullptr, 0));
    EXPECT_EQ(played_hash(&map, 120), played_hash(nullptr, 120));
    // Through the text, as the game reads a file.
    const app::MapParse back = app::parse_map(app::write_map(map));
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_EQ(played_hash(&back.map, 120), played_hash(nullptr, 120));
}

// A small map is legitimate and honoured: it stays the size its file names, and past its edge is
// not ground.
TEST(OneSeedOneMap, ASmallerMapIsHonoured) {
    const int side = sim::kMapTiles / 4;
    const app::MapDoc map = app::generate_map(kSeed, side);
    EXPECT_EQ(map.width, side);
    const world::ScopedGround ground(app::map_ground(map));
    EXPECT_EQ(world::sample(kSeed, side, 0).terrain, world::Terrain::Crater);
    EXPECT_EQ(world::sample(kSeed, 0, side).terrain, world::Terrain::Crater);
}

// The dump header names the size beside the build stamp: the world's for no map, the map's own
// for a smaller one -- and a header that contradicts its map is refused.
TEST(OneSeedOneMap, TheDumpHeaderSaysTheSize) {
    const std::string side = std::to_string(sim::kMapTiles);
    sim::Sim seeded = sim::Sim::create(sim::skirmish(kSeed));
    const std::string none = app::write_dump(seeded, app::DumpContext{});
    EXPECT_NE(none.find("\nmap-size " + side + "x" + side + "\n"), std::string::npos);
    EXPECT_LT(none.find("\nbuild "), none.find("\nmap-size "));
    EXPECT_EQ(app::parse_dump(none).value_or(app::Dump{}).map_width, sim::kMapTiles);

    const int small = sim::kMapTiles / 4;
    const app::MapDoc map = app::generate_map(kSeed, small);
    const std::string text = app::write_map(map);
    const world::ScopedGround ground(app::map_ground(map));
    sim::Sim on_map
        = sim::Sim::create(sim::skirmish(kSeed, app::map_scenario_data(map, sim::default_data())));
    app::DumpContext context;
    context.map = app::DumpSource{"/tmp/small.map", text};
    const std::string dump = app::write_dump(on_map, context);
    const std::string said = std::to_string(small);
    EXPECT_NE(dump.find("\nmap-size " + said + "x" + said + "\n"), std::string::npos);
    const app::Dump parsed = app::parse_dump(dump).value_or(app::Dump{});
    EXPECT_EQ(parsed.map_width, small);
    EXPECT_TRUE(app::replay_dump(parsed).ok);

    std::string lying = dump;
    lying.replace(lying.find("map-size " + said + "x" + said),
                  ("map-size " + said + "x" + said).size(), "map-size " + side + "x" + side);
    const std::optional<app::Dump> liar = app::parse_dump(lying);
    EXPECT_TRUE(liar.has_value());
    EXPECT_FALSE(app::replay_dump(liar.value_or(app::Dump{})).ok);
}

#ifdef PROTEKT_GAME
// The game SAYS the size, whichever way the world came: the seed's own, a full map, a small one.
TEST(OneSeedOneMap, TheGameSaysWhatSizeItLoaded) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "skipped under ThreadSanitizer: the game launches Vulkan (lavapipe), which "
                        "races inside itself and cannot be instrumented; see docs/PLAN.md";
    }
    const std::string side = std::to_string(sim::kMapTiles);
    const std::string game = std::string{PROTEKT_GAME} + " --headless --frames 1";
    int code = 0;
    const std::string seeded = run(game + " --seed 42", code);
    EXPECT_NE(seeded.find("world " + side + "x" + side + " tiles"), std::string::npos) << seeded;

    const fs::path full
        = fs::path(::testing::TempDir()) / ("g43-full-" + std::to_string(::getpid()));
    app::MapSave saved = app::save_map_file(
        app::parse_map(app::write_map(app::generate_map(kSeed, sim::kMapTiles))), full);
    ASSERT_TRUE(saved.ok) << saved.error;
    const std::string from_map = run(game + " --mapfile " + full.string(), code);
    EXPECT_NE(from_map.find("world " + side + "x" + side + " tiles"), std::string::npos)
        << from_map;
    fs::remove(full);

    const fs::path little
        = fs::path(::testing::TempDir()) / ("g43-small-" + std::to_string(::getpid()));
    const int small = sim::kMapTiles / 4;
    saved = app::save_map_file(app::parse_map(app::write_map(app::generate_map(kSeed, small))),
                               little);
    ASSERT_TRUE(saved.ok) << saved.error;
    const std::string honoured = run(game + " --mapfile " + little.string(), code);
    EXPECT_NE(
        honoured.find("world " + std::to_string(small) + "x" + std::to_string(small) + " tiles"),
        std::string::npos)
        << honoured;
    fs::remove(little);
}
#endif

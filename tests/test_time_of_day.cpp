// G50: TIME OF DAY. A look the map carries, so a shared map looks shared (Harri, 2026-12-05:
// "having all the options in a map file is optimal.  That way sharing is easy.").  The file says a
// NAME, ONE table says what the name looks like, and ONE clock (a `time` in 0..1) is what the
// picture is a function of -- a fixed time of day is a clock that does not run, not a second code
// path.
//
// A look and only a look: the sim never reads any of this, and a night hides nothing from the AI.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "protekt/app/map_file.hpp"
#include "protekt/game/climate.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/time_of_day.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

namespace app = protekt::app;
namespace game = protekt::game;
namespace math = protekt::math;
using game::TimeOfDay;

constexpr std::array<TimeOfDay, game::kTimeOfDayCount> kAll{TimeOfDay::Dawn, TimeOfDay::Morning,
                                                            TimeOfDay::Noon, TimeOfDay::Afternoon,
                                                            TimeOfDay::Dusk, TimeOfDay::Night};

std::string slurp(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string good_map(const std::string& extra) {
    return "[map]\nname = \"t\"\nseed = 1\nwidth = 2\nheight = 2\nclimate = \"temperate\"\n" + extra
           + "\n[terrain]\nrows = \"\"\"\nff\nff\n\"\"\"\n[height]\nrows = \"\"\"\n   0    0\n   0 "
             "   0\n\"\"\"\n";
}

/// The shipped Proving Ground (canonical form) with `extra` header lines right after `climate`.
std::string proving_ground_with_header(const std::string& extra) {
    std::string text = slurp(std::string{PROTEKT_SOURCE_DIR} + "/assets/maps/proving_ground.map");
    const std::size_t end = text.find('\n', text.find("climate = "));
    text.insert(end + 1, extra);
    return text;
}

/// The scene's light, or an all-zero one when it carries none (a test that needs one has asserted
/// it is there; this is the checked read the static analyser can see).
game::SceneLight light_of(const game::Scene& scene) {
    if (!scene.light.has_value()) {
        return game::SceneLight{};
    }
    return *scene.light;
}

game::SceneOptions rig() {
    game::SceneOptions o;
    o.seed = 42;
    o.radius_tiles = 12;
    o.camera.x = 100.0F;
    o.camera.y = 8.0F;
    o.camera.z = 100.0F;
    o.show_ship_gauge = false;
    o.show_ledger = false;
    return o;
}

protekt::sim::Sim battle() {
    return protekt::sim::Sim::create(protekt::sim::skirmish(42, protekt::sim::default_data()));
}

// What the map says -----------------------------------------------------------------------------

TEST(TimeOfDay, EveryPresetHasItsOwnNameAndTheNameRoundTrips) {
    std::vector<std::string> names;
    for (const TimeOfDay t : kAll) {
        const auto name = std::string{game::time_of_day_name(t)};
        names.push_back(name);
        EXPECT_EQ(game::time_of_day_from_name(name), std::optional<TimeOfDay>{t}) << name;
    }
    std::sort(names.begin(), names.end());
    EXPECT_EQ(names,
              (std::vector<std::string>{"afternoon", "dawn", "dusk", "morning", "night", "noon"}));
    EXPECT_FALSE(game::time_of_day_from_name("Noon")) << "strict: no case folding";
    EXPECT_FALSE(game::time_of_day_from_name("midnight")) << "strict: no aliases";
}

TEST(TimeOfDay, TheHeaderKeysAreReadFromTheMap) {
    const app::MapParse parsed
        = app::parse_map(good_map("time_of_day = \"dusk\"\nday_length_minutes = 20\n"));
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(parsed.map.time_of_day, TimeOfDay::Dusk);
    EXPECT_EQ(parsed.map.day_length_minutes, 20);
}

TEST(TimeOfDay, NoKeyIsNoonAndATimeThatNeverMoves) {
    const app::MapParse parsed = app::parse_map(good_map(""));
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(parsed.map.time_of_day, TimeOfDay::Noon);
    EXPECT_EQ(parsed.map.day_length_minutes, 0);
}

TEST(TimeOfDay, ABadNameOrLengthIsRefusedByNameNeverPlayedAsNoon) {
    const app::MapParse bad = app::parse_map(good_map("time_of_day = \"midnight\""));
    ASSERT_FALSE(bad.ok);
    EXPECT_NE(bad.error.find("midnight"), std::string::npos) << bad.error;
    EXPECT_NE(bad.error.find("dusk"), std::string::npos) << "it lists the presets: " << bad.error;
    EXPECT_FALSE(app::parse_map(good_map("day_length_minutes = -1")).ok);
    EXPECT_FALSE(app::parse_map(good_map("day_length_minutes = 1441")).ok);
    EXPECT_FALSE(app::parse_map(good_map("day_length_minutes = \"ten\"")).ok);
}

TEST(TimeOfDay, TheMapFileRoundTripsEveryPresetAndTheLength) {
    for (const TimeOfDay t : kAll) {
        const std::string key
            = "time_of_day = \"" + std::string{game::time_of_day_name(t)} + "\"\n";
        const std::string text = proving_ground_with_header(key + "day_length_minutes = 12\n");
        const app::MapParse parsed = app::parse_map(text);
        ASSERT_TRUE(parsed.ok) << parsed.error;
        const app::MapSave saved = app::save_map_text(parsed);
        ASSERT_TRUE(saved.ok) << saved.error;
        if (t == TimeOfDay::Noon) {
            // Noon is the default, so a save leaves the key out: the same MEANING, in canonical
            // form.
            const app::MapParse again = app::parse_map(saved.text);
            ASSERT_TRUE(again.ok) << again.error;
            EXPECT_EQ(again.map, parsed.map);
            continue;
        }
        EXPECT_EQ(saved.text, text) << "a canonical file comes back as its own bytes";
    }
}

TEST(TimeOfDay, ANoonMapWritesNeitherKeySoAnOldMapSavesAsItWas) {
    const std::string text = proving_ground_with_header("");
    const app::MapParse parsed = app::parse_map(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_EQ(app::write_map(parsed.map), text);
    EXPECT_EQ(app::write_map(parsed.map).find("time_of_day"), std::string::npos);
}

// The table and the clock -----------------------------------------------------------------------

TEST(TimeOfDay, NoonIsTodaysLightExactly) {
    const game::DayLook look = game::day_look(game::preset_time(TimeOfDay::Noon));
    EXPECT_EQ(look.sun_direction, math::normalise(game::kSunDirection)) << "bit for bit";
    EXPECT_EQ(look.moon_direction, math::normalise(game::kMoonDirection));
    EXPECT_EQ(look.ambient, game::kShadeFloor);
    EXPECT_EQ(look.sun_colour, (math::Vec3{1.0F, 1.0F, 1.0F}));
    EXPECT_EQ(look.moon_light, 0.0F);
    EXPECT_EQ(look.exposure, 1.0F);
    EXPECT_EQ(look.horizon_gain, (math::Vec3{1.0F, 1.0F, 1.0F}));
    EXPECT_EQ(look.zenith_gain, (math::Vec3{1.0F, 1.0F, 1.0F}));
    EXPECT_EQ(look.fog_far_scale, 1.0F);
    EXPECT_TRUE(look.sun_up);
}

TEST(TimeOfDay, EachPresetIsExactlyItsRowAtItsOwnTimeAndTheSixLooksAreDistinct) {
    for (const TimeOfDay t : kAll) {
        const game::TimeRow& row = game::time_row(t);
        EXPECT_EQ(row.time, game::preset_time(t));
        const game::DayLook look = game::day_look(row.time);
        EXPECT_EQ(look.ambient, row.ambient) << game::time_of_day_name(t);
        EXPECT_EQ(look.exposure, row.exposure) << game::time_of_day_name(t);
        EXPECT_EQ(look.fog_far_scale, row.fog_far_scale) << game::time_of_day_name(t);
        EXPECT_EQ(look.horizon_gain, row.horizon_gain) << game::time_of_day_name(t);
    }
    for (std::size_t i = 0; i < kAll.size(); ++i) {
        for (std::size_t j = i + 1; j < kAll.size(); ++j) {
            EXPECT_NE(game::day_look(game::preset_time(kAll.at(i))).sun_direction,
                      game::day_look(game::preset_time(kAll.at(j))).sun_direction)
                << i << " and " << j;
        }
    }
}

TEST(TimeOfDay, NightIsDarkAndTheSunHasSetOnIt) {
    const game::DayLook night = game::day_look(game::preset_time(TimeOfDay::Night));
    EXPECT_FALSE(night.sun_up);
    EXPECT_EQ(night.sun_colour, (math::Vec3{0.0F, 0.0F, 0.0F})) << "no sunlight at night";
    EXPECT_LT(night.ambient, 0.10F) << "Harri: completely dark is fine; do not raise the floor";
    EXPECT_GT(night.moon_light, 0.0F);
    EXPECT_TRUE(night.moon_up);
    // The darkest a lit face gets, over the whole day, is not at noon.
    for (const TimeOfDay t : kAll) {
        EXPECT_LE(night.ambient, game::time_row(t).ambient);
    }
}

TEST(TimeOfDay, TheSunSetsAndRisesOnTheClockWithoutAJump) {
    // A day swept in a thousand steps: no two neighbours' suns are far apart, and the sun is up
    // for some of it and down for the rest.
    math::Vec3 last = game::day_look(0.0F).sun_direction;
    int up = 0;
    for (int i = 1; i <= 1000; ++i) {
        const game::DayLook look = game::day_look(static_cast<float>(i) / 1000.0F);
        const math::Vec3& now = look.sun_direction;
        const float dx = now[0] - last[0];
        const float dy = now[1] - last[1];
        const float dz = now[2] - last[2];
        EXPECT_LT(std::sqrt((dx * dx) + (dy * dy) + (dz * dz)), 0.1F) << "at " << i;
        last = now;
        up += look.sun_up ? 1 : 0;
    }
    EXPECT_GT(up, 300);
    EXPECT_LT(up, 700);
}

TEST(TimeOfDay, ADayLengthOfZeroNeverMovesTheTime) {
    for (const TimeOfDay t : kAll) {
        EXPECT_EQ(game::clock_time(t, 0, 0.0), game::preset_time(t));
        EXPECT_EQ(game::clock_time(t, 0, 123456.0), game::preset_time(t))
            << "the clock does not run";
    }
}

TEST(TimeOfDay, ADayLengthOfNMinutesIsAFullTurnOfTheClockInNMinutes) {
    EXPECT_NEAR(game::clock_time(TimeOfDay::Noon, 10, 300.0), 0.0F, 1e-6F)
        << "half of a ten minute day after noon is midnight";
    EXPECT_NEAR(game::clock_time(TimeOfDay::Dusk, 10, 600.0), game::preset_time(TimeOfDay::Dusk),
                1e-5F);
    EXPECT_NEAR(game::clock_time(TimeOfDay::Noon, 10, 150.0), 0.75F, 1e-6F);
    for (double s = 0.0; s < 5000.0; s += 37.0) {
        const float t = game::clock_time(TimeOfDay::Dawn, 7, s);
        EXPECT_GE(t, 0.0F);
        EXPECT_LT(t, 1.0F);
    }
}

// G66: the sun's bearing is a function of the clock alone. A day of N minutes advances the clock by
// elapsed / (N * 60), so the sun's direction after a known delta is the direction at that time,
// and it comes back to where it started after exactly one day, through midnight.
TEST(TimeOfDay, TheSunMovesByTheAmountTheDayLengthSaysAndWrapsAtMidnight) {
    const float start = game::preset_time(TimeOfDay::Morning);
    // A twenty minute day: 5 minutes is a quarter of the day.
    const float quarter = game::clock_time(TimeOfDay::Morning, 20, 300.0);
    EXPECT_NEAR(quarter, std::fmod(start + 0.25F, 1.0F), 1e-6F);
    const math::Vec3 a = game::day_look(start).sun_direction;
    const math::Vec3 b = game::day_look(quarter).sun_direction;
    EXPECT_NE(a, b) << "the sun moved";
    EXPECT_EQ(b, game::day_look(std::fmod(start + 0.25F, 1.0F)).sun_direction);

    // A whole day (and two) later the picture is the starting picture; half a day on, the sun is
    // where the other side of the day puts it.
    for (const double days : {1.0, 2.0}) {
        EXPECT_NEAR(game::clock_time(TimeOfDay::Morning, 20, days * 1200.0), start, 1e-5F);
    }
    // Through midnight: dusk plus a little more than the rest of the day lands just past 0.
    const float past = game::clock_time(TimeOfDay::Dusk, 10,
                                        600.0 * (1.0F - game::preset_time(TimeOfDay::Dusk)) + 6.0);
    EXPECT_NEAR(past, 0.01F, 1e-4F);
    EXPECT_GE(past, 0.0F);
    EXPECT_LT(past, 1.0F);
}

// The scene -------------------------------------------------------------------------------------

/// The sky is laid out right after the terrain, as `build_scene` lists it: the dome, then the sun
/// disc, then the moon disc. The terrain is (2r+2)^2 quads of six vertices.
std::size_t sky_start(const game::SceneOptions& options) {
    const auto side = static_cast<std::size_t>(options.radius_tiles) * 2U + 2U;
    return side * side * 6U;
}

std::size_t sun_start(const game::SceneOptions& options) {
    return sky_start(options) + game::kSkyVertexCount - game::kMoonDiscVertexCount
           - game::kSunDiscVertexCount;
}

/// The unit vector from the eye to the centre of the sun's disc (the first vertex of each of its
/// triangles is the centre).
math::Vec3 sun_disc_direction(const game::Scene& scene, const game::SceneOptions& options) {
    const math::Vec3 centre = scene.vertices.at(sun_start(options)).position;
    return math::normalise(math::Vec3{centre[0] - options.camera.x, centre[1] - options.camera.y,
                                      centre[2] - options.camera.z});
}

TEST(TimeOfDay, TheSunsLightAndTheSunsDiscAreOneDirection) {
    const protekt::sim::Sim sim = battle();
    for (const TimeOfDay t : {TimeOfDay::Dawn, TimeOfDay::Morning, TimeOfDay::Noon,
                              TimeOfDay::Afternoon, TimeOfDay::Dusk}) {
        game::SceneOptions o = rig();
        o.day_time = game::preset_time(t);
        const game::Scene scene = game::build_scene(sim, o, {});
        ASSERT_TRUE(scene.light.has_value()) << game::time_of_day_name(t);
        const game::SceneLight light = light_of(scene);
        const math::Vec3 lit_from{light.sun_direction[0], light.sun_direction[1],
                                  light.sun_direction[2]};
        const math::Vec3 drawn = sun_disc_direction(scene, o);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            EXPECT_NEAR(drawn.at(axis), lit_from.at(axis), 1e-4F)
                << game::time_of_day_name(t) << " axis " << axis;
        }
    }
}

TEST(TimeOfDay, ASunBelowTheHorizonIsNotDrawn) {
    const protekt::sim::Sim sim = battle();
    game::SceneOptions o = rig();
    o.day_time = game::preset_time(TimeOfDay::Night);
    const game::Scene scene = game::build_scene(sim, o, {});
    const std::size_t first = sun_start(o);
    for (std::size_t i = first; i < first + game::kSunDiscVertexCount; i += 3) {
        EXPECT_EQ(scene.vertices.at(i).position, scene.vertices.at(i + 1).position)
            << "a set sun is a degenerate fan: it draws nothing, and the vertex count is the same";
        EXPECT_EQ(scene.vertices.at(i).position, scene.vertices.at(i + 2).position);
    }
}

TEST(TimeOfDay, ANoonSceneIsTheSceneThatHadNoTimeOfDay) {
    // The default option IS noon, and an explicit noon is the same bytes: there is no second path.
    const protekt::sim::Sim sim = battle();
    const game::SceneOptions plain = rig();
    game::SceneOptions noon = rig();
    noon.day_time = game::preset_time(TimeOfDay::Noon);
    const game::Scene a = game::build_scene(sim, plain, {});
    const game::Scene b = game::build_scene(sim, noon, {});
    ASSERT_EQ(a.vertices.size(), b.vertices.size());
    EXPECT_EQ(std::memcmp(a.vertices.data(), b.vertices.data(),
                          a.vertices.size() * sizeof(game::SceneVertex)),
              0);
    ASSERT_TRUE(a.light.has_value());
    const math::Vec3 legacy = math::normalise(game::kSunDirection);
    const std::array<float, 3> legacy_array{legacy[0], legacy[1], legacy[2]};
    EXPECT_EQ(light_of(a).sun_direction, legacy_array);
    EXPECT_EQ(light_of(a).ambient, game::kShadeFloor);
    const math::Vec3 fog = game::fog_colour(game::Climate::Temperate);
    const std::optional<std::array<float, 3>> fog_array{
        std::array<float, 3>{fog[0], fog[1], fog[2]}};
    EXPECT_EQ(a.fog_colour, fog_array);
}

TEST(TimeOfDay, DuskChangesTheSkyTheFogAndTheLightAndNothingTheSimCanSee) {
    const protekt::sim::Sim sim = battle();
    const game::SceneOptions noon = rig();
    game::SceneOptions dusk = rig();
    dusk.day_time = game::preset_time(TimeOfDay::Dusk);
    const game::Scene a = game::build_scene(sim, noon, {});
    const game::Scene b = game::build_scene(sim, dusk, {});
    EXPECT_NE(a.fog_colour, b.fog_colour);
    EXPECT_NE(light_of(a).sun_colour, light_of(b).sun_colour);
    EXPECT_NE(a.vertices.at(sky_start(noon)).colour, b.vertices.at(sky_start(dusk)).colour)
        << "the sky's own colours moved";
}

TEST(TimeOfDay, TheSimNeverReadsATimeOfDay) {
    namespace fs = std::filesystem;
    const fs::path root{PROTEKT_SOURCE_DIR};
    for (const char* dir :
         {"src/sim", "include/protekt/sim", "src/world", "include/protekt/world"}) {
        for (const auto& entry : fs::recursive_directory_iterator(root / dir)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            const std::string text = slurp(entry.path());
            EXPECT_EQ(text.find("time_of_day"), std::string::npos) << entry.path();
            EXPECT_EQ(text.find("day_look"), std::string::npos) << entry.path();
        }
    }
}

} // namespace

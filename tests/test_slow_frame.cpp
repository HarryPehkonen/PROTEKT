// THE SLOW FRAME LOG (G54): one line per slow frame, saying which part of it was slow and by how
// much. The policy (the threshold, the first frames, off) and the line are tested on records built
// by hand; the loop's wiring is tested by running the real game headless and reading its stderr.
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/game.hpp"
#include "protekt/app/slow_frame.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

using protekt::app::FrameRecord;
using protekt::app::SlowFrameLog;

FrameRecord record(std::uint32_t frame, double total_ms) {
    FrameRecord r;
    r.frame = frame;
    r.tick = frame + 1;
    r.total_ms = total_ms;
    return r;
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

TEST(SlowFrame, AFrameUnderTheThresholdPrintsNothingOnceTheFirstFramesAreOver) {
    const SlowFrameLog log(50, 20);
    std::ostringstream out;
    EXPECT_FALSE(log.note(record(20, 49.9), out));
    EXPECT_FALSE(log.note(record(500, 3.0), out));
    EXPECT_TRUE(out.str().empty());
}

TEST(SlowFrame, AFrameAtTheThresholdOrOverIsOneLine) {
    const SlowFrameLog log(50, 20);
    std::ostringstream out;
    EXPECT_TRUE(log.note(record(300, 50.0), out));
    EXPECT_TRUE(log.note(record(301, 83.2), out));
    const std::vector<std::string> lines = lines_of(out.str());
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_NE(lines[0].find("slow frame 300 tick 301 50.0 ms"), std::string::npos) << lines[0];
}

TEST(SlowFrame, TheFirstFramesAreAlwaysLoggedWhateverTheyCost) {
    const SlowFrameLog log(50, 20);
    std::ostringstream out;
    for (std::uint32_t frame = 0; frame < 25; ++frame) {
        (void)log.note(record(frame, 1.0), out);
    }
    const std::vector<std::string> lines = lines_of(out.str());
    ASSERT_EQ(lines.size(), 20U);
    EXPECT_NE(lines.front().find("first frame 0 "), std::string::npos) << lines.front();
    EXPECT_NE(lines.back().find("first frame 19 "), std::string::npos) << lines.back();
}

TEST(SlowFrame, ZeroIsOffAndLogsNothingNotEvenTheFirstFrames) {
    const SlowFrameLog log(0, 20);
    EXPECT_FALSE(log.enabled());
    std::ostringstream out;
    EXPECT_FALSE(log.note(record(0, 9000.0), out));
    EXPECT_TRUE(out.str().empty());
}

TEST(SlowFrame, TheLineCarriesTheTickTheTotalThePhasesAndWhatTheBakeDid) {
    FrameRecord r = record(7, 123.4);
    r.since_last_ms = 130.0;
    r.step_ms = 11.1;
    r.build.total_ms = 70.0;
    r.build.terrain_ms = 61.5;
    r.build.units_ms = 5.5;
    r.build.smooth_ms = 1.5;
    r.build.hud_ms = 0.7;
    r.build.fog_ms = 0.3;
    r.render.wait_ms = 33.3;
    r.render.acquire_ms = 2.2;
    r.render.show_ms = 4.4;
    r.present_ms = 40.0;
    r.tiles_built = 400;
    r.overlay_changes = 3;
    r.dump_ms = 9.9;
    const std::string line = SlowFrameLog(50, 20).format(r);
    for (const char* part : {"slow frame 7 tick 8 123.4 ms (dt 130.0)", "step 11.1", "build 70.0",
                             "terr 61.5", "unit 5.5", "smooth 1.5", "fog 0.3", "hud 0.7",
                             "wait 33.3", "rb 0.0 resize 0.0 blit 0.0 acq 2.2 show 4.4]",
                             "present 40.0", "bake 400 tiles 3 ovl", "dump 9.9"}) {
        EXPECT_NE(line.find(part), std::string::npos) << part << " in: " << line;
    }
    EXPECT_EQ(line.find('\n'), std::string::npos);
    EXPECT_LT(line.size(), 400U) << "a line he pastes by hand";
}

// --- the loop, headless -------------------------------------------------------------------------

struct Played {
    int code{};
    std::string out;
    std::string err;
};

Played play_game(std::vector<std::string_view> extra, const std::string& frames = "4") {
    const std::string map
        = (std::filesystem::path(PROTEKT_SOURCE_DIR) / "assets" / "maps" / "proving_ground.map")
              .string();
    std::vector<std::string_view> args{"--headless", "--no-sound", "--width",  "32",
                                       "--height",   "24",         "--frames", frames,
                                       "--mapfile",  map};
    args.insert(args.end(), extra.begin(), extra.end());
    std::ostringstream out;
    std::ostringstream err;
    Played run;
    run.code = protekt::app::run_game_cli(args, out, err);
    run.out = out.str();
    run.err = err.str();
    return run;
}

/// The slow log's OWN lines out of a run's stderr. Stderr is shared: the atlas loader says "no
/// usable assets/atlas.png" there whenever the working directory (ctest runs in build/) has no
/// assets, and that is not the log's to count.
std::vector<std::string> log_lines_of(const std::string& err) {
    std::vector<std::string> kept;
    for (std::string& line : lines_of(err)) {
        if (line.rfind("protekt-game: slow frame ", 0) == 0
            || line.rfind("protekt-game: first frame ", 0) == 0) {
            kept.push_back(std::move(line));
        }
    }
    return kept;
}

TEST(SlowFrame, ASlowFrameInTheRealLoopIsALineThatNamesTheBakeOfTheFirstFrame) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // 1 ms: every frame the renderer draws is slower than that, so every frame is "slow".
    const Played run = play_game({"--slow-frame-ms", "1"});
    ASSERT_EQ(run.code, 0) << run.err;
    const std::vector<std::string> lines = log_lines_of(run.err);
    ASSERT_EQ(lines.size(), 4U) << run.err;
    for (const std::string& line : lines) {
        EXPECT_NE(line.find("slow frame "), std::string::npos) << line;
    }
    // The first frame builds the ground; the next do not: the bake counter tells them apart.
    EXPECT_EQ(lines[0].find("bake 0 tiles"), std::string::npos) << lines[0];
    EXPECT_NE(lines[0].find("bake "), std::string::npos) << lines[0];
    EXPECT_NE(lines[1].find("bake 0 tiles 0 ovl"), std::string::npos) << lines[1];
}

TEST(SlowFrame, AHeadlessRunLogsItsFirstFramesWithNoFlagAndAskingForZeroIsOff) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    // G64: no display, no flag -- the log is the same instrument it is with a window. Only the
    // count is asserted (never the time): the first twenty frames always log.
    const Played plain = play_game({});
    ASSERT_EQ(plain.code, 0) << plain.err;
    EXPECT_GE(log_lines_of(plain.err).size(), 1U) << "headless printed no frame log: " << plain.err;
    EXPECT_EQ(log_lines_of(plain.err).size(), 4U) << plain.err;
    const Played off = play_game({"--slow-frame-ms", "0"});
    ASSERT_EQ(off.code, 0);
    EXPECT_TRUE(log_lines_of(off.err).empty()) << off.err;
}

TEST(SlowFrame, TheFirstTwentyFramesAreLoggedAndNoMoreWhenNothingIsSlow) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Played run = play_game({"--slow-frame-ms", "600000"}, "25");
    ASSERT_EQ(run.code, 0) << run.err;
    const std::vector<std::string> lines = log_lines_of(run.err);
    EXPECT_EQ(lines.size(), 20U) << run.err;
    for (const std::string& line : lines) {
        EXPECT_NE(line.find("first frame "), std::string::npos) << line;
    }
}

TEST(SlowFrame, TheDumpSaysWhatItCostSoItIsNotMistakenForTheStutter) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const std::filesystem::path dir
        = std::filesystem::temp_directory_path() / "protekt-g54-dump-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string dir_text = dir.string();
    const Played run
        = play_game({"--key", "3", "p", "--dump-dir", dir_text, "--slow-frame-ms", "1"});
    ASSERT_EQ(run.code, 0) << run.err;
    EXPECT_NE(run.out.find("the dump itself took "), std::string::npos) << run.out;
    EXPECT_NE(run.out.find(" ms ("), std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST(SlowFrame, ABadValueIsRefusedByName) {
    std::ostringstream out;
    std::ostringstream err;
    const std::vector<std::string_view> args{"--slow-frame-ms", "fast"};
    EXPECT_EQ(protekt::app::run_game_cli(args, out, err), 2);
    EXPECT_NE(err.str().find("--slow-frame-ms wants a number"), std::string::npos) << err.str();
}

} // namespace

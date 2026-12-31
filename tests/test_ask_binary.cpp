// G192: ASK THE BINARY. What a program will accept -- a device, a time of day, a mission, a layout,
// whether a mission can be watched -- is something it can be asked, with no window opened in front
// of anybody and no source read. Each answer is taken from the built binary, as a person at a shell
// (or the launcher) gets it.
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/game/time_of_day.hpp"
#ifdef PROTEKT_HAVE_VULKAN
#include "protekt/render/icd.hpp"
#endif

namespace {

namespace fs = std::filesystem;

struct Ran {
    int code{};
    std::string out{};
    std::string err{};
};

std::string slurp(const fs::path& path) {
    std::ifstream in(path);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

bool has(const std::string& text, std::string_view what) {
    return text.find(what) != std::string::npos;
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

/// Newlines and printable ASCII: no colour, no cursor movement, nothing a file or a pipe minds.
bool is_plain(const std::string& text) {
    return std::ranges::all_of(text, [](char c) { return c == '\n' || (c >= ' ' && c <= '~'); });
}

constexpr const char* kBothSides = "missions/easy/scenarios/1_start.toml";
constexpr const char* kOneSideTwoLayouts = "assets/scenarios/alien_layouts.toml";

class AskBinary : public ::testing::Test {
protected:
    void SetUp() override {
        static int counter = 0;
        root_ = fs::canonical(fs::temp_directory_path())
                / ("protekt-g192-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
        fs::create_directories(root_);
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }

    /// Runs a shell line in `directory`, for at most two minutes.
    [[nodiscard]] Ran shell(const std::string& line, const fs::path& directory) const {
        const std::string out = (root_ / ".stdout").string();
        const std::string err = (root_ / ".stderr").string();
        const std::string whole = "cd '" + directory.string() + "' && { " + line
                                  + "; } </dev/null >'" + out + "' 2>'" + err + "'";
        const int status
            = std::system(whole.c_str()); // NOLINT(cert-env33-c): the shell is the test
        return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, slurp(out), slurp(err)};
    }
    /// From an empty directory: what it answers comes from no mission file. SDL's offscreen driver
    /// makes a real swapchain and puts no window on anybody's desk.
    [[nodiscard]] Ran game(const std::string& words, const std::string& environment = "") const {
        fs::create_directories(root_ / "nowhere");
        return shell("env SDL_VIDEO_DRIVER=offscreen " + environment
                         + " timeout 120 '" PROTEKT_GAME "' " + words,
                     root_ / "nowhere");
    }
    [[nodiscard]] Ran map(const std::string& words) const {
        return shell("timeout 120 '" PROTEKT_MAP "' " + words, PROTEKT_SOURCE_DIR);
    }

    /// A mission under `root_` with no `mission.toml`: `plan` on the ground it was written for.
    void mission(const std::string& name, const fs::path& plan) const {
        const fs::path source{PROTEKT_SOURCE_DIR};
        fs::create_directories(root_ / name);
        fs::copy_file(
            source
                / (plan == kBothSides ? "missions/easy/map.map" : "assets/maps/proving_ground.map"),
            root_ / name / "map.map");
        fs::copy_file(source / plan, root_ / name / "active.toml");
    }
    void write(const fs::path& name, const std::string& text) const {
        fs::create_directories((root_ / name).parent_path());
        std::ofstream(root_ / name, std::ios::binary) << text;
    }

    fs::path root_;
};

// ================================ the times ================================

TEST_F(AskBinary, TheTimesListedAreExactlyTheOnesTheParserTakesInOrder) {
    const Ran listed = game("--list-times");
    ASSERT_EQ(listed.code, 0) << listed.err;
    EXPECT_EQ(listed.err, "");
    EXPECT_TRUE(is_plain(listed.out)) << listed.out;

    std::vector<std::string> wanted;
    for (std::size_t i = 0; i < protekt::game::kTimeOfDayCount; ++i) {
        const auto preset = static_cast<protekt::game::TimeOfDay>(i);
        wanted.push_back("--time-of-day " + std::string(protekt::game::time_of_day_name(preset)));
    }
    wanted.push_back("--day-length 1.." + std::to_string(protekt::game::kMaxDayLengthMinutes));
    EXPECT_EQ(lines_of(listed.out), wanted);

    // Every word is parsed before a listing is answered, so this drives the parser and opens
    // nothing.
    for (const std::string& line : lines_of(listed.out)) {
        if (line.starts_with("--time-of-day ")) {
            EXPECT_EQ(game(line + " --list-times").code, 0) << line;
        }
    }
    for (const char* words : {"--day-length 1", "--day-length 1440"}) {
        EXPECT_EQ(game(std::string(words) + " --list-times").code, 0) << words;
    }
    for (const char* words : {"--day-length 0", "--day-length 1441", "--time-of-day tea"}) {
        EXPECT_EQ(game(std::string(words) + " --list-times").code, 2) << words;
    }
    EXPECT_TRUE(has(game("--time-of-day tea").err,
                    "wants one of dawn, morning, noon, afternoon, dusk, night, got 'tea'"));
}

// ================================ one mission ================================

TEST_F(AskBinary, CheckSaysWhetherAMissionCanBeWatched) {
    mission("both", kBothSides);
    const Ran both = map("check '" + (root_ / "both").string() + "'");
    EXPECT_EQ(both.code, 0) << both.err;
    EXPECT_TRUE(has(both.out, "\nwatchable: yes\n")) << both.out;
    EXPECT_FALSE(has(both.out, "layouts:")) << "it has none, and says nothing of them";

    mission("one", kOneSideTwoLayouts);
    const Ran one = map("check '" + (root_ / "one").string() + "'");
    EXPECT_EQ(one.code, 0) << one.err;
    EXPECT_TRUE(has(one.out, "\nwatchable: no")) << one.out;
    EXPECT_TRUE(is_plain(both.out + one.out));
    // The game says the same of the same mission.
    const Ran refused
        = game("--headless --frames 1 --watch --scenario '" + (root_ / "one").string() + "'");
    EXPECT_EQ(refused.code, 2) << refused.err;
}

TEST_F(AskBinary, CheckNamesTheLayoutsTheGameTakes) {
    mission("one", kOneSideTwoLayouts);
    const std::string dir = "'" + (root_ / "one").string() + "'";
    const Ran check = map("check " + dir);
    ASSERT_EQ(check.code, 0) << check.err;
    std::vector<std::string> names;
    for (const std::string& line : lines_of(check.out)) {
        if (line.starts_with("layouts: ")) {
            std::istringstream words(line.substr(std::string_view("layouts: ").size()));
            for (std::string name; words >> name;) {
                if (name.starts_with("(")) {
                    break; // whose they are
                }
                name.erase(std::remove(name.begin(), name.end(), ','), name.end());
                names.push_back(name);
            }
        }
    }
    ASSERT_GE(names.size(), 2U) << check.out;
    // A layout that is not there is refused before any device is asked for, so what these are not
    // refused for is their name.
    for (const std::string& name : names) {
        std::string words = "--headless --frames 1 --width 32 --height 24 --scenario ";
        words.append(dir).append(" --layout ").append(name);
        const Ran played = game(words);
        EXPECT_NE(played.code, 2) << name << ": " << played.err;
        EXPECT_FALSE(has(played.err, "is no layout")) << played.err;
    }
}

// ================================ every mission ================================

TEST_F(AskBinary, MissionsListsWhatTheGameCanPlayOneLineEach) {
    const Ran ours = map("missions");
    ASSERT_EQ(ours.code, 0) << ours.err;
    EXPECT_EQ(ours.err, "");
    EXPECT_TRUE(is_plain(ours.out)) << ours.out;
    const std::vector<std::string> lines = lines_of(ours.out);
    const auto line_for = [&lines](const std::string& name) {
        const auto found = std::ranges::find_if(
            lines, [&](const std::string& line) { return line.starts_with(name + "  "); });
        return found == lines.end() ? std::string{} : *found;
    };
    EXPECT_EQ(line_for("contest"),
              "contest  Both sides build, attack, are beaten back, and come again.  watchable");
    EXPECT_TRUE(has(line_for("easy"), "The alien stands up a small economy beside its base"))
        << ours.out;
    EXPECT_EQ(map("missions missions").out, ours.out) << "missions is the default";
}

TEST_F(AskBinary, MissionsListsADirectoryWithNoMissionToml) {
    mission("bare", kOneSideTwoLayouts);
    mission("told", kBothSides);
    write("told/mission.toml", "[mission]\nabout = \"Say  \\\"when\\\".\"\n");
    write("notes.txt", "not a mission");
    fs::create_directories(root_ / "empty");
    // Only the ground: the game will not start it, so it is not listed, and it is said why.
    fs::create_directories(root_ / "ground");
    fs::copy_file(root_ / "bare/map.map", root_ / "ground/map.map");
    write("broken/mission.toml", "[mission]\nabout = \"x\"\n");

    const Ran r = map("missions '" + root_.string() + "/'");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(lines_of(r.out), (std::vector<std::string>{"bare  (no mission.toml)  not watchable",
                                                         "told  Say \"when\".  watchable"}));
    const std::vector<std::string> refused = lines_of(r.err);
    ASSERT_EQ(refused.size(), 2U) << r.err;
    for (std::size_t i = 0; i < refused.size(); ++i) {
        const std::string name = i == 0 ? "broken" : "ground";
        EXPECT_EQ(refused.at(i) + "\n", map("check '" + (root_ / name).string() + "'").err)
            << "the sentence check says";
    }
    const Ran played = game("--headless --frames 1 --width 32 --height 24 --scenario '"
                            + (root_ / "bare").string() + "'");
    EXPECT_NE(played.code, 2) << "the game plays what is listed: " << played.err;
}

TEST_F(AskBinary, MissionsSaysWhenThereAreNone) {
    const Ran none = map("missions '" + root_.string() + "'");
    EXPECT_EQ(none.code, 1);
    EXPECT_EQ(none.out, "");
    EXPECT_TRUE(has(none.err, root_.string())) << none.err;
    const Ran gone = map("missions '" + (root_ / "gone").string() + "'");
    EXPECT_EQ(gone.code, 2);
    EXPECT_TRUE(has(gone.err, "gone")) << gone.err;
}

// ================================ a device ================================

#if defined(PROTEKT_HAVE_VULKAN) && defined(PROTEKT_HAVE_WINDOW)

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

constexpr const char* kNoDrivers
    = "VK_ICD_FILENAMES=/nonexistent.json VK_DRIVER_FILES=/nonexistent.json";

TEST_F(AskBinary, GpuCheckOnTheDeviceTheMachinePicksSaysItCanPresent) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "skipped under ThreadSanitizer: lavapipe races inside itself";
    }
    const Ran list = game("--gpu list");
    if (list.code != 0) {
        GTEST_SKIP() << "no Vulkan device on this machine: " << list.err;
    }
    std::string picked;
    for (const std::string& line : lines_of(list.out)) {
        if (line.starts_with("* ") && has(line, "  [driver ")) {
            picked = line.substr(2, line.rfind("  [driver ") - 2);
        }
    }
    ASSERT_FALSE(picked.empty()) << list.out;
    for (const std::string& words : {std::string("--gpu check"), "--gpu check '" + picked + "'"}) {
        const Ran r = game(words);
        EXPECT_EQ(r.code, 0) << words << ": " << r.out << r.err;
        EXPECT_EQ(r.out, "OK: " + picked + " can present\n") << words;
        EXPECT_TRUE(is_plain(r.out + r.err)) << r.err;
    }
}

TEST_F(AskBinary, GpuCheckRefusesANameNobodyHasAndListsWhatThereIs) {
    const Ran list = game("--gpu list");
    if (list.code != 0) {
        GTEST_SKIP() << "no Vulkan device on this machine: " << list.err;
    }
    const Ran r = game("--gpu check no-such-gpu-9000");
    EXPECT_EQ(r.code, 2);
    EXPECT_EQ(r.out, "");
    EXPECT_TRUE(has(r.err, "'no-such-gpu-9000'")) << r.err;
    for (const std::string& line : lines_of(list.out)) {
        if (const std::size_t at = line.rfind("  [driver "); at != std::string::npos) {
            EXPECT_TRUE(has(r.err, "'" + line.substr(2, at - 2) + "'")) << r.err;
        }
    }
}

TEST_F(AskBinary, GpuCheckWithNoVulkanSaysSo) {
    for (const char* words : {"--gpu check", "--gpu check llvmpipe"}) {
        const Ran r = game(words, kNoDrivers);
        EXPECT_EQ(r.code, 4) << words;
        EXPECT_TRUE(has(r.err, "no Vulkan device")) << r.err;
        EXPECT_FALSE(has(r.out, "OK")) << r.out;
    }
}

TEST_F(AskBinary, GpuCheckWithNoDisplayBlamesTheDisplayAndNotTheDevice) {
    if (game("--gpu list").code != 0) {
        GTEST_SKIP() << "no Vulkan device on this machine";
    }
    const Ran r = game("--gpu check", "SDL_VIDEO_DRIVER=nosuch");
    EXPECT_EQ(r.code, 4);
    EXPECT_TRUE(r.out.starts_with("FAILED: ")) << r.out;
    EXPECT_TRUE(has(r.out, "SDL_Init failed")) << r.out;
    EXPECT_FALSE(has(r.out, "x11")) << "no other device or client would help: " << r.out;
}

TEST_F(AskBinary, GpuListPointsAtTheCheck) {
    const std::vector<protekt::render::IcdDevice> devices{
        {"/icd/nvidia_icd.json", "NVIDIA GeForce GTX 1060", "NVIDIA", true, true, ""}};
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(protekt::render::report_gpus("protekt-game", "", devices, false, "", out, err), 0);
    EXPECT_TRUE(has(out.str(), "\npresentation: try --gpu check")) << out.str();
    EXPECT_TRUE(has(out.str(), "      --gpu \"NVIDIA GeForce GTX 1060\"\n")) << "as it was";
    EXPECT_TRUE(is_plain(out.str()));
}

/// The laptop this was written for: a sound device, and a swapchain the session refused.
TEST(GpuCheck, APresentationFailureSaysTheDriversWordsAndOneThingToTry) {
    protekt::render::PresentCheck check;
    check.device = "NVIDIA GeForce GTX 1060";
    check.display = true;
    check.video_driver = "wayland";
    check.why = "vkCreateSwapchainKHR failed: VK_ERROR_INITIALIZATION_FAILED (-3)";
    std::ostringstream out;
    EXPECT_EQ(protekt::render::report_check(check, true, out), 4);
    const std::vector<std::string> lines = lines_of(out.str());
    ASSERT_EQ(lines.size(), 2U) << out.str();
    EXPECT_EQ(lines.at(0), "FAILED: NVIDIA GeForce GTX 1060: vkCreateSwapchainKHR failed: "
                           "VK_ERROR_INITIALIZATION_FAILED (-3)");
    EXPECT_TRUE(has(lines.at(1), "SDL_VIDEO_DRIVER=x11")) << lines.at(1);
    EXPECT_TRUE(has(lines.at(1), "--gpu")) << lines.at(1);

    // Already an X11 client: that is not the thing to try.
    check.video_driver = "x11";
    std::ostringstream x11;
    EXPECT_EQ(protekt::render::report_check(check, true, x11), 4);
    EXPECT_FALSE(has(x11.str(), "SDL_VIDEO_DRIVER")) << x11.str();
    EXPECT_TRUE(has(x11.str(), "another --gpu")) << x11.str();

    // No window opened at all: there is no display, and no client or device would help.
    check.display = false;
    std::ostringstream dark;
    EXPECT_EQ(protekt::render::report_check(check, true, dark), 4);
    EXPECT_EQ(lines_of(dark.str()).size(), 1U) << dark.str();
    check.display = true;

    // It cannot draw without a window either: not a presentation failure, and no such advice.
    std::ostringstream broken;
    EXPECT_EQ(protekt::render::report_check(check, false, broken), 4);
    EXPECT_EQ(lines_of(broken.str()).size(), 1U) << broken.str();
}

#endif

} // namespace

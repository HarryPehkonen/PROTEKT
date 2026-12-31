// G191: `protekt-launcher` composes a protekt-game command line and keeps no state of its own.
//
// Everything here runs the built binary in its text modes, because the contract is the LINE: the
// one it prints is the one it runs, and the one he could have typed. What it learns of missions and
// devices it learns by running the two binaries BESIDE it, so a rig that puts other programs there
// stands for any machine: an NVIDIA laptop, a broken driver, no Vulkan at all.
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

/// The lines of `text` that hold `what`.
std::vector<std::string> lines_with(const std::string& text, std::string_view what) {
    std::vector<std::string> found;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (has(line, what)) {
            found.push_back(line);
        }
    }
    return found;
}

class Launcher : public ::testing::Test {
protected:
    void SetUp() override {
        static int counter = 0;
        // canonical: the launcher names the game by the path it is really at.
        root_ = fs::canonical(fs::temp_directory_path())
                / ("protekt-g191-" + std::to_string(::getpid()) + "-" + std::to_string(++counter));
        fs::create_directories(root_);
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }

    /// Runs a shell line in `directory`, for at most 60 s.
    [[nodiscard]] Ran shell(const std::string& line, const fs::path& directory) const {
        const std::string out = (root_ / "stdout").string();
        const std::string err = (root_ / "stderr").string();
        const std::string whole = "cd '" + directory.string() + "' && { " + line
                                  + "; } </dev/null >'" + out + "' 2>'" + err + "'";
        const int status
            = std::system(whole.c_str()); // NOLINT(cert-env33-c): the shell is the test
        return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, slurp(out), slurp(err)};
    }

    /// The built launcher from the repo root. No video driver has that name, so a text mode that
    /// opened a window would fail here.
    [[nodiscard]] Ran launcher(const std::string& words,
                               const std::string& environment = "") const {
        return shell("env SDL_VIDEO_DRIVER=nosuch " + environment
                         + " timeout 60 '" PROTEKT_LAUNCHER "' " + words,
                     PROTEKT_SOURCE_DIR);
    }

    /// A machine of our own: a copy of the launcher in `root_`, beside whatever a test puts there.
    [[nodiscard]] Ran rig(const std::string& words, const std::string& environment = "") const {
        fs::copy_file(PROTEKT_LAUNCHER, root_ / "protekt-launcher",
                      fs::copy_options::skip_existing);
        return shell("env -u WAYLAND_DISPLAY -u XDG_SESSION_TYPE SDL_VIDEO_DRIVER=nosuch "
                         + environment + " timeout 60 ./protekt-launcher " + words,
                     root_);
    }

    void write(const fs::path& name, const std::string& text) const {
        fs::create_directories((root_ / name).parent_path());
        std::ofstream(root_ / name, std::ios::binary) << text;
    }

    /// A program beside the launcher, as a shell script.
    void program(const std::string& name, const std::string& body) const {
        write(name, "#!/bin/sh\n" + body);
        fs::permissions(root_ / name, fs::perms::owner_all);
    }

    /// How the line names the game when the launcher runs in the repo root.
    [[nodiscard]] static std::string game() {
        const fs::path real = fs::canonical(PROTEKT_GAME);
        const fs::path near = real.lexically_relative(fs::canonical(PROTEKT_SOURCE_DIR));
        return *near.begin() == ".." ? real.string() : near.string();
    }

    fs::path root_;
};

/// `protekt-game --gpu list` as a laptop with two NVIDIA drivers prints it (render::report_gpus).
constexpr std::string_view kLaptop
    = "cat <<'END'\n"
      "The Vulkan devices this machine's loader knows. The indented --gpu line under each is the "
      "argument that picks it: paste it after protekt-game.\n"
      "  NVIDIA GeForce GTX 1060 (NVK GP106)  [driver NVK, discrete, nouveau_icd.json]\n"
      "      --gpu \"NVIDIA GeForce GTX 1060 (NVK GP106)\"\n"
      "      VK_ICD_FILENAMES=/icd/nouveau_icd.json protekt-game --gpu \"NVIDIA GeForce GTX 1060 "
      "(NVK GP106)\"\n"
      "* NVIDIA GeForce GTX 1060  [driver NVIDIA, discrete, nvidia_icd.json]\n"
      "      (--gpu alone picks an earlier device whose name matches too; use this:)\n"
      "      VK_ICD_FILENAMES=/icd/nvidia_icd.json protekt-game --gpu \"NVIDIA GeForce GTX "
      "1060\"\n"
      "  UNREADABLE  [broken_icd.json: the driver died]\n"
      "* = the device a run with no --gpu picks; whether it can PRESENT is unknown until a window "
      "opens, and none was made here\n"
      "END\n";

TEST_F(Launcher, PrintIsTheWholeCommandLineInOrder) {
    const Ran r = launcher("--print --scenario missions/contest --watch"
                           " --gpu 'llvmpipe (LLVM 19.1.7, 256 bits)'");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(r.out, game()
                         + " --scenario missions/contest --watch"
                           " --gpu \"llvmpipe (LLVM 19.1.7, 256 bits)\"\n");
    EXPECT_EQ(r.err, "");
}

TEST_F(Launcher, PrintPutsEveryOptionInOneOrderWhateverOrderItWasGivenIn) {
    const Ran r = launcher("--fullscreen --day-length 30 --time-of-day dusk --gpu intel --no-fog"
                           " --alien --scenario missions/easy/ --print");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(r.out, game()
                         + " --scenario missions/easy --alien --no-fog --gpu intel"
                           " --time-of-day dusk --day-length 30 --fullscreen\n");
    EXPECT_EQ(launcher("--print").out, game() + "\n") << "nothing chosen, nothing added";
}

TEST_F(Launcher, X11IsInTheEnvironmentAndNotInTheArguments) {
    const Ran r = launcher("--print --scenario missions/contest --x11");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(r.out, "SDL_VIDEO_DRIVER=x11 " + game() + " --scenario missions/contest\n");
}

/// The line is one he could have typed: a shell gives the program exactly the words chosen, and the
/// real game takes them.
TEST_F(Launcher, ThePrintedLineWorksWhenItIsPasted) {
    program("protekt-game", "echo \"env=$SDL_VIDEO_DRIVER\"; printf '%s\\n' \"$@\"");
    write("missions/it's $HOME/mission.toml", "[mission]\nabout = \"x\"\n");
    const Ran printed = rig("--print --x11 --scenario \"missions/it's \\$HOME\""
                            " --gpu 'A \"quoted\" `card` $1 \\ 9'");
    ASSERT_EQ(printed.code, 0) << printed.err;
    std::string line = printed.out;
    line.pop_back(); // the newline
    const Ran pasted = shell(line, root_);
    EXPECT_EQ(pasted.out, "env=x11\n--scenario\nmissions/it's $HOME\n--gpu\n"
                          "A \"quoted\" `card` $1 \\ 9\n")
        << line;

    std::string real = launcher("--print --scenario missions/contest --watch --no-fog"
                                " --time-of-day night --day-length 1440")
                           .out;
    ASSERT_FALSE(real.empty());
    real.pop_back();
    const Ran played = shell(real + " --headless --no-sound --frames 1 --width 32 --height 24",
                             PROTEKT_SOURCE_DIR);
    EXPECT_NE(played.code, 2) << "the game refused the launcher's own line: " << real << '\n'
                              << played.err;
    EXPECT_NE(played.code, 127) << real << '\n' << played.err;
}

TEST_F(Launcher, AnUnknownMissionIsRefusedByName) {
    const Ran r = launcher("--print --scenario missions/atlantis");
    EXPECT_EQ(r.code, 2);
    EXPECT_EQ(r.out, "");
    EXPECT_TRUE(has(r.err, "missions/atlantis")) << r.err;
    EXPECT_TRUE(has(r.err, "missions/contest")) << "and says which there are: " << r.err;
}

TEST_F(Launcher, ASelectionTheGameWouldRefuseIsRefusedHere) {
    for (const char* words :
         {"--watch --alien --scenario missions/contest", "--fog --no-fog", "--time-of-day tea",
          "--day-length 0", "--day-length 1441", "--day-length x", "--watch", "--gpu", "--gpu list",
          "--gpu check", "--gpu ''"}) {
        const Ran r = launcher(std::string("--print ") + words);
        EXPECT_EQ(r.code, 2) << words;
        EXPECT_EQ(r.out, "") << words;
        EXPECT_FALSE(r.err.empty()) << words;
    }
    const Ran r = launcher("--watch --scenario missions/contest");
    EXPECT_EQ(r.code, 2) << "in the window the choices are made in the window";
    EXPECT_TRUE(has(r.err, "--print")) << r.err;
}

/// What the launcher offers is what the game lists, whatever that is: it has no copy of its own.
TEST_F(Launcher, TheLightItTakesIsTheOneTheGameLists) {
    const Ran listed = shell("'" PROTEKT_GAME "' --list-times", root_);
    ASSERT_EQ(listed.code, 0) << listed.err;
    const std::vector<std::string> names = lines_with(listed.out, "--time-of-day ");
    ASSERT_FALSE(names.empty()) << listed.out;
    const std::string source = slurp(fs::path(PROTEKT_SOURCE_DIR) / "src/launcher/main.cpp");
    for (const std::string& words : names) {
        const Ran r = launcher("--print " + words);
        EXPECT_EQ(r.code, 0) << words << ": " << r.err;
        EXPECT_EQ(r.out, game() + " " + words + "\n");
        EXPECT_FALSE(has(source, words.substr(std::string_view("--time-of-day ").size())))
            << "a copy of " << words;
    }

    program("protekt-game", "[ \"$1\" = --list-times ] || exit 9\n"
                            "echo '--time-of-day teatime'; echo '--day-length 3..7'");
    for (const char* words : {"--time-of-day teatime", "--day-length 3", "--day-length 7"}) {
        const Ran r = rig(std::string("--print ") + words);
        EXPECT_EQ(r.code, 0) << words << ": " << r.err;
        EXPECT_EQ(r.err, "");
        EXPECT_EQ(r.out, std::string("./protekt-game ") + words + "\n");
    }
    for (const char* words : {"--time-of-day noon", "--day-length 2", "--day-length 8"}) {
        const Ran r = rig(std::string("--print ") + words);
        EXPECT_EQ(r.code, 2) << words;
        EXPECT_EQ(r.out, "") << words;
    }
    EXPECT_TRUE(has(rig("--print --time-of-day noon").err, "teatime"));

    // With no game to ask, the line is still made, and it says that nobody checked it.
    fs::remove(root_ / "protekt-game");
    const Ran alone = rig("--print --time-of-day dusk");
    EXPECT_EQ(alone.code, 0) << alone.err;
    EXPECT_EQ(alone.out, "./protekt-game --time-of-day dusk\n");
    EXPECT_TRUE(has(alone.err, "not checked")) << alone.err;
}

TEST_F(Launcher, ListMissionsFindsTheMissionsAndOpensNoWindow) {
    const Ran r = launcher("--list-missions");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(r.err, "");
    for (const char* name : {"missions/easy", "missions/contest", "missions/gap"}) {
        if (!fs::exists(fs::path(PROTEKT_SOURCE_DIR) / name / "mission.toml")) {
            continue;
        }
        const std::vector<std::string> found = lines_with(r.out, name);
        ASSERT_EQ(found.size(), 1U) << name << " in:\n" << r.out;
        EXPECT_TRUE(has(found.front(), "checks clean")) << found.front();
    }
    EXPECT_TRUE(has(r.out, "Both sides build, attack, are beaten back, and come again.")) << r.out;
}

TEST_F(Launcher, AMissionThatDoesNotCheckIsRefusedWithItsFirstComplaint) {
    fs::create_symlink(fs::canonical(PROTEKT_MAP), root_ / "protekt-map");
    // A block of prose may hold a line that looks like the key; the key is the one outside it.
    write("missions/bare/mission.toml",
          "[director]\nbrief = \"\"\"\n[mission]\nabout = \"not this\"\n\"\"\"\n"
          "[mission] # the one\nabout = \"No \\\"ground\\\" at all.\" # a comment\n"
          "lesson = \"Bring a map.\"\n");
    write("missions/notes.txt", "not a mission");
    fs::create_directories(root_ / "missions/empty");
    const Ran r = rig("--list-missions");
    EXPECT_EQ(r.code, 0) << r.err;
    const std::vector<std::string> found = lines_with(r.out, "missions/bare");
    ASSERT_FALSE(found.empty()) << r.out;
    EXPECT_TRUE(has(found.front(), "REFUSED")) << r.out;
    const Ran check = shell("./protekt-map check missions/bare", root_);
    ASSERT_NE(check.code, 0);
    const std::string complaint = check.err.substr(0, check.err.find('\n'));
    ASSERT_FALSE(complaint.empty());
    EXPECT_TRUE(has(r.out, complaint)) << r.out << "\nwanted: " << complaint;
    EXPECT_TRUE(has(r.out, "No \"ground\" at all.")) << r.out;
    EXPECT_TRUE(has(r.out, "Bring a map.")) << r.out;
    EXPECT_FALSE(has(r.out, "not this")) << r.out;
    EXPECT_FALSE(has(r.out, "missions/empty")) << r.out;

    fs::remove(root_ / "protekt-map");
    const Ran unasked = rig("--list-missions");
    EXPECT_FALSE(has(unasked.out, "checks clean")) << "nothing was checked, so nothing is clean";
    EXPECT_EQ(unasked.code, 1);
    EXPECT_TRUE(has(unasked.err, "protekt-map")) << "it says who was not there: " << unasked.err;
}

/// G192: the missions are the ones `protekt-map missions` lists, so one with no `mission.toml`,
/// which the game plays, is there too, and whether each can be watched.
TEST_F(Launcher, TheMissionsAreTheOnesTheMapToolLists) {
    fs::create_directories(root_ / "missions");
    program("protekt-map", "[ \"$1\" = missions ] || exit 9\n"
                           "echo 'bare one  (no mission.toml)  not watchable'\n"
                           "echo 'duel  Two sides.  watchable'\n"
                           "echo 'protekt-map: missions/cut: the mission has no ground: x' >&2");
    const Ran r = rig("--list-missions");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(r.out, "missions/bare one  [checks clean, not watchable]\n"
                     "    (no mission.toml)\n"
                     "missions/cut  [REFUSED]\n"
                     "    protekt-map: missions/cut: the mission has no ground: x\n"
                     "missions/duel  [checks clean, watchable]\n"
                     "    Two sides.\n");
    const Ran printed = rig("--print --scenario 'missions/bare one'");
    EXPECT_EQ(printed.out, "./protekt-game --scenario \"missions/bare one\"\n") << printed.err;
    EXPECT_EQ(rig("--print --scenario missions/none").code, 2);

    program("protekt-map", "echo \"protekt-map: unknown option 'missions'\" >&2; exit 2");
    const Ran older = rig("--list-missions");
    EXPECT_EQ(older.code, 1);
    EXPECT_TRUE(has(older.err, "unknown option 'missions'"))
        << "a tool that failed is not a folder with nothing in it: " << older.err;
}

TEST_F(Launcher, MissionsBesideTheExecutableAreFoundFromElsewhere) {
    write("missions/near/mission.toml", "[mission]\nabout = \"x\"\n");
    program("protekt-map", "echo 'near  x  watchable'");
    fs::create_directories(root_ / "elsewhere");
    (void)rig("--list-missions"); // puts the copy there
    const Ran r = shell("../protekt-launcher --list-missions", root_ / "elsewhere");
    EXPECT_TRUE(has(r.out, (root_ / "missions/near").string())) << r.out << r.err;
    fs::remove_all(root_ / "missions");
    const Ran none = rig("--list-missions");
    EXPECT_NE(none.code, 0);
    EXPECT_TRUE(has(none.err, "missions")) << "it says where it looked: " << none.err;
}

TEST_F(Launcher, ListGpusReportsTheDevicesTheGameLists) {
    const Ran theirs = shell("'" PROTEKT_GAME "' --gpu list", PROTEKT_SOURCE_DIR);
    const Ran ours = launcher("--list-gpus");
    EXPECT_EQ(ours.code, theirs.code) << ours.err;
    std::vector<std::string> wanted;
    for (const std::string& line : lines_with(theirs.out, "  [driver ")) {
        wanted.push_back(line.substr(0, line.rfind("  [driver ")));
    }
    std::vector<std::string> got;
    for (const std::string& line : lines_with(ours.out, "  [")) {
        got.push_back(line.substr(0, line.rfind("  [")));
    }
    EXPECT_EQ(got, wanted) << ours.out;
    if (theirs.code == 0) {
        EXPECT_FALSE(wanted.empty());
        EXPECT_NE(ours.out, theirs.out) << "parsed, not copied";
    }
}

TEST_F(Launcher, ListGpusReadsALaptopWithTwoDriversForOneCard) {
    program("protekt-game", std::string(kLaptop));
    const Ran r = rig("--list-gpus");
    EXPECT_EQ(r.code, 0) << r.err;
    const std::vector<std::string> starred = lines_with(r.out, "* NVIDIA");
    ASSERT_EQ(starred.size(), 1U) << r.out;
    EXPECT_FALSE(has(starred.front(), "NVK")) << r.out;
    EXPECT_TRUE(has(r.out, "    VK_ICD_FILENAMES=/icd/nvidia_icd.json ./protekt-game"
                           " --gpu \"NVIDIA GeForce GTX 1060\"\n"))
        << "the hidden card needs its driver pinned: " << r.out;
    EXPECT_TRUE(has(r.out, "    ./protekt-game --gpu \"NVIDIA GeForce GTX 1060 (NVK GP106)\"\n"))
        << r.out;
    EXPECT_TRUE(has(r.out, "the driver died")) << r.out;
    EXPECT_FALSE(has(r.out, "Wayland")) << "this session is not one: " << r.out;
    for (const char* session : {"XDG_SESSION_TYPE=wayland", "WAYLAND_DISPLAY=wayland-0"}) {
        const Ran wayland = rig("--list-gpus", session);
        EXPECT_TRUE(has(wayland.out, "Wayland")) << wayland.out;
        EXPECT_TRUE(has(wayland.out, "--x11")) << wayland.out;
    }
}

TEST_F(Launcher, AGameThatCannotListItsDevicesIsQuoted) {
    program("protekt-game", "echo 'protekt-game: no Vulkan device: nothing' >&2; exit 4");
    const Ran r = rig("--list-gpus");
    EXPECT_EQ(r.code, 4);
    EXPECT_TRUE(has(r.err, "no Vulkan device: nothing")) << r.err;
    fs::remove(root_ / "protekt-game");
    const Ran gone = rig("--list-gpus");
    EXPECT_NE(gone.code, 0);
    EXPECT_TRUE(has(gone.err, "protekt-game")) << gone.err;
}

/// It composes a line; it does not ask anything. So it works where Vulkan does not, where there is
/// no game beside it, and it cannot load a Vulkan library because it is linked to none.
TEST_F(Launcher, PrintNeedsNoVulkanAndNoGame) {
    write("missions/m/mission.toml", "[mission]\n");
    const Ran r = rig("--print --scenario missions/m --gpu intel",
                      "VK_ICD_FILENAMES=/nonexistent VK_DRIVER_FILES=/nonexistent");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(r.out, "./protekt-game --scenario missions/m --gpu intel\n");
    const Ran linked = shell("ldd '" PROTEKT_LAUNCHER "'", root_);
    EXPECT_TRUE(has(linked.out, "SDL3")) << linked.out << linked.err;
    EXPECT_FALSE(has(linked.out, "vulkan")) << linked.out;
    for (const std::string& line :
         lines_with(slurp(fs::path(PROTEKT_SOURCE_DIR) / "src/launcher/main.cpp"), "#include")) {
        EXPECT_FALSE(has(line, "protekt/render") || has(line, "protekt/game")
                     || has(line, "vulkan"))
            << line;
    }
}

TEST_F(Launcher, TheTextModesPrintPlainText) {
    std::string text;
    for (const char* words : {"--print --scenario missions/contest --x11", "--list-missions",
                              "--list-gpus", "--help"}) {
        const Ran r = launcher(words);
        EXPECT_FALSE(r.out.empty()) << words;
        text += r.out + r.err;
    }
    EXPECT_TRUE(std::all_of(text.begin(), text.end(), [](char c) {
        return c == '\n' || (c >= ' ' && c <= '~');
    })) << text;
}

/// The window itself, over SDL's offscreen driver and its software renderer: it comes up, draws
/// until it is told to stop (SIGTERM is SDL's quit), and leaves nothing on the disk.
TEST_F(Launcher, TheWindowComesUpAndQuitsCleanly) {
    program("protekt-game", std::string(kLaptop));
    program("protekt-map", "echo no >&2; exit 2");
    write("missions/m/mission.toml", "[mission]\nabout = \"x\"\n");
    fs::create_directories(root_ / "home");
    const Ran r = rig("", "HOME=" + (root_ / "home").string()
                              + " XDG_CONFIG_HOME= XDG_CACHE_HOME= XDG_DATA_HOME="
                                " XDG_SESSION_TYPE=wayland SDL_VIDEO_DRIVER=offscreen"
                                " SDL_RENDER_DRIVER=software timeout --preserve-status 2");
    EXPECT_EQ(r.code, 0) << r.err;
    EXPECT_EQ(r.out, "") << "nothing was launched, so no command was announced";
    EXPECT_TRUE(fs::is_empty(root_ / "home")) << "it keeps no state";
    const Ran none = rig("");
    EXPECT_EQ(none.code, 4) << "no such video driver";
    EXPECT_TRUE(has(none.err, "--print"))
        << "the text modes still work, and it says so: " << none.err;
}

} // namespace

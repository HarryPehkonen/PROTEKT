// G72: `--gpu NAME` chooses the DRIVER before the Vulkan instance exists, then the device.
//
// What this file can and cannot prove: the ordering (a name nobody has is refused by the driver
// stage, which runs before the instance and so before any surface), the listing, the rules that
// pick a device, and that the user's VK_ICD_FILENAMES wins. It CANNOT prove the Nouveau/NVK surface
// failure on the laptop: that needs the laptop.
#include <gtest/gtest.h>

#include <array>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include "protekt/app/game.hpp"
#include "protekt/app/render.hpp"
#include "protekt/render/icd.hpp"
#include "protekt/render/renderer.hpp"

namespace {

using protekt::render::IcdDevice;

struct GameRun {
    int code{};
    std::string out;
    std::string err;
};

GameRun run_game(const std::vector<std::string>& args) {
    std::vector<std::string_view> views(args.begin(), args.end());
    std::ostringstream out;
    std::ostringstream err;
    const int code = protekt::app::run_game_cli(views, out, err);
    return GameRun{code, out.str(), err.str()};
}

bool have_vulkan() {
    std::string error;
    return !protekt::render::devices(error).empty();
}

} // namespace

TEST(GpuIcd, ListEnumeratesADeviceAndMarksTheChosenOne) {
    if (!have_vulkan()) {
        GTEST_SKIP() << "no Vulkan device on this machine";
    }
    const GameRun r = run_game({"--gpu", "list"});
    EXPECT_EQ(r.code, 0) << r.err;
    std::size_t marked = 0;
    std::size_t devices = 0;
    std::istringstream in(r.out);
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("* ", 0) == 0 && line.find("[driver") != std::string::npos) {
            ++marked;
        }
        if (line.find("[driver") != std::string::npos) {
            ++devices;
        }
    }
    EXPECT_GE(devices, 1U) << r.out;
    // Without a window nothing claims to have presented.
    EXPECT_NE(r.out.find("none was made"), std::string::npos) << r.out;
    EXPECT_EQ(marked, 1U) << "exactly one device is marked chosen:\n" << r.out;
}

TEST(GpuIcd, AnAbsentDeviceIsAnErrorThatListsWhatThereIs) {
    if (!have_vulkan()) {
        GTEST_SKIP() << "no Vulkan device on this machine";
    }
    const GameRun r = run_game({"--headless", "--frames", "1", "--gpu", "no-such-gpu-9000"});
    EXPECT_EQ(r.code, 4) << "never a fallback to whatever is there";
    // The DRIVER stage's sentence: it runs before the instance, so it is the one that speaks. The
    // later device stage says "no Vulkan device matches"; seeing that here would mean the name was
    // read after the instance, which is the bug.
    EXPECT_NE(r.err.find("no Vulkan driver exposes a device matching 'no-such-gpu-9000'"),
              std::string::npos)
        << r.err;
    EXPECT_NE(r.err.find("available: "), std::string::npos) << r.err;
    EXPECT_EQ(r.err.find("no Vulkan device matches"), std::string::npos) << r.err;
}

TEST(GpuIcd, TheUsersIcdEnvironmentWinsAndIsLeftAlone) {
    ASSERT_EQ(setenv("VK_ICD_FILENAMES", "/nonexistent/icd.json", 1), 0);
    std::string error;
    // A name nobody has: with the environment choosing the drivers, the driver stage steps aside
    // (the device stage will refuse the name later), and must not touch the variable.
    EXPECT_TRUE(protekt::render::select_icd("no-such-gpu-9000", {}, error)) << error;
    EXPECT_STREQ(std::getenv("VK_ICD_FILENAMES"), "/nonexistent/icd.json");
    unsetenv("VK_ICD_FILENAMES");
}

TEST(GpuIcd, NoNameChangesNothing) {
    unsetenv("VK_ICD_FILENAMES");
    unsetenv("VK_DRIVER_FILES");
    std::string error;
    EXPECT_TRUE(protekt::render::select_icd("", {}, error));
    EXPECT_EQ(std::getenv("VK_ICD_FILENAMES"), nullptr);
    EXPECT_EQ(std::getenv("VK_DRIVER_FILES"), nullptr);
}

TEST(GpuIcd, AProbeLeavesTheEnvironmentAsItFoundIt) {
    unsetenv("VK_ICD_FILENAMES");
    unsetenv("VK_DRIVER_FILES");
    std::string why;
    (void)protekt::render::probe_icd("/nonexistent/icd.json", {}, why);
    EXPECT_FALSE(why.empty()) << "a driver that is not there says so";
    EXPECT_EQ(std::getenv("VK_ICD_FILENAMES"), nullptr);
    EXPECT_EQ(std::getenv("VK_DRIVER_FILES"), nullptr);
}

TEST(GpuIcd, ADriverIsChosenByWhatItReportsNotByItsFileName) {
    // The laptop: the hasvk driver (a file name that looks like Intel) exposes nothing the window
    // can use; the Intel driver reports the UHD 630; NVK reports the GTX 1060. Matching is over
    // reported devices, so "intel" lands on the driver that really has one.
    const std::vector<IcdDevice> reported{
        {"/usr/share/vulkan/icd.d/nouveau_icd.x86_64.json", "NVIDIA GeForce GTX 1060", "NVK", true,
         true, ""},
        {"/usr/share/vulkan/icd.d/intel_icd.x86_64.json", "Intel(R) UHD Graphics 630",
         "Intel open-source Mesa driver", false, true, ""},
        {"/usr/share/vulkan/icd.d/lvp_icd.x86_64.json", "llvmpipe (LLVM 19)", "llvmpipe", false,
         true, ""},
    };
    const int intel = protekt::render::match_device(reported, "INTEL");
    ASSERT_GE(intel, 0);
    EXPECT_NE(reported.at(static_cast<std::size_t>(intel)).icd.find("intel_icd"),
              std::string::npos);
    EXPECT_EQ(reported.at(static_cast<std::size_t>(intel)).icd.find("hasvk"), std::string::npos);
    EXPECT_EQ(protekt::render::match_device(reported, "radeon"), -1);
    // Default: discrete first.
    EXPECT_EQ(reported.at(static_cast<std::size_t>(protekt::render::default_device(reported))).name,
              "NVIDIA GeForce GTX 1060");
}

TEST(GpuIcd, ManifestsAreFoundInTheLoadersOrderWhateverTheArchitectureSuffix) {
    namespace fs = std::filesystem;
    const fs::path root = fs::path(::testing::TempDir()) / "g72_icd";
    fs::remove_all(root);
    fs::create_directories(root / "cfg/vulkan/icd.d");
    fs::create_directories(root / "share/vulkan/icd.d");
    for (const char* f :
         {"cfg/vulkan/icd.d/mine.json", "share/vulkan/icd.d/intel_icd.x86_64.json",
          "share/vulkan/icd.d/intel_hasvk_icd.x86_64.json", "share/vulkan/icd.d/readme.txt"}) {
        std::ofstream(root / f) << "{}";
    }
    const auto files = protekt::render::icd_manifests((root / "cfg").string(), "/nonexistent",
                                                      (root / "share").string(), "/nonexistent");
    ASSERT_EQ(files.size(), 3U);
    EXPECT_NE(files[0].find("mine.json"), std::string::npos) << "the user's own directory first";
    EXPECT_NE(files[1].find("intel_hasvk_icd"), std::string::npos);
    EXPECT_NE(files[2].find("intel_icd.x86_64"), std::string::npos);
}

// G96: a vendor driver that segfaults inside the loader must become a message, not our crash.
TEST(GpuIcd, ADriverThatCrashesIsReportedNotSuffered) {
    std::string output;
    const std::string failure = protekt::render::run_isolated(
        []() -> std::string {
            std::raise(SIGSEGV);
            return "unreached";
        },
        output);
    // Under tsan the SAME segfault is caught by the sanitiser and surfaces as tsan's own exit
    // status (66) rather than SIGSEGV, so what this asserts is that a crash was REPORTED at all --
    // the signal number is an artefact of the instrument, not of the behaviour under test.  The
    // old form pinned "11" and failed only under tsan, which is the clock-in-a-test mistake again.
    EXPECT_FALSE(failure.empty()) << "a crashing driver must be reported, not suffered";
    EXPECT_TRUE(failure.find("crashed") != std::string::npos
                || failure.find("status") != std::string::npos)
        << failure;
}

TEST(GpuIcd, AnIsolatedChildReturnsItsAnswerAndAHangIsCutOff) {
    std::string output;
    EXPECT_EQ(protekt::render::run_isolated([]() { return std::string("hello"); }, output), "");
    EXPECT_EQ(output, "hello");
    const std::string hung = protekt::render::run_isolated(
        []() -> std::string {
            pause();
            return {};
        },
        output, 200);
    EXPECT_NE(hung.find("did not answer"), std::string::npos) << hung;
}

TEST(GpuIcd, AnIcdThatOffersNoDevicesIsListedWithAReasonAndNothingCrashes) {
    namespace fs = std::filesystem;
    const fs::path root = fs::path(::testing::TempDir()) / "g96_icd";
    fs::remove_all(root);
    fs::create_directories(root);
    std::ofstream(root / "empty.json")
        << R"({"file_format_version":"1.0.0","ICD":{"library_path":"/nonexistent/libnone.so","api_version":"1.1.0"}})";
    std::string why;
    const auto devices
        = protekt::render::probe_icd_isolated((root / "empty.json").string(), {}, why);
    EXPECT_TRUE(devices.empty()) << "no device, and no crash";
    EXPECT_FALSE(why.empty());
}

TEST(GpuIcd, AnUnreadableDeviceIsNeverChosen) {
    const std::vector<IcdDevice> reported{
        {"a.json", "", "", true, false, "the driver died"},
        {"b.json", "llvmpipe", "llvmpipe", false, true, ""},
    };
    EXPECT_EQ(protekt::render::default_device(reported), 1);
    EXPECT_EQ(protekt::render::match_device(reported, ""), 1);
}

// --- G179: the listing gives the line to copy. ---

namespace {

/// A listing over devices this machine need not have.
GameRun report(const std::vector<IcdDevice>& devices, bool environment = false) {
    std::ostringstream out;
    std::ostringstream err;
    const int code = protekt::render::report_gpus("protekt-game", "", devices, environment,
                                                  "no driver answered", out, err);
    return GameRun{code, out.str(), err.str()};
}

/// The lines between the device line that starts (after its mark) with `name` and the next one.
std::vector<std::string> lines_under(const std::string& text, const std::string& name) {
    std::vector<std::string> found;
    std::istringstream in(text);
    std::string line;
    bool inside = false;
    while (std::getline(in, line)) {
        if (line.rfind("      ", 0) != 0) {
            inside = line.size() > 2 && line.compare(2, name.size() + 3, name + "  [") == 0;
        } else if (inside) {
            found.push_back(line.substr(6));
        }
    }
    return found;
}

/// What a program receives when `line` is pasted after its name: the SHELL takes the quotes off.
std::vector<std::string> shell_words(const std::string& line) {
    std::vector<std::string> words;
    // NOLINTNEXTLINE(cert-env33-c): the shell is what is under test
    std::FILE* pipe = ::popen(("printf '%s\\n' " + line).c_str(), "r");
    if (pipe == nullptr) {
        return words;
    }
    std::string text;
    std::array<char, 256> buffer{};
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        text += buffer.data();
    }
    ::pclose(pipe);
    std::istringstream in(text);
    for (std::string word; std::getline(in, word);) {
        words.push_back(word);
    }
    return words;
}

std::size_t count_of(const std::string& text, const std::string& what) {
    std::size_t n = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
        ++n;
    }
    return n;
}

const std::vector<IcdDevice>& two_devices() {
    static const std::vector<IcdDevice> devices{
        {"/usr/share/vulkan/icd.d/intel_icd.json", "Intel(R) UHD Graphics 630", "Mesa", false, true,
         ""},
        {"/usr/share/vulkan/icd.d/nvidia_icd.json", "NVIDIA GeForce RTX 4070", "550.120", true,
         true, ""},
    };
    return devices;
}

} // namespace

TEST(GpuList, EachReadableDevicesPasteLinePicksThatDevice) {
    // Names with spaces, and one with every character a shell still reads inside double quotes.
    std::vector<IcdDevice> devices = two_devices();
    devices.push_back({"/opt/my drivers/odd.json", "Odd \"$HOME\" `card`", "odd", false, true, ""});
    const GameRun r = report(devices);
    ASSERT_EQ(r.code, 0) << r.err;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const std::vector<std::string> under = lines_under(r.out, devices[i].name);
        ASSERT_EQ(under.size(), 2U) << devices[i].name << " in:\n" << r.out;
        const std::vector<std::string> words = shell_words(under[0]);
        ASSERT_EQ(words.size(), 2U) << under[0];
        EXPECT_EQ(words[0], "--gpu");
        EXPECT_EQ(words[1], devices[i].name) << "the shell must hand the name over whole";
        EXPECT_EQ(protekt::render::match_device(devices, words[1]), static_cast<int>(i));
    }
    EXPECT_EQ(lines_under(r.out, "NVIDIA GeForce RTX 4070").at(0),
              "--gpu \"NVIDIA GeForce RTX 4070\"");
    // `--gpu` ignores case, so a string retyped in another case still lands on the same device.
    EXPECT_EQ(protekt::render::match_device(devices, "nvidia geforce rtx 4070"), 1);
}

TEST(GpuList, TheHeadLineSaysWhatTheListIsBeforeAnyDevice) {
    const GameRun r = report(two_devices());
    const std::string head = r.out.substr(0, r.out.find("  Intel(R)"));
    EXPECT_NE(head.find("Vulkan devices this machine's loader knows"), std::string::npos) << r.out;
    EXPECT_NE(head.find("indented"), std::string::npos) << r.out;
    EXPECT_NE(head.find("the argument that picks it"), std::string::npos) << r.out;
}

TEST(GpuList, TheStarIsOnTheDefaultDeviceAndTheLegendSaysWhatItIs) {
    const GameRun r = report(two_devices());
    ASSERT_EQ(protekt::render::default_device(two_devices()), 1);
    // The device line is what it always was: the mark, the name, the bracket.
    EXPECT_NE(
        r.out.find("\n* NVIDIA GeForce RTX 4070  [driver 550.120, discrete, nvidia_icd.json]\n"),
        std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("\n  Intel(R) UHD Graphics 630  [driver Mesa, other, intel_icd.json]\n"),
              std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("\n* = the device a run with no --gpu picks"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("unknown until a window opens"), std::string::npos) << r.out;
}

TEST(GpuList, AnUnreadableDeviceKeepsItsLineAndGetsNoPasteString) {
    std::vector<IcdDevice> devices = two_devices();
    devices.insert(devices.begin(), {"/d/bad.json", "", "", false, false, "the driver it crashed"});
    const GameRun r = report(devices);
    EXPECT_EQ(r.code, 0);
    // Straight on to the next device's line: nothing indented between them.
    EXPECT_NE(r.out.find("  UNREADABLE  [bad.json: the driver it crashed]\n  Intel(R)"),
              std::string::npos)
        << r.out;
    EXPECT_EQ(count_of(r.out, "\n      --gpu \""), 2U) << r.out;
    EXPECT_EQ(r.out.find("/d/bad.json"), std::string::npos) << r.out;
}

TEST(GpuList, TheEnvironmentLineAppearsOnlyForANamedManifest) {
    std::vector<IcdDevice> devices = two_devices();
    const GameRun named = report(devices);
    EXPECT_EQ(lines_under(named.out, "NVIDIA GeForce RTX 4070").at(1),
              "VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/nvidia_icd.json protekt-game --gpu "
              "\"NVIDIA GeForce RTX 4070\"");
    EXPECT_EQ(count_of(named.out, "pins the DRIVER"), 1U) << "said once:\n" << named.out;
    EXPECT_NE(named.out.find("outranks --gpu"), std::string::npos) << named.out;

    for (IcdDevice& d : devices) {
        d.icd.clear(); // the loader's own default: there is no file to name
    }
    const GameRun loader = report(devices);
    EXPECT_EQ(loader.out.find("VK_ICD_FILENAMES"), std::string::npos) << loader.out;
    EXPECT_EQ(loader.out.find("pins the DRIVER"), std::string::npos) << loader.out;
    EXPECT_EQ(lines_under(loader.out, "NVIDIA GeForce RTX 4070").size(), 1U) << loader.out;
}

TEST(GpuList, ADeviceAnEarlierOneHidesIsNotGivenAStringThatPicksTheOther) {
    // One card, two drivers: `--gpu` takes the first name that CONTAINS the text, and nouveau's
    // file sorts before nvidia's. Then two cards of one driver with one name between them.
    const std::vector<IcdDevice> devices{
        {"/d/nouveau_icd.json", "NVIDIA GeForce RTX 4070 (NVK AD104)", "NVK", true, true, ""},
        {"/d/nvidia_icd.json", "NVIDIA GEFORCE RTX 4070", "550.120", true, true, ""},
        {"/d/twin.json", "Twin", "twin", true, true, ""},
        {"/d/twin.json", "Twin Two", "twin", true, true, ""},
        {"/d/twin.json", "twin", "twin", true, true, ""},
    };
    const GameRun r = report(devices);
    const std::vector<std::string> hidden = lines_under(r.out, "NVIDIA GEFORCE RTX 4070");
    ASSERT_EQ(hidden.size(), 2U) << r.out;
    EXPECT_NE(hidden[0].rfind("--gpu", 0), 0U) << "this string picks the NVK device:\n" << r.out;
    EXPECT_EQ(hidden[1],
              "VK_ICD_FILENAMES=/d/nvidia_icd.json protekt-game --gpu \"NVIDIA GEFORCE RTX 4070\"");
    const std::vector<std::string> twin = lines_under(r.out, "twin");
    ASSERT_EQ(twin.size(), 1U) << r.out;
    EXPECT_NE(twin[0].find("nothing picks this one"), std::string::npos) << r.out;
}

TEST(GpuList, NoReadableDeviceIsStillExitFourAndPrintsNoList) {
    const GameRun r = report({{"/d/bad.json", "", "", false, false, "it crashed"}});
    EXPECT_EQ(r.code, 4);
    EXPECT_EQ(r.out, "");
    EXPECT_NE(r.err.find("no Vulkan device: no driver answered"), std::string::npos) << r.err;
    EXPECT_EQ(report({}).code, 4);
}

TEST(GpuList, ListGpusPrintsTheSameBytesAsGpuList) {
    if (!have_vulkan()) {
        GTEST_SKIP() << "no Vulkan device on this machine";
    }
    const GameRun game = run_game({"--gpu", "list"});
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"--list-gpus"},
          std::vector<std::string_view>{"--gpu", "list"}}) {
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(protekt::app::run_render_cli(args, out, err), game.code) << err.str();
        EXPECT_EQ(out.str(), game.out) << "protekt-render " << args.front();
    }
}

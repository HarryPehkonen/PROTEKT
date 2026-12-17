// G72: `--gpu NAME` chooses the DRIVER before the Vulkan instance exists, then the device.
//
// What this file can and cannot prove: the ordering (a name nobody has is refused by the driver
// stage, which runs before the instance and so before any surface), the listing, the rules that
// pick a device, and that the user's VK_ICD_FILENAMES wins. It CANNOT prove the Nouveau/NVK surface
// failure on the laptop: that needs the laptop.
#include <gtest/gtest.h>

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include "protekt/app/game.hpp"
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

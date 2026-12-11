// G65: a device that says no is a sentence and a non-zero exit, never silence and never a core.
//
// The game is run as a built binary, because what the owner of a laptop saw -- nothing, then a core
// dump -- is what a person at a shell sees. The refusal is induced with a driver list that names a
// file which does not exist (the loader answers VK_ERROR_INCOMPATIBLE_DRIVER), which needs no
// special hardware and is reproduced exactly on the gate box. The NVK device itself is NOT
// reproducible here, and nothing in this file claims it is.
#include <gtest/gtest.h>

#include <sys/wait.h>

#include <array>
#include <csignal>
#include <cstdio>
#include <string>

#include "protekt/render/vulkan_report.hpp"

namespace {

struct Outcome {
    std::string output; ///< stdout and stderr
    int status{-1};     ///< the shell's exit status; 124 is `timeout` killing it
};

Outcome run_shell(const std::string& command) {
    Outcome result;
    std::FILE* pipe = ::popen((command + " 2>&1").c_str(), "r");
    if (pipe == nullptr) {
        return result;
    }
    std::array<char, 512> buffer{};
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        result.output += buffer.data();
    }
    const int raw = ::pclose(pipe);
    result.status = WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    return result;
}

#ifdef PROTEKT_GAME
TEST(VulkanRefusal, ImpossibleDriverNamesTheStageTheResultAndTheFix) {
    const Outcome r
        = run_shell(std::string{"VK_ICD_FILENAMES=/nonexistent/protekt-g65.json timeout 30 "}
                    + std::string{PROTEKT_GAME} + " --headless --frames 1");
    EXPECT_NE(r.status, 0) << r.output;
    EXPECT_NE(r.status, 124) << "it hung until `timeout` killed it\n" << r.output;
    EXPECT_LT(r.status, 128) << "it died on a signal\n" << r.output;
    EXPECT_NE(r.output.find("vkCreateInstance failed"), std::string::npos) << r.output;
    EXPECT_NE(r.output.find("VK_ERROR_INCOMPATIBLE_DRIVER"), std::string::npos) << r.output;
    EXPECT_NE(r.output.find("VK_ICD_FILENAMES"), std::string::npos) << r.output;
}
#endif

TEST(VulkanRefusal, ResultsHaveNames) {
    EXPECT_EQ(protekt::render::vk_result_name(-9), "VK_ERROR_INCOMPATIBLE_DRIVER (-9)");
    EXPECT_EQ(protekt::render::vk_result_name(-3), "VK_ERROR_INITIALIZATION_FAILED (-3)");
    EXPECT_EQ(protekt::render::vk_result_name(-12345), "VkResult -12345");
    const std::string line = protekt::render::vk_refusal("vkCreateDevice", -7, "no extension");
    EXPECT_NE(line.find("vkCreateDevice failed: VK_ERROR_EXTENSION_NOT_PRESENT"), std::string::npos)
        << line;
    EXPECT_NE(line.find("VK_ICD_FILENAMES"), std::string::npos) << line;
}

TEST(VulkanRefusalDeathTest, ACrashInsideTheDriverSaysWhereAndStillDies) {
    EXPECT_EXIT(
        {
            const protekt::render::StartupCrashReport guard("vkCreateDevice");
            protekt::render::StartupCrashReport::stage("vkCreateDevice");
            std::raise(SIGSEGV);
        },
        ::testing::KilledBySignal(SIGSEGV), "crashed during vkCreateDevice.*VK_ICD_FILENAMES");
}

} // namespace

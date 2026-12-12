#include "protekt/render/vulkan_report.hpp"

#include <vulkan/vulkan.h>

#include <unistd.h>

#include <array>
#include <atomic>
#include <csignal>
#include <cstring>

namespace protekt::render {

namespace {

constexpr const char* kHintText
    = "on Nouveau/NVK try --gpu intel (or --gpu list to see the devices), or "
      "VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.x86_64.json "
      "(or radeon_icd / lvp_icd), and see `vulkaninfo --summary`";
const std::string_view kHint{kHintText};

} // namespace

std::string_view vk_device_hint() noexcept { return kHint; }

std::string vk_result_name(int result) {
    switch (static_cast<VkResult>(result)) {
#define PROTEKT_VK_NAME(code)                                                                      \
    case code:                                                                                     \
        return std::string(#code) + " (" + std::to_string(result) + ")"
        PROTEKT_VK_NAME(VK_SUCCESS);
        PROTEKT_VK_NAME(VK_NOT_READY);
        PROTEKT_VK_NAME(VK_TIMEOUT);
        PROTEKT_VK_NAME(VK_INCOMPLETE);
        PROTEKT_VK_NAME(VK_SUBOPTIMAL_KHR);
        PROTEKT_VK_NAME(VK_ERROR_OUT_OF_HOST_MEMORY);
        PROTEKT_VK_NAME(VK_ERROR_OUT_OF_DEVICE_MEMORY);
        PROTEKT_VK_NAME(VK_ERROR_INITIALIZATION_FAILED);
        PROTEKT_VK_NAME(VK_ERROR_DEVICE_LOST);
        PROTEKT_VK_NAME(VK_ERROR_MEMORY_MAP_FAILED);
        PROTEKT_VK_NAME(VK_ERROR_LAYER_NOT_PRESENT);
        PROTEKT_VK_NAME(VK_ERROR_EXTENSION_NOT_PRESENT);
        PROTEKT_VK_NAME(VK_ERROR_FEATURE_NOT_PRESENT);
        PROTEKT_VK_NAME(VK_ERROR_INCOMPATIBLE_DRIVER);
        PROTEKT_VK_NAME(VK_ERROR_TOO_MANY_OBJECTS);
        PROTEKT_VK_NAME(VK_ERROR_FORMAT_NOT_SUPPORTED);
        PROTEKT_VK_NAME(VK_ERROR_SURFACE_LOST_KHR);
        PROTEKT_VK_NAME(VK_ERROR_NATIVE_WINDOW_IN_USE_KHR);
        PROTEKT_VK_NAME(VK_ERROR_OUT_OF_DATE_KHR);
        PROTEKT_VK_NAME(VK_ERROR_INCOMPATIBLE_DISPLAY_KHR);
        PROTEKT_VK_NAME(VK_ERROR_UNKNOWN);
#undef PROTEKT_VK_NAME
    default:
        break;
    }
    return "VkResult " + std::to_string(result);
}

std::string vk_refusal(std::string_view stage, int result, std::string_view why) {
    std::string line(stage);
    line += " failed: ";
    line += vk_result_name(result);
    line += " -- ";
    line += why;
    line += " (";
    line += kHint;
    line += ")";
    return line;
}

namespace {

constexpr std::array<int, 5> kFatal{SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};

// A signal handler can reach nothing but process-wide state; that is the whole point of these.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<const char*> g_stage{nullptr};
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<int> g_depth{0};
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::array<struct sigaction, kFatal.size()> g_previous{};

void write_all(const char* text) noexcept {
    // Async-signal-safe only: strlen and write. A short write loses the tail of a diagnostic,
    // which is acceptable; looping on EINTR is not worth a second code path in a handler.
    const ssize_t ignored = ::write(STDERR_FILENO, text, std::strlen(text));
    (void)ignored;
}

extern "C" void on_fatal(int signo) {
    const char* stage = g_stage.load();
    write_all("protekt: crashed during ");
    write_all(stage != nullptr ? stage : "startup");
    write_all(" -- the graphics driver died, not the game. ");
    write_all(kHintText);
    write_all("\n");
    // Die the way we would have: default action, core dump and all.
    struct sigaction dfl{};
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    ::sigaction(signo, &dfl, nullptr);
    ::raise(signo);
}

} // namespace

StartupCrashReport::StartupCrashReport(const char* stage_name) noexcept {
    if (g_depth.fetch_add(1) != 0) {
        return; // an outer guard already names a stage; an inner one must not rename it
    }
    g_stage.store(stage_name);
    struct sigaction act{};
    act.sa_handler = on_fatal;
    sigemptyset(&act.sa_mask);
    for (std::size_t i = 0; i < kFatal.size(); ++i) {
        ::sigaction(kFatal.at(i), &act, &g_previous.at(i));
    }
}

StartupCrashReport::~StartupCrashReport() {
    if (g_depth.fetch_sub(1) != 1) {
        return;
    }
    for (std::size_t i = 0; i < kFatal.size(); ++i) {
        ::sigaction(kFatal.at(i), &g_previous.at(i), nullptr);
    }
    g_stage.store(nullptr);
}

void StartupCrashReport::stage(const char* name) noexcept { g_stage.store(name); }

} // namespace protekt::render

#pragma once

#include <string>
#include <string_view>

/// G65: a Vulkan refusal is a sentence, and a crash inside a driver is at least a sentence too.
///
/// Measured on a laptop with Nouveau + NVK: the game printed nothing, opened nothing and dumped
/// core, and its owner spent a day believing the game was broken. The same binary ran on the
/// Intel driver. A driver may be as young as it likes; what we owe is to say which stage asked,
/// what the driver answered, and what to try.
///
/// The header is Vulkan-free (results travel as `int`, which is what VkResult is) so that the
/// callers outside renderer.cpp and window.cpp need no <vulkan/...>.
namespace protekt::render {

/// "VK_ERROR_INCOMPATIBLE_DRIVER (-9)"; an unknown value prints as "VkResult -42".
[[nodiscard]] std::string vk_result_name(int result);

/// The one line a refusal is: "<stage> failed: <result name> -- <why that matters>; <the hint>".
[[nodiscard]] std::string vk_refusal(std::string_view stage, int result, std::string_view why);

/// The thing that actually helps, shared by every refusal and by the crash report.
[[nodiscard]] std::string_view vk_device_hint() noexcept;

/// While alive, a fatal signal (SEGV, BUS, ILL, FPE, ABRT) prints
/// "protekt: crashed during <stage> ... <hint>" to stderr with write(2) and then dies the way it
/// would have anyway, core dump included. Nested guards restore what they replaced. Process-wide,
/// so it is for the single-threaded startup path and nothing else; `stage` must outlive the guard.
class StartupCrashReport {
public:
    explicit StartupCrashReport(const char* stage) noexcept;
    ~StartupCrashReport();
    StartupCrashReport(const StartupCrashReport&) = delete;
    StartupCrashReport& operator=(const StartupCrashReport&) = delete;
    StartupCrashReport(StartupCrashReport&&) = delete;
    StartupCrashReport& operator=(StartupCrashReport&&) = delete;

    /// The stage the guard names if the process dies now.
    static void stage(const char* name) noexcept;
};

} // namespace protekt::render

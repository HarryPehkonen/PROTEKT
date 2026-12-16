#pragma once

#include <functional>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// G72: `--gpu NAME` acts BEFORE the Vulkan instance exists.
///
/// The Vulkan loader chooses its drivers (ICDs) when the instance is created, and the window's
/// surface is made on that instance. On a laptop whose discrete GPU is driven by Nouveau/NVK the
/// surface is refused, so a device name read AFTER the surface (as it was) never got read at all.
/// A name therefore chooses a DRIVER first, and only then a device among those the driver exposes.
///
/// How a name is mapped to a driver: NEVER by the file's name (those are per-architecture --
/// `intel_icd.x86_64.json` -- and one file, `intel_hasvk_icd`, is the wrong Intel driver for a
/// Wayland window). Every ICD manifest in the loader's search path is LOADED, once, alone, and
/// asked what devices it exposes; the first driver (in file order) that has a device whose name
/// contains NAME, and whose instance can enable the window's extensions, is the one. The driver's
/// own answer is the evidence, so a file that cannot present is left out for the reason that
/// matters rather than for the way it is spelt.
///
/// This header is Vulkan-free, like vulkan_report.hpp.
namespace protekt::render {

/// One device one driver reports.
struct IcdDevice {
    std::string icd;    ///< the manifest file it came from
    std::string name;   ///< VkPhysicalDeviceProperties::deviceName
    std::string driver; ///< the driver's own name ("radv", "NVK", "llvmpipe"), "" if it gave none
    bool discrete{false};
    /// G96: false when the driver listed a device whose properties could not be read, or died while
    /// being asked. `why` says what happened. Such an entry is shown, never chosen.
    bool readable{true};
    std::string why;
};

/// G96: runs `work` in a forked child and hands back what it returned in `output`. Returns "" when
/// the child finished; otherwise the reason it did not (killed by a signal, exited non-zero, timed
/// out, could not fork). A vendor driver that segfaults inside the Vulkan loader takes the child
/// with it, and the parent can still say so. POSIX only, and it must be called before any thread
/// exists (the game's CLI does).
[[nodiscard]] std::string run_isolated(const std::function<std::string()>& work,
                                       std::string& output, int timeout_ms = 20000);

/// `probe_icd` inside `run_isolated`: a driver that crashes yields one unreadable entry that names
/// it, never a crash of this process. `manifest` empty means the loader as the environment has it.
[[nodiscard]] std::vector<IcdDevice>
probe_icd_isolated(const std::string& manifest, std::span<const char* const> instance_extensions,
                   std::string& why);

/// Every `*.json` in the loader's driver directories, in the loader's own order. Pure of Vulkan;
/// `getenv` is passed in so the order is testable.
[[nodiscard]] std::vector<std::string> icd_manifests(std::string_view xdg_config_home,
                                                     std::string_view xdg_data_home,
                                                     std::string_view xdg_data_dirs,
                                                     std::string_view home);

/// The device-name rule, shared by every stage: a case-insensitive substring. -1 for none.
[[nodiscard]] int match_device(std::span<const IcdDevice> devices, std::string_view wanted);

/// The device the program would take with no `--gpu`: discrete first, then by name. -1 for none.
[[nodiscard]] int default_device(std::span<const IcdDevice> devices);

/// Loads one manifest alone and returns its devices; empty with `why` set if it exposes none (or
/// cannot create an instance with `instance_extensions`).
[[nodiscard]] std::vector<IcdDevice> probe_icd(const std::string& manifest,
                                               std::span<const char* const> instance_extensions,
                                               std::string& why);

/// The first half of `--gpu NAME`: pick the driver and make the loader use it (VK_DRIVER_FILES and
/// VK_ICD_FILENAMES, for this process only). Does nothing, successfully, when `name` is empty, or
/// when the USER has set VK_ICD_FILENAMES / VK_DRIVER_FILES -- the environment wins, and the name
/// then selects only among the devices that driver set exposes. A name that no driver can satisfy
/// is an error listing what there is; it is never a fallback.
[[nodiscard]] bool select_icd(std::string_view name,
                              std::span<const char* const> instance_extensions, std::string& error);

/// `--gpu list`: every device of every driver, one per line, the one that would be chosen marked
/// with `*`. Needs no window and no surface. Returns the process exit code (0, or 4 with no
/// readable device: it lists devices it could not read as UNREADABLE).
int list_gpus(std::string_view program, std::string_view name, std::ostream& out,
              std::ostream& err);

} // namespace protekt::render

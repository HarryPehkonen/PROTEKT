#include "protekt/render/icd.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <ostream>
#include <set>

#include "protekt/render/vulkan_report.hpp"

namespace protekt::render {

namespace {

namespace fs = std::filesystem;

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string env_or_empty(const char* name) {
    const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): startup, one thread
    return value == nullptr ? std::string{} : std::string{value};
}

/// The loader's own variables. If either is set the user has chosen the drivers.
bool user_chose_drivers() {
    return !env_or_empty("VK_ICD_FILENAMES").empty() || !env_or_empty("VK_DRIVER_FILES").empty();
}

void set_drivers(const std::string& files) {
    // NOLINTBEGIN(concurrency-mt-unsafe): called once, at startup, before the instance exists
    if (files.empty()) {
        unsetenv("VK_DRIVER_FILES");
        unsetenv("VK_ICD_FILENAMES");
    } else {
        setenv("VK_DRIVER_FILES", files.c_str(), 1);
        setenv("VK_ICD_FILENAMES", files.c_str(), 1); // older loaders know only this one
    }
    // NOLINTEND(concurrency-mt-unsafe)
}

std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> parts;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        std::size_t end = text.find(separator, begin);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        if (end > begin) {
            parts.emplace_back(text.substr(begin, end - begin));
        }
        begin = end + 1;
    }
    return parts;
}

/// The manifests of the process's real environment.
std::vector<std::string> manifests_now() {
    return icd_manifests(env_or_empty("XDG_CONFIG_HOME"), env_or_empty("XDG_DATA_HOME"),
                         env_or_empty("XDG_DATA_DIRS"), env_or_empty("HOME"));
}

struct Probed {
    std::string manifest;
    std::vector<IcdDevice> devices;
    std::string why;
};

/// Probes each manifest alone. The loader is told one file at a time, so a device is attributed to
/// the driver that really reported it.
std::vector<Probed> probe_all(std::span<const char* const> instance_extensions) {
    std::vector<Probed> all;
    for (const std::string& manifest : manifests_now()) {
        Probed p;
        p.manifest = manifest;
        p.devices = probe_icd(manifest, instance_extensions, p.why);
        all.push_back(std::move(p));
    }
    return all;
}

std::string available_text(const std::vector<Probed>& all) {
    std::string text;
    for (const Probed& p : all) {
        for (const IcdDevice& d : p.devices) {
            text += "'" + d.name + "' (" + (d.driver.empty() ? "driver ?" : d.driver) + ", "
                    + fs::path(p.manifest).filename().string() + "); ";
        }
    }
    return text.empty() ? "none (no driver exposed a device)" : text;
}

} // namespace

std::vector<std::string> icd_manifests(std::string_view xdg_config_home,
                                       std::string_view xdg_data_home,
                                       std::string_view xdg_data_dirs, std::string_view home) {
    // The loader's search order: the user's config, /etc, the user's data, then the system's data.
    std::vector<std::string> dirs;
    const auto add = [&dirs](const std::string& dir) { dirs.push_back(dir + "/vulkan/icd.d"); };
    add(xdg_config_home.empty() ? std::string{home} + "/.config" : std::string{xdg_config_home});
    dirs.emplace_back("/etc/vulkan/icd.d");
    add(xdg_data_home.empty() ? std::string{home} + "/.local/share" : std::string{xdg_data_home});
    for (const std::string& dir :
         split(xdg_data_dirs.empty() ? "/usr/local/share:/usr/share" : xdg_data_dirs, ':')) {
        add(dir);
    }
    std::vector<std::string> files;
    std::set<std::string> seen;
    for (const std::string& dir : dirs) {
        std::error_code ec;
        std::vector<std::string> here;
        for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec)) {
            if (entry.path().extension() == ".json" && entry.is_regular_file(ec)) {
                here.push_back(entry.path().string());
            }
        }
        std::sort(here.begin(), here.end());
        for (std::string& file : here) {
            std::error_code canon;
            const std::string key = fs::canonical(file, canon).string();
            if (seen.insert(canon ? file : key).second) {
                files.push_back(std::move(file));
            }
        }
    }
    return files;
}

int match_device(std::span<const IcdDevice> devices, std::string_view wanted) {
    const std::string needle = lower(wanted);
    for (std::size_t i = 0; i < devices.size(); ++i) {
        if (lower(devices[i].name).find(needle) != std::string::npos) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int default_device(std::span<const IcdDevice> devices) {
    int best = -1;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const auto index = static_cast<int>(i);
        if (best < 0) {
            best = index;
            continue;
        }
        const IcdDevice& a = devices[i];
        const IcdDevice& b = devices[static_cast<std::size_t>(best)];
        if (a.discrete != b.discrete ? a.discrete : a.name < b.name) {
            best = index;
        }
    }
    return best;
}

std::vector<IcdDevice> probe_icd(const std::string& manifest,
                                 std::span<const char* const> instance_extensions,
                                 std::string& why) {
    std::vector<IcdDevice> found;
    const std::string before_drivers = env_or_empty("VK_DRIVER_FILES");
    const std::string before_icds = env_or_empty("VK_ICD_FILENAMES");
    if (!manifest.empty()) {
        set_drivers(manifest); // an empty manifest means: the loader as the environment has it
    }

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "PROTEKT";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<std::uint32_t>(instance_extensions.size());
    info.ppEnabledExtensionNames = instance_extensions.data();

    VkInstance instance = VK_NULL_HANDLE;
    const VkResult made = vkCreateInstance(&info, nullptr, &instance);
    if (made != VK_SUCCESS) {
        why = vk_result_name(made);
    } else {
        std::uint32_t count = 0;
        std::vector<VkPhysicalDevice> handles;
        if (vkEnumeratePhysicalDevices(instance, &count, nullptr) == VK_SUCCESS && count > 0) {
            handles.resize(count);
            if (vkEnumeratePhysicalDevices(instance, &count, handles.data()) == VK_INCOMPLETE) {
                // the part that fits is enough for a name
            }
            handles.resize(count);
        }
        for (VkPhysicalDevice handle : handles) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(handle, &props);
            IcdDevice device;
            device.icd = manifest;
            device.name = static_cast<const char*>(props.deviceName);
            device.discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            if (props.apiVersion >= VK_API_VERSION_1_2) {
                VkPhysicalDeviceDriverProperties driver{};
                driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
                VkPhysicalDeviceProperties2 props2{};
                props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                props2.pNext = &driver;
                vkGetPhysicalDeviceProperties2(handle, &props2);
                device.driver = static_cast<const char*>(driver.driverName);
            }
            found.push_back(std::move(device));
        }
        if (found.empty()) {
            why = "the driver exposes no device";
        }
        vkDestroyInstance(instance, nullptr);
    }

    // Put the environment back exactly as it was: a probe must leave nothing behind.
    // NOLINTBEGIN(concurrency-mt-unsafe): startup, one thread
    before_drivers.empty() ? unsetenv("VK_DRIVER_FILES")
                           : setenv("VK_DRIVER_FILES", before_drivers.c_str(), 1);
    before_icds.empty() ? unsetenv("VK_ICD_FILENAMES")
                        : setenv("VK_ICD_FILENAMES", before_icds.c_str(), 1);
    // NOLINTEND(concurrency-mt-unsafe)
    return found;
}

bool select_icd(std::string_view name, std::span<const char* const> instance_extensions,
                std::string& error) {
    if (name.empty() || user_chose_drivers()) {
        return true; // no name, or the user's environment already chose the drivers
    }
    const std::vector<Probed> all = probe_all(instance_extensions);
    if (all.empty()) {
        return true; // no manifests to choose among (a static loader): the device stage decides
    }
    for (const Probed& p : all) {
        if (match_device(p.devices, name) >= 0) {
            set_drivers(p.manifest);
            return true;
        }
    }
    error = "no Vulkan driver exposes a device matching '" + std::string(name)
            + "'; available: " + available_text(all)
            + "(run with --gpu list; VK_ICD_FILENAMES set in the environment overrides --gpu's "
              "choice of driver)";
    return false;
}

int list_gpus(std::string_view program, std::string_view name, std::ostream& out,
              std::ostream& err) {
    // No instance extensions: nothing here needs a window, which is the point.
    const bool environment = user_chose_drivers();
    // With the drivers chosen by the environment, the manifests are not what the loader will use.
    const std::vector<Probed> all = environment ? std::vector<Probed>{} : probe_all({});
    std::vector<IcdDevice> flat;
    for (const Probed& p : all) {
        flat.insert(flat.end(), p.devices.begin(), p.devices.end());
    }
    if (flat.empty()) {
        // The loader may still know drivers the manifests did not (VK_ICD_FILENAMES, a static one).
        std::string why;
        flat = probe_icd(std::string{}, {}, why);
        if (flat.empty()) {
            err << program << ": no Vulkan device: " << why << " (" << vk_device_hint() << ")\n";
            return 4;
        }
    }
    int chosen = name.empty() ? default_device(flat) : match_device(flat, name);
    if (!name.empty() && chosen < 0) {
        err << program << ": no Vulkan driver exposes a device matching '" << name
            << "'; available:";
        for (const IcdDevice& d : flat) {
            err << " '" << d.name << "'";
        }
        err << '\n';
        return 4;
    }
    for (std::size_t i = 0; i < flat.size(); ++i) {
        const IcdDevice& d = flat[i];
        out << (static_cast<int>(i) == chosen ? "* " : "  ") << d.name << "  [driver "
            << (d.driver.empty() ? "?" : d.driver) << ", " << (d.discrete ? "discrete" : "other")
            << ", " << (d.icd.empty() ? "loader default" : fs::path(d.icd).filename().string())
            << "]\n";
    }
    out << "* = what " << (name.empty() ? "a run with no --gpu would pick" : "--gpu would pick")
        << " (can it present? only a window says; none was made)\n";
    if (environment) {
        out << "note: VK_ICD_FILENAMES / VK_DRIVER_FILES is set and wins over --gpu's driver "
               "choice\n";
    }
    return 0;
}

} // namespace protekt::render

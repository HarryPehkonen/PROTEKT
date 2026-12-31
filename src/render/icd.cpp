#include "protekt/render/icd.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <ostream>
#include <set>
#include <sstream>

#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include "protekt/render/renderer.hpp"
#include "protekt/render/vulkan_report.hpp"
#ifdef PROTEKT_HAVE_WINDOW
#include "protekt/render/window.hpp"
#endif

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
        p.devices = probe_icd_isolated(manifest, instance_extensions, p.why);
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
        if (devices[i].readable && lower(devices[i].name).find(needle) != std::string::npos) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int default_device(std::span<const IcdDevice> devices) {
    int best = -1;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const auto index = static_cast<int>(i);
        if (!devices[i].readable) {
            continue;
        }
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
        // vkEnumeratePhysicalDevices: on any failure the list stays empty and `why` names the
        // result.
        const VkResult counted = vkEnumeratePhysicalDevices(instance, &count, nullptr);
        if (counted != VK_SUCCESS) {
            why = "vkEnumeratePhysicalDevices: " + vk_result_name(counted);
        } else if (count > 0) {
            handles.resize(count);
            const VkResult listed = vkEnumeratePhysicalDevices(instance, &count, handles.data());
            if (listed != VK_SUCCESS && listed != VK_INCOMPLETE) {
                // INCOMPLETE: the part that fits is enough for a name. Anything else: nothing is
                // trusted, because the handles may not have been written.
                why = "vkEnumeratePhysicalDevices: " + vk_result_name(listed);
                handles.clear();
            }
            handles.resize(
                std::min<std::size_t>(handles.size(), count)); // never past what was written
        }
        for (VkPhysicalDevice handle : handles) {
            if (handle == VK_NULL_HANDLE) {
                IcdDevice bad;
                bad.icd = manifest;
                bad.readable = false;
                bad.why = "the driver listed a null device handle";
                found.push_back(std::move(bad));
                continue;
            }
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(handle, &props);
            IcdDevice device;
            device.icd = manifest;
            // deviceName is a fixed array the driver filled: read it bounded, never to a terminator
            // that may not be there. An empty name is a device we could not read.
            device.name.assign(
                static_cast<const char*>(props.deviceName),
                strnlen(static_cast<const char*>(props.deviceName), sizeof(props.deviceName)));
            if (device.name.empty()) {
                device.readable = false;
                device.why = "the driver gave the device no name";
            }
            device.discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            if (props.apiVersion >= VK_API_VERSION_1_2) {
                VkPhysicalDeviceDriverProperties driver{};
                driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
                VkPhysicalDeviceProperties2 props2{};
                props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                props2.pNext = &driver;
                vkGetPhysicalDeviceProperties2(handle, &props2);
                device.driver.assign(static_cast<const char*>(driver.driverName),
                                     strnlen(static_cast<const char*>(driver.driverName),
                                             sizeof(driver.driverName)));
            }
            found.push_back(std::move(device));
        }
        if (found.empty() && why.empty()) {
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

std::string run_isolated(const std::function<std::string()>& work, std::string& output,
                         int timeout_ms) {
    output.clear();
    std::array<int, 2> fds{};
    if (pipe(fds.data()) != 0) {
        return std::string("could not make a pipe: ") + std::strerror(errno);
    }
    const pid_t pid = fork();
    if (pid < 0) {
        close(fds.at(0));
        close(fds.at(1));
        return std::string("could not fork: ") + std::strerror(errno);
    }
    if (pid == 0) {
        close(fds.at(0));
        std::string result;
        try {
            result = work();
        } catch (...) {
            _exit(3);
        }
        std::size_t done = 0;
        while (done < result.size()) {
            const ssize_t n = write(fds.at(1), &result[done], result.size() - done);
            if (n <= 0) {
                _exit(4);
            }
            done += static_cast<std::size_t>(n);
        }
        _exit(0); // not exit(): the parent's buffered streams are not this child's to flush
    }
    close(fds.at(1));
    std::string failure;
    bool open = true;
    while (open) {
        pollfd waiting{fds.at(0), POLLIN, 0};
        const int ready = poll(&waiting, 1, timeout_ms);
        if (ready == 0) {
            failure = "it did not answer in " + std::to_string(timeout_ms / 1000) + " s";
            kill(pid, SIGKILL);
            break;
        }
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            failure = std::string("poll failed: ") + std::strerror(errno);
            kill(pid, SIGKILL);
            break;
        }
        std::array<char, 4096> buffer{};
        const ssize_t n = read(fds.at(0), buffer.data(), buffer.size());
        if (n > 0) {
            output.append(buffer.data(), static_cast<std::size_t>(n));
        } else if (n == 0 || errno != EINTR) {
            open = false;
        }
    }
    close(fds.at(0));
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!failure.empty()) {
        return failure;
    }
    if (WIFSIGNALED(status)) {
        const int sig = WTERMSIG(status);
        const char* name = strsignal(sig); // NOLINT(concurrency-mt-unsafe): one thread
        return "it crashed (signal " + std::to_string(sig)
               + (name != nullptr ? std::string(" ") + name : "") + ")";
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        return "it exited with status " + std::to_string(WEXITSTATUS(status));
    }
    return {};
}

namespace {

std::string clean(std::string text) {
    for (char& c : text) {
        if (c == '\t' || c == '\n') {
            c = ' ';
        }
    }
    return text;
}

} // namespace

std::vector<IcdDevice> probe_icd_isolated(const std::string& manifest,
                                          std::span<const char* const> instance_extensions,
                                          std::string& why) {
    std::vector<IcdDevice> devices;
    std::string output;
    // Fields: why \n then one line per device: readable \t discrete \t name \t driver \t why
    const std::string failure = run_isolated(
        [&]() {
            std::string probe_why;
            const std::vector<IcdDevice> found
                = probe_icd(manifest, instance_extensions, probe_why);
            std::string text = clean(probe_why) + "\n";
            for (const IcdDevice& d : found) {
                text += std::string(d.readable ? "1" : "0") + "\t" + (d.discrete ? "1" : "0") + "\t"
                        + clean(d.name) + "\t" + clean(d.driver) + "\t" + clean(d.why) + "\n";
            }
            return text;
        },
        output);
    std::istringstream in(output);
    std::string line;
    if (std::getline(in, line)) {
        why = line;
    }
    while (std::getline(in, line)) {
        std::vector<std::string> f;
        std::size_t begin = 0;
        for (;;) {
            const std::size_t tab = line.find('\t', begin);
            f.push_back(line.substr(begin, tab == std::string::npos ? tab : tab - begin));
            if (tab == std::string::npos) {
                break;
            }
            begin = tab + 1;
        }
        if (f.size() != 5) {
            continue;
        }
        IcdDevice d;
        d.icd = manifest;
        d.readable = f[0] == "1";
        d.discrete = f[1] == "1";
        d.name = f[2];
        d.driver = f[3];
        d.why = f[4];
        devices.push_back(std::move(d));
    }
    if (!failure.empty()) {
        // The driver died or hung: say so as a device that cannot be read, not as silence.
        IcdDevice d;
        d.icd = manifest;
        d.readable = false;
        d.why = "the driver " + failure;
        why = d.why;
        devices.push_back(std::move(d));
    }
    return devices;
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

namespace {

bool any_readable(std::span<const IcdDevice> devices) {
    return std::any_of(devices.begin(), devices.end(),
                       [](const IcdDevice& d) { return d.readable; });
}

/// `text` as one double-quoted shell word: the four characters that keep a meaning inside the
/// quotes are escaped.
std::string shell_quoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\' || c == '$' || c == '`') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

/// A path as a shell word, bare when it is an ordinary one.
std::string shell_path(const std::string& path) {
    const bool plain = std::all_of(path.begin(), path.end(), [](unsigned char c) {
        return std::isalnum(c) != 0
               || std::string_view{"/._-+"}.find(static_cast<char>(c)) != std::string_view::npos;
    });
    return plain ? path : shell_quoted(path);
}

/// Prints what to paste to get `devices[index]`, and nothing that would get another device. True
/// when it printed an environment line.
bool print_paste_lines(std::span<const IcdDevice> devices, std::size_t index, std::ostream& out) {
    constexpr std::string_view kIndent = "      ";
    const IcdDevice& d = devices[index];
    const std::string argument = "--gpu " + shell_quoted(d.name);
    const bool direct = match_device(devices, d.name) == static_cast<int>(index);

    // With the driver pinned, the name chooses among that manifest's devices alone.
    bool pinned = false;
    if (!d.icd.empty()) {
        std::vector<IcdDevice> of_driver;
        std::size_t place = 0;
        for (std::size_t i = 0; i < devices.size(); ++i) {
            if (devices[i].icd == d.icd) {
                if (i == index) {
                    place = of_driver.size();
                }
                of_driver.push_back(devices[i]);
            }
        }
        pinned = match_device(of_driver, d.name) == static_cast<int>(place);
    }

    if (direct) {
        out << kIndent << argument << '\n';
    } else if (pinned) {
        out << kIndent
            << "(--gpu alone picks an earlier device whose name matches too; use this:)\n";
    } else {
        out << kIndent
            << "(nothing picks this one: an earlier device of its driver has a name that matches "
               "too)\n";
    }
    if (pinned) {
        out << kIndent << "VK_ICD_FILENAMES=" << shell_path(d.icd) << " protekt-game " << argument
            << '\n';
    }
    return pinned;
}

/// Every device of this machine; `why` there is none, when there is none.
std::vector<IcdDevice> known_devices(std::string& why) {
    // No instance extensions: nothing here needs a window, which is the point.
    // With the drivers chosen by the environment, the manifests are not what the loader will use.
    const std::vector<Probed> all = user_chose_drivers() ? std::vector<Probed>{} : probe_all({});
    std::vector<IcdDevice> flat;
    for (const Probed& p : all) {
        flat.insert(flat.end(), p.devices.begin(), p.devices.end());
    }
    if (!any_readable(flat)) {
        // The loader may still know drivers the manifests did not (VK_ICD_FILENAMES, a static one).
        std::vector<IcdDevice> fallback = probe_icd_isolated(std::string{}, {}, why);
        flat.insert(flat.end(), fallback.begin(), fallback.end());
    }
    return flat;
}

/// The refusal when no device can be read. The exit code, 4.
int refuse_no_device(std::string_view program, std::span<const IcdDevice> flat,
                     std::string_view why, std::ostream& err) {
    for (const IcdDevice& d : flat) {
        err << program << ": UNREADABLE "
            << (d.icd.empty() ? "loader default" : fs::path(d.icd).filename().string()) << ": "
            << d.why << '\n';
    }
    err << program << ": no Vulkan device: " << why << " (" << vk_device_hint() << ")\n";
    return 4;
}

} // namespace

int list_gpus(std::string_view program, std::string_view name, std::ostream& out,
              std::ostream& err) {
    std::string why;
    const std::vector<IcdDevice> flat = known_devices(why);
    return report_gpus(program, name, flat, user_chose_drivers(), why, out, err);
}

int report_gpus(std::string_view program, std::string_view name, std::span<const IcdDevice> flat,
                bool environment, std::string_view why, std::ostream& out, std::ostream& err) {
    if (!any_readable(flat)) {
        return refuse_no_device(program, flat, why, err);
    }
    const int chosen = name.empty() ? default_device(flat) : match_device(flat, name);
    if (!name.empty() && chosen < 0) {
        err << program << ": no Vulkan driver exposes a device matching '" << name
            << "'; available:";
        for (const IcdDevice& d : flat) {
            err << " '" << d.name << "'";
        }
        err << '\n';
        return 4;
    }
    out << "The Vulkan devices this machine's loader knows. The indented --gpu line under each is "
           "the argument that picks it: paste it after protekt-game.\n";
    bool pins = false;
    for (std::size_t i = 0; i < flat.size(); ++i) {
        const IcdDevice& d = flat[i];
        if (!d.readable) {
            out << "  UNREADABLE  ["
                << (d.icd.empty() ? "loader default" : fs::path(d.icd).filename().string()) << ": "
                << d.why << "]\n";
            continue;
        }
        out << (static_cast<int>(i) == chosen ? "* " : "  ") << d.name << "  [driver "
            << (d.driver.empty() ? "?" : d.driver) << ", " << (d.discrete ? "discrete" : "other")
            << ", " << (d.icd.empty() ? "loader default" : fs::path(d.icd).filename().string())
            << "]\n";
        pins = print_paste_lines(flat, i, out) || pins;
    }
    out << "* = the device " << (name.empty() ? "a run with no --gpu" : "this --gpu")
        << " picks; whether it can PRESENT is unknown until a window opens, and none was made "
           "here\n";
    if (pins) {
        out << "A VK_ICD_FILENAMES=... line is a whole command: it pins the DRIVER and outranks "
               "--gpu, whose name then chooses only among that driver's devices.\n";
    }
    if (environment) {
        out << "note: VK_ICD_FILENAMES / VK_DRIVER_FILES is set and wins over --gpu's driver "
               "choice\n";
    }
    out << "presentation: try --gpu check NAME (protekt-game's): it opens a hidden window on that "
           "device and says whether it can present\n";
    return 0;
}

int report_check(const PresentCheck& check, bool draws, std::ostream& out) {
    if (check.ok) {
        out << "OK: " << check.device << " can present\n";
        return 0;
    }
    out << "FAILED: " << check.device << ": " << check.why << '\n';
    if (check.display && draws) {
        out << "It draws without a window, so what fails is presenting to this desktop: try "
            << (check.video_driver == "x11"
                    ? "another --gpu (--gpu list shows them)"
                    : "SDL_VIDEO_DRIVER=x11 before the command (an X11 client), or another --gpu")
            << '\n';
    }
    return 4;
}

#ifdef PROTEKT_HAVE_WINDOW
namespace {

/// A driver may compile every shader anew, on a machine that is busy.
constexpr int kCheckPatienceMs = 60'000;

/// `check_present` in a child process.
PresentCheck check_present_isolated(const std::string& name) {
    PresentCheck check;
    std::string output;
    // Fields: ok, display, device, video driver, why; a line each.
    const std::string failure = run_isolated(
        [&name] {
            const PresentCheck found = check_present(name);
            return std::string(found.ok ? "1" : "0") + "\n" + (found.display ? "1" : "0") + "\n"
                   + clean(found.device) + "\n" + clean(found.video_driver) + "\n"
                   + clean(found.why) + "\n";
        },
        output, kCheckPatienceMs);
    if (!failure.empty()) {
        check.display = true; // a machine with none is told so by SDL, which does not die of it
        check.video_driver = env_or_empty("SDL_VIDEO_DRIVER"); // it did not live to say
        check.why = "the driver failed: " + failure;
        return check;
    }
    std::istringstream in(output);
    std::string ok;
    std::string display;
    std::getline(in, ok);
    std::getline(in, display);
    std::getline(in, check.device);
    std::getline(in, check.video_driver);
    std::getline(in, check.why);
    check.ok = ok == "1";
    check.display = display == "1";
    // Every refusal ends in one standing hint for all of them; the check gives advice of its own.
    const std::string hint = " (" + std::string(vk_device_hint()) + ")";
    if (const std::size_t at = check.why.find(hint); at != std::string::npos) {
        check.why.erase(at, hint.size());
    }
    return check;
}

/// Whether the device makes a renderer with no window: in a child process too.
bool draws_without_a_window(const std::string& name) {
    std::string output;
    const std::string failure = run_isolated(
        [&name]() -> std::string {
            CreateOptions options;
            options.device_name = name;
            std::string why;
            return create(options, why) != nullptr ? "1" : "0";
        },
        output, kCheckPatienceMs);
    return failure.empty() && output == "1";
}

} // namespace
#endif

int check_gpu(std::string_view program, std::string_view name, std::ostream& out,
              std::ostream& err) {
    std::string why;
    const std::vector<IcdDevice> flat = known_devices(why);
    if (!any_readable(flat)) {
        return refuse_no_device(program, flat, why, err);
    }
    const int chosen = name.empty() ? default_device(flat) : match_device(flat, name);
    if (chosen < 0) {
        err << program << ": --gpu check: no Vulkan device matches '" << name << "'; there are:";
        for (const IcdDevice& d : flat) {
            if (d.readable) {
                err << " '" << d.name << "'";
            }
        }
        err << '\n';
        return 2;
    }
#ifdef PROTEKT_HAVE_WINDOW
    const std::string asked{name}; // as it was given: it must mean what it means to a game
    PresentCheck check = check_present_isolated(asked);
    if (!check.ok) {
        check.device = flat.at(static_cast<std::size_t>(chosen)).name;
    }
    return report_check(check, !check.ok && check.display && draws_without_a_window(asked), out);
#else
    (void)out;
    err << program << ": --gpu check: this build has no window to present in\n";
    return 4;
#endif
}

} // namespace protekt::render

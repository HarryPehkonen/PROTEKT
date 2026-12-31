// The window: SDL's half of it. The hands, the size, the pointer, and a surface to draw on.
//
// This translation unit is the only one in the library that includes <SDL3/SDL.h>.
//
// ONE DEVICE, AND IT IS NOT HERE (G182). Everything of Vulkan -- the instance, the device, the
// swapchain, every barrier and semaphore -- belongs to the renderer (renderer.cpp), which draws
// straight into the swapchain image and presents it. Until G182 this file had a device of its own
// and each frame travelled from the renderer's to it THROUGH THE HOST: a readback, a red-blue swap
// and an upload, most of a 100 ms frame on the play machine (docs/FRAMECOST.md). What that design
// was for still holds: there is one place that draws geometry, the same `render_frame` the headless
// suite tests, and a captured window frame is byte for byte the headless one (test_window.cpp now
// checks what used to be true by construction).
#include "protekt/render/window.hpp"
#include "protekt/render/vulkan_report.hpp"

#include "surface.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace protekt::render {

namespace {

/// SDL is process-wide, so its lifetime is refcounted rather than owned by any one window.
class SdlLifetime {
public:
    SdlLifetime() noexcept : active_(SDL_Init(SDL_INIT_VIDEO)) {}
    ~SdlLifetime() {
        if (active_) {
            SDL_Quit();
        }
    }
    SdlLifetime(const SdlLifetime&) = delete;
    SdlLifetime& operator=(const SdlLifetime&) = delete;
    SdlLifetime(SdlLifetime&&) = delete;
    SdlLifetime& operator=(SdlLifetime&&) = delete;
    [[nodiscard]] bool active() const noexcept { return active_; }

private:
    bool active_{false};
};

class SdlWindow final : public Window {
public:
    SdlWindow() = default;
    ~SdlWindow() override { destroy(); }
    SdlWindow(const SdlWindow&) = delete;
    SdlWindow& operator=(const SdlWindow&) = delete;
    SdlWindow(SdlWindow&&) = delete;
    SdlWindow& operator=(SdlWindow&&) = delete;

    bool init(const WindowOptions& options, std::string& error);
    [[nodiscard]] bool pump_events() override;
    [[nodiscard]] const input::InputFrame& input() const noexcept override { return input_; }
    [[nodiscard]] game::Extent extent() const noexcept override { return extent_; }
    [[nodiscard]] std::string_view device_name() const noexcept override {
        return renderer_ != nullptr ? renderer_->device_name() : std::string_view{};
    }
    void present(const game::Scene& scene, bool readback) override;
    [[nodiscard]] game::Extent toggle_fullscreen() override;
    [[nodiscard]] std::vector<std::uint8_t> capture() const override { return last_frame_; }
    [[nodiscard]] const FrameStats& last_stats() const noexcept override { return last_stats_; }
    [[nodiscard]] std::uint32_t validation_errors() const noexcept override {
        return renderer_ != nullptr ? renderer_->validation_errors() : 0U;
    }

private:
    void destroy();
    /// What the renderer needs of this window: its extensions, its surface, its size.
    [[nodiscard]] bool surface_source(SurfaceSource& source, std::string& error);
    /// The size in pixels SDL gives the window now; the last known one when it gives none.
    [[nodiscard]] game::Extent pixel_size() const;

    SdlLifetime sdl_{};
    SDL_Window* window_{nullptr};
    std::unique_ptr<Renderer> renderer_{}; ///< goes before `window_`, whose surface it holds
    game::Extent extent_{};
    std::vector<std::uint8_t> last_frame_{};
    FrameStats last_stats_{};
    float wheel_remainder_{};   ///< the part of a smooth scroll that is not yet a whole notch
    input::InputFrame input_{}; ///< what the user did this frame, cleared by pump_events
    bool fullscreen_{false};
};

bool SdlWindow::init(const WindowOptions& options, std::string& error) {
    if (options.extent.width == 0 || options.extent.height == 0) {
        error = "refusing to create a window with an empty extent";
        return false;
    }
    extent_ = options.extent;

    if (!sdl_.active()) {
        error = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    window_ = SDL_CreateWindow(options.title.c_str(), static_cast<int>(options.extent.width),
                               static_cast<int>(options.extent.height),
                               SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE
                                   | (options.hidden ? SDL_WINDOW_HIDDEN : 0));
    if (window_ == nullptr) {
        error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        return false;
    }
    if (options.fullscreen) {
        fullscreen_ = true;
        SDL_SetWindowFullscreenMode(window_,
                                    nullptr); // desktop fullscreen: borderless, never exclusive
        SDL_SetWindowFullscreen(window_, true);
        extent_ = pixel_size();
    }
    // The pointer is captured for look from the first frame: relative mode hides the cursor and
    // reports only movement. It is released before the window goes (see the teardown), so the user
    // gets their cursor back.
    if (!options.hidden) {
        SDL_SetWindowRelativeMouseMode(window_, true);
    }
    // A driver that dies (rather than answers) in any of these leaves no VkResult to read; the
    // guard turns the silence into a sentence naming the stage, and the core dump is kept.
    const StartupCrashReport crash_report("choosing the driver for --gpu");
    SurfaceSource source;
    if (!surface_source(source, error)) {
        return false;
    }
    CreateOptions create;
    create.device_name = options.device_name;
    create.validation = options.validation;
    create.extent = extent_;
    create.atlas_rgba = options.atlas_rgba;
    create.atlas_side = options.atlas_side;
    create.fxaa = options.fxaa;
    renderer_ = create_on_surface(create, std::move(source), error);
    if (renderer_ == nullptr) {
        return false;
    }
    extent_ = renderer_->extent(); // a surface may have a size of its own
    return true;
}

bool SdlWindow::surface_source(SurfaceSource& source, std::string& error) {
    std::uint32_t count = 0;
    char const* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (names == nullptr || count == 0) {
        error = std::string("SDL_Vulkan_GetInstanceExtensions failed: ") + SDL_GetError();
        return false;
    }
    const std::span<char const* const> extensions{names, count};
    source.instance_extensions.assign(extensions.begin(), extensions.end());
    source.create = [this](VkInstance instance, std::string& why) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(window_, instance, nullptr, &surface)) {
            why = std::string("SDL_Vulkan_CreateSurface failed: ") + SDL_GetError() + " ("
                  + std::string(vk_device_hint()) + ")";
            return VkSurfaceKHR{VK_NULL_HANDLE};
        }
        return surface;
    };
    source.destroy = [](VkInstance instance, VkSurfaceKHR surface) {
        SDL_Vulkan_DestroySurface(instance, surface, nullptr);
    };
    // The window's pixel size is the authority when the surface lets us choose; a compositor under
    // Wayland or a HiDPI scale can otherwise disagree with what we asked for.
    source.pixel_size = [this] { return pixel_size(); };
    return true;
}

game::Extent SdlWindow::pixel_size() const {
    int width = 0;
    int height = 0;
    if (SDL_GetWindowSizeInPixels(window_, &width, &height) && width > 0 && height > 0) {
        return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
    }
    return extent_;
}

bool SdlWindow::pump_events() {
    input_.clear();
    // SDL reports mouse positions in WINDOW coordinates; the framebuffer is in pixels. On a HiDPI
    // display the two differ, so scale by pixels-per-window-unit before anything leaves this file.
    int window_w = 0;
    int window_h = 0;
    SDL_GetWindowSize(window_, &window_w, &window_h);
    const float scale_x
        = window_w > 0 ? static_cast<float>(extent_.width) / static_cast<float>(window_w) : 1.0F;
    const float scale_y
        = window_h > 0 ? static_cast<float>(extent_.height) / static_cast<float>(window_h) : 1.0F;
    const auto set_cursor = [this](float window_x, float window_y, float sx, float sy) {
        input_.cursor_x = static_cast<int>(std::floor(window_x * sx));
        input_.cursor_y = static_cast<int>(std::floor(window_y * sy));
        input_.cursor_known = true;
    };
    const auto button_of = [](std::uint8_t button) {
        switch (button) {
        case SDL_BUTTON_RIGHT:
            return input::MouseButton::Right;
        case SDL_BUTTON_MIDDLE:
            return input::MouseButton::Middle;
        default:
            return input::MouseButton::Left;
        }
    };

    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_EVENT_QUIT:
            input_.quit = true;
            return false;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            input_.clicks.push_back(input::Click{
                static_cast<int>(std::floor(event.button.x * scale_x)),
                static_cast<int>(std::floor(event.button.y * scale_y)),
                button_of(event.button.button), event.type == SDL_EVENT_MOUSE_BUTTON_DOWN,
                (SDL_GetModState() & SDL_KMOD_SHIFT) != 0,
                (SDL_GetModState() & SDL_KMOD_CTRL) != 0});
            set_cursor(event.button.x, event.button.y, scale_x, scale_y);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            input_.add_motion(event.motion.xrel * scale_x, event.motion.yrel * scale_y);
            // Absolute, and in the same framebuffer pixels a click uses: the reticle is placed by
            // the same ray a click is picked with, so the two must agree about where the pointer
            // is.
            set_cursor(event.motion.x, event.motion.y, scale_x, scale_y);
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            // Whole notches only: the remainder of a smooth scroll waits for the next event, and
            // a notch is never counted twice.
            wheel_remainder_ += event.wheel.y;
            input_.wheel += static_cast<int>(wheel_remainder_);
            wheel_remainder_ -= std::trunc(wheel_remainder_);
            break;
        case SDL_EVENT_KEY_UP:
            input_.keys.push_back(input::KeyEvent{static_cast<std::int32_t>(event.key.scancode),
                                                  false, (event.key.mod & SDL_KMOD_SHIFT) != 0});
            break;
        case SDL_EVENT_KEY_DOWN:
            // Escape is reported like any other key and NOT handled here: the window does not know
            // what Escape means to the game (deselect), and a player who pressed it to clear a
            // selection must not lose the battle.
            input_.keys.push_back(input::KeyEvent{
                static_cast<std::int32_t>(event.key.scancode), true,
                (event.key.mod & SDL_KMOD_SHIFT) != 0, (event.key.mod & SDL_KMOD_CTRL) != 0,
                (event.key.mod & SDL_KMOD_ALT) != 0, event.key.repeat});
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_RESIZED:
            extent_ = pixel_size(); // the swapchain follows on the next present
            break;
        default:
            break;
        }
    }
    return true;
}

game::Extent SdlWindow::toggle_fullscreen() {
    fullscreen_ = !fullscreen_;
    // Desktop fullscreen: a null fullscreen MODE is SDL3's "borderless, my current display's size".
    SDL_SetWindowFullscreenMode(window_, nullptr);
    SDL_SetWindowFullscreen(window_, fullscreen_);
    extent_ = pixel_size(); // the swapchain follows on the next present
    return extent_;
}

void SdlWindow::present(const game::Scene& scene, bool readback) {
    FrameRequest request;
    request.extent = extent_;
    request.scene = &scene;
    request.readback = readback;
    last_frame_ = renderer_->render(request, last_stats_); // draws it AND shows it: surface.hpp
    extent_ = renderer_->extent();
}

void SdlWindow::destroy() {
    renderer_.reset(); // the surface is on this window
    if (window_ != nullptr) {
        SDL_SetWindowRelativeMouseMode(window_, false);
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
}

} // namespace

std::unique_ptr<Window> Window::create(const WindowOptions& options, std::string& error) {
    std::unique_ptr<SdlWindow> window(new (std::nothrow) SdlWindow());
    if (window == nullptr) {
        error = "out of memory creating the window";
        return nullptr;
    }
    if (!window->init(options, error)) {
        return nullptr;
    }
    return window;
}

PresentCheck check_present(const std::string& device_name) {
    PresentCheck check;
    check.device = device_name;
    const SdlLifetime sdl; // outlives the window, so that the video driver can still be named
    if (!sdl.active()) {
        check.why = std::string("SDL_Init failed: ") + SDL_GetError();
        return check;
    }
    if (const char* driver = SDL_GetCurrentVideoDriver(); driver != nullptr) {
        check.video_driver = driver;
    }
    WindowOptions options;
    options.device_name = device_name;
    options.hidden = true;
    const std::unique_ptr<Window> window = Window::create(options, check.why);
    check.ok = window != nullptr;
    check.display = check.ok || !check.why.starts_with("SDL_CreateWindow");
    if (check.ok) {
        check.device = window->device_name();
    }
    return check;
}

} // namespace protekt::render

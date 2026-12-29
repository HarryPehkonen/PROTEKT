// G182: A PRESENTED FRAME DOES NOT CROSS THE CPU. The window with a real swapchain, in the suite.
//
// The gate box has no display, but SDL's "offscreen" video driver makes a Vulkan surface with none
// (VK_EXT_headless_surface), and a swapchain over it goes through the same acquire, layouts,
// semaphores and present as one on a desktop. What it cannot show is a compositor: whether a person
// SEES the frame is still verified on a machine with a screen.
//
// A frame read back from a window is copied out of the swapchain image itself, so "the captured
// frame" below is the image that was handed to the display and not a second render of it.
#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/game.hpp"
#include "protekt/app/game_presenter.hpp"
#include "protekt/game/png.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/render/renderer.hpp"
#include "protekt/render/window.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

namespace fs = std::filesystem;
namespace game = protekt::game;
namespace sim = protekt::sim;
using protekt::app::GamePresenter;
using protekt::app::PresenterOptions;
using protekt::game::Extent;
using protekt::render::Window;
using protekt::render::WindowOptions;

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

constexpr const char* kDriverVariable = "SDL_VIDEO_DRIVER";
constexpr Extent kSmall{320, 200};

/// Every window of this suite is opened on SDL's offscreen driver, whatever display the machine
/// has: a test must not put a window on somebody's desk.
class WindowTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (kUnderThreadSanitizer) {
            GTEST_SKIP() << "skipped under ThreadSanitizer: the Vulkan driver (lavapipe) races "
                            "inside itself and cannot be instrumented; see docs/PLAN.md";
        }
        if (const char* before = std::getenv(kDriverVariable); before != nullptr) {
            before_ = before;
        }
        choose_driver("offscreen");
        WindowOptions options;
        options.extent = kSmall;
        std::string error;
        if (Window::create(options, error) == nullptr) {
            // A machine whose driver has no headless surface has nothing to test. The gate box's
            // has one, so there a skip would be these tests quietly switched off.
            std::string none;
            const std::vector<protekt::render::DeviceInfo> devices = protekt::render::devices(none);
            const bool gate = !devices.empty() && devices.front().cpu;
            ASSERT_FALSE(gate) << "llvmpipe can present offscreen, and did not: " << error;
            GTEST_SKIP() << "no window can be opened here, not even an offscreen one: " << error;
        }
    }
    void TearDown() override { choose_driver(before_ ? before_->c_str() : nullptr); }

private:
    /// Told twice. SDL reads the process's environment ONCE, at its first use, and an audio test
    /// may have been that; and it forgets its own copy when the last window closes.
    static void choose_driver(const char* name) {
        SDL_Environment* sdl = SDL_GetEnvironment();
        if (name != nullptr) {
            EXPECT_EQ(::setenv(kDriverVariable, name, 1), 0);
            EXPECT_TRUE(SDL_SetEnvironmentVariable(sdl, kDriverVariable, name, true));
        } else {
            EXPECT_EQ(::unsetenv(kDriverVariable), 0);
            EXPECT_TRUE(SDL_UnsetEnvironmentVariable(sdl, kDriverVariable));
        }
    }

    std::optional<std::string> before_;
};

std::unique_ptr<GamePresenter> presenter_of(bool headless, Extent extent) {
    PresenterOptions options;
    options.extent = extent;
    options.headless = headless;
    std::ostringstream out;
    std::ostringstream err;
    std::unique_ptr<GamePresenter> presenter = GamePresenter::create(options, out, err);
    EXPECT_NE(presenter, nullptr) << err.str();
    return presenter;
}

/// The default battle at `tick`, looked at from above, HUD and all.
game::Scene battle(Extent extent, int ticks) {
    sim::Sim world = sim::Sim::create(sim::skirmish(42, sim::default_data()));
    for (int i = 0; i < ticks; ++i) {
        world.step();
    }
    game::SceneOptions o;
    o.seed = 42;
    o.extent = extent;
    o.radius_tiles = 14;
    o.camera.x = 60.5F * game::kMetresPerTile;
    o.camera.z = 70.5F * game::kMetresPerTile;
    o.camera.y = 8.0F;
    o.camera.pitch = -0.7F;
    return game::build_scene(world, o, {});
}

std::vector<std::uint8_t> headless_pixels(const game::Scene& scene, Extent extent) {
    const auto presenter = presenter_of(true, extent);
    if (presenter == nullptr) {
        return {};
    }
    presenter->request_pixels();
    EXPECT_TRUE(presenter->present(scene, 0, 0));
    return presenter->finish();
}

/// Resizes the one open window the way a person does, and lets the presenter hear of it.
void resize_window(GamePresenter& presenter, Extent extent) {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    ASSERT_NE(windows, nullptr);
    ASSERT_EQ(count, 1);
    ASSERT_TRUE(SDL_SetWindowSize(*windows, static_cast<int>(extent.width),
                                  static_cast<int>(extent.height)));
    SDL_free(static_cast<void*>(windows));
    protekt::input::InputFrame hands{};
    ASSERT_TRUE(presenter.poll(hands, false));
    const Extent now = presenter.follow(hands);
    ASSERT_EQ(now.width, extent.width);
    ASSERT_EQ(now.height, extent.height);
}

TEST_F(WindowTest, APresentedFrameNobodyAskedPixelsOfIsNeverReadBack) {
    const auto window = presenter_of(false, kSmall);
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(window->windowed());
    const game::Scene scene = battle(kSmall, 0);
    for (std::uint32_t frame = 0; frame < 5; ++frame) {
        ASSERT_TRUE(window->present(scene, 0, frame));
        const protekt::render::FrameStats& stats = window->last_stats();
        EXPECT_TRUE(stats.completed) << "frame " << frame;
        EXPECT_EQ(stats.readback_copies, 0U) << "frame " << frame << " was copied to the host";
        EXPECT_EQ(stats.times.readback_ms, 0.0) << "frame " << frame;
        EXPECT_EQ(stats.times.blit_ms, 0.0) << "frame " << frame << " was uploaded again";
    }
    EXPECT_TRUE(window->finish().empty()) << "nobody asked for pixels, so none were kept";
}

TEST_F(WindowTest, TheFrameAskedForIsReadBackAndTheOnesRoundItAreNot) {
    const auto window = presenter_of(false, kSmall);
    ASSERT_NE(window, nullptr);
    const game::Scene scene = battle(kSmall, 0);
    ASSERT_TRUE(window->present(scene, 0, 0));
    window->request_pixels();
    ASSERT_TRUE(window->present(scene, 0, 1));
    EXPECT_EQ(window->last_stats().readback_copies, 1U);
    EXPECT_EQ(window->finish().size(), std::size_t{kSmall.width} * kSmall.height * 4U);
    ASSERT_TRUE(window->present(scene, 0, 2));
    EXPECT_EQ(window->last_stats().readback_copies, 0U) << "the ask was for ONE frame";
}

TEST_F(WindowTest, ThePresentedImageIsTheHeadlessImageByteForByte) {
    const auto window = presenter_of(false, kSmall);
    ASSERT_NE(window, nullptr);
    for (const int ticks : {0, 60}) {
        const game::Scene scene = battle(kSmall, ticks);
        // Frames before it, so the image asked for is not the first use of a swapchain image.
        for (std::uint32_t frame = 0; frame < 4; ++frame) {
            ASSERT_TRUE(window->present(scene, 0, frame));
        }
        window->request_pixels();
        ASSERT_TRUE(window->present(scene, 0, 4));
        const std::vector<std::uint8_t> shown = window->finish();
        ASSERT_EQ(shown.size(), std::size_t{kSmall.width} * kSmall.height * 4U);
        EXPECT_TRUE(shown == headless_pixels(scene, kSmall))
            << "tick " << ticks << ": the window and the headless renderer drew different bytes";
    }
}

/// THE GOLDEN: four flat quadrants, red and green over blue and yellow, 64x48. It was written from
/// that sentence (not rendered), has no edge inside a pixel, no light and no filter, so any
/// conforming device draws exactly it. A swapchain whose red and blue are exchanged cannot.
TEST_F(WindowTest, ThePresentedImageIsTheRecordedPicture) {
    std::vector<std::uint8_t> recorded;
    Extent extent{};
    ASSERT_TRUE(game::read_png_rgba(fs::path{PROTEKT_SOURCE_DIR} / "tests/data/g182/quadrants.png",
                                    recorded, extent.width, extent.height));
    game::Scene scene;
    scene.view_projection = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    scene.world_vertex_count = 0; // drawn as the HUD: no fog, no filter, straight onto the frame
    const auto quad = [&scene](float x, float y, std::array<float, 3> colour) {
        for (const auto& [dx, dy] : std::array<std::array<float, 2>, 6>{
                 {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}}}) {
            game::SceneVertex v;
            v.position = {x + dx, y + dy, 0.5F};
            v.colour = colour;
            scene.vertices.push_back(v);
        }
    };
    quad(-1, -1, {1, 0, 0});
    quad(0, -1, {0, 1, 0});
    quad(-1, 0, {0, 0, 1});
    quad(0, 0, {1, 1, 0});

    WindowOptions options;
    options.extent = extent;
    std::string error;
    const std::unique_ptr<Window> window = Window::create(options, error);
    ASSERT_NE(window, nullptr) << error;
    window->present(scene, true);
    EXPECT_TRUE(window->capture() == recorded);
    EXPECT_EQ(window->validation_errors(), 0U);
}

TEST_F(WindowTest, AResizedWindowStillPresentsAndTheFrameFillsIt) {
    const auto window = presenter_of(false, kSmall);
    ASSERT_NE(window, nullptr);
    const game::Scene before = battle(kSmall, 0);
    ASSERT_TRUE(window->present(before, 0, 0));
    std::uint32_t frame = 0;
    for (const Extent extent : {Extent{400, 304}, Extent{200, 120}, kSmall}) {
        ASSERT_NO_FATAL_FAILURE(resize_window(*window, extent));
        const game::Scene scene = battle(extent, 0);
        ASSERT_TRUE(window->present(scene, 0, ++frame));
        EXPECT_TRUE(window->last_stats().completed);
        EXPECT_GT(window->last_stats().times.resize_ms, 0.0) << "the swapchain was rebuilt";
        window->request_pixels();
        ASSERT_TRUE(window->present(scene, 0, ++frame));
        EXPECT_EQ(window->last_stats().times.resize_ms, 0.0) << "once, not on every frame";
        EXPECT_TRUE(window->finish() == headless_pixels(scene, extent))
            << extent.width << 'x' << extent.height;
    }
}

TEST_F(WindowTest, TheValidationLayerFindsNothingInPresentsCapturesAndAFullScreenSwitch) {
    WindowOptions options;
    options.extent = kSmall;
    std::string error;
    const std::unique_ptr<Window> window = Window::create(options, error);
    ASSERT_NE(window, nullptr) << error;
    for (int round = 0; round < 3; ++round) {
        const game::Scene scene = battle(window->extent(), 0);
        for (int frame = 0; frame < 4; ++frame) {
            window->present(scene, frame == 2);
            EXPECT_TRUE(window->last_stats().completed);
        }
        (void)window->toggle_fullscreen();
        (void)window->pump_events();
    }
    EXPECT_EQ(window->validation_errors(), 0U);
}

TEST_F(WindowTest, TheNamedDeviceIsTheOneTheWindowPresentsOn) {
    std::string error;
    const std::vector<protekt::render::DeviceInfo> devices = protekt::render::devices(error);
    ASSERT_FALSE(devices.empty()) << error;
    WindowOptions options;
    options.extent = kSmall;
    options.device_name = devices.back().name;
    {
        const std::unique_ptr<Window> window = Window::create(options, error);
        ASSERT_NE(window, nullptr) << error;
        EXPECT_EQ(window->device_name(), devices.back().name);
    }

    options.device_name = "no-such-gpu-anywhere";
    EXPECT_EQ(Window::create(options, error), nullptr);
    EXPECT_NE(error.find("no-such-gpu-anywhere"), std::string::npos) << error;
}

/// A windowed run with `--capture` and no `--frames` ends when the player says so, and the frame it
/// writes is the last one he saw. Nobody can know beforehand which that is.
TEST_F(WindowTest, ACaptureOfAGameQuitByHandIsStillWritten) {
    const std::string file = (fs::temp_directory_path() / "protekt_g182_quit.ppm").string();
    fs::remove(file);
    const std::vector<std::string_view> args{"--no-sound", "--width",   "64", "--height",
                                             "48",         "--frames",  "0",  "--slow-frame-ms",
                                             "0",          "--capture", file};
    std::ostringstream out;
    std::ostringstream err;
    const int code = protekt::app::run_game_cli(
        args, out, err, [](std::uint32_t frame, protekt::input::InputFrame& hands) {
            if (frame == 3) {
                protekt::input::KeyEvent quit{};
                quit.scancode = protekt::input::kKeyQ;
                quit.pressed = true;
                quit.ctrl = true;
                hands.keys.push_back(quit);
            }
        });
    EXPECT_EQ(code, 0) << err.str();
    EXPECT_TRUE(fs::exists(file)) << out.str() << err.str();
    fs::remove(file);
}

} // namespace

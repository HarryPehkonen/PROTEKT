#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "protekt/input/input.hpp"
#include "protekt/render/icd.hpp"
#include "protekt/render/renderer.hpp"

/// The window, and the swapchain behind it.
///
/// Tested with a real swapchain and no display, over SDL's "offscreen" driver (test_window.cpp).
/// What no test here can show is a compositor putting the frame in front of a person.
///
/// The game loop does not know which presenter it has. That is the point: the same loop runs
/// against `Renderer` (offscreen, on the gate box, in the suite) and against this (on a GPU,
/// with a swapchain).
namespace protekt::render {

struct WindowOptions {
    std::string title{"PROTEKT"};
    game::Extent extent{1280, 720};
    std::string device_name;
    bool validation{true};
    /// Start in desktop fullscreen. A command-line flag rather than only a key, because that is
    /// what makes a full-screen frame reproducible on a machine nobody is sitting at.
    bool fullscreen{false};
    /// Never shown, and the pointer is left alone: a window opened to learn whether one can be.
    bool hidden{false};
    /// The renderer's FXAA pass, as in `CreateOptions::fxaa`.
    bool fxaa{true};
    /// The scene texture, as in `CreateOptions`: RGBA8, `atlas_side` squared; empty keeps white.
    std::vector<std::uint8_t> atlas_rgba;
    std::uint32_t atlas_side{0};
};

class Window {
public:
    Window() = default;
    virtual ~Window() = default;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    /// Never throws. No display, no SDL, no surface support: nullptr and a reason.
    [[nodiscard]] static std::unique_ptr<Window> create(const WindowOptions& options,
                                                        std::string& error);

    /// Pump the event queue. Returns false once the user has asked to close the window.
    ///
    /// Everything the user did lands in `input()`. The frame is CLEARED as the queue is pumped, so
    /// a caller sees each event exactly once and does not have to remember what it already handled.
    virtual bool pump_events() = 0;

    /// What the user did since the last pump. Window-free by type: the game loop consumes this and
    /// the suite constructs the same struct by hand, which is why the picking can be tested with no
    /// display.
    [[nodiscard]] virtual const input::InputFrame& input() const noexcept = 0;

    [[nodiscard]] virtual game::Extent extent() const noexcept = 0;
    [[nodiscard]] virtual std::string_view device_name() const noexcept = 0;

    /// Draw one scene into the swapchain and present it. A window whose extent changed is resized
    /// here. The frame stays on the GPU; `readback` also copies it out, for `capture`.
    virtual void present(const game::Scene& scene, bool readback = false) = 0;

    /// G54: what the last `present` measured (`FrameStats::times`, with `resize_ms`, `acquire_ms`
    /// and `show_ms`). A measurement only; nothing reads it to decide anything.
    [[nodiscard]] virtual const FrameStats& last_stats() const noexcept = 0;

    /// Ask for full screen, or leave it, and report the pixel extent the window has afterwards.
    ///
    /// DESKTOP fullscreen (borderless), never exclusive: `Alt+Tab` and the desktop shortcuts keep
    /// working, and a game that has captured the pointer can still be killed from the window
    /// manager. The extent is returned rather than left to the resize event because the caller's
    /// projection has to know the new shape in the SAME frame -- a full-screen frame is not
    /// 1280x720.
    [[nodiscard]] virtual game::Extent toggle_fullscreen() = 0;

    /// The frame that was last presented, if it was presented with `readback`, else empty: RGBA8,
    /// row-major, top-left first. It is copied out of the image that was shown, so what you see is
    /// what is proved.
    [[nodiscard]] virtual std::vector<std::uint8_t> capture() const = 0;

    [[nodiscard]] virtual std::uint32_t validation_errors() const noexcept = 0;
};

/// G192: opens a hidden window on `device_name` (empty: the default device) and closes it again. A
/// window is not made without its swapchain, so one that opened can present. Nothing is presented.
[[nodiscard]] PresentCheck check_present(const std::string& device_name);

} // namespace protekt::render

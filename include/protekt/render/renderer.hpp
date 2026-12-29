#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/game/scene_data.hpp"
#include "protekt/sim/sim.hpp"

/// The renderer, as a client of the simulation.
///
/// This header is the WHOLE contract between the game and the GPU. Nothing below it may leak a
/// Vulkan type: the sim must stay buildable, testable and reviewable on a machine with no Vulkan
/// driver at all, and another backend must be addable later without touching a caller.
/// `src/render/` is the only place in this project that includes <vulkan/...>.
namespace protekt::render {

/// One physical device, described in terms a game cares about rather than Vulkan enums.
struct DeviceInfo {
    std::string name;
    std::uint32_t vendor_id{};
    std::uint32_t device_id{};
    /// Packed as Vulkan packs it: major << 22 | minor << 12 | patch.
    std::uint32_t api_version{};
    bool discrete{};
    bool integrated{};
    bool cpu{};
};

/// What to draw. With `scene == nullptr` the renderer draws the built-in test scene M3a shipped
/// (one ground plane and one unit box, coloured from `seed`); with a scene, that scene.
struct FrameRequest {
    game::Extent extent{};
    std::uint64_t seed{};
    sim::Tick tick{};
    const game::Scene* scene{};
    /// N12: whether anyone will LOOK at the frame. True (the default) copies the finished image
    /// into host memory and returns it, exactly as before; false records no copy, waits on none,
    /// and returns an empty vector -- `FrameStats::completed` then says the frame still rendered.
    /// Set false only by a caller that discards the pixels: the game without `--capture`, headless
    /// or (G182) in a window, whose frame reaches the screen without leaving the GPU.
    bool readback{true};
    /// G47a: ask the GPU to time its own passes (`FrameTimes::gpu_*`). A measurement only: it adds
    /// five timestamp writes and one query read-back to the frame, so a caller that is not
    /// measuring leaves it false and the recorded commands are exactly what they were.
    bool gpu_timestamps{false};
};

/// N11: where `Renderer::render`'s wall-clock time went, in milliseconds, measured inside the call.
/// A measurement only: nothing reads it to decide anything.
///   upload    growing the vertex buffer if it was too small, then the memcpy into it
///   record    building the command buffer (host side, nothing has run on the GPU yet)
///   submit    `vkQueueSubmit`
///   wait      `vkWaitForFences`: the GPU executing the frame (both passes, the filter, the copy of
///             the image into the readback buffer) plus whatever latency the driver adds
///   readback  allocating the result vector and copying the frame out of the mapped buffer
/// A window's renderer (G182) also waits for a swapchain image before `record` (`acquire_ms`) and
/// presents it after `readback` (`show_ms`). Headless there is no swapchain and both are 0.
struct FrameTimes {
    double upload_ms{};
    double record_ms{};
    double submit_ms{};
    double wait_ms{};
    double readback_ms{};
    bool vertex_buffer_grew{};
    std::uint64_t uploaded_bytes{};
    /// G47a: THE GPU'S OWN CLOCK, by pass, in milliseconds -- filled only when the request set
    /// `gpu_timestamps` and the queue can write timestamps (`gpu_valid`). `world` is the first
    /// pass (clear colour and depth, then the world's one draw), `filter` the full-screen FXAA
    /// pass, `hud` the HUD pass, `copy` the image-to-buffer copy (0 with no readback). They sum to
    /// the GPU's busy time on ITS clock. `wait_ms` is the HOST's clock around the fence: the two
    /// are different spans on different clocks and neither bounds the other (G48).
    /// G54: what the frame did that later frames do not -- `setup_ms` is the (re)build of the
    /// render target (the first frame, and any frame at a new extent), inside `render` but before
    /// `upload_ms`; `resize_ms` is a window's: the swapchain and its target rebuilt after a
    /// resize. Both are 0 on a frame that did none of it.
    double setup_ms{};
    double resize_ms{};
    /// The upload of the finished frame to a SECOND device, and its copy to the swapchain. G182
    /// removed both, so nothing writes this and it is always 0; it is kept so that the slow-frame
    /// line says so in the same column that used to say 47.
    double blit_ms{};
    /// G182, a window only. `acquire_ms`: waiting for the display to give an image back.
    /// `show_ms`: `vkQueuePresentKHR`. The swapchain is FIFO, so a frame ready early waits for the
    /// screen's refresh, and that wait is in `acquire_ms`, or in `wait_ms` when the driver hands
    /// the image out before it is free, or in `show_ms`: which one is the driver's choice.
    double acquire_ms{};
    double show_ms{};
    bool gpu_valid{};
    double gpu_world_ms{};
    double gpu_filter_ms{};
    double gpu_hud_ms{};
    double gpu_copy_ms{};
};

struct FrameStats {
    std::uint32_t draw_calls{};
    std::uint32_t triangles{};
    /// N12: how many `vkCmdCopyImageToBuffer` this call recorded (0 or 1). Zero when the request
    /// asked for no readback.
    std::uint32_t readback_copies{};
    /// N12: the frame was rendered to completion (and, in a window, handed to the display). With
    /// `readback` false the returned vector is empty and this is the only way to tell that from a
    /// failure.
    bool completed{};
    /// G52a: how many lamps the shader was given (the nearest `kMaxSceneLights` of the scene's).
    std::uint32_t lamps_lit{};
    FrameTimes times{};
};

class Renderer {
public:
    Renderer() = default;
    virtual ~Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    [[nodiscard]] virtual game::Extent extent() const noexcept = 0;
    [[nodiscard]] virtual std::string_view device_name() const noexcept = 0;

    /// Renders one frame and returns RGBA8, row-major, with the top-left texel first: exactly
    /// extent().width * extent().height * 4 bytes.
    ///
    /// DETERMINISM, STATED HONESTLY: two calls with the same request on the same device and
    /// driver return identical bytes. A different device may legitimately differ by a texel on
    /// the same geometry, so an exact image hash is only meaningful on one pinned device. The
    /// suite therefore asserts structure on any device and byte equality only against a second
    /// call, never against a checked-in golden.
    virtual std::vector<std::uint8_t> render(const FrameRequest& request, FrameStats& stats) = 0;

    /// How many findings the VALIDATION LAYER has raised about this renderer's use of the API
    /// since creation -- findings with a "VUID-" id, and only those. A test asserts this stays
    /// zero: it is the cheapest correctness oracle a Vulkan renderer can have.
    ///
    /// Deliberately not a count of everything the debug messenger sees. The loader also reports
    /// ICDs it cannot load and checks the extension names in a VkDeviceCreateInfo it is about to
    /// pass on, where an implicit layer may have added an extension this code never requested --
    /// real news about the machine, and not this renderer's business. Those are printed and not
    /// counted, so a broken driver stack cannot fail a test that is about this code.
    [[nodiscard]] virtual std::uint32_t validation_errors() const noexcept = 0;
};

struct CreateOptions {
    /// Empty selects automatically: a discrete GPU if there is one, else integrated, else CPU.
    /// On a laptop with NVIDIA Optimus this matters -- the discrete GPU is NOT device 0.
    std::string device_name;
    bool validation{true};
    game::Extent extent{320, 200};
    /// The scene texture: tightly packed RGBA8, `atlas_side` x `atlas_side`. Empty (or a size that
    /// does not match) keeps the renderer's own 2x2 white texture, under which every UV is an
    /// identity. The renderer does not know what the tiles are; the game hands it pixels.
    std::vector<std::uint8_t> atlas_rgba;
    std::uint32_t atlas_side{0};
    /// Smooth the world's edges with one fullscreen FXAA-style pass (the HUD is drawn after it and
    /// is never touched). Off keeps the same passes but makes the filter an exact copy, so a frame
    /// with it off is byte-identical to a renderer that has no such pass. `--no-fxaa` clears it.
    bool fxaa{true};
};

/// Every physical device that can be enumerated. Empty when there is no loader or no driver;
/// `error` then says why. Headless needs no surface, so any renderable device qualifies.
std::vector<DeviceInfo> devices(std::string& error);

/// Returns nullptr on failure and puts a human-readable reason in `error`. Never throws: a
/// missing driver is a normal condition in this project, not an exceptional one.
std::unique_ptr<Renderer> create(const CreateOptions& options, std::string& error);

} // namespace protekt::render

#pragma once

#include <vulkan/vulkan.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "protekt/render/renderer.hpp"

/// G182: the seam between the window and the renderer, private to `src/render`.
///
/// THERE IS ONE DEVICE. The window owns the SDL window and nothing of Vulkan; the renderer owns the
/// instance, the device, the queue and the swapchain, and draws into the swapchain image itself.
/// What the renderer needs from the window is these four answers.
namespace protekt::render {

struct SurfaceSource {
    /// The instance extensions the window system wants. The strings are the window system's own.
    std::vector<const char*> instance_extensions;
    /// Makes the window's surface on the renderer's instance; VK_NULL_HANDLE with `error` set.
    std::function<VkSurfaceKHR(VkInstance instance, std::string& error)> create;
    std::function<void(VkInstance instance, VkSurfaceKHR surface)> destroy;
    /// The window's size in pixels now, for a surface that lets the swapchain choose its own.
    std::function<game::Extent()> pixel_size;
};

/// A renderer whose frames go to a window. `Renderer::render` then draws into a swapchain image and
/// presents it: `FrameStats::completed` says it was shown, the returned pixels are empty unless
/// `FrameRequest::readback` asked for them (and are then copied from the very image presented), and
/// `Renderer::extent` is the swapchain's. A request at another extent rebuilds the swapchain first.
///
/// `options.extent` is the size asked for; the surface may decide otherwise. The window must
/// outlive the renderer. nullptr and a reason in `error` on failure, as `create`.
std::unique_ptr<Renderer> create_on_surface(const CreateOptions& options, SurfaceSource source,
                                            std::string& error);

} // namespace protekt::render

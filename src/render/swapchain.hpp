#pragma once

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "protekt/game/scene_data.hpp"

/// The images a window shows, the views the renderer draws through, and the semaphores that order
/// the two. It BORROWS the renderer's device and surface and must be destroyed before them; it
/// records no command and knows nothing of what is drawn.
namespace protekt::render {

class Swapchain {
public:
    Swapchain(VkPhysicalDevice physical, VkDevice device, VkSurfaceKHR surface) noexcept
        : physical_(physical), device_(device), surface_(surface) {}
    ~Swapchain() { destroy(); }
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;
    Swapchain(Swapchain&&) = delete;
    Swapchain& operator=(Swapchain&&) = delete;

    /// Picks the images' format, once: the render passes are made for it, so it outlives a rebuild.
    [[nodiscard]] bool choose_format(std::string& error);
    [[nodiscard]] VkFormat format() const noexcept { return format_.format; }

    /// Makes the images, replacing any there were. `wanted` is used only where the surface leaves
    /// the size to us. Nothing may be in flight, and nothing may still refer to the old views.
    [[nodiscard]] bool build(game::Extent wanted, std::string& error);
    void destroy() noexcept;

    [[nodiscard]] bool ready() const noexcept { return swapchain_ != VK_NULL_HANDLE; }
    [[nodiscard]] game::Extent extent() const noexcept { return extent_; }
    [[nodiscard]] std::span<const VkImageView> views() const noexcept { return views_; }
    [[nodiscard]] VkImage image(std::uint32_t index) const { return images_.at(index); }
    /// Whether the surface lets a shown image be copied out: what a capture needs.
    [[nodiscard]] bool can_be_read() const noexcept { return can_be_read_; }

    /// Waits for an image to draw into. On success `image_ready` is signalled once it may be
    /// written, and the caller must submit work that waits on it.
    [[nodiscard]] VkResult acquire(std::uint32_t& index);
    [[nodiscard]] VkSemaphore image_ready() const noexcept { return image_ready_; }
    /// Signalled by the submit that draws image `index`, waited on by its present.
    [[nodiscard]] VkSemaphore drawn(std::uint32_t index) const { return drawn_.at(index); }
    [[nodiscard]] VkResult present(VkQueue queue, std::uint32_t index);

private:
    [[nodiscard]] bool make_semaphore(VkSemaphore& out) const;

    VkPhysicalDevice physical_;
    VkDevice device_;
    VkSurfaceKHR surface_;
    VkSurfaceFormatKHR format_{};
    VkSwapchainKHR swapchain_{};
    game::Extent extent_{};
    bool can_be_read_{false};
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    VkSemaphore image_ready_{};
    /// One an image: a semaphore may not be signalled again while a present that waits on it is
    /// still pending, and only the image's own return says that it is not.
    std::vector<VkSemaphore> drawn_;
};

} // namespace protekt::render

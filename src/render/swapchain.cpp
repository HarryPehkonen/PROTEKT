#include "swapchain.hpp"

#include "protekt/render/vulkan_report.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace protekt::render {

bool Swapchain::choose_format(std::string& error) {
    std::uint32_t count = 0;
    VkResult r = vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, nullptr);
    if (r != VK_SUCCESS || count == 0) {
        error = r != VK_SUCCESS
                    ? vk_refusal("vkGetPhysicalDeviceSurfaceFormatsKHR", r,
                                 "the driver will not list the surface's formats")
                    : "the surface offers no formats (" + std::string(vk_device_hint()) + ")";
        return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(count);
    r = vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, formats.data());
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) {
        error = vk_refusal("vkGetPhysicalDeviceSurfaceFormatsKHR", r,
                           "the driver will not list the surface's formats");
        return false;
    }
    formats.resize(count);
    // The two 8-bit orders are the same picture to the renderer, which draws in whichever the
    // surface has; anything else would change the colours, so it is refused out loud.
    const auto chosen = std::find_if(formats.begin(), formats.end(), [](const auto& candidate) {
        return (candidate.format == VK_FORMAT_B8G8R8A8_UNORM
                || candidate.format == VK_FORMAT_R8G8B8A8_UNORM)
               && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    });
    if (chosen == formats.end()) {
        error = "the surface offers neither B8G8R8A8_UNORM nor R8G8B8A8_UNORM (its first format is "
                + std::to_string(formats.front().format) + "); refusing to present wrong colours";
        return false;
    }
    format_ = *chosen;
    return true;
}

bool Swapchain::make_semaphore(VkSemaphore& out) const {
    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (vkCreateSemaphore(device_, &info, nullptr, &out) != VK_SUCCESS) {
        out = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

bool Swapchain::build(game::Extent wanted, std::string& error) {
    destroy();
    VkSurfaceCapabilitiesKHR caps{};
    if (const VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps);
        r != VK_SUCCESS) {
        error = vk_refusal("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", r,
                           "the driver will not describe the window's surface");
        return false;
    }
    if (caps.currentExtent.width != UINT32_MAX) {
        wanted = {caps.currentExtent.width, caps.currentExtent.height};
    }
    extent_.width = std::clamp(wanted.width, caps.minImageExtent.width, caps.maxImageExtent.width);
    extent_.height
        = std::clamp(wanted.height, caps.minImageExtent.height, caps.maxImageExtent.height);

    std::uint32_t image_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0) {
        image_count = std::min(image_count, caps.maxImageCount);
    }
    // Drawing into the images is the one use every surface must allow. Copying out of them is not,
    // and only a capture wants it: a surface without it still plays, and says so when asked.
    can_be_read_ = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0U;

    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface_;
    info.minImageCount = image_count;
    info.imageFormat = format_.format;
    info.imageColorSpace = format_.colorSpace;
    info.imageExtent = VkExtent2D{extent_.width, extent_.height};
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (can_be_read_) {
        info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    if (const VkResult r = vkCreateSwapchainKHR(device_, &info, nullptr, &swapchain_);
        r != VK_SUCCESS) {
        swapchain_ = VK_NULL_HANDLE;
        error = vk_refusal("vkCreateSwapchainKHR", r, "the driver would not make a swapchain");
        return false;
    }

    std::uint32_t actual = 0;
    VkResult r = vkGetSwapchainImagesKHR(device_, swapchain_, &actual, nullptr);
    images_.resize(actual);
    if (r == VK_SUCCESS) {
        r = vkGetSwapchainImagesKHR(device_, swapchain_, &actual, images_.data());
    }
    if (r != VK_SUCCESS) {
        error = vk_refusal("vkGetSwapchainImagesKHR", r, "the swapchain would not list its images");
        destroy();
        return false;
    }

    bool made = make_semaphore(image_ready_);
    for (VkImage image : images_) {
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format_.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView& out = views_.emplace_back();
        if (vkCreateImageView(device_, &view, nullptr, &out) != VK_SUCCESS) {
            out = VK_NULL_HANDLE;
            made = false;
        }
        made = make_semaphore(drawn_.emplace_back()) && made;
    }
    if (!made) {
        error = "could not make the swapchain's image views and semaphores";
        destroy();
        return false;
    }
    return true;
}

void Swapchain::destroy() noexcept {
    for (VkSemaphore semaphore : drawn_) {
        vkDestroySemaphore(device_, semaphore, nullptr);
    }
    drawn_.clear();
    vkDestroySemaphore(device_, image_ready_, nullptr);
    image_ready_ = VK_NULL_HANDLE;
    for (VkImageView view : views_) {
        vkDestroyImageView(device_, view, nullptr);
    }
    views_.clear();
    images_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

VkResult Swapchain::acquire(std::uint32_t& index) {
    return vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, image_ready_, VK_NULL_HANDLE,
                                 &index);
}

VkResult Swapchain::present(VkQueue queue, std::uint32_t index) {
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &drawn_.at(index);
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain_;
    info.pImageIndices = &index;
    return vkQueuePresentKHR(queue, &info);
}

} // namespace protekt::render

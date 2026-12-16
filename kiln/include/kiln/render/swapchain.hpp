#pragma once

// The window's swapchain: presentable images in an sRGB format, recreated when the window size changes.
// Present mode: the preferred one if supported, otherwise FIFO (always available).

#include "kiln/platform/window.hpp"
#include "kiln/render/vulkan.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kiln {

class GpuContext;

enum class PresentMode : std::uint8_t {
    Mailbox,   // low latency, no tearing; GPU may render faster than the display (pace with a frame cap)
    Fifo,      // vsync, even pacing; always supported; 3 images, so at most about a frame more latency than mailbox
    Immediate, // lowest latency, tears; for latency testing
};

[[nodiscard]] std::string_view to_string(PresentMode mode) noexcept;

class Swapchain {
public:
    [[nodiscard]] static std::expected<Swapchain, std::string> create(const GpuContext& gpu, Extent2D size,
                                                                      PresentMode preferred);

    Swapchain(Swapchain&& other) noexcept;
    Swapchain& operator=(Swapchain&& other) noexcept;
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;
    ~Swapchain();

    // Rebuilds for a new size, reusing the old swapchain for a smooth handover. The caller must make sure
    // the GPU no longer uses the old images (e.g. vkDeviceWaitIdle).
    [[nodiscard]] std::expected<void, std::string> recreate(Extent2D size);

    [[nodiscard]] VkSwapchainKHR handle() const noexcept { return swapchain_; }
    [[nodiscard]] VkFormat format() const noexcept { return format_; }
    [[nodiscard]] VkExtent2D extent() const noexcept { return extent_; }
    [[nodiscard]] PresentMode present_mode() const noexcept { return present_mode_; }
    // The images can be copied from (TRANSFER_SRC usage), for screenshots; false where the surface doesn't allow it.
    [[nodiscard]] bool readable() const noexcept { return readable_; }
    [[nodiscard]] std::uint32_t image_count() const noexcept { return static_cast<std::uint32_t>(images_.size()); }
    [[nodiscard]] std::span<const VkImage> images() const noexcept { return images_; }
    [[nodiscard]] std::span<const VkImageView> image_views() const noexcept { return image_views_; }

private:
    Swapchain(const GpuContext& gpu, PresentMode preferred) noexcept : gpu_{&gpu}, preferred_{preferred} {}

    [[nodiscard]] std::expected<void, std::string> build(Extent2D size);
    void destroy_views() noexcept;
    void destroy() noexcept;

    const GpuContext* gpu_ = nullptr;
    PresentMode preferred_ = PresentMode::Mailbox;
    PresentMode present_mode_ = PresentMode::Fifo;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_{};
    bool readable_ = false;
    std::vector<VkImage> images_;
    std::vector<VkImageView> image_views_;
};

} // namespace kiln

#include "kiln/render/swapchain.hpp"

#include "kiln/core/log.hpp"
#include "kiln/render/gpu_context.hpp"

#include <VkBootstrap.h>

#include <format>
#include <utility>

namespace kiln {
namespace {

VkPresentModeKHR to_vk(PresentMode mode) noexcept
{
    switch (mode) {
    case PresentMode::Mailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
    case PresentMode::Fifo: return VK_PRESENT_MODE_FIFO_KHR;
    case PresentMode::Immediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

PresentMode from_vk(VkPresentModeKHR mode) noexcept
{
    switch (mode) {
    case VK_PRESENT_MODE_MAILBOX_KHR: return PresentMode::Mailbox;
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return PresentMode::Immediate;
    default: return PresentMode::Fifo;
    }
}

} // namespace

std::string_view to_string(PresentMode mode) noexcept
{
    switch (mode) {
    case PresentMode::Mailbox: return "mailbox";
    case PresentMode::Fifo: return "fifo";
    case PresentMode::Immediate: return "immediate";
    }
    return "unknown";
}

std::expected<Swapchain, std::string> Swapchain::create(const GpuContext& gpu, Extent2D size, PresentMode preferred)
{
    Swapchain swapchain{gpu, preferred};
    if (auto built = swapchain.build(size); !built) {
        return std::unexpected(std::move(built.error()));
    }
    log::info("Swapchain: {}x{}, {} images, present mode {} (preferred {})", swapchain.extent_.width,
              swapchain.extent_.height, swapchain.image_count(), to_string(swapchain.present_mode_),
              to_string(preferred));
    return swapchain;
}

Swapchain::Swapchain(Swapchain&& other) noexcept
    : gpu_{other.gpu_},
      preferred_{other.preferred_},
      present_mode_{other.present_mode_},
      swapchain_{std::exchange(other.swapchain_, VK_NULL_HANDLE)},
      format_{other.format_},
      extent_{other.extent_},
      readable_{other.readable_},
      images_{std::move(other.images_)},
      image_views_{std::move(other.image_views_)}
{
}

Swapchain& Swapchain::operator=(Swapchain&& other) noexcept
{
    if (this != &other) {
        destroy();
        gpu_ = other.gpu_;
        preferred_ = other.preferred_;
        present_mode_ = other.present_mode_;
        swapchain_ = std::exchange(other.swapchain_, VK_NULL_HANDLE);
        format_ = other.format_;
        extent_ = other.extent_;
        readable_ = other.readable_;
        images_ = std::move(other.images_);
        image_views_ = std::move(other.image_views_);
    }
    return *this;
}

Swapchain::~Swapchain()
{
    destroy();
}

std::expected<void, std::string> Swapchain::recreate(Extent2D size)
{
    if (auto built = build(size); !built) {
        return built;
    }
    log::debug("Swapchain: recreated at {}x{}", extent_.width, extent_.height);
    return {};
}

std::expected<void, std::string> Swapchain::build(Extent2D size)
{
    // Copying out of the images (Renderer::request_capture()) needs TRANSFER_SRC, which surfaces may not offer;
    // vk-bootstrap fails on an unsupported usage, so ask for it only where it is supported.
    VkSurfaceCapabilitiesKHR capabilities{.currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR};
    if (const VkResult r =
            vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_->physical_device(), gpu_->surface(), &capabilities);
        r != VK_SUCCESS) {
        destroy();
        return std::unexpected(std::format("Querying the surface capabilities failed: {}", to_string(r)));
    }
    const bool readable = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                    (readable ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    vkb::SwapchainBuilder builder{gpu_->physical_device(), gpu_->device(), gpu_->surface(), gpu_->graphics_family(),
                                  gpu_->present_family()};
    // FIFO queues every presented image until its vblank, so each image beyond what's needed is a frame of input
    // latency: ask for 3 (raised to the surface minimum). Mailbox replaces queued images, so vk-bootstrap's default
    // (minimum + 1) costs it nothing. HANDBOOK A-089.
    if (preferred_ == PresentMode::Fifo) {
        builder.set_desired_min_image_count(3);
    }
    auto result = builder.set_desired_format({.format = VK_FORMAT_B8G8R8A8_SRGB,
                                           .colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
                      .add_fallback_format({.format = VK_FORMAT_R8G8B8A8_SRGB,
                                            .colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
                      .set_desired_present_mode(to_vk(preferred_))
                      .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR)
                      .set_desired_extent(size.width, size.height)
                      .set_image_usage_flags(usage)
                      .set_old_swapchain(swapchain_)
                      .build();

    // Passing an old swapchain retires it even when creation fails, so on any failure below the old one must be
    // destroyed and forgotten; the next attempt then starts from scratch instead of reusing a retired handle.
    if (!result) {
        destroy();
        return std::unexpected(std::format("Creating the swapchain failed: {}", result.error().message()));
    }

    // Kiln writes linear color and relies on the hardware sRGB encode (vk-bootstrap falls back to the first
    // advertised format when none of ours is available, which may be UNORM).
    if (result->image_format != VK_FORMAT_B8G8R8A8_SRGB && result->image_format != VK_FORMAT_R8G8B8A8_SRGB) {
        vkb::destroy_swapchain(*result);
        destroy();
        return std::unexpected(std::string{"The display surface offers no 8-bit sRGB swapchain format"});
    }

    auto images = result->get_images();
    auto views = result->get_image_views();
    if (!images || !views) {
        if (views) {
            result->destroy_image_views(*views);
        }
        vkb::destroy_swapchain(*result);
        destroy();
        return std::unexpected(std::string{"Getting swapchain images failed"});
    }

    // The new swapchain is complete: retire the old one.
    destroy();
    swapchain_ = result->swapchain;
    format_ = result->image_format;
    extent_ = result->extent;
    present_mode_ = from_vk(result->present_mode);
    readable_ = readable;
    images_ = std::move(*images);
    image_views_ = std::move(*views);
    return {};
}

void Swapchain::destroy_views() noexcept
{
    for (VkImageView view : image_views_) {
        vkDestroyImageView(gpu_->device(), view, nullptr);
    }
    image_views_.clear();
}

void Swapchain::destroy() noexcept
{
    if (swapchain_ == VK_NULL_HANDLE) {
        return;
    }
    destroy_views();
    images_.clear();
    vkDestroySwapchainKHR(gpu_->device(), swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}

} // namespace kiln

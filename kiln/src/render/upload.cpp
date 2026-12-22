#include "kiln/render/upload.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/core/log.hpp"
#include "kiln/core/profile.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace kiln {
namespace {

// Staging offsets are aligned so every region satisfies vkCmdCopyBufferToImage's bufferOffset rules (a multiple of
// the texel size and of 4) for all formats texel_size() knows, the largest being 16 bytes.
constexpr VkDeviceSize kStagingAlignment = 16;

constexpr VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) noexcept
{
    return (value + alignment - 1) / alignment * alignment;
}

// The size of mip level `level` of an image of `extent`.
VkExtent2D level_extent(VkExtent2D extent, std::uint32_t level) noexcept
{
    return {.width = std::max(extent.width >> level, 1u), .height = std::max(extent.height >> level, 1u)};
}

// The final layouts add_image() supports, each with the image usage it requires.
constexpr bool layout_allowed(VkImageLayout layout, VkImageUsageFlags usage) noexcept
{
    switch (layout) {
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
    case VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL:
        return (usage & (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)) != 0;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        return (usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
    case VK_IMAGE_LAYOUT_GENERAL:
        return true;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        return (usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
    default:
        return false;
    }
}

} // namespace

// --- OneShotCommands ---------------------------------------------------------------------------------------

std::expected<OneShotCommands, std::string> OneShotCommands::begin(const GpuContext& gpu)
{
    OneShotCommands one_shot;
    one_shot.device_ = gpu.device();
    one_shot.queue_ = gpu.graphics_queue();

    // On any failure below, one_shot's destructor releases what was already created.
    const VkCommandPoolCreateInfo pool_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        .queueFamilyIndex = gpu.graphics_family(),
    };
    if (const VkResult r = vkCreateCommandPool(one_shot.device_, &pool_info, nullptr, &one_shot.pool_);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error("vkCreateCommandPool (one-shot)", r));
    }

    const VkCommandBufferAllocateInfo alloc_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = one_shot.pool_,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if (const VkResult r = vkAllocateCommandBuffers(one_shot.device_, &alloc_info, &one_shot.cmd_); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vkAllocateCommandBuffers (one-shot)", r));
    }

    const VkFenceCreateInfo fence_info{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (const VkResult r = vkCreateFence(one_shot.device_, &fence_info, nullptr, &one_shot.fence_); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vkCreateFence (one-shot)", r));
    }

    const VkCommandBufferBeginInfo begin_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (const VkResult r = vkBeginCommandBuffer(one_shot.cmd_, &begin_info); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vkBeginCommandBuffer (one-shot)", r));
    }
    return one_shot;
}

OneShotCommands::OneShotCommands(OneShotCommands&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      queue_{std::exchange(other.queue_, VK_NULL_HANDLE)},
      pool_{std::exchange(other.pool_, VK_NULL_HANDLE)},
      cmd_{std::exchange(other.cmd_, VK_NULL_HANDLE)},
      fence_{std::exchange(other.fence_, VK_NULL_HANDLE)},
      submitted_{std::exchange(other.submitted_, false)}
{
}

OneShotCommands& OneShotCommands::operator=(OneShotCommands&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        queue_ = std::exchange(other.queue_, VK_NULL_HANDLE);
        pool_ = std::exchange(other.pool_, VK_NULL_HANDLE);
        cmd_ = std::exchange(other.cmd_, VK_NULL_HANDLE);
        fence_ = std::exchange(other.fence_, VK_NULL_HANDLE);
        submitted_ = std::exchange(other.submitted_, false);
    }
    return *this;
}

OneShotCommands::~OneShotCommands()
{
    destroy();
}

void OneShotCommands::destroy() noexcept
{
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    vkDestroyFence(device_, fence_, nullptr);
    vkDestroyCommandPool(device_, pool_, nullptr); // frees cmd_ too
    device_ = VK_NULL_HANDLE;
    queue_ = VK_NULL_HANDLE;
    pool_ = VK_NULL_HANDLE;
    cmd_ = VK_NULL_HANDLE;
    fence_ = VK_NULL_HANDLE;
    submitted_ = false;
}

std::expected<void, std::string> OneShotCommands::submit_and_wait()
{
    KILN_PROFILE_ZONE();
    KILN_ASSERT(cmd_ != VK_NULL_HANDLE && !submitted_, "OneShotCommands::submit_and_wait called twice or on empty");
    if (cmd_ == VK_NULL_HANDLE || submitted_) {
        return std::unexpected(std::string{"OneShotCommands: nothing to submit"});
    }
    if (const VkResult r = vkEndCommandBuffer(cmd_); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vkEndCommandBuffer (one-shot)", r));
    }

    const VkCommandBufferSubmitInfo cmd_info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                             .commandBuffer = cmd_};
    const VkSubmitInfo2 submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cmd_info,
    };
    // Out-of-memory results guarantee the submission had no effect; device loss doesn't (the work may have
    // partly run), so it goes through the same completion check as a failed wait.
    if (const VkResult r = vkQueueSubmit2(queue_, 1, &submit, fence_); r != VK_SUCCESS) {
        if (r == VK_ERROR_DEVICE_LOST) {
            submitted_ = true;
            wait_idle_or_abort("vkQueueSubmit2", r);
        }
        return std::unexpected(vk_error("vkQueueSubmit2 (one-shot)", r));
    }
    submitted_ = true;

    const VkResult wait = vkWaitForFences(device_, 1, &fence_, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
    if (wait == VK_SUCCESS) {
        return {};
    }
    wait_idle_or_abort("vkWaitForFences", wait);
    return std::unexpected(vk_error("vkWaitForFences (one-shot)", wait));
}

void OneShotCommands::wait_idle_or_abort(std::string_view what, VkResult failure) const noexcept
{
    // The submitted work may still read the pool and the caller's buffers, which are released as soon as
    // submit_and_wait() returns. Only return once the work is known to be finished, or the device is lost (which
    // ends all work; resources may then be destroyed).
    const VkResult idle = vkQueueWaitIdle(queue_);
    if (idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST) {
        // Fail-stop: neither releasing nor leaking-and-continuing is safe while the GPU may use freed memory.
        log::error("OneShotCommands: {} failed ({}) and vkQueueWaitIdle failed ({}); aborting", what,
                   to_string(failure), to_string(idle));
        std::abort();
    }
}

// --- UploadBatch -------------------------------------------------------------------------------------------

std::uint32_t UploadBatch::texel_size(VkFormat format) noexcept
{
    switch (format) {
    case VK_FORMAT_R8_UNORM:
        return 1;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R16_SFLOAT:
        return 2;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32:
        return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
        return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
        return 16;
    default:
        return 0;
    }
}

VkDeviceSize UploadBatch::stage(std::span<const std::byte> data)
{
    const VkDeviceSize offset = align_up(staging_.size(), kStagingAlignment);
    staging_.resize(static_cast<std::size_t>(offset)); // zero padding
    staging_.insert(staging_.end(), data.begin(), data.end());
    return offset;
}

void UploadBatch::add_buffer(const Buffer& dst, std::span<const std::byte> data, VkDeviceSize dst_offset)
{
    // Overflow-safe bounds check: never compute offset + size, which can wrap around.
    const bool in_bounds = dst && dst_offset <= dst.size() && data.size() <= dst.size() - dst_offset;
    KILN_ASSERT(in_bounds, "UploadBatch::add_buffer outside the destination buffer");
    if (!in_bounds) {
        invalid_ = true;
        return;
    }
    if (data.empty()) {
        return;
    }
    // Copies in a batch run without barriers between them, so overlapping writes would race. Linear scan: batches
    // are small and load-time only.
    const VkDeviceSize end = dst_offset + data.size(); // can't wrap: in bounds of dst
    const bool overlaps = std::ranges::any_of(buffers_, [&](const BufferCopy& other) {
        return other.dst == dst.handle() && dst_offset < other.dst_offset + other.size && other.dst_offset < end;
    });
    KILN_ASSERT(!overlaps, "UploadBatch::add_buffer overlaps an earlier upload to the same buffer");
    if (overlaps) {
        invalid_ = true;
        return;
    }
    buffers_.push_back({.dst = dst.handle(), .src_offset = stage(data), .dst_offset = dst_offset, .size = data.size()});
}

void UploadBatch::add_image(const Image& dst, std::span<const std::byte> data, VkImageLayout final_layout)
{
    const bool single_layer = dst.array_layers() == 1; // several layers need add_image_levels()'s layout
    KILN_ASSERT(single_layer, "UploadBatch::add_image: the image has several array layers");
    if (!single_layer) {
        invalid_ = true;
        return;
    }
    queue_image(dst, data, 1, final_layout);
}

void UploadBatch::add_image_levels(const Image& dst, std::span<const std::byte> data, VkImageLayout final_layout)
{
    queue_image(dst, data, dst.mip_levels(), final_layout);
}

void UploadBatch::queue_image(const Image& dst, std::span<const std::byte> data, std::uint32_t levels,
                              VkImageLayout final_layout)
{
    const std::uint32_t texel = texel_size(dst.format());
    const VkExtent2D extent = dst.extent();
    VkDeviceSize texels = 0;
    for (std::uint32_t level = 0; level < levels; ++level) {
        const VkExtent2D size = level_extent(extent, level);
        texels += VkDeviceSize{size.width} * size.height * dst.array_layers();
    }
    const bool valid = dst && texel != 0 && dst.aspect() == VK_IMAGE_ASPECT_COLOR_BIT &&
                       (dst.usage() & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0 &&
                       data.size() == texels * texel &&
                       layout_allowed(final_layout, dst.usage()) &&
                       std::ranges::none_of(images_, [&](const ImageCopy& other) { return other.dst == dst.handle(); });
    KILN_ASSERT(valid, "UploadBatch: unsupported image format, usage or final layout, data size doesn't "
                       "match the image, or the image is already in this batch");
    if (!valid) {
        invalid_ = true;
        return;
    }
    images_.push_back({.dst = dst.handle(),
                       .extent = extent,
                       .mip_levels = dst.mip_levels(),
                       .array_layers = dst.array_layers(),
                       .copied_levels = levels,
                       .texel_size = texel,
                       .final_layout = final_layout,
                       .src_offset = stage(data)});
}

void UploadBatch::clear() noexcept
{
    staging_.clear();
    buffers_.clear();
    images_.clear();
    invalid_ = false;
}

std::expected<UploadStats, std::string> UploadBatch::submit()
{
    KILN_PROFILE_ZONE();
    // Cleared on success and failure alike, so a failed batch can't be resubmitted by accident.
    auto result = record_and_submit();
    clear();
    return result;
}

std::expected<UploadStats, std::string> UploadBatch::record_and_submit()
{
    if (invalid_) {
        return std::unexpected(std::string{"UploadBatch: an invalid upload was added; nothing was uploaded"});
    }
    if (empty()) {
        return UploadStats{};
    }

    const auto start = std::chrono::steady_clock::now();

    auto staging = Buffer::create(*gpu_, {.size = staging_.size(),
                                          .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                          .memory = MemoryUsage::Upload,
                                          .debug_name = "upload staging"});
    if (!staging) {
        return std::unexpected(std::move(staging.error()));
    }
    if (const VkResult r = staging->write(staging_); r != VK_SUCCESS) {
        return std::unexpected(vk_error("Writing the upload staging buffer", r));
    }

    auto one_shot = OneShotCommands::begin(*gpu_);
    if (!one_shot) {
        return std::unexpected(std::move(one_shot.error()));
    }
    const VkCommandBuffer cmd = one_shot->cmd();

    // Load-time only: these small vectors are fine to allocate here.
    std::vector<VkImageMemoryBarrier2> image_barriers;
    image_barriers.reserve(images_.size());
    auto all_levels = [](const ImageCopy& image) {
        return VkImageSubresourceRange{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                       .levelCount = image.mip_levels,
                                       .layerCount = image.array_layers};
    };

    // Images: UNDEFINED → TRANSFER_DST (discarding old contents) before the copies.
    for (const ImageCopy& image : images_) {
        image_barriers.push_back({.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                  .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
                                  .srcAccessMask = VK_ACCESS_2_NONE,
                                  .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                  .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                  .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                  .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .image = image.dst,
                                  .subresourceRange = all_levels(image)});
    }
    if (!image_barriers.empty()) {
        const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = static_cast<std::uint32_t>(image_barriers.size()),
                                          .pImageMemoryBarriers = image_barriers.data()};
        vkCmdPipelineBarrier2(cmd, &dependency);
    }

    for (const BufferCopy& copy : buffers_) {
        const VkBufferCopy region{.srcOffset = copy.src_offset, .dstOffset = copy.dst_offset, .size = copy.size};
        vkCmdCopyBuffer(cmd, staging->handle(), copy.dst, 1, &region);
    }
    for (const ImageCopy& image : images_) {
        VkDeviceSize offset = image.src_offset;
        for (std::uint32_t level = 0; level < image.copied_levels; ++level) {
            const VkExtent2D size = level_extent(image.extent, level);
            const VkBufferImageCopy region{
                .bufferOffset = offset,
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                     .mipLevel = level,
                                     .layerCount = image.array_layers},
                .imageExtent = {.width = size.width, .height = size.height, .depth = 1},
            };
            vkCmdCopyBufferToImage(cmd, staging->handle(), image.dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            offset += VkDeviceSize{size.width} * size.height * image.array_layers * image.texel_size;
        }
    }

    // Make the copies visible to everything submitted later on this queue: the fence alone only covers the host.
    image_barriers.clear();
    for (const ImageCopy& image : images_) {
        image_barriers.push_back({.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                  .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                  .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                  .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                  .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                  .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  .newLayout = image.final_layout,
                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .image = image.dst,
                                  .subresourceRange = all_levels(image)});
    }
    const VkMemoryBarrier2 buffer_barrier{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                          .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                          .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                          .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                          .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .memoryBarrierCount = buffers_.empty() ? 0u : 1u,
                                      .pMemoryBarriers = &buffer_barrier,
                                      .imageMemoryBarrierCount = static_cast<std::uint32_t>(image_barriers.size()),
                                      .pImageMemoryBarriers = image_barriers.data()};
    vkCmdPipelineBarrier2(cmd, &dependency);

    if (auto done = one_shot->submit_and_wait(); !done) {
        return std::unexpected(std::move(done.error()));
    }

    const UploadStats stats{
        .buffer_copies = static_cast<std::uint32_t>(buffers_.size()),
        .image_copies = static_cast<std::uint32_t>(images_.size()),
        .bytes = staging_.size(),
        .duration = std::chrono::steady_clock::now() - start,
    };
    log::info("Upload: {} buffer(s), {} image(s), {:.1f} KiB in {:.3f} ms", stats.buffer_copies, stats.image_copies,
              static_cast<double>(stats.bytes) / 1024.0,
              std::chrono::duration<double, std::milli>(stats.duration).count());
    return stats;
}

} // namespace kiln

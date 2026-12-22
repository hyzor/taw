#pragma once

// Load-time transfers to device-local memory (HANDBOOK A-028).
//
// OneShotCommands records a command buffer for the graphics queue, submits it and waits on a fence: for work that
// happens outside the frame loop (uploads, readbacks, one-time GPU setup). It owns its command pool and fence.
//
// UploadBatch collects buffer and image uploads, copying the source data into host memory as it goes, so callers
// may free their data right after adding it. submit() then creates one staging buffer, records all copies (with
// layout transitions for images) into a OneShotCommands, and waits for the GPU. After submit() returns, the
// uploaded data is visible to all later work on the graphics queue. Destination buffers and images must stay alive
// until submit() returns. Not for the frame loop: it allocates and blocks.

#include "kiln/render/vulkan.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kiln {

class Buffer;
class GpuContext;
class Image;

class OneShotCommands {
public:
    // Creates the pool, command buffer and fence and begins recording.
    [[nodiscard]] static std::expected<OneShotCommands, std::string> begin(const GpuContext& gpu);

    OneShotCommands() = default;
    OneShotCommands(OneShotCommands&& other) noexcept;
    OneShotCommands& operator=(OneShotCommands&& other) noexcept;
    OneShotCommands(const OneShotCommands&) = delete;
    OneShotCommands& operator=(const OneShotCommands&) = delete;
    ~OneShotCommands();

    [[nodiscard]] VkCommandBuffer cmd() const noexcept { return cmd_; }

    // Ends recording, submits to the graphics queue and waits until the GPU has finished. Call at most once.
    // When it returns, the GPU no longer uses anything the commands referenced, also on failure: if completion can't
    // be established (a failed fence wait or a device-lost submit, then a queue-idle fallback failing without device
    // loss), it aborts.
    [[nodiscard]] std::expected<void, std::string> submit_and_wait();

private:
    void destroy() noexcept;
    void wait_idle_or_abort(std::string_view what, VkResult failure) const noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    bool submitted_ = false;
};

struct UploadStats {
    std::uint32_t buffer_copies = 0;
    std::uint32_t image_copies = 0;
    VkDeviceSize bytes = 0; // staging buffer size, including alignment padding
    std::chrono::nanoseconds duration{}; // staging creation, recording, submission and the wait
};

class UploadBatch {
public:
    explicit UploadBatch(const GpuContext& gpu) noexcept : gpu_{&gpu} {}

    // Queues a copy of `data` into `dst` at `dst_offset`. `dst` needs VK_BUFFER_USAGE_TRANSFER_DST_BIT.
    // Writing outside `dst`, or over a region of `dst` already queued in this batch, is a programmer error: it
    // asserts, and submit() then fails without uploading. (Copies in one batch have no barriers between them.)
    void add_buffer(const Buffer& dst, std::span<const std::byte> data, VkDeviceSize dst_offset = 0);

    // Queues an upload of `data` (tightly packed texels) into mip level 0 of `dst`, then transitions every mip level
    // of `dst` to `final_layout`; levels above 0 have undefined contents. `dst` must have a single array layer. `final_layout` must suit `dst`'s usage
    // (SHADER_READ_ONLY and READ_ONLY need SAMPLED or INPUT_ATTACHMENT, TRANSFER_SRC needs TRANSFER_SRC,
    // COLOR_ATTACHMENT needs COLOR_ATTACHMENT; GENERAL and TRANSFER_DST always work). `dst` needs VK_IMAGE_USAGE_TRANSFER_DST_BIT,
    // a color format known to texel_size() and data of exactly width * height * texel_size() bytes, and may appear
    // once per batch; otherwise it asserts and submit() fails without uploading.
    void add_image(const Image& dst, std::span<const std::byte> data,
                   VkImageLayout final_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // Like add_image(), but fills every mip level and array layer of `dst`: `data` holds level 0 of every layer, then
    // level 1 of every layer, and so on, tightly packed (each level's sides are half the previous one's, rounded down, at
    // least 1).
    void add_image_levels(const Image& dst, std::span<const std::byte> data,
                          VkImageLayout final_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    [[nodiscard]] bool empty() const noexcept { return buffers_.empty() && images_.empty(); }

    // Uploads everything queued, waits for the GPU and clears the batch (also on failure). An empty batch is a no-op.
    [[nodiscard]] std::expected<UploadStats, std::string> submit();

    // Bytes per texel of uncompressed color formats used for uploads; 0 for others.
    [[nodiscard]] static std::uint32_t texel_size(VkFormat format) noexcept;

private:
    struct BufferCopy {
        VkBuffer dst = VK_NULL_HANDLE;
        VkDeviceSize src_offset = 0;
        VkDeviceSize dst_offset = 0;
        VkDeviceSize size = 0;
    };
    struct ImageCopy {
        VkImage dst = VK_NULL_HANDLE;
        VkExtent2D extent{};
        std::uint32_t mip_levels = 1;
        std::uint32_t array_layers = 1;
        std::uint32_t copied_levels = 1; // the levels the staged data holds, from level 0
        std::uint32_t texel_size = 0;
        VkImageLayout final_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkDeviceSize src_offset = 0;
    };

    void queue_image(const Image& dst, std::span<const std::byte> data, std::uint32_t levels, VkImageLayout final_layout);
    [[nodiscard]] VkDeviceSize stage(std::span<const std::byte> data);
    [[nodiscard]] std::expected<UploadStats, std::string> record_and_submit();
    void clear() noexcept;

    const GpuContext* gpu_;
    std::vector<std::byte> staging_; // exactly the staging buffer's future contents
    std::vector<BufferCopy> buffers_;
    std::vector<ImageCopy> images_;
    bool invalid_ = false; // a programmer error was caught in add_*()
};

} // namespace kiln

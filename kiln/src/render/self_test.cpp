#include "kiln/render/self_test.hpp"

#include "kiln/core/file.hpp"
#include "kiln/core/log.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/upload.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln {
namespace {

class Checker {
public:
    void check(bool ok, std::string_view what)
    {
        if (ok) {
            log::info("  [pass] {}", what);
        } else {
            log::error("  [FAIL] {}", what);
            ++failures_;
        }
    }

    template <class T>
    T* expect(std::expected<T, std::string>& result, std::string_view what)
    {
        check(result.has_value(), what);
        if (!result) {
            log::error("         {}", result.error());
            return nullptr;
        }
        return &*result;
    }

    bool expect(const std::expected<void, std::string>& result, std::string_view what)
    {
        check(result.has_value(), what);
        if (!result) {
            log::error("         {}", result.error());
        }
        return result.has_value();
    }

    [[nodiscard]] int failures() const noexcept { return failures_; }

private:
    int failures_ = 0;
};

void test_gpu_memory(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: GPU memory");

    auto device_local = Buffer::create(gpu, {.size = 1 << 20,
                                             .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                                      VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                             .memory = MemoryUsage::GpuOnly,
                                             .debug_name = "self-test device-local"});
    if (Buffer* b = c.expect(device_local, "device-local buffer (1 MiB) created")) {
        c.check(b->device_address() != 0, "device-local buffer has a device address");
    }

    auto upload = Buffer::create(gpu, {.size = VkDeviceSize{64} * 1024,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                       .memory = MemoryUsage::Upload,
                                       .debug_name = "self-test upload"});
    if (Buffer* b = c.expect(upload, "upload buffer (64 KiB) created")) {
        c.check(b->mapped().size() == b->size(), "upload buffer is persistently mapped");
        std::array<std::byte, 256> pattern{};
        for (std::size_t i = 0; i < pattern.size(); ++i) {
            pattern[i] = static_cast<std::byte>(i);
        }
        c.check(b->write(pattern, 128) == VK_SUCCESS, "upload buffer write (with flush) succeeds");
        c.check(std::ranges::equal(b->mapped().subspan(128, pattern.size()), pattern), "upload buffer write lands");
        c.check(b->write({}, 0) == VK_SUCCESS, "empty write is a no-op");
        const std::span<const std::byte> own = b->mapped().subspan(128, pattern.size());
        c.check(b->write(own, 192) == VK_SUCCESS &&
                    std::ranges::equal(b->mapped().subspan(192, pattern.size()), pattern),
                "overlapping write from the buffer's own memory");
    }

    auto dynamic = Buffer::create(gpu, {.size = 4096,
                                        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                        .memory = MemoryUsage::Dynamic,
                                        .debug_name = "self-test dynamic"});
    if (Buffer* b = c.expect(dynamic, "dynamic buffer (4 KiB) created")) {
        c.check(!b->mapped().empty() && b->device_address() != 0, "dynamic buffer is mapped and addressable");
    }

    auto readback = Buffer::create(gpu, {.size = 4096,
                                         .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         .memory = MemoryUsage::Readback,
                                         .debug_name = "self-test readback"});
    if (Buffer* b = c.expect(readback, "readback buffer (4 KiB) created")) {
        c.check(!b->mapped().empty(), "readback buffer is mapped");
        c.check(b->invalidate() == VK_SUCCESS, "readback buffer invalidate succeeds");
    }

    auto color = Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                     .extent = {.width = 256, .height = 256},
                                     .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                     .debug_name = "self-test HDR color"});
    if (Image* img = c.expect(color, "HDR color image (256x256 RGBA16F) created")) {
        c.check(img->view() != VK_NULL_HANDLE, "HDR color image has a view");
    }

    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = {.width = 256, .height = 256},
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test depth"});
    c.expect(depth, "depth image (256x256 D32) created");

    if (device_local) {
        Buffer moved = std::move(*device_local);
        c.check(moved && !*device_local, "moving a buffer transfers ownership");
    }

    gpu.log_memory_usage();
}

std::vector<std::byte> make_pattern(std::size_t size, std::uint32_t seed)
{
    std::vector<std::byte> data(size);
    std::uint32_t x = seed;
    for (std::byte& b : data) {
        x = x * 1664525u + 1013904223u; // LCG: cheap, non-repeating within the sizes used here
        b = static_cast<std::byte>(x >> 24);
    }
    return data;
}

// Records `record(cmd, readback)`, then makes the copy visible to the host, submits, waits and returns the
// readback buffer's contents (empty on failure).
template <class Record>
std::vector<std::byte> read_back(const GpuContext& gpu, Checker& c, VkDeviceSize size, Record&& record)
{
    auto readback = Buffer::create(gpu, {.size = size,
                                         .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         .memory = MemoryUsage::Readback,
                                         .debug_name = "self-test readback"});
    auto one_shot = OneShotCommands::begin(gpu);
    if (!c.expect(readback, "readback buffer created") || !c.expect(one_shot, "one-shot command buffer begun")) {
        return {};
    }
    std::forward<Record>(record)(one_shot->cmd(), readback->handle());
    const VkMemoryBarrier2 to_host{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                   .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                   .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                   .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .memoryBarrierCount = 1,
                                      .pMemoryBarriers = &to_host};
    vkCmdPipelineBarrier2(one_shot->cmd(), &dependency);
    if (!c.expect(one_shot->submit_and_wait(), "readback submitted and finished")) {
        return {};
    }
    if (readback->invalidate() != VK_SUCCESS) {
        c.check(false, "readback buffer invalidate succeeds");
        return {};
    }
    return {readback->mapped().begin(), readback->mapped().end()};
}

void test_upload(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: uploads");

    UploadBatch empty_batch{gpu};
    auto nothing = empty_batch.submit();
    c.check(nothing.has_value() && nothing->bytes == 0, "empty upload batch is a no-op");

    constexpr VkDeviceSize kBufferSize = VkDeviceSize{256} * 1024;
    auto buffer = Buffer::create(gpu, {.size = kBufferSize,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                       .memory = MemoryUsage::GpuOnly,
                                       .debug_name = "self-test upload target"});
    constexpr VkExtent2D kExtent{.width = 64, .height = 32};
    auto image = Image::create(gpu, {.format = VK_FORMAT_R8G8B8A8_UNORM,
                                     .extent = kExtent,
                                     .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                              VK_IMAGE_USAGE_SAMPLED_BIT,
                                     .debug_name = "self-test upload image"});
    if (!c.expect(buffer, "device-local upload target buffer created") ||
        !c.expect(image, "upload target image (64x32 RGBA8) created")) {
        return;
    }

    // Two disjoint regions covering the whole buffer, split at an odd offset.
    constexpr VkDeviceSize kSplit = 4099;
    const std::vector<std::byte> expected_buffer = make_pattern(kBufferSize, 1);
    const std::span<const std::byte> head = std::span{expected_buffer}.first(kSplit);
    const std::span<const std::byte> tail = std::span{expected_buffer}.subspan(kSplit);
    const std::vector<std::byte> texels = make_pattern(std::size_t{kExtent.width} * kExtent.height * 4, 3);

    UploadBatch batch{gpu};
    batch.add_buffer(*buffer, tail, kSplit);
    batch.add_buffer(*buffer, head);
    batch.add_image(*image, texels, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    auto stats = batch.submit();
    if (!c.expect(stats, "upload batch (2 buffer copies, 1 image) submitted")) {
        return;
    }
    c.check(stats->buffer_copies == 2 && stats->image_copies == 1, "upload stats count the copies");
    c.check(batch.empty(), "upload batch is cleared after submit");

    const std::vector<std::byte> buffer_contents =
        read_back(gpu, c, kBufferSize, [&](VkCommandBuffer cmd, VkBuffer dst) {
            const VkBufferCopy region{.size = kBufferSize};
            vkCmdCopyBuffer(cmd, buffer->handle(), dst, 1, &region);
        });
    c.check(std::ranges::equal(buffer_contents, expected_buffer), "uploaded buffer reads back identical (256 KiB)");

    const std::vector<std::byte> image_contents =
        read_back(gpu, c, texels.size(), [&](VkCommandBuffer cmd, VkBuffer dst) {
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kExtent.width, .height = kExtent.height, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, image->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        });
    c.check(std::ranges::equal(image_contents, texels), "uploaded image reads back identical");
}

void test_pipelines(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: shaders and pipelines");

    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    auto fragment = ShaderModule::load(gpu, "tonemap.frag");
    c.check(!ShaderModule::load(gpu, "no-such-shader.frag").has_value(), "loading a missing shader fails cleanly");
    if (!c.expect(vertex, "shader fullscreen.vert loaded") || !c.expect(fragment, "shader tonemap.frag loaded")) {
        return;
    }

    // A garbage cache file must be ignored, not handed to the driver.
    std::error_code ec;
    const std::filesystem::path temp_dir = std::filesystem::temp_directory_path(ec);
    c.check(!ec, "temporary directory found");
    if (ec) {
        log::error("         {}", ec.message());
        return;
    }
    // A unique name, so concurrent self tests (e.g. Debug and Release) never share the file.
    std::random_device random;
    const std::filesystem::path path = temp_dir / std::format("kiln-self-test-pipeline-cache-{:08x}.bin", random());
    const std::vector<std::byte> garbage = make_pattern(100, 4);
    if (!c.expect(write_file_atomic(path, garbage), "garbage pipeline cache file written")) {
        return;
    }

    constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    const auto make_pipeline = [&](const PipelineCache& cache) {
        return GraphicsPipeline::create(gpu, cache,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .cull_mode = VK_CULL_MODE_NONE,
                                         .depth_format = VK_FORMAT_D32_SFLOAT,
                                         .color_formats = std::span{&kFormat, 1},
                                         .alpha_blend = true,
                                         .push_constant_size = 16,
                                         .debug_name = "self-test"});
    };
    {
        auto cache = PipelineCache::create(gpu, path);
        if (!c.expect(cache, "pipeline cache created despite a garbage file")) {
            return;
        }
        auto pipeline = make_pipeline(*cache);
        if (GraphicsPipeline* p = c.expect(pipeline, "graphics pipeline (HDR color, depth, blending) created")) {
            c.check(p->handle() != VK_NULL_HANDLE && p->layout() != VK_NULL_HANDLE, "pipeline has a layout");
        }
        c.expect(cache->save(), "pipeline cache saved");
    }
    auto reloaded = PipelineCache::create(gpu, path);
    if (c.expect(reloaded, "saved pipeline cache reloaded")) {
        auto pipeline = make_pipeline(*reloaded);
        c.expect(pipeline, "graphics pipeline created from the reloaded cache");
    }
    std::filesystem::remove(path, ec);
}

} // namespace

bool run_render_self_test(const GpuContext& gpu)
{
    Checker checker;
    test_gpu_memory(gpu, checker);
    test_upload(gpu, checker);
    test_pipelines(gpu, checker);
    // All test resources are destroyed by now; the allocation count should be back to where it started.
    gpu.log_memory_usage();

    if (checker.failures() == 0) {
        log::info("Self test: all checks passed");
        return true;
    }
    log::error("Self test: {} check(s) failed", checker.failures());
    return false;
}

} // namespace kiln

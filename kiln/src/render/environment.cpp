#include "kiln/render/environment.hpp"

#include "kiln/core/log.hpp"
#include "kiln/core/profile.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/upload.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <format>
#include <span>
#include <utility>

namespace kiln {
namespace {

constexpr std::uint32_t kCubeFaces = 6;
constexpr std::uint32_t kWorkgroupSize = 8; // env.comp's local_size_x and _y

// A timestamp query pool for timing one-shot work; empty (no timing) when the queue has no timestamps.
class TimestampQueries {
public:
    TimestampQueries(const GpuContext& gpu, std::uint32_t count) : device_{gpu.device()}, count_{count}
    {
        if (gpu.timestamp_valid_bits() == 0) {
            return;
        }
        const VkQueryPoolCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = count,
        };
        if (vkCreateQueryPool(device_, &info, nullptr, &pool_) != VK_SUCCESS) {
            pool_ = VK_NULL_HANDLE; // timing is optional: carry on without it
        }
        const std::uint32_t bits = gpu.timestamp_valid_bits();
        mask_ = bits >= 64 ? ~0ull : (1ull << bits) - 1ull;
        period_ns_ = static_cast<double>(gpu.timestamp_period());
    }
    TimestampQueries(const TimestampQueries&) = delete;
    TimestampQueries& operator=(const TimestampQueries&) = delete;
    TimestampQueries(TimestampQueries&&) = delete;
    TimestampQueries& operator=(TimestampQueries&&) = delete;
    ~TimestampQueries() { vkDestroyQueryPool(device_, pool_, nullptr); }

    void reset(VkCommandBuffer cmd) const noexcept
    {
        if (pool_ != VK_NULL_HANDLE) {
            vkCmdResetQueryPool(cmd, pool_, 0, count_);
        }
    }
    void write(VkCommandBuffer cmd, std::uint32_t query) const noexcept
    {
        if (pool_ != VK_NULL_HANDLE) {
            vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool_, query);
        }
    }
    // Milliseconds between two queries, after the work has completed; 0 without timestamps or on failure.
    [[nodiscard]] double elapsed_ms(std::uint32_t from, std::uint32_t to) const noexcept
    {
        std::array<std::uint64_t, 2> ticks{};
        if (pool_ == VK_NULL_HANDLE ||
            vkGetQueryPoolResults(device_, pool_, from, 1, sizeof(std::uint64_t), &ticks[0], sizeof(std::uint64_t),
                                  VK_QUERY_RESULT_64_BIT) != VK_SUCCESS ||
            vkGetQueryPoolResults(device_, pool_, to, 1, sizeof(std::uint64_t), &ticks[1], sizeof(std::uint64_t),
                                  VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
            return 0.0;
        }
        const std::uint64_t elapsed = ((ticks[1] & mask_) - (ticks[0] & mask_)) & mask_;
        return static_cast<double>(elapsed) * period_ns_ * 1e-6;
    }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueryPool pool_ = VK_NULL_HANDLE;
    std::uint32_t count_ = 0;
    std::uint64_t mask_ = 0;
    double period_ns_ = 0.0;
};

struct MipBarrier {
    VkImageLayout from = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout to = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 src_stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 src_access = VK_ACCESS_2_NONE;
    VkPipelineStageFlags2 dst_stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 dst_access = VK_ACCESS_2_NONE;
    std::uint32_t base_mip = 0;
    std::uint32_t mip_count = 1;
};

// One barrier over mips [base_mip, base_mip + mip_count) and all faces of `image`.
void barrier(VkCommandBuffer cmd, const Image& image, const MipBarrier& b) noexcept
{
    const VkImageMemoryBarrier2 image_barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = b.src_stage,
        .srcAccessMask = b.src_access,
        .dstStageMask = b.dst_stage,
        .dstAccessMask = b.dst_access,
        .oldLayout = b.from,
        .newLayout = b.to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image.handle(),
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                             .baseMipLevel = b.base_mip,
                             .levelCount = b.mip_count,
                             .layerCount = image.array_layers()},
    };
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &image_barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

// Mip `level` of all faces from mip `level - 1`, a 2×2 box filter (linear filtering at exactly half size).
void blit_mip(VkCommandBuffer cmd, const Image& image, std::uint32_t level) noexcept
{
    const auto mip_offset = [&](std::uint32_t mip) {
        return VkOffset3D{.x = static_cast<std::int32_t>(std::max(image.extent().width >> mip, 1u)),
                          .y = static_cast<std::int32_t>(std::max(image.extent().height >> mip, 1u)),
                          .z = 1};
    };
    const VkImageBlit2 region{
        .sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2,
        .srcSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                           .mipLevel = level - 1,
                           .layerCount = image.array_layers()},
        .srcOffsets = {VkOffset3D{}, mip_offset(level - 1)},
        .dstSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                           .mipLevel = level,
                           .layerCount = image.array_layers()},
        .dstOffsets = {VkOffset3D{}, mip_offset(level)},
    };
    const VkBlitImageInfo2 blit{
        .sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2,
        .srcImage = image.handle(),
        .srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .dstImage = image.handle(),
        .dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .regionCount = 1,
        .pRegions = &region,
        .filter = VK_FILTER_LINEAR,
    };
    vkCmdBlitImage2(cmd, &blit);
}

// Records: env.comp into mip 0 (GENERAL), then the mip chain by blits, leaving every mip in SHADER_READ_ONLY.
void record_generation(VkCommandBuffer cmd, const Image& cube, const ImageView& storage_view,
                       const ComputePipeline& pipeline) noexcept
{
    const std::uint32_t mips = cube.mip_levels();
    // Source ALL_COMMANDS: the generation work waits for the start timestamp, so the GPU time covers all of it.
    barrier(cmd, cube, {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                        .to = VK_IMAGE_LAYOUT_GENERAL,
                        .src_stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                        .dst_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .dst_access = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    if (mips > 1) {
        barrier(cmd, cube, {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                            .to = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            .src_stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            .dst_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                            .dst_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            .base_mip = 1,
                            .mip_count = mips - 1});
    }

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle());
    const VkDescriptorImageInfo storage_info{.imageView = storage_view.handle(),
                                             .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const VkWriteDescriptorSet write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        .pImageInfo = &storage_info,
    };
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.layout(), 0, 1, &write);
    const std::uint32_t groups = (cube.extent().width + kWorkgroupSize - 1) / kWorkgroupSize;
    vkCmdDispatch(cmd, groups, groups, kCubeFaces);

    barrier(cmd, cube, {.from = VK_IMAGE_LAYOUT_GENERAL,
                        .to = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        .src_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .src_access = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        .dst_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                        .dst_access = VK_ACCESS_2_TRANSFER_READ_BIT});
    for (std::uint32_t level = 1; level < mips; ++level) {
        blit_mip(cmd, cube, level);
        barrier(cmd, cube, {.from = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            .to = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            .src_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                            .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            .dst_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                            .dst_access = VK_ACCESS_2_TRANSFER_READ_BIT,
                            .base_mip = level});
    }
    // Every mip is now a blit source; reads by later shaders (this or later submissions) wait for the blits.
    barrier(cmd, cube, {.from = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        .src_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                        .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                        .mip_count = mips});
}

} // namespace

std::expected<Environment, std::string> Environment::create(const GpuContext& gpu, const PipelineCache& cache,
                                                            const EnvironmentDesc& desc)
{
    KILN_PROFILE_ZONE();
    const auto start = std::chrono::steady_clock::now();
    // A power of two keeps every mip exactly half its parent, so each blit is the documented 2×2 average.
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(gpu.physical_device(), &properties);
    if (!std::has_single_bit(desc.size) || desc.size > properties.limits.maxImageDimensionCube) {
        return std::unexpected(std::format("Environment size {} must be a power of two from 1 to {}", desc.size,
                                           properties.limits.maxImageDimensionCube));
    }
    const VkExtent2D extent{.width = desc.size, .height = desc.size};

    Environment environment;
    auto cube = Image::create(gpu, {.format = kFormat,
                                    .extent = extent,
                                    .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                    .mip_levels = full_mip_count(extent),
                                    .array_layers = kCubeFaces,
                                    .cube = true,
                                    .debug_name = "environment cube"});
    if (!cube) {
        return std::unexpected(std::move(cube.error()));
    }
    environment.cube_ = std::move(*cube);
    auto sampler = Sampler::create(gpu, {.debug_name = "environment sampler"});
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    environment.sampler_ = std::move(*sampler);

    // Generation-only objects, released when this function returns (after the GPU has finished with them).
    auto storage_view = ImageView::create(gpu, environment.cube_,
                                          {.type = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                                           .layer_count = kCubeFaces,
                                           .debug_name = "environment cube mip 0 (storage)"});
    if (!storage_view) {
        return std::unexpected(std::move(storage_view.error()));
    }
    const VkDescriptorSetLayoutBinding storage_binding{
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
    };
    auto set_layout = DescriptorSetLayout::create_push(gpu, std::span{&storage_binding, 1}, "environment output");
    if (!set_layout) {
        return std::unexpected(std::move(set_layout.error()));
    }
    auto shader = ShaderModule::load(gpu, "env.comp");
    if (!shader) {
        return std::unexpected(std::move(shader.error()));
    }
    const VkDescriptorSetLayout layout_handle = set_layout->handle();
    auto pipeline = ComputePipeline::create(gpu, cache,
                                            {.shader = shader->handle(),
                                             .set_layouts = std::span{&layout_handle, 1},
                                             .debug_name = "environment"});
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }

    const TimestampQueries timestamps{gpu, 2};
    auto commands = OneShotCommands::begin(gpu);
    if (!commands) {
        return std::unexpected(std::move(commands.error()));
    }
    timestamps.reset(commands->cmd());
    timestamps.write(commands->cmd(), 0);
    record_generation(commands->cmd(), environment.cube_, *storage_view, *pipeline);
    timestamps.write(commands->cmd(), 1);
    if (auto submitted = commands->submit_and_wait(); !submitted) {
        return std::unexpected(std::format("Generating the environment: {}", submitted.error()));
    }

    environment.stats_ = {.gpu_ms = timestamps.elapsed_ms(0, 1),
                          .cpu = std::chrono::steady_clock::now() - start};
    log::info("Environment: {}² cube, {} mips, generated in {:.3f} ms GPU ({:.2f} ms CPU, including setup)",
              desc.size, environment.cube_.mip_levels(), environment.stats_.gpu_ms,
              std::chrono::duration<double, std::milli>{environment.stats_.cpu}.count());
    return environment;
}

} // namespace kiln

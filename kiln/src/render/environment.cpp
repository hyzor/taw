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
#include <glm/vec4.hpp>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace kiln {
namespace {

constexpr std::uint32_t kCubeFaces = 6;
constexpr std::uint32_t kWorkgroupSize = 8; // local_size_x and _y of every generation shader

// Mirrors env.comp's push constants.
struct EnvironmentPush {
    glm::vec4 uniform_radiance{0.0f}; // w > 0: use rgb instead of the procedural environment
};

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

// Groups of kWorkgroupSize² invocations covering `side` texels per axis.
std::uint32_t group_count(std::uint32_t side) noexcept
{
    return (side + kWorkgroupSize - 1) / kWorkgroupSize;
}

// Pushes set 0 of a generation pass: binding 0 the storage image `output` (GENERAL), binding 1 (if given) the
// environment cube to sample.
void push_pass_images(VkCommandBuffer cmd, const ComputePipeline& pipeline, VkImageView output,
                      const VkDescriptorImageInfo* environment) noexcept
{
    const VkDescriptorImageInfo output_info{.imageView = output, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const std::array writes{
        VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                             .dstBinding = 0,
                             .descriptorCount = 1,
                             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                             .pImageInfo = &output_info},
        VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                             .dstBinding = 1,
                             .descriptorCount = 1,
                             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                             .pImageInfo = environment},
    };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle());
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.layout(), 0,
                              environment != nullptr ? 2 : 1, writes.data());
}

// A compute generation pass: its push descriptor layout and pipeline.
struct GenerationPass {
    DescriptorSetLayout inputs;
    ComputePipeline pipeline;
};

// `sampled`: whether the pass reads the environment cube (binding 1).
std::expected<GenerationPass, std::string> create_pass(const GpuContext& gpu, const PipelineCache& cache,
                                                       std::string_view shader_name, bool sampled,
                                                       std::uint32_t push_constant_size, std::string_view debug_name)
{
    const std::array bindings{
        VkDescriptorSetLayoutBinding{.binding = 0,
                                     .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                     .descriptorCount = 1,
                                     .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        VkDescriptorSetLayoutBinding{.binding = 1,
                                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                     .descriptorCount = 1,
                                     .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    auto inputs = DescriptorSetLayout::create_push(gpu, std::span{bindings}.first(sampled ? 2 : 1), debug_name);
    if (!inputs) {
        return std::unexpected(std::move(inputs.error()));
    }
    auto shader = ShaderModule::load(gpu, shader_name);
    if (!shader) {
        return std::unexpected(std::move(shader.error()));
    }
    const VkDescriptorSetLayout layout = inputs->handle();
    auto pipeline = ComputePipeline::create(gpu, cache,
                                            {.shader = shader->handle(),
                                             .push_constant_size = push_constant_size,
                                             .set_layouts = std::span{&layout, 1},
                                             .debug_name = debug_name});
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }
    return GenerationPass{.inputs = std::move(*inputs), .pipeline = std::move(*pipeline)};
}

// Records: env.comp into mip 0 (GENERAL), then the mip chain by blits, leaving every mip in SHADER_READ_ONLY.
void record_environment(VkCommandBuffer cmd, const Image& cube, const ImageView& storage_view,
                        const ComputePipeline& pipeline, const EnvironmentPush& push) noexcept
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

    push_pass_images(cmd, pipeline, storage_view.handle(), nullptr);
    vkCmdPushConstants(cmd, pipeline.layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    const std::uint32_t groups = group_count(cube.extent().width);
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

// Mirrors specular.comp's push constants.
struct SpecularPush {
    float roughness = 0.0f;
    std::uint32_t samples = 0;
};

// GGX samples per texel of specular mip `mip` (>= 1): 256, times 4 per level down to 4096. Each mip has a quarter of
// its parent's texels, so every mip costs about the same, and the rough, wide lobes (which read coarse, horizon-
// straddling environment mips) get enough samples to stay unbiased (HANDBOOK F-022).
constexpr std::uint32_t specular_samples(std::uint32_t mip) noexcept
{
    constexpr std::uint32_t kBase = 256;
    constexpr std::uint32_t kMax = 4096;
    return mip >= 4 ? kMax : std::min(kBase << (2 * (mip - 1)), kMax);
}

// The image-based lighting passes and the views they write through.
struct IblPasses {
    GenerationPass irradiance;
    GenerationPass specular;
    GenerationPass brdf_lut;
    ImageView irradiance_view;              // mip 0 as a 2D array
    std::vector<ImageView> specular_views;  // one 2D array view per mip
};

// Records the IBL generation after record_environment(): the three passes write their maps in GENERAL layout, then
// every map moves to SHADER_READ_ONLY for the frames' fragment shaders.
void record_ibl(VkCommandBuffer cmd, const Environment& environment, const IblPasses& passes) noexcept
{
    const std::array maps{&environment.irradiance(), &environment.specular(), &environment.brdf_lut()};
    for (const Image* map : maps) {
        barrier(cmd, *map, {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                            .to = VK_IMAGE_LAYOUT_GENERAL,
                            .src_stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, // after the timestamp, as above
                            .dst_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            .dst_access = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            .mip_count = map->mip_levels()});
    }
    const VkDescriptorImageInfo source{.sampler = environment.sampler(),
                                       .imageView = environment.cube().view(),
                                       .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

    push_pass_images(cmd, passes.irradiance.pipeline, passes.irradiance_view.handle(), &source);
    const std::uint32_t irradiance_groups = group_count(environment.irradiance().extent().width);
    vkCmdDispatch(cmd, irradiance_groups, irradiance_groups, kCubeFaces);

    const auto specular_mips = static_cast<std::uint32_t>(passes.specular_views.size());
    for (std::uint32_t mip = 0; mip < specular_mips; ++mip) {
        push_pass_images(cmd, passes.specular.pipeline, passes.specular_views[mip].handle(), &source);
        const SpecularPush push{.roughness = static_cast<float>(mip) / static_cast<float>(specular_mips - 1),
                                .samples = mip == 0 ? 0 : specular_samples(mip)};
        vkCmdPushConstants(cmd, passes.specular.pipeline.layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push),
                           &push);
        const std::uint32_t groups = group_count(std::max(environment.specular().extent().width >> mip, 1u));
        vkCmdDispatch(cmd, groups, groups, kCubeFaces);
    }

    push_pass_images(cmd, passes.brdf_lut.pipeline, environment.brdf_lut().view(), nullptr);
    const std::uint32_t lut_groups = group_count(environment.brdf_lut().extent().width);
    vkCmdDispatch(cmd, lut_groups, lut_groups, 1);

    for (const Image* map : maps) {
        barrier(cmd, *map, {.from = VK_IMAGE_LAYOUT_GENERAL,
                            .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            .src_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            .src_access = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                            .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                            .mip_count = map->mip_levels()});
    }
}

// Every size a power of two within the device's limits, and a usable specular mip count.
std::expected<void, std::string> validate(const GpuContext& gpu, const EnvironmentDesc& desc)
{
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(gpu.physical_device(), &properties);
    const auto check = [](std::string_view what, std::uint32_t size,
                          std::uint32_t limit) -> std::expected<void, std::string> {
        // A power of two keeps every mip exactly half its parent, so each blit is the documented 2×2 average.
        if (!std::has_single_bit(size) || size > limit) {
            return std::unexpected(std::format("{} size {} must be a power of two from 1 to {}", what, size, limit));
        }
        return {};
    };
    const std::uint32_t cube_limit = properties.limits.maxImageDimensionCube;
    for (const auto& [what, size, limit] :
         {std::tuple{std::string_view{"Environment"}, desc.size, cube_limit},
          std::tuple{std::string_view{"Irradiance"}, desc.irradiance_size, cube_limit},
          std::tuple{std::string_view{"Specular"}, desc.specular_size, cube_limit},
          std::tuple{std::string_view{"BRDF LUT"}, desc.brdf_lut_size, properties.limits.maxImageDimension2D}}) {
        if (auto valid = check(what, size, limit); !valid) {
            return valid;
        }
    }
    const std::uint32_t max_mips = full_mip_count({.width = desc.specular_size, .height = desc.specular_size});
    if (desc.specular_mips < 2 || desc.specular_mips > max_mips) {
        return std::unexpected(std::format("Specular mip count {} must be from 2 to {} for size {}",
                                           desc.specular_mips, max_mips, desc.specular_size));
    }
    return {};
}

// A cube or 2D map, RGBA16F, written by compute and read by shaders. Transfers: the environment's mips are built by
// blits; the self tests read every map back and overwrite some with known values.
std::expected<Image, std::string> create_map(const GpuContext& gpu, std::uint32_t size, std::uint32_t mips, bool cube,
                                             std::string_view debug_name)
{
    return Image::create(gpu, {.format = Environment::kFormat,
                               .extent = {.width = size, .height = size},
                               .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                               .mip_levels = mips,
                               .array_layers = cube ? kCubeFaces : 1,
                               .cube = cube,
                               .debug_name = debug_name});
}

// A 2D array view of all faces of one mip, for storage writes.
std::expected<ImageView, std::string> face_view(const GpuContext& gpu, const Image& cube, std::uint32_t mip,
                                                std::string_view debug_name)
{
    return ImageView::create(gpu, cube,
                             {.type = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                              .base_mip = mip,
                              .layer_count = kCubeFaces,
                              .debug_name = debug_name});
}

} // namespace

std::expected<Environment, std::string> Environment::create(const GpuContext& gpu, const PipelineCache& cache,
                                                            const EnvironmentDesc& desc)
{
    KILN_PROFILE_ZONE();
    const auto start = std::chrono::steady_clock::now();
    if (auto valid = validate(gpu, desc); !valid) {
        return std::unexpected(std::move(valid.error()));
    }

    Environment environment;
    auto cube = create_map(gpu, desc.size, full_mip_count({.width = desc.size, .height = desc.size}), true,
                           "environment cube");
    auto irradiance = create_map(gpu, desc.irradiance_size, 1, true, "irradiance cube");
    auto specular = create_map(gpu, desc.specular_size, desc.specular_mips, true, "specular cube");
    auto brdf_lut = create_map(gpu, desc.brdf_lut_size, 1, false, "BRDF LUT");
    auto sampler = Sampler::create(gpu, {.debug_name = "environment sampler"});
    for (auto* failed : {&cube, &irradiance, &specular, &brdf_lut}) {
        if (!*failed) {
            return std::unexpected(std::move(failed->error()));
        }
    }
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    environment.cube_ = std::move(*cube);
    environment.irradiance_ = std::move(*irradiance);
    environment.specular_ = std::move(*specular);
    environment.brdf_lut_ = std::move(*brdf_lut);
    environment.sampler_ = std::move(*sampler);

    // Generation-only objects, released when this function returns (after the GPU has finished with them).
    auto environment_view = face_view(gpu, environment.cube_, 0, "environment cube mip 0 (storage)");
    auto environment_pass = create_pass(gpu, cache, "env.comp", false, sizeof(EnvironmentPush), "environment");
    auto irradiance_pass = create_pass(gpu, cache, "irradiance.comp", true, 0, "irradiance");
    auto specular_pass = create_pass(gpu, cache, "specular.comp", true, sizeof(SpecularPush), "specular");
    auto lut_pass = create_pass(gpu, cache, "brdf_lut.comp", false, 0, "BRDF LUT");
    auto irradiance_view = face_view(gpu, environment.irradiance_, 0, "irradiance cube (storage)");
    if (!environment_view) {
        return std::unexpected(std::move(environment_view.error()));
    }
    if (!irradiance_view) {
        return std::unexpected(std::move(irradiance_view.error()));
    }
    for (auto* failed : {&environment_pass, &irradiance_pass, &specular_pass, &lut_pass}) {
        if (!*failed) {
            return std::unexpected(std::move(failed->error()));
        }
    }
    IblPasses ibl{.irradiance = std::move(*irradiance_pass),
                  .specular = std::move(*specular_pass),
                  .brdf_lut = std::move(*lut_pass),
                  .irradiance_view = std::move(*irradiance_view)};
    ibl.specular_views.reserve(desc.specular_mips);
    for (std::uint32_t mip = 0; mip < desc.specular_mips; ++mip) {
        auto view = face_view(gpu, environment.specular_, mip, "specular cube mip (storage)");
        if (!view) {
            return std::unexpected(std::move(view.error()));
        }
        ibl.specular_views.push_back(std::move(*view));
    }

    const EnvironmentPush push{.uniform_radiance = desc.uniform_radiance ? glm::vec4{*desc.uniform_radiance, 1.0f}
                                                                         : glm::vec4{0.0f}};
    const TimestampQueries timestamps{gpu, 3};
    auto commands = OneShotCommands::begin(gpu);
    if (!commands) {
        return std::unexpected(std::move(commands.error()));
    }
    timestamps.reset(commands->cmd());
    timestamps.write(commands->cmd(), 0);
    record_environment(commands->cmd(), environment.cube_, *environment_view, environment_pass->pipeline, push);
    timestamps.write(commands->cmd(), 1);
    record_ibl(commands->cmd(), environment, ibl);
    timestamps.write(commands->cmd(), 2);
    if (auto submitted = commands->submit_and_wait(); !submitted) {
        return std::unexpected(std::format("Generating the environment: {}", submitted.error()));
    }

    environment.stats_ = {.environment_gpu_ms = timestamps.elapsed_ms(0, 1),
                          .ibl_gpu_ms = timestamps.elapsed_ms(1, 2),
                          .cpu = std::chrono::steady_clock::now() - start};
    log::info("Environment: {}² cube, {} mips, generated in {:.3f} ms GPU", desc.size, environment.cube_.mip_levels(),
              environment.stats_.environment_gpu_ms);
    log::info("Environment: IBL (irradiance {}², specular {}² × {} mips, BRDF LUT {}²) in {:.3f} ms GPU; {:.2f} ms CPU "
              "for all, including setup",
              desc.irradiance_size, desc.specular_size, desc.specular_mips, desc.brdf_lut_size,
              environment.stats_.ibl_gpu_ms, std::chrono::duration<double, std::milli>{environment.stats_.cpu}.count());
    return environment;
}

} // namespace kiln

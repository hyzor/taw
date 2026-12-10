#include "kiln/render/shadow.hpp"

#include "kiln/core/log.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/upload.hpp"

#include <format>
#include <utility>

namespace kiln {
namespace {

void transition(VkCommandBuffer cmd, const Image& image, VkImageLayout from, VkImageLayout to,
                VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                VkAccessFlags2 dst_access) noexcept
{
    const VkImageMemoryBarrier2 barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image.handle(),
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = 1},
    };
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

constexpr VkPipelineStageFlags2 kDepthStages =
    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;

// Depth attachment (written) → sampled by fragment shaders.
void to_shader_read(VkCommandBuffer cmd, const Image& image) noexcept
{
    transition(cmd, image, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               kDepthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
               VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

// Begins depth-only rendering into the whole map, cleared to 0 (reverse-Z far: nothing casts a shadow).
void begin_rendering(VkCommandBuffer cmd, const Image& image) noexcept
{
    const VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = image.view(),
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.depthStencil = {.depth = 0.0f}},
    };
    const VkRenderingInfo rendering{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = image.extent()},
        .layerCount = 1,
        .pDepthAttachment = &depth,
    };
    vkCmdBeginRendering(cmd, &rendering);
}

} // namespace

std::expected<ShadowMap, std::string> ShadowMap::create(const GpuContext& gpu, PipelineCache& cache,
                                                        const ShadowMapDesc& desc)
{
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(gpu.physical_device(), &properties);
    if (desc.size == 0 || desc.size > properties.limits.maxImageDimension2D) {
        return std::unexpected(std::format("Shadow map size {} must be from 1 to {}", desc.size,
                                           properties.limits.maxImageDimension2D));
    }
    ShadowMap shadow_map;
    auto image = Image::create(gpu, {.format = kFormat,
                                     .extent = {.width = desc.size, .height = desc.size},
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "shadow map"});
    if (!image) {
        return std::unexpected(std::move(image.error()));
    }
    shadow_map.image_ = std::move(*image);

    // Linear filtering of depth formats is optional: without it, each tap is a single comparison (harder edges).
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(gpu.physical_device(), kFormat, &format);
    const bool linear = (format.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    if (!linear) {
        log::warn("Shadow map: D32 has no linear filtering here; PCF taps are point samples");
    }
    auto sampler = Sampler::create(gpu, {.filter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
                                         .mipmap = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                         .address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
                                         .border = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
                                         .compare = true,
                                         .compare_op = VK_COMPARE_OP_GREATER_OR_EQUAL,
                                         .debug_name = "shadow map sampler"});
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    shadow_map.sampler_ = std::move(*sampler);
    auto pipeline = create_shadow_pipeline(gpu, cache, kFormat, "shadow");
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }
    shadow_map.pipeline_ = std::move(*pipeline);

    // Valid before the first shadow pass: cleared (no shadows) and readable.
    auto commands = OneShotCommands::begin(gpu);
    if (!commands) {
        return std::unexpected(std::move(commands.error()));
    }
    transition(commands->cmd(), shadow_map.image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
               VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, kDepthStages,
               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    begin_rendering(commands->cmd(), shadow_map.image_);
    vkCmdEndRendering(commands->cmd());
    to_shader_read(commands->cmd(), shadow_map.image_);
    if (auto submitted = commands->submit_and_wait(); !submitted) {
        return std::unexpected(std::format("Clearing the shadow map: {}", submitted.error()));
    }
    log::info("Shadow map: {}² D32, {} filtering", desc.size, linear ? "bilinear" : "point");
    return shadow_map;
}

void record_shadow_pass(VkCommandBuffer cmd, const ShadowMap& shadow_map, const MeshPool& pool,
                        VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept
{
    const Image& image = shadow_map.image();
    // Earlier passes (this or the previous frame) read the map in fragment shaders: wait for them, discard it.
    // Source ALL_COMMANDS rather than just FRAGMENT_SHADER, and the vertex stages in the destination too: all of the
    // pass's work (vertex fetch and shading included) waits for a timestamp written just before it (the renderer's
    // frame start), so the measured shadow time covers it.
    transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
               VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE,
               VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | kDepthStages,
               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    begin_rendering(cmd, image);
    const VkViewport viewport{.width = static_cast<float>(image.extent().width),
                              .height = static_cast<float>(image.extent().height),
                              .maxDepth = 1.0f};
    const VkRect2D scissor{.extent = image.extent()};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    record_shadow_draws(cmd, shadow_map.pipeline(), pool, frame_data, draws);
    vkCmdEndRendering(cmd);
    to_shader_read(cmd, image);
}

} // namespace kiln

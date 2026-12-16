#include "kiln/render/temporal_resolve.hpp"

#include "kiln/core/assert.hpp"

#include <array>
#include <span>
#include <utility>

namespace kiln {
namespace {

struct ResolvePush {
    VkDeviceAddress frame_data = 0;
    float history_weight = 0.0f;
    std::uint32_t flags = 0; // kMotionNow | kMotionBefore
};

// taa_resolve.frag's flags: which motion bindings hold a frame's motion vectors.
constexpr std::uint32_t kMotionNow = 1;
constexpr std::uint32_t kMotionBefore = 2;
constexpr std::uint32_t kResolveBindings = 5;
static_assert(sizeof(ResolvePush) == 16, "ResolvePush must match taa_resolve.frag's push constants");

VkImageMemoryBarrier2 image_barrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) noexcept
{
    return {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = src_stage,
            .srcAccessMask = src_access,
            .dstStageMask = dst_stage,
            .dstAccessMask = dst_access,
            .oldLayout = from,
            .newLayout = to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = {.aspectMask = aspect, .levelCount = 1, .layerCount = 1}};
}

} // namespace

std::expected<TemporalResolve, std::string> TemporalResolve::create(const GpuContext& gpu, PipelineCache& cache,
                                                                    VkFormat format)
{
    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu, "taa_resolve.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    std::array<VkDescriptorSetLayoutBinding, kResolveBindings> bindings{};
    for (std::uint32_t i = 0; i < bindings.size(); ++i) {
        bindings[i] = {.binding = i,
                       .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                       .descriptorCount = 1,
                       .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    }
    auto inputs = DescriptorSetLayout::create_push(gpu, bindings, "temporal resolve inputs");
    if (!inputs) {
        return std::unexpected(std::move(inputs.error()));
    }
    const VkDescriptorSetLayout set_layout = inputs->handle();
    auto pipeline = GraphicsPipeline::create(gpu, cache,
                                             {.vertex = vertex->handle(),
                                              .fragment = fragment->handle(),
                                              .cull_mode = VK_CULL_MODE_NONE,
                                              .color_formats = std::span{&format, 1},
                                              .push_constant_size = sizeof(ResolvePush),
                                              .set_layouts = std::span{&set_layout, 1},
                                              .debug_name = "temporal resolve"});
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }
    auto samplers = SceneSamplers::create(gpu);
    if (!samplers) {
        return std::unexpected(std::move(samplers.error()));
    }
    return TemporalResolve{.inputs = std::move(*inputs),
                           .pipeline = std::move(*pipeline),
                           .samplers = std::move(*samplers)};
}

void record_temporal_resolve(VkCommandBuffer cmd, const TemporalResolve& resolve, const Image& color,
                             const Image& depth, const Image& history, const Image& output,
                             VkDeviceAddress frame_data, float history_weight, const Image* motion,
                             const Image* previous_motion) noexcept
{
    const VkExtent2D extent = output.extent();
    KILN_ASSERT(color.extent().width == extent.width && color.extent().height == extent.height &&
                    depth.extent().width == extent.width && depth.extent().height == extent.height &&
                    history.extent().width == extent.width && history.extent().height == extent.height,
                "the resolve's images must have the same extent");
    KILN_ASSERT((motion == nullptr ||
                 (motion->extent().width == extent.width && motion->extent().height == extent.height)) &&
                    (previous_motion == nullptr || (previous_motion->extent().width == extent.width &&
                                                    previous_motion->extent().height == extent.height)),
                "the motion images must have the resolve's extent");
    // Color and depth: the scene's writes → this pass's fragment reads. Output: earlier fragment reads of it
    // (the tonemap two frames ago, the previous resolve's history input) → attachment writes; its contents are
    // discarded (the fullscreen triangle covers every pixel).
    const std::array barriers{
        image_barrier(color.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
        image_barrier(depth.handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
        image_barrier(output.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
    };
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size()),
                                      .pImageMemoryBarriers = barriers.data()};
    vkCmdPipelineBarrier2(cmd, &dependency);

    const VkRenderingAttachmentInfo attachment{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                               .imageView = output.view(),
                                               .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                               .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                               .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo rendering{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                    .renderArea = {.extent = extent},
                                    .layerCount = 1,
                                    .colorAttachmentCount = 1,
                                    .pColorAttachments = &attachment};
    vkCmdBeginRendering(cmd, &rendering);
    const VkViewport viewport{.width = static_cast<float>(extent.width),
                              .height = static_cast<float>(extent.height),
                              .maxDepth = 1.0f};
    const VkRect2D scissor{.extent = extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resolve.pipeline.handle());

    const bool history_valid = history_weight > 0.0f;
    const std::array images{
        VkDescriptorImageInfo{.sampler = resolve.samplers.depth.handle(),
                              .imageView = color.view(),
                              .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        VkDescriptorImageInfo{.sampler = resolve.samplers.depth.handle(),
                              .imageView = depth.view(),
                              .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
        // Without history the shader doesn't read binding 2; `color` keeps the descriptor valid and readable.
        VkDescriptorImageInfo{.sampler = resolve.samplers.color.handle(),
                              .imageView = history_valid ? history.view() : color.view(),
                              .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        // Unfiltered and clamped (texelFetch, and textureGather of the history footprint). A frame without motion
        // vectors binds `color` instead (valid, readable, never read: its flag is clear).
        VkDescriptorImageInfo{.sampler = resolve.samplers.depth.handle(),
                              .imageView = motion != nullptr ? motion->view() : color.view(),
                              .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        VkDescriptorImageInfo{.sampler = resolve.samplers.depth.handle(),
                              .imageView = previous_motion != nullptr ? previous_motion->view() : color.view(),
                              .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
    };
    std::array<VkWriteDescriptorSet, kResolveBindings> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     .pImageInfo = &images[i]};
    }
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resolve.pipeline.layout(), 0,
                              static_cast<std::uint32_t>(writes.size()), writes.data());
    const ResolvePush push{.frame_data = frame_data,
                           .history_weight = history_valid ? history_weight : 0.0f,
                           .flags = (motion != nullptr ? kMotionNow : 0u) |
                                    (previous_motion != nullptr ? kMotionBefore : 0u)};
    vkCmdPushConstants(cmd, resolve.pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

} // namespace kiln

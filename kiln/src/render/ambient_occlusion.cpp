#include "kiln/render/ambient_occlusion.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <utility>

namespace kiln {
namespace {

constexpr VkFormat kHalfFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr VkFormat kVisibilityFormat = VK_FORMAT_R8_UNORM;
constexpr std::uint32_t kBindings = 2; // the depth, the half-resolution visibility

// Push constants of both fullscreen shaders (std430).
struct OcclusionPush {
    VkDeviceAddress frame_data = 0;
    float radius = kAmbientOcclusionRadius;
    std::uint32_t padding = 0;
};
static_assert(sizeof(OcclusionPush) == 16, "OcclusionPush must match ambient_occlusion.frag's push constants");

VkImageMemoryBarrier2 image_barrier(const Image& image, VkImageAspectFlags aspect, VkImageLayout from,
                                    VkImageLayout to, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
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
            .image = image.handle(),
            .subresourceRange = {.aspectMask = aspect, .levelCount = 1, .layerCount = 1}};
}

void barriers(VkCommandBuffer cmd, std::span<const VkImageMemoryBarrier2> images) noexcept
{
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .imageMemoryBarrierCount = static_cast<std::uint32_t>(images.size()),
                                      .pImageMemoryBarriers = images.data()};
    vkCmdPipelineBarrier2(cmd, &dependency);
}

constexpr VkPipelineStageFlags2 kDepthStages =
    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
constexpr VkAccessFlags2 kDepthAccess =
    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

// A colour target every pixel of which the next pass writes: earlier frames' reads → attachment writes.
VkImageMemoryBarrier2 to_target(const Image& image) noexcept
{
    return image_barrier(image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                         VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

VkImageMemoryBarrier2 to_sampled(const Image& image) noexcept
{
    return image_barrier(image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void set_viewport(VkCommandBuffer cmd, VkExtent2D extent) noexcept
{
    const VkViewport viewport{.width = static_cast<float>(extent.width),
                              .height = static_cast<float>(extent.height),
                              .maxDepth = 1.0f};
    const VkRect2D scissor{.extent = extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

void draw_depth(VkCommandBuffer cmd, const AmbientOcclusion& pass, const Image& depth, const LitPipelines& materials,
                const MeshPool& pool, VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept
{
    const VkRenderingAttachmentInfo attachment{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                               .imageView = depth.view(),
                                               .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                               .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                               .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                               .clearValue = {.depthStencil = {.depth = 0.0f}}}; // reverse-Z: far
    const VkRenderingInfo rendering{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                    .renderArea = {.extent = depth.extent()},
                                    .layerCount = 1,
                                    .pDepthAttachment = &attachment};
    vkCmdBeginRendering(cmd, &rendering);
    set_viewport(cmd, depth.extent());
    record_depth_draws(cmd, pass.depth, materials, pool, frame_data, draws);
    vkCmdEndRendering(cmd);
}

void draw_fullscreen(VkCommandBuffer cmd, const AmbientOcclusion& pass, const GraphicsPipeline& pipeline,
                     const Image& target, const Image& depth, const Image* half, VkDeviceAddress frame_data) noexcept
{
    const VkRenderingAttachmentInfo attachment{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                               .imageView = target.view(),
                                               .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                               .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                               .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo rendering{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                    .renderArea = {.extent = target.extent()},
                                    .layerCount = 1,
                                    .colorAttachmentCount = 1,
                                    .pColorAttachments = &attachment};
    vkCmdBeginRendering(cmd, &rendering);
    set_viewport(cmd, target.extent());
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    std::array<VkDescriptorImageInfo, kBindings> images{
        VkDescriptorImageInfo{.sampler = pass.samplers.depth.handle(),
                              .imageView = depth.view(),
                              .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
    if (half != nullptr) {
        images[1] = {.sampler = pass.samplers.depth.handle(),
                     .imageView = half->view(),
                     .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    std::array<VkWriteDescriptorSet, kBindings> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     .pImageInfo = &images[i]};
    }
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout(), 0, half != nullptr ? 2 : 1,
                              writes.data());
    const OcclusionPush push{.frame_data = frame_data};
    vkCmdPushConstants(cmd, pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

} // namespace

std::expected<AmbientOcclusionImages, std::string> AmbientOcclusionImages::create(const GpuContext& gpu,
                                                                                  VkExtent2D extent)
{
    constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    auto half = Image::create(gpu, {.format = kHalfFormat,
                                    .extent = {.width = (extent.width + 1) / 2, .height = (extent.height + 1) / 2},
                                    .usage = kUsage,
                                    .debug_name = "ambient occlusion (half)"});
    if (!half) {
        return std::unexpected(std::move(half.error()));
    }
    auto visibility = Image::create(
        gpu, {.format = kVisibilityFormat, .extent = extent, .usage = kUsage, .debug_name = "ambient occlusion"});
    if (!visibility) {
        return std::unexpected(std::move(visibility.error()));
    }
    return AmbientOcclusionImages{.half = std::move(*half), .visibility = std::move(*visibility)};
}

std::expected<AmbientOcclusion, std::string> AmbientOcclusion::create(const GpuContext& gpu, PipelineCache& cache,
                                                                      VkFormat depth_format)
{
    std::array<VkDescriptorSetLayoutBinding, kBindings> bindings{};
    for (std::uint32_t i = 0; i < bindings.size(); ++i) {
        bindings[i] = {.binding = i,
                       .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                       .descriptorCount = 1,
                       .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    }
    auto inputs = DescriptorSetLayout::create_push(gpu, bindings, "ambient occlusion inputs");
    if (!inputs) {
        return std::unexpected(std::move(inputs.error()));
    }
    auto depth = create_depth_pipeline(gpu, cache, depth_format, "ambient occlusion depth");
    if (!depth) {
        return std::unexpected(std::move(depth.error()));
    }
    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    const VkDescriptorSetLayout set_layout = inputs->handle();
    const auto fullscreen = [&](std::string_view shader, VkFormat format,
                                std::string_view name) -> std::expected<GraphicsPipeline, std::string> {
        auto fragment = ShaderModule::load(gpu, shader);
        if (!fragment) {
            return std::unexpected(std::move(fragment.error()));
        }
        return GraphicsPipeline::create(gpu, cache,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .cull_mode = VK_CULL_MODE_NONE,
                                         .color_formats = std::span{&format, 1},
                                         .push_constant_size = sizeof(OcclusionPush),
                                         .set_layouts = std::span{&set_layout, 1},
                                         .debug_name = name});
    };
    auto occlusion = fullscreen("ambient_occlusion.frag", kHalfFormat, "ambient occlusion");
    if (!occlusion) {
        return std::unexpected(std::move(occlusion.error()));
    }
    auto upsample = fullscreen("ambient_occlusion_upsample.frag", kVisibilityFormat, "ambient occlusion upsample");
    if (!upsample) {
        return std::unexpected(std::move(upsample.error()));
    }
    auto samplers = SceneSamplers::create(gpu);
    if (!samplers) {
        return std::unexpected(std::move(samplers.error()));
    }
    return AmbientOcclusion{.inputs = std::move(*inputs),
                            .depth = std::move(*depth),
                            .occlusion = std::move(*occlusion),
                            .upsample = std::move(*upsample),
                            .samplers = std::move(*samplers)};
}

void record_ambient_occlusion(VkCommandBuffer cmd, const AmbientOcclusion& pass, const AmbientOcclusionImages& images,
                              const Image& depth, const LitPipelines& materials, const MeshPool& pool,
                              VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept
{
    KILN_ASSERT(depth.extent().width == images.visibility.extent().width &&
                    depth.extent().height == images.visibility.extent().height,
                "the ambient occlusion images must match the depth's size");
    draw_depth(cmd, pass, depth, materials, pool, frame_data, draws);

    barriers(cmd, std::array{image_barrier(depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, kDepthStages,
                                           VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                           VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                             to_target(images.half), to_target(images.visibility)});
    draw_fullscreen(cmd, pass, pass.occlusion, images.half, depth, nullptr, frame_data);
    barriers(cmd, std::array{to_sampled(images.half)});
    draw_fullscreen(cmd, pass, pass.upsample, images.visibility, depth, &images.half, frame_data);

    // The depth goes back to the scene, which clears it: only the reads above have to finish first.
    barriers(cmd, std::array{to_sampled(images.visibility),
                             image_barrier(depth, VK_IMAGE_ASPECT_DEPTH_BIT,
                                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                                           VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE, kDepthStages,
                                           kDepthAccess)});
}

} // namespace kiln

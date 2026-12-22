#include "kiln/render/motion_vectors.hpp"

#include "kiln/core/assert.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <utility>

namespace kiln {
namespace {

// Push constants of motion.vert / motion.frag (motion_push.glsl, std430). The current model is the full matrix, as
// mesh.vert gets it, so this pass computes each vertex's clip position with the same expression and inputs as the
// scene pass (both declare gl_Position invariant): its depth equals the scene's, and GREATER_OR_EQUAL passes.
struct MotionPush {
    glm::mat4 model;
    std::array<glm::vec4, 3> previous_rows; // rows 0-2 of the previous model (an affine transform)
    VkDeviceAddress frame_data;
    std::uint32_t identity;    // motion_identity(renderer_index) | pack_ripple() << 16
    std::uint32_t packed_size; // target width | height << 16 (pixels, for the motion's units)
};
static_assert(sizeof(MotionPush) == 128, "MotionPush must match motion_push.glsl");
static_assert(offsetof(MotionPush, frame_data) == 112, "std430 offset of motion_push.glsl's frame reference");

// Positions only: one attribute, so no vertex input goes unconsumed.
constexpr VertexLayout kMotionVertexLayout{.stride = kVertexLayout.stride,
                                           .attributes = std::span{kVertexAttributes}.first(1)};

// Belt and braces on top of the invariant position: a dynamic surface nudged towards the camera by the format's
// smallest step still equals-or-beats its own scene depth if a driver rounds the two passes differently.
constexpr float kMotionDepthBias = 1.0f;

// The cleared texel: identity 0, no dynamic object. All zeros on purpose: GPUs fast-clear to 0 with colour
// compression kept (RADV's DCC), where another value costs a full-image clear and a decompression before the
// resolve samples it (HANDBOOK F-051).
constexpr VkClearColorValue kMotionClear{.float32 = {0.0f, 0.0f, 0.0f, 0.0f}};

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

std::expected<MotionVectorPipelines, std::string> MotionVectorPipelines::create(const GpuContext& gpu,
                                                                                PipelineCache& cache,
                                                                                VkFormat depth_format)
{
    auto vertex = ShaderModule::load(gpu, "motion.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu, "motion.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    const VkFormat color_format = kMotionVectorFormat;
    const auto create = [&](VkFrontFace front_face, std::string_view name) {
        return GraphicsPipeline::create(gpu, cache,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .vertex_layout = kMotionVertexLayout,
                                         .front_face = front_face,
                                         .depth_format = depth_format,
                                         .depth_compare = VK_COMPARE_OP_GREATER_OR_EQUAL,
                                         .depth_bias_constant = kMotionDepthBias,
                                         .color_formats = std::span{&color_format, 1},
                                         .push_constant_size = sizeof(MotionPush),
                                         .debug_name = name});
    };
    auto normal = create(VK_FRONT_FACE_COUNTER_CLOCKWISE, "motion vectors");
    if (!normal) {
        return std::unexpected(std::move(normal.error()));
    }
    auto mirrored = create(VK_FRONT_FACE_CLOCKWISE, "motion vectors (mirrored)");
    if (!mirrored) {
        return std::unexpected(std::move(mirrored.error()));
    }
    return MotionVectorPipelines{.normal = std::move(*normal), .mirrored = std::move(*mirrored)};
}

bool has_dynamic_draws(std::span<const MeshDraw> draws) noexcept
{
    for (const MeshDraw& draw : draws) {
        if (draw.dynamic && mesh_draw_determinant(draw.model) != 0.0f) {
            return true;
        }
    }
    return false;
}

bool record_motion_vectors(VkCommandBuffer cmd, const MotionVectorPipelines& pipelines, const MeshPool& pool,
                           const Image& motion, const Image& depth, VkDeviceAddress frame_data,
                           std::span<const MeshDraw> draws) noexcept
{
    if (!has_dynamic_draws(draws)) {
        return false;
    }
    const VkExtent2D extent = motion.extent();
    KILN_ASSERT(depth.extent().width == extent.width && depth.extent().height == extent.height,
                "the motion image and the depth must have the same extent");
    // Motion: earlier fragment reads (the resolve two frames ago, the previous frame's resolve reading it as
    // the previous motion) → attachment writes, contents discarded (cleared). Depth: the scene's writes → this
    // pass's tests and writes.
    const std::array to_attachments{
        image_barrier(motion.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        image_barrier(depth.handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
    };
    const VkDependencyInfo to_attachments_dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = static_cast<std::uint32_t>(to_attachments.size()),
        .pImageMemoryBarriers = to_attachments.data()};
    vkCmdPipelineBarrier2(cmd, &to_attachments_dependency);

    const VkRenderingAttachmentInfo color{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                          .imageView = motion.view(),
                                          .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                          .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                          .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                          .clearValue = {.color = kMotionClear}};
    const VkRenderingAttachmentInfo depth_attachment{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                                     .imageView = depth.view(),
                                                     .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                                     .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                                     .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo rendering{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                    .renderArea = {.extent = extent},
                                    .layerCount = 1,
                                    .colorAttachmentCount = 1,
                                    .pColorAttachments = &color,
                                    .pDepthAttachment = &depth_attachment};
    vkCmdBeginRendering(cmd, &rendering);
    const VkViewport viewport{.width = static_cast<float>(extent.width),
                              .height = static_cast<float>(extent.height),
                              .maxDepth = 1.0f};
    const VkRect2D scissor{.extent = extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    pool.bind(cmd);
    const std::uint32_t packed_size = (extent.width & 0xFFFFu) | ((extent.height & 0xFFFFu) << 16u);
    const GraphicsPipeline* bound = nullptr;
    for (const MeshDraw& draw : draws) {
        const float determinant = mesh_draw_determinant(draw.model);
        if (!draw.dynamic || determinant == 0.0f) {
            continue;
        }
        const GraphicsPipeline& pipeline = determinant > 0.0f ? pipelines.normal : pipelines.mirrored;
        if (&pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
            bound = &pipeline;
        }
        const glm::mat4 rows = glm::transpose(draw.previous_model);
        const MotionPush push{.model = draw.model,
                              .previous_rows = {rows[0], rows[1], rows[2]},
                              .frame_data = frame_data,
                              .identity = motion_identity(draw.renderer_index) | (pack_ripple(draw.ripple) << 16u),
                              .packed_size = packed_size};
        vkCmdPushConstants(cmd, pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), &push);
        vkCmdDrawIndexed(cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
    vkCmdEndRendering(cmd);

    // The resolve reads the motion in its fragment shader (this frame, and the next as the previous motion).
    const VkImageMemoryBarrier2 to_read = image_barrier(
        motion.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    const VkDependencyInfo to_read_dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                              .imageMemoryBarrierCount = 1,
                                              .pImageMemoryBarriers = &to_read};
    vkCmdPipelineBarrier2(cmd, &to_read_dependency);
    return true;
}

} // namespace kiln

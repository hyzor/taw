#include "kiln/render/reflection_probe.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/core/log.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/upload.hpp"

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>
#include <utility>

namespace kiln {
namespace {

// One image layout transition over a subresource range (a single-barrier vkCmdPipelineBarrier2).
struct ProbeBarrier {
    VkImageLayout from = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout to = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 src_stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 src_access = VK_ACCESS_2_NONE;
    VkPipelineStageFlags2 dst_stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 dst_access = VK_ACCESS_2_NONE;
    std::uint32_t base_mip = 0;
    std::uint32_t mip_count = 1;
    std::uint32_t layer_count = ReflectionProbe::kFaces;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
};

void barrier(VkCommandBuffer cmd, VkImage image, const ProbeBarrier& b) noexcept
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
        .image = image,
        .subresourceRange = {.aspectMask = b.aspect,
                             .baseMipLevel = b.base_mip,
                             .levelCount = b.mip_count,
                             .layerCount = b.layer_count},
    };
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &image_barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

// Mip `level` of all faces from mip `level - 1`, a 2x2 box filter (linear filtering at exactly half size):
// the environment cube's mip generation (environment.cpp), for the probe's roughness chain. Box mips are not
// GGX-prefiltered; at steel's roughness the sample is near mip 0 anyway (PLAN 10.2g, HANDBOOK A-065).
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

// The mirrored view basis of cube face `face` (Vulkan order +X, -X, +Y, -Y, +Z, -Z): right, up and forward
// axes such that a pixel at cube texel coordinates st (cube.glsl) sees along forward + st.x * right -
// st.y * up, exactly cube_direction(face, st). The basis is left-handed (determinant -1): cube texel axes
// are mirrored seen from the centre, so rasterising into a face flips winding (record_mesh_draws'
// mirrored_view).
struct FaceBasis {
    glm::vec3 right;
    glm::vec3 up;
    glm::vec3 forward;
};

constexpr std::array<FaceBasis, ReflectionProbe::kFaces> kFaceBases{{
    {.right = {0.0f, 0.0f, -1.0f}, .up = {0.0f, 1.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}},  // +X
    {.right = {0.0f, 0.0f, 1.0f}, .up = {0.0f, 1.0f, 0.0f}, .forward = {-1.0f, 0.0f, 0.0f}},  // -X
    {.right = {1.0f, 0.0f, 0.0f}, .up = {0.0f, 0.0f, -1.0f}, .forward = {0.0f, 1.0f, 0.0f}},  // +Y
    {.right = {1.0f, 0.0f, 0.0f}, .up = {0.0f, 0.0f, 1.0f}, .forward = {0.0f, -1.0f, 0.0f}},  // -Y
    {.right = {1.0f, 0.0f, 0.0f}, .up = {0.0f, 1.0f, 0.0f}, .forward = {0.0f, 0.0f, 1.0f}},   // +Z
    {.right = {-1.0f, 0.0f, 0.0f}, .up = {0.0f, 1.0f, 0.0f}, .forward = {0.0f, 0.0f, -1.0f}}, // -Z
}};

// View matrix for a face: rows are right, up and -forward (camera.hpp's convention: view space looks along
// -Z), translated so `position` is the origin.
glm::mat4 face_view_matrix(const FaceBasis& basis, glm::vec3 position) noexcept
{
    glm::mat4 view{1.0f};
    const std::array rows{basis.right, basis.up, -basis.forward};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            view[column][row] = rows[static_cast<std::size_t>(row)][column];
        }
        view[3][row] = -glm::dot(rows[static_cast<std::size_t>(row)], position);
    }
    return view;
}

} // namespace

std::expected<ReflectionProbe, std::string> ReflectionProbe::create(const GpuContext& gpu,
                                                                    const ReflectionProbeDesc& desc)
{
    if (!std::has_single_bit(desc.face_size)) {
        return std::unexpected(
            std::format("Reflection probe face size {} must be a power of two", desc.face_size));
    }
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(gpu.physical_device(), &properties);
    // Faces render as framebuffer attachments, so the framebuffer limits bind as well as the cube image limit.
    const std::uint32_t limit = std::min({properties.limits.maxImageDimensionCube,
                                          properties.limits.maxFramebufferWidth,
                                          properties.limits.maxFramebufferHeight});
    if (desc.face_size > limit) {
        return std::unexpected(
            std::format("Reflection probe face size {} exceeds the device limit {}", desc.face_size, limit));
    }

    ReflectionProbe probe;
    probe.face_size_ = desc.face_size;
    probe.capture_interval_frames_ = desc.capture_interval_frames;
    const VkExtent2D extent{.width = desc.face_size, .height = desc.face_size};
    const std::uint32_t mips = full_mip_count(extent);
    for (std::uint32_t cube = 0; cube < probe.cubes_.size(); ++cube) {
        auto image = Image::create(gpu, {.format = kFormat,
                                         .extent = extent,
                                         .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                         .mip_levels = mips,
                                         .array_layers = kFaces,
                                         .cube = true,
                                         .debug_name = cube == 0 ? "reflection probe cube A"
                                                                 : "reflection probe cube B"});
        if (!image) {
            return std::unexpected(std::move(image.error()));
        }
        probe.cubes_[cube] = std::move(*image);
        for (std::uint32_t face = 0; face < kFaces; ++face) {
            auto view = ImageView::create(gpu, probe.cubes_[cube],
                                          {.type = VK_IMAGE_VIEW_TYPE_2D,
                                           .base_layer = face,
                                           .debug_name = "reflection probe face"});
            if (!view) {
                return std::unexpected(std::move(view.error()));
            }
            probe.face_views_[cube][face] = std::move(*view);
        }
    }
    auto depth = Image::create(gpu, {.format = kDepthFormat,
                                     .extent = extent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "reflection probe depth"});
    if (!depth) {
        return std::unexpected(std::move(depth.error()));
    }
    probe.depth_ = std::move(*depth);
    // Dummy scene inputs for capture draws (bindings 5-6): valid descriptors that no shader samples while the
    // capturing flag is set (scene_inputs.glsl). Cleared below, so even a stray sample reads defined values.
    auto dummy_color = Image::create(gpu, {.format = kFormat,
                                           .extent = {.width = 1, .height = 1},
                                           .usage = kSceneColorCopyUsage,
                                           .debug_name = "reflection probe dummy scene color"});
    auto dummy_depth = Image::create(gpu, {.format = kDepthFormat,
                                           .extent = {.width = 1, .height = 1},
                                           .usage = kSceneDepthCopyUsage,
                                           .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                           .debug_name = "reflection probe dummy scene depth"});
    auto dummy_samplers = SceneSamplers::create(gpu);
    // Anisotropic: probe_reflection() averages along the pixel footprint's long axis with explicit taps
    // (textureGrad averaging is not observed on CI's lavapipe, F-046); the sampler's anisotropy still
    // filters each tap's own footprint where the driver applies it.
    auto sampler = Sampler::create(gpu, {.max_anisotropy = 8.0f, .debug_name = "reflection probe sampler"});
    if (!dummy_color) {
        return std::unexpected(std::move(dummy_color.error()));
    }
    if (!dummy_depth) {
        return std::unexpected(std::move(dummy_depth.error()));
    }
    if (!dummy_samplers) {
        return std::unexpected(std::move(dummy_samplers.error()));
    }
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    probe.dummy_color_ = std::move(*dummy_color);
    probe.dummy_depth_ = std::move(*dummy_depth);
    probe.dummy_samplers_ = std::move(*dummy_samplers);
    probe.sampler_ = std::move(*sampler);
    for (Buffer& buffer : probe.face_frame_data_) {
        auto created = Buffer::create(gpu, {.size = kFaces * sizeof(FrameData),
                                            .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                            .memory = MemoryUsage::Dynamic,
                                            .debug_name = "reflection probe face frame data"});
        if (!created) {
            return std::unexpected(std::move(created.error()));
        }
        buffer = std::move(*created);
    }

    // Clear both cubes and the dummies and leave them sampleable: capture draws read the previous cube on
    // binding 7, and current() must be defined before the first capture.
    auto commands = OneShotCommands::begin(gpu);
    if (!commands) {
        return std::unexpected(std::move(commands.error()));
    }
    const VkCommandBuffer cmd = commands->cmd();
    for (const Image& cube : probe.cubes_) {
        barrier(cmd, cube.handle(), {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                                     .to = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     .dst_stage = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                     .dst_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     .mip_count = mips});
        const VkClearColorValue black{};
        const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                            .levelCount = mips,
                                            .layerCount = kFaces};
        vkCmdClearColorImage(cmd, cube.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        barrier(cmd, cube.handle(), {.from = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     .src_stage = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                     .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                     .mip_count = mips});
    }
    barrier(cmd, probe.dummy_color_.handle(), {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                                               .to = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               .dst_stage = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                               .dst_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                               .layer_count = 1});
    const VkClearColorValue black{};
    const VkImageSubresourceRange color_range{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1};
    vkCmdClearColorImage(cmd, probe.dummy_color_.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1,
                         &color_range);
    barrier(cmd, probe.dummy_color_.handle(), {.from = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                               .src_stage = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                               .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                               .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                               .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                               .layer_count = 1});
    barrier(cmd, probe.dummy_depth_.handle(), {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                                               .to = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               .dst_stage = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                               .dst_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                               .layer_count = 1,
                                               .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
    const VkClearDepthStencilValue far{.depth = 0.0f}; // reverse-Z far plane: a stray sample reads sky
    const VkImageSubresourceRange depth_range{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = 1};
    vkCmdClearDepthStencilImage(cmd, probe.dummy_depth_.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &far, 1,
                                &depth_range);
    barrier(cmd, probe.dummy_depth_.handle(), {.from = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                               .src_stage = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                               .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                               .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                               .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                               .layer_count = 1,
                                               .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
    if (auto submitted = commands->submit_and_wait(); !submitted) {
        return std::unexpected(std::format("Clearing the reflection probe: {}", submitted.error()));
    }
    log::info("Reflection probe: {}² faces, {} mips, two cubes", desc.face_size, mips);
    return probe;
}

bool record_reflection_probe_capture(VkCommandBuffer cmd, ReflectionProbe& probe, const LitPipelines& pipelines,
                                     const MeshPool& pool, const Environment& environment,
                                     const ShadowMap& shadow_map, const SkyPipeline& sky, const FrameData& base,
                                     glm::vec3 position, std::span<const MeshDraw> draws,
                                     std::uint32_t frame_slot) noexcept
{
    KILN_ASSERT(probe.face_size_ != 0, "capture into a reflection probe that was never created");
    KILN_ASSERT(frame_slot < ReflectionProbe::kFrameSlots, "reflection probe frame slot out of range");
    if (probe.face_size_ == 0) {
        return false;
    }
    const std::uint32_t write = probe.current_ ^ 1u;
    const Image& cube = probe.cubes_[write];
    const std::uint32_t mips = cube.mip_levels();

    // Per-face frame data: the frame's sun/shadow/occluder/probe fields, with the face's camera. The near
    // plane comes from the base projection (projection[3][2], camera.cpp), so probe depth matches the scene's.
    const float near_plane = base.projection[3][2] > 0.0f ? base.projection[3][2] : 0.05f;
    const Camera face_camera{.position = position,
                             .vertical_fov = std::numbers::pi_v<float> / 2.0f, // 90°: faces tile the sphere
                             .near_plane = near_plane};
    const glm::mat4 projection = projection_matrix(face_camera, 1.0f);
    // Binding 7 during the capture is the previous cube, so the face data's probe anchor is that capture's,
    // not this one's: box projection (lighting.glsl) interprets the sampled cube from its capture position,
    // and the anchor may have moved since. Before the first capture there is no previous cube and binding 7
    // is the environment stand-in: leave enabled clear so conductors sample the environment plainly (the
    // disabled path) rather than box-projecting the stand-in with the probe's box and LOD scale.
    const bool have_previous = probe.captured_;
    const glm::vec3 sampled_anchor = have_previous ? probe.capture_position_ : position;
    // The marble metadata switches with the cube too: faces sample the previous capture, so they carry its
    // recorded marble and travel, not this capture's (base's, stored below for the main view). Its stale
    // flag is recomputed, not replayed: capture_stale_ only says the previous capture was fresh when it was
    // recorded, and the marble may have moved past the trust limit since (base.probe_marble is this
    // capture's recorded centre, i.e. where the marble is now). Without this a centre-ray sphere hit --
    // inside the recorded disc, so the rim guard passes -- would trust a marble image taken 0.30 m ago.
    // No current recorded marble (radius 0) cannot prove freshness, so it counts as stale too; the shader
    // already trusts nothing when the previous capture recorded no marble.
    const bool previous_stale =
        have_previous &&
        (probe.capture_stale_ ||
         (probe.capture_marble_.w > 0.0f &&
          (base.probe_marble.w <= 0.0f ||
           glm::length(glm::vec3{base.probe_marble} - glm::vec3{probe.capture_marble_}) + probe.capture_travel_ >
               kProbeStaleLimit)));
    const float flags = kProbeFlagCapturing + (have_previous ? kProbeFlagEnabled : 0.0f) +
                        (previous_stale ? kProbeFlagStale : 0.0f);
    std::array<FrameData, ReflectionProbe::kFaces> face_data;
    for (std::uint32_t face = 0; face < ReflectionProbe::kFaces; ++face) {
        FrameData& data = face_data[face];
        data = base;
        data.view = face_view_matrix(kFaceBases[face], position);
        data.projection = projection;
        data.view_projection = projection * data.view;
        data.inverse_view_projection = glm::inverse(data.view_projection);
        data.camera_position = glm::vec4{position, 1.0f};
        data.probe_position = glm::vec4{sampled_anchor, flags};
        data.probe_marble = have_previous ? probe.capture_marble_ : glm::vec4{0.0f};
        data.probe_box_half_extents.w = have_previous ? probe.capture_travel_ : 0.0f;
    }
    Buffer& buffer = probe.face_frame_data_[frame_slot];
    if (buffer.write(std::as_bytes(std::span{face_data})) != VK_SUCCESS) {
        log::error("Reflection probe: face frame data write failed; capture skipped");
        return false;
    }

    // The written cube was sampled as the previous capture and as current() in the main view: wait for those
    // fragment reads before overwriting it. Mip 0 is rendered, the rest are blit targets.
    barrier(cmd, cube.handle(), {.from = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 .to = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 .src_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                 .src_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                 .dst_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 .dst_access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                                               VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT});
    if (mips > 1) {
        barrier(cmd, cube.handle(), {.from = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     .to = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     .src_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     .src_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                     .dst_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                                     .dst_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     .base_mip = 1,
                                     .mip_count = mips - 1});
    }

    const SceneInputs dummy = probe.dummy_samplers_.inputs(probe.dummy_color_, probe.dummy_depth_);
    // Binding 7 inside the capture: the previous capture (current() before this one flips it), so reflective
    // draws mirror each other one capture old and never the face being written. Before the first capture
    // there is none: null handles bind the environment specular cube (mesh_draw.hpp).
    const ProbeInput previous = probe.input();
    const VkExtent2D extent{.width = probe.face_size_, .height = probe.face_size_};
    for (std::uint32_t face = 0; face < ReflectionProbe::kFaces; ++face) {
        // The depth target is reused per face and discarded: wait for the previous face's depth writes.
        barrier(cmd, probe.depth_.handle(),
                {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                 .to = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                 .src_stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                 .src_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                 .dst_stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                 .dst_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                 .layer_count = 1,
                 .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
        const VkRenderingAttachmentInfo color{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = probe.face_views_[write][face].handle(),
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = {.color = {.float32 = {0.0f, 0.0f, 0.0f, 1.0f}}},
        };
        const VkRenderingAttachmentInfo depth{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = probe.depth_.view(),
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, // nothing reads probe depth after the face
            .clearValue = {.depthStencil = {.depth = 0.0f}}, // reverse-Z far plane
        };
        const VkRenderingInfo rendering{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea = {.extent = extent},
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color,
            .pDepthAttachment = &depth,
        };
        vkCmdBeginRendering(cmd, &rendering);
        const VkViewport viewport{.width = static_cast<float>(extent.width),
                                  .height = static_cast<float>(extent.height),
                                  .maxDepth = 1.0f};
        const VkRect2D scissor{.extent = extent};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        const VkDeviceAddress frame_data =
            buffer.device_address() + static_cast<VkDeviceAddress>(face * sizeof(FrameData));
        record_sky(cmd, sky, frame_data);
        // The main view's pass order, minus the scene captures: reflective and transparent draws read the
        // dummy inputs and take their no-scene path (capturing flag). Mirrored view: cube face winding.
        record_mesh_draws(cmd, pipelines, pool, environment, shadow_map, frame_data, draws, MaterialPass::Opaque,
                          {}, true, previous);
        record_mesh_draws(cmd, pipelines, pool, environment, shadow_map, frame_data, draws,
                          MaterialPass::Reflective, dummy, true, previous);
        record_mesh_draws(cmd, pipelines, pool, environment, shadow_map, frame_data, draws,
                          MaterialPass::Transparent, dummy, true, previous);
        vkCmdEndRendering(cmd);
    }

    // Mip chain by blits, as the environment cube's: mip 0 becomes a blit source, each mip in turn.
    barrier(cmd, cube.handle(), {.from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 .to = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                 .dst_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                                 .dst_access = VK_ACCESS_2_TRANSFER_READ_BIT});
    for (std::uint32_t level = 1; level < mips; ++level) {
        blit_mip(cmd, cube, level);
        barrier(cmd, cube.handle(), {.from = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     .to = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                     .src_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                                     .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     .dst_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                                     .dst_access = VK_ACCESS_2_TRANSFER_READ_BIT,
                                     .base_mip = level});
    }
    barrier(cmd, cube.handle(), {.from = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 .src_stage = VK_PIPELINE_STAGE_2_BLIT_BIT,
                                 .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                 .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                 .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                 .mip_count = mips});

    probe.current_ = write;
    probe.capture_position_ = position;
    probe.capture_marble_ = base.probe_marble;
    probe.capture_travel_ = base.probe_box_half_extents.w;
    probe.capture_stale_ = std::fmod(base.probe_position.w, 2.0f * kProbeFlagStale) >= kProbeFlagStale;
    probe.captured_ = true;
    return true;
}

} // namespace kiln

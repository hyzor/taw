// The reflection probe: its capture, and sampling it.

#include "lit_support.hpp"
#include "topics.hpp"

#include "kiln/core/log.hpp"
#include "kiln/procgen/box.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/camera.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/test_support.hpp"
#include "kiln/render/upload.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;
using testing::record_offscreen_test;

// CPU copy of lighting.glsl's probe_reflection() box projection: the sample direction from the capture
// `anchor` for the unit ray `r` from `position`, intersected with the probe box (centre + half extents). A zero
// half extent means no box: the ray itself.
glm::vec3 probe_box_direction_reference(glm::vec3 position, glm::vec3 r, glm::vec3 anchor, glm::vec3 centre,
                                        glm::vec3 half_extents)
{
    if (!glm::all(glm::greaterThan(half_extents, glm::vec3{0.0f}))) {
        return r;
    }
    const glm::vec3 planes = glm::mix(centre + half_extents, centre - half_extents, glm::lessThan(r, glm::vec3{0.0f}));
    const glm::vec3 distances =
        glm::mix(glm::vec3{1e30f}, (planes - position) / r, glm::greaterThan(glm::abs(r), glm::vec3{1e-6f}));
    const float distance = std::min({distances.x, distances.y, distances.z});
    if (distance <= 0.0f || distance >= 1e29f) {
        return r;
    }
    return glm::normalize((position + (r * distance)) - anchor);
}

// Reflection probe capture (PLAN 10.2g slice 1): six faces rendered from the origin with no scene copies.
// A red opaque box on +X, a transparent box on -X (its shader shows the capturing flag), a magenta transparent box on
// -Z and a green opaque box on +Y must each land at the centre of their face, pinning the cube face placement (a wrong
// basis puts boxes on wrong faces or culls them). Centre samples alone do not pin the in-face axes (a 180° roll
// preserves forward and winding), so two off-centre boxes on +X pin those: yellow above centre (+Y is up) and cyan
// right of centre (-Z is right on +X). The 64² cube has 7 mip levels; the last mip's +X texel is compared with the mean
// of the +X base face, proving the mip chain was built from the capture.
void test_reflection_probe_capture(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: reflection probe capture (six faces, no scene copies)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65}; // lit resources; the probe faces are 64²
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    // Pipelines for the probe's colour format (the lit resources render into RGBA32F).
    auto pipelines = create_lit_pipelines(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                          "self-test probe lit");
    auto sky = create_sky_pipeline(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                   "self-test probe sky");
    auto probe = ReflectionProbe::create(gpu, {.face_size = 64});
    if (!c.expect(pipelines, "probe lit pipelines created") || !c.expect(sky, "probe sky pipeline created") ||
        !c.expect(probe, "reflection probe created")) {
        return;
    }
    auto mirror = add_lit_material(gpu, r.cache, *pipelines,
                                   {.fragment_shader = "probe_capture_test.frag",
                                    .debug_name = "self-test probe flags",
                                    .pass = MaterialPass::Transparent});
    auto glass = add_lit_material(gpu, r.cache, *pipelines,
                                  {.fragment_shader = "lit.frag",
                                   .debug_name = "self-test probe transparent",
                                   .pass = MaterialPass::Transparent});
    if (!c.expect(mirror, "flag-reading material added") || !c.expect(glass, "transparent material added")) {
        return;
    }
    const auto box_at = [](glm::vec3 position, float scale = 1.0f) {
        return glm::scale(glm::translate(glm::mat4{1.0f}, position), glm::vec3{scale});
    };
    const std::array draws{
        MeshDraw{.model = box_at({3.0f, 0.0f, 0.0f}), .mesh = r.box, .color = {0.8f, 0.1f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({-3.0f, 0.0f, 0.0f}),
                 .mesh = r.box,
                 .material = *mirror,
                 .params = {1.0f, 0.0f, 0.0f, 0.06f}},
        MeshDraw{.model = box_at({0.0f, 3.0f, 0.0f}), .mesh = r.box, .color = {0.1f, 0.8f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({0.0f, 0.0f, -3.0f}),
                 .mesh = r.box,
                 .color = {0.8f, 0.1f, 0.8f, 1.0f},
                 .material = *glass},
        // Off-centre on +X, pinning the in-face axes: yellow above centre, cyan towards -Z (right on +X).
        MeshDraw{.model = box_at({3.0f, 1.8f, 0.0f}, 0.5f), .mesh = r.box, .color = {0.8f, 0.8f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({3.0f, 0.0f, -1.8f}, 0.5f), .mesh = r.box, .color = {0.1f, 0.8f, 0.8f, 1.0f}},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData base =
        make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}}, 0.0f);
    c.check(probe->current().mip_levels() == 7, "a 64x64 probe cube has 7 mip levels");
    // Centre texel of every face (mip 0), the two off-centre +X texels, the last mip's +X texel, then the
    // whole +X base face for the mip-mean comparison. All RGBA16F texels.
    constexpr std::uint32_t kFaceTexels = 64 * 64;
    constexpr std::uint32_t kTexels = ReflectionProbe::kFaces + 3 + kFaceTexels;
    const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
        record_reflection_probe_capture(cmd, *probe, *pipelines, r.pool, r.environment, r.shadow_map, *sky, base,
                                        glm::vec3{0.0f}, draws, 0);
        const Image& cube = probe->current();
        const VkImageMemoryBarrier2 to_transfer{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = cube.handle(),
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .levelCount = cube.mip_levels(),
                                 .layerCount = ReflectionProbe::kFaces},
        };
        const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = 1,
                                          .pImageMemoryBarriers = &to_transfer};
        vkCmdPipelineBarrier2(cmd, &dependency);
        const auto texel_region = [](std::uint32_t index, std::uint32_t mip, std::uint32_t layer, std::int32_t x,
                                     std::int32_t y, std::uint32_t width = 1, std::uint32_t height = 1) {
            return VkBufferImageCopy{.bufferOffset = index * sizeof(std::uint64_t),
                                     .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                          .mipLevel = mip,
                                                          .baseArrayLayer = layer,
                                                          .layerCount = 1},
                                     .imageOffset = {.x = x, .y = y},
                                     .imageExtent = {.width = width, .height = height, .depth = 1}};
        };
        std::array<VkBufferImageCopy, ReflectionProbe::kFaces + 4> regions{};
        for (std::uint32_t face = 0; face < ReflectionProbe::kFaces; ++face) {
            regions[face] = texel_region(face, 0, face, 32, 32);
        }
        regions[6] = texel_region(6, 0, 0, 32, 12);  // above +X centre: the yellow box
        regions[7] = texel_region(7, 0, 0, 51, 32);  // right of +X centre: the cyan box
        regions[8] = texel_region(8, cube.mip_levels() - 1, 0, 0, 0); // last mip +X
        regions[9] = texel_region(9, 0, 0, 0, 0, 64, 64);            // whole +X base face
        vkCmdCopyImageToBuffer(cmd, cube.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                               static_cast<std::uint32_t>(regions.size()), regions.data());
        VkImageMemoryBarrier2 to_sampled = to_transfer;
        to_sampled.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        to_sampled.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        to_sampled.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        to_sampled.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        to_sampled.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to_sampled.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const VkDependencyInfo back{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                    .imageMemoryBarrierCount = 1,
                                    .pImageMemoryBarriers = &to_sampled};
        vkCmdPipelineBarrier2(cmd, &back);
    };
    const std::vector<std::byte> bytes = read_back(gpu, c, kTexels * sizeof(std::uint64_t), record);
    if (bytes.size() != kTexels * sizeof(std::uint64_t)) {
        return;
    }
    std::array<glm::vec4, ReflectionProbe::kFaces + 3> centres{};
    const std::span<const std::byte> view{bytes};
    const auto texel_at = [&](std::uint32_t i) {
        std::uint64_t texel = 0;
        std::memcpy(&texel, view.subspan(i * sizeof(texel), sizeof(texel)).data(), sizeof(texel));
        return glm::unpackHalf4x16(texel);
    };
    for (std::uint32_t i = 0; i < centres.size(); ++i) {
        centres[i] = texel_at(i);
    }
    glm::vec4 base_mean{0.0f};
    for (std::uint32_t i = 0; i < kFaceTexels; ++i) {
        base_mean += texel_at(ReflectionProbe::kFaces + 3 + i);
    }
    base_mean /= static_cast<float>(kFaceTexels);
    const auto show = [&](std::string_view face, glm::vec4 colour) {
        log::info("         probe {}: ({:.4f}, {:.4f}, {:.4f})", face, colour.r, colour.g, colour.b);
    };
    show("+X centre", centres[0]);
    show("-X centre", centres[1]);
    show("+Y centre", centres[2]);
    show("-Z centre", centres[5]);
    show("+X above centre", centres[6]);
    show("+X right of centre", centres[7]);
    show("last mip +X texel", centres[8]);
    log::info("         probe +X base mean: ({:.4f}, {:.4f}, {:.4f})", base_mean.r, base_mean.g, base_mean.b);
    c.check(probe->captured(), "probe reports a capture");
    c.check(centres[0].r > 0.15f && centres[0].r > 2.0f * centres[0].g && centres[0].r > 2.0f * centres[0].b,
            "the red opaque box lands at the +X face centre");
    // The -X box's material writes this colour only when probe_capturing() is set, grey without it.
    // Blue 0.375 (not 0.875) also pins enabled clear: this is the first capture, binding 7 is the environment
    // stand-in, and it must not be sampled as a local capture.
    c.check(glm::all(glm::lessThan(glm::abs(glm::vec3{centres[1]} - glm::vec3{0.125f, 0.625f, 0.375f}),
                                   glm::vec3{1e-3f})),
            "the flag-reading box lands at the -X face centre shaded with capturing set and enabled clear");
    c.check(centres[2].g > 0.2f && centres[2].g > 2.0f * centres[2].r,
            "the green opaque box lands at the +Y face centre");
    c.check(centres[5].r > 0.2f && centres[5].b > 0.2f && centres[5].g < 0.5f * centres[5].r,
            "the magenta transparent box lands at the -Z face centre");
    c.check(centres[6].r > 0.15f && centres[6].g > 0.15f && centres[6].b < 0.5f * centres[6].r,
            "the yellow box lands above the +X centre (+Y is up on the face)");
    c.check(centres[7].g > 0.15f && centres[7].b > 0.15f && centres[7].r < 0.5f * centres[7].g,
            "the cyan box lands right of the +X centre (-Z is right on the face)");
    // Successive 2x2 box blits in FP16: the last texel is the base mean up to rounding at each level.
    c.check(glm::all(glm::lessThan(glm::abs(glm::vec3{centres[8]} - glm::vec3{base_mean}), glm::vec3{0.01f})),
            "the last mip texel is the mean of the +X base face (mip chain built)");
}

// Reflection probe sampling (PLAN 10.2g): binding 7 read along a ray of the test's choosing (probe_sampling_test.frag),
// box-projected from the capture's anchor, in the main view and inside a capture, where it holds the previous one. The
// captured scenes are opaque boxes under a bright sun.
void test_reflection_probe_sampling(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: reflection probe sampling (box projection, previous capture)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto pipelines = create_lit_pipelines(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                          "self-test probe sampling lit");
    auto sky = create_sky_pipeline(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                   "self-test probe sampling sky");
    auto probe = ReflectionProbe::create(gpu, {.face_size = 64});
    auto pool = MeshPool::create(gpu, {.max_vertices = 4096, .max_indices = 8192});
    if (!c.expect(pipelines, "probe lit pipelines created") || !c.expect(sky, "probe sky pipeline created") ||
        !c.expect(probe, "reflection probe created") || !c.expect(pool, "mesh pool created")) {
        return;
    }
    UploadBatch upload{gpu};
    auto box = pool->add(upload, procgen::box(glm::vec3{1.0f}));
    auto uploaded = upload.submit();
    auto sampling = add_lit_material(gpu, r.cache, r.pipelines,
                                     {.fragment_shader = "probe_sampling_test.frag",
                                      .debug_name = "self-test probe sampling"});
    // Again in the probe's format, for a draw inside a capture.
    auto probe_sampling = add_lit_material(gpu, r.cache, *pipelines,
                                           {.fragment_shader = "probe_sampling_test.frag",
                                            .debug_name = "self-test probe sampling in capture"});
    if (!c.expect(box, "box added") || !c.expect(uploaded, "meshes uploaded") ||
        !c.expect(sampling, "probe sampling material added") ||
        !c.expect(probe_sampling, "probe sampling-in-capture material added")) {
        return;
    }
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    constexpr float kLodScale = 6.0f; // 64² probe: 7 mips
    const auto frame = [&](float flags, glm::vec3 anchor, glm::vec3 box_centre, glm::vec3 half_extents,
                           float sun_power = 0.3f) {
        FrameData data = make_frame_data(camera, 1.0f,
                                         SunLight{.direction = {0.0f, 1.0f, 0.4f}, .color = glm::vec3{sun_power}},
                                         0.0f);
        data.probe_position = glm::vec4{anchor, flags};
        data.probe_box_centre = glm::vec4{box_centre, kLodScale};
        data.probe_box_half_extents = glm::vec4{half_extents, 0.0f};
        return data;
    };
    const auto box_at = [&](glm::vec3 position, glm::vec3 scale, glm::vec3 color,
                            std::uint32_t material = kDefaultMaterial, glm::vec4 params = glm::vec4{0.0f}) {
        return MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, position), scale),
                        .mesh = *box,
                        .color = glm::vec4{color, 1.0f},
                        .roughness = 0.06f,
                        .material = material,
                        .params = params};
    };
    // One capture submission, waited: slot 0 is then free to reuse (reflection_probe.hpp's slot contract).
    const auto capture = [&](std::span<const MeshDraw> draws, glm::vec3 anchor, const FrameData& base) {
        auto commands = OneShotCommands::begin(gpu);
        if (!c.expect(commands, "one-shot command buffer begun")) {
            return false;
        }
        const bool recorded = record_reflection_probe_capture(commands->cmd(), *probe, *pipelines, *pool,
                                                              r.environment, r.shadow_map, *sky, base, anchor, draws, 0);
        c.check(recorded, "probe capture recorded");
        return recorded && c.expect(commands->submit_and_wait(), "probe capture submitted");
    };
    // Capture, then read the centre texel of one face back in the same submission.
    const auto capture_face_centre = [&](std::span<const MeshDraw> draws, glm::vec3 anchor, const FrameData& base,
                                         std::uint32_t face) -> std::optional<glm::vec4> {
        bool recorded = false;
        const std::vector<std::byte> bytes = read_back(gpu, c, sizeof(std::uint64_t), [&](VkCommandBuffer cmd,
                                                                                          VkBuffer dst) {
            recorded = record_reflection_probe_capture(cmd, *probe, *pipelines, *pool, r.environment, r.shadow_map,
                                                       *sky, base, anchor, draws, 0);
            if (!recorded) {
                return; // no capture recorded: don't copy the stale cube and pass on its texel
            }
            const Image& cube = probe->current();
            const auto barrier = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src_stage,
                                     VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                                     VkAccessFlags2 dst_access) {
                const VkImageMemoryBarrier2 image_barrier{
                    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                    .srcStageMask = src_stage,
                    .srcAccessMask = src_access,
                    .dstStageMask = dst_stage,
                    .dstAccessMask = dst_access,
                    .oldLayout = from,
                    .newLayout = to,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = cube.handle(),
                    .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                         .levelCount = cube.mip_levels(),
                                         .layerCount = ReflectionProbe::kFaces},
                };
                const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                                  .imageMemoryBarrierCount = 1,
                                                  .pImageMemoryBarriers = &image_barrier};
                vkCmdPipelineBarrier2(cmd, &dependency);
            };
            barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{.imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                                .baseArrayLayer = face,
                                                                .layerCount = 1},
                                           .imageOffset = {.x = 32, .y = 32},
                                           .imageExtent = {.width = 1, .height = 1, .depth = 1}};
            vkCmdCopyImageToBuffer(cmd, cube.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
            barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        });
        c.check(recorded, "probe capture recorded");
        if (!recorded || bytes.size() != sizeof(std::uint64_t)) {
            return std::nullopt;
        }
        std::uint64_t texel = 0;
        std::memcpy(&texel, bytes.data(), sizeof(texel));
        return glm::unpackHalf4x16(texel);
    };
    // The centre pixel of the main view, with the probe bound on binding 7 (or the environment stand-in for a null
    // ProbeInput).
    const auto centre = [&](const FrameData& data, std::span<const MeshDraw> draws,
                            const ProbeInput& probe_input) -> std::optional<glm::vec3> {
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return std::nullopt;
        }
        const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
        const std::vector<std::byte> bytes =
            read_back(gpu, c, pixel_count * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                record_offscreen_test(cmd, dst, r.output, &r.depth, [&](VkCommandBuffer pass) {
                    record_mesh_draws(pass, r.pipelines, *pool, r.environment, r.shadow_map,
                                      r.frame_data.device_address(), draws, MaterialPass::Opaque, {}, false,
                                      probe_input);
                });
            });
        if (bytes.size() != pixel_count * sizeof(glm::vec4)) {
            return std::nullopt;
        }
        std::vector<glm::vec4> pixels(pixel_count);
        std::memcpy(pixels.data(), bytes.data(), bytes.size());
        return glm::vec3{pixels[pixel_count / 2]};
    };
    const auto looking = [&](glm::vec3 ray) {
        return box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f}, *sampling, glm::vec4{ray, 0.0f});
    };
    const auto show = [&](std::string_view name, glm::vec3 colour) {
        log::info("         {:28}: ({:.4f}, {:.4f}, {:.4f})", name, colour.r, colour.g, colour.b);
    };

    // Parallax formula on the CPU (the GPU case below proves the shader's): a downward ray from (1, 0, 0) meets
    // the box's floor at (1, -2, 0), so from the anchor (2, 1, 0) it samples along (-1, -3, 0).
    const glm::vec3 corrected = probe_box_direction_reference({1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
                                                              {2.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
                                                              {4.0f, 1.0f, 4.0f});
    c.check(glm::length(corrected - glm::normalize(glm::vec3{-1.0f, -3.0f, 0.0f})) < 1e-6f,
            "box projection aims the sample at the box floor point from the anchor");
    c.check(probe_box_direction_reference({1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {2.0f, 1.0f, 0.0f},
                                          {0.0f, -1.0f, 0.0f}, glm::vec3{0.0f}) == glm::vec3{0.0f, -1.0f, 0.0f},
            "no probe box samples the ray plain");

    // Probe in probe: a box on -X looking along +X at a red box. The first capture samples the environment (no previous
    // capture); the second samples the first capture and shows the red box; the third is identical to the second
    // (determinism once warmed up).
    {
        const std::array draws{
            box_at({3.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, {0.8f, 0.1f, 0.1f}),
            box_at({-3.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, glm::vec3{1.0f}, *probe_sampling,
                   glm::vec4{1.0f, 0.0f, 0.0f, 0.0f}),
        };
        const FrameData base = frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{10.0f}, 3.0f);
        const auto first = capture_face_centre(draws, glm::vec3{0.0f}, base, 1); // -X face
        const auto second = capture_face_centre(draws, glm::vec3{0.0f}, base, 1);
        const auto third = capture_face_centre(draws, glm::vec3{0.0f}, base, 1);
        if (!first || !second || !third) {
            return;
        }
        show("probe in probe, first", glm::vec3{*first});
        show("probe in probe, second", glm::vec3{*second});
        c.check(first->g > first->r, "the first capture's draw samples the environment, not the red box");
        c.check(second->r > 1.5f * second->g && second->r > 1.5f * second->b,
                "the second capture's draw shows the red box from the previous capture");
        c.check(glm::all(glm::lessThan(glm::abs(glm::vec3{*third} - glm::vec3{*second}), glm::vec3{1e-4f})),
                "two captures of a static scene give identical centre pixels");
        c.check(probe->capture_position() == glm::vec3{0.0f}, "the probe records the capture anchor");
        // Moved anchor: scene and anchor both shift +8 in Y. The box's ray (+X from (-2.5, 8, 0)) meets
        // the probe box at (10, 8, 0); box-projected from the previous capture's anchor (the origin) that
        // samples the previous cube along (10, 8, 0), well above the red box, so it reads the environment
        // again. Sampling it from the new anchor (0, 8, 0) instead would aim along +X and mirror the red box,
        // so green-dominant here pins the previous anchor in the face frame data.
        const std::array moved_draws{
            box_at({3.0f, 8.0f, 0.0f}, glm::vec3{1.0f}, {0.8f, 0.1f, 0.1f}),
            box_at({-3.0f, 8.0f, 0.0f}, glm::vec3{1.0f}, glm::vec3{1.0f}, *probe_sampling,
                   glm::vec4{1.0f, 0.0f, 0.0f, 0.0f}),
        };
        const auto moved = capture_face_centre(moved_draws, glm::vec3{0.0f, 8.0f, 0.0f}, base, 1);
        if (!moved) {
            return;
        }
        show("probe in probe, moved", glm::vec3{*moved});
        c.check(moved->g > moved->r,
                "a capture from a moved anchor samples the previous cube from its own anchor");
        c.check(probe->capture_position() == glm::vec3{0.0f, 8.0f, 0.0f},
                "the probe records the moved capture anchor for the main view");
    }

    // The main view, with parallax: the ray (0.8, 0, -0.6) from the box's face (0, 0, 0.5) meets
    // the probe box (centre origin, half extents 2) at (2, 0, -1); from the anchor (0, 2, 0.5) that direction
    // holds a red box, while the uncorrected ray direction holds a blue one, so
    // red at the centre is the probe, box-projected. Disabled, the same face reads the uniform environment
    // (green-dominant), identically whether binding 7 holds the probe or the environment stand-in.
    {
        const glm::vec3 anchor{0.0f, 2.0f, 0.5f};
        const glm::vec3 ray{0.8f, 0.0f, -0.6f};
        const glm::vec3 corrected_dir = probe_box_direction_reference({0.0f, 0.0f, 0.5f}, ray, anchor,
                                                                      glm::vec3{0.0f}, glm::vec3{2.0f});
        const std::array capture_draws{
            box_at(anchor + (3.0f * corrected_dir), glm::vec3{0.35f}, {0.8f, 0.1f, 0.1f}),
            box_at(anchor + (3.0f * ray), glm::vec3{0.35f}, {0.1f, 0.1f, 0.8f}),
        };
        if (!capture(capture_draws, anchor,
                     frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}, 3.0f))) {
            return;
        }
        const std::array draws{looking(ray)};
        const auto enabled = centre(frame(kProbeFlagEnabled, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}), draws,
                                    probe->input());
        const auto disabled = centre(frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}), draws, probe->input());
        const auto disabled_stand_in =
            centre(frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}), draws, ProbeInput{});
        if (!enabled || !disabled || !disabled_stand_in) {
            return;
        }
        show("ray through probe", *enabled);
        show("ray, probe disabled", *disabled);
        c.check(enabled->r > 1.5f * enabled->g && enabled->r > 1.5f * enabled->b,
                "a ray towards a red box reads it through the probe, box-projected");
        c.check(disabled->g > disabled->r && disabled->g > disabled->b,
                "with the probe disabled the same ray reads the environment");
        c.check(glm::length(*disabled - *disabled_stand_in) < 1e-6f,
                "probe disabled is identical with the probe or the environment bound on binding 7");
    }

}

} // namespace

void reflections_tests(const GpuContext& gpu, Checker& c)
{
    test_reflection_probe_capture(gpu, c);
    test_reflection_probe_sampling(gpu, c);
}

} // namespace kiln::render_tests

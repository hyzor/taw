// Shadow maps, the glass sphere's sun shadow and ambient occlusion.

#include "references.hpp"
#include "lit_support.hpp"
#include "topics.hpp"

#include "kiln/core/log.hpp"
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;
using testing::record_offscreen_test;

float max_component(glm::vec3 v)
{
    return std::max({v.x, v.y, v.z});
}

// Screen-space ambient occlusion (ambient_occlusion.hpp) on a 1 m block standing on a wide floor, seen from above: the
// floor against the block's foot darkens, the open floor stays as it was, and what the sun adds is the same either way.
// Without FrameData::shadow.z the bound image must not be read at all.
void test_ambient_occlusion(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: screen-space ambient occlusion");
    constexpr VkExtent2D kExtent{.width = 257, .height = 257};
    constexpr std::size_t kPixels = std::size_t{kExtent.width} * kExtent.height;
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    // Its own depth: the offscreen helper takes r.depth over without waiting for earlier uses.
    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = kExtent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kAmbientOcclusionDepthUsage,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test ambient occlusion depth"});
    auto images = AmbientOcclusionImages::create(gpu, kExtent);
    auto pass = AmbientOcclusion::create(gpu, r.cache, VK_FORMAT_D32_SFLOAT);
    if (!c.expect(depth, "ambient occlusion depth created") || !c.expect(images, "ambient occlusion images created") ||
        !c.expect(pass, "ambient occlusion pipelines created")) {
        return;
    }
    const Camera camera{.position = {0.0f, 4.0f, 5.0f}, .orientation = yaw_pitch_orientation(0.0f, -0.7f)};
    const std::array draws{
        MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, -0.5f, 0.0f}),
                                     glm::vec3{8.0f, 0.5f, 8.0f}),
                 .mesh = r.box,
                 .color = glm::vec4{0.5f, 0.5f, 0.5f, 1.0f},
                 .roughness = 1.0f},
        MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.5f, 0.0f}), glm::vec3{0.5f}),
                 .mesh = r.box,
                 .color = glm::vec4{0.5f, 0.5f, 0.5f, 1.0f},
                 .roughness = 1.0f},
    };
    const AmbientOcclusionInput input{.visibility = images->visibility.view(), .sampler = pass->samplers.depth.handle()};
    glm::mat4 view_projection{1.0f};
    const auto render = [&](float sun_strength, bool enabled) {
        FrameData data = make_frame_data(
            camera, 1.0f, SunLight{.direction = {0.3f, 1.0f, 0.6f}, .color = glm::vec3{sun_strength}}, 0.0f);
        data.shadow.z = enabled ? 1.0f : 0.0f;
        view_projection = data.projection * data.view;
        std::vector<glm::vec4> pixels;
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return pixels;
        }
        const std::vector<std::byte> bytes =
            read_back(gpu, c, kPixels * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                testing::test_barrier(
                    cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                record_ambient_occlusion(cmd, *pass, *images, *depth, r.pipelines, r.pool,
                                         r.frame_data.device_address(), draws);
                record_offscreen_test(cmd, dst, r.output, &r.depth, [&](VkCommandBuffer scene) {
                    record_mesh_draws(scene, r.pipelines, r.pool, r.environment, r.shadow_map,
                                      r.frame_data.device_address(), draws, MaterialPass::Opaque, {}, false, {}, input);
                });
            });
        if (bytes.size() == kPixels * sizeof(glm::vec4)) {
            pixels.resize(kPixels);
            std::memcpy(pixels.data(), bytes.data(), bytes.size());
        }
        return pixels;
    };
    const std::vector<glm::vec4> plain = render(0.0f, false);
    const std::vector<glm::vec4> occluded = render(0.0f, true);
    const std::vector<glm::vec4> sunny = render(3.0f, false);
    const std::vector<glm::vec4> sunny_occluded = render(3.0f, true);
    if (plain.empty() || occluded.empty() || sunny.empty() || sunny_occluded.empty()) {
        return;
    }
    const auto pixel = [&](glm::vec3 world) {
        const glm::vec4 clip = view_projection * glm::vec4{world, 1.0f};
        const glm::vec2 at = (glm::vec2{clip} / clip.w * 0.5f + 0.5f) * glm::vec2{kExtent.width, kExtent.height};
        return (static_cast<std::size_t>(at.y) * kExtent.width) + static_cast<std::size_t>(at.x);
    };
    const std::size_t foot = pixel({0.0f, 0.0f, 0.56f}); // the floor 6 cm in front of the block
    const std::size_t near = pixel({0.0f, 0.0f, 0.9f});
    const std::size_t open = pixel({0.0f, 0.0f, 2.2f}); // past the radius from the block
    const auto kept = [&](std::size_t i) { return occluded[i].g / plain[i].g; };
    log::info("         ambient light kept: at the foot {:.3f}, 40 cm out {:.3f}, open floor {:.3f}", kept(foot),
              kept(near), kept(open));
    c.check(kept(foot) > 0.4f && kept(foot) < 0.8f, "the floor at a block's foot loses ambient light");
    c.check(kept(near) > kept(foot) + 0.05f && kept(near) < 0.99f, "the shade fades away from the block");
    c.check(std::abs(kept(open) - 1.0f) < 0.02f, "the open floor keeps its ambient light");
    const float sun = sunny[foot].g - plain[foot].g;
    const float sun_occluded = sunny_occluded[foot].g - occluded[foot].g;
    c.check(sun > 0.1f && std::abs(sun - sun_occluded) < 1e-3f * sun, "ambient occlusion leaves sunlight alone");
}

// The sun's shadow map (HANDBOOK A-040), through the production recording paths (record_shadow_pass(),
// record_mesh_draws()):
// - Depths: a box with its top at y = 0.5 under a sun straight overhead, bounds radius 2 around the origin, writes
//   depth 0.5 + 0.5 × 0.5 / 2 = 0.625 (reverse-Z: nearer the sun is greater) where it covers the map, and the
//   clear value 0 elsewhere.
// - PCF: the near box shadows the far box's front face under a sun 45° to the right. Seen from the camera, a pixel
//   in the umbra gets ambient light only (visibility 0), a pixel well outside gets the full sun (1, which also
//   rules out acne on the 45° receiver), and a pixel on the shadow's top edge something in between.
void test_shadows(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: sun shadow map (depths, PCF)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const Image& map = r.shadow_map.image();
    const std::uint32_t side = map.extent().width;

    // --- Depths -------------------------------------------------------------------------------------------------
    {
        const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
        const FrameData data = make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 1.0f, 0.0f}}, 0.0f,
                                               ShadowBounds{.centre = glm::vec3{0.0f}, .radius = 2.0f});
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        // The second box (clip x 0.45 to 0.75, in the region checked for the clear depth) doesn't cast a shadow.
        const std::array draws{
            MeshDraw{.model = glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}), .mesh = r.box},
            MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{1.2f, 0.0f, 0.0f}), glm::vec3{0.3f}),
                     .mesh = r.box,
                     .casts_shadow = false},
        };
        const auto transition = [&](VkCommandBuffer cmd, VkImageLayout from, VkImageLayout to,
                                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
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
                .image = map.handle(),
                .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = 1},
            };
            const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                              .imageMemoryBarrierCount = 1,
                                              .pImageMemoryBarriers = &image_barrier};
            vkCmdPipelineBarrier2(cmd, &dependency);
        };
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_shadow_pass(cmd, r.shadow_map, r.pipelines, r.pool, r.frame_data.device_address(), draws);
            transition(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT,
                       VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .layerCount = 1},
                .imageExtent = {.width = side, .height = side, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, map.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
            transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        };
        const std::size_t texels = std::size_t{side} * side;
        const std::vector<std::byte> bytes = read_back(gpu, c, texels * sizeof(float), record);
        if (bytes.size() != texels * sizeof(float)) {
            c.check(false, std::format("shadow map read back with {} bytes, expected {}", bytes.size(),
                                       texels * sizeof(float)));
            return;
        }
        std::vector<float> depths(texels);
        std::memcpy(depths.data(), bytes.data(), bytes.size());
        // The box covers clip space ±0.25 on both axes: texel centres strictly inside get its top, those clearly
        // outside the clear value; the one-texel ring on the edge is left out (rasterization rules decide it).
        constexpr float kTop = 0.625f;
        const float inner = 0.375f * static_cast<float>(side);
        const float outer = 0.625f * static_cast<float>(side);
        float worst_top = 0.0f;
        float worst_clear = 0.0f;
        int covered = 0;
        for (std::uint32_t y = 0; y < side; ++y) {
            for (std::uint32_t x = 0; x < side; ++x) {
                const glm::vec2 centre = glm::vec2{x, y} + 0.5f;
                const float depth = depths[(std::size_t{y} * side) + x];
                const bool in_x = centre.x > inner + 1.0f && centre.x < outer - 1.0f;
                const bool in_y = centre.y > inner + 1.0f && centre.y < outer - 1.0f;
                const bool out = centre.x < inner - 1.0f || centre.x > outer + 1.0f || centre.y < inner - 1.0f ||
                                 centre.y > outer + 1.0f;
                if (in_x && in_y) {
                    worst_top = std::isfinite(depth) ? std::max(worst_top, std::abs(depth - kTop))
                                                     : std::numeric_limits<float>::infinity();
                    ++covered;
                } else if (out) {
                    worst_clear = std::isfinite(depth) ? std::max(worst_clear, std::abs(depth))
                                                       : std::numeric_limits<float>::infinity();
                }
            }
        }
        log::info("         depths: {} texels under the box, worst error {:.2e} (top {}), outside {:.2e} (clear 0)",
                  covered, worst_top, kTop, worst_clear);
        c.check(covered > 0 && worst_top < 1e-5f, "shadow map holds the box top's reverse-Z depth under the box");
        c.check(worst_clear == 0.0f, "shadow map keeps the clear depth (0) outside the box, and a draw that doesn't "
                                     "cast a shadow leaves it alone");
    }

    // --- PCF ----------------------------------------------------------------------------------------------------
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 sun_direction = glm::normalize(glm::vec3{1.0f, 0.0f, 1.0f});
    const SunLight sun{.direction = sun_direction, .color = glm::vec3{3.0f}};
    const FrameData data =
        make_frame_data(camera, 1.0f, sun, 0.0f, ShadowBounds{.centre = {0.0f, 0.0f, -1.0f}, .radius = 2.5f});
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const MaterialParams near_material{.albedo = {0.8f, 0.1f, 0.1f}, .roughness = 0.4f};
    const std::vector<glm::vec4> pixels = render_lit_box_pixels(
        gpu, c, r, kExtent, glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}), near_material, true);
    if (pixels.size() != std::size_t{kExtent.width} * kExtent.height) {
        c.check(false, "lit pixels read back");
        return;
    }
    // The far box's front face (z = -1.5, 6.5 in front of the camera) behind a pixel centre.
    const float tan_half_fov = std::tan(camera.vertical_fov * 0.5f);
    const auto far_point = [&](std::uint32_t px, std::uint32_t py) {
        const glm::vec2 ndc = ((glm::vec2{px, py} + 0.5f) / static_cast<float>(kExtent.width) * 2.0f) - 1.0f;
        return glm::vec3{ndc.x * 6.5f * tan_half_fov, -ndc.y * 6.5f * tan_half_fov, -1.5f};
    };
    // The near box (x, y, z within ±0.5) shadows x from -1.5 to -0.5, y within ±0.5 on the far face; left of the
    // near box's silhouette (x < -0.72 there) the shadow is visible.
    const MaterialParams far_material{.albedo = {0.1f, 0.8f, 0.1f}};
    FrameData no_sun = data;
    no_sun.sun_color = glm::vec4{0.0f};
    struct Probe {
        std::string_view name;
        std::uint32_t x;
        std::uint32_t y;
    };
    constexpr std::array kProbes{Probe{.name = "umbra", .x = 12, .y = 16}, Probe{.name = "edge", .x = 12, .y = 14},
                                 Probe{.name = "lit", .x = 12, .y = 10}};
    std::array<float, kProbes.size()> visibility{};
    for (std::size_t i = 0; i < kProbes.size(); ++i) {
        const Probe& probe = kProbes[i];
        const glm::vec3 position = far_point(probe.x, probe.y);
        const glm::vec3 full = lit_reference(data, far_material, position, {0.0f, 0.0f, 1.0f});
        const glm::vec3 ambient = lit_reference(no_sun, far_material, position, {0.0f, 0.0f, 1.0f});
        const glm::vec3 actual{pixels[(std::size_t{probe.y} * kExtent.width) + probe.x]};
        // Green carries the most sunlight: visibility = (actual - ambient) / (full - ambient).
        visibility[i] = (actual.g - ambient.g) / (full.g - ambient.g);
        log::info("         {:5} at ({:+.2f}, {:+.2f}): ({:.4f}, {:.4f}, {:.4f}); ambient only {:.4f}, full sun {:.4f}: "
                  "visibility {:.3f}",
                  probe.name, position.x, position.y, actual.r, actual.g, actual.b, ambient.g, full.g, visibility[i]);
    }
    c.check(std::abs(visibility[0]) < 1e-3f, "PCF: a point in the umbra gets no sunlight");
    c.check(visibility[1] > 0.05f && visibility[1] < 0.95f, "PCF: a point on the shadow edge is partly lit");
    c.check(std::abs(visibility[2] - 1.0f) < 1e-3f, "PCF: a point outside the shadow gets all of it (no acne)");
}

// The sun shadow map's near layer (NearShadow), through the production recording paths:
// - Matrices: the near view keeps the bounds' depth range and moves in whole texels; a radius that adds nothing is none.
// - Contact: a block standing on the far box's front face, the sun 45 degrees to its right. 2 cm from the block's foot
//   the near layer (1 cm texels) is dark, where the bounds' layer alone (8 cm texels) still lets sun in.
// - Agreement: the near box shades the far box's face from outside the near view's radius. Wherever the bounds' layer
//   alone says fully lit or fully dark, inside the near view, across its blend and outside, so does the pair.
void test_near_shadow(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: sun shadow map's near layer (snapping, contact, blend)");
    const glm::vec3 sun_direction = glm::normalize(glm::vec3{1.0f, 0.0f, 1.0f});
    const SunLight sun{.direction = sun_direction, .color = glm::vec3{3.0f}};

    // --- Matrices -----------------------------------------------------------------------------------------------
    {
        const glm::vec3 slanted = glm::normalize(glm::vec3{0.4f, 0.8f, 0.3f});
        const ShadowBounds bounds{.centre = {3.0f, 1.0f, -50.0f}, .radius = 70.0f};
        constexpr float kHalfTexels = 1024.0f; // clip units to texels of a 2048 map
        const glm::vec4 still{2.0f, 0.5f, -41.0f, 1.0f};
        const glm::vec4 in_bounds = sun_shadow_matrix(slanted, bounds) * still;
        const auto project = [&](glm::vec3 centre) {
            return sun_near_shadow_matrix(slanted, bounds, {.centre = centre, .radius = 10.0f, .map_size = 2048}) * still;
        };
        const glm::vec4 start = project({0.0f, 0.5f, -40.0f});
        float worst_fraction = 0.0f;
        float worst_depth = 0.0f;
        float moved = 0.0f;
        for (int i = 1; i <= 200; ++i) { // 0.6 m in steps of 3 mm, a third of a texel
            const glm::vec4 now = project(glm::vec3{0.0f, 0.5f, -40.0f} + (0.003f * static_cast<float>(i) *
                                                                           glm::vec3{0.6f, 0.0f, -0.8f}));
            const glm::vec2 texels = glm::vec2{now - start} * kHalfTexels;
            const glm::vec2 fraction = glm::abs(texels - glm::round(texels));
            worst_fraction = std::max({worst_fraction, fraction.x, fraction.y});
            worst_depth = std::max(worst_depth, std::abs(now.z - in_bounds.z));
            moved = std::max({moved, std::abs(texels.x), std::abs(texels.y)});
        }
        log::info("         a still point moved up to {:.0f} texels, at most {:.4f} off a whole one", moved,
                  worst_fraction);
        c.check(moved > 10.0f && worst_fraction < 0.01f, "the near view follows its centre in whole texels");
        c.check(worst_depth == 0.0f, "the near view keeps the shadow bounds' depth range");

        const FrameData none = make_frame_data(Camera{}, 1.0f, sun, 0.0f, bounds);
        const FrameData wider =
            make_frame_data(Camera{}, 1.0f, sun, 0.0f, bounds, {}, {.radius = bounds.radius, .map_size = 2048});
        c.check(none.shadow_near.x == 0.0f && none.sun_near_view_projection == none.sun_view_projection &&
                    wider.shadow_near.x == 0.0f && wider.sun_near_view_projection == wider.sun_view_projection,
                "without a near view, or with one no smaller than the bounds, the bounds' view alone is used");
    }

    constexpr VkExtent2D kExtent{.width = 65, .height = 65};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    constexpr float kFaceZ = -1.5f; // the far box's front face, the receiver
    const ShadowBounds bounds{.centre = {0.0f, 0.0f, -1.0f}, .radius = 2.5f};
    // The point of the face behind a pixel's centre, for a camera looking along -Z.
    const auto face_point = [&](const Camera& camera, std::uint32_t px, std::uint32_t py) {
        const float reach = (camera.position.z - kFaceZ) * std::tan(camera.vertical_fov * 0.5f);
        const glm::vec2 ndc = ((glm::vec2{px, py} + 0.5f) / static_cast<float>(kExtent.width) * 2.0f) - 1.0f;
        return glm::vec3{camera.position.x + (ndc.x * reach), camera.position.y - (ndc.y * reach), kFaceZ};
    };
    const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
    // Share of the sun reaching every pixel, between the same picture without shadows and without the sun; empty on
    // failure.
    const auto visibilities = [&](const Camera& camera, const glm::mat4& block, const NearShadow& near_view) {
        const FrameData shadowed = make_frame_data(camera, 1.0f, sun, 0.0f, bounds, {}, near_view);
        const FrameData full = make_frame_data(camera, 1.0f, sun, 0.0f);
        FrameData ambient = full;
        ambient.sun_color = glm::vec4{0.0f};
        std::array<std::vector<glm::vec4>, 3> images;
        std::vector<float> result;
        for (std::size_t i = 0; const FrameData* data : std::array<const FrameData*, 3>{&shadowed, &full, &ambient}) {
            if (r.frame_data.write(std::as_bytes(std::span{data, 1})) != VK_SUCCESS) {
                return result;
            }
            images[i] = render_lit_box_pixels(gpu, c, r, kExtent, block, {.albedo = {0.8f, 0.1f, 0.1f}}, true);
            if (images[i].size() != pixel_count) {
                return result;
            }
            ++i;
        }
        result.reserve(pixel_count);
        for (std::size_t i = 0; i < pixel_count; ++i) {
            result.push_back((images[0][i].g - images[2][i].g) / (images[1][i].g - images[2][i].g));
        }
        return result;
    };

    // --- Contact ------------------------------------------------------------------------------------------------
    {
        // A 20 cm block on the face, x within 10 cm of 0; its shadow runs from its foot at x = -0.1 to x = -0.3.
        const glm::mat4 block =
            glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.0f, kFaceZ + 0.1f}), glm::vec3{0.1f});
        const Camera camera{.position = {-0.25f, 0.0f, kFaceZ + 0.4f}};
        const std::vector<float> fine =
            visibilities(camera, block, {.centre = {0.0f, 0.0f, kFaceZ}, .radius = 0.32f, .map_size = kLitShadowMapSize});
        const std::vector<float> coarse = visibilities(camera, block, {});
        if (fine.size() != pixel_count || coarse.size() != pixel_count) {
            c.check(false, "contact shadow pixels read back");
            return;
        }
        const std::uint32_t row = kExtent.height / 2;
        std::uint32_t foot = 0; // the last pixel at least 1 cm clear of the block
        while (foot + 1 < kExtent.width && face_point(camera, foot + 1, row).x < -0.11f) {
            ++foot;
        }
        const std::size_t index = (std::size_t{row} * kExtent.width) + foot;
        const float gap = -0.1f - face_point(camera, foot, row).x;
        log::info("         {:.1f} cm from the block's foot: visibility {:.3f}, with the bounds' layer alone {:.3f}",
                  gap * 100.0f, fine[index], coarse[index]);
        c.check(gap < 0.02f && fine[index] < 0.1f, "a block's shadow starts within 2 cm of its foot");
        c.check(coarse[index] > fine[index] + 0.2f, "which the bounds' layer alone can't show");
    }

    // --- Agreement ----------------------------------------------------------------------------------------------
    {
        const glm::mat4 block = glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}); // 1.9 m from the near view's centre
        const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
        const NearShadow near_view{.centre = {-1.0f, 0.5f, kFaceZ}, .radius = 0.6f, .map_size = kLitShadowMapSize};
        const std::vector<float> pair = visibilities(camera, block, near_view);
        const std::vector<float> alone = visibilities(camera, block, {});
        if (pair.size() != pixel_count || alone.size() != pixel_count) {
            c.check(false, "near layer pixels read back");
            return;
        }
        const glm::mat4 view = sun_near_shadow_matrix(sun_direction, bounds, near_view);
        std::array<int, 2> inside{}; // pixels compared well inside the near view: dark, lit
        int blended = 0;
        float worst = 0.0f;
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const glm::vec3 position = face_point(camera, static_cast<std::uint32_t>(i % kExtent.width),
                                                  static_cast<std::uint32_t>(i / kExtent.width));
            const bool dark = std::abs(alone[i]) < 1e-3f;
            // The face's own pixels: within it, and left of the near box as the camera sees it.
            if (position.x < -1.45f || position.x > -0.75f || std::abs(position.y) > 1.45f ||
                (!dark && std::abs(alone[i] - 1.0f) > 1e-3f)) {
                continue;
            }
            worst = std::isfinite(pair[i]) ? std::max(worst, std::abs(pair[i] - alone[i]))
                                           : std::numeric_limits<float>::infinity();
            const glm::vec2 across = glm::abs(glm::vec2{view * glm::vec4{position, 1.0f}});
            const float edge = std::max(across.x, across.y);
            if (edge < 0.75f) {
                ++inside[dark ? 0 : 1];
            } else if (edge < 0.87f) { // lighting.glsl blends from 1 - 8/64 - 0.1 to 1 - 8/64
                ++blended;
            }
        }
        log::info("         {} dark and {} lit pixels inside the near view, {} in its blend: worst difference {:.2e}",
                  inside[0], inside[1], blended, worst);
        c.check(inside[0] > 0 && inside[1] > 0 && blended > 0 && worst < 2e-3f,
                "the near layer agrees with the bounds' layer inside, across the blend and outside, also for the shadow "
                "of a caster outside its radius");
    }
}

// Sun occluders (HANDBOOK A-044): a glass sphere between the overhead sun and a horizontal receiver face (the top of
// a box at y = -1.5, camera above looking down), with no shadow casters. The receiver is a floor because that is what
// the model is exact for: since A-066 the effect fades out on vertical receivers, which the last case checks. Every
// pixel of the face matches sun_occlusion_reference() through lit_reference(); with IOR 1 the shadow is the tint
// alone; with IOR 1.5 the sphere focuses the sun: a bright core, a dark ring around it. With a sun transmittance shader
// tinting the sphere's -X side, the light carries that tint to the other side (the face lies past the crossing).
void test_sun_occluders(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: sun occluders (glass sphere shadows)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65}; // odd: the centre pixel looks along the view axis
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const Camera camera{.position = {0.0f, 5.0f, 0.0f},
                        .orientation = yaw_pitch_orientation(0.0f, -0.5f * std::numbers::pi_v<float>)}; // looking down
    const glm::vec3 l{0.0f, 1.0f, 0.0f}; // the sun overhead, behind the camera: the face is lit square on
    const SunLight sun{.direction = l, .color = glm::vec3{3.0f}};
    const MaterialParams receiver_material{.albedo = {0.1f, 0.8f, 0.1f}};
    // The receiver: a box whose top face (y = -1.5, x and z within +-1.5) is the floor the sphere shades. The
    // harness's far box sits off to -Z and never covers the checked pixels.
    const glm::mat4 receiver_model =
        glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, -3.0f, 0.0f}), glm::vec3{1.5f});
    constexpr float kRadius = 1.0f;
    constexpr float kDistance = 2.25f; // from the sphere's centre to the face, along the sun
    const glm::vec3 centre{0.0f, -1.5f + kDistance, 0.0f};
    const float tan_half_fov = std::tan(camera.vertical_fov * 0.5f);
    const auto face_point = [&](std::uint32_t px, std::uint32_t py) { // the face (y = -1.5) behind a pixel centre
        const glm::vec2 ndc = ((glm::vec2{px, py} + 0.5f) / static_cast<float>(kExtent.width) * 2.0f) - 1.0f;
        return glm::vec3{ndc.x * 6.5f * tan_half_fov, -1.5f, ndc.y * 6.5f * tan_half_fov};
    };
    const FrameData unoccluded = make_frame_data(camera, 1.0f, sun, 0.0f);
    // Whether any of the rings lighting `position` entered within two transmittance texels of the pattern's edge
    // (x = centre - 0.1 R), following sun_occlusion_reference()'s rings.
    const auto near_pattern_edge = [&](const FrameData& data, glm::vec3 position, const TransmittancePattern& pattern) {
        constexpr float kTexel = 2.0f * 2.5f / static_cast<float>(kLitTransmittanceSize); // bounds radius 2.5
        const glm::vec3 to_centre = pattern.centre - position;
        const float d = glm::dot(to_centre, l);
        const glm::vec3 lateral = (d * l) - to_centre;
        const float rho = glm::length(lateral);
        const glm::vec3 outward = rho > 1e-6f ? lateral / rho : fallback_outward(l);
        const float blur = 0.5f * kSunSinRadius * d / kRadius; // the rings' Gaussian width
        float previous = 0.0f;
        bool has_previous = true;
        for (int k = 0; k < kLensSamples; ++k) {
            const float b = (static_cast<float>(k) + 0.5f) / static_cast<float>(kLensSamples);
            const float landing = sphere_landing_reference(b, data.occluder_glass[0].a, d / kRadius);
            if (landing > 1e5f) {
                has_previous = false;
                continue;
            }
            const float width = std::max(blur, has_previous ? 0.75f * std::abs(landing - previous) : 0.0f);
            previous = landing;
            has_previous = true;
            const float ring = std::abs(landing);
            if (std::abs((rho / kRadius) - ring) > 4.0f * width) {
                continue;
            }
            // Every map lookup of ring_transmittance_reference() that carries weight.
            const glm::vec3 toward = outward * (landing < 0.0f ? -1.0f : 1.0f);
            const glm::vec3 across = glm::cross(l, toward);
            const float spread = (rho / kRadius) * ring / (width * width);
            for (int j = 0; j < 8; ++j) {
                const float phi = static_cast<float>(j) * (std::numbers::pi_v<float> / 4.0f);
                if (j > 0 && (spread >= 32.0f || std::exp(spread * (std::cos(phi) - 1.0f)) < 1e-3f)) {
                    continue;
                }
                const float entry_x = ((std::cos(phi) * toward.x) + (std::sin(phi) * across.x)) * b * kRadius;
                if (std::abs(entry_x + (0.1f * pattern.radius)) < 2.0f * kTexel) {
                    return true;
                }
            }
        }
        return false;
    };
    FrameData no_sun = unoccluded;
    no_sun.sun_color = glm::vec4{0.0f};

    struct Result {
        float worst_error = 0.0f;  // GPU vs CPU, relative to the pixel's value
        glm::vec3 centre{0.0f};    // sun visibility at the sphere's axis
        float ring = 0.0f;         // brightest visibility 0.6..0.85 R off the axis
        float outside = 0.0f;      // worst darkening (1 - visibility) beyond 1.15 R
        float worst_unchanged = 0.0f; // worst |visibility - 1| anywhere on the face
        glm::vec3 left{0.0f};      // sun visibility two pixels left and right of the axis
        glm::vec3 right{0.0f};
    };
    // With `pattern`: shadow bounds (the transmittance map's view) around the sphere, and the pattern drawn into it.
    const auto run = [&](const SunOccluder& occluder,
                         const TransmittancePattern* pattern = nullptr) -> std::optional<Result> {
        const ShadowBounds bounds =
            pattern != nullptr ? ShadowBounds{.centre = glm::vec3{0.0f}, .radius = 2.5f} : ShadowBounds{};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, bounds, std::span{&occluder, 1});
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return std::nullopt;
        }
        std::vector<MeshDraw> extra;
        if (pattern != nullptr) {
            extra.push_back(MeshDraw{
                .model = glm::scale(glm::translate(glm::mat4{1.0f}, occluder.centre), glm::vec3{occluder.radius}),
                .mesh = r.box,
                .material = r.pattern_material,
                .params = glm::vec4{pattern->radius, pattern->tint},
                .casts_shadow = false});
        }
        const std::vector<glm::vec4> pixels =
            render_lit_box_pixels(gpu, c, r, kExtent, receiver_model, receiver_material, pattern != nullptr, extra);
        if (pixels.size() != std::size_t{kExtent.width} * kExtent.height) {
            c.check(false, "occluder pixels read back");
            return std::nullopt;
        }
        Result result;
        for (std::uint32_t y = 0; y < kExtent.height; ++y) {
            for (std::uint32_t x = 0; x < kExtent.width; ++x) {
                const glm::vec3 position = face_point(x, y);
                if (std::abs(position.x) > 1.4f || std::abs(position.z) > 1.4f) {
                    continue; // off the face, or too close to its edge
                }
                if (pattern != nullptr && position.z < -1.05f) {
                    // The pattern case alone draws the shadow pass, and the harness's far box (top y = 1.5,
                    // z <= -1.5) shadows the receiver's -Z strip: its PCF edge reaches ~5 shadow texels
                    // (5 * 2 * 2.5 / 64 = 0.39 m) past z = -1.5. lit_reference() has no shadow map, so those
                    // pixels can't match it; the pattern assertions live around the axis, well clear of here.
                    continue;
                }
                const glm::vec3 normal{0.0f, 1.0f, 0.0f};
                const glm::vec3 actual{pixels[(std::size_t{y} * kExtent.width) + x]};
                const glm::vec3 expected =
                    lit_reference(data, receiver_material, position, normal, kLitAmbient, pattern);
                const glm::vec3 ambient = lit_reference(no_sun, receiver_material, position, normal);
                const glm::vec3 full = lit_reference(unoccluded, receiver_material, position, normal);
                const float error = glm::length(actual - expected) / glm::length(expected);
                // Not compared where the map filters the pattern's edge (the CPU's pattern is sharp).
                if (pattern == nullptr || !near_pattern_edge(data, position, *pattern)) {
                    result.worst_error = std::isfinite(error) ? std::max(result.worst_error, error)
                                                              : std::numeric_limits<float>::infinity();
                }
                const glm::vec3 visibility = (actual - ambient) / (full - ambient);
                const float rho = glm::length(glm::vec2{position.x, position.z});
                if (y == kExtent.height / 2 && x == (kExtent.width / 2) - 2) {
                    result.left = visibility;
                } else if (y == kExtent.height / 2 && x == (kExtent.width / 2) + 2) {
                    result.right = visibility;
                }
                if (x == kExtent.width / 2 && y == kExtent.height / 2) {
                    result.centre = visibility;
                } else if (rho > 0.6f * kRadius && rho < 0.85f * kRadius) {
                    result.ring = std::max(result.ring, max_component(visibility));
                } else if (rho > 1.15f * kRadius) {
                    result.outside = std::max(result.outside, max_component(1.0f - visibility));
                }
                result.worst_unchanged = std::max(result.worst_unchanged, max_component(glm::abs(visibility - 1.0f)));
            }
        }
        return result;
    };

    // The focused core is steep and bright: there, the GPU's interpolated positions and the CPU's pixel centres differ
    // by enough rounding to move values ~0.5%.
    constexpr float kFocusedTolerance = 1e-2f;
    {
        const glm::vec3 tint{0.5f, 0.8f, 0.9f};
        const auto result = run(SunOccluder{.centre = centre, .radius = kRadius, .transmittance = tint, .ior = 1.0f});
        if (!result) {
            return;
        }
        log::info("         IOR 1: worst GPU/CPU difference {:.2e}; centre visibility ({:.4f}, {:.4f}, {:.4f}), tint "
                  "expected; outside darkening {:.2e}",
                  result->worst_error, result->centre.r, result->centre.g, result->centre.b, result->outside);
        c.check(result->worst_error < 2e-3f, "IOR 1 occluder: lit pixels match sun_occlusion_reference()");
        c.check(glm::all(glm::lessThan(glm::abs(result->centre - tint), glm::vec3{1e-2f})),
                "IOR 1 occluder: the sun behind its centre is its tint (light passes straight)");
        c.check(result->outside < 1e-3f, "IOR 1 occluder: full sun outside its disc");
    }
    {
        // Clear glass of the surrounding medium's index, with soft edges: the light passes unchanged everywhere,
        // the rim included (direct and transmitted light blur alike).
        const auto result =
            run(SunOccluder{.centre = centre, .radius = kRadius, .ior = 1.0f, .softness = 0.25f});
        if (!result) {
            return;
        }
        log::info("         IOR 1, clear, soft: worst GPU/CPU difference {:.2e}; worst |visibility - 1| {:.2e}",
                  result->worst_error, result->worst_unchanged);
        c.check(result->worst_error < 2e-3f, "IOR 1 soft occluder: lit pixels match sun_occlusion_reference()");
        c.check(result->worst_unchanged < 1e-2f, "IOR 1 soft occluder: clear glass passes all the sun, rim included");
        // Beside the ball (the receiver's plane cuts it before the rim rings exit), with the widest softness.
        const SunOccluder beside{.centre = centre, .radius = kRadius, .ior = 1.0f, .softness = 1.0f};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, ShadowBounds{}, std::span{&beside, 1});
        const glm::vec3 receiver = centre - (0.1f * kRadius * l) + glm::vec3{1.01f * kRadius, 0.0f, 0.0f};
        const glm::vec3 visibility = sun_occlusion_reference(data, receiver, glm::vec3{0.0f, 1.0f, 0.0f}, l);
        log::info("         IOR 1, clear, beside the ball: visibility {:.4f}", visibility.g);
        c.check(std::abs(visibility.g - 1.0f) < 1e-2f, "IOR 1 soft occluder: clear glass passes all the sun beside it");
    }
    {
        // Beside a real glass ball the receiver's plane crosses each ring's exit: rings still inside the glass there
        // must move on continuously into their landings. Placing them unbent made the light jump at that plane, a
        // straight edge across the shadow beside the ball (seen on a floor).
        const SunOccluder glass_ball{.centre = centre, .radius = kRadius, .ior = 1.5f};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, ShadowBounds{}, std::span{&glass_ball, 1});
        constexpr int kSteps = 400;
        float worst_jump = 0.0f;
        float previous = -1.0f;
        for (int i = 0; i <= kSteps; ++i) {
            // 0.8 R off the axis, from just outside the ball (0.65 R behind its centre) to 1.3 R behind it.
            const float behind = (0.65f + (0.65f * static_cast<float>(i) / kSteps)) * kRadius;
            const glm::vec3 receiver = centre - (behind * l) + glm::vec3{0.8f * kRadius, 0.0f, 0.0f};
            const float visibility = sun_occlusion_reference(data, receiver, glm::vec3{0.0f, 1.0f, 0.0f}, l).g;
            if (previous >= 0.0f) {
                worst_jump = std::max(worst_jump, std::abs(visibility - previous));
            }
            previous = visibility;
        }
        log::info("         IOR 1.5, beside the ball: largest change between receivers 1.6 mm apart {:.4f}", worst_jump);
        c.check(worst_jump < 0.02f, "IOR 1.5 occluder: the light beside the ball changes smoothly (no edge at the "
                                    "rings' exit planes)");
    }
    {
        const auto result = run(SunOccluder{.centre = centre, .radius = kRadius, .ior = 1.5f});
        if (!result) {
            return;
        }
        log::info("         IOR 1.5: worst GPU/CPU difference {:.2e}; centre visibility {:.4f}; ring brightest "
                  "{:.4f}; outside darkening {:.2e}",
                  result->worst_error, result->centre.g, result->ring, result->outside);
        c.check(result->worst_error < kFocusedTolerance,
                "IOR 1.5 occluder: lit pixels match sun_occlusion_reference()");
        c.check(result->centre.g > 2.0f, "IOR 1.5 occluder: the sphere focuses the sun into a bright core");
        // Rim rays, deviated most, land in a halo: the ring is shadowed but not black.
        c.check(result->ring < 1.0f && result->ring < result->centre.g / 3.0f,
                "IOR 1.5 occluder: a dimmer ring around the core (shadowed, lit only by the halo)");
        c.check(result->outside < 1e-3f, "IOR 1.5 occluder: no shadow outside its disc");
    }
    {
        // The face 0.8 R behind the centre cuts the ball: beside it, rings are still inside the glass at the face's
        // plane (sphere_landing()'s in-glass branch), so the GPU shader's branch is compared with the CPU's here.
        // Pixels inside the ball's cross-section (0.6 R) are skipped by both.
        const glm::vec3 near_face = glm::vec3{0.0f, -1.5f, 0.0f} + (0.8f * kRadius * l);
        const auto result = run(SunOccluder{.centre = near_face, .radius = kRadius, .ior = 1.5f});
        if (!result) {
            return;
        }
        log::info("         IOR 1.5, face cutting the ball: worst GPU/CPU difference {:.2e}", result->worst_error);
        c.check(result->worst_error < kFocusedTolerance,
                "IOR 1.5 occluder cutting the face: lit pixels beside the ball match sun_occlusion_reference()");
    }
    {
        // The pattern's disc covers the whole sphere, so its only edge is the -X side's.
        const TransmittancePattern pattern{.centre = centre, .radius = 1.1f * kRadius, .tint = {1.0f, 0.25f, 0.25f}};
        const auto result = run(SunOccluder{.centre = centre, .radius = kRadius, .ior = 1.5f}, &pattern);
        if (!result) {
            return;
        }
        const float right_ratio = result->right.g / result->right.r;
        const float left_ratio = result->left.g / result->left.r;
        log::info("         pattern: worst GPU/CPU difference {:.2e}; green / red of the visibility right of the axis "
                  "{:.3f}, left {:.3f}",
                  result->worst_error, right_ratio, left_ratio);
        // The map stores the tint in 8 bits: within ~1% of the focused light.
        c.check(result->worst_error < 2e-2f, "pattern: lit pixels match sun_occlusion_reference() with the pattern");
        // The model's limit on the axis, from either side (pixels lie too far out: the projected pattern's edge is
        // near the axis there, a real step).
        const SunOccluder occluder{.centre = centre, .radius = kRadius, .ior = 1.5f};
        const ShadowBounds bounds{.centre = glm::vec3{0.0f}, .radius = 2.5f};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, bounds, std::span{&occluder, 1});
        const glm::vec3 axis_point = centre - (kDistance * l);
        const glm::vec3 nudge{1e-4f * kRadius, 0.0f, 0.0f};
        const glm::vec3 from_right =
            sun_occlusion_reference(data, axis_point + nudge, glm::vec3{0.0f, 1.0f, 0.0f}, l, &pattern);
        const glm::vec3 from_left =
            sun_occlusion_reference(data, axis_point - nudge, glm::vec3{0.0f, 1.0f, 0.0f}, l, &pattern);
        log::info("         pattern: on the axis from the right, green / red {:.4f}; from the left {:.4f}",
                  from_right.g / from_right.r, from_left.g / from_left.r);
        c.check(std::abs((from_right.g / from_right.r) - (from_left.g / from_left.r)) < 1e-2f,
                "pattern: the tint is continuous across the axis (rings there mix all their directions)");
        c.check(right_ratio < left_ratio - 0.1f,
                "pattern: right of the axis gets more light through the tinted -X side (past the crossing)");
    }
    {
        // A vertical receiver (the harness far box's front face, normal +Z) with the tinted IOR 1 sphere squarely
        // between it and the sun: since A-066 the planar rings fade out there, so the centre pixel keeps the full
        // sun instead of the tint a floor would get -- the
        // dark blob that once showed on a post beside the ball, locked out.
        const Camera vertical_camera{.position = {0.0f, 0.0f, 5.0f}};
        const glm::vec3 vertical_l{0.0f, 0.0f, 1.0f};
        const SunLight vertical_sun{.direction = vertical_l, .color = glm::vec3{3.0f}};
        const SunOccluder occluder{.centre = {0.0f, 0.0f, -1.5f + kDistance},
                                   .radius = kRadius,
                                   .transmittance = {0.5f, 0.8f, 0.9f},
                                   .ior = 1.0f};
        const FrameData data =
            make_frame_data(vertical_camera, 1.0f, vertical_sun, 0.0f, ShadowBounds{}, std::span{&occluder, 1});
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const glm::mat4 hidden = glm::scale(glm::mat4{1.0f}, glm::vec3{0.0f}); // the near box: collapsed, not drawn
        const std::vector<glm::vec4> pixels =
            render_lit_box_pixels(gpu, c, r, kExtent, hidden, receiver_material, false);
        if (pixels.size() != std::size_t{kExtent.width} * kExtent.height) {
            c.check(false, "vertical receiver pixels read back");
            return;
        }
        const glm::vec3 position{0.0f, 0.0f, -1.5f};
        const glm::vec3 normal{0.0f, 0.0f, 1.0f};
        const glm::vec3 actual{pixels[pixels.size() / 2]};
        const FrameData unoccluded_vertical = make_frame_data(vertical_camera, 1.0f, vertical_sun, 0.0f);
        FrameData no_sun_vertical = unoccluded_vertical;
        no_sun_vertical.sun_color = glm::vec4{0.0f};
        const glm::vec3 ambient = lit_reference(no_sun_vertical, receiver_material, position, normal);
        const glm::vec3 full = lit_reference(unoccluded_vertical, receiver_material, position, normal);
        const glm::vec3 visibility = (actual - ambient) / (full - ambient);
        log::info("         vertical receiver: centre visibility ({:.4f}, {:.4f}, {:.4f}), full sun expected",
                  visibility.r, visibility.g, visibility.b);
        c.check(glm::all(glm::lessThan(glm::abs(visibility - 1.0f), glm::vec3{1e-2f})),
                "vertical receiver: no occluder dimming (the rings fade out, A-066)");
    }
}

} // namespace

void shadows_tests(const GpuContext& gpu, Checker& c)
{
    test_shadows(gpu, c);
    test_near_shadow(gpu, c);
    test_sun_occluders(gpu, c);
    test_ambient_occlusion(gpu, c);
}

} // namespace kiln::render_tests

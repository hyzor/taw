// The motion vector pass.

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

#include <glm/geometric.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;

// Ray against the box of procgen::box(1) (half extents 1) under `model`: the entry distance along `direction` (world
// units of `direction`'s length) and the entered face (axis 0-2, and whether it is the + side), or none (a miss, or
// the origin inside).
struct BoxHit {
    float t = 0.0f;
    int axis = 0;
    bool positive = false;
};

std::optional<BoxHit> ray_box(const glm::mat4& model, glm::vec3 origin, glm::vec3 direction)
{
    const glm::mat4 inverse = glm::inverse(model);
    const glm::vec3 o{inverse * glm::vec4{origin, 1.0f}};
    const glm::vec3 d{inverse * glm::vec4{direction, 0.0f}};
    BoxHit hit{.t = -std::numeric_limits<float>::infinity()};
    float exit = std::numeric_limits<float>::infinity();
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(d[axis]) < 1e-12f) {
            if (std::abs(o[axis]) > 1.0f) {
                return std::nullopt;
            }
            continue;
        }
        const float near = (-std::copysign(1.0f, d[axis]) - o[axis]) / d[axis];
        const float far = (std::copysign(1.0f, d[axis]) - o[axis]) / d[axis];
        if (near > hit.t) {
            hit = {.t = near, .axis = axis, .positive = d[axis] < 0.0f};
        }
        exit = std::min(exit, far);
    }
    if (hit.t > exit || hit.t <= 0.0f) {
        return std::nullopt;
    }
    return hit;
}

// The motion pass (motion_vectors.hpp) through its production recording, after the renderer's scene pass
// (record_mesh_draws(), so it tests against the same depth), against a CPU reference: the ray through each pixel
// centre, the nearest box it hits, and that box's point under the previous model and camera. Checked on every
// pixel whose neighbourhood (±0.45 px) hits the same draw, so rasterization's edge rule doesn't matter.
void test_motion_vectors(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: TAA motion vectors (dynamic draws, previous models, occlusion)");
    constexpr std::uint32_t kSize = 48;
    constexpr VkExtent2D kExtent{.width = kSize, .height = kSize};
    constexpr std::size_t kPixels = std::size_t{kSize} * kSize;
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto pipelines = MotionVectorPipelines::create(gpu, r.cache, VK_FORMAT_D32_SFLOAT);
    auto motion = Image::create(gpu, {.format = kMotionVectorFormat,
                                      .extent = kExtent,
                                      .usage = kMotionVectorUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                      .debug_name = "self-test motion vectors"});
    if (!c.expect(pipelines, "motion vector pipelines created") || !c.expect(motion, "motion image created")) {
        return;
    }

    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData still = make_frame_data(camera, 1.0f, SunLight{}, 0.0f);

    // Renders `draws` (the scene pass, then the motion pass) and reads the motion image back.
    const auto render = [&](const FrameData& data, std::span<const MeshDraw> draws) {
        std::vector<glm::vec4> texels;
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return texels;
        }
        bool recorded = false;
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            testing::detail::begin_offscreen_rendering(cmd, r.output, &r.depth);
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws);
            vkCmdEndRendering(cmd);
            recorded = record_motion_vectors(cmd, *pipelines, r.pool, *motion, r.depth,
                                             r.frame_data.device_address(), draws);
            if (!recorded) {
                return;
            }
            testing::test_barrier(cmd, motion->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kSize, .height = kSize, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, motion->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * 4 * sizeof(std::uint16_t), record);
        if (!recorded || result.size() != kPixels * 4 * sizeof(std::uint16_t)) {
            c.check(recorded, "the motion pass recorded the dynamic draws");
            return texels;
        }
        std::vector<std::uint16_t> halves(kPixels * 4);
        std::memcpy(halves.data(), result.data(), result.size());
        texels.resize(kPixels);
        for (std::size_t i = 0; i < kPixels; ++i) {
            for (glm::length_t channel = 0; channel < 4; ++channel) {
                texels[i][channel] = glm::unpackHalf1x16(halves[(i * 4) + static_cast<std::size_t>(channel)]);
            }
        }
        return texels;
    };

    // The ray through a point of the image (pixels, y down as in the framebuffer).
    const auto ray = [&](const FrameData& data, glm::vec2 pixel) {
        const glm::vec2 ndc = (pixel / static_cast<float>(kSize)) * 2.0f - 1.0f;
        glm::vec4 near = data.inverse_view_projection * glm::vec4{ndc, 1.0f, 1.0f};
        near /= near.w;
        return std::pair{camera.position, glm::vec3{near} - camera.position};
    };
    // The draw (index) the ray through `pixel` hits first, and where.
    const auto nearest = [&](const FrameData& data, std::span<const MeshDraw> draws, glm::vec2 pixel) {
        const auto [origin, direction] = ray(data, pixel);
        std::optional<std::pair<std::size_t, BoxHit>> best;
        for (std::size_t i = 0; i < draws.size(); ++i) {
            const auto hit = ray_box(draws[i].model, origin, direction);
            if (hit && (!best || hit->t < best->second.t)) {
                best = std::pair{i, *hit};
            }
        }
        return best;
    };
    const auto to_pixels = [](glm::vec4 clip) {
        return ((glm::vec2{clip} / clip.w) * 0.5f + 0.5f) * static_cast<float>(kSize);
    };
    const auto drawn = [](glm::vec4 clip) { return clip.w > 0.0f && clip.z <= clip.w; };
    // motion.frag's texel for the surface point `world` of `draw` seen at pixel centre `pixel`.
    const auto expected_texel = [&](const FrameData& data, const MeshDraw& draw, glm::vec3 world, glm::vec2 pixel) {
        const glm::vec4 object = glm::inverse(draw.model) * glm::vec4{world, 1.0f};
        const glm::vec4 previous_clip = data.previous_view_projection * (draw.previous_model * object);
        const auto identity = static_cast<float>(motion_identity(draw.renderer_index));
        if (!drawn(previous_clip)) {
            return glm::vec4{0.0f, 0.0f, kMotionInvalid, identity};
        }
        const glm::vec2 previous = to_pixels(previous_clip);
        const glm::vec4 camera_clip = data.previous_view_projection * glm::vec4{world, 1.0f};
        const float own = drawn(camera_clip) ? glm::length(to_pixels(camera_clip) - previous) : 60000.0f;
        return glm::vec4{pixel - previous, own, identity};
    };
    // Compares every stable pixel with the reference; returns how many were checked (0 on failure).
    const auto matches = [&](const FrameData& data, std::span<const MeshDraw> draws,
                             const std::vector<glm::vec4>& texels, std::string_view what) {
        if (texels.size() != kPixels) {
            return std::size_t{0};
        }
        std::size_t checked = 0;
        for (std::uint32_t y = 0; y < kSize; ++y) {
            for (std::uint32_t x = 0; x < kSize; ++x) {
                const glm::vec2 centre{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                const auto hit = nearest(data, draws, centre);
                const auto same = [&](glm::vec2 offset) {
                    const auto other = nearest(data, draws, centre + offset);
                    return hit.has_value() == other.has_value() && (!hit || hit->first == other->first);
                };
                if (!same({0.45f, 0.0f}) || !same({-0.45f, 0.0f}) || !same({0.0f, 0.45f}) ||
                    !same({0.0f, -0.45f})) {
                    continue; // on an edge: either side is right
                }
                glm::vec4 expected{0.0f}; // cleared: no dynamic object
                if (hit && draws[hit->first].dynamic) {
                    const auto [origin, direction] = ray(data, centre);
                    expected = expected_texel(data, draws[hit->first], origin + hit->second.t * direction, centre);
                }
                const glm::vec4 actual = texels[(std::size_t{y} * kSize) + x];
                const auto near_enough = [](float a, float e) { return std::abs(a - e) <= 0.02f + 2e-3f * std::abs(e); };
                if (!near_enough(actual.r, expected.r) || !near_enough(actual.g, expected.g) ||
                    !near_enough(actual.b, expected.b) || actual.a != expected.a) {
                    log::warn("{}: pixel ({}, {}) is ({:.3f}, {:.3f}, {:.3f}, {}), expected ({:.3f}, {:.3f}, {:.3f}, {})",
                              what, x, y, actual.r, actual.g, actual.b, actual.a, expected.r, expected.g, expected.b,
                              expected.a);
                    return std::size_t{0};
                }
                ++checked;
            }
        }
        return checked;
    };
    const auto texel_at = [&](const std::vector<glm::vec4>& texels, std::uint32_t x, std::uint32_t y) {
        return texels.size() == kPixels ? texels[(std::size_t{y} * kSize) + x]
                                        : glm::vec4{std::numeric_limits<float>::quiet_NaN()};
    };
    const auto box = [&](glm::vec3 position, glm::vec3 scale, bool dynamic, glm::mat4 previous,
                         std::uint32_t renderer_index) {
        return MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, position), scale),
                        .mesh = r.box,
                        .dynamic = dynamic,
                        .previous_model = previous,
                        .renderer_index = renderer_index};
    };
    const auto translated = [](glm::vec3 position, glm::vec3 scale) {
        return glm::scale(glm::translate(glm::mat4{1.0f}, position), scale);
    };
    constexpr std::uint32_t kCentre = kSize / 2;
    // One pixel at the front face of a box at the origin with half extent 0.8: 4.2 m from the camera.
    const float pixel_metres = 2.0f * 4.2f * std::tan(camera.vertical_fov * 0.5f) / static_cast<float>(kSize);

    { // A dynamic box moved one pixel to the right since the previous frame.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true,
                                   translated({-pixel_metres, 0.0f, 0.0f}, glm::vec3{0.8f}), 3)};
        const auto texels = render(still, draws);
        const std::size_t checked = matches(still, draws, texels, "translated box");
        const glm::vec4 centre = texel_at(texels, kCentre, kCentre);
        c.check(checked > 100 && std::abs(centre.r - 1.0f) < 0.02f && std::abs(centre.g) < 0.02f &&
                    std::abs(centre.b - 1.0f) < 0.02f && centre.a == static_cast<float>(motion_identity(3)),
                std::format("a dynamic box moved one texel writes that motion inside it ({} pixels checked)", checked));
        c.check(texel_at(texels, 0, 0) == glm::vec4{0.0f},
                "outside the dynamic box the motion image is cleared (identity 0: no object)");
    }
    { // At rest under a still camera.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true, translated({}, glm::vec3{0.8f}), 0)};
        const auto texels = render(still, draws);
        const glm::vec4 centre = texel_at(texels, kCentre, kCentre);
        c.check(matches(still, draws, texels, "still box") > 100 && glm::length(glm::vec3{centre}) < 1e-3f,
                "a still dynamic box under a still camera writes zero motion");
    }
    { // A still board receding from 2 m to 10 m, under a camera that moved sideways: per-fragment projection.
        FrameData moved = still;
        moved.previous_view_projection =
            make_frame_data(Camera{.position = {0.5f, 0.0f, 5.0f}}, 1.0f, SunLight{}, 0.0f).view_projection;
        const glm::mat4 board = translated({1.0f, 0.0f, -1.0f}, {0.3f, 0.5f, 4.0f});
        const std::array draws{MeshDraw{.model = board, .mesh = r.box, .dynamic = true, .previous_model = board}};
        const auto texels = render(moved, draws);
        const std::size_t checked = matches(moved, draws, texels, "receding board");
        // How far a vertex-interpolated motion would be off at the checked pixels: the board's -X face, split into
        // either diagonal's triangles, interpolating its corners' motions with the fragment's barycentrics.
        float worst_interpolated = 0.0f;
        for (std::uint32_t y = 0; y < kSize; ++y) {
            for (std::uint32_t x = 0; x < kSize; ++x) {
                const glm::vec2 centre{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                const auto hit = nearest(moved, draws, centre);
                if (!hit || hit->second.axis != 0) {
                    continue;
                }
                const auto [origin, direction] = ray(moved, centre);
                const glm::vec3 world = origin + hit->second.t * direction;
                const glm::vec3 object{glm::inverse(board) * glm::vec4{world, 1.0f}};
                const auto vertex_motion = [&](float oy, float oz) {
                    const glm::vec4 p = board * glm::vec4{object.x, oy, oz, 1.0f};
                    return to_pixels(still.view_projection * p) - to_pixels(moved.previous_view_projection * p);
                };
                const glm::vec2 truth = centre - to_pixels(moved.previous_view_projection * glm::vec4{world, 1.0f});
                // Barycentrics on the face (y, z in [-1, 1]); either diagonal.
                const float u = (object.y + 1.0f) * 0.5f;
                const float v = (object.z + 1.0f) * 0.5f;
                const glm::vec2 m00 = vertex_motion(-1.0f, -1.0f);
                const glm::vec2 m10 = vertex_motion(1.0f, -1.0f);
                const glm::vec2 m01 = vertex_motion(-1.0f, 1.0f);
                const glm::vec2 m11 = vertex_motion(1.0f, 1.0f);
                const glm::vec2 diagonal_a = u >= v ? m00 + u * (m10 - m00) + v * (m11 - m10)
                                                    : m00 + v * (m01 - m00) + u * (m11 - m01);
                const glm::vec2 diagonal_b = u + v <= 1.0f ? m00 + u * (m10 - m00) + v * (m01 - m00)
                                                           : m11 + (1.0f - u) * (m01 - m11) + (1.0f - v) * (m10 - m11);
                worst_interpolated = std::max(worst_interpolated, std::min(glm::length(diagonal_a - truth),
                                                                           glm::length(diagonal_b - truth)));
            }
        }
        c.check(checked > 20 && worst_interpolated > 0.25f,
                std::format("motion is projected per fragment across a face spanning depths ({} pixels checked; "
                            "vertex interpolation would be off by up to {:.2f} px)",
                            checked, worst_interpolated));
    }
    { // A dynamic box behind a static occluder (which writes no motion): written only where visible.
        const std::array draws{box({0.0f, 0.0f, 2.0f}, glm::vec3{0.3f}, false, glm::mat4{1.0f}, 0),
                               box({0.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, true,
                                   translated({0.0f, -pixel_metres, 0.0f}, glm::vec3{1.0f}), 1)};
        const auto texels = render(still, draws);
        const std::size_t checked = matches(still, draws, texels, "occluded box");
        c.check(checked > 100 && texel_at(texels, kCentre, kCentre) == glm::vec4{0.0f} &&
                    texel_at(texels, kCentre, kCentre - 8).a == static_cast<float>(motion_identity(1)),
                "a dynamic box behind a static occluder is written only where it is visible");
    }
    { // Two dynamic boxes overlapping, moving differently: the nearer one's motion wins, whatever the draw order.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, true,
                                   translated({-pixel_metres, 0.0f, 0.0f}, glm::vec3{1.0f}), 5),
                               box({0.0f, 0.0f, 1.5f}, glm::vec3{0.4f}, true,
                                   translated({0.0f, 0.0f + pixel_metres, 1.5f}, glm::vec3{0.4f}), 7)};
        const std::array reversed{draws[1], draws[0]};
        const auto texels = render(still, draws);
        const auto reversed_texels = render(still, reversed);
        c.check(matches(still, draws, texels, "overlapping boxes") > 100 &&
                    matches(still, reversed, reversed_texels, "overlapping boxes, reversed") > 100 &&
                    texel_at(texels, kCentre, kCentre).a == static_cast<float>(motion_identity(7)),
                "where two dynamic boxes overlap, the nearer one's motion is written");
    }
    { // A mirrored (negative determinant), rotated model goes through the clockwise pipeline: drawn, not culled.
        const glm::mat4 mirrored = glm::rotate(glm::scale(glm::mat4{1.0f}, glm::vec3{-0.8f, 0.8f, 0.8f}), 0.4f,
                                               glm::vec3{0.0f, 1.0f, 0.0f});
        const std::array draws{MeshDraw{.model = mirrored, .mesh = r.box, .dynamic = true,
                                        .previous_model = glm::translate(glm::mat4{1.0f}, {0.1f, 0.0f, 0.0f}) * mirrored,
                                        .renderer_index = 2}};
        const auto texels = render(still, draws);
        c.check(matches(still, draws, texels, "mirrored box") > 100 &&
                    texel_at(texels, kCentre, kCentre).a == static_cast<float>(motion_identity(2)),
                "a rotated mirrored dynamic model is drawn into the motion image");
    }
    { // The previous position behind the previous camera: the invalid sentinel instead of a motion.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true,
                                   translated({0.0f, 0.0f, 8.0f}, glm::vec3{0.8f}), 4)};
        const auto texels = render(still, draws);
        c.check(matches(still, draws, texels, "box from behind the camera") > 100 &&
                    texel_at(texels, kCentre, kCentre).b == kMotionInvalid,
                "a dynamic box whose previous position was behind the camera writes the invalid sentinel");
    }
    { // A rippling cloth (MeshDraw::ripple): the pass bends it like the scene pass, by each frame's own clock.
        MeshDraw cloth = box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true, translated({}, glm::vec3{0.8f}), 6);
        cloth.ripple = 0.2f;
        const std::array draws{cloth};
        FrameData resting = still;
        resting.time.y = resting.time.z = 1.0f;
        FrameData blowing = resting;
        blowing.time.z = 0.5f;
        const auto count = [&](const std::vector<glm::vec4>& texels, float least_own) {
            return std::ranges::count_if(texels, [&](const glm::vec4& texel) {
                return texel.a == static_cast<float>(motion_identity(6)) && texel.b >= least_own;
            });
        };
        const auto resting_texels = render(resting, draws);
        const auto blowing_texels = render(blowing, draws);
        const auto visible = count(resting_texels, 0.0f);
        c.check(visible > 100 && count(resting_texels, 1e-2f) == 0 && count(blowing_texels, 0.0f) == visible &&
                    count(blowing_texels, 0.1f) > visible / 2,
                std::format("a rippling cloth writes its ripple's motion at the scene's depth, and none while the clock "
                            "stands still ({} pixels)", visible));
    }
    { // No dynamic draw: the recorder records nothing and says so.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, false, glm::mat4{1.0f}, 0)};
        auto one_shot = OneShotCommands::begin(gpu);
        if (c.expect(one_shot, "one-shot command buffer begun")) {
            const bool recorded = record_motion_vectors(one_shot->cmd(), *pipelines, r.pool, *motion, r.depth,
                                                        r.frame_data.device_address(), draws);
            c.expect(one_shot->submit_and_wait(), "empty command buffer submitted");
            c.check(!recorded && !has_dynamic_draws(draws), "a list without dynamic draws records no motion pass");
        }
    }
}

} // namespace

void motion_tests(const GpuContext& gpu, Checker& c)
{
    test_motion_vectors(gpu, c);
}

} // namespace kiln::render_tests

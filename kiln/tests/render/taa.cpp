// Temporal anti-aliasing: jitter, the resolve with camera and object motion, and the motion history.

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
#include "kiln/render/scene_draws.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/test_support.hpp"
#include "kiln/render/upload.hpp"
#include "kiln/render/vulkan.hpp"
#include "kiln/scene/scene.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <limits>
#include <memory_resource>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;

// Temporal anti-aliasing jitter: the jittered projection moves every point by the same NDC offset
// whatever its depth, its inverse reconstructs world points exactly, and a static camera reprojects onto itself.
void test_temporal_jitter(Checker& c)
{
    log::info("Self test: temporal anti-aliasing jitter");
    const Camera camera{.position = {1.0f, 2.0f, 3.0f}, .orientation = yaw_pitch_orientation(0.5f, -0.2f)};
    FrameData data = make_frame_data(camera, 16.0f / 9.0f, SunLight{}, 0.0f);
    c.check(data.previous_view_projection == data.view_projection,
            "make_frame_data's previous view-projection is the current one (no motion)");
    const glm::mat4 unjittered = data.view_projection;
    constexpr glm::vec2 kJitter{0.01f, -0.02f};
    apply_temporal_jitter(data, kJitter, unjittered, kJitter);
    const auto project = [](const glm::mat4& m, glm::vec3 world) {
        const glm::vec4 clip = m * glm::vec4{world, 1.0f};
        return glm::vec3{clip} / clip.w;
    };
    const glm::vec3 forward = camera.orientation * glm::vec3{0.0f, 0.0f, -1.0f};
    const glm::vec3 right = camera.orientation * glm::vec3{1.0f, 0.0f, 0.0f};
    bool shifted = true;
    bool reconstructed = true;
    bool static_identity = true;
    for (const float distance : {0.2f, 5.0f, 300.0f}) {
        const glm::vec3 world = camera.position + forward * distance + right * (0.2f * distance);
        const glm::vec3 a = project(unjittered, world);
        const glm::vec3 b = project(data.view_projection, world);
        shifted = shifted && glm::all(glm::lessThan(glm::abs(glm::vec2{b} - glm::vec2{a} - kJitter), glm::vec2{1e-5f})) &&
                  std::abs(b.z - a.z) < 1e-7f;
        const glm::vec4 h = data.inverse_view_projection * glm::vec4{b, 1.0f};
        reconstructed = reconstructed && glm::length(glm::vec3{h} / h.w - world) < 1e-4f * distance;
        const glm::vec3 previous = project(data.previous_view_projection, world);
        static_identity = static_identity && glm::all(glm::lessThan(glm::abs(previous - b), glm::vec3{1e-5f}));
    }
    c.check(shifted, "the jittered projection moves points by the jitter at every depth, depth unchanged");
    c.check(reconstructed, "the jittered inverse view-projection reconstructs world points");
    c.check(static_identity, "with the camera at rest, the previous view-projection maps each point onto itself");
    FrameData aliased = make_frame_data(camera, 16.0f / 9.0f, SunLight{}, 0.0f);
    apply_temporal_jitter(aliased, kJitter, aliased.view_projection, kJitter);
    c.check(aliased.previous_view_projection == aliased.view_projection,
            "apply_temporal_jitter with the frame's own matrix as the previous one means no motion");

    constexpr std::uint32_t kWidth = 1280;
    constexpr std::uint32_t kHeight = 720;
    bool within = true;
    bool distinct = true;
    bool repeats = true;
    glm::vec2 mean{0.0f};
    for (std::uint32_t i = 0; i < 16; ++i) {
        const glm::vec2 j = temporal_jitter(i, kWidth, kHeight);
        const glm::vec2 pixels = j * glm::vec2{kWidth, kHeight} * 0.5f;
        within = within && std::abs(pixels.x) <= 0.5f && std::abs(pixels.y) <= 0.5f;
        for (std::uint32_t k = 0; k < i; ++k) {
            distinct = distinct && temporal_jitter(k, kWidth, kHeight) != j;
        }
        repeats = repeats && temporal_jitter(i + 16, kWidth, kHeight) == j;
        mean += pixels / 16.0f;
    }
    c.check(within, "temporal jitter stays within half a pixel");
    c.check(distinct && repeats, "temporal jitter cycles through 16 distinct offsets");
    c.check(std::abs(mean.x) < 0.1f && std::abs(mean.y) < 0.1f, "temporal jitter is centred on the pixel");
}

// The resolve pass (taa_resolve.frag) through the production recording, on an 8×4 vertical edge: no history gives
// the current frame exactly; a camera at rest blends the edge with the history; a history shifted by one texel and
// reprojected by that shift (for depth and for the sky) leaves the current frame unchanged; a history far outside
// the neighbourhood is clipped to it; a history behind the previous camera is ignored.
void test_temporal_resolve(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: temporal anti-aliasing resolve");
    // Plain integers rather than a constexpr VkExtent2D: GCC 16 crashed using one inside the lambdas (2026-12-15).
    constexpr std::uint32_t kWidth = 8;
    constexpr std::uint32_t kHeight = 4;
    constexpr std::size_t kPixels = std::size_t{kWidth} * kHeight;
    const VkExtent2D extent{.width = kWidth, .height = kHeight};
    constexpr float kLeft = 0.2f;
    constexpr float kRight = 0.6f;
    constexpr std::uint32_t kEdge = 4;  // the current frame's first right column
    const float weight = temporal_history_weight(4);

    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    auto resolve = TemporalResolve::create(gpu, *cache, VK_FORMAT_R16G16B16A16_SFLOAT);
    const auto color_image = [&](std::string_view name, VkImageUsageFlags usage) {
        return Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                   .extent = extent,
                                   .usage = usage,
                                   .debug_name = name});
    };
    auto color = color_image("self-test TAA color", VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                        VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto shifted_history = color_image("self-test TAA shifted history",
                                       kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto bright_history = color_image("self-test TAA bright history",
                                      kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto very_bright = color_image("self-test TAA very bright",
                                   kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto output = color_image("self-test TAA output", kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = extent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kTemporalDepthUsage |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test TAA depth"});
    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test TAA frame data"});
    if (!c.expect(resolve, "temporal resolve created") || !c.expect(color, "color image created") ||
        !c.expect(shifted_history, "history image created") || !c.expect(bright_history, "history image created") ||
        !c.expect(very_bright, "very bright image created") || !c.expect(output, "output image created") || !c.expect(depth, "depth image created") ||
        !c.expect(frame_data, "frame data buffer created")) {
        return;
    }

    // Grey RGBA16F texels: column x gets value(x).
    const auto texels = [&](auto value) {
        std::vector<std::uint16_t> out(kPixels * 4);
        for (std::size_t i = 0; i < kPixels; ++i) {
            const float v = value(static_cast<std::uint32_t>(i % kWidth));
            for (std::size_t channel = 0; channel < 4; ++channel) {
                out[i * 4 + channel] = glm::packHalf1x16(channel == 3 ? 1.0f : v);
            }
        }
        return out;
    };
    const std::vector<std::uint16_t> current_texels = texels([](std::uint32_t x) { return x < kEdge ? kLeft : kRight; });
    // The edge one column to the right: where the current frame's column x was, if the camera moved one texel.
    const std::vector<std::uint16_t> shifted_texels =
        texels([](std::uint32_t x) { return x < kEdge + 1 ? kLeft : kRight; });
    const std::vector<std::uint16_t> bright_texels = texels([](std::uint32_t) { return 4.0f; });
    constexpr float kVeryBright = 16384.0f; // near RGBA16F's top (a sun-disk value): must survive the compression
    const std::vector<std::uint16_t> very_bright_texels = texels([](std::uint32_t) { return kVeryBright; });
    UploadBatch upload{gpu};
    upload.add_image(*color, std::as_bytes(std::span{current_texels}));
    upload.add_image(*shifted_history, std::as_bytes(std::span{shifted_texels}));
    upload.add_image(*bright_history, std::as_bytes(std::span{bright_texels}));
    upload.add_image(*very_bright, std::as_bytes(std::span{very_bright_texels}));
    auto uploaded = upload.submit();
    if (!c.expect(uploaded, "TAA inputs uploaded")) {
        return;
    }

    const Camera camera{.position = {0.0f, 0.0f, 0.0f}};
    const float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
    // One texel to the right in NDC: the previous frame saw each point one column further right.
    glm::mat4 one_texel{1.0f};
    one_texel[3][0] = 2.0f / static_cast<float>(kWidth);
    const FrameData still = make_frame_data(camera, aspect, SunLight{}, 0.0f);
    FrameData moved = still;
    moved.previous_view_projection = one_texel * still.view_projection;
    FrameData behind = still;
    behind.previous_view_projection =
        make_frame_data(Camera{.orientation = yaw_pitch_orientation(std::numbers::pi_v<float>, 0.0f)}, aspect,
                        SunLight{}, 0.0f)
            .view_projection;

    // Records one resolve: the color image back to an attachment (as the scene leaves it), depth cleared to
    // `depth_value` and made an attachment, the resolve, then the output copied out.
    const auto run = [&](const FrameData& data, const Image& history, float history_weight, float depth_value,
                         const Image* input = nullptr) {
        const Image& source = input != nullptr ? *input : *color;
        std::array<float, kPixels> values{};
        if (frame_data->write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return values;
        }
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            testing::test_barrier(cmd, source.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            const VkClearDepthStencilValue clear{.depth = depth_value};
            const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1,
                                                .layerCount = 1};
            vkCmdClearDepthStencilImage(cmd, depth->handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                  VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            record_temporal_resolve(cmd, *resolve, source, *depth, history, *output, frame_data->device_address(),
                                    history_weight);
            testing::test_barrier(cmd, output->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                                  VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kWidth, .height = kHeight, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, output->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
            // The output is a history image again for the next run: readable, as the tonemap would leave it.
            testing::test_barrier(cmd, output->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * 4 * sizeof(std::uint16_t), record);
        if (result.size() != kPixels * 4 * sizeof(std::uint16_t)) {
            return values;
        }
        std::array<std::uint16_t, kPixels * 4> halves{};
        std::memcpy(halves.data(), result.data(), result.size());
        for (std::size_t i = 0; i < kPixels; ++i) {
            values[i] = glm::unpackHalf1x16(halves[i * 4]);
        }
        return values;
    };
    // Compares every pixel (red channel: inputs are grey) with its column's expected value; `columns` masks what's
    // checked.
    using Columns = std::array<float, kWidth>;
    const auto matches = [&](const std::array<float, kPixels>& values, const Columns& expected,
                             std::uint32_t columns = 0xFFu) {
        for (std::size_t i = 0; i < kPixels; ++i) {
            const std::size_t x = i % kWidth;
            if ((columns & (1u << x)) == 0) {
                continue;
            }
            const float e = expected[x];
            if (!(std::abs(values[i] - e) <= 2e-3f * std::max(e, 1.0f))) { // NaN fails too
                log::warn("TAA resolve: column {} is {}, expected {}", x, values[i], e);
                return false;
            }
        }
        return true;
    };
    Columns current{};
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        current[x] = x < kEdge ? kLeft : kRight;
    }
    constexpr float kDepth = 0.5f;

    c.check(matches(run(still, *bright_history, 0.0f, kDepth), current),
            "TAA without valid history outputs the current frame");
    // At rest, the edge column blends this frame's right value with the history's left one, in the compressed
    // space c / (1 + c) the shader works in. Its neighbourhood is one left and two right columns: the history is
    // clipped up to mean - 1 standard deviation (the shader's variance clip, kClipSigma = 1).
    const auto compress = [](float v) { return v / (1.0f + v); };
    const float mean = (compress(kLeft) + (2.0f * compress(kRight))) / 3.0f;
    const float mean_squares =
        ((compress(kLeft) * compress(kLeft)) + (2.0f * compress(kRight) * compress(kRight))) / 3.0f;
    const float clipped = std::max(compress(kLeft), mean - std::sqrt(mean_squares - (mean * mean)));
    const float blended_c = glm::mix(compress(kRight), clipped, weight);
    const float blended = blended_c / (1.0f - blended_c);
    Columns at_rest = current;
    at_rest[kEdge] = blended;
    c.check(matches(run(still, *shifted_history, weight, kDepth), at_rest),
            "TAA at rest blends the history into the current frame");
    c.check(matches(run(moved, *shifted_history, weight, kDepth), current),
            "TAA reprojects the history by camera motion (surfaces)");
    c.check(matches(run(moved, *shifted_history, weight, 0.0f), current),
            "TAA reprojects the history by camera motion (sky, depth 0)");
    // Columns whose 3×3 neighbourhood is uniform clip the bright history to exactly their own value.
    c.check(matches(run(still, *bright_history, weight, kDepth), current, 0b11100111u),
            "TAA clips the history to the current neighbourhood");
    c.check(matches(run(behind, *bright_history, weight, kDepth), current),
            "TAA ignores history behind the previous camera");
    Columns very_bright_columns{};
    very_bright_columns.fill(kVeryBright);
    c.check(matches(run(still, *very_bright, weight, kDepth, &*very_bright), very_bright_columns),
            "TAA keeps very bright HDR values through its colour compression");
}

// The resolve with object motion vectors, on a 16×4 image whose rows are all alike: each case
// gives per column this frame's colour, the history, this frame's and the previous frame's motion texels, and
// where the resolve must fetch each column's history (or that it must reject it). A CPU copy of the resolve
// (neighbourhood variance clip, compressed blend, bilinear history) turns that into the expected image, and every
// case also names the failure it guards against (a wrong mapping), which must give a clearly different image on its
// key columns: so no case passes vacuously.
void test_temporal_resolve_motion(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: temporal anti-aliasing resolve with object motion vectors");
    constexpr std::uint32_t kWidth = 16;
    constexpr std::uint32_t kHeight = 4;
    constexpr std::size_t kPixels = std::size_t{kWidth} * kHeight;
    const VkExtent2D extent{.width = kWidth, .height = kHeight};
    const float weight = temporal_history_weight(4);
    using Columns = std::array<float, kWidth>;
    using MotionColumns = std::array<glm::vec4, kWidth>;
    // Per column: the history texel (in texel units, centre x + 0.5) to fetch, or none: rejected.
    using Mapping = std::array<std::optional<float>, kWidth>;

    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    auto resolve = TemporalResolve::create(gpu, *cache, VK_FORMAT_R16G16B16A16_SFLOAT);
    const auto image = [&](std::string_view name, VkImageUsageFlags usage) {
        return Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                   .extent = extent,
                                   .usage = usage,
                                   .debug_name = name});
    };
    auto color = image("self-test TAA motion color", VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto history = image("self-test TAA motion history", kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto motion = image("self-test TAA motion now", kMotionVectorUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto previous_motion =
        image("self-test TAA motion previous", kMotionVectorUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto output = image("self-test TAA motion output", kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = extent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kTemporalDepthUsage |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test TAA motion depth"});
    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test TAA motion frame data"});
    if (!c.expect(resolve, "temporal resolve created") || !c.expect(color, "color image created") ||
        !c.expect(history, "history image created") || !c.expect(motion, "motion image created") ||
        !c.expect(previous_motion, "previous motion image created") || !c.expect(output, "output image created") ||
        !c.expect(depth, "depth image created") || !c.expect(frame_data, "frame data buffer created")) {
        return;
    }

    const auto half = [](float v) { return glm::unpackHalf1x16(glm::packHalf1x16(v)); };
    const auto grey_texels = [&](const Columns& columns) {
        std::vector<std::uint16_t> out(kPixels * 4);
        for (std::size_t i = 0; i < kPixels; ++i) {
            for (std::size_t channel = 0; channel < 4; ++channel) {
                out[i * 4 + channel] = glm::packHalf1x16(channel == 3 ? 1.0f : columns[i % kWidth]);
            }
        }
        return out;
    };
    const auto motion_texels = [&](const MotionColumns& columns) {
        std::vector<std::uint16_t> out(kPixels * 4);
        for (std::size_t i = 0; i < kPixels; ++i) {
            for (glm::length_t channel = 0; channel < 4; ++channel) {
                out[(i * 4) + static_cast<std::size_t>(channel)] = glm::packHalf1x16(columns[i % kWidth][channel]);
            }
        }
        return out;
    };

    // This frame: alternating columns, so every neighbourhood has a spread and the clip box is not a point. The
    // history: a ramp across it, so fetching from a different column gives a different (clipped) value.
    Columns current{};
    Columns ramp{};
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        current[x] = half(x % 2 == 0 ? 0.3f : 0.5f);
        ramp[x] = half(0.2f + (0.03f * static_cast<float>(x)));
    }
    const auto compress = [](float v) { return v / (1.0f + v); };
    // The CPU resolve of one row (taa_resolve.frag's clip and blend).
    const auto reference = [&](const Mapping& mapping) {
        Columns out{};
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if (!mapping[x]) {
                out[x] = current[x];
                continue;
            }
            float lo = 1.0f;
            float hi = 0.0f;
            float sum = 0.0f;
            float sum_squares = 0.0f;
            for (int dx = -1; dx <= 1; ++dx) {
                const float v = compress(current[static_cast<std::size_t>(
                    std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(kWidth) - 1))]);
                lo = std::min(lo, v);
                hi = std::max(hi, v);
                sum += 3.0f * v; // three rows alike
                sum_squares += 3.0f * v * v;
            }
            const float mean = sum / 9.0f;
            const float sigma = std::sqrt(std::max((sum_squares / 9.0f) - (mean * mean), 0.0f));
            const float box_lo = std::clamp(mean - sigma, lo, hi);
            const float box_hi = std::clamp(mean + sigma, lo, hi);
            // Bilinear, clamped to the edge, at texel coordinate *mapping[x] (centre of texel i is i + 0.5).
            const float t = *mapping[x] - 0.5f;
            const float i0 = std::floor(t);
            const float fraction = t - i0;
            const auto texel = [&](float i) {
                return ramp[static_cast<std::size_t>(std::clamp(static_cast<int>(i), 0, static_cast<int>(kWidth) - 1))];
            };
            const float fetched = glm::mix(texel(i0), texel(i0 + 1.0f), fraction);
            const float previous = std::clamp(compress(fetched), box_lo, box_hi);
            const float blended = glm::mix(compress(current[x]), previous, weight);
            out[x] = blended / (1.0f - blended);
        }
        return out;
    };

    const Camera camera{};
    const FrameData still = make_frame_data(camera, static_cast<float>(kWidth) / kHeight, SunLight{}, 0.0f);
    // The previous camera saw every point half a texel further right: static pixels fetch at x + 0.5 + 0.5.
    FrameData half_texel = still;
    glm::mat4 shift{1.0f};
    shift[3][0] = 1.0f / static_cast<float>(kWidth);
    half_texel.previous_view_projection = shift * still.view_projection;
    // Jitter: the previous frame's half a pixel right of this frame's, so its motion image is read one texel right.
    FrameData jittered = still;
    jittered.jitter = glm::vec4{-0.5f, 0.0f, 0.5f, 0.0f} * (2.0f / static_cast<float>(kWidth));

    // The motion images always hold `now` and `before`; the resolve is given each only when that frame drew motion
    // vectors (`now_drawn`, `before_drawn`), so an image it isn't given may hold anything (stale coverage).
    const auto run = [&](const FrameData& data, const MotionColumns& now, bool now_drawn, const MotionColumns& before,
                         bool before_drawn) {
        Columns values{};
        if (frame_data->write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return values;
        }
        const std::vector<std::uint16_t> color_texels = grey_texels(current);
        const std::vector<std::uint16_t> history_texels = grey_texels(ramp);
        const std::vector<std::uint16_t> now_texels = motion_texels(now);
        const std::vector<std::uint16_t> before_texels = motion_texels(before);
        UploadBatch upload{gpu};
        upload.add_image(*color, std::as_bytes(std::span{color_texels}));
        upload.add_image(*history, std::as_bytes(std::span{history_texels}));
        upload.add_image(*motion, std::as_bytes(std::span{now_texels}));
        upload.add_image(*previous_motion, std::as_bytes(std::span{before_texels}));
        if (auto uploaded = upload.submit(); !uploaded) {
            c.check(false, "TAA motion inputs uploaded");
            return values;
        }
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            testing::test_barrier(cmd, color->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            const VkClearDepthStencilValue clear{.depth = 0.5f};
            const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1,
                                                .layerCount = 1};
            vkCmdClearDepthStencilImage(cmd, depth->handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                  VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            record_temporal_resolve(cmd, *resolve, *color, *depth, *history, *output, frame_data->device_address(),
                                    weight, now_drawn ? &*motion : nullptr,
                                    before_drawn ? &*previous_motion : nullptr);
            testing::test_barrier(cmd, output->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                                  VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kWidth, .height = kHeight, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, output->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * 4 * sizeof(std::uint16_t), record);
        if (result.size() != kPixels * 4 * sizeof(std::uint16_t)) {
            values.fill(std::numeric_limits<float>::quiet_NaN());
            return values;
        }
        std::array<std::uint16_t, kPixels * 4> halves{};
        std::memcpy(halves.data(), result.data(), result.size());
        bool rows_alike = true;
        for (std::size_t i = 0; i < kPixels; ++i) {
            if (i < kWidth) {
                values[i] = glm::unpackHalf1x16(halves[i * 4]);
            } else {
                // Bit-identical, compared as the stored halves: alike inputs, so the very same output.
                rows_alike = rows_alike && halves[i * 4] == halves[(i % kWidth) * 4];
            }
        }
        if (!rows_alike) {
            values.fill(std::numeric_limits<float>::quiet_NaN()); // the rows' inputs are alike: so are their outputs
        }
        return values;
    };

    // Motion texels: a dynamic object `id` with motion `rg` (pixels) and own motion `own` (pixels, or a sentinel).
    const auto object = [](float rg, float own, float id) { return glm::vec4{rg, 0.0f, own, id}; };
    const auto columns_of = [](std::initializer_list<std::pair<std::uint32_t, glm::vec4>> texels) {
        MotionColumns out{};
        out.fill(glm::vec4{0.0f});
        for (const auto& [x, texel] : texels) {
            out[x] = texel;
        }
        return out;
    };
    const auto span_of = [](MotionColumns& out, std::uint32_t first, std::uint32_t last, glm::vec4 texel) {
        for (std::uint32_t x = first; x <= last; ++x) {
            out[x] = texel;
        }
    };
    MotionColumns empty{};
    empty.fill(glm::vec4{0.0f});
    // Every column fetching its own texel: the camera reprojection of a still camera.
    Mapping identity{};
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        identity[x] = static_cast<float>(x) + 0.5f;
    }
    const auto with = [&](Mapping base, std::initializer_list<std::pair<std::uint32_t, std::optional<float>>> changes) {
        for (const auto& [x, fetch] : changes) {
            base[x] = fetch;
        }
        return base;
    };
    const auto at = [](std::uint32_t texel) { return std::optional<float>{static_cast<float>(texel) + 0.5f}; };
    constexpr std::optional<float> kReject;

    struct Case {
        std::string_view what;
        const FrameData* data;
        MotionColumns now{};
        MotionColumns before{};
        Mapping expected;
        Mapping wrong;        // the failure the case guards against
        std::uint32_t key;    // columns (bit mask) where `wrong` must differ clearly from `expected`
        bool now_drawn = true;    // this frame drew motion vectors; else the resolve gets none and `now` is stale
        bool before_drawn = true; // the previous frame did; else likewise for `before`
    };
    std::vector<Case> cases;

    { // An object moving one texel right reads its history one texel left; the texel it left rejects; the one
      // just ahead of it keeps its own (camera) history.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 6, 8, object(1.0f, 1.0f, 1.0f));
        span_of(before, 5, 7, object(1.0f, 1.0f, 1.0f));
        cases.push_back({.what = "TAA motion: a moving object accumulates from its previous place, the pixel it "
                                 "uncovers rejects, the pixel ahead keeps its history",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = identity, .key = 0b1'1110'0000u});
        cases.push_back({.what = "TAA motion: dynamic pixels use the history (not rejected)",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = with(identity, {{5, kReject}, {6, kReject}, {7, kReject}, {8, kReject}}),
                         .key = 0b1'1100'0000u});
    }
    { // The first frame of a motion: its previous texels hold the still object (own motion 0), so the pixel it
      // uncovers keeps its history (the accepted limit, left to the clip).
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 6, 8, object(1.0f, 1.0f, 1.0f));
        span_of(before, 5, 7, object(0.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: on a motion's first frame the uncovered pixel keeps its history "
                                 "(accepted limit)",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .key = 0b10'0000u});
    }
    { // A static occluder (column 7, never in the motion image) in front of the moving object keeps its history.
        const MotionColumns now = columns_of({{6, object(1.0f, 1.0f, 1.0f)}, {8, object(1.0f, 1.0f, 1.0f)}});
        const MotionColumns before = columns_of({{5, object(1.0f, 1.0f, 1.0f)}, {6, object(1.0f, 1.0f, 1.0f)}});
        cases.push_back({.what = "TAA motion: a static occluder in front of a moving object keeps its history",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {8, at(7)}}),
                         .wrong = with(identity, {{5, kReject}, {6, at(5)}, {7, kReject}, {8, at(7)}}),
                         .key = 0b1000'0000u});
    }
    { // A still dynamic object (id 1) uncovered by a moving one (id 2) vacating its pixels rejects there, while the
      // moving object's own pixels accumulate.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 2, 12, object(0.0f, 0.0f, 1.0f));
        span_of(before, 2, 12, object(0.0f, 0.0f, 1.0f));
        span_of(now, 6, 8, object(1.0f, 1.0f, 2.0f));
        span_of(before, 5, 7, object(1.0f, 1.0f, 2.0f));
        cases.push_back({.what = "TAA motion: a still dynamic object uncovered by a moving one rejects there",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = with(identity, {{6, at(5)}, {7, at(6)}, {8, at(7)}}), .key = 0b10'0000u});
    }
    { // A moving object (id 2, moving left) emerging from behind a still dynamic one (id 1, columns 8-12).
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 5, 7, object(-1.0f, 1.0f, 2.0f));
        span_of(before, 6, 7, object(-1.0f, 1.0f, 2.0f));
        span_of(now, 8, 12, object(0.0f, 0.0f, 1.0f));
        span_of(before, 8, 12, object(0.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: a moving object emerging from behind a still dynamic one rejects there",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, at(6)}, {6, at(7)}, {7, kReject}}),
                         .wrong = with(identity, {{5, at(6)}, {6, at(7)}, {7, at(8)}}), .key = 0b1000'0000u});
    }
    { // Equal speeds, opposite directions: a front object (id 2) moving left reveals one behind it (id 1) moving
      // right. Their own motions are equal (1 pixel): only the identities tell the revealed pixels apart.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 4, 6, object(-1.0f, 1.0f, 2.0f));
        span_of(before, 5, 7, object(-1.0f, 1.0f, 2.0f));
        span_of(now, 7, 11, object(1.0f, 1.0f, 1.0f));
        span_of(before, 8, 10, object(1.0f, 1.0f, 1.0f));
        const Mapping expected = with(identity, {{4, at(5)}, {5, at(6)}, {6, at(7)}, {7, kReject}, {8, kReject},
                                                 {9, at(8)}, {10, at(9)}, {11, at(10)}});
        cases.push_back({.what = "TAA motion: objects crossing at equal speed reject the revealed pixels (identity)",
                         .data = &still, .now = now, .before = before, .expected = expected,
                         .wrong = with(expected, {{7, at(6)}, {8, at(7)}}), .key = 0b1'1000'0000u});
    }
    { // A dynamic pixel whose previous position wasn't drawn (behind the previous camera) rejects.
        const MotionColumns now = columns_of({{6, object(0.0f, kMotionInvalid, 1.0f)}});
        cases.push_back({.what = "TAA motion: a dynamic pixel with an invalid previous projection rejects",
                         .data = &still, .now = now, .before = empty,
                         .expected = with(identity, {{6, kReject}}), .wrong = identity, .key = 0b100'0000u});
    }
    { // The camera moved half a texel: static column 5 fetches between texels 5 and 6, and texel 6 held a moving
      // object: rejected, though the texel it is centred on did not.
        const MotionColumns before = columns_of({{6, object(1.0f, 1.0f, 1.0f)}});
        Mapping expected{};
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            expected[x] = static_cast<float>(x) + 1.0f; // halfway between texels x and x + 1
        }
        expected[5] = kReject;
        expected[6] = kReject;
        Mapping wrong = expected;
        wrong[5] = 6.0f;
        cases.push_back({.what = "TAA motion: a history footprint touching a moving object's texel only through "
                                 "bilinear filtering rejects",
                         .data = &half_texel, .now = empty, .before = before, .expected = expected, .wrong = wrong,
                         .key = 0b10'0000u});
    }
    { // A still dynamic object under alternating jitter: its rim texels shift between frames, but it didn't move,
      // so the background next to it keeps its history.
        MotionColumns now = empty;
        span_of(now, 6, 8, object(0.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: around a still dynamic object under alternating jitter the "
                                 "background keeps its history",
                         .data = &jittered, .now = now, .before = now, .expected = identity,
                         .wrong = with(identity, {{5, kReject}, {9, kReject}}), .key = 0b10'0010'0000u});
    }
    { // A still dynamic object under a translating camera (parallax against the distant background): it moved on
      // screen (one pixel left), the background didn't. Column 9's history is where the object was, but the object
      // itself didn't move (own motion 0): kept.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 6, 8, object(-1.0f, 0.0f, 1.0f));
        span_of(before, 7, 9, object(-1.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: under a translating camera the background next to a still dynamic "
                                 "object keeps its history",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{6, at(7)}, {7, at(8)}, {8, at(9)}}),
                         .wrong = with(identity, {{6, at(7)}, {7, at(8)}, {8, at(9)}, {9, kReject}}),
                         .key = 0b10'0000'0000u});
    }
    { // The previous motion image is read where the previous frame's jitter put it: one texel right here.
        const MotionColumns before = columns_of({{5, object(1.0f, 1.0f, 1.0f)}});
        cases.push_back({.what = "TAA motion: the previous coverage is read shifted by the jitter difference",
                         .data = &jittered, .now = empty, .before = before,
                         .expected = with(identity, {{4, kReject}}), .wrong = with(identity, {{5, kReject}}),
                         .key = 0b11'0000u});
    }
    { // Only this frame drew motion vectors: the previous image holds stale moving coverage from an older frame
      // (as a skipped pass leaves it), which neither test may consult.
        const MotionColumns now = columns_of({{6, object(1.0f, 1.0f, 2.0f)}});
        const MotionColumns stale = columns_of({{5, object(1.0f, 1.0f, 1.0f)}, {6, object(1.0f, 1.0f, 1.0f)}});
        cases.push_back({.what = "TAA motion: without the previous frame's flag, stale coverage rejects nothing",
                         .data = &still, .now = now, .before = stale,
                         .expected = with(identity, {{6, at(5)}}),
                         .wrong = with(identity, {{5, kReject}, {6, kReject}}), .key = 0b110'0000u,
                         .before_drawn = false});
        // Neither frame drew any: the slice-1 resolve, whatever both images hold.
        cases.push_back({.what = "TAA motion: with neither flag set the resolve is the camera-only one",
                         .data = &still, .now = now, .before = stale, .expected = identity,
                         .wrong = with(identity, {{5, kReject}, {6, at(5)}}), .key = 0b110'0000u,
                         .now_drawn = false, .before_drawn = false});
    }

    const auto close = [](float value, float expected) {
        return std::abs(value - expected) <= 2e-3f * std::max(expected, 1.0f); // NaN fails too
    };
    for (const Case& test : cases) {
        const Columns expected = reference(test.expected);
        const Columns wrong = reference(test.wrong);
        bool discriminating = true;
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if ((test.key & (1u << x)) != 0 && std::abs(expected[x] - wrong[x]) < 1e-2f) {
                log::warn("TAA motion case: column {} expected {} but the wrong mapping gives {} too", x, expected[x],
                          wrong[x]);
                discriminating = false;
            }
        }
        const Columns values = run(*test.data, test.now, test.now_drawn, test.before, test.before_drawn);
        bool ok = discriminating;
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if (!close(values[x], expected[x])) {
                log::warn("TAA motion: column {} is {}, expected {}", x, values[x], expected[x]);
                ok = false;
            }
        }
        c.check(ok, test.what);
    }
}

// MotionHistory (scene_draws.hpp): the previous model is the current one on the first frame and after a reset, the
// last committed frame's after a move, and a frame that was never committed (not submitted) changes nothing.
void test_motion_history(Checker& c)
{
    log::info("Self test: motion history (previous models for TAA motion vectors)");
    Scene scene{4};
    const Entity a = scene.create(Transform{.position = {0.0f, 0.0f, 0.0f}});
    const Entity b = scene.create(Transform{.position = {5.0f, 0.0f, 0.0f}});
    scene.set_mesh_renderer(a, MeshRenderer{.dynamic = true});
    scene.set_mesh_renderer(b, MeshRenderer{});
    MotionHistory history;
    history.resize(scene.mesh_renderers().size());
    std::pmr::monotonic_buffer_resource arena;
    const auto frame = [&](glm::vec3 position, bool commit) {
        scene.begin_tick();
        scene.transform(a).position = position;
        std::pmr::vector<MeshDraw> draws{&arena};
        append_mesh_draws(scene, 1.0f, draws, &history);
        if (commit) {
            history.commit();
        }
        return draws;
    };
    const auto at = [](glm::vec3 position) { return glm::translate(glm::mat4{1.0f}, position); };
    const auto first = frame({1.0f, 0.0f, 0.0f}, true);
    c.check(first.size() == 2 && first[0].previous_model == first[0].model && first[0].dynamic && !first[1].dynamic &&
                first[0].renderer_index == 0 && first[1].renderer_index == 1,
            "the first frame's previous model is its current one, with each draw's renderer index and dynamic flag");
    const auto moved = frame({2.0f, 0.0f, 0.0f}, true);
    c.check(moved[0].previous_model == at({1.0f, 0.0f, 0.0f}) && moved[0].model == at({2.0f, 0.0f, 0.0f}) &&
                moved[1].previous_model == moved[1].model,
            "after a move the previous model is the last committed frame's");
    (void)frame({3.0f, 0.0f, 0.0f}, false); // never submitted
    const auto after_failed = frame({4.0f, 0.0f, 0.0f}, true);
    c.check(after_failed[0].previous_model == at({2.0f, 0.0f, 0.0f}),
            "an uncommitted frame leaves the previous models unchanged");
    history.reset();
    const auto after_reset = frame({9.0f, 0.0f, 0.0f}, true);
    c.check(after_reset[0].previous_model == after_reset[0].model, "after reset() the previous model is the current one");
    scene.set_mesh_renderer(a, MeshRenderer{.dynamic = true, .visible = false});
    const auto hidden = frame({10.0f, 0.0f, 0.0f}, true);
    scene.set_mesh_renderer(a, MeshRenderer{.dynamic = true});
    const auto shown = frame({11.0f, 0.0f, 0.0f}, true);
    c.check(hidden.size() == 1 && hidden[0].renderer_index == 1 && shown.size() == 2 &&
                shown[0].previous_model == at({10.0f, 0.0f, 0.0f}),
            "a hidden renderer isn't drawn, and moves on from where it was when it shows again");
    MotionHistory small;
    small.resize(1);
    std::pmr::vector<MeshDraw> draws{&arena};
    append_mesh_draws(scene, 1.0f, draws, &small);
    small.commit();
    draws.clear();
    scene.transform(b).position = {6.0f, 0.0f, 0.0f};
    scene.begin_tick();
    append_mesh_draws(scene, 1.0f, draws, &small);
    c.check(draws[1].previous_model == draws[1].model, "a renderer beyond the history's capacity gets no motion");
}

} // namespace

void taa_tests(const GpuContext& gpu, Checker& c)
{
    test_temporal_jitter(c);
    test_temporal_resolve(gpu, c);
    test_temporal_resolve_motion(gpu, c);
    test_motion_history(c);
}

} // namespace kiln::render_tests

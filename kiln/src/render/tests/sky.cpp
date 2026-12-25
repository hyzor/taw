// The sky and the environment sampled in its place, against CPU copies of the shaders.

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
#include <filesystem>
#include <format>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;
using testing::record_offscreen_test;

// Skybox vs the analytic environment. The cube (256²) is bilinearly filtered, which rounds off the sky gradient's
// two slope discontinuities (F-021): the sqrt at the horizon (8% right at it) and the ground blend saturating 14.5°
// below it (2.2% there, on small values). Everywhere else the error is below 1%; the environment test checks the
// cube's texels themselves to 2e-3. Pixels within ~1.2° of the horizon get their own, looser tolerance (still on
// every channel) instead of loosening it for all pixels.
constexpr float kSkyTolerance = 3e-2f;
constexpr float kSkyHorizonBand = 0.02f;     // |dir.y| below this is near the horizon
constexpr float kSkyHorizonTolerance = 0.12f;

// World-space view direction through `ndc`, unprojected as sky.frag does.
glm::vec3 view_direction_reference(const FrameData& frame, glm::vec2 ndc)
{
    const glm::vec4 near_point = frame.inverse_view_projection * glm::vec4{ndc, 1.0f, 1.0f};
    return glm::normalize(glm::vec3{near_point} / near_point.w - glm::vec3{frame.camera_position});
}

// CPU copy of lattice_noise.glsl: PCG3D lattice hash and value noise.
glm::uvec3 lattice_hash_reference(glm::uvec3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

float lattice_value_reference(glm::ivec3 cell)
{
    return static_cast<float>(lattice_hash_reference(glm::uvec3{cell}).x >> 8u) * (1.0f / 16777216.0f);
}

float lattice_noise2_reference(glm::vec2 p)
{
    const glm::vec2 cell = glm::floor(p);
    const glm::ivec2 i{cell};
    const glm::vec2 f = p - cell;
    const glm::vec2 u = f * f * (3.0f - 2.0f * f);
    const auto at = [&](int x, int y) { return lattice_value_reference(glm::ivec3{i + glm::ivec2{x, y}, 0}); };
    return glm::mix(glm::mix(at(0, 0), at(1, 0), u.x), glm::mix(at(0, 1), at(1, 1), u.x), u.y);
}

// CPU copy of sky_background_radiance() in sky.glsl: the visible gradient, horizon colour below the horizon.
glm::vec3 sky_background_reference(glm::vec3 dir)
{
    constexpr glm::vec3 kVisibleZenith{0.015f, 0.10f, 0.62f};
    constexpr glm::vec3 kVisibleHorizon{0.30f, 0.62f, 1.30f};
    return glm::mix(kVisibleHorizon, kVisibleZenith, std::sqrt(std::max(dir.y, 0.0f)));
}

// CPU copy of sky_clouds.glsl: its constants under the same names, the cloud deck below, high clouds above, horizon haze.
namespace clouds {
constexpr glm::vec2 kCloudWind{0.012f, 0.005f};
constexpr glm::vec2 kCloudEvolve{-0.012f, 0.02f};
constexpr glm::mat2 kCloudOctave{1.6f, 1.2f, -1.2f, 1.6f};
constexpr float kDeckWarp = 0.9f;
constexpr float kDeckWarpScale = 0.55f;
constexpr float kCloudMinDetail = 0.004f;
constexpr glm::vec3 kCloudHaze{0.62f, 0.90f, 1.40f};
constexpr int kCloudPuffOctaves = 3;
constexpr float kCloudPuffScale = 3.1f;
constexpr float kCloudPuffMean = 0.3f;
constexpr float kCloudPuffStrength = 0.40f;
constexpr float kCloudPuffMax = 0.7f;
constexpr float kCloudPuffFade = 3.0f;
constexpr float kCloudPuffMinimum = 0.01f;
constexpr float kCloudSunStep = 0.13f;
constexpr float kCloudRelief = 2.2f;
constexpr float kCloudLight = 0.56f;
constexpr float kDeckScale = 1.7f;
constexpr float kDeckFade = 6.0f;
constexpr float kDeckLevel = 0.60f;
constexpr float kDeckDepth = 0.36f;
constexpr float kDeckHeight = 0.14f;
constexpr int kDeckSteps = 8;
constexpr int kDeckMarchOctaves = 2;
constexpr float kDeckSoftness = 0.34f;
constexpr glm::vec3 kDeckGap{0.025f, 0.14f, 0.62f};
constexpr glm::vec3 kDeckShadow{0.46f, 0.66f, 1.12f};
constexpr glm::vec3 kDeckLit{2.30f, 2.32f, 2.40f};
constexpr float kHighScale = 1.0f;
constexpr float kHighFade = 4.0f;
constexpr float kHighCoverageLow = 0.55f;
constexpr float kHighCoverageHigh = 0.66f;
constexpr float kHighCoreWidth = 0.3f;
constexpr glm::vec3 kHighShadow{0.48f, 0.66f, 1.10f};
constexpr glm::vec3 kHighLit{3.00f, 2.95f, 2.90f};
constexpr float kHazeHeight = 0.03f;

float base(glm::vec2 p)
{
    return ((2.0f * lattice_noise2_reference(p)) +
            lattice_noise2_reference((kCloudOctave * p) + glm::vec2{17.3f, 11.1f})) /
           3.0f;
}

float puff_density(glm::vec2 p, float puff_strength, int octaves, float time)
{
    float puffs = 0.0f;
    if (puff_strength > kCloudPuffMinimum) {
        float weight = 0.55f;
        glm::vec2 q =
            (kCloudOctave * p * (0.5f * kCloudPuffScale)) + glm::vec2{5.2f, 8.7f} + (kCloudEvolve * time);
        for (int o = 0; o < octaves; ++o) {
            puffs += weight * (std::abs((2.0f * lattice_noise2_reference(q)) - 1.0f) - kCloudPuffMean);
            q = (kCloudOctave * q) + glm::vec2{17.3f, 11.1f};
            weight *= 0.5f;
        }
    }
    return puff_strength * puffs;
}

float density(glm::vec2 p, float puff_strength, int octaves, float time)
{
    return base(p) + puff_density(p, puff_strength, octaves, time);
}

float puff_strength(float distance)
{
    const float fade = distance / kCloudPuffFade;
    return kCloudPuffStrength * std::exp(-fade * fade);
}

float light(glm::vec2 p, float density_here, float puffs, glm::vec2 sun_xz, float time)
{
    const float toward_sun = density(p + (kCloudSunStep * sun_xz), puffs, kCloudPuffOctaves, time);
    return std::clamp(kCloudLight + (kCloudRelief * (density_here - toward_sun)), 0.0f, 1.0f);
}

glm::vec3 deck(glm::vec2 plane, float distance, glm::vec2 sun_xz, float time)
{
    const float puffs = puff_strength(distance);
    const glm::vec2 bend_point = (plane + (kCloudWind * time)) * kDeckScale * kDeckWarpScale;
    const glm::vec2 bend{lattice_noise2_reference(bend_point + glm::vec2{3.7f, 41.9f}),
                         lattice_noise2_reference(bend_point + glm::vec2{29.3f, 7.1f})};
    const glm::vec2 drift = (kCloudWind * time) + ((bend - 0.5f) * (kDeckWarp / kDeckScale));
    float height = 1.0f;
    float previous = -1.0f;
    float nearest = -1.0f;
    for (int i = 0; i <= kDeckSteps; ++i) {
        const float ray = 1.0f - (static_cast<float>(i) / static_cast<float>(kDeckSteps));
        const glm::vec2 p = ((plane * (1.0f - (kDeckHeight * ray))) + drift) * kDeckScale;
        float marched = base(p) + (kCloudPuffMax * puffs);
        if (((marched - kDeckLevel) / kDeckDepth) - ray > -kDeckSoftness) {
            marched += puff_density(p, puffs, kDeckMarchOctaves, time) - (kCloudPuffMax * puffs);
        }
        const float over = ((marched - kDeckLevel) / kDeckDepth) - ray;
        if (over > nearest) {
            nearest = over;
            height = ray;
        }
        if (over >= 0.0f) {
            if (i > 0) {
                height = ray + (over / (over - previous) / static_cast<float>(kDeckSteps));
            }
            break;
        }
        previous = over;
    }
    const float coverage = glm::smoothstep(-kDeckSoftness, 0.0f, nearest);
    if (coverage <= 0.0f) {
        return kDeckGap;
    }
    const glm::vec2 p = ((plane * (1.0f - (kDeckHeight * height))) + drift) * kDeckScale;
    const float lit = light(p, density(p, puffs, kCloudPuffOctaves, time), puffs, sun_xz, time) *
                      (0.6f + (0.4f * height));
    return glm::mix(kDeckGap, glm::mix(kDeckShadow, kDeckLit, lit), coverage);
}
} // namespace clouds

glm::vec3 visible_sky_reference(glm::vec3 dir, glm::vec3 open_sky, glm::vec3 sun_dir, float time)
{
    using namespace clouds;
    const glm::vec2 xz{dir.x, dir.z};
    const glm::vec2 sun_xz{sun_dir.x, sun_dir.z};
    glm::vec3 radiance;
    if (dir.y > 0.0f) {
        const float distance = 1.0f / dir.y;
        const float detail = std::exp(-distance / kHighFade);
        radiance = open_sky;
        if (detail > kCloudMinDetail) {
            const glm::vec2 p = ((xz * distance) + (kCloudWind * time)) * kHighScale;
            const float puffs = puff_strength(distance);
            const float here = density(p, puffs, kCloudPuffOctaves, time);
            const float coverage = glm::smoothstep(kHighCoverageLow, kHighCoverageHigh, here) * detail;
            const float core = glm::smoothstep(kHighCoverageHigh, kHighCoverageHigh + kHighCoreWidth, here);
            const float lit = light(p, here, puffs, sun_xz, time) * (1.0f - (0.6f * core));
            radiance = glm::mix(open_sky, glm::mix(kHighShadow, kHighLit, lit), coverage);
        }
    } else {
        const float distance = 1.0f / std::max(-dir.y, 1e-6f);
        const float detail = std::exp(-distance / kDeckFade);
        radiance = kCloudHaze;
        if (detail > kCloudMinDetail) {
            radiance = glm::mix(kCloudHaze, deck(xz * distance, distance, sun_xz, time), detail);
        }
    }
    return glm::mix(radiance, kCloudHaze, std::exp(-std::abs(dir.y) / kHazeHeight));
}

// CPU copy of sky.frag for one pixel: gradient plus sun disk as the open sky, under the clouds at the frame's time.
glm::vec3 sky_reference(const FrameData& frame, glm::vec2 ndc)
{
    constexpr float kSunCosRadius = 0.9995f;
    constexpr float kSunDiskScale = 15.0f;
    const glm::vec3 dir = view_direction_reference(frame, ndc);
    const float sun =
        glm::smoothstep(kSunCosRadius - 0.0002f, kSunCosRadius, glm::dot(dir, glm::vec3{frame.sun_direction}));
    const glm::vec3 open_sky = sky_background_reference(dir) + (sun * kSunDiskScale * glm::vec3{frame.sun_color});
    return visible_sky_reference(dir, open_sky, glm::vec3{frame.sun_direction}, frame.time.x);
}

// Per-pixel relative error of a fullscreen test render against `reference(ndc)`, split into pixels near the horizon
// (|dir.y| < kSkyHorizonBand) and the rest. NaN counts as an infinite error.
struct SkyErrors {
    float worst = 0.0f;
    float worst_horizon = 0.0f;
};

template <std::size_t N, typename Reference>
SkyErrors sky_errors(const FrameData& frame, VkExtent2D extent, const std::array<glm::vec4, N>& pixels,
                     Reference reference)
{
    SkyErrors errors;
    for (std::uint32_t y = 0; y < extent.height; ++y) {
        for (std::uint32_t x = 0; x < extent.width; ++x) {
            // Pixel centres, as the rasterizer interpolates the fullscreen triangle's uv. Relative tolerance: the sun
            // is far brighter than the sky.
            const glm::vec2 ndc{(static_cast<float>(x) + 0.5f) / static_cast<float>(extent.width) * 2.0f - 1.0f,
                                (static_cast<float>(y) + 0.5f) / static_cast<float>(extent.height) * 2.0f - 1.0f};
            const glm::vec3 expected = reference(ndc);
            const glm::vec3 actual{pixels[(y * extent.width) + x]};
            const glm::vec3 error = glm::abs(actual - expected) / glm::max(glm::abs(expected), glm::vec3{0.05f});
            const bool finite = std::isfinite(error.r) && std::isfinite(error.g) && std::isfinite(error.b);
            float& bucket = std::abs(view_direction_reference(frame, ndc).y) < kSkyHorizonBand ? errors.worst_horizon
                                                                                                : errors.worst;
            bucket = finite ? std::max({bucket, error.r, error.g, error.b}) : std::numeric_limits<float>::infinity();
        }
    }
    return errors;
}

// Renders the visible sky through the renderer's recording path (sky_draw.hpp) for several cameras and times and
// compares every pixel with the CPU mirror (gradient, sun disk, clouds). Checks that the per-frame data reaches the
// shader through its buffer device address, that the sky follows the view direction, that the horizon is the haze
// band, that looking down shows a cloud deck with gaps and looking up scattered clouds, and that both drift with
// FrameData.time.
void test_sky(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: per-frame data and skybox (gradient, sun, clouds)");
    constexpr VkExtent2D kExtent{.width = 17, .height = 17}; // odd: the centre pixel looks exactly along the view axis
    constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
    constexpr std::size_t kPixels = std::size_t{kExtent.width} * kExtent.height;

    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test frame data"});
    auto output = Image::create(gpu, {.format = kFormat,
                                      .extent = kExtent,
                                      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                      .debug_name = "self-test sky output"});
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(frame_data, "frame data buffer created") || !c.expect(output, "sky output image created") ||
        !c.expect(cache, "pipeline cache created")) {
        return;
    }
    c.check(frame_data->device_address() != 0, "frame data buffer has a device address");
    auto sky = create_sky_pipeline(gpu, *cache, kFormat, VK_FORMAT_UNDEFINED, "self-test sky");
    if (!c.expect(sky, "sky pipeline created")) {
        return;
    }

    struct View {
        std::string_view name;
        float yaw;
        float pitch;
        float time;
    };
    // The sun sits 20° up along +X (yaw -90°): only the "sun" views look straight at it. "looking up" and "looking
    // down" are drawn again 60 s later for the drift checks; the sun at 55 s, when its
    // ray is clear (the control), and again at 230 s, when a cloud covers part of it.
    constexpr float kDriftSeconds = 60.0f;
    constexpr float kSunClearSeconds = 55.0f;
    constexpr float kSunCoveredSeconds = 230.0f;
    const SunLight sun{.direction = {std::cos(0.349f), std::sin(0.349f), 0.0f}, .color = glm::vec3{50.0f}};
    constexpr std::array kViews{View{.name = "level", .yaw = 0.0f, .pitch = 0.0f, .time = 0.0f},
                                View{.name = "looking up", .yaw = 0.0f, .pitch = 1.0f, .time = 0.0f},
                                View{.name = "at the sun",
                                     .yaw = -1.5707964f,
                                     .pitch = 0.349f,
                                     .time = kSunClearSeconds},
                                View{.name = "behind", .yaw = std::numbers::pi_v<float>, .pitch = 0.3f, .time = 0.0f},
                                View{.name = "looking down", .yaw = 0.0f, .pitch = -1.45f, .time = 0.0f},
                                View{.name = "up, later", .yaw = 0.0f, .pitch = 1.0f, .time = kDriftSeconds},
                                View{.name = "down, later", .yaw = 0.0f, .pitch = -1.45f, .time = kDriftSeconds},
                                View{.name = "sun, covered",
                                     .yaw = -1.5707964f,
                                     .pitch = 0.349f,
                                     .time = kSunCoveredSeconds}};
    constexpr std::size_t kUp = 1;
    constexpr std::size_t kSun = 2;
    constexpr std::size_t kDown = 4;
    constexpr std::size_t kUpLater = 5;
    constexpr std::size_t kDownLater = 6;
    constexpr std::size_t kSunCovered = 7;
    std::vector<std::array<glm::vec4, kPixels>> images(kViews.size());
    std::array<FrameData, kViews.size()> frames{};
    for (std::size_t v = 0; v < kViews.size(); ++v) {
        const Camera camera{.position = {0.0f, 1.0f, 0.0f},
                            .orientation = yaw_pitch_orientation(kViews[v].yaw, kViews[v].pitch)};
        frames[v] = make_frame_data(camera, 1.0f, sun, kViews[v].time);
        if (frame_data->write(std::as_bytes(std::span{&frames[v], 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const auto draw = [&](VkCommandBuffer cmd) { record_sky(cmd, *sky, frame_data->device_address()); };
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_offscreen_test(cmd, dst, *output, nullptr, draw);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * sizeof(glm::vec4), record);
        if (result.size() != kPixels * sizeof(glm::vec4)) {
            return;
        }
        std::memcpy(images[v].data(), result.data(), result.size());

        const SkyErrors errors = sky_errors(frames[v], kExtent, images[v],
                                            [&](glm::vec2 ndc) { return sky_reference(frames[v], ndc); });
        const glm::vec3 centre{images[v][kPixels / 2]};
        log::info("         {:13}: centre ({:.3f}, {:.3f}, {:.3f}), worst relative error {:.2e} (at the horizon {:.2e})",
                  kViews[v].name, centre.r, centre.g, centre.b, errors.worst, errors.worst_horizon);
        c.check(errors.worst < kSkyTolerance && errors.worst_horizon < kSkyHorizonTolerance,
                std::format("sky matches the CPU reference ({})", kViews[v].name));
    }

    // Level: the centre looks exactly along the horizon, which is the haze band from both sides.
    const glm::vec3 level_centre{images[0][kPixels / 2]};
    c.check(glm::all(glm::lessThan(glm::abs(level_centre - clouds::kCloudHaze), glm::vec3{1e-3f})),
            "looking level shows the horizon haze band at the centre");

    // Looking down, an independent (GPU-side) count: sunlit deck tops (brighter than any open sky) and gaps (darker
    // than any cloud), by the green channel, which tracks brightness and moves least when the clouds' blue tint is
    // tuned. Guards a deck that is solid, empty or missing even if the shader and its CPU mirror
    // were wrong the same way.
    const auto deck_fractions = [&](std::size_t v) {
        std::size_t tops = 0;
        std::size_t gaps = 0;
        for (const glm::vec4& p : images[v]) {
            tops += static_cast<std::size_t>(p.g > 1.0f);
            gaps += static_cast<std::size_t>(p.g < 0.5f);
        }
        return std::pair{static_cast<float>(tops) / static_cast<float>(kPixels),
                         static_cast<float>(gaps) / static_cast<float>(kPixels)};
    };
    for (const std::size_t v : {kDown, kDownLater}) {
        const auto [tops, gaps] = deck_fractions(v);
        log::info("         {:13}: sunlit deck tops {:.0f}%, gaps {:.0f}%", kViews[v].name, tops * 100.0f,
                  gaps * 100.0f);
        c.check(tops > 0.1f && gaps > 0.05f && tops + gaps < 0.95f,
                std::format("looking down shows a cloud deck with sunlit tops and gaps ({})", kViews[v].name));
    }
    float deck_drift = 0.0f;
    for (std::size_t i = 0; i < kPixels; ++i) {
        deck_drift = std::max(deck_drift, glm::length(glm::vec3{images[kDown][i]} - glm::vec3{images[kDownLater][i]}));
    }
    c.check(deck_drift > 0.1f,
            std::format("the deck drifts over {:.0f} s (largest change {:.3f})", kDriftSeconds, deck_drift));

    // Overhead, an independent (GPU-side) count of cloudy pixels: those that differ visibly from the clear gradient.
    // Guards an always- or never-cloudy sky even if the shader and its CPU mirror were wrong the same way.
    const auto cloudy_fraction = [&](std::size_t v) {
        std::size_t cloudy = 0;
        for (std::uint32_t y = 0; y < kExtent.height; ++y) {
            for (std::uint32_t x = 0; x < kExtent.width; ++x) {
                const glm::vec2 ndc{(static_cast<float>(x) + 0.5f) / static_cast<float>(kExtent.width) * 2.0f - 1.0f,
                                    (static_cast<float>(y) + 0.5f) / static_cast<float>(kExtent.height) * 2.0f - 1.0f};
                const glm::vec3 clear = sky_background_reference(view_direction_reference(frames[v], ndc));
                cloudy += static_cast<std::size_t>(
                    glm::length(glm::vec3{images[v][(y * kExtent.width) + x]} - clear) > 0.1f);
            }
        }
        return static_cast<float>(cloudy) / static_cast<float>(kPixels);
    };
    const float up_cloudy = cloudy_fraction(kUp);
    const float up_later_cloudy = cloudy_fraction(kUpLater);
    log::info("         cloudy pixels looking up: {:.0f}% now, {:.0f}% {:.0f} s later", up_cloudy * 100.0f,
              up_later_cloudy * 100.0f, kDriftSeconds);
    c.check(up_cloudy > 0.1f && up_cloudy < 0.9f && up_later_cloudy > 0.1f && up_later_cloudy < 0.9f,
            "looking up shows some clouds and some clear sky");
    float drift = 0.0f;
    for (std::size_t i = 0; i < kPixels; ++i) {
        drift = std::max(drift, glm::length(glm::vec3{images[kUp][i]} - glm::vec3{images[kUpLater][i]}));
    }
    c.check(drift > 0.1f, std::format("clouds drift over {:.0f} s (largest change {:.3f})", kDriftSeconds, drift));

    // The sun disk shows through whatever cloud covers it. visible_sky() is affine in the open sky, so the share of
    // the open sky (and the sun disk) left at a direction is the difference of two evaluations. At kSunClearSeconds the sun's
    // ray is clear (the control); at kSunCoveredSeconds a cloud covers part of it, and the centre must match the
    // attenuated disk, so a shader that drew the disk over the clouds fails.
    const glm::vec3 sun_dir = glm::normalize(sun.direction);
    const auto open_sky_left = [&](float time) {
        return visible_sky_reference(sun_dir, glm::vec3{1.0f}, sun_dir, time).r -
               visible_sky_reference(sun_dir, glm::vec3{0.0f}, sun_dir, time).r;
    };
    const float clear_left = open_sky_left(kSunClearSeconds);
    const float covered_left = open_sky_left(kSunCoveredSeconds);
    const float clear_centre = images[kSun][kPixels / 2].r;
    const float covered_centre = images[kSunCovered][kPixels / 2].r;
    const float covered_expected = sky_reference(frames[kSunCovered], glm::vec2{0.0f}).r;
    log::info("         open sky left toward the sun: {:.3f} at {:.0f} s, {:.3f} at {:.0f} s (centre {:.1f}, expected {:.1f})",
              clear_left, kSunClearSeconds, covered_left, kSunCoveredSeconds, covered_centre, covered_expected);
    c.check(clear_left > 0.99f && clear_centre > 50.0f * 15.0f * 0.99f,
            "looking at the sun shows the full sun disk at the centre when no cloud covers it");
    c.check(covered_left > 0.1f && covered_left < 0.9f &&
                std::abs(covered_centre - covered_expected) < 0.03f * covered_expected &&
                covered_centre < clear_centre * (covered_left + 0.05f),
            "a cloud over the sun dims the sun disk by its coverage");
    c.check(glm::vec3{images[kUp][kPixels / 2]}.b > glm::vec3{images[0][kPixels / 2]}.r * 0.5f,
            "looking up is lit sky (not black)");
}

// The environment cube sampled by direction (environment_sample_test.frag) vs the analytic environment. The cube
// (256²) is bilinearly filtered, which rounds off the lighting sky's two slope discontinuities (F-021): see
// kSkyTolerance. Checks that the cube's faces are oriented as the hardware samples them: a view straight at the window
// panel must see it, and straight down the ground. (The skybox sampled this cube until 10.2h, G-041.)
void test_environment_sampling(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: environment cube sampled by direction");
    constexpr VkExtent2D kExtent{.width = 9, .height = 9}; // odd: the centre pixel looks exactly along the view axis
    constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
    constexpr std::size_t kPixels = std::size_t{kExtent.width} * kExtent.height;

    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test frame data"});
    auto output = Image::create(gpu, {.format = kFormat,
                                      .extent = kExtent,
                                      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                      .debug_name = "self-test environment sample output"});
    auto cache = PipelineCache::create(gpu, {});
    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    auto fragment = ShaderModule::load(gpu, "environment_sample_test.frag");
    if (!c.expect(frame_data, "frame data buffer created") || !c.expect(output, "sample output image created") ||
        !c.expect(cache, "pipeline cache created") || !c.expect(vertex, "fullscreen vertex shader loaded") ||
        !c.expect(fragment, "environment sample shader loaded")) {
        return;
    }
    auto environment = Environment::create(gpu, *cache, {}); // the renderer's default size
    const VkDescriptorSetLayoutBinding cube_binding{
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    auto inputs = DescriptorSetLayout::create_push(gpu, std::span{&cube_binding, 1}, "self-test environment sample");
    if (!c.expect(environment, "environment generated") || !c.expect(inputs, "sample descriptor layout created")) {
        return;
    }
    const VkDescriptorSetLayout set_layout = inputs->handle();
    auto pipeline = GraphicsPipeline::create(gpu, *cache,
                                             {.vertex = vertex->handle(),
                                              .fragment = fragment->handle(),
                                              .cull_mode = VK_CULL_MODE_NONE,
                                              .depth_test = false,
                                              .depth_write = false,
                                              .color_formats = std::span{&kFormat, 1},
                                              .push_constant_size = sizeof(VkDeviceAddress),
                                              .set_layouts = std::span{&set_layout, 1},
                                              .debug_name = "self-test environment sample"});
    if (!c.expect(pipeline, "environment sample pipeline created")) {
        return;
    }

    struct View {
        std::string_view name;
        float yaw;
        float pitch;
    };
    // The window panel's centre (-1, 0.3, -0.25) is 76° to the left of -Z (yaw +1.326) and 16.2° up. The views'
    // centres sample all six cube faces: -Z (level), +Y (looking up), +X (right), -X (window), +Z (behind), -Y (down).
    constexpr std::array kViews{View{.name = "level", .yaw = 0.0f, .pitch = 0.0f},
                                View{.name = "looking up", .yaw = 0.0f, .pitch = 1.0f},
                                View{.name = "right", .yaw = -1.5707964f, .pitch = 0.349f},
                                View{.name = "at the window", .yaw = 1.3258f, .pitch = 0.2829f},
                                View{.name = "behind", .yaw = std::numbers::pi_v<float>, .pitch = 0.3f},
                                View{.name = "looking down", .yaw = 0.0f, .pitch = -1.45f}};
    constexpr std::size_t kWindow = 3;
    constexpr std::size_t kDown = 5;
    std::array<glm::vec3, kViews.size()> centres{};
    for (std::size_t v = 0; v < kViews.size(); ++v) {
        const Camera camera{.position = {0.0f, 1.0f, 0.0f},
                            .orientation = yaw_pitch_orientation(kViews[v].yaw, kViews[v].pitch)};
        const FrameData data = make_frame_data(camera, 1.0f, SunLight{}, 0.0f);
        if (frame_data->write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const VkDeviceAddress address = frame_data->device_address();
        const auto draw = [&](VkCommandBuffer cmd) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->handle());
            const VkDescriptorImageInfo cube_info{.sampler = environment->sampler(),
                                                  .imageView = environment->cube().view(),
                                                  .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const VkWriteDescriptorSet write{
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &cube_info,
            };
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->layout(), 0, 1, &write);
            vkCmdPushConstants(cmd, pipeline->layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(address), &address);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        };
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_offscreen_test(cmd, dst, *output, nullptr, draw);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * sizeof(glm::vec4), record);
        if (result.size() != kPixels * sizeof(glm::vec4)) {
            return;
        }
        std::array<glm::vec4, kPixels> pixels{};
        std::memcpy(pixels.data(), result.data(), result.size());
        const SkyErrors errors = sky_errors(data, kExtent, pixels, [&](glm::vec2 ndc) {
            return environment_reference(view_direction_reference(data, ndc));
        });
        centres[v] = glm::vec3{pixels[kPixels / 2]};
        log::info("         {:13}: centre ({:.3f}, {:.3f}, {:.3f}), worst relative error {:.2e} (at the horizon {:.2e})",
                  kViews[v].name, centres[v].r, centres[v].g, centres[v].b, errors.worst, errors.worst_horizon);
        c.check(errors.worst < kSkyTolerance && errors.worst_horizon < kSkyHorizonTolerance,
                std::format("environment cube matches the CPU reference ({})", kViews[v].name));
    }
    c.check(glm::all(glm::lessThan(glm::abs(centres[kWindow] - glm::vec3{2.0f, 2.3f, 2.8f}), glm::vec3{0.01f})),
            "looking at the window shows the window panel at the centre (cube faces oriented as sampled)");
    // Ground (0.12, 0.10, 0.09) straight down: catches a -Y face swapped with +Y (zenith blue) or a side face.
    c.check(glm::all(glm::lessThan(glm::abs(centres[kDown] - glm::vec3{0.12f, 0.10f, 0.09f}), glm::vec3{0.005f})),
            "looking down shows the ground at the centre");
}

} // namespace

void sky_tests(const GpuContext& gpu, Checker& c)
{
    test_sky(gpu, c);
    test_environment_sampling(gpu, c);
}

} // namespace kiln::render_tests

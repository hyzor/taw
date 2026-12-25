// The environment map and the image-based lighting made from it.

#include "references.hpp"
#include "lit_support.hpp"
#include "topics.hpp"

#include "kiln/core/log.hpp"
#include "kiln/render/ambient_occlusion.hpp"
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
#include <glm/gtc/packing.hpp>

#include <algorithm>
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
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;

// CPU copy of cube_direction() in cube.glsl (Vulkan's cube face table): unnormalized direction through `st` of `face`.
glm::vec3 cube_direction_reference(std::uint32_t face, glm::vec2 st)
{
    switch (face) {
    case 0: return {1.0f, -st.y, -st.x};
    case 1: return {-1.0f, -st.y, st.x};
    case 2: return {st.x, 1.0f, st.y};
    case 3: return {st.x, -1.0f, -st.y};
    case 4: return {st.x, -st.y, 1.0f};
    default: return {-st.x, -st.y, -1.0f};
    }
}

// Reads mip `mip` of every layer of an RGBA16F `image` in SHADER_READ_ONLY_OPTIMAL layout (left as it was), layer
// after layer, as floats. Empty on failure.
std::vector<glm::vec4> read_image_mip(const GpuContext& gpu, Checker& c, const Image& image, std::uint32_t mip)
{
    const std::uint32_t side = std::max(image.extent().width >> mip, 1u);
    const std::size_t texels = std::size_t{side} * side * image.array_layers();
    const auto transition = [&](VkCommandBuffer cmd, VkImageLayout from, VkImageLayout to,
                                VkPipelineStageFlags2 src_stage, VkPipelineStageFlags2 dst_stage,
                                VkAccessFlags2 dst_access) {
        const VkImageMemoryBarrier2 image_barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = src_stage,
            .dstStageMask = dst_stage,
            .dstAccessMask = dst_access,
            .oldLayout = from,
            .newLayout = to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image.handle(),
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .baseMipLevel = mip,
                                 .levelCount = 1,
                                 .layerCount = image.array_layers()},
        };
        const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = 1,
                                          .pImageMemoryBarriers = &image_barrier};
        vkCmdPipelineBarrier2(cmd, &dependency);
    };
    const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
        transition(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferImageCopy region{
            .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .mipLevel = mip,
                                 .layerCount = image.array_layers()},
            .imageExtent = {.width = side, .height = side, .depth = 1},
        };
        vkCmdCopyImageToBuffer(cmd, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COPY_BIT, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    };
    const std::vector<std::byte> bytes = read_back(gpu, c, texels * sizeof(std::uint64_t), record);
    std::vector<glm::vec4> values;
    if (bytes.size() == texels * sizeof(std::uint64_t)) {
        std::vector<std::uint64_t> packed(texels); // one RGBA16F texel each, R in the lowest 16 bits
        std::memcpy(packed.data(), bytes.data(), bytes.size());
        values.reserve(texels);
        for (const std::uint64_t texel : packed) {
            values.push_back(glm::unpackHalf4x16(texel));
        }
    }
    return values;
}

// Environment::create() on a small cube: every mip 0 texel of every face matches the CPU environment along its
// texel-centre direction (generation and face table), and mip 1 is the 2×2 average of mip 0 (the blit chain).
void test_environment(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: environment cube generation (texels per face, mips)");
    constexpr std::uint32_t kSize = 16;
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    auto environment = Environment::create(gpu, *cache, {.size = kSize});
    if (!c.expect(environment, "environment generated")) {
        return;
    }
    const Image& cube = environment->cube();
    const bool shape_ok =
        cube.cube() && cube.array_layers() == 6 && cube.mip_levels() == 5 && cube.extent().width == kSize;
    c.check(shape_ok, "environment is a 16² cube with a full mip chain (5 levels)");
    if (!shape_ok) {
        return; // the texel loops below assume this shape
    }

    const std::vector<glm::vec4> mip0 = read_image_mip(gpu, c, cube, 0);
    const std::vector<glm::vec4> mip1 = read_image_mip(gpu, c, cube, 1);
    if (mip0.empty() || mip1.empty()) {
        return;
    }

    // fp16 keeps 11 significant bits (relative step 4.9e-4); GPU and CPU math differ slightly on top of that.
    constexpr float kTolerance = 2e-3f;
    const auto relative_error = [](glm::vec3 actual, glm::vec3 expected) {
        const glm::vec3 e = glm::abs(actual - expected) / glm::max(glm::abs(expected), glm::vec3{0.05f});
        return std::isfinite(e.r) && std::isfinite(e.g) && std::isfinite(e.b)
                   ? std::max({e.r, e.g, e.b})
                   : std::numeric_limits<float>::infinity();
    };
    float worst_texel = 0.0f;
    bool alpha_ok = true;
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < kSize; ++y) {
            for (std::uint32_t x = 0; x < kSize; ++x) {
                const glm::vec2 st = ((glm::vec2{x, y} + 0.5f) / static_cast<float>(kSize) * 2.0f) - 1.0f;
                const glm::vec3 expected = environment_reference(glm::normalize(cube_direction_reference(face, st)));
                const glm::vec4 actual = mip0[(((face * kSize) + y) * kSize) + x];
                worst_texel = std::max(worst_texel, relative_error(glm::vec3{actual}, expected));
                alpha_ok = alpha_ok && actual.a == 1.0f;
            }
        }
    }
    constexpr std::uint32_t kHalf = kSize / 2;
    float worst_mip = 0.0f;
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < kHalf; ++y) {
            for (std::uint32_t x = 0; x < kHalf; ++x) {
                const auto parent = [&](std::uint32_t px, std::uint32_t py) {
                    return glm::vec3{mip0[(((face * kSize) + py) * kSize) + px]};
                };
                const glm::vec3 average = (parent(2 * x, 2 * y) + parent((2 * x) + 1, 2 * y) +
                                           parent(2 * x, (2 * y) + 1) + parent((2 * x) + 1, (2 * y) + 1)) *
                                          0.25f;
                const glm::vec3 actual{mip1[(((face * kHalf) + y) * kHalf) + x]};
                worst_mip = std::max(worst_mip, relative_error(actual, average));
            }
        }
    }
    log::info("         worst relative error: mip 0 texels {:.2e}, mip 1 vs 2x2 average {:.2e}", worst_texel,
              worst_mip);
    c.check(worst_texel < kTolerance && alpha_ok, "every mip 0 texel matches the environment along its direction");
    c.check(worst_mip < kTolerance, "mip 1 is the 2x2 average of mip 0");
}

glm::mat3 tangent_frame_reference(glm::vec3 n)
{
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float b = n.x * n.y * a;
    return {glm::vec3{1.0f + (s * n.x * n.x * a), s * b, -s * n.x}, glm::vec3{b, s + (n.y * n.y * a), -n.y}, n};
}

glm::vec3 sample_cosine_reference(glm::vec2 xi)
{
    const float phi = 2.0f * std::numbers::pi_v<float> * xi.x;
    const float r = std::sqrt(xi.y);
    return {r * std::cos(phi), r * std::sin(phi), std::sqrt(std::max(1.0f - xi.y, 0.0f))};
}

// A + B on the BRDF LUT's smoothest row (roughness 1/64): Smith masking is negligible there (measured >= 0.9995).
constexpr float kSmoothReflectance = 0.99f;

// The GPU irradiance reads prefiltered environment mips (filtered importance sampling), which blur the ground's
// blend into the sky across the horizon: 2.2% on the ground-facing (-Y) face, <= 1% elsewhere (HANDBOOK F-022).
constexpr float kIrradianceTolerance = 3.5e-2f;

// The roughest specular mip reads blurred environment mips too; with no mip bias and 4096 samples it is within 1%
// on every face (HANDBOOK F-022, which also has the numbers with the bias and fewer samples).
constexpr float kSpecularTolerance = 2.5e-2f;

// specular.comp's estimator for one direction `n` (= v) and perceptual roughness, with GGX samples read from
// environment_reference() itself (no cube, no mips) and many more of them.
glm::vec3 specular_reference(glm::vec3 n, float roughness)
{
    constexpr std::uint32_t kSamples = 16384;
    const float alpha = roughness * roughness;
    const glm::mat3 frame = tangent_frame_reference(n);
    glm::vec3 sum{0.0f};
    float weight = 0.0f;
    for (std::uint32_t i = 0; i < kSamples; ++i) {
        const glm::vec3 h = sample_ggx_reference(hammersley_reference(i, kSamples), alpha);
        const glm::vec3 l = (2.0f * h.z * h) - glm::vec3{0.0f, 0.0f, 1.0f};
        if (l.z > 0.0f) {
            sum += environment_reference(glm::normalize(frame * l)) * l.z;
            weight += l.z;
        }
    }
    return sum / weight;
}

// Irradiance (E / pi) of the procedural environment around `n`, integrated finely on the CPU: a stratified
// 128 × 128 grid of cosine-weighted directions, each read from environment_reference() itself (no cube, no mips).
glm::vec3 irradiance_reference(glm::vec3 n)
{
    constexpr std::uint32_t kGrid = 128;
    const glm::mat3 frame = tangent_frame_reference(n);
    glm::dvec3 sum{0.0};
    for (std::uint32_t j = 0; j < kGrid; ++j) {
        for (std::uint32_t i = 0; i < kGrid; ++i) {
            const glm::vec2 xi = (glm::vec2{i, j} + 0.5f) / static_cast<float>(kGrid);
            sum += glm::dvec3{environment_reference(glm::normalize(frame * sample_cosine_reference(xi)))};
        }
    }
    return glm::vec3{sum / static_cast<double>(kGrid * kGrid)};
}

// The image-based lighting maps (HANDBOOK A-039).
// - White furnace: under a uniform environment of radiance L, every irradiance texel and every texel of every
//   specular mip equals L (both are normalized averages of L), and the BRDF LUT doesn't create energy (A, B >= 0,
//   A + B <= 1); a nearly smooth surface reflects almost everything.
// - The LUT matches the CPU integration with the same samples, texel for texel.
// - The irradiance of the procedural environment matches a fine CPU integration at the centre of every face: checks
//   the convolution's orientation and cosine weighting, not just its normalization.
void test_ibl(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: image-based lighting (white furnace, BRDF LUT, irradiance)");
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    constexpr glm::vec3 kRadiance{0.5f, 1.0f, 2.0f};
    constexpr std::uint32_t kLutSize = 32;
    auto furnace = Environment::create(gpu, *cache,
                                       {.size = 16,
                                        .irradiance_size = 8,
                                        .specular_size = 16,
                                        .specular_mips = 5,
                                        .brdf_lut_size = kLutSize,
                                        .uniform_radiance = kRadiance});
    if (!c.expect(furnace, "uniform environment generated")) {
        return;
    }

    // Worst relative error of `texels` against `expected`; infinite for no texels or a NaN.
    const auto worst_error = [](std::span<const glm::vec4> texels, glm::vec3 expected) {
        float worst = texels.empty() ? std::numeric_limits<float>::infinity() : 0.0f;
        for (const glm::vec4& texel : texels) {
            const glm::vec3 e = glm::abs(glm::vec3{texel} - expected) / expected;
            const bool finite = std::isfinite(e.r) && std::isfinite(e.g) && std::isfinite(e.b);
            worst = finite ? std::max({worst, e.r, e.g, e.b}) : std::numeric_limits<float>::infinity();
        }
        return worst;
    };
    constexpr float kTolerance = 2e-3f; // fp16 storage plus summation order
    const float irradiance_error = worst_error(read_image_mip(gpu, c, furnace->irradiance(), 0), kRadiance);
    float specular_error = 0.0f;
    for (std::uint32_t mip = 0; mip < furnace->specular().mip_levels(); ++mip) {
        const std::vector<glm::vec4> texels = read_image_mip(gpu, c, furnace->specular(), mip);
        specular_error = std::max(specular_error, worst_error(texels, kRadiance));
    }
    log::info("         white furnace: worst relative error irradiance {:.2e}, specular (all {} mips) {:.2e}",
              irradiance_error, furnace->specular().mip_levels(), specular_error);
    c.check(irradiance_error < kTolerance, "white furnace: every irradiance texel equals the uniform radiance");
    c.check(specular_error < kTolerance, "white furnace: every texel of every specular mip equals the radiance");

    const std::vector<glm::vec4> lut = read_image_mip(gpu, c, furnace->brdf_lut(), 0);
    if (lut.size() != std::size_t{kLutSize} * kLutSize) {
        c.check(false, std::format("BRDF LUT read back with {} texels, expected {}", lut.size(), kLutSize * kLutSize));
        return;
    }
    bool bounded = true;
    float worst_lut = 0.0f;
    float smooth_min = std::numeric_limits<float>::infinity(); // A + B on the smoothest row
    for (std::uint32_t y = 0; y < kLutSize; ++y) {
        for (std::uint32_t x = 0; x < kLutSize; ++x) {
            const glm::vec3 actual{lut[(y * kLutSize) + x]};
            const glm::vec2 centre = (glm::vec2{x, y} + 0.5f) / static_cast<float>(kLutSize);
            const glm::vec3 expected = brdf_lut_reference(centre.x, centre.y);
            const glm::vec3 error = glm::abs(actual - expected);
            worst_lut = std::isfinite(error.x) && std::isfinite(error.y) && std::isfinite(error.z)
                            ? std::max({worst_lut, error.x, error.y, error.z})
                            : std::numeric_limits<float>::infinity();
            // C weighs μ (1 - μ)^6 <= 6^6 / 7^7 ≈ 0.057 by the same weights as A + B.
            bounded = bounded && actual.x >= 0.0f && actual.y >= 0.0f && actual.x + actual.y <= 1.0f + kTolerance &&
                      actual.z >= 0.0f && actual.z <= (0.057f * (actual.x + actual.y)) + kTolerance;
            if (y == 0) {
                smooth_min = std::min(smooth_min, actual.x + actual.y);
            }
        }
    }
    log::info("         BRDF LUT {}²: worst absolute error {:.2e}, smoothest row A + B >= {:.4f}", kLutSize, worst_lut,
              smooth_min);
    c.check(bounded, "BRDF LUT: scale and bias are non-negative and A + B <= 1; the F82 term C is within its bounds");
    c.check(worst_lut < kTolerance, "BRDF LUT matches the CPU integration texel for texel");
    c.check(smooth_min > kSmoothReflectance, "BRDF LUT: a nearly smooth surface reflects almost all light");

    constexpr std::uint32_t kIrradianceSize = 8;
    auto procedural = Environment::create(gpu, *cache,
                                          {.size = 64,
                                           .irradiance_size = kIrradianceSize,
                                           .specular_size = 8,
                                           .specular_mips = 4, // the last (roughness 1) is 1², at the face centres
                                           .brdf_lut_size = 4});
    if (!c.expect(procedural, "procedural environment generated")) {
        return;
    }
    const std::vector<glm::vec4> irradiance = read_image_mip(gpu, c, procedural->irradiance(), 0);
    constexpr std::size_t kIrradianceTexels = std::size_t{kIrradianceSize} * kIrradianceSize * 6;
    if (irradiance.size() != kIrradianceTexels) {
        c.check(false, std::format("irradiance read back with {} texels, expected {}", irradiance.size(),
                                   kIrradianceTexels));
        return;
    }
    constexpr std::uint32_t kTexel = kIrradianceSize / 2; // just off the face centre
    float worst_irradiance = 0.0f;
    for (std::uint32_t face = 0; face < 6; ++face) {
        const glm::vec2 st = ((glm::vec2{kTexel} + 0.5f) / static_cast<float>(kIrradianceSize) * 2.0f) - 1.0f;
        const glm::vec3 n = glm::normalize(cube_direction_reference(face, st));
        const glm::vec3 expected = irradiance_reference(n);
        const glm::vec3 actual{irradiance[(((face * kIrradianceSize) + kTexel) * kIrradianceSize) + kTexel]};
        const glm::vec3 error = glm::abs(actual - expected) / expected;
        log::info("         face {}: irradiance ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", face,
                  actual.r, actual.g, actual.b, expected.r, expected.g, expected.b);
        worst_irradiance = std::isfinite(error.r) && std::isfinite(error.g) && std::isfinite(error.b)
                               ? std::max({worst_irradiance, error.r, error.g, error.b})
                               : std::numeric_limits<float>::infinity();
    }
    c.check(worst_irradiance < kIrradianceTolerance,
            std::format("irradiance of the procedural environment matches the CPU integration ({:.2e})",
                        worst_irradiance));

    // The roughest specular mip (roughness 1, one texel per face, along the face axis) against specular.comp's
    // estimator evaluated on the analytic environment; the sharp environment along the axis must differ clearly,
    // or this check couldn't tell a convolution from a copy.
    const Image& specular = procedural->specular();
    const std::vector<glm::vec4> roughest = read_image_mip(gpu, c, specular, specular.mip_levels() - 1);
    if (roughest.size() != 6) {
        c.check(false, std::format("roughest specular mip read back with {} texels, expected 6", roughest.size()));
        return;
    }
    float worst_specular = 0.0f;
    float sharpest_difference = 0.0f;
    for (std::uint32_t face = 0; face < 6; ++face) {
        const glm::vec3 n = glm::normalize(cube_direction_reference(face, glm::vec2{0.0f}));
        const glm::vec3 expected = specular_reference(n, 1.0f);
        const glm::vec3 actual{roughest[face]};
        const glm::vec3 error = glm::abs(actual - expected) / expected;
        const glm::vec3 sharp = environment_reference(n);
        log::info("         face {}: rough specular ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f}), "
                  "sharp ({:.4f}, {:.4f}, {:.4f})",
                  face, actual.r, actual.g, actual.b, expected.r, expected.g, expected.b, sharp.r, sharp.g, sharp.b);
        worst_specular = std::isfinite(error.r) && std::isfinite(error.g) && std::isfinite(error.b)
                             ? std::max({worst_specular, error.r, error.g, error.b})
                             : std::numeric_limits<float>::infinity();
        const glm::vec3 difference = glm::abs(sharp - expected) / expected;
        sharpest_difference = std::max({sharpest_difference, difference.r, difference.g, difference.b});
    }
    c.check(sharpest_difference > 10.0f * kSpecularTolerance,
            "the roughest specular reference differs clearly from the sharp environment");
    c.check(worst_specular < kSpecularTolerance,
            std::format("roughest specular mip matches specular.comp's estimator on the CPU ({:.2e})", worst_specular));
}

} // namespace

void environment_tests(const GpuContext& gpu, Checker& c)
{
    test_environment(gpu, c);
    test_ibl(gpu, c);
}

} // namespace kiln::render_tests

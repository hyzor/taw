#pragma once

// The scene's lighting environment (HANDBOOK A-038, A-039): a procedural environment (kiln/shaders/environment.glsl:
// sky gradient plus soft "workshop" panels, no sun) rendered once into a cube map with a full mip chain, and the
// image-based lighting maps derived from it: diffuse irradiance, GGX-prefiltered specular (one roughness per mip)
// and the split-sum BRDF LUT. One sampler reads them all. Generated on the GPU at creation in one one-shot
// submission: env.comp fills mip 0, blits build the mips, then irradiance.comp, specular.comp and brdf_lut.comp.

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/vec3.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace kiln {

class GpuContext;

// Sizes are texels per side of mip 0: powers of two, cubes up to maxImageDimensionCube, the LUT up to
// maxImageDimension2D.
struct EnvironmentDesc {
    std::uint32_t size = 256;            // environment cube
    std::uint32_t irradiance_size = 32;  // irradiance cube (smooth: low resolution suffices)
    std::uint32_t specular_size = 128;   // prefiltered specular cube
    std::uint32_t specular_mips = 6;     // roughness steps 0, 1 / (mips - 1), ..., 1; 2 up to the full chain
    std::uint32_t brdf_lut_size = 128;   // BRDF LUT (square)
    // Tests: a constant radiance instead of the procedural environment (the white furnace).
    std::optional<glm::vec3> uniform_radiance;
};

struct EnvironmentStats {
    double environment_gpu_ms = 0.0; // environment compute + mip blits, from timestamps (0 without them)
    double ibl_gpu_ms = 0.0;         // irradiance, specular and BRDF LUT generation
    std::chrono::nanoseconds cpu{};  // whole creation: images, pipelines, recording, submission and wait
};

class Environment {
public:
    static constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

    // Creates and generates the maps; logs the timings. When it returns, every map is in SHADER_READ_ONLY_OPTIMAL
    // layout (all mips and faces) and visible to later work on the graphics queue.
    [[nodiscard]] static std::expected<Environment, std::string> create(const GpuContext& gpu,
                                                                       const PipelineCache& cache,
                                                                       const EnvironmentDesc& desc);

    // RGBA16F cube, full mip chain (mip n is the 2×2 box average of mip n - 1); usage SAMPLED | STORAGE |
    // TRANSFER_SRC | TRANSFER_DST.
    [[nodiscard]] const Image& cube() const noexcept { return cube_; }
    // RGBA16F cubes; usage SAMPLED | STORAGE | TRANSFER_SRC | TRANSFER_DST. Irradiance holds E / pi (one mip): a Lambert surface
    // reflects albedo times it. Specular mip m holds the environment convolved with GGX of perceptual roughness
    // m / (mips - 1), weighted by n·l, assuming n = v = r.
    [[nodiscard]] const Image& irradiance() const noexcept { return irradiance_; }
    [[nodiscard]] const Image& specular() const noexcept { return specular_; }
    // RGBA16F 2D, (A, B, 0, 1): the specular BRDF's hemispherical integral is f0 * A + B, at x = n·v and
    // y = perceptual roughness (texel centres); usage SAMPLED | STORAGE | TRANSFER_SRC | TRANSFER_DST.
    [[nodiscard]] const Image& brdf_lut() const noexcept { return brdf_lut_; }
    // Trilinear, clamp to edge (cube sampling is seamless in Vulkan); for all four maps.
    [[nodiscard]] VkSampler sampler() const noexcept { return sampler_.handle(); }
    [[nodiscard]] const EnvironmentStats& stats() const noexcept { return stats_; }

private:
    Image cube_;
    Image irradiance_;
    Image specular_;
    Image brdf_lut_;
    Sampler sampler_;
    EnvironmentStats stats_;
};

} // namespace kiln

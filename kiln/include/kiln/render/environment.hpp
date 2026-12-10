#pragma once

// The scene's lighting environment (HANDBOOK A-038): a procedural environment (kiln/shaders/environment.glsl: sky
// gradient plus soft "workshop" panels, no sun) rendered once into a cube map with a full mip chain, plus the
// sampler to read it. Generated on the GPU at creation in one one-shot submission: a compute shader (env.comp)
// fills mip 0, then blits build the mips. Step 5.3 adds the image-based lighting maps derived from it.

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <string>

namespace kiln {

class GpuContext;

struct EnvironmentDesc {
    std::uint32_t size = 256; // texels per cube face side, mip 0; a power of two up to maxImageDimensionCube
};

struct EnvironmentStats {
    double gpu_ms = 0.0;               // compute + mip blits, from timestamps (0 without timestamp support)
    std::chrono::nanoseconds cpu{};    // whole creation: images, pipeline, recording, submission and wait
};

class Environment {
public:
    static constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

    // Creates and generates the maps; logs the timings. When it returns, the cube is in SHADER_READ_ONLY_OPTIMAL
    // layout (all mips and faces) and visible to later work on the graphics queue.
    [[nodiscard]] static std::expected<Environment, std::string> create(const GpuContext& gpu,
                                                                       const PipelineCache& cache,
                                                                       const EnvironmentDesc& desc);

    // RGBA16F cube, full mip chain (mip n is the 2×2 box average of mip n - 1); usage SAMPLED | STORAGE |
    // TRANSFER_SRC | TRANSFER_DST.
    [[nodiscard]] const Image& cube() const noexcept { return cube_; }
    // Trilinear, clamp to edge (cube sampling is seamless in Vulkan).
    [[nodiscard]] VkSampler sampler() const noexcept { return sampler_.handle(); }
    [[nodiscard]] const EnvironmentStats& stats() const noexcept { return stats_; }

private:
    Image cube_;
    Sampler sampler_;
    EnvironmentStats stats_;
};

} // namespace kiln

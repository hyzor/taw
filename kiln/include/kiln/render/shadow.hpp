#pragma once

// The sun's shadow map (HANDBOOK A-040): one orthographic view of the shadow bounds (camera.hpp: ShadowBounds,
// sun_shadow_matrix()), D32 with reverse-Z, drawn each frame from the scene's draw list with a depth-only pipeline
// (mesh_draw.hpp) and read by lit.frag through a comparison sampler with PCF. Shared by the renderer and the self
// tests, so tests exercise the production recording path.

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace kiln {

class GpuContext;
class MeshPool;

struct ShadowMapDesc {
    std::uint32_t size = 2048; // texels per side
};

class ShadowMap {
public:
    static constexpr VkFormat kFormat = VK_FORMAT_D32_SFLOAT;

    // Creates the map cleared to 0 (nothing casts a shadow) in SHADER_READ_ONLY_OPTIMAL layout, its sampler and the
    // depth-only pipeline.
    [[nodiscard]] static std::expected<ShadowMap, std::string> create(const GpuContext& gpu, PipelineCache& cache,
                                                                    const ShadowMapDesc& desc);

    // Usage DEPTH_STENCIL_ATTACHMENT | SAMPLED | TRANSFER_SRC (the self tests read it back).
    [[nodiscard]] const Image& image() const noexcept { return image_; }
    // Comparison sampler (reference >= texel: lit), clamped to a border of depth 0 (outside the map: lit); bilinear
    // (hardware 2×2 PCF) where the format supports linear filtering.
    [[nodiscard]] VkSampler sampler() const noexcept { return sampler_.handle(); }
    [[nodiscard]] const GraphicsPipeline& pipeline() const noexcept { return pipeline_; }

private:
    Image image_;
    Sampler sampler_;
    GraphicsPipeline pipeline_;
};

// Records the shadow pass outside any rendering pass: waits for earlier fragment shader reads of the map (frames
// in flight share it), clears it to 0, draws `draws` from the sun (the frame data's sun_view_projection) and leaves
// it in SHADER_READ_ONLY_OPTIMAL for fragment shaders.
void record_shadow_pass(VkCommandBuffer cmd, const ShadowMap& shadow_map, const MeshPool& pool,
                        VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept;

} // namespace kiln

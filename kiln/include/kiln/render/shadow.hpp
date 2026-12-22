#pragma once

// The sun's shadow map (HANDBOOK A-040): two layers, an orthographic view of the shadow bounds (camera.hpp:
// ShadowBounds, sun_shadow_matrix()) and a sharper one near the action (NearShadow), D32 with reverse-Z, drawn
// together (multiview) each frame from the scene's draw list with a depth-only pipeline
// (mesh_draw.hpp) and read by lit.frag through a comparison sampler with PCF. With it, over the shadow bounds, the sun
// transmittance map (HANDBOOK A-044): RGBA8, white where nothing is drawn, multiplied by the sun transmittance shaders
// of transparent occluders' materials; lighting.glsl reads it for the light passing through sun occluders. Shared by the renderer and the self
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
    std::uint32_t size = 2048;            // texels per side
    std::uint32_t transmittance_size = 0; // sun transmittance map texels per side; 0: half of `size`
};

class ShadowMap {
public:
    static constexpr VkFormat kFormat = VK_FORMAT_D32_SFLOAT;
    static constexpr std::uint32_t kLayers = 2;      // 0: the shadow bounds, 1: the near view
    static constexpr std::uint32_t kViewMask = 0b11; // both, for the pass and its pipeline
    static constexpr VkFormat kTransmittanceFormat = VK_FORMAT_R8G8B8A8_UNORM;

    // Creates the map cleared to 0 (nothing casts a shadow) and the transmittance map cleared to white, both in
    // SHADER_READ_ONLY_OPTIMAL layout, their samplers and the depth-only pipeline.
    [[nodiscard]] static std::expected<ShadowMap, std::string> create(const GpuContext& gpu, PipelineCache& cache,
                                                                    const ShadowMapDesc& desc);

    // Two layers (kLayers). Usage DEPTH_STENCIL_ATTACHMENT | SAMPLED | TRANSFER_SRC (the self tests read it back).
    [[nodiscard]] const Image& image() const noexcept { return image_; }
    // Comparison sampler (reference >= texel: lit), clamped to a border of depth 0 (outside the map: lit); bilinear
    // (hardware 2×2 PCF) where the format supports linear filtering.
    [[nodiscard]] VkSampler sampler() const noexcept { return sampler_.handle(); }
    [[nodiscard]] const GraphicsPipeline& pipeline() const noexcept { return pipeline_; }
    // Usage COLOR_ATTACHMENT | SAMPLED | TRANSFER_SRC.
    [[nodiscard]] const Image& transmittance() const noexcept { return transmittance_; }
    // Bilinear, clamped to a white border (outside the map: nothing in the way).
    [[nodiscard]] VkSampler transmittance_sampler() const noexcept { return transmittance_sampler_.handle(); }

private:
    Image image_;
    Sampler sampler_;
    Image transmittance_;
    Sampler transmittance_sampler_;
    GraphicsPipeline pipeline_;
};

// Records the shadow pass outside any rendering pass: waits for earlier fragment shader reads of the maps (frames
// in flight share them), clears the shadow map to 0 and draws `draws` from the sun (the frame data's
// sun_view_projection and, in layer 1, sun_near_view_projection), then clears the transmittance map to white and
// draws into it the draws that don't cast a shadow and whose material (in `materials`) has a sun transmittance shader, and leaves both in
// SHADER_READ_ONLY_OPTIMAL for fragment shaders.
void record_shadow_pass(VkCommandBuffer cmd, const ShadowMap& shadow_map, const LitPipelines& materials,
                        const MeshPool& pool, VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept;

} // namespace kiln

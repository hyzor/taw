#pragma once

// Screen-space ambient occlusion (PLAN 12.2): the share of the sky each visible surface point sees past what surrounds
// it, computed before the scene is lit so that lighting.glsl can dim the ambient light alone, never the sun. Three
// passes: the opaque and reflective draws' depth; visibility at half resolution from that depth (GTAO,
// ambient_occlusion.frag); and its average at full resolution (ambient_occlusion_upsample.frag).
//
// The depth is drawn for this alone and cleared again by the scene: the scene copy that reflections march through must
// not hold the reflective pieces themselves. Transparent draws are left out: glass balls have ball_ambient().
// Nothing is kept from frame to frame, so no shade trails a moving piece. Shared by the renderer
// (Renderer::draw_ambient_occlusion()) and the self tests.

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/vulkan.hpp"

#include <expected>
#include <span>
#include <string>

namespace kiln {

class GpuContext;
class MeshPool;

// Depth usage the pass needs besides being an attachment.
inline constexpr VkImageUsageFlags kAmbientOcclusionDepthUsage = VK_IMAGE_USAGE_SAMPLED_BIT;
// How far away a surface still dims a point, in metres.
inline constexpr float kAmbientOcclusionRadius = 1.0f;

// The images, sized to the render targets.
struct AmbientOcclusionImages {
    Image half;       // RG16F, half size rounded up: visibility, view distance
    Image visibility; // R8, full size: what lighting.glsl reads

    [[nodiscard]] static std::expected<AmbientOcclusionImages, std::string> create(const GpuContext& gpu,
                                                                                   VkExtent2D extent);
};

struct AmbientOcclusion {
    DescriptorSetLayout inputs; // set 0, pushed: the depth, the half-resolution visibility (upsample only)
    GraphicsPipeline depth;     // no culling: either handedness works with one pipeline
    GraphicsPipeline occlusion;
    GraphicsPipeline upsample;
    SceneSamplers samplers;

    [[nodiscard]] static std::expected<AmbientOcclusion, std::string> create(const GpuContext& gpu, PipelineCache& cache,
                                                                             VkFormat depth_format);
};

// Records the three passes outside a rendering pass. `depth` ends in DEPTH_ATTACHMENT_OPTIMAL, its contents free to
// discard; `images.visibility` in SHADER_READ_ONLY_OPTIMAL for fragment shaders. `materials` tells which draws are
// transparent. Earlier frames' uses of the images are waited for.
void record_ambient_occlusion(VkCommandBuffer cmd, const AmbientOcclusion& pass, const AmbientOcclusionImages& images,
                              const Image& depth, const LitPipelines& materials, const MeshPool& pool,
                              VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept;

} // namespace kiln

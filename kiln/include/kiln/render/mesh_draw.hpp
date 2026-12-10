#pragma once

// Lit pool-mesh drawing (HANDBOOK A-035, A-036), shared by Renderer::draw_meshes() and the self tests so tests exercise
// the production recording path.
//
// Two pipelines with the same shaders (mesh.vert, lit.frag): `normal` with counter-clockwise front faces, and
// `mirrored` with clockwise ones for models with a negative determinant (a reflection reverses the screen-space
// winding, so the normal pipeline would cull the outside faces). Draws whose model matrix is (nearly) singular, e.g. a
// scale interpolating through zero, are skipped: their normal matrix is undefined and they cover no area anyway.
// Ambient light comes from the environment's image-based lighting maps (environment.hpp) and the sun is shadowed
// through the shadow map (shadow.hpp), all pushed once per call. The shadow map itself is drawn with the depth-only
// shadow pipeline below, from the same draw list.

#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_range.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace kiln {

class Environment;
class GpuContext;
class ShadowMap;

// One lit mesh draw: a pool mesh with a world transform and a material: color (linear albedo, times the vertex
// color), perceptual roughness and metallic, both 0..1 (kiln/shaders/brdf.glsl).
struct MeshDraw {
    glm::mat4 model{1.0f};
    MeshRange mesh;
    glm::vec4 color{1.0f};
    float roughness = 0.5f;
    float metallic = 0.0f;
};

struct LitPipelines {
    DescriptorSetLayout inputs; // set 0: irradiance, specular cube and BRDF LUT (combined image samplers), pushed
    GraphicsPipeline normal;    // counter-clockwise front faces
    GraphicsPipeline mirrored;  // clockwise front faces, for negative-determinant models
};

// Both use reverse-Z depth test and write (GREATER) and cull back faces.
[[nodiscard]] std::expected<LitPipelines, std::string>
create_lit_pipelines(const GpuContext& gpu, PipelineCache& cache, VkFormat color_format, VkFormat depth_format,
                     std::string_view debug_name);

// Records `draws` inside an active rendering pass: binds the pool, pushes the environment's lighting maps and the
// shadow map (all in SHADER_READ_ONLY_OPTIMAL layout) and, per draw, binds the pipeline matching the model's
// handedness, the push constants (model, material, `frame_data`) and an indexed draw.
void record_mesh_draws(VkCommandBuffer cmd, const LitPipelines& pipelines, const MeshPool& pool,
                       const Environment& environment, const ShadowMap& shadow_map, VkDeviceAddress frame_data,
                       std::span<const MeshDraw> draws) noexcept;

// Depth-only pipeline for the sun shadow map (shadow.vert, no fragment shader): reverse-Z depth test and write,
// slope-scaled depth bias, no culling (meshes are closed, and either handedness then works with one pipeline).
[[nodiscard]] std::expected<GraphicsPipeline, std::string> create_shadow_pipeline(const GpuContext& gpu,
                                                                                PipelineCache& cache,
                                                                                VkFormat depth_format,
                                                                                std::string_view debug_name);

// Records `draws` into the shadow map inside an active depth-only rendering pass: binds the pool and the pipeline,
// then per draw the push constants and an indexed draw. Singular models are skipped, as in record_mesh_draws().
void record_shadow_draws(VkCommandBuffer cmd, const GraphicsPipeline& pipeline, const MeshPool& pool,
                         VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept;

} // namespace kiln

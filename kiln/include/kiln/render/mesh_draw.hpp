#pragma once

// Lit pool-mesh drawing (HANDBOOK A-035, A-036), shared by Renderer::draw_meshes() and the self tests so tests exercise
// the production recording path.
//
// Materials (HANDBOOK A-042): each is a fragment shader on the shared vertex shader (mesh.vert), pipeline layout and
// lighting inputs, so game shaders can compute their own surface and light it with lighting.glsl. Material 0 is the
// default lit.frag; add_lit_material() appends others, e.g. Kiln's lit_coated.frag or a game's wood shader, and each
// draw picks one by index. Draws are recorded in list order; the pipeline is rebound only when it changes, so sort
// draws by material where that matters.
//
// Each material has two pipelines with the same shaders: `normal` with counter-clockwise front faces, and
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

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kiln {

class Environment;
class GpuContext;
class ShadowMap;

// Material index of lit.frag in every LitPipelines.
inline constexpr std::uint32_t kDefaultMaterial = 0;
// Upper bound on materials, including the default: materials are a handful of shaders, not per-object data.
inline constexpr std::uint32_t kMaxMaterials = 16;

// One lit mesh draw: a pool mesh with a world transform and a material: the material's shader (index from
// add_lit_material(), kDefaultMaterial for lit.frag), color (linear albedo, times the vertex color), perceptual
// roughness and metallic, both 0..1 (kiln/shaders/brdf.glsl), and four material-specific values the shader reads
// as `pc.params` (lit.frag ignores them).
struct MeshDraw {
    glm::mat4 model{1.0f};
    MeshRange mesh;
    glm::vec4 color{1.0f};
    float roughness = 0.5f;
    float metallic = 0.0f;
    std::uint32_t material = kDefaultMaterial;
    glm::vec4 params{0.0f};
};

// A material's fragment shader, by name (as for ShaderModule::load(), e.g. "wood.frag"). It must declare the inputs
// mesh.vert writes that it uses (location 0 world position, 1 world normal, 2 color, 3 object position), write
// location 0, and use the lit pipeline layout: push constants as in mesh_push.glsl and, if it lights the surface,
// set 0 as declared by lighting.glsl.
struct MaterialDesc {
    std::string_view fragment_shader;
    std::string_view debug_name;
};

struct MaterialPipelines {
    GraphicsPipeline normal;   // counter-clockwise front faces
    GraphicsPipeline mirrored; // clockwise front faces, for negative-determinant models
};

struct LitPipelines {
    DescriptorSetLayout inputs; // set 0: irradiance, specular cube, BRDF LUT and shadow map, pushed
    std::vector<MaterialPipelines> materials; // indexed by MeshDraw::material; [kDefaultMaterial] is lit.frag
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
};

// Creates the set layout and the default material (lit.frag). All material pipelines use reverse-Z depth test and
// write (GREATER) and cull back faces.
[[nodiscard]] std::expected<LitPipelines, std::string>
create_lit_pipelines(const GpuContext& gpu, PipelineCache& cache, VkFormat color_format, VkFormat depth_format,
                     std::string_view debug_name);

// Appends a material to `pipelines` and returns its index for MeshDraw::material. Fails if the shader can't be loaded
// or the pipelines can't be created, or when kMaxMaterials are in use.
[[nodiscard]] std::expected<std::uint32_t, std::string>
add_lit_material(const GpuContext& gpu, PipelineCache& cache, LitPipelines& pipelines, const MaterialDesc& desc);

// Records `draws` inside an active rendering pass: binds the pool, pushes the environment's lighting maps and the
// shadow map (all in SHADER_READ_ONLY_OPTIMAL layout) and, per draw, binds the pipeline of its material matching the
// model's handedness, the push constants (model, material values, `frame_data`) and an indexed draw. Draws with a
// material index that `pipelines` doesn't have are skipped (and assert in debug builds).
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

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
// Material passes (HANDBOOK A-043, A-062): an opaque material writes depth and is drawn before the scene color copy;
// a reflective one (e.g. metal) writes depth too, but is drawn after the copy and can read the copy and the copied
// scene depth (bindings 5 and 6, scene_inputs.glsl) to reflect what surrounds it; a transparent one (e.g. glass) is
// drawn after a second copy, tests depth without writing it, and reads the copy to compose what lies behind it.
// record_mesh_draws() draws one pass per call, skipping the other passes' draws, so the same draw list can be passed
// to each.
//
// Each material has two pipelines with the same shaders: `normal` with counter-clockwise front faces, and
// `mirrored` with clockwise ones for models with a negative determinant (a reflection reverses the screen-space
// winding, so the normal pipeline would cull the outside faces). Draws whose model matrix is (nearly) singular, e.g. a
// scale interpolating through zero, are skipped: their normal matrix is undefined and they cover no area anyway.
// Ambient light comes from the environment's image-based lighting maps (environment.hpp) and the sun is shadowed
// through the shadow map and the sun transmittance map (shadow.hpp), all pushed once per call. The shadow map itself
// is drawn with the depth-only shadow pipeline below, from the same draw list; the transmittance map with materials'
// sun transmittance shaders (HANDBOOK A-044).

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
    bool casts_shadow = true; // drawn into the sun shadow map (glass: false, it shades as a SunOccluder instead)
    // Temporal anti-aliasing motion (PLAN 10.2k slice 3, motion_vectors.hpp): a dynamic draw is one the game moves.
    // It is drawn again into the motion-vector image with `previous_model`, its model as last rendered (an affine
    // transform), so the resolve reprojects its pixels by its own motion; static draws use camera reprojection.
    bool dynamic = false;
    glm::mat4 previous_model{1.0f};
    // Cloth in the wind (ripple.glsl): metres of bend per metre from the model's Y axis, the cloth hanging along +X in
    // the XY plane; 0 is rigid. Moved by FrameData::time.y; set `dynamic` too, for its motion vectors.
    float ripple = 0.0f;
    std::uint32_t renderer_index = 0; // the source MeshRenderer (append_mesh_draws()): identifies the object
};

// MeshDraw::ripple as the shaders take it: a half float in the low 16 bits, the same in every pass so depths agree.
[[nodiscard]] std::uint32_t pack_ripple(float ripple) noexcept;

// Determinant of the model's 3×3 part, or 0 for draws every pass skips (singular or NaN): a collapsed model
// covers no area and has no normal matrix. Its sign picks the normal or the mirrored pipeline.
[[nodiscard]] float mesh_draw_determinant(const glm::mat4& model) noexcept;

enum class MaterialPass : std::uint8_t {
    Opaque,      // depth test and write; drawn before the scene color copy
    Reflective,  // depth test and write; drawn after the copy, may read scene_color and scene_depth
    Transparent, // depth test only; drawn after the second copy, may read scene_color and scene_depth
};

// A material's fragment shader, by name (as for ShaderModule::load(), e.g. "wood.frag"). It must declare the inputs
// mesh.vert writes that it uses (location 0 world position, 1 world normal, 2 color, 3 object position), write
// location 0, and use the lit pipeline layout: push constants as in mesh_push.glsl and, if it lights the surface,
// set 0 as declared by lighting.glsl (reflective and transparent materials also scene_inputs.glsl). No pass blends: a
// transparent material writes the final color, composing the background from scene_color itself.
//
// `sun_transmittance_shader` (optional) draws the material's draws that don't cast a shadow into the sun transmittance
// map, from the sun (sun_mesh.vert, same outputs as mesh.vert), multiplying the map by its output's rgb: the light the
// object's contents let through along the sun ray (lighting.glsl applies it to the light passing through sun
// occluders). No culling and no depth test: the shader should write once per texel, e.g. only on the sun-facing side.
struct MaterialDesc {
    std::string_view fragment_shader;
    std::string_view debug_name;
    MaterialPass pass = MaterialPass::Opaque;
    std::string_view sun_transmittance_shader;
};

struct MaterialPipelines {
    GraphicsPipeline normal;   // counter-clockwise front faces
    GraphicsPipeline mirrored; // clockwise front faces, for negative-determinant models
    MaterialPass pass = MaterialPass::Opaque;
    GraphicsPipeline sun_transmittance; // null handle without a sun transmittance shader
};

// The reflection probe cube conductors sample (binding 7, lighting.glsl; PLAN 10.2g): the most recent capture,
// or the previous one for draws inside a capture. Null handles mean no probe image yet: record_mesh_draws()
// binds the environment specular cube instead, so shaders never see a null descriptor (and the probe-disabled
// frame-data flag keeps them from sampling it as a probe).
struct ProbeInput {
    VkImageView cube = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

// Screen-space ambient occlusion of the view being drawn (binding 8, ambient_occlusion.hpp), read with texelFetch. Null
// handles: none; the BRDF LUT is bound in its place, and FrameData::shadow.z keeps shaders from reading it.
struct AmbientOcclusionInput {
    VkImageView visibility = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

// What reflective and transparent materials read of the scene drawn before them: the color copy and the depth copy
// (both SHADER_READ_ONLY_OPTIMAL; color sampled with `color_sampler`, depth read with texelFetch, so `depth_sampler`
// must not filter). The depth is a copy, not the attachment: reflective draws write the attachment's depth while
// sampling the copy, which sampling the attachment itself would make a feedback loop.
struct SceneInputs {
    VkImageView color = VK_NULL_HANDLE;
    VkSampler color_sampler = VK_NULL_HANDLE;
    VkImageView depth = VK_NULL_HANDLE;
    VkSampler depth_sampler = VK_NULL_HANDLE;
};

struct LitPipelines {
    // Set 0, pushed: irradiance, specular cube, BRDF LUT, shadow map, sun transmittance map, probe cube, ambient occlusion; for the
    // reflective and transparent passes also scene color and scene depth.
    DescriptorSetLayout inputs;
    std::vector<MaterialPipelines> materials; // indexed by MeshDraw::material; [kDefaultMaterial] is lit.frag
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
};

// Creates the set layout and the default material (lit.frag). All material pipelines use the reverse-Z depth test
// (GREATER) and cull back faces; opaque and reflective ones also write depth.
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
// material index that `pipelines` doesn't have are skipped (and assert in debug builds). Only draws whose material
// belongs to `pass` are recorded; the reflective and transparent passes also push `scene` (required for them,
// ignored otherwise). `probe` is pushed for every pass (an opaque conductor reaches the probe too); null handles
// bind the environment specular cube in its place. `mirrored_view` flips the pipeline choice: the reflection
// probe's face views are mirrored (Vulkan cube convention, reflection_probe.hpp), which reverses screen-space
// winding like a mirrored model does.
void record_mesh_draws(VkCommandBuffer cmd, const LitPipelines& pipelines, const MeshPool& pool,
                       const Environment& environment, const ShadowMap& shadow_map, VkDeviceAddress frame_data,
                       std::span<const MeshDraw> draws, MaterialPass pass = MaterialPass::Opaque,
                       const SceneInputs& scene = {}, bool mirrored_view = false,
                       const ProbeInput& probe = {}, const AmbientOcclusionInput& occlusion = {}) noexcept;

// Depth-only pipeline for both layers of the sun shadow map (shadow.vert, multiview, no fragment shader):
// reverse-Z depth test and write,
// slope-scaled depth bias, no culling (meshes are closed, and either handedness then works with one pipeline).
[[nodiscard]] std::expected<GraphicsPipeline, std::string> create_shadow_pipeline(const GpuContext& gpu,
                                                                                PipelineCache& cache,
                                                                                VkFormat depth_format,
                                                                                std::string_view debug_name);

// Depth-only pipeline for the main view (mesh.vert, no fragment shader): reverse-Z depth test and write, no culling.
[[nodiscard]] std::expected<GraphicsPipeline, std::string> create_depth_pipeline(const GpuContext& gpu,
                                                                                PipelineCache& cache,
                                                                                VkFormat depth_format,
                                                                                std::string_view debug_name);

// Records the draws of `draws` that write the scene's depth (opaque and reflective materials) with that pipeline, inside
// an active depth-only rendering pass.
void record_depth_draws(VkCommandBuffer cmd, const GraphicsPipeline& pipeline, const LitPipelines& materials,
                        const MeshPool& pool, VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept;

// Records `draws` into the shadow map inside an active depth-only rendering pass: binds the pool and the pipeline,
// then per draw the push constants and an indexed draw. Draws that don't cast a shadow and singular models are
// skipped.
void record_shadow_draws(VkCommandBuffer cmd, const GraphicsPipeline& pipeline, const MeshPool& pool,
                         VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept;

// Records into the sun transmittance map, inside an active rendering pass, the draws that don't cast a shadow and
// whose material has a sun transmittance shader.
void record_sun_transmittance_draws(VkCommandBuffer cmd, const LitPipelines& pipelines, const MeshPool& pool,
                                    VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept;

} // namespace kiln

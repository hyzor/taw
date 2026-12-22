#include "kiln/render/mesh_draw.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/shadow.hpp"

#include <glm/gtc/packing.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

namespace kiln {
namespace {

// Per-draw push constants of the lit pipelines; mirrors kiln/shaders/mesh_push.glsl (std430).
struct MeshPushConstants {
    glm::mat4 model;
    glm::vec4 color;
    glm::vec4 params;
    float roughness;
    float metallic;
    VkDeviceAddress frame_data;
    std::uint32_t ripple; // pack_ripple()
    std::uint32_t padding = 0;
};
static_assert(sizeof(MeshPushConstants) == 120, "MeshPushConstants must match mesh_push.glsl");
static_assert(sizeof(MeshPushConstants) <= 128, "push constants beyond the guaranteed 128 bytes");
static_assert(offsetof(MeshPushConstants, frame_data) == 104, "std430 offset of mesh_push.glsl's frame reference");

// Bindings of the lit set: 0-4 lighting, 5-6 scene inputs (reflective and transparent passes only), 7 the
// reflection probe cube (every pass: an opaque conductor reaches it too, PLAN 10.2g), 8 the ambient occlusion. Bindings a pass doesn't
// push stay unwritten, which is valid as long as its shaders don't use them.
constexpr std::uint32_t kLitBindings = 9;
constexpr std::uint32_t kSceneColorBinding = 5;
constexpr std::uint32_t kSceneDepthBinding = 6;

// Below this |determinant| the model collapses (at least) one axis: nothing visible, and no normal matrix.
constexpr float kMinDeterminant = 1e-12f;

float draw_determinant(const MeshDraw& draw) noexcept
{
    return mesh_draw_determinant(draw.model);
}

void push_draw_constants(VkCommandBuffer cmd, VkPipelineLayout layout, const MeshDraw& draw,
                         VkDeviceAddress frame_data) noexcept
{
    const MeshPushConstants push{.model = draw.model,
                                 .color = draw.color,
                                 .params = draw.params,
                                 .roughness = draw.roughness,
                                 .metallic = draw.metallic,
                                 .frame_data = frame_data,
                                 .ripple = pack_ripple(draw.ripple)};
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                       &push);
}

// The shadow pass only reads positions: one attribute, so no vertex input goes unconsumed.
constexpr VertexLayout kShadowVertexLayout{.stride = kVertexLayout.stride,
                                           .attributes = std::span{kVertexAttributes}.first(1)};

// Shadow acne vs peter-panning (HANDBOOK A-040): in reverse-Z, negative bias moves the stored depth away from the sun.
constexpr float kShadowBiasConstant = -1.0f;
constexpr float kShadowBiasSlope = -2.0f;

std::expected<MaterialPipelines, std::string> create_material_pipelines(const GpuContext& gpu, PipelineCache& cache,
                                                                       const LitPipelines& lit,
                                                                       const MaterialDesc& desc)
{
    auto vertex = ShaderModule::load(gpu, "mesh.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu, desc.fragment_shader);
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    const VkDescriptorSetLayout set_layout = lit.inputs.handle();
    const bool depth_write = desc.pass != MaterialPass::Transparent;
    // Counter-clockwise front faces match the procgen winding with the projection's Y flip (HANDBOOK A-035).
    const auto create = [&](VkFrontFace front_face, std::string_view name) {
        return GraphicsPipeline::create(gpu, cache,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .vertex_layout = kVertexLayout,
                                         .front_face = front_face,
                                         .depth_format = lit.depth_format,
                                         .depth_write = depth_write,
                                         .color_formats = std::span{&lit.color_format, 1},
                                         .push_constant_size = sizeof(MeshPushConstants),
                                         .set_layouts = std::span{&set_layout, 1},
                                         .debug_name = name});
    };
    GraphicsPipeline sun_transmittance;
    if (!desc.sun_transmittance_shader.empty()) {
        auto sun_vertex = ShaderModule::load(gpu, "sun_mesh.vert");
        if (!sun_vertex) {
            return std::unexpected(std::move(sun_vertex.error()));
        }
        auto sun_fragment = ShaderModule::load(gpu, desc.sun_transmittance_shader);
        if (!sun_fragment) {
            return std::unexpected(std::move(sun_fragment.error()));
        }
        constexpr VkFormat kTransmittanceFormat = ShadowMap::kTransmittanceFormat;
        const std::string sun_name = std::format("{} (sun transmittance)", desc.debug_name);
        auto pipeline = GraphicsPipeline::create(gpu, cache,
                                                 {.vertex = sun_vertex->handle(),
                                                  .fragment = sun_fragment->handle(),
                                                  .vertex_layout = kVertexLayout,
                                                  .cull_mode = VK_CULL_MODE_NONE,
                                                  .color_formats = std::span{&kTransmittanceFormat, 1},
                                                  .blend = BlendMode::Multiply,
                                                  .push_constant_size = sizeof(MeshPushConstants),
                                                  .set_layouts = std::span{&set_layout, 1},
                                                  .debug_name = sun_name});
        if (!pipeline) {
            return std::unexpected(std::move(pipeline.error()));
        }
        sun_transmittance = std::move(*pipeline);
    }
    auto normal = create(VK_FRONT_FACE_COUNTER_CLOCKWISE, desc.debug_name);
    if (!normal) {
        return std::unexpected(std::move(normal.error()));
    }
    const std::string mirrored_name = std::format("{} (mirrored)", desc.debug_name);
    auto mirrored = create(VK_FRONT_FACE_CLOCKWISE, mirrored_name);
    if (!mirrored) {
        return std::unexpected(std::move(mirrored.error()));
    }
    return MaterialPipelines{.normal = std::move(*normal),
                             .mirrored = std::move(*mirrored),
                             .pass = desc.pass,
                             .sun_transmittance = std::move(sun_transmittance)};
}

} // namespace

std::uint32_t pack_ripple(float ripple) noexcept
{
    return glm::packHalf1x16(ripple);
}

float mesh_draw_determinant(const glm::mat4& model) noexcept
{
    const float determinant = glm::determinant(glm::mat3{model});
    return std::abs(determinant) >= kMinDeterminant ? determinant : 0.0f; // also catches NaN
}

std::expected<LitPipelines, std::string> create_lit_pipelines(const GpuContext& gpu, PipelineCache& cache,
                                                               VkFormat color_format, VkFormat depth_format,
                                                               std::string_view debug_name)
{
    VkDescriptorSetLayoutBinding binding{.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         .descriptorCount = 1,
                                         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    // Irradiance, specular, BRDF LUT, shadow map, sun transmittance, scene color, scene depth, probe cube, ambient
    // occlusion
    // (lighting.glsl, scene_inputs.glsl).
    std::array<VkDescriptorSetLayoutBinding, kLitBindings> bindings{};
    for (std::uint32_t i = 0; i < bindings.size(); ++i) {
        binding.binding = i;
        bindings[i] = binding;
    }
    auto inputs = DescriptorSetLayout::create_push(gpu, bindings, debug_name);
    if (!inputs) {
        return std::unexpected(std::move(inputs.error()));
    }
    LitPipelines lit{.inputs = std::move(*inputs), .color_format = color_format, .depth_format = depth_format};
    lit.materials.reserve(kMaxMaterials); // materials are appended at load time; no reallocation after the first few
    auto material = add_lit_material(gpu, cache, lit, {.fragment_shader = "lit.frag", .debug_name = debug_name});
    if (!material) {
        return std::unexpected(std::move(material.error()));
    }
    return lit;
}

std::expected<std::uint32_t, std::string> add_lit_material(const GpuContext& gpu, PipelineCache& cache,
                                                           LitPipelines& pipelines, const MaterialDesc& desc)
{
    if (pipelines.materials.size() >= kMaxMaterials) {
        return std::unexpected(std::format("material '{}': all {} materials in use", desc.debug_name, kMaxMaterials));
    }
    auto material = create_material_pipelines(gpu, cache, pipelines, desc);
    if (!material) {
        return std::unexpected(std::format("material '{}': {}", desc.debug_name, material.error()));
    }
    pipelines.materials.push_back(std::move(*material));
    return static_cast<std::uint32_t>(pipelines.materials.size() - 1);
}

void record_mesh_draws(VkCommandBuffer cmd, const LitPipelines& pipelines, const MeshPool& pool,
                       const Environment& environment, const ShadowMap& shadow_map, VkDeviceAddress frame_data,
                       std::span<const MeshDraw> draws, MaterialPass pass, const SceneInputs& scene,
                       bool mirrored_view, const ProbeInput& probe, const AmbientOcclusionInput& occlusion) noexcept
{
    if (draws.empty() || pipelines.materials.empty()) {
        return;
    }
    pool.bind(cmd);
    // All material pipelines use the same layout (set layout and push-constant range), so the pushed set and the push
    // constants stay valid across pipeline switches.
    const auto map = [&](const Image& image, VkSampler sampler) {
        return VkDescriptorImageInfo{.sampler = sampler,
                                     .imageView = image.view(),
                                     .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    };
    const bool reads_scene = pass != MaterialPass::Opaque;
    KILN_ASSERT(!reads_scene || (scene.color != VK_NULL_HANDLE && scene.depth != VK_NULL_HANDLE),
                "the reflective and transparent passes need the scene inputs");
    if (reads_scene && (scene.color == VK_NULL_HANDLE || scene.depth == VK_NULL_HANDLE)) {
        return;
    }
    const std::array<VkDescriptorImageInfo, kLitBindings> maps{
        map(environment.irradiance(), environment.sampler()),
        map(environment.specular(), environment.sampler()),
        map(environment.brdf_lut(), environment.sampler()),
        map(shadow_map.image(), shadow_map.sampler()),
        map(shadow_map.transmittance(), shadow_map.transmittance_sampler()),
        VkDescriptorImageInfo{.sampler = scene.color_sampler,
                              .imageView = scene.color,
                              .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        VkDescriptorImageInfo{.sampler = scene.depth_sampler,
                              .imageView = scene.depth,
                              .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        // No probe image yet (disabled or never captured): the environment specular cube stands in, so the
        // descriptor is always valid; the frame-data flag decides whether shaders sample it as a probe.
        probe.cube != VK_NULL_HANDLE && probe.sampler != VK_NULL_HANDLE
            ? VkDescriptorImageInfo{.sampler = probe.sampler,
                                    .imageView = probe.cube,
                                    .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
            : map(environment.specular(), environment.sampler()),
        occlusion.visibility != VK_NULL_HANDLE && occlusion.sampler != VK_NULL_HANDLE
            ? VkDescriptorImageInfo{.sampler = occlusion.sampler,
                                    .imageView = occlusion.visibility,
                                    .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
            : map(environment.brdf_lut(), environment.sampler()),
    };
    // The opaque pass pushes everything else, skipping the scene inputs it must not read.
    std::array<VkWriteDescriptorSet, kLitBindings> writes{};
    std::uint32_t binding_count = 0;
    for (std::uint32_t i = 0; i < kLitBindings; ++i) {
        if (!reads_scene && (i == kSceneColorBinding || i == kSceneDepthBinding)) {
            continue;
        }
        writes[binding_count++] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                   .dstBinding = i,
                                   .descriptorCount = 1,
                                   .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                   .pImageInfo = &maps[i]};
    }
    bool pushed = false; // only once a draw of this pass is found: a pass with no draws records nothing
    const GraphicsPipeline* bound = nullptr;
    for (const MeshDraw& draw : draws) {
        const float determinant = draw_determinant(draw);
        if (determinant == 0.0f) {
            continue;
        }
        KILN_ASSERT(draw.material < pipelines.materials.size(), "MeshDraw::material out of range");
        if (draw.material >= pipelines.materials.size()) {
            continue;
        }
        const MaterialPipelines& material = pipelines.materials[draw.material];
        if (material.pass != pass) {
            continue;
        }
        if (!pushed) {
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      pipelines.materials.front().normal.layout(), 0, binding_count, writes.data());
            pushed = true;
        }
        const GraphicsPipeline& pipeline = (determinant > 0.0f) != mirrored_view ? material.normal : material.mirrored;
        if (&pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
            bound = &pipeline;
        }
        push_draw_constants(cmd, pipeline.layout(), draw, frame_data);
        vkCmdDrawIndexed(cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
}

std::expected<GraphicsPipeline, std::string> create_shadow_pipeline(const GpuContext& gpu, PipelineCache& cache,
                                                                     VkFormat depth_format, std::string_view debug_name)
{
    auto vertex = ShaderModule::load(gpu, "shadow.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    return GraphicsPipeline::create(gpu, cache,
                                    {.vertex = vertex->handle(),
                                     .vertex_layout = kShadowVertexLayout,
                                     .cull_mode = VK_CULL_MODE_NONE,
                                     .depth_format = depth_format,
                                     .depth_bias_constant = kShadowBiasConstant,
                                     .depth_bias_slope = kShadowBiasSlope,
                                     .view_mask = ShadowMap::kViewMask,
                                     .push_constant_size = sizeof(MeshPushConstants),
                                     .debug_name = debug_name});
}

std::expected<GraphicsPipeline, std::string> create_depth_pipeline(const GpuContext& gpu, PipelineCache& cache,
                                                                    VkFormat depth_format, std::string_view debug_name)
{
    auto vertex = ShaderModule::load(gpu, "mesh.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    return GraphicsPipeline::create(gpu, cache,
                                    {.vertex = vertex->handle(),
                                     .vertex_layout = kVertexLayout,
                                     .cull_mode = VK_CULL_MODE_NONE,
                                     .depth_format = depth_format,
                                     .push_constant_size = sizeof(MeshPushConstants),
                                     .debug_name = debug_name});
}

void record_depth_draws(VkCommandBuffer cmd, const GraphicsPipeline& pipeline, const LitPipelines& materials,
                        const MeshPool& pool, VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept
{
    if (draws.empty()) {
        return;
    }
    pool.bind(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    for (const MeshDraw& draw : draws) {
        if (draw.material >= materials.materials.size() ||
            materials.materials[draw.material].pass == MaterialPass::Transparent || draw_determinant(draw) == 0.0f) {
            continue;
        }
        push_draw_constants(cmd, pipeline.layout(), draw, frame_data);
        vkCmdDrawIndexed(cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
}

void record_shadow_draws(VkCommandBuffer cmd, const GraphicsPipeline& pipeline, const MeshPool& pool,
                         VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept
{
    if (draws.empty()) {
        return;
    }
    pool.bind(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    for (const MeshDraw& draw : draws) {
        if (!draw.casts_shadow || draw_determinant(draw) == 0.0f) {
            continue;
        }
        push_draw_constants(cmd, pipeline.layout(), draw, frame_data);
        vkCmdDrawIndexed(cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
}

void record_sun_transmittance_draws(VkCommandBuffer cmd, const LitPipelines& pipelines, const MeshPool& pool,
                                    VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept
{
    bool pool_bound = false;
    const GraphicsPipeline* bound = nullptr;
    for (const MeshDraw& draw : draws) {
        if (draw.casts_shadow || draw.material >= pipelines.materials.size() || draw_determinant(draw) == 0.0f) {
            continue;
        }
        const GraphicsPipeline& pipeline = pipelines.materials[draw.material].sun_transmittance;
        if (pipeline.handle() == VK_NULL_HANDLE) {
            continue;
        }
        if (!pool_bound) {
            pool.bind(cmd);
            pool_bound = true;
        }
        if (&pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
            bound = &pipeline;
        }
        push_draw_constants(cmd, pipeline.layout(), draw, frame_data);
        vkCmdDrawIndexed(cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
}

} // namespace kiln

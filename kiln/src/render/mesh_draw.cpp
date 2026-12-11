#include "kiln/render/mesh_draw.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/shadow.hpp"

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
};
static_assert(sizeof(MeshPushConstants) == 112, "MeshPushConstants must match mesh_push.glsl");
static_assert(sizeof(MeshPushConstants) <= 128, "push constants beyond the guaranteed 128 bytes");
static_assert(offsetof(MeshPushConstants, frame_data) == 104, "std430 offset of mesh_push.glsl's frame reference");

// Below this |determinant| the model collapses (at least) one axis: nothing visible, and no normal matrix.
constexpr float kMinDeterminant = 1e-12f;

// Determinant of the model's 3×3 part, or 0 for draws to skip (singular or NaN).
float draw_determinant(const MeshDraw& draw) noexcept
{
    const float determinant = glm::determinant(glm::mat3{draw.model});
    return std::abs(determinant) >= kMinDeterminant ? determinant : 0.0f; // also catches NaN
}

void push_draw_constants(VkCommandBuffer cmd, VkPipelineLayout layout, const MeshDraw& draw,
                         VkDeviceAddress frame_data) noexcept
{
    const MeshPushConstants push{.model = draw.model,
                                 .color = draw.color,
                                 .params = draw.params,
                                 .roughness = draw.roughness,
                                 .metallic = draw.metallic,
                                 .frame_data = frame_data};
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
    // Counter-clockwise front faces match the procgen winding with the projection's Y flip (HANDBOOK A-035).
    const auto create = [&](VkFrontFace front_face, std::string_view name) {
        return GraphicsPipeline::create(gpu, cache,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .vertex_layout = kVertexLayout,
                                         .front_face = front_face,
                                         .depth_format = lit.depth_format,
                                         .color_formats = std::span{&lit.color_format, 1},
                                         .push_constant_size = sizeof(MeshPushConstants),
                                         .set_layouts = std::span{&set_layout, 1},
                                         .debug_name = name});
    };
    auto normal = create(VK_FRONT_FACE_COUNTER_CLOCKWISE, desc.debug_name);
    if (!normal) {
        return std::unexpected(std::move(normal.error()));
    }
    const std::string mirrored_name = std::format("{} (mirrored)", desc.debug_name);
    auto mirrored = create(VK_FRONT_FACE_CLOCKWISE, mirrored_name);
    if (!mirrored) {
        return std::unexpected(std::move(mirrored.error()));
    }
    return MaterialPipelines{.normal = std::move(*normal), .mirrored = std::move(*mirrored)};
}

} // namespace

std::expected<LitPipelines, std::string> create_lit_pipelines(const GpuContext& gpu, PipelineCache& cache,
                                                               VkFormat color_format, VkFormat depth_format,
                                                               std::string_view debug_name)
{
    VkDescriptorSetLayoutBinding binding{.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         .descriptorCount = 1,
                                         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    std::array<VkDescriptorSetLayoutBinding, 4> bindings{}; // irradiance, specular, BRDF LUT, shadow map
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
                       std::span<const MeshDraw> draws) noexcept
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
    const std::array maps{map(environment.irradiance(), environment.sampler()),
                          map(environment.specular(), environment.sampler()),
                          map(environment.brdf_lut(), environment.sampler()),
                          map(shadow_map.image(), shadow_map.sampler())};
    std::array<VkWriteDescriptorSet, maps.size()> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     .pImageInfo = &maps[i]};
    }
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.materials.front().normal.layout(), 0,
                              static_cast<std::uint32_t>(writes.size()), writes.data());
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
        const GraphicsPipeline& pipeline = determinant > 0.0f ? material.normal : material.mirrored;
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
                                     .push_constant_size = sizeof(MeshPushConstants),
                                     .debug_name = debug_name});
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
        if (draw_determinant(draw) == 0.0f) {
            continue;
        }
        push_draw_constants(cmd, pipeline.layout(), draw, frame_data);
        vkCmdDrawIndexed(cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
}

} // namespace kiln

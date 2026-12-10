#include "kiln/render/mesh_draw.hpp"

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
    float roughness;
    float metallic;
    VkDeviceAddress frame_data;
};
static_assert(sizeof(MeshPushConstants) == 96, "MeshPushConstants must match mesh_push.glsl");
static_assert(offsetof(MeshPushConstants, frame_data) == 88, "std430 offset of mesh_push.glsl's frame reference");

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

} // namespace

std::expected<LitPipelines, std::string> create_lit_pipelines(const GpuContext& gpu, PipelineCache& cache,
                                                               VkFormat color_format, VkFormat depth_format,
                                                               std::string_view debug_name)
{
    auto vertex = ShaderModule::load(gpu, "mesh.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu, "lit.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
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
    const VkDescriptorSetLayout set_layout = inputs->handle();
    // Counter-clockwise front faces match the procgen winding with the projection's Y flip (HANDBOOK A-035).
    const auto create = [&](VkFrontFace front_face, std::string_view name) {
        return GraphicsPipeline::create(gpu, cache,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .vertex_layout = kVertexLayout,
                                         .front_face = front_face,
                                         .depth_format = depth_format,
                                         .color_formats = std::span{&color_format, 1},
                                         .push_constant_size = sizeof(MeshPushConstants),
                                         .set_layouts = std::span{&set_layout, 1},
                                         .debug_name = name});
    };
    auto normal = create(VK_FRONT_FACE_COUNTER_CLOCKWISE, debug_name);
    if (!normal) {
        return std::unexpected(std::move(normal.error()));
    }
    const std::string mirrored_name = std::format("{} (mirrored)", debug_name);
    auto mirrored = create(VK_FRONT_FACE_CLOCKWISE, mirrored_name);
    if (!mirrored) {
        return std::unexpected(std::move(mirrored.error()));
    }
    return LitPipelines{.inputs = std::move(*inputs), .normal = std::move(*normal), .mirrored = std::move(*mirrored)};
}

void record_mesh_draws(VkCommandBuffer cmd, const LitPipelines& pipelines, const MeshPool& pool,
                       const Environment& environment, const ShadowMap& shadow_map, VkDeviceAddress frame_data,
                       std::span<const MeshDraw> draws) noexcept
{
    if (draws.empty()) {
        return;
    }
    pool.bind(cmd);
    // Both pipelines use the same set layout, so the pushed set stays bound across pipeline switches.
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
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.normal.layout(), 0,
                              static_cast<std::uint32_t>(writes.size()), writes.data());
    const GraphicsPipeline* bound = nullptr;
    for (const MeshDraw& draw : draws) {
        const float determinant = draw_determinant(draw);
        if (determinant == 0.0f) {
            continue;
        }
        const GraphicsPipeline& pipeline = determinant > 0.0f ? pipelines.normal : pipelines.mirrored;
        if (&pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
            bound = &pipeline;
        }
        // Both pipelines share the push-constant range and shaders, so their layouts are compatible.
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

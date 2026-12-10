#include "kiln/render/mesh_draw.hpp"

#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>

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
    return LitPipelines{.normal = std::move(*normal), .mirrored = std::move(*mirrored)};
}

void record_mesh_draws(VkCommandBuffer cmd, const LitPipelines& pipelines, const MeshPool& pool,
                       VkDeviceAddress frame_data, std::span<const MeshDraw> draws) noexcept
{
    if (draws.empty()) {
        return;
    }
    pool.bind(cmd);
    const GraphicsPipeline* bound = nullptr;
    for (const MeshDraw& draw : draws) {
        const float determinant = glm::determinant(glm::mat3{draw.model});
        if (!(std::abs(determinant) >= kMinDeterminant)) { // also skips NaN
            continue;
        }
        const GraphicsPipeline& pipeline = determinant > 0.0f ? pipelines.normal : pipelines.mirrored;
        if (&pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
            bound = &pipeline;
        }
        // Both pipelines share the push-constant range and shaders, so their layouts are compatible.
        const MeshPushConstants push{.model = draw.model,
                                     .color = draw.color,
                                     .roughness = draw.roughness,
                                     .metallic = draw.metallic,
                                     .frame_data = frame_data};
        vkCmdPushConstants(cmd, pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), &push);
        vkCmdDrawIndexed(cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
}

} // namespace kiln

#include "kiln/render/scene_draws.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cstddef>

namespace kiln {

glm::mat4 model_matrix(const Transform& transform) noexcept
{
    const glm::mat4 rotation = glm::mat4_cast(transform.rotation);
    return glm::scale(glm::translate(glm::mat4{1.0f}, transform.position) * rotation, transform.scale);
}

void append_mesh_draws(const Scene& scene, float alpha, std::pmr::vector<MeshDraw>& draws)
{
    const auto entities = scene.mesh_renderer_entities();
    const auto renderers = scene.mesh_renderers();
    draws.reserve(draws.size() + renderers.size());
    for (std::size_t i = 0; i < renderers.size(); ++i) {
        draws.push_back(MeshDraw{.model = model_matrix(scene.interpolated(entities[i], alpha)),
                                 .mesh = renderers[i].mesh,
                                 .color = renderers[i].color});
    }
}

} // namespace kiln

#include "kiln/render/scene_draws.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace kiln {

glm::mat4 model_matrix(const Transform& transform) noexcept
{
    const glm::mat4 rotation = glm::mat4_cast(transform.rotation);
    return glm::scale(glm::translate(glm::mat4{1.0f}, transform.position) * rotation, transform.scale);
}

void MotionHistory::resize(std::size_t renderers)
{
    previous_.assign(renderers, glm::mat4{1.0f});
    staged_.assign(renderers, glm::mat4{1.0f});
    previous_count_ = 0;
    staged_count_ = 0;
}

void MotionHistory::commit() noexcept
{
    std::swap(previous_, staged_); // the same capacity: no allocation
    previous_count_ = staged_count_;
    staged_count_ = 0;
}

void MotionHistory::stage(std::size_t index, const glm::mat4& model) noexcept
{
    if (index < staged_.size()) {
        staged_[index] = model;
        staged_count_ = std::max(staged_count_, index + 1);
    }
}

void append_mesh_draws(const Scene& scene, float alpha, std::pmr::vector<MeshDraw>& draws, MotionHistory* history)
{
    const auto entities = scene.mesh_renderer_entities();
    const auto renderers = scene.mesh_renderers();
    // Geometric growth: an exact reserve per call would reallocate on every append, and the arena only reclaims
    // the old storage at the next frame.
    if (const std::size_t needed = draws.size() + renderers.size(); needed > draws.capacity()) {
        draws.reserve(std::max(needed, draws.capacity() * 2));
    }
    for (std::size_t i = 0; i < renderers.size(); ++i) {
        const glm::mat4 model = model_matrix(scene.interpolated(entities[i], alpha));
        glm::mat4 previous = model;
        if (history != nullptr) {
            previous = history->previous(i, model);
            history->stage(i, model);
        }
        if (!renderers[i].visible) {
            continue; // its motion is kept up to date for when it shows again
        }
        draws.push_back(MeshDraw{.model = model,
                                 .mesh = renderers[i].mesh,
                                 .color = renderers[i].color,
                                 .roughness = renderers[i].roughness,
                                 .metallic = renderers[i].metallic,
                                 .material = renderers[i].material,
                                 .params = renderers[i].params,
                                 .casts_shadow = renderers[i].casts_shadow,
                                 .dynamic = renderers[i].dynamic,
                                 .previous_model = previous,
                                 .ripple = renderers[i].ripple,
                                 .renderer_index = static_cast<std::uint32_t>(i)});
    }
}

} // namespace kiln

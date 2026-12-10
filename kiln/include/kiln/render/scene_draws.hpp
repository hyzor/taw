#pragma once

// Builds the frame's mesh draw list from a scene: every entity with a MeshRenderer, at its interpolated transform.

#include "kiln/render/mesh_draw.hpp"
#include "kiln/scene/scene.hpp"

#include <memory_resource>
#include <vector>

namespace kiln {

// Model matrix of a transform: translate * rotate * scale.
[[nodiscard]] glm::mat4 model_matrix(const Transform& transform) noexcept;

// Appends one MeshDraw per mesh renderer in `scene`, interpolated by `alpha` (FrameContext::alpha).
void append_mesh_draws(const Scene& scene, float alpha, std::pmr::vector<MeshDraw>& draws);

} // namespace kiln

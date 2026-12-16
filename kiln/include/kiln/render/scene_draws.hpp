#pragma once

// Builds the frame's mesh draw list from a scene: every entity with a MeshRenderer, at its interpolated transform.
// With a MotionHistory, each draw also gets its model as last rendered (MeshDraw::previous_model), which the TAA
// motion-vector pass needs for dynamic draws (PLAN 10.2k slice 3, motion_vectors.hpp).

#include "kiln/render/mesh_draw.hpp"
#include "kiln/scene/scene.hpp"

#include <glm/mat4x4.hpp>

#include <cstddef>
#include <memory_resource>
#include <vector>

namespace kiln {

// Model matrix of a transform: translate * rotate * scale.
[[nodiscard]] glm::mat4 model_matrix(const Transform& transform) noexcept;

// The model each mesh renderer was drawn with in the last *rendered* frame (interpolated, as drawn), by
// mesh-renderer index. append_mesh_draws() reads it and stages the new models; commit() makes them the previous
// ones and must only be called once the frame was actually submitted, so a frame that never rendered can't become
// "previous". Fixed capacity: resize() at load time, no allocation per frame.
class MotionHistory {
public:
    // Room for `renderers` mesh renderers (Scene::mesh_renderers().size()); also resets. Renderers beyond the
    // capacity get previous_model == model (no motion).
    void resize(std::size_t renderers);
    // The next frame's previous models are its current ones (no motion): call on teleports and camera cuts, with
    // the TAA history reset.
    void reset() noexcept { previous_count_ = 0; }
    // The models staged since the last commit become the previous ones.
    void commit() noexcept;

    // The previous model of renderer `index`, or `model` (no motion) after a reset, before any commit, or beyond
    // the capacity.
    [[nodiscard]] glm::mat4 previous(std::size_t index, const glm::mat4& model) const noexcept
    {
        return index < previous_count_ ? previous_[index] : model;
    }
    // Records `model` as renderer `index`'s model in this frame (ignored beyond the capacity).
    void stage(std::size_t index, const glm::mat4& model) noexcept;

private:
    std::vector<glm::mat4> previous_;
    std::vector<glm::mat4> staged_;
    std::size_t previous_count_ = 0; // indices below it hold a committed model
    std::size_t staged_count_ = 0;
};

// Appends one MeshDraw per mesh renderer in `scene`, interpolated by `alpha` (FrameContext::alpha), with
// renderer_index set. With `history`, previous_model comes from it and this frame's models are staged in it.
void append_mesh_draws(const Scene& scene, float alpha, std::pmr::vector<MeshDraw>& draws,
                       MotionHistory* history = nullptr);

} // namespace kiln

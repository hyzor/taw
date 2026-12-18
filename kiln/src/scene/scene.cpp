#include "kiln/scene/scene.hpp"

#include "kiln/core/assert.hpp"

#include <glm/common.hpp>

#include <algorithm>

namespace kiln {

Scene::Scene(std::size_t capacity)
{
    current_.reserve(capacity);
    previous_.reserve(capacity);
    mesh_slot_.reserve(capacity);
}

Entity Scene::create(Transform transform)
{
    const Entity entity{static_cast<std::uint32_t>(current_.size())};
    current_.push_back(transform);
    previous_.push_back(transform);
    mesh_slot_.push_back(kNoSlot);
    return entity;
}

void Scene::clear() noexcept
{
    current_.clear();
    previous_.clear();
    mesh_slot_.clear();
    mesh_entities_.clear();
    mesh_renderers_.clear();
}

Transform& Scene::transform(Entity entity) noexcept
{
    KILN_ASSERT(entity.index < current_.size(), "invalid entity");
    return current_[entity.index];
}

const Transform& Scene::transform(Entity entity) const noexcept
{
    KILN_ASSERT(entity.index < current_.size(), "invalid entity");
    return current_[entity.index];
}

void Scene::teleport(Entity entity, const Transform& transform) noexcept
{
    KILN_ASSERT(entity.index < current_.size(), "invalid entity");
    current_[entity.index] = transform;
    previous_[entity.index] = transform;
}

void Scene::set_mesh_renderer(Entity entity, const MeshRenderer& renderer)
{
    KILN_ASSERT(entity.index < current_.size(), "invalid entity");
    std::uint32_t& slot = mesh_slot_[entity.index];
    if (slot == kNoSlot) {
        slot = static_cast<std::uint32_t>(mesh_renderers_.size());
        mesh_entities_.push_back(entity);
        mesh_renderers_.push_back(renderer);
    } else {
        mesh_renderers_[slot] = renderer;
    }
}

void Scene::begin_tick() noexcept
{
    std::ranges::copy(current_, previous_.begin());
}

Transform Scene::interpolated(Entity entity, float alpha) const noexcept
{
    KILN_ASSERT(entity.index < current_.size(), "invalid entity");
    const Transform& from = previous_[entity.index];
    const Transform& to = current_[entity.index];
    return Transform{
        .position = glm::mix(from.position, to.position, alpha),
        .rotation = glm::slerp(from.rotation, to.rotation, alpha),
        .scale = glm::mix(from.scale, to.scale, alpha),
    };
}

} // namespace kiln

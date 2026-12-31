#pragma once

// Data-oriented scene storage.
//
// Entities are plain indices. Component data lives in contiguous arrays (structure of arrays), so systems
// iterate linearly over exactly the data they need. Each transform keeps the value from the previous tick
// as well, so rendering can interpolate between ticks (see game_loop.hpp).
//
// Components: transforms (every entity) and mesh renderers (optional, stored densely with their entities so
// rendering iterates only drawable entities). Physics components are added in the step that needs them.

#include "kiln/render/mesh_range.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace kiln {

struct Entity {
    std::uint32_t index = ~0u;

    [[nodiscard]] constexpr bool valid() const noexcept { return index != ~0u; }
    friend constexpr bool operator==(Entity, Entity) = default;
};

struct Transform {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

// Draws a mesh from the renderer's MeshPool with the entity's interpolated transform.
struct MeshRenderer {
    MeshRange mesh;
    glm::vec4 color{1.0f}; // linear RGB albedo, multiplied with the vertex color; alpha unused for now
    float roughness = 0.5f; // perceptual, 0..1
    float metallic = 0.0f;  // 0..1
    std::uint32_t material = 0; // MeshDraw::material: kDefaultMaterial (lit.frag) or from Renderer::add_material()
    glm::vec4 params{0.0f};     // MeshDraw::params: material-specific values
    bool casts_shadow = true;   // MeshDraw::casts_shadow
    bool dynamic = false;       // MeshDraw::dynamic: set on entities the game moves (TAA motion vectors)
    bool visible = true;        // false: not drawn at all, not even its shadow
    float ripple = 0.0f;        // MeshDraw::ripple: cloth in the wind (set `dynamic` too)
};

class Scene {
public:
    explicit Scene(std::size_t capacity = 1024);

    // Creates an entity whose previous and current transform are both `transform`.
    // Taken by value: callers may pass a transform stored in this scene (cloning), which growing
    // the arrays would otherwise invalidate.
    [[nodiscard]] Entity create(Transform transform = {});

    // Forgets every entity (both transform history and mesh renderers), e.g. on a level change. The
    // next create() is index 0 again.
    void clear() noexcept;

    [[nodiscard]] std::size_t size() const noexcept { return current_.size(); }

    // Current (latest tick) transform; mutate this during ticks.
    [[nodiscard]] Transform& transform(Entity entity) noexcept;
    [[nodiscard]] const Transform& transform(Entity entity) const noexcept;

    // Moves an entity without interpolating from its old position (e.g. respawn).
    void teleport(Entity entity, const Transform& transform) noexcept;

    // Call at the start of every tick, before systems modify transforms.
    void begin_tick() noexcept;

    // Transform blended between the previous and current tick (alpha 0 = previous, 1 = current).
    [[nodiscard]] Transform interpolated(Entity entity, float alpha) const noexcept;

    // Gives `entity` a mesh renderer, or replaces its existing one.
    void set_mesh_renderer(Entity entity, const MeshRenderer& renderer);
    // Drawable entities and their mesh renderers, index-aligned.
    [[nodiscard]] std::span<const Entity> mesh_renderer_entities() const noexcept { return mesh_entities_; }
    [[nodiscard]] std::span<const MeshRenderer> mesh_renderers() const noexcept { return mesh_renderers_; }

    [[nodiscard]] std::span<Transform> transforms() noexcept { return current_; }
    [[nodiscard]] std::span<const Transform> transforms() const noexcept { return current_; }

private:
    std::vector<Transform> current_;
    std::vector<Transform> previous_;
    std::vector<std::uint32_t> mesh_slot_; // per entity: index into mesh_renderers_, or kNoSlot
    std::vector<Entity> mesh_entities_;
    std::vector<MeshRenderer> mesh_renderers_;
    static constexpr std::uint32_t kNoSlot = ~0u;
};

} // namespace kiln

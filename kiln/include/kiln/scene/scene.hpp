#pragma once

// Data-oriented scene storage.
//
// Entities are plain indices. Component data lives in contiguous arrays (structure of arrays), so systems
// iterate linearly over exactly the data they need. Each transform keeps the value from the previous tick
// as well, so rendering can interpolate between ticks (see game_loop.hpp).
//
// Only transforms exist so far; render and physics components are added in the steps that need them.

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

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

class Scene {
public:
    explicit Scene(std::size_t capacity = 1024);

    // Creates an entity whose previous and current transform are both `transform`.
    // Taken by value: callers may pass a transform stored in this scene (cloning), which growing
    // the arrays would otherwise invalidate.
    [[nodiscard]] Entity create(Transform transform = {});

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

    [[nodiscard]] std::span<Transform> transforms() noexcept { return current_; }
    [[nodiscard]] std::span<const Transform> transforms() const noexcept { return current_; }

private:
    std::vector<Transform> current_;
    std::vector<Transform> previous_;
};

} // namespace kiln

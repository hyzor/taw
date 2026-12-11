#include "marble.hpp"

#include <glm/geometric.hpp>

namespace taw {

std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world, const glm::vec3& centre)
{
    return world.add_dynamic_sphere({.position = centre,
                                     .radius = kMarbleRadius,
                                     .density = kGlassDensity,
                                     .material = kGlassMaterial,
                                     .angular_damping = kMarbleAngularDamping});
}

glm::vec3 push_torque(const glm::vec2& direction, float mass)
{
    // `direction` is (x, z) in the level; rolling along d turns the ball about up × d.
    const glm::vec3 along{direction.x, 0.0f, direction.y};
    const glm::vec3 axis = glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, along);
    return axis * (kPushAcceleration * mass * kMarbleRadius * 7.0f / 5.0f);
}

} // namespace taw

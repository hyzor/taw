#include "marble.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace taw {

std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world, const glm::vec3& centre)
{
    return world.add_dynamic_sphere({.position = centre,
                                     .radius = kMarbleRadius,
                                     .density = kGlassDensity,
                                     .material = kGlassMaterial});
}

namespace {

// Rolling about the contact point: a solid sphere's moment of inertia there is 7/5 m r² (2/5 about its centre, plus
// m r² by the parallel axis theorem), so a torque τ about its centre changes its rolling speed by τ / (7/5 m r).
constexpr float kRollingInertiaFactor = 7.0f / 5.0f;
// Spinning about the contact normal turns the sphere about its centre: moment of inertia 2/5 m r².
constexpr float kSpinInertiaFactor = 2.0f / 5.0f;
// The surface counts as touched within this gap (contact solving leaves a little slack).
constexpr float kGroundSlack = 0.01f;
// Below this rolling or spinning speed (rad/s) nothing is applied, so the resting marble can fall asleep: a torque would wake it.
constexpr float kMinRollingSpeed = 0.01f;

} // namespace

void apply_rolling_resistance(kiln::physics::World& world, kiln::physics::BodyId marble, float mass, float dt,
                              bool braking)
{
    if (!world.active(marble)) {
        return;
    }
    // The surface below: straight down, far enough to reach it on slopes up to ~60°.
    const glm::vec3 centre = world.position(marble);
    const auto ground = world.cast_ray(centre, {0.0f, -2.0f * kMarbleRadius, 0.0f}, marble);
    if (!ground || ground->normal.y <= 0.0f) {
        return;
    }
    const glm::vec3 normal = ground->normal;
    const float cos_slope = normal.y;
    // The centre's distance from the surface's plane: one radius when touching.
    if ((ground->distance * cos_slope) - kMarbleRadius > kGroundSlack) {
        return;
    }
    // Rolling is rotation about axes in the surface; spinning (like a top) is rotation about its normal.
    const glm::vec3 omega = world.angular_velocity(marble);
    const float spin = glm::dot(omega, normal);
    const glm::vec3 rolling = omega - (spin * normal);
    const float mr = mass * kMarbleRadius;
    glm::vec3 torque{0.0f};
    if (const float speed = glm::length(rolling); speed >= kMinRollingSpeed) {
        const float surface_speed = speed * kMarbleRadius;
        float deceleration = (kRollingResistance * cos_slope) + (kRollingDrag * surface_speed);
        if (braking) {
            // Full on the flat, fading out between kBrakeFullSlope and kBrakeMaxSlope.
            const float slope = std::acos(std::min(cos_slope, 1.0f));
            const float weight =
                std::clamp((kBrakeMaxSlope - slope) / (kBrakeMaxSlope - kBrakeFullSlope), 0.0f, 1.0f);
            deceleration += weight * (kBrakeResistance + (kBrakeDrag * surface_speed));
        }
        const float resistance = deceleration * kRollingInertiaFactor * mr;
        const float stopping = speed * kRollingInertiaFactor * mr * kMarbleRadius / dt;
        torque -= (rolling / speed) * std::min(resistance, stopping);
    }
    // A point contact can't resist spinning, but a real marble's contact patch rubs against the surface: without
    // this, a marble that glanced off a block kept spinning in place forever (user playtest, G-011). About the centre
    // (moment of inertia 2/5 m r²).
    if (std::abs(spin) >= kMinRollingSpeed) {
        const float inertia = kSpinInertiaFactor * mr * kMarbleRadius;
        const float resistance = kSpinDeceleration * cos_slope * inertia;
        const float stopping = std::abs(spin) * inertia / dt;
        torque -= normal * (std::copysign(1.0f, spin) * std::min(resistance, stopping));
    }
    if (torque != glm::vec3{0.0f}) {
        world.add_torque(marble, torque);
    }
}

glm::vec3 push_torque(const glm::vec2& direction, float mass, const glm::vec3& velocity)
{
    // `direction` is (x, z) in the level; rolling along d turns the ball about up × d.
    const glm::vec3 along{direction.x, 0.0f, direction.y};
    const float length = glm::length(along);
    if (length == 0.0f) {
        return glm::vec3{0.0f};
    }
    const float speed_along = glm::dot(velocity, along / length);
    const float fade = std::clamp(1.0f - (speed_along / kPushTopSpeed), 0.0f, 1.0f);
    const glm::vec3 axis = glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, along);
    return axis * (fade * kPushAcceleration * kRollingInertiaFactor * mass * kMarbleRadius);
}

} // namespace taw

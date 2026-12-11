#pragma once

// The marble as a physical body (PLAN Step 8, HANDBOOK G-009): a solid glass sphere rolling on varnished wood, and the
// placeholder push the arrow keys give it until Step 9's controls. Its look is in marble_look.hpp.

#include <kiln/physics/physics.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <expected>
#include <string>

namespace taw {

inline constexpr float kMarbleRadius = 0.5f;
// Soda-lime glass.
inline constexpr float kGlassDensity = 2500.0f;
// Glass on varnished wood: a small bounce when dropped, none to speak of when rolling; enough friction to roll
// without slipping on the ramps (a slope of angle θ needs μ >= 2/7 tan θ).
inline constexpr kiln::physics::BodyMaterial kGlassMaterial{.friction = 0.5f, .restitution = 0.3f};
// Rolling resistance, as angular damping (Jolt has no rolling friction): a rolling marble's speed decays by
// 2/7 of this per second (the rest of its inertia is linear and undamped). Tuned by feel (HANDBOOK G-009).
inline constexpr float kMarbleAngularDamping = 0.2f;
// The placeholder push (until Step 9): how fast the arrow keys accelerate a marble rolling on flat ground.
inline constexpr float kPushAcceleration = 3.0f; // m/s², below friction's limit of μ g ≈ 4.9

// Adds the marble at rest with its centre at `centre`.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world,
                                                                          const glm::vec3& centre);

// The torque that rolls a marble of `mass` along `direction` (horizontal, length 0 to 1) at kPushAcceleration ×
// |direction| without slipping: for a solid sphere, τ = a · m · r · 7/5 about the horizontal axis across it.
[[nodiscard]] glm::vec3 push_torque(const glm::vec2& direction, float mass);

} // namespace taw

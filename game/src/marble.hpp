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
// Rolling resistance: while touching a surface, the marble rolls this much slower each second (on the flat; scaled by
// the normal force on a slope), down to a full stop. Far above real glass on varnished wood (~0.02 m/s²), which would
// roll on and on: a game value, so the marble stops soon after the keys are released (HANDBOOK G-010).
inline constexpr float kRollingDeceleration = 1.5f; // m/s²
// The placeholder push (until Step 9): how fast the arrow keys accelerate the marble on flat ground before rolling
// resistance (net 2.5 m/s²). Below friction's limit of μ g ≈ 4.9 m/s², beyond which it would skid.
inline constexpr float kPushAcceleration = 4.0f; // m/s²

// Adds the marble at rest with its centre at `centre`.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world,
                                                                          const glm::vec3& centre);

// Applies rolling and spinning resistance for one tick of `dt` seconds (call before each step): torques against the
// marble's rolling and its spin about the surface normal while it touches a surface, each at most enough to stop it.
// Jolt has neither (HANDBOOK G-010, G-011). Nothing while it is in the air (its spin keeps), or asleep.
void apply_rolling_resistance(kiln::physics::World& world, kiln::physics::BodyId marble, float mass, float dt);

// The torque that rolls a marble of `mass` along `direction` (horizontal, length 0 to 1) at kPushAcceleration ×
// |direction| without slipping: for a solid sphere, τ = a · m · r · 7/5 about the horizontal axis across it.
[[nodiscard]] glm::vec3 push_torque(const glm::vec2& direction, float mass);

} // namespace taw

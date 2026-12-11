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
// Rolling resistance while touching a surface: the marble's rolling slows by kRollingResistance + kRollingDrag × its
// speed (on the flat; the constant part scales with the normal force on a slope), down to a full stop. The constant
// part is small, so a marble at rest on a ramp soon rolls down (it stays put only below ~2.5°); the speed-proportional
// part (real rolling losses and air drag grow with speed) stops it on the flat soon after the keys are released: from
// 3 m/s in ~3.6 s, after ~3.9 m. Game values, far above real glass on varnished wood (HANDBOOK G-012).
inline constexpr float kRollingResistance = 0.3f; // m/s²
inline constexpr float kRollingDrag = 0.5f;       // 1/s
// The placeholder push (until Step 9): how fast the arrow keys accelerate the marble on flat ground before rolling
// resistance (net 3.7 m/s² from rest, tending to a top speed of (4 - 0.3) / 0.5 = 7.4 m/s). Below friction's limit of
// μ g ≈ 4.9 m/s², beyond which it would skid.
inline constexpr float kPushAcceleration = 4.0f; // m/s²

// Adds the marble at rest with its centre at `centre`.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world,
                                                                          const glm::vec3& centre);

// Applies rolling and spinning resistance for one tick of `dt` seconds (call before each step): torques against the
// marble's rolling and its spin about the surface normal while it touches a surface, each at most enough to stop it.
// Jolt has neither (HANDBOOK G-010 to G-012). Nothing while it is in the air (its spin keeps), or asleep.
void apply_rolling_resistance(kiln::physics::World& world, kiln::physics::BodyId marble, float mass, float dt);

// The torque that rolls a marble of `mass` along `direction` (horizontal, length 0 to 1) at kPushAcceleration ×
// |direction| without slipping: for a solid sphere, τ = a · m · r · 7/5 about the horizontal axis across it.
[[nodiscard]] glm::vec3 push_torque(const glm::vec2& direction, float mass);

} // namespace taw

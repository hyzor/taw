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
// speed (the constant part scales with the normal force on a slope), down to a full stop. Close to real glass on
// varnished wood, so slopes speed it up nearly as much as lossless rolling (5/7 g sin θ); on its own it would coast on
// the flat for a long way (HANDBOOK G-013).
inline constexpr float kRollingResistance = 0.2f; // m/s²
inline constexpr float kRollingDrag = 0.05f;      // 1/s
// The release brake: while no push is given and the marble is on near-flat ground, its rolling slows by this much more,
// so letting go stops it soon on the flat (from 3 m/s in ~1.7 s, after ~2.2 m) while on slopes it rolls freely. Full
// up to kBrakeFullSlope, fading out by kBrakeMaxSlope, so it doesn't switch on with a jolt at the foot of a ramp.
inline constexpr float kBrakeResistance = 1.0f; // m/s²
inline constexpr float kBrakeDrag = 0.4f;       // 1/s
inline constexpr float kBrakeFullSlope = 0.07f; // radians, 4°
inline constexpr float kBrakeMaxSlope = 0.105f; // radians, 6°
// Spinning (about the contact normal, like a top) slows at this angular rate: the contact patch's drilling friction
// (G-011), so a marble that glanced off something doesn't keep spinning in place.
inline constexpr float kSpinDeceleration = 3.0f; // rad/s²
// The placeholder push (until Step 9): how fast the arrow keys accelerate the marble on flat ground from rest, fading
// to nothing at kPushTopSpeed along the push (with rolling resistance it levels off near 6 m/s). Pushing against the
// motion always gets the full push. Below friction's limit of μ g ≈ 4.9 m/s², beyond which it would skid.
inline constexpr float kPushAcceleration = 4.0f; // m/s²
inline constexpr float kPushTopSpeed = 7.0f;     // m/s

// Adds the marble at rest with its centre at `centre`.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world,
                                                                          const glm::vec3& centre);

// Applies rolling and spinning resistance for one tick of `dt` seconds (call before each step): torques against the
// marble's rolling and its spin about the surface normal while it touches a surface, each at most enough to stop it.
// Jolt has neither (HANDBOOK G-010 to G-013). `braking` adds the release brake (when the player gives no push).
// Nothing while it is in the air (its spin keeps), or asleep.
void apply_rolling_resistance(kiln::physics::World& world, kiln::physics::BodyId marble, float mass, float dt,
                              bool braking);

// The torque that rolls a marble of `mass` along `direction` (horizontal, length 0 to 1) at kPushAcceleration ×
// |direction| without slipping (for a solid sphere, τ = a · m · r · 7/5 about the horizontal axis across it), fading
// as the marble's `velocity` along the push nears kPushTopSpeed.
[[nodiscard]] glm::vec3 push_torque(const glm::vec2& direction, float mass, const glm::vec3& velocity);

} // namespace taw

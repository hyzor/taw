#pragma once

// The marble as a physical body (PLAN Steps 8 and 9, HANDBOOK G-009): a solid glass sphere rolling on varnished wood,
// and the push the arrow keys give it. Its look is in marble_look.hpp.

#include <kiln/physics/physics.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <expected>
#include <optional>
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
// so letting go stops it soon on the flat (from 3 m/s in ~1.5 s, after ~2.0 m) while on slopes it rolls freely. Full
// up to kBrakeFullSlope, fading out by kBrakeMaxSlope, so it doesn't switch on with a jolt at the foot of a ramp.
inline constexpr float kBrakeResistance = 1.1f; // m/s²
inline constexpr float kBrakeDrag = 0.45f;      // 1/s
inline constexpr float kBrakeFullSlope = 0.07f; // radians, 4°
inline constexpr float kBrakeMaxSlope = 0.105f; // radians, 6°
// On a moving surface (a mover, Step 10.2b) the release brake grips this much harder. A rolling marble is carried by an
// accelerating platform only through what resists its rolling relative to it (F-033): with the platform accelerating
// at a, it rolls back across it at 5/7 a unless held. Rolling resistance, the brake and this grip together hold it
// still up to a = 7/5 × (0.2 + 1.0 + 2.0) ≈ 4.5 m/s² (a smoothstep shuttle's peak is 6 × travel / time²). A
// starting point for playtests, not a measured value.
inline constexpr float kMoverGrip = 2.0f; // m/s²
// Spinning (about the contact normal, like a top) slows at this angular rate: the contact patch's drilling friction
// (G-011), so a marble that glanced off something doesn't keep spinning in place.
inline constexpr float kSpinDeceleration = 3.0f; // rad/s²
// The push (HANDBOOK G-014): how fast the arrow keys accelerate the marble on flat ground from rest, fading to nothing
// at kPushTopSpeed along the push (with rolling resistance it levels off near 7 m/s). Pushing against the motion always
// gets the full push. Mostly a rolling torque, which needs grip: below friction's limit of μ g ≈ 4.9 m/s², beyond which
// it would skid.
inline constexpr float kPushAcceleration = 4.25f; // m/s²
inline constexpr float kPushTopSpeed = 8.0f;      // m/s
// The assist: this much of the push is a force at the centre, spinning the marble only as much as rolling needs, so it
// uses no grip. On the ground it changes nothing (the total stays kPushAcceleration); in the air it is all the
// steering there is, while the torque part only spins the marble.
inline constexpr float kAssistAcceleration = 0.75f; // m/s²
// Pushing against the motion on the ground brakes this much harder (grip-free, like the assist), so turning and
// stopping are quicker without a higher top speed: from 6 m/s, ~7.0 m/s² instead of ~4.8. Faded in over the first
// kReverseMinSpeed, so a marble at rest gets the plain push whichever way it is pushed.
inline constexpr float kReverseAcceleration = 2.25f; // m/s²
inline constexpr float kReverseMinSpeed = 0.5f;      // m/s

// The numbers above that the debug panel (F1, PLAN 10.3b) tunes while playing, as values: the defaults are the
// constants, and nothing saves a change (a value worth keeping goes into its constant by hand).
struct MarbleTuning {
    float rolling_resistance = kRollingResistance;
    float rolling_drag = kRollingDrag;
    float brake_resistance = kBrakeResistance;
    float brake_drag = kBrakeDrag;
    float push_acceleration = kPushAcceleration;
    float push_top_speed = kPushTopSpeed;
    float assist_acceleration = kAssistAcceleration;
    float reverse_acceleration = kReverseAcceleration;
    float cornering = 0.0f; // m/s²: how hard a push on the ground also stops motion across it (none: real rolling)

    // A run with any value off its shipped default doesn't count (G-108): TawGame compares against MarbleTuning{}.
    [[nodiscard]] bool operator==(const MarbleTuning&) const = default;
};

// Easier than real, for generated courses (user, 2026-12-24: exact realism kills the fun; a trial, PLAN Step 15): a
// stronger push, drift across the push dies out so the marble goes where it is steered, and steering in the air.
// It rolls on more freely than the real one (firmer brakes felt sticky in the second playtest): let go at 3 m/s, it
// stops after ~2.4 m. Gravity and the top speed stay. The torque's share of the push stays within friction's grip.
inline constexpr MarbleTuning kEasyHandling{.rolling_resistance = 0.15f,
                                            .rolling_drag = 0.04f,
                                            .brake_resistance = 1.0f,
                                            .brake_drag = 0.35f,
                                            .push_acceleration = 6.0f,
                                            .assist_acceleration = 2.5f,
                                            .reverse_acceleration = 4.0f,
                                            .cornering = 2.5f};

// Adds the marble at rest with its centre at `centre`.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world,
                                                                          const glm::vec3& centre);

// Applies rolling and spinning resistance for one tick of `dt` seconds (call before each step): torques against the
// marble's rolling and its spin about the surface normal relative to the surface it touches (a mover's rotation
// subtracted), each at most enough to stop it.
// Jolt has neither (HANDBOOK G-010 to G-013). `braking` adds the release brake (when the player gives no push).
// Nothing while it is in the air (its spin keeps), or asleep. The rolling and brake numbers come from `tuning`.
void apply_rolling_resistance(kiln::physics::World& world, kiln::physics::BodyId marble, float mass, float dt,
                              bool braking, const MarbleTuning& tuning = {});

// The surface the marble touches.
struct Ground {
    glm::vec3 normal{0.0f, 1.0f, 0.0f}; // pointing up, unit length
    glm::vec3 point{0.0f};              // the contact point: one radius from the centre against the normal
    glm::vec3 velocity{0.0f};           // the surface's at that point: zero on static track
    glm::vec3 angular_velocity{0.0f};   // the surface's (a spinning mover's), radians per second
    bool moving = false;                // a kinematic body (a mover): the release brake grips harder (kMoverGrip)
};

// The surface the marble touches, or nothing while it is in the air.
[[nodiscard]] std::optional<Ground> ground_contact(const kiln::physics::World& world, kiln::physics::BodyId marble);

// The marble's velocity relative to the surface under it (its world velocity in the air): what push() is given, so the
// top speed and the reverse brake are relative to a mover the marble rides.
[[nodiscard]] glm::vec3 relative_velocity(const kiln::physics::World& world, kiln::physics::BodyId marble,
                                          const std::optional<Ground>& ground);

// The push's direction in the level, (x, z), from arrow-key input (x right, y forward, each -1 to 1) seen by a camera
// with heading `yaw` (kiln::yaw_pitch_orientation's convention). Diagonals are no stronger than straight pushes.
[[nodiscard]] glm::vec2 camera_relative(const glm::vec2& input, float yaw);

struct Push {
    glm::vec3 force{0.0f};  // at the centre
    glm::vec3 torque{0.0f};
};

// The push on a marble of `mass` moving at `velocity`, along `direction` ((x, z), length 0 to 1, from
// camera_relative()): kPushAcceleration × |direction| fading as the speed along it nears kPushTopSpeed (of which
// kAssistAcceleration grip-free), plus the reverse brake while `grounded`. Rolling without slipping, it accelerates the
// marble by exactly that much. The push's numbers come from `tuning` (the constants by default).
[[nodiscard]] Push push(const glm::vec2& direction, float mass, const glm::vec3& velocity, bool grounded,
                        const MarbleTuning& tuning = {});

} // namespace taw

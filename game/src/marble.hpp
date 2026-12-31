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
inline constexpr float kRollingResistance = 0.15f; // m/s²
inline constexpr float kRollingDrag = 0.04f;      // 1/s
// The release brake: while no push is given and the marble is on near-flat ground, its rolling slows by this much more,
// so letting go stops it soon on the flat (from 3 m/s in ~1.8 s, after ~2.4 m) while on slopes it rolls freely. Full
// up to kBrakeFullSlope, fading out by kBrakeMaxSlope, so it doesn't switch on with a jolt at the foot of a ramp.
inline constexpr float kBrakeResistance = 1.0f; // m/s²
inline constexpr float kBrakeDrag = 0.35f;      // 1/s
inline constexpr float kBrakeFullSlope = 0.07f; // radians, 4°
inline constexpr float kBrakeMaxSlope = 0.105f; // radians, 6°
// On a moving surface (a mover, Step 10.2b) the release brake grips this much harder. A rolling marble is carried by an
// accelerating platform only through what resists its rolling relative to it (F-033): with the platform accelerating
// at a, it rolls back across it at 5/7 a unless held. Rolling resistance, the brake and this grip together hold it
// still up to a = 7/5 × (0.15 + 1.0 + 2.1) ≈ 4.5 m/s² (a smoothstep shuttle's peak is 6 × travel / time²). A
// starting point for playtests, not a measured value.
inline constexpr float kMoverGrip = 2.1f; // m/s²
// On a turning disk a rolling marble is hardly taken along: rolling lets the floor slip away under it, all but 2/7. This drags it
// round as well, grip-free, towards the speed of the wood under it, until it is flung off (user, 2026-12-31): by so much of the
// difference per second, and no harder than it can still be steered against.
inline constexpr float kDiskDrag = 0.9f;     // 1/s
inline constexpr float kDiskMostDrag = 1.8f; // m/s²
// Spinning (about the contact normal, like a top) slows at this angular rate: the contact patch's drilling friction
// (G-011), so a marble that glanced off something doesn't keep spinning in place.
inline constexpr float kSpinDeceleration = 3.0f; // rad/s²
// The push (HANDBOOK G-014): how fast the arrow keys accelerate the marble on flat ground from rest, fading to nothing
// at kPushTopSpeed along the push (with rolling resistance it levels off near 7 m/s). Pushing against the motion always
// gets the full push. Mostly a rolling torque, which needs grip: below friction's limit of μ g ≈ 4.9 m/s², beyond which
// it would skid.
inline constexpr float kPushAcceleration = 5.0f; // m/s²
inline constexpr float kPushTopSpeed = 8.0f;      // m/s
// The assist: this much of the push is a force at the centre, spinning the marble only as much as rolling needs, so it
// uses no grip. On the ground it changes nothing (the total stays kPushAcceleration); in the air it is all the
// steering there is, while the torque part only spins the marble.
inline constexpr float kAssistAcceleration = 1.75f; // m/s²
// In the air nothing resists that spin, and landing turns part of it into speed. So there the torque spins the marble no
// faster along the push than it moves, or than this at its surface if it moves slower: enough to brake or turn on landing, but
// hopping gains nothing (it reached twice the top speed; HANDBOOK G-122).
inline constexpr float kAirSpin = 3.0f; // m/s
// Pushing against the motion on the ground brakes this much harder (grip-free, like the assist), so turning and
// stopping are quicker without a higher top speed: from 6 m/s, ~8.4 m/s² instead of ~5.4. Faded in over the first
// kReverseMinSpeed, so a marble at rest gets the plain push whichever way it is pushed.
inline constexpr float kReverseAcceleration = 3.0f; // m/s²
inline constexpr float kReverseMinSpeed = 0.5f;      // m/s
// Cornering: a push on the ground also slows motion across it this much (grip-free), so the marble goes where it is
// steered instead of drifting on. Not real rolling: easy manoeuvres come before realism (user, 2026-12-24; G-113).
inline constexpr float kCornering = 1.5f; // m/s²
// The jump (PLAN 17, HANDBOOK G-120), whenever the marble is on the ground: how high it lifts the marble from flat
// ground, how long a press just before landing still counts, and how long one just after rolling off an edge does.
inline constexpr float kJumpHeight = 0.5f;      // m
inline constexpr float kJumpBuffer = 0.15f;     // s
inline constexpr float kLateJump = 0.08f;       // s
// Moving away from the ground faster than this, the marble jumped or bounced off it: no late jump, or a second press
// right after a jump from a steep ramp would jump again in the air.
inline constexpr float kLateJumpMaxLeaving = 1.0f; // m/s
// A landing bounces the marble back up a little. It can jump all through that rebound, while the ground is no further
// below it than this (a drop of 3 m rebounds about so high).
inline constexpr float kReboundJumpGap = 0.3f; // m
// Coming down faster than this it hits the ground before it jumps, a tick or two later: jumping at once would skip the
// impact, and with it the landing's knock and thump.
inline constexpr float kLandFirstSpeed = 0.5f; // m/s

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
    float cornering = kCornering;
    float jump_height = kJumpHeight; // 0: no jump
    float bumper_kick = 1.0f;        // times each bumper's own
    float disk_drag = 1.0f;          // times kDiskDrag and kDiskMostDrag

    // A run with any value off its level's own doesn't count (G-108): TawGame compares against Level::marble.
    [[nodiscard]] bool operator==(const MarbleTuning&) const = default;
};

// How fast a marble gathers speed at `speed` on the flat, fully pushed (m/s²).
[[nodiscard]] constexpr float push_gain(float speed, const MarbleTuning& tuning = {}) noexcept
{
    return (tuning.push_acceleration * (1.0f - (speed / tuning.push_top_speed))) - tuning.rolling_resistance -
           (tuning.rolling_drag * speed);
}
// Where that levels off (m/s): 7.3 with the constants.
[[nodiscard]] constexpr float flat_top_speed(const MarbleTuning& tuning = {}) noexcept
{
    return (tuning.push_acceleration - tuning.rolling_resistance) /
           ((tuning.push_acceleration / tuning.push_top_speed) + tuning.rolling_drag);
}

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

// The surface the marble touches (within this gap: contact solving leaves a little slack), or is close above.
inline constexpr float kGroundSlack = 0.01f; // m
struct Ground {
    glm::vec3 normal{0.0f, 1.0f, 0.0f}; // pointing up, unit length
    glm::vec3 point{0.0f};              // the contact point: one radius from the centre against the normal
    glm::vec3 velocity{0.0f};           // the surface's at that point: zero on static track
    glm::vec3 angular_velocity{0.0f};   // the surface's (a spinning mover's), radians per second
    bool moving = false;                // a kinematic body (a mover): the release brake grips harder (kMoverGrip)
    float gap = 0.0f;                   // how far the marble is above it: none when touching
};

// What a turning disk under the marble does to it in one tick of `dt` seconds (kDiskDrag, times `strength`; call before each step).
void drag_round(kiln::physics::World& world, kiln::physics::BodyId marble, float dt, float strength = 1.0f);

// The surface the marble touches, or nothing while it is in the air. With a larger `within`, one that far below it counts.
[[nodiscard]] std::optional<Ground> ground_contact(const kiln::physics::World& world, kiln::physics::BodyId marble,
                                                   float within = kGroundSlack);

// The marble's velocity relative to the surface under it (its world velocity in the air): what push() is given, so the
// top speed and the reverse brake are relative to a mover the marble rides.
[[nodiscard]] glm::vec3 relative_velocity(const kiln::physics::World& world, kiln::physics::BodyId marble,
                                          const std::optional<Ground>& ground);

// Throws the marble up, to `height` above where flat `ground` lets it go or, rolling downhill, above the slope under it; what
// it moves at across stays. Off a rising ramp or lift it keeps that upward speed too, but never a rebound's; on a falling
// lift the jump is as strong as on the flat.
void jump(kiln::physics::World& world, kiln::physics::BodyId marble, const Ground& ground, float height);

// When a press of the jump button makes the marble jump (the k... times and speeds above): the rules the game and the test
// driver of generated courses share.
class JumpControl {
public:
    // Once per tick of `dt` seconds, before the step; `pressed`: the button went down this tick. True when it jumps.
    bool update(kiln::physics::World& world, kiln::physics::BodyId marble, bool pressed, float dt, float height);
    // Instead of update() while it can't jump: a press doesn't wait for later.
    void block() noexcept;

    // Whether a press still waits for the ground.
    [[nodiscard]] bool waiting() const noexcept { return wanted_ > 0.0f; }

private:
    float wanted_ = 0.0f;  // seconds a press in the air still waits for the ground
    float late_ = 0.0f;    // seconds the marble may still jump off last_ground_ after leaving it
    Ground last_ground_;   // what it last stood on
    bool jumping_ = false; // it jumped, and hasn't come down yet
    bool landed_ = false;  // it touched the ground since its last jump, and is still close above it
};

// The push's direction in the level, (x, z), from arrow-key input (x right, y forward, each -1 to 1) seen by a camera
// with heading `yaw` (kiln::yaw_pitch_orientation's convention). Diagonals are no stronger than straight pushes.
[[nodiscard]] glm::vec2 camera_relative(const glm::vec2& input, float yaw);

struct Push {
    glm::vec3 force{0.0f};  // at the centre
    glm::vec3 torque{0.0f};
};

// The push on a marble of `mass` moving at `velocity` and turning at `angular_velocity`, along `direction` ((x, z), length 0 to 1, from
// camera_relative()): kPushAcceleration × |direction| fading as the speed along it nears kPushTopSpeed (of which
// kAssistAcceleration grip-free), plus the reverse brake while `grounded`. Rolling without slipping, it accelerates the
// marble by exactly that much. In the air its torque stops at kAirSpin. The push's numbers come from `tuning` (the constants by default).
[[nodiscard]] Push push(const glm::vec2& direction, float mass, const glm::vec3& velocity,
                        const glm::vec3& angular_velocity, bool grounded, const MarbleTuning& tuning = {});

} // namespace taw

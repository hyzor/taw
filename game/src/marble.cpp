#include "marble.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace taw {

std::expected<kiln::physics::BodyId, std::string> add_marble(kiln::physics::World& world, const glm::vec3& centre)
{
    const kiln::physics::Shape ball{.kind = kiln::physics::Shape::Kind::Sphere, .radius = kMarbleRadius};
    return world.add_dynamic_body({.shapes = {&ball, 1},
                                   .position = centre,
                                   .density = kGlassDensity,
                                   .material = kGlassMaterial});
}

namespace {

// Rolling about the contact point: a solid sphere's moment of inertia there is 7/5 m r² (2/5 about its centre, plus
// m r² by the parallel axis theorem), so a torque τ about its centre changes its rolling speed by τ / (7/5 m r).
constexpr float kRollingInertiaFactor = 7.0f / 5.0f;
// Spinning about the contact normal turns the sphere about its centre: moment of inertia 2/5 m r².
constexpr float kSpinInertiaFactor = 2.0f / 5.0f;
// How far down the ground probe reaches, for each metre from the surface's plane: 1 / cos θ plus slack for slopes up to
// 2:1 (√5 = 2.236).
constexpr float kProbeReach = 2.4f;
// Below this rolling or spinning speed (rad/s) nothing is applied, so the resting marble can fall asleep: a torque would wake it.
constexpr float kMinRollingSpeed = 0.01f;

} // namespace

std::optional<Ground> ground_contact(const kiln::physics::World& world, kiln::physics::BodyId marble, float within)
{
    // The surface below: straight down, far enough to reach it on the steepest ramps levels allow (2:1, 63°: the
    // centre is r / cos θ = 1.12 m above the surface); the plane-gap check below rejects surfaces it doesn't touch.
    const glm::vec3 centre = world.position(marble);
    const auto hit = world.cast_ray(centre, {0.0f, -kProbeReach * (kMarbleRadius + within), 0.0f}, marble);
    if (!hit || hit->normal.y <= 0.0f) {
        return std::nullopt;
    }
    // The centre's distance from the surface's plane: one radius when touching.
    const float gap = (hit->distance * hit->normal.y) - kMarbleRadius;
    if (gap > within) {
        return std::nullopt;
    }
    Ground ground{.normal = hit->normal,
                  .point = centre - (hit->normal * kMarbleRadius),
                  .gap = gap > kGroundSlack ? gap : 0.0f};
    if (world.kinematic(hit->body)) {
        ground.velocity = world.point_velocity(hit->body, ground.point);
        ground.angular_velocity = world.angular_velocity(hit->body);
        ground.moving = true;
    }
    return ground;
}

glm::vec3 relative_velocity(const kiln::physics::World& world, kiln::physics::BodyId marble,
                            const std::optional<Ground>& ground)
{
    const glm::vec3 velocity = world.linear_velocity(marble);
    return ground ? velocity - ground->velocity : velocity;
}

void drag_round(kiln::physics::World& world, kiln::physics::BodyId marble, float dt, float strength)
{
    const std::optional<Ground> ground = world.active(marble) ? ground_contact(world, marble) : std::nullopt;
    if (!ground || !ground->moving || std::abs(ground->angular_velocity.y) < 1e-3f) {
        return;
    }
    const glm::vec3 velocity = world.linear_velocity(marble);
    glm::vec3 behind = ground->velocity - velocity;
    behind -= glm::dot(behind, ground->normal) * ground->normal;
    glm::vec3 gained = behind * std::min(kDiskDrag * strength * dt, 1.0f);
    if (const float most = kDiskMostDrag * strength * dt; glm::length(gained) > most) {
        gained *= most / glm::length(gained);
    }
    // With the spin that rolling at that speed takes, or the floor's grip would take most of it back.
    world.set_linear_velocity(marble, velocity + gained);
    world.set_angular_velocity(marble, world.angular_velocity(marble) + (glm::cross(ground->normal, gained) / kMarbleRadius));
}

void apply_rolling_resistance(kiln::physics::World& world, kiln::physics::BodyId marble, float mass, float dt,
                              bool braking, const MarbleTuning& tuning)
{
    if (!world.active(marble)) {
        return;
    }
    const std::optional<Ground> ground = ground_contact(world, marble);
    if (!ground) {
        return;
    }
    const glm::vec3 normal = ground->normal;
    const float cos_slope = normal.y;
    // Rolling is rotation about axes in the surface; spinning (like a top) is rotation about its normal. Both relative
    // to the surface: on a mover that only travels its rotation is zero, and the marble's own rolling is already
    // relative to it (a marble riding still on a shuttle doesn't turn).
    const glm::vec3 omega = world.angular_velocity(marble) - ground->angular_velocity;
    const float spin = glm::dot(omega, normal);
    const glm::vec3 rolling = omega - (spin * normal);
    const float mr = mass * kMarbleRadius;
    glm::vec3 torque{0.0f};
    if (const float speed = glm::length(rolling); speed >= kMinRollingSpeed) {
        const float surface_speed = speed * kMarbleRadius;
        float deceleration = (tuning.rolling_resistance * cos_slope) + (tuning.rolling_drag * surface_speed);
        if (braking) {
            // Full on the flat, fading out between kBrakeFullSlope and kBrakeMaxSlope.
            const float slope = std::acos(std::min(cos_slope, 1.0f));
            const float weight =
                std::clamp((kBrakeMaxSlope - slope) / (kBrakeMaxSlope - kBrakeFullSlope), 0.0f, 1.0f);
            const float grip = ground->moving ? kMoverGrip : 0.0f;
            deceleration += weight * (tuning.brake_resistance + grip + (tuning.brake_drag * surface_speed));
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

void jump(kiln::physics::World& world, kiln::physics::BodyId marble, const Ground& ground, float height)
{
    glm::vec3 velocity = world.linear_velocity(marble);
    velocity -= ground.normal * std::max(glm::dot(velocity - ground.velocity, ground.normal), 0.0f); // the rebound
    const float gravity = -kiln::physics::WorldConfig{}.gravity.y;
    // Rolling downhill it goes on down with the slope: without that the jump would be from standing still, and the ground
    // would fall away under it, metres instead of `height` (user playtest).
    const glm::vec3 moving = velocity - ground.velocity;
    const float downhill = std::min((moving - (ground.normal * glm::dot(moving, ground.normal))).y, 0.0f);
    velocity.y = std::max(velocity.y, std::max(ground.velocity.y, 0.0f) + downhill) +
                 std::sqrt(2.0f * gravity * std::max(height - ground.gap, 0.0f));
    world.set_linear_velocity(marble, velocity);
}

bool JumpControl::update(kiln::physics::World& world, kiln::physics::BodyId marble, bool pressed, float dt, float height)
{
    wanted_ = pressed ? kJumpBuffer : std::max(wanted_ - dt, 0.0f);
    const std::optional<Ground> ground = ground_contact(world, marble);
    const glm::vec3 up = ground ? ground->normal : glm::vec3{0.0f, 1.0f, 0.0f};
    const float leaving = glm::dot(relative_velocity(world, marble, ground), up);
    // Rising off a jump, it can't jump again; once it has come down it can, however hard it bounces.
    jumping_ = jumping_ && leaving >= (ground ? kLateJumpMaxLeaving : 0.0f);
    std::optional<Ground> from = ground;
    if (ground) {
        last_ground_ = *ground;
        late_ = jumping_ ? 0.0f : kLateJump;
        landed_ = !jumping_;
    } else {
        late_ = std::max(late_ - dt, 0.0f);
        if (landed_) { // on its rebound
            from = ground_contact(world, marble, kReboundJumpGap);
            landed_ = from.has_value();
        }
        if (!from && late_ > 0.0f) {
            from = last_ground_;
        }
    }
    const bool landing = ground && leaving < -kLandFirstSpeed; // the impact comes in this tick's step or the next
    if (wanted_ <= 0.0f || !from || landing || jumping_) {
        return false;
    }
    jump(world, marble, *from, height);
    jumping_ = true;
    landed_ = false;
    wanted_ = 0.0f;
    late_ = 0.0f;
    return true;
}

void JumpControl::block() noexcept
{
    wanted_ = 0.0f;
    late_ = 0.0f;
    landed_ = false;
}

glm::vec2 camera_relative(const glm::vec2& input, float yaw)
{
    // The camera's right and forward, flattened: at yaw 0 they are +X and -Z.
    const glm::vec2 right{std::cos(yaw), -std::sin(yaw)};
    const glm::vec2 forward{-std::sin(yaw), -std::cos(yaw)};
    glm::vec2 direction = (right * input.x) + (forward * input.y);
    if (const float length = glm::length(direction); length > 1.0f) {
        direction /= length;
    }
    return direction;
}

Push push(const glm::vec2& direction, float mass, const glm::vec3& velocity, const glm::vec3& angular_velocity,
          bool grounded, const MarbleTuning& tuning)
{
    const float strength = glm::length(direction);
    if (strength == 0.0f) {
        return {};
    }
    const glm::vec3 along = glm::vec3{direction.x, 0.0f, direction.y} / strength;
    const glm::vec3 axis = glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, along); // rolling along the push turns the ball about it
    const float speed_along = glm::dot(velocity, along);
    // A tuned top speed or push of 0 (the debug panel's sliders stop above it) mustn't divide by zero.
    const float fade = std::clamp(1.0f - (speed_along / std::max(tuning.push_top_speed, 1e-3f)), 0.0f, 1.0f);
    const float acceleration = fade * tuning.push_acceleration * strength;
    // The assist's share of the push is grip-free, the rest a rolling torque; the reverse brake is grip-free too.
    const float share = tuning.push_acceleration > 0.0f
                            ? std::min(tuning.assist_acceleration / tuning.push_acceleration, 1.0f)
                            : 0.0f;
    const float assist = acceleration * share;
    float rolled = acceleration - assist;
    float free = assist;
    glm::vec3 straighten{0.0f}; // grip-free too, against the motion across the push
    if (grounded) {
        const glm::vec3 horizontal{velocity.x, 0.0f, velocity.z};
        if (const float speed = glm::length(horizontal); speed > 0.0f) {
            const float against = std::max(-glm::dot(along, horizontal / speed), 0.0f);
            free += tuning.reverse_acceleration * strength * against * std::min(speed / kReverseMinSpeed, 1.0f);
        }
        const glm::vec3 across = horizontal - (along * glm::dot(horizontal, along));
        if (const float drift = glm::length(across); drift > 0.0f) {
            // Fading out with the last of the drift, so it never pushes past zero and back.
            straighten = across * (-tuning.cornering * strength * std::min(drift / kReverseMinSpeed, 1.0f) / drift);
        }
    } else if (glm::dot(angular_velocity, axis) * kMarbleRadius >= std::max(speed_along, kAirSpin)) {
        rolled = 0.0f;
    }
    // A torque τ about the centre rolls the marble at τ / (7/5 m r) using grip; a force F at the centre moves it at
    // F / m, with 2/5 m r a of torque spinning it to match, using none.
    const float mr = mass * kMarbleRadius;
    return {.force = (along * free + straighten) * mass,
            .torque = (axis * (mr * ((kRollingInertiaFactor * rolled) + (kSpinInertiaFactor * free)))) +
                      (glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, straighten) * (mr * kSpinInertiaFactor))};
}

} // namespace taw

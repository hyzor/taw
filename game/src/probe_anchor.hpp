#pragma once

// Where the dynamic reflection probe captures from (PLAN 10.2g slice 3), and when. The anchor is offset from
// the marble -- never at its centre, which is inside the marble mesh and would cull it from its own probe --
// 1.6 m horizontally towards the camera (against the level's fixed camera forward, so the direction is stable
// per level) and 0.8 m up: ~1.8 m from the marble centre, so the 1 m marble subtends roughly 32 degrees in
// the capture while the anchor stays near the pegs the marble is beside. It chases that target through a
// critically damped spring (the follow camera's style, HANDBOOK A-050, solved exactly per tick) so
// reflections don't swim as the marble rolls; on respawn/teleport it snaps, like the follow camera. Updated
// once per simulation tick and interpolated between ticks for rendering, like the follow camera. The spring
// is stiffer than the camera's (16/8 against 10/4): the anchor's lag is 2 v / stiffness, and at the marble's
// ~7 m/s top speed the camera's 10 would leave it ~1.4 m behind its target, shrinking or stretching the
// anchor-to-marble distance by most of the 1.6 m offset depending on the roll direction. Stiffness is an
// open tuning question (PLAN 10.2g): judge swimming against lag in motion, from the playtest.

#include <kiln/render/camera.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace taw {

inline constexpr float kProbeAnchorBack = 1.6f; // metres horizontally towards the camera from the marble centre
inline constexpr float kProbeAnchorUp = 0.8f;   // metres above the marble centre
inline constexpr float kProbeAnchorHorizontalStiffness = 16.0f; // 1/s; lag at 7 m/s is 0.875 m
inline constexpr float kProbeAnchorVerticalStiffness = 8.0f;    // 1/s

// The anchor's target for a marble at `marble_centre` in a level whose camera heading is `camera_yaw`
// (FollowSettings::yaw's convention: 0 looks along -Z, so towards the camera is +Z rotated by the yaw).
[[nodiscard]] inline glm::vec3 probe_anchor_target(glm::vec3 marble_centre, float camera_yaw) noexcept
{
    const glm::vec3 towards_camera{std::sin(camera_yaw), 0.0f, std::cos(camera_yaw)};
    return marble_centre + (towards_camera * kProbeAnchorBack) + glm::vec3{0.0f, kProbeAnchorUp, 0.0f};
}

// Whether a capture is due this frame: forced (level load, respawn/teleport, marble look change), or the
// cadence interval has elapsed. `frames_since_capture` counts rendered frames since the last capture
// including this one, so an interval of 1 captures every frame (the default, ReflectionProbeDesc). An
// interval of 0 is treated as 1: the cadence throttles captures, it does not disable the probe.
[[nodiscard]] inline bool probe_capture_due(std::uint32_t frames_since_capture, std::uint32_t interval_frames,
                                            bool forced) noexcept
{
    return forced || frames_since_capture >= std::max(interval_frames, 1u);
}

// Whether a capture's marble image is stale for a marble now at `marble_centre`: its displacement from the
// centre recorded at capture, plus that capture's travel, past the trust limit (PLAN 10.2g). The game sets
// the stale flag from this on frames it does not capture; on a capture frame the recorded centre is the
// marble's current centre and the travel is 0 (all six faces record in one submission), so it is fresh.
[[nodiscard]] inline bool probe_marble_stale(glm::vec3 marble_centre, glm::vec3 recorded_centre,
                                             float capture_travel) noexcept
{
    return glm::length(marble_centre - recorded_centre) + capture_travel > kiln::kProbeStaleLimit;
}

// The frame-data probe fields describing the last completed capture -- the cube the main view actually
// samples on a frame that does not capture, and the state to restore when a capture attempt fails (the
// frame data was already written describing the capture that did not happen; without the restore the main
// view would sample the previous cube, or the environment stand-in, under the failed capture's anchor and
// marble metadata). The stale flag is recomputed from where the marble is now. With no completed capture
// the probe is disabled (flags 0, no recorded marble) and conductors take the proxy path.
struct ProbeFrameMetadata {
    glm::vec4 position{0.0f};         // xyz: capture anchor; w: flags
    glm::vec4 marble{0.0f};           // xyz: recorded marble centre; w: radius
    glm::vec4 box_half_extents{0.0f}; // xyz: parallax-box half extents; w: capture travel
};

[[nodiscard]] inline ProbeFrameMetadata probe_last_capture_metadata(bool captured, glm::vec3 capture_position,
                                                                    glm::vec4 capture_marble, float capture_travel,
                                                                    bool capture_stale, glm::vec3 marble_centre,
                                                                    glm::vec3 box_half_extents) noexcept
{
    if (!captured) {
        return {.box_half_extents = glm::vec4{box_half_extents, 0.0f}};
    }
    const bool stale = capture_stale || probe_marble_stale(marble_centre, glm::vec3{capture_marble}, capture_travel);
    return {.position = glm::vec4{capture_position, kiln::kProbeFlagEnabled + (stale ? kiln::kProbeFlagStale : 0.0f)},
            .marble = capture_marble,
            .box_half_extents = glm::vec4{box_half_extents, capture_travel}};
}

class ProbeAnchor {
public:
    // Jumps to the target for `marble_centre` at rest, without interpolating from the old anchor (level
    // load, respawn/teleport). Also records the heading the target is computed against.
    void place(glm::vec3 marble_centre, float camera_yaw) noexcept
    {
        camera_yaw_ = camera_yaw;
        anchor_ = previous_anchor_ = probe_anchor_target(marble_centre, camera_yaw_);
        velocity_ = glm::vec3{0.0f};
    }

    // Advances the spring one tick of `dt` seconds towards the target for `marble_centre`.
    void update(glm::vec3 marble_centre, float dt) noexcept
    {
        previous_anchor_ = anchor_;
        const glm::vec3 target = probe_anchor_target(marble_centre, camera_yaw_);
        spring_step(anchor_.x, velocity_.x, target.x, kProbeAnchorHorizontalStiffness, dt);
        spring_step(anchor_.z, velocity_.z, target.z, kProbeAnchorHorizontalStiffness, dt);
        spring_step(anchor_.y, velocity_.y, target.y, kProbeAnchorVerticalStiffness, dt);
    }

    // The anchor between the previous tick (alpha 0) and the current one (alpha 1), for rendering.
    [[nodiscard]] glm::vec3 interpolated(float alpha) const noexcept
    {
        return glm::mix(previous_anchor_, anchor_, alpha);
    }

    [[nodiscard]] const glm::vec3& anchor() const noexcept { return anchor_; }
    [[nodiscard]] float camera_yaw() const noexcept { return camera_yaw_; }

private:
    // One tick of a critically damped spring pulling `x` towards a fixed `target`, solved exactly (the
    // follow camera's spring_step): the result doesn't depend on how the time is split into ticks.
    static void spring_step(float& x, float& v, float target, float omega, float dt) noexcept
    {
        const float offset = x - target;
        const float decay = std::exp(-omega * dt);
        const float change = (v + (omega * offset)) * dt;
        v = (v - (omega * change)) * decay;
        x = target + ((offset + change) * decay);
    }

    glm::vec3 anchor_{0.0f};
    glm::vec3 previous_anchor_{0.0f};
    glm::vec3 velocity_{0.0f};
    float camera_yaw_ = 0.0f;
};

} // namespace taw

// Self tests: turning the camera, and where the reflection probe sits.

#include "tests/support.hpp"

#include "camera_turn.hpp"
#include "probe_anchor.hpp"

#include <kiln/core/log.hpp>
#include <kiln/render/camera.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <format>
#include <string_view>

namespace taw::tests {
namespace {

// The player's camera turn: right is a smaller yaw, it eases to a stop, and the swing back goes the shorter way round.
void test_camera_turn(Checker& c)
{
    kiln::log::info("Taw self test: turning the camera");
    constexpr float kDt = 1.0f / 240.0f;
    constexpr float kCircle = 2.0f * std::numbers::pi_v<float>;
    CameraTurn turn;
    turn.set_heading(0.5f);
    const auto run = [&](float input, bool recentre, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            turn.update({.turn = input, .recentre = recentre && i == 0}, kDt);
        }
    };
    run(0.0f, false, 240);
    const bool still = turn.yaw() == 0.5f;
    run(1.0f, false, 240);
    const float right = turn.yaw() - 0.5f;
    run(0.0f, false, 240);
    const float rest = turn.yaw();
    run(0.0f, false, 240);
    c.check(still && right < -0.9f * kCameraTurnSpeed && right > -kCameraTurnSpeed && turn.yaw() == rest &&
                rest - 0.5f - right > -0.3f,
            std::format("the camera turns while held ({:.2f} rad in 1 s) and stops soon after", right));

    // 1.6 circles to the left: the nearest heading is two circles on, and nothing jumps on the way.
    turn.set_heading(0.0f);
    while (turn.yaw() < 1.6f * kCircle) {
        turn.update({.turn = -1.0f}, kDt);
    }
    float fastest = 0.0f;
    for (int i = 0; i < 120; ++i) {
        const float before = turn.yaw();
        turn.update({.turn = 0.1f, .recentre = i == 0}, kDt); // the click's own small tilt doesn't stop it
        fastest = std::max(fastest, std::abs(turn.yaw() - before));
    }
    run(0.0f, false, 240);
    c.check(std::abs(turn.yaw() - (2.0f * kCircle)) < 0.01f && fastest < 0.1f,
            std::format("recentring swings the shorter way round, without a jump ({:.3f} rad, {:.3f} a tick at most)",
                        turn.yaw(), fastest));

    turn.set_heading(0.0f);
    run(1.0f, false, 240);
    run(0.0f, true, 12);
    const float swinging = turn.yaw();
    run(1.0f, false, 120);
    c.check(turn.yaw() < swinging, "turning takes over from the swing back");
    turn.reset();
    c.check(turn.yaw() == 0.0f, "a reset looks along the course's heading at once");

    // Tilting: up looks up, no further than its ends, and the swing back levels it again.
    turn.reset();
    const auto tilt = [&](float input, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            turn.update({.tilt = input}, kDt);
        }
        return turn.tilt();
    };
    const float a_little = tilt(1.0f, 60);
    const float highest = tilt(1.0f, 480);
    const float lowest_tilt = tilt(-1.0f, 960);
    run(0.0f, true, 480);
    c.check(a_little > 0.1f && a_little < kCameraTiltUp && highest == kCameraTiltUp && lowest_tilt == kCameraTiltDown &&
                turn.tilt() == 0.0f && turn.yaw() == 0.0f,
            "the camera tilts up and down to its ends, and the swing back levels it");

    // The mouse moves it at once, also during the swing back, which then ends that much further on.
    turn.update({.look_right = 0.2f, .look_up = 0.1f}, kDt);
    const bool at_once = std::abs(turn.yaw() + 0.2f) < 1e-6f && std::abs(turn.tilt() - 0.1f) < 1e-6f;
    run(1.0f, false, 240);
    run(0.0f, true, 24);
    turn.update({.look_right = 0.1f}, kDt);
    run(0.0f, false, 480);
    const float nudged = turn.yaw();
    turn.update({.look_up = -9.0f}, kDt);
    c.check(at_once && std::abs(nudged + 0.1f) < 1e-4f && turn.tilt() == kCameraTiltDown,
            std::format("the mouse turns and tilts at once, and the swing back goes on under it ({:.3f} rad)", nudged));
}

void test_probe_anchor(Checker& c)
{
    kiln::log::info("Taw self test: reflection probe anchor and cadence (CPU)");
    const auto near = [](glm::vec3 a, glm::vec3 b, float tolerance) {
        return glm::length(a - b) <= tolerance;
    };
    // The target: 1.6 m towards the camera (against the fixed heading) and 0.8 m up, ~1.8 m away. Yaw 0
    // looks along -Z, so towards the camera is +Z; yaw +90 degrees looks along -X, towards the camera +X.
    const glm::vec3 marble{2.0f, 1.0f, -3.0f};
    c.check(near(probe_anchor_target(marble, 0.0f), marble + glm::vec3{0.0f, kProbeAnchorUp, kProbeAnchorBack},
                 1e-6f) &&
                near(probe_anchor_target(marble, std::numbers::pi_v<float> * 0.5f),
                     marble + glm::vec3{kProbeAnchorBack, kProbeAnchorUp, 0.0f}, 1e-6f) &&
                std::abs(glm::length(probe_anchor_target(marble, 0.7f) - marble) - 1.7889f) < 1e-3f,
            "the anchor target sits 1.6 m towards the camera and 0.8 m up (~1.8 m from the centre)");

    // Place snaps (respawn/teleport): no interpolation from the old anchor, at rest.
    ProbeAnchor anchor;
    anchor.place(marble, 0.0f);
    const glm::vec3 placed = probe_anchor_target(marble, 0.0f);
    c.check(anchor.anchor() == placed && anchor.interpolated(0.0f) == placed && anchor.interpolated(1.0f) == placed,
            "place() snaps the anchor to the target with no interpolation span");

    // The spring chases a moved marble without overshooting, settles on the target, and its result does
    // not depend on how the time is split into ticks (exact solve, like the follow camera).
    const glm::vec3 moved = marble + glm::vec3{3.0f, 1.0f, 0.0f};
    const glm::vec3 moved_target = probe_anchor_target(moved, 0.0f);
    ProbeAnchor coarse;
    coarse.place(marble, 0.0f);
    coarse.update(moved, 0.0f, 0.5f);
    ProbeAnchor fine;
    fine.place(marble, 0.0f);
    for (int tick = 0; tick < 120; ++tick) { // 0.5 s at 240 Hz
        fine.update(moved, 0.0f, 1.0f / 240.0f);
    }
    c.check(near(coarse.anchor(), fine.anchor(), 1e-4f),
            "the anchor spring gives the same result however the time is split into ticks");
    bool overshoot = false;
    float closest = glm::length(placed - moved_target);
    ProbeAnchor settling;
    settling.place(marble, 0.0f);
    for (int tick = 0; tick < 240 * 3; ++tick) {
        settling.update(moved, 0.0f, 1.0f / 240.0f);
        const float distance = glm::length(settling.anchor() - moved_target);
        overshoot = overshoot || distance > closest + 1e-6f;
        closest = std::min(closest, distance);
    }
    c.check(!overshoot && near(settling.anchor(), moved_target, 1e-3f),
            "the anchor spring settles on the target without overshooting");
    // Interpolation spans the last tick only.
    ProbeAnchor span;
    span.place(marble, 0.0f);
    span.update(moved, 0.0f, 1.0f / 240.0f);
    c.check(span.interpolated(0.0f) == placed && span.interpolated(1.0f) == span.anchor() &&
                near(span.interpolated(0.5f), (placed + span.anchor()) * 0.5f, 1e-6f),
            "the rendered anchor interpolates across the last tick");

    // Cadence: interval 1 is every frame; a larger interval waits, forced always captures, 0 means 1.
    c.check(probe_capture_due(1, 1, false) && !probe_capture_due(1, 4, false) && !probe_capture_due(3, 4, false) &&
                probe_capture_due(4, 4, false) && probe_capture_due(1, 4, true) && probe_capture_due(1, 0, false),
            "capture cadence: every frame at interval 1, forced ignores the interval");

    // The last capture, for frames without one and after a failed one: its anchor, enabled; disabled if there is none.
    c.check(probe_last_capture(true, placed) == glm::vec4{placed, kiln::kProbeFlagEnabled} &&
                probe_last_capture(false, placed) == glm::vec4{0.0f},
            "the last capture's anchor is enabled, and no completed capture disables the probe");
}

} // namespace

void camera_tests(Checker& c)
{
    test_camera_turn(c);
    test_probe_anchor(c);
}

} // namespace taw::tests

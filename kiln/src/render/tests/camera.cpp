// The camera's projection, the fly camera and the follow camera.

#include "lit_support.hpp"
#include "topics.hpp"

#include "kiln/core/log.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/camera.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/fly_camera.hpp"
#include "kiln/render/follow_camera.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/upload.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <initializer_list>
#include <numbers>
#include <string_view>

namespace kiln::render_tests {
namespace {

// Projection and view conventions (camera.hpp), on the CPU: reverse-Z depth, Vulkan's +Y-down clip space.
// FlyCamera: moves along the view at its speed (faster with `fast`, diagonals not faster), turns left for positive
// turn, clamps pitch, keeps the horizon level, and interpolates between the previous and the current tick.
void test_fly_camera(Checker& c)
{
    log::info("Self test: fly camera");
    const FlySettings settings{.speed = 2.0f, .fast_factor = 3.0f, .turn_rate = 1.0f, .max_pitch = 1.2f};
    constexpr float kDt = 0.25f;
    const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-5f; };

    FlyCamera fly{settings};
    fly.place({1.0f, 2.0f, 3.0f}, 0.0f, 0.0f);
    fly.update({.move = {0.0f, 0.0f, 1.0f}}, kDt);
    c.check(near(fly.position(), {1.0f, 2.0f, 2.5f}), "forward at yaw 0 moves along -Z at the set speed");
    fly.update({.move = {1.0f, 1.0f, 0.0f}, .fast = true}, kDt);
    const float diagonal = 2.0f * 3.0f * kDt / std::numbers::sqrt2_v<float>;
    c.check(near(fly.position(), {1.0f + diagonal, 2.0f + diagonal, 2.5f}),
            "right + up moves diagonally, fast, no faster than a straight move");

    fly.place({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    fly.update({.turn = 1.0f}, kDt);
    fly.update({.move = {0.0f, 0.0f, 1.0f}}, kDt);
    c.check(std::abs(fly.yaw() - kDt) < 1e-6f && fly.position().x < 0.0f && fly.position().z < 0.0f,
            "positive turn yaws left (forward then leans towards -X)");

    for (int i = 0; i < 20; ++i) {
        fly.update({.look = 5.0f}, kDt); // clamped to 1
    }
    const Camera looking_up = fly.interpolated(1.0f);
    const glm::vec3 right = looking_up.orientation * glm::vec3{1.0f, 0.0f, 0.0f};
    c.check(std::abs(fly.pitch() - settings.max_pitch) < 1e-6f && std::abs(right.y) < 1e-5f,
            "pitch stops at max_pitch and the horizon stays level");

    fly.place({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    fly.update({.move = {0.0f, 0.0f, 1.0f}, .turn = 1.0f}, kDt);
    const Camera base{.position = {9.0f, 9.0f, 9.0f}, .vertical_fov = 1.0f};
    const Camera start = fly.interpolated(0.0f, base);
    const Camera half = fly.interpolated(0.5f, base);
    const Camera end = fly.interpolated(1.0f, base);
    c.check(near(start.position, {0.0f, 0.0f, 0.0f}) && near(end.position, fly.position()) &&
                near(half.position, fly.position() * 0.5f) && half.vertical_fov == 1.0f,
            "interpolated() blends the previous and current tick and keeps the lens");
    c.check(std::abs(glm::dot(half.orientation, yaw_pitch_orientation(kDt * 0.5f, 0.0f))) > 1.0f - 1e-6f,
            "interpolated() blends the orientation");
}

// FollowCamera: settles on a still target without overshooting, at the same pace whatever the tick rate; horizontal
// motion settles faster than vertical; a moving target is trailed by 2 v / stiffness; the floor holds; the camera sits
// at the offset from the focus, looking along the set heading.
void test_follow_camera(Checker& c)
{
    log::info("Self test: follow camera");
    const FollowSettings settings{.yaw = 0.3f, .pitch = -0.4f, .offset = {0.0f, 1.0f, 6.0f},
                                  .horizontal_stiffness = 10.0f, .vertical_stiffness = 4.0f, .floor = -2.0f};
    const glm::vec3 target{3.0f, 1.0f, -2.0f};

    // Released at rest 3 m away, the distance only shrinks.
    FollowCamera follow{settings};
    follow.place(glm::vec3{0.0f});
    float distance = glm::length(target);
    bool shrinking = true;
    for (int i = 0; i < 240; ++i) {
        follow.update(target, 1.0f / 240.0f);
        const float now = glm::length(target - follow.focus());
        shrinking = shrinking && now <= distance + 1e-6f;
        distance = now;
    }
    c.check(shrinking && distance < 0.1f,
            std::format("settles on a still target without overshooting ({:.4f} m left after 1 s)", distance));

    // The same second at 240 Hz and at 50 Hz ends in the same place.
    FollowCamera fast{settings};
    FollowCamera slow{settings};
    fast.place(glm::vec3{0.0f});
    slow.place(glm::vec3{0.0f});
    for (int i = 0; i < 240; ++i) {
        fast.update(target, 1.0f / 240.0f);
    }
    for (int i = 0; i < 50; ++i) {
        slow.update(target, 1.0f / 50.0f);
    }
    const float apart = glm::length(fast.focus() - slow.focus());
    c.check(apart < 1e-4f, std::format("the tick rate doesn't change the motion ({:.6f} m apart)", apart));

    // After a quarter second, a 1 m step sideways is covered further than a 1 m step up.
    follow.place(glm::vec3{0.0f});
    for (int i = 0; i < 60; ++i) {
        follow.update({1.0f, 1.0f, 0.0f}, 1.0f / 240.0f);
    }
    c.check(follow.focus().x > follow.focus().y + 0.2f,
            std::format("horizontal motion settles faster than vertical ({:.3f} m vs {:.3f} m in 0.25 s)",
                        follow.focus().x, follow.focus().y));

    // A target moving steadily along X is trailed by 2 v / stiffness.
    constexpr float kSpeed = 6.0f;
    follow.place(glm::vec3{0.0f});
    glm::vec3 moving{0.0f};
    for (int i = 0; i < 3 * 240; ++i) {
        moving.x += kSpeed / 240.0f;
        follow.update(moving, 1.0f / 240.0f);
    }
    const float lag = moving.x - follow.focus().x;
    const float expected_lag = 2.0f * kSpeed / settings.horizontal_stiffness;
    c.check(std::abs(lag - expected_lag) < 0.03f * expected_lag,
            std::format("a target moving at {} m/s is trailed by {:.3f} m (expected {:.3f})", kSpeed, lag,
                        expected_lag));

    // Without framing settings, velocity changes nothing (the look-ahead and backing-up framing are off by default).
    FollowCamera plain{settings};
    plain.place(glm::vec3{0.0f});
    plain.update(target, 1.0f / 240.0f, {0.0f, 0.0f, 5.0f});
    c.check(plain.lead() == glm::vec3{0.0f} && plain.framing() == 0.0f, "framing is off by default");

    // With framing: yaw 0 looks along -Z, so +Z is towards the camera.
    FollowSettings framed = settings;
    framed.yaw = 0.0f;
    framed.lead_time = 0.15f;
    framed.max_lead = 1.0f;
    framed.back_speed = 1.5f;
    framed.back_pitch = -0.85f;
    framed.back_offset = {0.0f, 1.0f, 7.0f};
    framed.velocity_smoothing = 4.0f;
    // Moves a target at `velocity` (m/s, per segment) for `seconds`, at `rate` Hz, starting from `camera`'s state.
    struct Segment {
        glm::vec3 velocity;
        float seconds;
    };
    struct Trace {
        FollowCamera camera;
        glm::vec3 target{0.0f};
        float peak_acceleration = 0.0f; // of the focus, horizontal, during the last segment
        float most_past = 0.0f;         // furthest the focus got past the target forward (-Z), during the last segment
        float most_framing = 0.0f;      // during the last segment
    };
    const auto run = [&](std::initializer_list<Segment> segments, float rate) {
        Trace t{.camera = FollowCamera{framed}};
        t.camera.place(glm::vec3{0.0f});
        std::size_t index = 0;
        for (const Segment& segment : segments) {
            const bool last = ++index == segments.size();
            const int ticks = static_cast<int>(std::lround(segment.seconds * rate));
            for (int i = 0; i < ticks; ++i) {
                const glm::vec3 before = t.camera.velocity();
                t.target += segment.velocity / rate;
                t.camera.update(t.target, 1.0f / rate, segment.velocity);
                if (last) {
                    const glm::vec3 change = (t.camera.velocity() - before) * rate;
                    t.peak_acceleration = std::max(t.peak_acceleration, glm::length(glm::vec2{change.x, change.z}));
                    t.most_past = std::max(t.most_past, t.target.z - t.camera.focus().z);
                    t.most_framing = std::max(t.most_framing, t.camera.framing());
                }
            }
        }
        return t;
    };
    // Rolling forward at 2 m/s: no look-ahead and no backing-up framing, so the focus trails by 2 v / stiffness.
    const Trace forward = run({{.velocity = glm::vec3{0.0f, 0.0f, -2.0f}, .seconds = 4.0f}}, 240.0f);
    const float behind = forward.camera.focus().z - forward.target.z;
    c.check(forward.camera.lead() == glm::vec3{0.0f} && forward.camera.framing() < 1e-4f &&
                std::abs(behind - 0.4f) < 0.005f,
            std::format("rolling forward there is no look-ahead or backing-up framing (trailing {:.3f} m)", behind));
    // Hitting a block at 6 m/s (to a dead stop in one tick): the camera eases in like the plain follow, peaking at
    // ω v / e (22 m/s²), and never swings past the target and back.
    const Trace hit = run({{.velocity = glm::vec3{0.0f, 0.0f, -6.0f}, .seconds = 3.0f},
                           {.velocity = glm::vec3{0.0f}, .seconds = 2.0f}},
                          240.0f);
    const float plain_peak = settings.horizontal_stiffness * 6.0f / std::numbers::e_v<float>;
    c.check(hit.peak_acceleration < 1.05f * plain_peak && hit.most_past < 1e-4f,
            std::format("a dead stop from 6 m/s eases the camera in (peak {:.1f} m/s², plain follow {:.1f}) without "
                        "swinging past", hit.peak_acceleration, plain_peak));
    // Bouncing back off the block at 1.8 m/s for a quarter second barely starts the backing-up framing.
    const Trace bounce = run({{.velocity = glm::vec3{0.0f, 0.0f, -6.0f}, .seconds = 3.0f},
                              {.velocity = glm::vec3{0.0f, 0.0f, 1.8f}, .seconds = 0.25f},
                              {.velocity = glm::vec3{0.0f}, .seconds = 2.0f}},
                             240.0f);
    c.check(bounce.most_framing < 0.1f,
            std::format("a bounce back doesn't flip the view (framing up to {:.3f})", bounce.most_framing));
    // Rolling towards the camera at 8 m/s: the framing is full, the look-ahead caps at 1 m, and the camera has the
    // backing-up pitch and offset.
    const Trace back = run({{.velocity = glm::vec3{0.0f, 0.0f, 8.0f}, .seconds = 4.0f}}, 240.0f);
    const Camera back_camera = back.camera.at(back.camera.focus());
    Camera expected_back;
    expected_back.orientation = yaw_pitch_orientation(0.0f, framed.back_pitch);
    expected_back.position = back.camera.focus() + (expected_back.orientation * framed.back_offset);
    c.check(std::abs(back.camera.pitch() - framed.back_pitch) < 1e-3f, "pitch() reports the backing-up pitch");

    // The caller's tilt: on top of the pitch, blended between ticks, the marble as far away as before.
    FollowCamera tilted{settings};
    tilted.place(glm::vec3{0.0f});
    const Camera level = tilted.interpolated(1.0f);
    tilted.settings().tilt = -0.4f;
    tilted.update(glm::vec3{0.0f}, 1.0f / 240.0f);
    const Camera halfway = tilted.interpolated(0.5f);
    const Camera down = tilted.interpolated(1.0f);
    const auto points_like = [](const glm::quat& a, const glm::quat& b) { return std::abs(glm::dot(a, b)) > 0.99999f; };
    c.check(points_like(halfway.orientation, yaw_pitch_orientation(settings.yaw, settings.pitch - 0.2f)) &&
                points_like(down.orientation, yaw_pitch_orientation(settings.yaw, settings.pitch - 0.4f)) &&
                std::abs(glm::length(down.position) - glm::length(level.position)) < 1e-4f &&
                std::abs(tilted.pitch() - (settings.pitch - 0.4f)) < 1e-6f,
            "a tilt adds to the pitch, swinging the camera round what it follows");
    c.check(std::abs(back.camera.lead().z - framed.max_lead) < 0.01f && back.camera.framing() > 0.999f &&
                glm::length(back_camera.position - expected_back.position) < 1e-3f,
            std::format("rolling towards the camera, it frames from above and the look-ahead caps at {} m (framing "
                        "{:.4f})", framed.max_lead, back.camera.framing()));
    // Sideways: neither.
    const Trace sideways = run({{.velocity = glm::vec3{3.0f, 0.0f, 0.0f}, .seconds = 4.0f}}, 240.0f);
    c.check(sideways.camera.framing() < 1e-4f && glm::length(sideways.camera.lead()) < 1e-4f,
            "sideways, neither the look-ahead nor the backing-up framing");
    // Nearly independent of the tick rate: each spring is exact for a target held during a tick, and the framing's
    // target follows the smoothed velocity, which changes every tick.
    const Trace back_slow = run({{.velocity = glm::vec3{0.0f, 0.0f, 1.0f}, .seconds = 1.0f}}, 50.0f);
    const Trace back_fast = run({{.velocity = glm::vec3{0.0f, 0.0f, 1.0f}, .seconds = 1.0f}}, 240.0f);
    c.check(std::abs(back_slow.camera.framing() - back_fast.camera.framing()) < 0.01f &&
                glm::length(back_slow.camera.focus() - back_fast.camera.focus()) < 0.01f,
            std::format("the framing is nearly the same at 50 and 240 Hz (framing {:.5f} vs {:.5f})",
                        back_slow.camera.framing(), back_fast.camera.framing()));

    // Falling far below the floor, the focus stops there.
    follow.place(glm::vec3{0.0f});
    float lowest = 0.0f;
    for (int i = 0; i < 3 * 240; ++i) {
        follow.update({0.0f, -50.0f * static_cast<float>(i) / 240.0f, 0.0f}, 1.0f / 240.0f);
        lowest = std::min(lowest, follow.focus().y);
    }
    follow.place({0.0f, -10.0f, 0.0f});
    c.check(lowest >= settings.floor && std::abs(lowest - settings.floor) < 1e-3f &&
                std::abs(follow.focus().y - settings.floor) < 1e-6f,
            std::format("a falling target is followed down to the floor and no further (lowest {:.4f})", lowest));

    // The camera: at the offset from the focus in camera space, along the heading; interpolated between ticks.
    follow.place(glm::vec3{0.0f});
    follow.update(target, 1.0f / 240.0f);
    const glm::quat orientation = yaw_pitch_orientation(settings.yaw, settings.pitch);
    const Camera base{.vertical_fov = 1.0f};
    const Camera end = follow.interpolated(1.0f, base);
    const Camera half = follow.interpolated(0.5f, base);
    c.check(glm::length(end.position - (follow.focus() + (orientation * settings.offset))) < 1e-5f &&
                std::abs(glm::dot(end.orientation, orientation)) > 1.0f - 1e-6f && end.vertical_fov == 1.0f,
            "the camera sits at the offset from the focus, along the heading, and keeps the lens");
    c.check(glm::length(half.position - follow.at(follow.focus() * 0.5f).position) < 1e-5f,
            "interpolated() blends the previous and current tick");

    // Turned between ticks: the heading blends too; a cut (place()) doesn't.
    follow.place(target);
    follow.settings().yaw = settings.yaw + 0.02f;
    follow.update(target, 1.0f / 240.0f);
    const auto looks = [&](float alpha, float yaw) {
        const glm::quat expected = yaw_pitch_orientation(yaw, settings.pitch);
        const Camera seen = follow.interpolated(alpha);
        return glm::length((seen.orientation * glm::vec3{0.0f, 0.0f, -1.0f}) -
                           (expected * glm::vec3{0.0f, 0.0f, -1.0f})) < 1e-5f &&
               glm::length(seen.position - (follow.focus() + (expected * settings.offset))) < 1e-4f;
    };
    const bool blended = looks(0.0f, settings.yaw) && looks(0.5f, settings.yaw + 0.01f) && looks(1.0f, settings.yaw + 0.02f);
    follow.settings().yaw = settings.yaw + 1.0f;
    follow.place(target);
    c.check(blended && looks(0.0f, settings.yaw + 1.0f), "a turned heading blends between ticks, and place() cuts to it");
}

void test_camera(Checker& c)
{
    log::info("Self test: camera");
    const Camera camera{.position = {1.0f, 2.0f, 3.0f}, .orientation = yaw_pitch_orientation(0.5f, 0.0f)};
    const glm::mat4 view_projection = projection_matrix(camera, 16.0f / 9.0f) * view_matrix(camera);
    const glm::vec3 forward = camera.orientation * glm::vec3{0.0f, 0.0f, -1.0f};
    const glm::vec3 up = camera.orientation * glm::vec3{0.0f, 1.0f, 0.0f};
    const auto project = [&](glm::vec3 world) {
        const glm::vec4 clip = view_projection * glm::vec4{world, 1.0f};
        return glm::vec3{clip} / clip.w;
    };
    const glm::vec3 near_point = project(camera.position + forward * camera.near_plane);
    const glm::vec3 far_point = project(camera.position + forward * 1.0e4f);
    const glm::vec3 above = project(camera.position + forward * 10.0f + up);
    c.check(std::abs(near_point.z - 1.0f) < 1e-4f && std::abs(near_point.x) < 1e-4f && std::abs(near_point.y) < 1e-4f,
            "a point on the near plane straight ahead projects to the centre at depth 1");
    c.check(far_point.z > 0.0f && far_point.z < 1e-4f, "a distant point projects to depth near 0 (reverse-Z)");
    c.check(above.y < 0.0f && std::abs(above.x) < 1e-4f, "a point above the view axis is on the top half (+Y down)");
}

} // namespace

void camera_tests(const GpuContext& /*gpu*/, Checker& c)
{
    test_camera(c);
    test_fly_camera(c);
    test_follow_camera(c);
}

} // namespace kiln::render_tests

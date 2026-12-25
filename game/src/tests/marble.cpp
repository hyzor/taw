// Self tests: the marble rolling on real courses.

#include "tests/support.hpp"

#include "level.hpp"
#include "marble.hpp"
#include "rumble.hpp"
#include "sounds.hpp"

#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <filesystem>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace taw::tests {
namespace {

// The marble on level 1's collision body: it rests on the start platform, the push accelerates it as intended, it
// climbs the ramp onto the upper platform, and released on the ramp it rolls down onto the start platform with the
// speed rolling without slipping gives (energy conserved through the joint between ramp and platform).
void test_level_physics(Checker& c)
{
    kiln::log::info("Taw self test: the marble on level 1");
    auto directory = levels_directory();
    if (!c.expect(directory, "levels directory found")) {
        return;
    }
    auto level = load_level(*directory / "level1.toml");
    if (!c.expect(level, "level 1 loads")) {
        return;
    }
    const LevelGeometry geometry = build_level(*level);
    constexpr float kDt = 1.0f / 240.0f;

    // A fresh world with the level body and a marble at `centre`.
    struct Setup {
        kiln::physics::World world;
        kiln::physics::BodyId marble;
    };
    const auto setup = [&](const glm::vec3& centre) -> std::optional<Setup> {
        auto world = kiln::physics::World::create();
        if (!c.expect(world, "physics world created")) {
            return std::nullopt;
        }
        auto body = add_level_body(*world, geometry);
        if (!c.expect(body, "level body added")) {
            return std::nullopt;
        }
        auto marble = add_marble(*world, centre);
        if (!c.expect(marble, "marble added")) {
            return std::nullopt;
        }
        return Setup{.world = std::move(*world), .marble = *marble};
    };

    {
        auto s = setup(level->start + glm::vec3{0.0f, kMarbleRadius + 0.5f, 0.0f});
        if (!s) {
            return;
        }
        // Beside the marble, which is above the start point.
        const auto ray = s->world.cast_ray(level->start + glm::vec3{1.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f});
        c.check(ray && std::abs(ray->point.y - level->start.y) < 1e-4f, "a ray down beside the start hits the platform");
        for (int i = 0; i < 3 * 240; ++i) {
            s->world.step(kDt);
        }
        const float y = s->world.position(s->marble).y;
        c.check(std::abs(y - (level->start.y + kMarbleRadius)) < 0.001f,
                std::format("dropped at the start, the marble rests on the platform (centre {:.4f} m)", y));
        // The finish band has no collision (6 mm of walnut): the platform under it carries the marble.
        const auto goal_ray = s->world.cast_ray(level->goal.position + glm::vec3{0.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f});
        c.check(goal_ray && std::abs(goal_ray->point.y - level->goal.position.y) < 1e-4f,
                "the goal lies on a surface (a ray down at it hits the platform)");
    }
    {
        // The push fades to nothing at its top speed, but pushing against the motion (braking) gets all of it, and on
        // the ground the reverse brake on top.
        const auto magnitude = [](const Push& p) { return glm::length(p.force) + glm::length(p.torque); };
        const Push full = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true);
        const Push at_top = push({0.0f, -1.0f}, 1.0f, {0.0f, 0.0f, -kPushTopSpeed}, true);
        const Push against_air = push({0.0f, -1.0f}, 1.0f, {0.0f, 0.0f, kPushTopSpeed}, false);
        const Push against_ground = push({0.0f, -1.0f}, 1.0f, {0.0f, 0.0f, kPushTopSpeed}, true);
        c.check(magnitude(at_top) == 0.0f && against_air.force == full.force && against_air.torque == full.torque &&
                    magnitude(full) > 0.0f && magnitude(against_ground) > magnitude(full),
                std::format("the push fades out at {} m/s along it, is whole against the motion, and more on the "
                            "ground", kPushTopSpeed));
        // The debug panel's tuning (PLAN 10.3b): the defaults are the constants; a doubled push pushes twice as hard,
        // and a push tuned to nothing pushes not at all (no division by zero).
        MarbleTuning doubled;
        doubled.push_acceleration *= 2.0f;
        doubled.assist_acceleration *= 2.0f;
        MarbleTuning none;
        none.push_acceleration = 0.0f;
        none.push_top_speed = 0.0f;
        const Push tuned = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true, doubled);
        const Push stopped = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true, none);
        const Push defaults = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true, MarbleTuning{});
        c.check(defaults.force == full.force && defaults.torque == full.torque &&
                    std::abs(magnitude(tuned) - (2.0f * magnitude(full))) < 1e-5f && magnitude(stopped) == 0.0f &&
                    SoundTuning{}.rolling_max_gain == kRollingMaxGain,
                "tuning: defaults are the constants, a doubled push is twice as strong, none is none");
    }
    {
        // Rumble: a hit dies away, a harder one is stronger, steel is felt in the light motor.
        constexpr float kTick = 1.0f / 240.0f;
        const RumbleTuning tuning;
        MarbleRumble rumble;
        const RumbleLevel rest = rumble.update(kTick, tuning);
        rumble.hit(kImpactFullDelta, kImpactWoodMinDelta, false);
        rumble.hit(kImpactWoodMinDelta, kImpactWoodMinDelta, false); // a weaker one straight after changes nothing
        const RumbleLevel hard = rumble.update(kTick, tuning);
        const RumbleLevel later = rumble.update(kRumbleWoodSeconds, tuning);
        const RumbleLevel gone = rumble.update(kTick, tuning);
        rumble.hit(kImpactWoodMinDelta, kImpactWoodMinDelta, false);
        const RumbleLevel soft = rumble.update(kRumbleWoodSeconds * 2.0f, tuning);
        rumble.hit(kImpactFullDelta, kRumbleSteelMinDelta, true);
        const RumbleLevel steel = rumble.update(kTick, tuning);
        c.check(rest.low == 0.0f && rest.high == 0.0f && hard.low == 1.0f && later.low < hard.low && gone.low == 0.0f &&
                    std::abs(soft.low - kRumbleSoftestHit) < 1e-5f && steel.high == 1.0f && steel.low < 0.5f,
                "rumble: hits thump by their strength and die away, steel taps");
        c.check(rumble_min_delta(ImpactSurface::Floor, 0.0f) == kImpactWoodMinDelta &&
                    rumble_min_delta(ImpactSurface::Floor, 0.2f) == kRumbleLandingMinDelta &&
                    rumble_min_delta(ImpactSurface::Walnut, 0.0f) < kImpactWoodMinDelta &&
                    rumble_min_delta(ImpactSurface::Steel, 0.2f) == kRumbleSteelMinDelta,
                "rumble: a landing and a piece hit are felt from gentler impacts than rolling over an edge");
    }
    {
        // Arrow keys in screen directions: at heading 0 forward is -Z; turned 90° left (looking along -X), forward is
        // -X and right is -Z. Diagonals are no stronger.
        const auto near = [](glm::vec2 a, glm::vec2 b) { return glm::length(a - b) < 1e-6f; };
        constexpr float kQuarter = std::numbers::pi_v<float> / 2.0f;
        c.check(near(camera_relative({0.0f, 1.0f}, 0.0f), {0.0f, -1.0f}) &&
                    near(camera_relative({1.0f, 0.0f}, 0.0f), {1.0f, 0.0f}) &&
                    near(camera_relative({0.0f, 1.0f}, kQuarter), {-1.0f, 0.0f}) &&
                    near(camera_relative({1.0f, 0.0f}, kQuarter), {0.0f, -1.0f}) &&
                    std::abs(glm::length(camera_relative({1.0f, 1.0f}, 0.4f)) - 1.0f) < 1e-6f,
                "the push follows the camera's heading, diagonals no stronger");
    }
    {
        // Beside the walnut block (x 0.2 to 1.0), so the marble passes it.
        const glm::vec3 start{-0.8f, kMarbleRadius, 0.0f};
        auto s = setup(start);
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        constexpr glm::vec2 kForward{0.0f, -1.0f};
        constexpr int kPushTicks = 120; // half a second, on the flat
        // As the game ticks: push, rolling resistance, step.
        const auto tick = [&](bool pushing) {
            if (pushing) {
                const bool grounded = ground_contact(s->world, s->marble).has_value();
                const Push p = push(kForward, mass, s->world.linear_velocity(s->marble), grounded);
                s->world.add_force(s->marble, p.force);
                s->world.add_torque(s->marble, p.torque);
            }
            apply_rolling_resistance(s->world, s->marble, mass, kDt, !pushing);
            s->world.step(kDt);
        };
        for (int i = 0; i < kPushTicks; ++i) {
            tick(true);
        }
        const float speed = -s->world.linear_velocity(s->marble).z;
        // dv/dt = A - k v with A = push - constant resistance and k = drag + the push's fade (push / top speed):
        // v(t) = A / k (1 - e^(-k t)).
        constexpr float kNet = kPushAcceleration - kRollingResistance;
        constexpr float kFade = kRollingDrag + (kPushAcceleration / kPushTopSpeed);
        const float expected = kNet / kFade * (1.0f - std::exp(-kFade * kPushTicks * kDt));
        c.check(std::abs(speed - expected) < 0.05f * expected,
                std::format("the push minus rolling resistance accelerates the marble to {:.3f} m/s in 0.5 s "
                            "(expected {:.3f})", speed, expected));
        // Keep pushing up the ramp (z -5 to -9) onto the upper platform (top y = 1). The surface under the centre:
        // flat, then the slope, then flat again; on the slope the centre sits r / cos θ above it.
        float highest_above = 0.0f;
        int ticks = 0;
        for (; ticks < 8 * 240 && s->world.position(s->marble).z > -11.0f; ++ticks) {
            tick(true);
            const glm::vec3 p = s->world.position(s->marble);
            const float surface = std::clamp((-5.0f - p.z) / 4.0f, 0.0f, 1.0f);
            highest_above = std::max(highest_above, p.y - surface);
        }
        const glm::vec3 end = s->world.position(s->marble);
        c.check(end.z <= -11.0f && std::abs(end.y - (1.0f + kMarbleRadius)) < 0.005f,
                std::format("pushed forward, it climbs the ramp onto the upper platform in {:.2f} s (at y {:.3f})",
                            static_cast<float>(ticks) * kDt, end.y));
        // On the slope the centre is r / cos θ = 0.515 m above the surface below it, and cresting the top at speed
        // it hops a few centimetres (measured: 0.58 m); a ghost contact at a seam would throw it well above that.
        c.check(highest_above < 0.65f,
                std::format("it stays on the surface on the way ({:.3f} m above it at most)", highest_above));

    }
    {
        // Rolling at 3 m/s towards the ramp from the back of the start platform, then released (the brake on, on the
        // flat). With dv/dt = -(a + k v) it stops after T = ln(1 + k v0 / a) / k (1.68 s), having rolled
        // (v0 - a T) / k (2.20 m), short of the ramp (z -5).
        const glm::vec3 release{-0.8f, kMarbleRadius, 1.0f};
        constexpr float kSpeed = 3.0f;
        auto s = setup(release);
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, -kSpeed});
        s->world.set_angular_velocity(s->marble, {-kSpeed / kMarbleRadius, 0.0f, 0.0f}); // rolling, not sliding
        int ticks = 0;
        for (; ticks < 8 * 240 && glm::length(s->world.linear_velocity(s->marble)) > 0.01f; ++ticks) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
        }
        const float rolled = glm::length(s->world.position(s->marble) - release);
        constexpr float kResistance = kRollingResistance + kBrakeResistance; // released, on the flat: braking
        constexpr float kDrag = kRollingDrag + kBrakeDrag;
        const float expected_time = std::log(1.0f + (kDrag * kSpeed / kResistance)) / kDrag;
        const float expected_roll = (kSpeed - (kResistance * expected_time)) / kDrag;
        const float time = static_cast<float>(ticks) * kDt;
        c.check(std::abs(rolled - expected_roll) < 0.05f * expected_roll &&
                    std::abs(time - expected_time) < 0.05f * expected_time,
                std::format("released rolling at {} m/s, it stops after {:.2f} m in {:.2f} s (expected {:.2f} m, "
                            "{:.2f} s)", kSpeed, rolled, time, expected_roll, expected_time));
        for (int i = 0; i < 2 * 240; ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
        }
        c.check(!s->world.active(s->marble), "then it falls asleep: nothing keeps waking it");
    }
    {
        // Rolling forward at 4 m/s on the start platform, the player pushes back: the reverse brake adds to the push
        // and rolling resistance, dv/dt = -(A + k v), so slowing to kReverseMinSpeed (below which the brake fades)
        // takes T = ln((A + k v0) / (A + k v1)) / k. Without the brake (as in the air) it takes longer.
        constexpr float kSpeed = 4.0f;
        const auto slow_down = [&](bool reverse_brake) -> std::optional<float> {
            auto s = setup({-0.8f, kMarbleRadius, 1.0f});
            if (!s) {
                return std::nullopt;
            }
            const float mass = s->world.mass(s->marble);
            s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, -kSpeed});
            s->world.set_angular_velocity(s->marble, {-kSpeed / kMarbleRadius, 0.0f, 0.0f});
            int ticks = 0;
            for (; ticks < 4 * 240 && -s->world.linear_velocity(s->marble).z > kReverseMinSpeed; ++ticks) {
                const bool grounded = reverse_brake && ground_contact(s->world, s->marble).has_value();
                const Push p = push({0.0f, 1.0f}, mass, s->world.linear_velocity(s->marble), grounded);
                s->world.add_force(s->marble, p.force);
                s->world.add_torque(s->marble, p.torque);
                apply_rolling_resistance(s->world, s->marble, mass, kDt, false);
                s->world.step(kDt);
            }
            return static_cast<float>(ticks) * kDt;
        };
        const std::optional<float> braked = slow_down(true);
        const std::optional<float> plain = slow_down(false);
        if (braked && plain) {
            constexpr float kA = kPushAcceleration + kReverseAcceleration + kRollingResistance;
            const float expected =
                std::log((kA + (kRollingDrag * kSpeed)) / (kA + (kRollingDrag * kReverseMinSpeed))) / kRollingDrag;
            c.check(std::abs(*braked - expected) < 0.05f * expected && *plain > 1.3f * *braked,
                    std::format("pushing back at {} m/s, the reverse brake slows it in {:.3f} s (expected {:.3f}; "
                                "{:.3f} s without it)", kSpeed, *braked, expected, *plain));
        }
    }
    {
        // In the air (beyond the start platform's near end, falling), only the assist moves the marble sideways.
        auto s = setup({0.0f, 3.0f, 6.0f});
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        constexpr int kTicks = 60; // a quarter second
        bool airborne = true;
        for (int i = 0; i < kTicks; ++i) {
            airborne = airborne && !ground_contact(s->world, s->marble).has_value();
            const Push p = push({1.0f, 0.0f}, mass, s->world.linear_velocity(s->marble), false);
            s->world.add_force(s->marble, p.force);
            s->world.add_torque(s->marble, p.torque);
            s->world.step(kDt);
        }
        const float sideways = s->world.linear_velocity(s->marble).x;
        // Fading towards the push's top speed, as on the ground.
        const float expected = kPushTopSpeed * (1.0f - std::exp(-kAssistAcceleration * kTicks * kDt / kPushTopSpeed));
        c.check(airborne && std::abs(sideways - expected) < 0.02f * expected,
                std::format("in the air, the assist steers it at {} m/s² ({:.4f} m/s after 0.25 s, expected {:.4f})",
                            kAssistAcceleration, sideways, expected));
    }
    {
        // On the steepest ramp a level allows (2:1, rising towards -Z from z 0 to -1), the touching marble's centre is
        // r / cos θ = 1.12 m above the surface: the ground probe still finds it (it gates the reverse brake).
        auto steep = parse_level("[[platform]]\nposition = [0, 0, 3]\nsize = [2, 0.3, 2]\n[[ramp]]\n"
                                 "position = [0, 0, 0]\nwidth = 2\nlength = 1\nrise = 2\n"
                                 "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n",
                                 "steep.toml");
        auto world = kiln::physics::World::create();
        if (c.expect(steep, "a level with a 2:1 ramp parses") && c.expect(world, "physics world created")) {
            auto body = add_level_body(*world, build_level(*steep));
            c.expect(body, "steep level body added");
            const glm::vec3 normal = glm::normalize(glm::vec3{0.0f, 1.0f, 2.0f});
            auto marble = add_marble(*world, glm::vec3{0.0f, 1.0f, -0.5f} + (normal * kMarbleRadius));
            if (c.expect(marble, "marble added")) {
                const std::optional<Ground> ground = ground_contact(*world, *marble);
                c.check(ground && glm::dot(ground->normal, normal) > 0.999f,
                        "on a 2:1 ramp the marble touches the ground (the probe reaches the slope)");
            }
        }
    }
    {
        // Rolling into the walnut block's corner at a glancing angle (it stands on the upper platform, x 0.2 to 1.0,
        // z -10.4 to -11.2): the contact sets it spinning. Left alone, it must come fully to rest, not spin in place.
        const glm::vec3 release{-0.15f, 1.0f + kMarbleRadius, -13.0f};
        constexpr float kSpeed = 3.0f;
        auto s = setup(release);
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, kSpeed});
        s->world.set_angular_velocity(s->marble, {kSpeed / kMarbleRadius, 0.0f, 0.0f}); // rolling towards +Z
        float most_spin = 0.0f; // about the vertical, after the hit
        for (int i = 0; i < 6 * 240; ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
            most_spin = std::max(most_spin, std::abs(s->world.angular_velocity(s->marble).y));
        }
        const glm::vec3 omega = s->world.angular_velocity(s->marble);
        const float speed = glm::length(s->world.linear_velocity(s->marble));
        c.check(speed < 0.01f && glm::length(omega) < 0.05f && !s->world.active(s->marble),
                std::format("glancing off the block (spin up to {:.2f} rad/s), it comes fully to rest within 6 s "
                            "({:.3f} m/s, {:.3f} rad/s left)", most_spin, speed, glm::length(omega)));
    }
    {
        // Stopped halfway up the ramp and left alone (the playtest: it barely got going): it rolls down at
        // dv/dt = A - k v with A = 5/7 g sin θ - a cos θ, so v(t) = A / k (1 - e^(-k t)). Slope: normal (0, 4, 1) / √17.
        const glm::vec3 normal = glm::normalize(glm::vec3{0.0f, 4.0f, 1.0f});
        auto s = setup(glm::vec3{-0.8f, 0.5f, -7.0f} + (normal * kMarbleRadius));
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        constexpr int kTicks = 240; // 1 s, still on the ramp
        for (int i = 0; i < kTicks; ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
        }
        const float sin_slope = normal.z;
        const float cos_slope = normal.y;
        const float pull = (5.0f / 7.0f * 9.81f * sin_slope) - (kRollingResistance * cos_slope);
        const float expected = pull / kRollingDrag * (1.0f - std::exp(-kRollingDrag * kTicks * kDt));
        const float speed = glm::length(s->world.linear_velocity(s->marble));
        c.check(std::abs(speed - expected) < 0.05f * expected,
                std::format("stopped on the ramp, it rolls off at {:.2f} m/s² and reaches {:.3f} m/s after 1 s "
                            "(expected {:.3f})", pull, speed, expected));
    }
    {
        // At rest halfway up the ramp: the slope there is at y 0.5, its normal (0, 4, 1) / sqrt(17).
        const glm::vec3 normal = glm::normalize(glm::vec3{0.0f, 4.0f, 1.0f});
        const glm::vec3 start = glm::vec3{-0.8f, 0.5f, -7.0f} + (normal * kMarbleRadius);
        auto s = setup(start);
        if (!s) {
            return;
        }
        constexpr int kTicks = 600; // 2.5 s: down the ramp (about 1.6 s) and some way along the platform
        for (int i = 0; i < kTicks; ++i) {
            s->world.step(kDt);
        }
        const glm::vec3 end = s->world.position(s->marble);
        const float speed = glm::length(s->world.linear_velocity(s->marble));
        // Rolling without slipping turns a drop h into v = sqrt(10/7 g h). Rolling resistance isn't applied here
        // (the game applies it per tick), so this checks that no energy is lost elsewhere.
        const float drop = start.y - kMarbleRadius;
        const float expected = std::sqrt(10.0f / 7.0f * 9.81f * drop);
        c.check(end.z > -5.0f && end.z < 1.5f && std::abs(end.y - kMarbleRadius) < 0.005f,
                std::format("released on the ramp, it rolls down onto the start platform (z {:.2f}, y {:.3f})",
                            end.z, end.y));
        c.check(std::abs(speed - expected) < 0.03f * expected,
                std::format("with the speed rolling without slipping gives, so no energy is lost at the joint: "
                            "{:.3f} m/s (expected {:.3f})", speed, expected));
    }
}

} // namespace

void marble_tests(Checker& c)
{
    test_level_physics(c);
}

} // namespace taw::tests

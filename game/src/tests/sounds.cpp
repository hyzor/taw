// Self tests: rolling and impact sounds.

#include "tests/support.hpp"

#include "level.hpp"
#include "marble.hpp"
#include "sounds.hpp"

#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>


#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string_view>

namespace taw::tests {
namespace {

// The rolling sound's volume: silent at rest and in the air, fading in at a crawl, the clip's own level at the reference
// speed, capped when fast.
void test_rolling_sound(Checker& c)
{
    kiln::log::info("Taw self test: rolling sound volume and rate");
    c.check(rolling_gain(0.0f, true) == 0.0f && rolling_gain(5.0f, false) == 0.0f, "silent at rest and in the air");
    const float crawl = rolling_gain(0.5f * kRollingSilentBelow, true);
    const float slow = rolling_gain(kRollingSilentBelow, true);
    c.check(crawl > 0.0f && crawl < 0.5f * slow, std::format("fades in at a crawl ({:.3f} then {:.3f})", crawl, slow));
    const float one = rolling_gain(1.0f, true);
    const float three = rolling_gain(3.0f, true);
    c.check(one < 0.03f && three < 0.15f && three > 3.0f * one,
            std::format("quiet at low speed, rising steeply ({:.3f} at 1 m/s, {:.3f} at 3 m/s)", one, three));
    c.check(std::abs(rolling_gain(kPushTopSpeed, true) - kRollingMaxGain) < 1e-6f &&
                rolling_gain(100.0f, true) == kRollingMaxGain,
            "the maximum at the push's top speed, capped beyond");
    c.check(rolling_rate(0.0f) == kRollingMinRate && rolling_rate(kRollingFullSpeed) == kRollingMaxRate &&
                rolling_rate(100.0f) == kRollingMaxRate && rolling_rate(4.0f) > rolling_rate(3.0f) &&
                std::abs(rolling_rate(0.75f * kRollingFullSpeed) - 1.0f) < 1e-5f,
            "the playback rate rises with speed (the clip's own tempo at three-quarters of top speed), capped");
    // The speed it follows: rolling without slipping, both motions agree; sliding, the travel wins; turning
    // without travelling, the rotation wins; a hop's normal velocity and drilling spin don't count (G-052).
    const glm::vec3 up{0.0f, 1.0f, 0.0f};
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
    c.check(near(rolling_speed({3.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -6.0f}, up, kMarbleRadius), 3.0f) &&
                near(rolling_speed({3.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, up, kMarbleRadius), 3.0f) &&
                near(rolling_speed({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -6.0f}, up, kMarbleRadius), 3.0f) &&
                near(rolling_speed({3.0f, 2.0f, 0.0f}, {0.0f, 0.0f, -6.0f}, up, kMarbleRadius), 3.0f) &&
                rolling_speed({0.0f, 0.0f, 0.0f}, {0.0f, 8.0f, 0.0f}, up, kMarbleRadius) == 0.0f,
            "rolling speed follows the travel or the rotation, whichever the marble does");
    // On a 30° slope rolling down it: travel and rotation along the slope still agree.
    const glm::vec3 slope_normal{0.0f, 0.8660254f, 0.5f};
    c.check(near(rolling_speed({0.0f, -1.5f, 2.5980762f}, {6.0f, 0.0f, 0.0f}, slope_normal, kMarbleRadius), 3.0f),
            "rolling speed on a slope, from travel and rotation along it");
}

// The impact knock: rolling, resting, flying and pushing don't knock; a bump and a landing do, louder when harder; one
// impact spread over two steps knocks once; a second impact after the cooldown knocks again; a gentle touch knocks
// on steel but not on wood (per-surface thresholds, G-052).
void test_impact_sound(Checker& c)
{
    kiln::log::info("Taw self test: impact detection");
    constexpr float kDt = 1.0f / 240.0f;
    const glm::vec3 gravity = kiln::physics::WorldConfig{}.gravity;
    ImpactDetector detector;
    const glm::vec3 rolling{3.0f, 0.0f, 0.0f};
    const bool quiet = !detector.update(rolling, rolling, gravity, kDt) &&                       // rolling on
                       !detector.update(glm::vec3{0.0f}, glm::vec3{0.0f}, gravity, kDt) &&       // at rest
                       !detector.update(rolling, rolling + (gravity * kDt), gravity, kDt) &&    // flying
                       !detector.update(rolling, rolling + glm::vec3{kPushAcceleration * kDt, 0.0f, 0.0f}, gravity,
                                        kDt); // pushed
    c.check(quiet, "rolling, resting, flying and pushing make no knock");

    const auto bump = detector.update(glm::vec3{2.0f, 0.0f, 0.0f}, glm::vec3{-0.6f, 0.0f, 0.0f}, gravity, kDt);
    const auto echo = detector.update(glm::vec3{-0.6f, 0.0f, 0.0f}, glm::vec3{-1.5f, 0.0f, 0.0f}, gravity, kDt);
    c.check(bump && std::abs(*bump - 2.6f) < 0.05f && !echo,
            std::format("a 2 m/s bump into a block knocks once ({:.2f} m/s), even spread over two steps",
                        bump.value_or(0.0f)));
    for (int i = 0; i < static_cast<int>(kImpactCooldown / kDt) + 1; ++i) {
        static_cast<void>(detector.update(rolling, rolling, gravity, kDt));
    }
    const auto landing = detector.update(glm::vec3{1.0f, -2.4f, 0.0f}, glm::vec3{1.0f, 0.7f, 0.0f}, gravity, kDt);
    c.check(landing.has_value(), "landing from a 0.3 m drop knocks, after the cooldown");
    for (int i = 0; i < static_cast<int>(kImpactCooldown / kDt) + 1; ++i) {
        static_cast<void>(detector.update(rolling, rolling, gravity, kDt));
    }
    // A 1 m/s touch (≈ 1.3 m/s change): too gentle for wood, a knock against a steel peg.
    const bool soft_wood = !detector.update(glm::vec3{1.0f, 0.0f, 0.0f}, glm::vec3{-0.3f, 0.0f, 0.0f}, gravity, kDt);
    const auto steel_tap = detector.update(glm::vec3{1.0f, 0.0f, 0.0f}, glm::vec3{-0.3f, 0.0f, 0.0f}, gravity, kDt,
                                           kImpactSteelMinDelta);
    c.check(soft_wood && steel_tap.has_value() && std::abs(*steel_tap - 1.3f) < 0.05f,
            "a gentle touch knocks on steel but not on wood");
    // A peg and a 1 m walnut block on a platform top at y = 1. Against the peg's side and pushed off it, the marble
    // knocks in steel; against the block's side or landing on its top, in walnut. On the floor beside either, landing
    // (pushed up, as when falling off the block's top), in the air above the peg, or without an impact, on the floor.
    const std::array pegs{Peg{.position = {2.0f, 1.0f, -3.0f}, .radius = 0.15f, .height = 0.6f}};
    const std::array walnut{walnut_box(Block{.position = {5.0f, 1.0f, -3.0f}, .size = {1.0f, 1.0f, 1.0f}})};
    const float touching = 0.15f + kMarbleRadius; // centre to axis when the marble touches the peg's side
    const float resting = 1.0f + kMarbleRadius;   // centre height of a marble on the platform
    const glm::vec3 east{2.0f, 0.0f, 0.0f};
    const glm::vec3 west{-2.0f, 0.0f, 0.0f};
    const glm::vec3 north{0.0f, 0.0f, -2.0f};
    const glm::vec3 up{0.0f, 3.0f, 0.0f};
    const auto surface = [&](float x, float y, float z, const glm::vec3& push) {
        return impact_surface(glm::vec3{x, y, z}, kMarbleRadius, push, pegs, walnut).surface;
    };
    c.check(surface(2.0f + touching, resting, -3.0f, east) == ImpactSurface::Steel &&
                surface(2.0f, resting, -3.0f - touching - 0.04f, north) == ImpactSurface::Steel &&
                surface(2.0f + touching, resting, -3.0f, east + (0.25f * up)) == ImpactSurface::Steel,
            "against a peg's side and pushed off it (straight, bouncing, or a little up), it knocks in steel");
    c.check(surface(5.5f + kMarbleRadius, resting, -3.0f, east) == ImpactSurface::Walnut &&
                surface(5.0f, 2.0f + kMarbleRadius, -3.0f, up) == ImpactSurface::Walnut &&
                surface(4.5f - kMarbleRadius - 0.04f, resting, -2.5f, west) == ImpactSurface::Walnut,
            "against a block's side, landing on its top, or bouncing just off it, in walnut");
    c.check(surface(5.5f + kMarbleRadius + 0.02f, resting, -3.0f, up) == ImpactSurface::Floor &&
                surface(2.0f + touching, resting, -3.0f, up) == ImpactSurface::Floor,
            "landing on the floor right beside a block (falling off its top) or a peg, on the floor");
    // A walnut speed bump (0.18 m tall, its far side at z = 3.3) on the same platform: rolled off it, the marble lands
    // on the floor 0.42 m past it, within the slack of the bump's top edge, which lies ≈ 50° from straight up; it knocks
    // on the floor. Landing on that edge itself (pushed along the edge's normal, tilted by friction), in walnut.
    const std::array speed_bump{walnut_box(Block{.position = {5.0f, 1.0f, 3.0f}, .size = {3.0f, 0.18f, 0.6f}})};
    const glm::vec3 edge{5.0f, 1.18f, 3.3f};
    const glm::vec3 edge_normal{0.0f, 0.6f, 0.8f};
    const glm::vec3 edge_tangent{0.0f, 0.8f, -0.6f};
    c.check(impact_surface({5.0f, resting, 3.3f + 0.42f}, kMarbleRadius, up, {}, speed_bump).surface == ImpactSurface::Floor &&
                impact_surface(edge + (0.51f * edge_normal), kMarbleRadius, (3.0f * edge_normal) + edge_tangent, {},
                               speed_bump).surface == ImpactSurface::Walnut,
            "rolled off a speed bump onto the floor beside it, on the floor; landing on its edge, in walnut");
    // A spinner's walnut box posed by its body (here a 2 m box along +X, 0.15 m half-thick, turned a quarter turn about
    // Y at (10, 1, 0)): it now reaches along -Z, so the marble beside its tip there, pushed off it, knocks in walnut,
    // and where the box pointed before doesn't.
    const CollisionShape arm{.kind = CollisionShape::Kind::Box,
                             .centre = {1.0f, 0.32f, 0.0f},
                             .half_extents = {1.0f, 0.3f, 0.15f}};
    const glm::quat quarter = glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f});
    const std::array spinner{walnut_box(arm, glm::vec3{10.0f, 1.0f, 0.0f}, quarter)};
    c.check(impact_surface({10.0f + 0.15f + kMarbleRadius, resting, -1.5f}, kMarbleRadius, east, {}, spinner).surface == ImpactSurface::Walnut &&
                impact_surface({11.5f, resting, 0.15f + kMarbleRadius + 0.3f}, kMarbleRadius, east, {}, spinner).surface == ImpactSurface::Floor,
            "against a turned spinner box, in walnut; where it no longer is, on the floor");
    c.check(surface(2.0f + touching + 0.3f, resting, -3.0f, up) == ImpactSurface::Floor &&
                surface(2.0f, 1.0f + 0.6f + kMarbleRadius + 0.3f, -3.0f, up) == ImpactSurface::Floor &&
                surface(5.5f + kMarbleRadius + 0.3f, resting, -3.0f, east) == ImpactSurface::Floor &&
                surface(2.0f + touching, resting, -3.0f, glm::vec3{0.0f}) == ImpactSurface::Floor &&
                impact_surface(glm::vec3{2.0f + touching, resting, -3.0f}, kMarbleRadius, east, {}, {}).surface == ImpactSurface::Floor,
            "away from a peg or a block, above a peg, without an impact, or in a level without either, on the floor");
    // The knock's pitch follows the size of what was hit: the thinnest peg as recorded, never higher, a 0.2 m peg
    // clearly lower and the 0.5 m one at the floor; a 0.8 m block lower and a thin speed bump higher than 0.4 m of
    // walnut, within ±4 semitones; the floor plays as recorded.
    const auto rate = [](ImpactSurface on, float size) { return knock_rate(ImpactHit{.surface = on, .size = size}); };
    c.check(rate(ImpactSurface::Steel, 0.15f) == 1.0f && rate(ImpactSurface::Steel, 0.05f) == 1.0f &&
                rate(ImpactSurface::Steel, 0.2f) < 0.86f && rate(ImpactSurface::Steel, 0.5f) == kPegMinRate,
            std::format("pegs: 0.15 m as recorded, 0.2 m lower ({:.3f}), 0.5 m lowest ({:.3f}), none higher",
                        rate(ImpactSurface::Steel, 0.2f), rate(ImpactSurface::Steel, 0.5f)));
    c.check(rate(ImpactSurface::Walnut, 0.8f) < rate(ImpactSurface::Walnut, 0.6f) &&
                rate(ImpactSurface::Walnut, 0.6f) < 1.0f && rate(ImpactSurface::Walnut, 0.3f) > 1.0f &&
                rate(ImpactSurface::Walnut, 0.18f) > rate(ImpactSurface::Walnut, 0.3f) &&
                rate(ImpactSurface::Floor, 0.3f) == 1.0f,
            std::format("thick walnut knocks lower ({:.3f} at 0.8 m), thin walnut higher ({:.3f} at 0.3 m); floor as "
                        "recorded",
                        rate(ImpactSurface::Walnut, 0.8f), rate(ImpactSurface::Walnut, 0.3f)));
    c.check(impact_surface({5.5f + kMarbleRadius, resting, -3.0f}, kMarbleRadius, east, pegs, walnut).size == 1.0f &&
                impact_surface({2.0f + touching, resting, -3.0f}, kMarbleRadius, east, pegs, walnut).size == 0.15f,
            "the hit reports the block's thickness and the peg's radius");
    // A surface's takes: never the same one twice in a row, and every one of them in use.
    std::array<int, 3> plays{};
    bool repeats = false;
    std::uint32_t take = 0;
    for (std::uint32_t knock = 0; knock < 300; ++knock) {
        const std::uint32_t next = next_take(knock, take, 3);
        repeats = repeats || next == take || next >= 3;
        take = next;
        ++plays.at(take);
    }
    c.check(!repeats && std::ranges::all_of(plays, [](int n) { return n > 50; }) && next_take(7, 0, 1) == 0,
            std::format("knocks change take every time and use all three ({}, {}, {} of 300)", plays[0],
                        plays[1], plays[2]));
    c.check(impact_gain(kImpactWoodMinDelta) < 0.3f &&
                impact_gain(kImpactSteelMinDelta) < impact_gain(kImpactWoodMinDelta) &&
                impact_gain(2.6f) > impact_gain(1.0f) && impact_gain(100.0f) == kImpactMaxGain,
            std::format("quiet at the thresholds ({:.3f} wood), louder when harder, capped",
                        impact_gain(kImpactWoodMinDelta)));
}

} // namespace

void sounds_tests(Checker& c)
{
    test_rolling_sound(c);
    test_impact_sound(c);
}

} // namespace taw::tests

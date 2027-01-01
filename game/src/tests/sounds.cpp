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

// The rolling loops: what the marble's motion makes of their volume, brightness and rate.
void test_rolling_sound(Checker& c)
{
    kiln::log::info("Taw self test: rolling sounds");
    const auto rolling_at = [](float speed) { return RollingMotion{.travelling = speed, .turning = speed}; };
    for (const RollingSound& sound : {kRollingOnWood, kRollingOnSteel}) {
        const auto at = [&](float speed) { return rolling_mix(sound, rolling_at(speed), 0.0f); };
        c.check(at(0.0f).gain == 0.0f && at(0.5f * kRollingSilentBelow).gain < 0.5f * at(kRollingSilentBelow).gain &&
                    at(100.0f).gain == sound.max_gain && at(100.0f).rate == sound.max_rate,
                "rolling is silent at rest, fades in at a crawl and is capped when fast");
        c.check(at(12.0f).gain > 1.3f * at(8.0f).gain && at(12.0f).cutoff > 1.7f * at(8.0f).cutoff &&
                    at(12.0f).rate > at(8.0f).rate + 0.1f,
                "it gets louder, brighter and faster beyond the push's top speed");
        const auto after = [&](float air) { return rolling_mix(sound, rolling_at(8.0f), air).gain / at(8.0f).gain; };
        c.check(after(0.01f) > 0.98f && after(sound.lingers * 0.5f) > 0.7f && after(sound.lingers) == 0.0f,
                "a skip isn't heard, and in the air it dies away");
        const RollingMix braked = rolling_mix(sound, {.travelling = 8.0f, .turning = 0.0f, .sliding = 8.0f}, 0.0f);
        c.check(braked.rate == sound.min_rate && braked.gain > at(8.0f).gain,
                "its rate follows how fast the marble turns, and sliding makes it louder");
    }
    c.check(rolling_mix(kRollingOnSteel, rolling_at(8.0f), 0.0f).gain < 0.8f * rolling_mix(kRollingOnWood, rolling_at(8.0f), 0.0f).gain,
            "steel is quieter than wood");
    bool now_and_then = true;
    for (std::uint32_t i = 0; i < 100; ++i) {
        const Creak sound = creak(i);
        now_and_then = now_and_then && sound.wait >= 2.0f && sound.wait <= 8.0f && sound.gain <= 1.0f && sound.wait != creak(i + 1).wait;
    }
    c.check(now_and_then, "the wood creaks now and then, never evenly");
    c.check(tie_pulse(0.0f, kRollingTiePulse) > 1.5f && tie_pulse(0.8f, kRollingTiePulse) < 0.75f && tie_pulse(0.0f, 0.0f) == 1.0f,
            "it swells at each tie");
    const glm::vec3 up{0.0f, 1.0f, 0.0f};
    const RollingMotion rolls = rolling_motion({0.0f, 2.0f, -6.0f}, {-12.0f, 8.0f, 0.0f}, up, 0.5f); // hopping and drilling too
    const RollingMotion slides = rolling_motion({0.0f, 0.0f, -6.0f}, {}, up, 0.5f);
    const RollingMotion backspin = rolling_motion({0.0f, 0.0f, -6.0f}, {12.0f, 0.0f, 0.0f}, up, 0.5f);
    c.check(std::abs(rolls.travelling - 6.0f) < 1e-3f && std::abs(rolls.turning - 6.0f) < 1e-3f && rolls.sliding < 1e-3f &&
                slides.turning == 0.0f && std::abs(slides.sliding - 6.0f) < 1e-3f && std::abs(backspin.sliding - 12.0f) < 1e-3f,
            "turning and sliding are told apart: rolling cleanly, landing without spin, and spinning backwards");
}

// The impact knock: rolling, resting, flying and pushing don't knock; a bump and a landing do, louder when harder; one
// impact spread over two steps knocks once; a second impact after the cooldown knocks again; a gentle touch knocks
// on steel but not on wood (per-surface thresholds, G-052).
// A spinner is loudest when an arm points at the marble, whichever way it turns, and fades with distance.
void test_spinner_sound(Checker& c)
{
    kiln::log::info("Taw self test: spinner sounds");
    const Spinner one{.position = {5.0f, 1.0f, 0.0f}, .length = 2.0f, .speed = 90.0f}; // counterclockwise: +X, then -Z
    Spinner back = one;
    back.clockwise = true;
    Spinner two = one;
    two.arms = 2;
    const auto gain = [](const Spinner& spinner, double at, float z = -2.0f) {
        return turning_sound(spinner, at, {5.0f, 1.0f, z}, 0, kSpinnerSwell).gain;
    };
    const float top = gain(one, 1.0);
    const auto is = [&](float value, float share) { return std::abs(value - (share * top)) < 0.01f * top; };
    c.check(is(gain(one, 3.0), 1.0f - kSpinnerSwell) && is(gain(one, 401.0), 1.0f) && is(gain(back, 3.0), 1.0f) &&
                is(gain(back, 1.0), 1.0f - kSpinnerSwell) && is(gain(two, 3.0), 1.0f) &&
                is(gain(two, 2.0), 1.0f - kSpinnerSwell),
            "a spinner swells as an arm passes the marble and is never silent beside it");
    c.check(is(gain(one, 1.0, -1.0f), 1.0f) && is(gain(one, 1.0, -2.0f - kPieceNear), 0.5f) &&
                turning_nearness(one, {5.0f, 1.0f, -10.0f * kPieceNear}) < kPieceInaudible,
            "a spinner is loud within its sweep and silent far away");
}

// Every mover whooshes once a move, loudest halfway, when it is fastest: blocks, and decks as on Insane and on Easy.
void test_whoosh(Checker& c)
{
    kiln::log::info("Taw self test: movers' whooshes");
    constexpr double kDt = 1.0 / 240.0;
    const glm::vec3 deck{2.4f, 0.3f, 2.3f};
    for (const Mover& mover :
         {Mover{.travel = {3.0f, 0.0f, 0.0f}, .period = 2.08f, .dwell = 0.42f, .phase = 0.3f},
          Mover{.travel = {0.0f, 0.9f, 0.0f}, .period = 6.8f, .dwell = 1.2f, .phase = 5.0f},
          Mover{.size = deck, .travel = {3.6f, 0.0f, 0.0f}, .period = 2.0f, .dwell = 0.1f, .phase = 1.7f},
          Mover{.size = deck, .travel = {0.0f, 3.2f, 0.0f}, .period = 8.8f, .dwell = 1.8f, .phase = 2.0f}}) {
        const float fastest = mover_peaks(mover).speed;
        int whooshes = 0;
        bool on_time = true;
        for (int tick = 1; tick <= static_cast<int>(10.0f * mover.period / static_cast<float>(kDt)); ++tick) {
            const double now = tick * kDt;
            const Whoosh sound = whoosh(mover, now, kDt, 3);
            if (sound.starts) {
                ++whooshes;
                const double peak = now + static_cast<double>(sound.peak);
                const glm::vec3 moved = mover_offset(mover, peak + kDt) - mover_offset(mover, peak - kDt);
                on_time = on_time && glm::length(moved) / static_cast<float>(2.0 * kDt) > 0.98f * fastest;
            }
        }
        c.check(whooshes >= 19 && whooshes <= 20 && on_time,
                std::format("a mover whooshes once a move, on time ({} in 20 moves)", whooshes));
    }
}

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
    const glm::vec3 kicked{-6.0f, 0.0f, 0.0f};
    const bool swallowed = !detector.update(rolling, kicked, gravity, kDt);
    detector.rearm();
    c.check(swallowed && detector.update(rolling, kicked, gravity, kDt).has_value(), "a bumper's kick knocks even right after a landing");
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
    // A spinner's steel box posed by its body (here a 2 m box along +X, 0.15 m half-thick, turned a quarter turn about
    // Y at (10, 1, 0)): it now reaches along -Z, so the marble beside its tip there, pushed off it, knocks as a steel beam,
    // and where the box pointed before doesn't.
    const CollisionShape arm{.kind = CollisionShape::Kind::Box,
                             .centre = {1.0f, 0.32f, 0.0f},
                             .half_extents = {1.0f, 0.3f, 0.15f}};
    const glm::quat quarter = glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f});
    std::array spinner{walnut_box(arm, glm::vec3{10.0f, 1.0f, 0.0f}, quarter)};
    spinner[0].steel = true;
    c.check(impact_surface({10.0f + 0.15f + kMarbleRadius, resting, -1.5f}, kMarbleRadius, east, {}, spinner).surface == ImpactSurface::Beam &&
                impact_surface({11.5f, resting, 0.15f + kMarbleRadius + 0.3f}, kMarbleRadius, east, {}, spinner).surface == ImpactSurface::Floor,
            "against a turned spinner box, as a steel beam; where it no longer is, on the floor");
    // A disk of 2 m: landing on it, and rolling against its rim from a lower floor; but not a landing beside it.
    c.check(hits_disk({1.0f, kMarbleRadius, 0.0f}, 2.0f, up) && hits_disk({2.0f + kMarbleRadius, -0.1f, 0.0f}, 2.0f, east) &&
                !hits_disk({2.0f + kMarbleRadius, -0.1f, 0.0f}, 2.0f, up) && !hits_disk({2.7f, kMarbleRadius, 0.0f}, 2.0f, up),
            "a disk is hit on its top and its rim, not beside it");
    c.check(surface(2.0f + touching + 0.3f, resting, -3.0f, up) == ImpactSurface::Floor &&
                surface(2.0f, 1.0f + 0.6f + kMarbleRadius + 0.3f, -3.0f, up) == ImpactSurface::Floor &&
                surface(5.5f + kMarbleRadius + 0.3f, resting, -3.0f, east) == ImpactSurface::Floor &&
                surface(2.0f + touching, resting, -3.0f, glm::vec3{0.0f}) == ImpactSurface::Floor &&
                impact_surface(glm::vec3{2.0f + touching, resting, -3.0f}, kMarbleRadius, east, {}, {}).surface == ImpactSurface::Floor,
            "away from a peg or a block, above a peg, without an impact, or in a level without either, on the floor");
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
}

} // namespace

void sounds_tests(Checker& c)
{
    test_rolling_sound(c);
    test_spinner_sound(c);
    test_whoosh(c);
    test_impact_sound(c);
}

} // namespace taw::tests

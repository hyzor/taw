// Self tests: rails, banks, movers, spinners and pegs.

#include "tests/support.hpp"

#include "level.hpp"
#include "marble.hpp"
#include "wood.hpp"

#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/procgen/rounded_prism.hpp>
#include <kiln/render/mesh.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <cstddef>
#include <cstring>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace taw::tests {
namespace {

// Rails and banked platforms (Step 10.2e): parsing, geometry from the same numbers as collision, the grain turned with
// a rail, and the marble against them: a rail catches a slow marble, a fast one hops it, an angled one turns it aside,
// and a bank pulls it towards its low side as a slope does.
void test_rails_and_banks(Checker& c)
{
    kiln::log::info("Taw self test: rails and banked platforms");
    // A floor (x -15..15, z -5..5) with a straight rail along X and one at 45° on it, and two banked platforms
    // away from it: one along Z (its +X side up) and one along X (its +Z side up).
    constexpr std::string_view kText = "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n"
                                       "[[platform]]\nposition = [0, 0, 0]\nsize = [30, 0.3, 10]\n"
                                       "[[platform]]\nposition = [30, 0, 0]\nsize = [3, 0.3, 8]\nbank = 20\n"
                                       "[[platform]]\nposition = [30, 0, 20]\nsize = [8, 0.3, 3]\nbank = 20\n"
                                       "[[rail]]\nposition = [-8, 0, -3]\nlength = 6\nyaw = 90\n"
                                       "[[rail]]\nposition = [8, 0, -3]\nlength = 6\nheight = 0.2\nwidth = 0.1\n"
                                       "yaw = 45\n";
    auto level = parse_level(kText, "rails.toml");
    const Level* l = c.expect(level, "a level with rails and banked platforms parses");
    if (l == nullptr) {
        return;
    }
    const float bank = glm::radians(20.0f);
    c.check(l->rails.size() == 2 && l->rails[0].height == Rail{}.height && l->rails[0].width == Rail{}.width &&
                std::abs(l->rails[0].yaw - glm::radians(90.0f)) < 1e-6f && l->rails[1].height == 0.2f &&
                l->rails[1].width == 0.1f && l->platforms[0].bank == 0.0f &&
                std::abs(l->platforms[1].bank - bank) < 1e-6f,
            "rails are read with default height and width, yaw and bank in degrees");
    for (const auto& [what, text, expected] :
         {std::tuple{"a bank steeper than 45 degrees", "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\nbank = 50\n",
                     "bad.toml:4:8: 'bank' = 50 is out of range"},
          std::tuple{"a rail taller than the marble",
                     "[[rail]]\nposition = [0, 0, 0]\nlength = 2\nheight = 1.5\n", "'height' = 1.5 is out of range"},
          std::tuple{"a rail without a length", "[[rail]]\nposition = [0, 0, 0]\n", "a [[rail]] is missing 'length'"},
          std::tuple{"a rail with a direction", "[[rail]]\nposition = [0, 0, 0]\nlength = 2\ndirection = \"left\"\n",
                     "unknown key 'direction' in a [[rail]]"}}) {
        const std::string bad = std::string{text} + "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n" +
                                "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
        auto parsed = parse_level(bad, "bad.toml");
        const bool ok = !parsed && parsed.error().find(expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }

    const LevelGeometry g = build_level(*l);
    c.check(g.shapes.size() == 5 && g.shapes[3].walnut && g.shapes[4].walnut && !g.shapes[1].walnut,
            "one collision shape per platform and rail, the rails of walnut");
    // Turned shapes: the rendered pieces lie within the sharp shape's bounds, and reach them but for the rounding
    // (a bevelled corner turned off the axes falls short of the sharp corner by less than its radius).
    bool bounds_ok = true;
    for (std::size_t i = 0; i < g.shapes.size(); ++i) {
        const Bounds sharp = sharp_bounds(g.shapes[i]);
        const Bounds& rendered = g.piece_bounds[i];
        const glm::vec3 slack{g.shapes[i].convex_radius + 1e-4f};
        bounds_ok = bounds_ok && glm::all(glm::greaterThanEqual(rendered.min, sharp.min - 1e-4f)) &&
                    glm::all(glm::lessThanEqual(rendered.max, sharp.max + 1e-4f)) &&
                    glm::all(glm::lessThanEqual(rendered.min, sharp.min + slack)) &&
                    glm::all(glm::greaterThanEqual(rendered.max, sharp.max - slack));
    }
    c.check(bounds_ok, "each turned shape's bounds match its render pieces");
    // The highest point of a piece's vertices (within its bounds: pieces don't overlap here).
    const auto highest = [&](std::size_t shape) {
        glm::vec3 top{0.0f, std::numeric_limits<float>::lowest(), 0.0f};
        for (const kiln::Vertex& v : g.mesh.vertices) {
            if (v.position.y > top.y && glm::all(glm::greaterThanEqual(v.position, g.piece_bounds[shape].min)) &&
                glm::all(glm::lessThanEqual(v.position, g.piece_bounds[shape].max))) {
                top = v.position;
            }
        }
        return top;
    };
    const float rise = 1.5f * std::sin(bank); // half the 3 m width
    c.check(highest(1).x > 31.0f && std::abs(highest(1).y - rise) < 0.01f && highest(2).z > 21.0f &&
                std::abs(highest(2).y - rise) < 0.01f,
            "a positive bank raises the platform's +X side (along Z) or +Z side (along X), about its centre line");
    // Each plank's uv names the sides it shares with a neighbour, and the bank it lies at (wood.frag darkens those
    // grooves, not the platform's outer edges). A lone plank has none.
    auto seamed = parse_level("[start]\nposition = [9, 0, 0]\n[goal]\nposition = [9, 0, 0]\n"
                              "[[platform]]\nposition = [0, 0, 0]\nsize = [1.5, 0.3, 2.0]\nbank = 20\n"
                              "[[platform]]\nposition = [9, 0, 0]\nsize = [0.5, 0.3, 2.0]\n",
                              "seams.toml");
    if (const Level* planks = c.expect(seamed, "a banked platform of three planks parses")) {
        const LevelGeometry s = build_level(*planks);
        const std::size_t plank = kiln::procgen::bevelled_box(glm::vec3{0.25f, 0.15f, 1.0f}, 0.015f).vertices.size();
        // The uv less the seams is the vertex's place on its plank: within its edges, and reaching both.
        const auto painted = [&](std::size_t index, const PlankSeams& seams) {
            if (s.mesh.vertices.size() < (index + 1) * plank) {
                return false;
            }
            glm::vec2 low{2.0f};
            glm::vec2 high{-2.0f};
            for (const kiln::Vertex& v : std::span{s.mesh.vertices}.subspan(index * plank, plank)) {
                low = glm::min(low, v.uv - seam_offset(seams));
                high = glm::max(high, v.uv - seam_offset(seams));
            }
            return glm::all(glm::lessThan(glm::abs(low + 1.0f), glm::vec2{0.01f})) &&
                   glm::all(glm::lessThan(glm::abs(high - 1.0f), glm::vec2{0.01f}));
        };
        const float tilt = glm::radians(20.0f);
        c.check(painted(0, {.across_high = true, .bank = tilt}) &&
                    painted(1, {.across_low = true, .across_high = true, .bank = tilt}) &&
                    painted(2, {.across_low = true, .bank = tilt}) &&
                    std::ranges::all_of(std::span{s.mesh.vertices}.subspan(3 * plank),
                                        [](const kiln::Vertex& v) { return v.uv == glm::vec2{1.0f, 0.0f}; }),
                "planks know their seams and bank; outer edges have none");
    }

    // The 45° rail's -Z end turns towards -X, and its grain turns with it (wood.frag reads the yaw from the uv). Its
    // vertices: within its bounds, above the floor's top face (y = 0), which its bounds' bottom also touches.
    const Bounds& angled = g.piece_bounds[4];
    glm::vec3 far_end{0.0f, 0.0f, std::numeric_limits<float>::max()};
    bool grain_turned = true;
    for (const kiln::Vertex& v : g.mesh.vertices) {
        if (v.position.y > 1e-3f && glm::all(glm::greaterThanEqual(v.position, angled.min)) &&
            glm::all(glm::lessThanEqual(v.position, angled.max))) {
            far_end = v.position.z < far_end.z ? v.position : far_end;
            grain_turned = grain_turned && glm::all(glm::lessThan(
                                               glm::abs(v.uv - glm::vec2{std::cos(glm::radians(45.0f)),
                                                                          std::sin(glm::radians(45.0f))}),
                                               glm::vec2{1e-5f}));
        }
    }
    c.check(far_end.x < 8.0f - 1.5f && grain_turned, "a rail's yaw turns its -Z end towards -X, and its grain with it");
    c.check(std::ranges::all_of(std::span{g.mesh.vertices}.first(100),
                                [](const kiln::Vertex& v) { return v.uv.x > 2.0f || v.uv == glm::vec2{1.0f, 0.0f}; }),
            "pieces on the level's axes keep their grain unturned");

    constexpr float kDt = 1.0f / 240.0f;
    struct Setup {
        kiln::physics::World world;
        kiln::physics::BodyId marble;
    };
    const auto setup = [&](const glm::vec3& centre) -> std::optional<Setup> {
        auto world = kiln::physics::World::create();
        if (!c.expect(world, "physics world created")) {
            return std::nullopt;
        }
        auto body = add_level_body(*world, g);
        if (!c.expect(body, "level body added")) {
            return std::nullopt;
        }
        auto marble = add_marble(*world, centre);
        if (!c.expect(marble, "marble added")) {
            return std::nullopt;
        }
        return Setup{.world = std::move(*world), .marble = *marble};
    };
    // Rolls the marble from `start` (on the floor) towards -Z at `speed` for `seconds`, rolling freely (no release
    // brake, as when the player pushes), and returns where it ends.
    const auto roll = [&](const glm::vec3& start, float speed, float seconds) -> std::optional<glm::vec3> {
        auto s = setup(start + glm::vec3{0.0f, kMarbleRadius, 0.0f});
        if (!s) {
            return std::nullopt;
        }
        const float mass = s->world.mass(s->marble);
        s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, -speed});
        s->world.set_angular_velocity(s->marble, {-speed / kMarbleRadius, 0.0f, 0.0f});
        for (int i = 0; i < static_cast<int>(seconds * 240.0f); ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, false);
            s->world.step(kDt);
        }
        return s->world.position(s->marble);
    };
    // The straight rail's near face is at z = -2.96; the marble touching its top edge has its centre 0.36 m short.
    if (const auto end = roll({-8.0f, 0.0f, 0.0f}, 1.0f, 4.0f)) {
        c.check(end->z > -2.9f && std::abs(end->y - kMarbleRadius) < 0.01f,
                std::format("rolled slowly into a rail, the marble stays on the floor before it (z {:.2f})", end->z));
    }
    if (const auto end = roll({-8.0f, 0.0f, 0.0f}, 5.0f, 1.5f)) {
        c.check(end->z < -3.5f,
                std::format("rolled fast into a rail, the marble hops it (z {:.2f})", end->z));
    }
    // Into the 45° rail (through (8, -3) along (1, 0, 1)), slowly: turned aside along it, towards -X, without crossing.
    if (const auto end = roll({8.0f, 0.0f, 0.0f}, 1.5f, 3.0f)) {
        const float across = (end->z + 3.0f) - (end->x - 8.0f); // > 0 on the marble's side of the rail
        c.check(end->x < 7.5f && across > 0.0f,
                std::format("an angled rail turns the marble aside without letting it over ({:.2f}, {:.2f})", end->x,
                            end->z));
    }
    {
        // Released on the bank's centre line: it rolls towards the low (-X) side as down a 20° slope would, at
        // 5/7 g sin θ (no rolling resistance applied: that is the slope tests' business).
        const glm::vec3 normal = glm::angleAxis(bank, glm::vec3{0.0f, 0.0f, 1.0f}) * glm::vec3{0.0f, 1.0f, 0.0f};
        auto s = setup(glm::vec3{30.0f, 0.0f, 0.0f} + (normal * kMarbleRadius));
        if (s) {
            const auto ray = s->world.cast_ray(glm::vec3{30.0f, 5.0f, 2.0f}, {0.0f, -10.0f, 0.0f});
            c.check(ray && std::abs(ray->point.y) < 1e-3f, "a banked platform's centre line keeps its height");
            constexpr int kTicks = 120; // 0.5 s, still on the bank
            for (int i = 0; i < kTicks; ++i) {
                s->world.step(kDt);
            }
            const glm::vec3 velocity = s->world.linear_velocity(s->marble);
            const float expected = 5.0f / 7.0f * 9.81f * std::sin(bank) * kTicks * kDt;
            c.check(velocity.x < 0.0f && std::abs(glm::length(velocity) - expected) < 0.05f * expected,
                    std::format("on a 20° bank the marble rolls to the low side at {:.3f} m/s after 0.5 s "
                                "(expected {:.3f})", glm::length(velocity), expected));
        }
    }
}

// Movers (Step 10.2b): parsing, the motion function, geometry, and a marble riding one as the game ticks it.
void test_movers(Checker& c)
{
    kiln::log::info("Taw self test: movers");
    // A shuttle 4 m along -Z: period 6 s, dwell 1 s, so each leg takes 2 s.
    constexpr std::string_view kMoverLevel = "[[platform]]\nposition = [0, 0, 0]\nsize = [3, 0.3, 3]\n"
                                             "[[mover]]\nposition = [0, 0, -3]\nsize = [2, 0.3, 2]\n"
                                             "travel = [0, 0, -4]\nperiod = 6\ndwell = 1\n"
                                             "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
    auto level = parse_level(kMoverLevel, "mover.toml");
    if (!c.expect(level, "a level with a mover parses")) {
        return;
    }
    c.check(level->movers.size() == 1, "it has one mover");
    if (level->movers.size() != 1) {
        return;
    }
    const Mover& m = level->movers.front();
    const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-5f; };
    c.check(near(mover_offset(m, 0.0), glm::vec3{0.0f}) && near(mover_offset(m, 1.0), glm::vec3{0.0f}) &&
                near(mover_offset(m, 2.0), {0.0f, 0.0f, -2.0f}) && near(mover_offset(m, 3.0), {0.0f, 0.0f, -4.0f}) &&
                near(mover_offset(m, 4.0), {0.0f, 0.0f, -4.0f}) && near(mover_offset(m, 5.0), {0.0f, 0.0f, -2.0f}) &&
                near(mover_offset(m, 6.0), glm::vec3{0.0f}),
            "a mover dwells at its start, eases out (halfway at mid-leg), dwells at the end, and comes back");
    c.check(near(mover_offset(m, 600.0 + 2.0), mover_offset(m, 2.0)) && near(mover_offset(m, -4.0), mover_offset(m, 2.0)),
            "its motion repeats every period, for negative times too");
    Mover shifted = m;
    shifted.phase = 3.0f;
    c.check(near(mover_offset(shifted, 0.0), mover_offset(m, 3.0)), "phase advances the cycle");
    const MoverPeaks peaks = mover_peaks(m);
    c.check(std::abs(peaks.speed - 3.0f) < 1e-5f && std::abs(peaks.acceleration - 6.0f) < 1e-5f,
            "peak speed and acceleration of a smoothstep leg: 1.5 and 6 x travel / time (squared)");
    c.check(!parse_level("[[platform]]\nposition = [0, 0, 0]\nsize = [3, 0.3, 3]\n[[mover]]\nposition = [0, 0, -3]\n"
                         "size = [2, 0.3, 2]\ntravel = [0, 0, -4]\nperiod = 2\ndwell = 0.9\n"
                         "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n",
                         "short.toml"),
            "a dwell leaving less than a quarter second of travel is rejected");

    const LevelGeometry geometry = build_level(*level);
    c.check(geometry.movers.size() == 1 && geometry.shapes.size() == 1 &&
                near(geometry.movers.front().shape.half_extents, {1.0f, 0.15f, 1.0f}) &&
                near(geometry.movers.front().shape.centre, {0.0f, -0.15f, 0.0f}),
            "a mover is its own geometry, not part of the static body: a box under its top face at its origin");
    c.check(geometry.bounds.min.z < -7.9f, "the level's bounds cover the mover's whole travel");

    // The marble resting on the shuttle, ticked like the game (rolling resistance and brake, move, step), rides a whole
    // cycle without rolling off, and moves with it. Peak acceleration 6 m/s² is beyond what the grip holds (4.5), so
    // this one is gentler: 3 m in 2.5 s legs (2.9 m/s²).
    Mover ride = m;
    ride.travel = {0.0f, 0.0f, -3.0f};
    ride.period = 7.0f;
    auto world = kiln::physics::World::create();
    if (!c.expect(world, "physics world created")) {
        return;
    }
    auto shuttle = add_mover_body(*world, ride, geometry.movers.front());
    auto marble = shuttle ? add_marble(*world, ride.position + glm::vec3{0.0f, kMarbleRadius, 0.0f})
                          : std::expected<kiln::physics::BodyId, std::string>{std::unexpected("no shuttle")};
    if (!c.expect(shuttle, "shuttle body added") || !c.expect(marble, "marble added on it")) {
        return;
    }
    const float mass = world->mass(*marble);
    constexpr double kDt = 1.0 / 240.0;
    float worst_drift = 0.0f;
    float worst_relative_speed = 0.0f;
    bool grounded = true;
    for (int i = 0; i < 7 * 240; ++i) {
        apply_rolling_resistance(*world, *marble, mass, static_cast<float>(kDt), true);
        world->move_kinematic(*shuttle, ride.position + mover_offset(ride, static_cast<double>(i + 1) * kDt),
                              glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, static_cast<float>(kDt));
        world->step(static_cast<float>(kDt));
        const glm::vec3 offset = world->position(*marble) - world->position(*shuttle);
        worst_drift = std::max(worst_drift, glm::length(glm::vec2{offset.x, offset.z}));
        worst_relative_speed = std::max(
            worst_relative_speed, glm::length(world->linear_velocity(*marble) - world->linear_velocity(*shuttle)));
        grounded = grounded && ground_contact(*world, *marble).has_value();
    }
    c.check(grounded && worst_drift < 0.25f,
            std::format("the released marble rides a shuttle's whole cycle on it (drifts {:.3f} m at most)",
                        worst_drift));
    c.check(worst_relative_speed < 0.3f,
            std::format("and moves with it ({:.3f} m/s relative at most)", worst_relative_speed));
    const auto contact = ground_contact(*world, *marble);
    c.check(contact && contact->moving, "the ground contact reports a moving surface");
}

// Spinners (Step 10.2c): parsing, the motion function, geometry, and a marble swept off its spot by one.
void test_spinners(Checker& c)
{
    kiln::log::info("Taw self test: spinners");
    // Two arms of 2 m at 60 degrees/s: a quarter turn in 1.5 s, a pass every 3 s.
    constexpr std::string_view kSpinnerLevel = "[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n"
                                               "[[spinner]]\nposition = [0, 0, 0]\nlength = 2\nspeed = 60\narms = 2\n"
                                               "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n";
    auto level = parse_level(kSpinnerLevel, "spinner.toml");
    if (!c.expect(level, "a level with a spinner parses")) {
        return;
    }
    c.check(level->spinners.size() == 1 && level->spinners.front().arms == 2, "it has one two-armed spinner");
    if (level->spinners.size() != 1) {
        return;
    }
    const Spinner& s = level->spinners.front();
    // Its cherry arm knocks as plain wood, its walnut hub in walnut.
    const LevelGeometry built = build_level(*level);
    c.check(built.spinners.size() == 1 && built.spinners.front().shapes.size() == 2 &&
                !built.spinners.front().shapes.front().walnut && built.spinners.front().shapes.back().walnut,
            "a spinner's arm is plain wood for impact sounds, its hub walnut");
    const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-4f; };
    const glm::vec3 arm{1.0f, 0.0f, 0.0f};
    c.check(near(spinner_rotation(s, 0.0) * arm, arm) && near(spinner_rotation(s, 1.5) * arm, {0.0f, 0.0f, -1.0f}),
            "a spinner starts along +X and turns counterclockwise seen from above (+X towards -Z)");
    auto clockwise = parse_level(std::string{kSpinnerLevel}.replace(kSpinnerLevel.find("arms = 2"), 8,
                                                                    "arms = 2\ndirection = \"clockwise\"\nangle = 90"),
                                 "clockwise.toml");
    c.check(clockwise && clockwise->spinners.size() == 1 && clockwise->spinners.front().clockwise &&
                near(spinner_rotation(clockwise->spinners.front(), 0.0) * arm, {0.0f, 0.0f, -1.0f}) &&
                near(spinner_rotation(clockwise->spinners.front(), 1.5) * arm, arm),
            "angle sets where it starts, direction = \"clockwise\" turns it the other way");
    // Across the 720 degree wrap (12 s at 60 degrees/s) and after a long run, consecutive ticks stay close as
    // quaternions, not just as rotations: no sign flip that the physics would read as a whole extra turn.
    constexpr double kDt = 1.0 / 240.0;
    bool continuous = true;
    for (const double t : {12.0, 24.0, 3600.0 * 12.0}) {
        continuous = continuous && glm::dot(spinner_rotation(s, t - kDt), spinner_rotation(s, t)) > 0.99f;
    }
    c.check(continuous, "its rotation is continuous over the wrap, also after hours");
    const SpinnerPeaks peaks = spinner_peaks(s);
    c.check(std::abs(peaks.tip_speed - (glm::radians(60.0f) * 2.0f)) < 1e-4f &&
                std::abs(peaks.pass_interval - 3.0f) < 1e-4f,
            std::format("tip speed {:.2f} m/s, a pass every {:.1f} s", peaks.tip_speed, peaks.pass_interval));
    const auto rejected = [](std::string_view spinner) {
        const std::string text = std::format("[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n[[spinner]]\n{}"
                                             "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n",
                                             spinner);
        return !parse_level(text, "bad.toml").has_value();
    };
    c.check(rejected("position = [0, 0, 0]\nlength = 2\nspeed = 1\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = 60\narms = 3\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = 60\narms = 1.5\n") &&
                rejected("position = [0, 0, 0]\nlength = 0.5\nwidth = 1\nspeed = 60\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = -60\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = 60\ndirection = \"left\"\n") &&
                rejected("position = [0, 0, 0]\nspeed = 60\n"),
            "a spinner too slow to read, with a negative speed or an unknown direction, with 3 or 1.5 arms, wider "
            "than long, or without a length is rejected");

    const LevelGeometry geometry = build_level(*level);
    c.check(geometry.spinners.size() == 1 && geometry.spinners.front().shapes.size() == 2 &&
                geometry.shapes.size() == 1,
            "a spinner is its own geometry (arm and hub), not part of the static body");
    if (geometry.spinners.size() != 1 || geometry.spinners.front().shapes.size() != 2) {
        return;
    }
    const CollisionShape& arm_shape = geometry.spinners.front().shapes.front();
    c.check(near(arm_shape.half_extents, {2.0f, s.height * 0.5f, s.width * 0.5f}) &&
                std::abs((arm_shape.centre.y - arm_shape.half_extents.y) - kSpinnerClearance) < 1e-5f &&
                arm_shape.centre.y + arm_shape.half_extents.y > kMarbleRadius,
            "two arms make one bar through the axis, clear of the surface and above the marble's centre");

    // A marble resting in the arm's path, ticked like the game (rolling resistance and brake, move, step), is swept
    // along: it ends up moving away, and never ends up inside or on top of the arm.
    auto world = kiln::physics::World::create();
    if (!c.expect(world, "physics world created")) {
        return;
    }
    const glm::vec3 rest{1.5f * std::numbers::sqrt2_v<float> / 2.0f, kMarbleRadius,
                         -1.5f * std::numbers::sqrt2_v<float> / 2.0f}; // 45 degrees round, 1.5 m out
    auto floor = add_level_body(*world, geometry);
    auto spinner = floor ? add_spinner_body(*world, s, geometry.spinners.front())
                         : std::expected<kiln::physics::BodyId, std::string>{std::unexpected("no floor")};
    auto marble = spinner ? add_marble(*world, rest)
                          : std::expected<kiln::physics::BodyId, std::string>{std::unexpected("no spinner")};
    if (!c.expect(floor, "floor added") || !c.expect(spinner, "spinner body added") ||
        !c.expect(marble, "marble added in its path")) {
        return;
    }
    const float mass = world->mass(*marble);
    float fastest = 0.0f;
    float highest = 0.0f;
    for (int i = 0; i < 2 * 240; ++i) {
        apply_rolling_resistance(*world, *marble, mass, static_cast<float>(kDt), true);
        world->move_kinematic(*spinner, s.position, spinner_rotation(s, static_cast<double>(i + 1) * kDt),
                              static_cast<float>(kDt));
        world->step(static_cast<float>(kDt));
        fastest = std::max(fastest, glm::length(world->linear_velocity(*marble)));
        highest = std::max(highest, world->position(*marble).y);
    }
    const glm::vec3 end = world->position(*marble);
    c.check(fastest > 1.0f && glm::length(end - rest) > 0.5f,
            std::format("the arm sweeps a resting marble along (up to {:.2f} m/s, {:.2f} m from its spot)", fastest,
                        glm::length(end - rest)));
    c.check(highest < kMarbleRadius + 0.1f,
            std::format("it is pushed, not lifted onto the arm (centre at most {:.3f} m up)", highest));
}

// Pegs (Step 10.2d): parsing with defaults and rejection, the mesh and the collision cylinder from the same numbers,
// a separate steel body, and steel's livelier bounce: a marble dropped onto a peg's cap rebounds with steel's
// restitution, onto wood with wood's, measured as the rebound over the impact speed.
void test_pegs(Checker& c)
{
    kiln::log::info("Taw self test: steel pegs");
    constexpr std::string_view kPegLevel = "[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n"
                                           "[[peg]]\nposition = [1, 0, -1]\n"
                                           "[[peg]]\nposition = [-2, 0, 2]\nradius = 0.6\nheight = 0.4\n"
                                           "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n";
    auto level = parse_level(kPegLevel, "pegs.toml");
    if (!c.expect(level, "a level with pegs parses")) {
        return;
    }
    c.check(level->pegs.size() == 2 && level->pegs[0].radius == Peg{}.radius && level->pegs[0].height == Peg{}.height &&
                level->pegs[1].radius == 0.6f && level->pegs[1].height == 0.4f,
            "pegs are read, with a default radius and height");
    const auto rejected = [](std::string_view peg) {
        const std::string text = std::format("[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n[[peg]]\n{}"
                                             "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n",
                                             peg);
        return !parse_level(text, "bad.toml").has_value();
    };
    c.check(rejected("radius = 0.2\n") && rejected("position = [0, 0, 0]\nradius = 0.01\n") &&
                rejected("position = [0, 0, 0]\nheight = 0.05\n") && rejected("position = [0, 0, 0]\nwidth = 1\n"),
            "a peg without a position, too thin, too short or with an unknown key is rejected");

    const LevelGeometry geometry = build_level(*level);
    c.check(geometry.pegs.size() == 2 && geometry.shapes.size() == 1,
            "pegs are their own geometry, not part of the wooden body");
    if (geometry.pegs.size() != 2) {
        return;
    }
    bool agree = true;
    for (std::size_t i = 0; i < geometry.pegs.size(); ++i) {
        const Peg& peg = level->pegs[i];
        const PegGeometry& g = geometry.pegs[i];
        Bounds rendered = kEmptyBounds;
        for (const kiln::Vertex& v : g.mesh.vertices) {
            rendered.min = glm::min(rendered.min, v.position + peg.position);
            rendered.max = glm::max(rendered.max, v.position + peg.position);
        }
        const glm::vec3 half{g.shape.radius, g.shape.half_height, g.shape.radius};
        agree = agree && g.shape.kind == CollisionShape::Kind::Cylinder && std::abs(g.shape.radius - peg.radius) < 1e-6f &&
                std::abs(g.shape.convex_radius - kPegRimRadius) < 1e-6f &&
                std::abs((2.0f * g.shape.half_height) - peg.height) < 1e-6f &&
                glm::all(glm::lessThan(glm::abs(rendered.min - (g.shape.centre - half)), glm::vec3{1e-4f})) &&
                glm::all(glm::lessThan(glm::abs(rendered.max - (g.shape.centre + half)), glm::vec3{1e-4f})) &&
                std::abs(rendered.min.y - peg.position.y) < 1e-5f;
    }
    c.check(agree, "each peg's mesh and collision cylinder agree, standing on its position");
    c.check(geometry.bounds.max.y >= 0.6f - 1e-4f, "the level's bounds include the pegs");

    // Drops onto a 0.6 m peg's cap and onto the bare wooden floor, from 0.8 m, at the game's tick.
    constexpr float kDt = 1.0f / 240.0f;
    const auto rebound = [&](bool onto_peg) -> std::optional<float> {
        auto world = kiln::physics::World::create();
        if (!world) {
            return std::nullopt;
        }
        auto floor = add_level_body(*world, geometry);
        auto pegs = add_peg_body(*world, geometry);
        if (!floor || !pegs || !pegs->has_value()) {
            return std::nullopt;
        }
        const glm::vec3 surface = onto_peg ? glm::vec3{-2.0f, 0.4f, 2.0f} : glm::vec3{2.0f, 0.0f, 2.0f};
        auto marble = add_marble(*world, surface + glm::vec3{0.0f, kMarbleRadius + 0.8f, 0.0f});
        if (!marble) {
            return std::nullopt;
        }
        float impact = 0.0f;
        float up = 0.0f;
        for (int i = 0; i < 240; ++i) {
            const float before = world->linear_velocity(*marble).y;
            world->step(static_cast<float>(kDt));
            const float after = world->linear_velocity(*marble).y;
            if (before < 0.0f && after > 0.0f && impact == 0.0f) {
                impact = -before;
                up = after;
            }
        }
        return impact > 0.0f ? std::optional{up / impact} : std::nullopt;
    };
    const std::optional<float> steel = rebound(true);
    const std::optional<float> wood = rebound(false);
    if (!steel || !wood) {
        c.check(false, "marble dropped onto steel and onto wood, and both bounce");
        return;
    }
    kiln::log::info("         rebound over impact speed: steel {:.3f}, wood {:.3f}", *steel, *wood);
    c.check(std::abs(*steel - kSteelMaterial.restitution) < 0.05f &&
                std::abs(*wood - std::max(kWoodMaterial.restitution, kGlassMaterial.restitution)) < 0.05f,
            "the marble bounces off steel with steel's restitution, off wood with wood's");
}

} // namespace

void pieces_tests(Checker& c)
{
    test_rails_and_banks(c);
    test_movers(c);
    test_spinners(c);
    test_pegs(c);
}

} // namespace taw::tests

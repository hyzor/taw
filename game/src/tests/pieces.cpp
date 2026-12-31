// Self tests: rails, banks, movers, spinners and pegs.

#include "tests/support.hpp"

#include "bumper.hpp"
#include "level.hpp"
#include "marble.hpp"
#include "wire_rail.hpp"

#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>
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
#include <string>
#include <string_view>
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

// Pegs (Step 10.2d): parsing with defaults, the mesh and the collision cylinder from the same numbers,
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

// A marble rolled straight across a turning disk is swept aside by the disk's drag.
void test_disk_drag(Checker& c)
{
    kiln::log::info("Taw self test: a turning disk's drag");
    const Spinner disk{.length = 2.4f, .speed = 80.0f, .arms = 0};
    Level level;
    level.spinners.push_back(disk);
    const LevelGeometry geometry = build_level(level);
    constexpr float kDt = 1.0f / 240.0f;
    const auto swept = [&](float strength) -> float { // metres aside where it leaves the disk; -1: it didn't
        auto world = kiln::physics::World::create();
        if (!world) {
            return -1.0f;
        }
        const auto body = add_spinner_body(*world, disk, geometry.spinners[0]);
        const auto marble = add_marble(*world, {-2.3f, kMarbleRadius, 0.0f});
        if (!body || !marble) {
            return -1.0f;
        }
        world->set_linear_velocity(*marble, {4.0f, 0.0f, 0.0f});
        world->set_angular_velocity(*marble, {0.0f, 0.0f, -4.0f / kMarbleRadius});
        const float mass = world->mass(*marble);
        for (int tick = 1; tick <= 5 * 240; ++tick) {
            apply_rolling_resistance(*world, *marble, mass, kDt, false);
            drag_round(*world, *marble, kDt, strength);
            world->move_kinematic(*body, disk.position, spinner_rotation(disk, static_cast<double>(tick) * static_cast<double>(kDt)), kDt);
            world->step(kDt);
            const glm::vec3 at = world->position(*marble);
            if (glm::length(glm::vec2{at.x, at.z}) > disk.length) {
                return std::abs(at.z);
            }
        }
        return -1.0f;
    };
    const float plain = swept(0.0f);
    const float dragged = swept(1.0f);
    c.check(plain >= 0.0f && dragged > plain + 0.5f,
            std::format("a disk sweeps a marble rolling across it aside ({:.2f} m; {:.2f} m without its drag)", dragged, plain));
}

// Bumpers (PLAN Step 21): read, written and built as the numbers say, and what they do to a marble: thrown straight away at the
// kick's speed however fast it came, still rolling at that speed later; not from the top; and never faster and faster.
void test_bumpers(Checker& c)
{
    kiln::log::info("Taw self test: bumpers");
    constexpr std::string_view kBumpers = "[[platform]]\nposition = [0, 0, 0]\nsize = [24, 0.3, 24]\n"
                                          "[[bumper]]\nposition = [0, 0, 0]\n"
                                          "[[bumper]]\nposition = [2.4, 0, 0]\nradius = 0.5\nkick = 7\n"
                                          "[start]\nposition = [0, 0, 9]\n[goal]\nposition = [0, 0, 9]\n";
    auto level = parse_level(kBumpers, "bumpers.toml");
    if (!c.expect(level, "a level with bumpers parses")) {
        return;
    }
    const auto again = parse_level(serialize_level(*level, ""), "again.toml");
    c.check(level->bumpers.size() == 2 && level->bumpers[0].kick == Bumper{}.kick && level->bumpers[1].radius == 0.5f &&
                again && again->bumpers.size() == 2 && again->bumpers[1].kick == 7.0f && again->bumpers[1].radius == 0.5f &&
                again->bumpers[1].position == level->bumpers[1].position,
            "bumpers are read, with a default radius and kick, and written back the same");

    Level fewer = *level;
    fewer.bumpers.pop_back();
    const std::int64_t counted = level_pieces(*level) - level_pieces(fewer);
    const BumperGeometry built = build_bumper(level->bumpers[0]);
    std::int64_t vertices = 0;
    std::int64_t indices = 0;
    for (const kiln::MeshData* part : {&built.black, &built.brass, &built.ring, &built.lamp}) {
        vertices += static_cast<std::int64_t>(part->vertices.size());
        indices += static_cast<std::int64_t>(part->indices.size());
    }
    c.check(vertices <= counted * kPieceVertices && indices <= counted * kPieceIndices,
            std::format("a bumper's mesh fits what a level counts for it ({} vertices, {} indices, {} pieces)", vertices, indices, counted));

    constexpr float kDt = 1.0f / 240.0f;
    struct Run {
        glm::vec3 thrown{0.0f}; // right after the first kick
        glm::vec3 later{0.0f};  // half a second after it
        float fastest = 0.0f;
        float highest = 0.0f; // its centre
        int kicks = 0;
    };
    const auto roll = [&](std::size_t bumpers, const glm::vec3& from, const glm::vec3& velocity, int ticks) -> std::optional<Run> {
        Level some = *level;
        some.bumpers.resize(bumpers);
        const LevelGeometry geometry = build_level(some);
        auto world = kiln::physics::World::create();
        if (!world || !add_level_body(*world, geometry) || !add_bumper_body(*world, geometry)) {
            return std::nullopt;
        }
        auto marble = add_marble(*world, from);
        if (!marble) {
            return std::nullopt;
        }
        world->set_linear_velocity(*marble, velocity);
        world->set_angular_velocity(*marble, {velocity.z / kMarbleRadius, 0.0f, -velocity.x / kMarbleRadius});
        Run run;
        int since = 0;
        for (int i = 0; i < ticks; ++i) {
            const glm::vec3 before = world->linear_velocity(*marble);
            world->step(kDt);
            const bool kicked = kick_off_bumpers(*world, *marble, before, some.bumpers).has_value();
            const glm::vec3 now = world->linear_velocity(*marble);
            if (kicked && run.kicks++ == 0) {
                run.thrown = now;
            }
            since += run.kicks > 0 ? 1 : 0;
            if (since == 120) {
                run.later = now;
            }
            run.highest = std::max(run.highest, world->position(*marble).y);
            run.fastest = std::max(run.fastest, glm::length(glm::vec2{now.x, now.z}));
        }
        return run;
    };
    const float kick = Bumper{}.kick;
    const glm::vec3 before_it{0.0f, kMarbleRadius, 2.0f};
    const auto slow = roll(1, before_it, {0.0f, 0.0f, -1.0f}, 480);
    const auto fast = roll(1, before_it, {0.0f, 0.0f, -7.0f}, 240);
    // Down its middle onto the top; and between the two, 1.45 m apart, for ten seconds.
    const auto on_top = roll(1, {0.0f, kBumperHeight + kMarbleRadius + 0.4f, 0.0f}, glm::vec3{0.0f}, 240);
    const auto between = roll(2, {1.2f, kMarbleRadius, 0.0f}, {2.0f, 0.0f, 0.0f}, 2400);
    if (!slow || !fast || !on_top || !between) {
        c.check(false, "a marble rolls at bumpers");
        return;
    }
    kiln::log::info("         thrown at {:.2f} and {:.2f} m/s, then {:.2f} and {:.2f}; between two: {} kicks, {:.2f} m/s and {:.3f} m up at most",
                    slow->thrown.z, fast->thrown.z, slow->later.z, fast->later.z, between->kicks, between->fastest, between->highest);
    const auto straight = [&](const Run& run) {
        return run.kicks == 1 && std::abs(run.thrown.z - kick) < 0.05f && std::abs(run.thrown.x) < 0.05f &&
               run.thrown.y < 0.05f && run.later.z > 0.9f * kick;
    };
    c.check(straight(*slow) && straight(*fast), "a slow and a fast marble leave a bumper at its kick, once, and keep rolling so");
    c.check(on_top->kicks == 0, "its top kicks nothing");
    c.check(between->kicks > 20 && between->fastest < (kBumperMostKicks * 7.0f) + 0.1f && between->highest < kMarbleRadius + 0.05f,
            "back and forth between two bumpers it gets no faster and never climbs them");
}

// Each piece's own limits, one case apiece: a value the piece can't take is an error, not a broken course.
// Halfpipes (PLAN 17.4): the planks lie where the keys say, whichever way the pipe runs, and a marble rolls down one
// smoothly: it swings between the walls without leaving them, and gains the speed the drop gives.
void test_halfpipes(Checker& c)
{
    kiln::log::info("Taw self test: halfpipes");
    constexpr float kLength = 20.0f;
    constexpr float kDrop = 5.0f;
    constexpr float kRadius = 3.0f;
    constexpr std::array<std::pair<std::string_view, glm::vec3>, 4> kWays{
        {{"forward", {0, 0, -1}}, {"back", {0, 0, 1}}, {"left", {-1, 0, 0}}, {"right", {1, 0, 0}}}};
    for (const auto& [name, way] : kWays) {
        auto level = parse_level(std::format("[start]\nposition = [0, 9, 0]\n[goal]\nposition = [0, 9, 0]\n"
                                             "[[platform]]\nposition = [0, 9, 0]\nsize = [1, 0.3, 1]\n"
                                             "[[halfpipe]]\nposition = [0, 0, 0]\nradius = {}\nlength = {}\ndrop = {}\n"
                                             "from = -80\nto = 45\ndirection = \"{}\"\n",
                                             kRadius, kLength, kDrop, name),
                                 "halfpipe.toml");
        const Level* l = c.expect(level, "a level with a halfpipe parses");
        auto world = kiln::physics::World::create();
        if (l == nullptr || !c.expect(world, "physics world created")) {
            return;
        }
        auto body = add_level_body(*world, build_level(*l));
        if (!c.expect(body, "level body added")) {
            return;
        }
        const glm::vec3 right = glm::cross(way, glm::vec3{0, 1, 0});
        const glm::vec3 down = glm::normalize((way * kLength) - glm::vec3{0, kDrop, 0});
        auto marble = add_marble(*world, (down * 1.0f) + (glm::cross(right, down) * kMarbleRadius) + (right * 0.01f));
        if (!c.expect(marble, "marble added")) {
            return;
        }
        // The surface under a level point `along` the pipe and `aside` to its right, 2 m up.
        const auto height = [&](float along, float aside) -> std::optional<float> {
            const glm::vec3 from = (way * along) + (right * aside) + glm::vec3{0, 2, 0};
            const auto hit = world->cast_ray(from, glm::vec3{0, -12, 0}, *marble);
            return hit ? std::optional{from.y - hit->distance} : std::nullopt;
        };
        const auto top = height(0.1f, 0.0f);
        const auto end = height(kLength - 0.1f, 0.0f);
        // At 45 degrees the right wall ends (2.12 m out); the left one goes on up.
        c.check(top && std::abs(*top + 0.025f) < 0.02f && end && std::abs(*end - 0.025f + kDrop) < 0.02f &&
                    height(10.0f, 2.0f) && !height(10.0f, 2.5f) && height(10.0f, -2.5f),
                std::format("a halfpipe running {} falls by its drop and ends its right wall at 'to'", name));

        world->set_linear_velocity(*marble, (down * 4.0f) - (right * 2.0f));
        world->set_angular_velocity(*marble, glm::cross(glm::vec3{0, 1, 0}, (down * 4.0f) - (right * 2.0f)) / kMarbleRadius);
        bool on_wood = true;
        float highest = 0.0f;
        for (int tick = 0; tick < 240 * 4; ++tick) {
            const glm::vec3 position = world->position(*marble);
            if (glm::dot(position, way) > kLength - 1.0f) {
                break;
            }
            on_wood = on_wood && (tick < 24 || ground_contact(*world, *marble, 0.03f).has_value());
            highest = std::max(highest, -glm::dot(position, right));
            world->step(1.0f / 240.0f);
        }
        const float speed = glm::length(world->linear_velocity(*marble));
        // Rolling without loss from 4.5 m/s down 4.5 m: 9.1 m/s.
        c.check(on_wood && highest > 0.8f && speed > 8.0f && speed < 9.3f,
                std::format("a marble swings down it and gains its drop's speed ({:.1f} m/s)", speed));
    }
}

void test_piece_limits(Checker& c)
{
    kiln::log::info("Taw self test: the pieces' limits");
    const auto rejected = [](std::string_view piece) {
        return !parse_level(std::format("[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n{}"
                                        "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n", piece),
                            "limits.toml")
                    .has_value();
    };
    c.check(!rejected("") && rejected("bank = 50\n") &&
                rejected("[[halfpipe]]\nposition = [0, 0, -4]\nradius = 3\nlength = 4\ndrop = 0\nfrom = 20\nto = 20\n") &&
                rejected("[[rail]]\nposition = [0, 0, 0]\nlength = 2\nheight = 1.5\n") &&
                rejected("[[rail]]\nposition = [0, 0, 0]\nlength = 1\nheight = 0.05\nrise = 1.5\n") &&
                rejected("[[mover]]\nposition = [0, 0, -3]\nsize = [2, 0.3, 2]\ntravel = [0, 0, -4]\nperiod = 2\n"
                         "dwell = 0.9\n") &&
                rejected("[[spinner]]\nposition = [0, 0, 0]\nlength = 2\nspeed = 60\narms = 3\n") &&
                rejected("[[peg]]\nposition = [0, 0, 0]\nradius = 0.01\n"),
            "too steep a bank, a halfpipe of no width, too high or too steep a rail, too short a mover's leg, a third arm and too thin "
            "a peg are rejected");
}

// Curved track (PLAN 15.4c): an S of two bends ends where it should, a hill is level at its ends, both read back from
// their file, and their boards' tops lie on the curve.
void test_curves(Checker& c)
{
    auto level = parse_level("[[platform]]\nposition = [0, 0, 1]\nsize = [3, 0.3, 2]\n"
                             "[start]\nposition = [0, 0, 1]\n[goal]\nposition = [0, 0, 1]\n"
                             "[[bend]]\nposition = [0, 0, 0]\nradius = 6\nangle = 60\nwidth = 3\n"
                             "[[bend]]\nposition = [-20, 0, 0]\nradius = 6\nangle = -180\nwidth = 3\ndrop = 2\nbank = 20\n"
                             "[[rail]]\nposition = [-40, 1, 0]\nlength = 4\nheight = 0.5\nrise = 2\n"
                             "[[hill]]\nposition = [20, 0, 0]\nwidth = 3\nlength = 8\nrise = 1\ndirection = \"left\"\n",
                             "curves");
    if (!c.expect(level, "a level with a bend and a hill parses")) {
        return;
    }
    const BendPlace half = bend_place(level->bends[0], 60.0f);
    const BendPlace end = bend_place({.position = half.position, .radius = 6.0f, .angle = -60.0f, .width = 3.0f, .yaw = half.yaw}, -60.0f);
    c.check(close(end.position, {6.0f, 0.0f, -10.3923f}, 1e-3f) && std::abs(end.yaw) < 1e-3f, "two bends make an S");
    const std::string text = serialize_level(*level, "");
    const auto read = parse_level(text, "curves again");
    c.check(read && serialize_level(*read, "") == text, "a bend and a hill read back as written");
    const LevelGeometry geometry = build_level(*level);
    Bounds hill = kEmptyBounds;
    Bounds falling = kEmptyBounds; // the falling bend
    Bounds rail = kEmptyBounds;
    int bend_boards = 0;
    bool bend_level = true;
    const auto grow = [](Bounds& bounds, const Bounds& piece) {
        bounds = {.min = glm::min(bounds.min, piece.min), .max = glm::max(bounds.max, piece.max)};
    };
    for (const Bounds& piece : geometry.piece_bounds) {
        if (piece.max.x > 10.0f) {
            grow(hill, piece);
        } else if (piece.max.x < -36.0f) {
            grow(rail, piece);
        } else if (piece.max.x < -10.0f) {
            grow(falling, piece);
        } else if (piece.max.z < 1.0f) { // not the platform
            ++bend_boards;
            bend_level = bend_level && std::abs(piece.max.y) < 1e-3f;
        }
    }
    c.check(bend_boards > 5 && bend_level && std::abs(hill.max.y - 1.0f) < 0.02f && std::abs(hill.min.x - 12.0f) < 0.01f &&
                std::abs(hill.max.x - 20.0f) < 0.01f,
            "a bend is level and a hill as high and long as it says");
    // The falling bend is level across at its ends, and its outside is up halfway round.
    const Bend& down = level->bends[1];
    const float up = 1.5f * std::tan(glm::radians(20.0f)); // half its width
    c.check(close(bend_place(down, -180.0f, 1.5f).position, {-33.5f, -2.0f, 0.0f}, 1e-3f) &&
                close(bend_place(down, -90.0f, 1.5f).position, {-26.0f, -1.0f + up, -7.5f}, 1e-3f) &&
                close(bend_place(down, -90.0f, -1.5f).position, {-26.0f, -1.0f - up, -4.5f}, 1e-3f) &&
                close(nearest_on_bend(down, {-31.0f, 5.0f, -5.0f}), bend_place(down, -135.0f, 1.071f).position, 0.02f) &&
                falling.min.y < -2.29f && falling.max.y > 0.1f && falling.max.y < up,
            "a bend falls evenly and is banked between its ends");
    c.check(std::abs(rail.min.y) < 0.02f && std::abs(rail.max.y - 2.5f) < 0.02f && std::abs(rail.max.z - 2.0f) < 1e-3f,
            "a rail follows a slope, upright at its ends");
}

constexpr std::string_view kNewTrack = "[[platform]]\nposition = [0, 0, 1]\nsize = [3, 0.3, 2]\n"
                                       "[start]\nposition = [0, 0, 1]\n[goal]\nposition = [0, 0, 1]\n";

// How a marble let go on a level's still parts ends, after `seconds` of the push `steer` gives where it is.
struct Rolled {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
};
template <typename Watch>
std::optional<Rolled> roll(Checker& c, const Level& level, const glm::vec3& from, const glm::vec3& velocity, float seconds,
                           const auto& steer, const Watch& watch)
{
    auto world = kiln::physics::World::create();
    if (!c.expect(world, "physics world created")) {
        return std::nullopt;
    }
    auto body = add_level_body(*world, build_level(level));
    if (!c.expect(body, "level body added")) {
        return std::nullopt;
    }
    if (!level.wires.empty()) {
        auto wires = add_wire_body(*world, level.wires);
        if (!c.expect(wires, "wire body added")) {
            return std::nullopt;
        }
    }
    auto marble = add_marble(*world, from);
    if (!c.expect(marble, "marble added")) {
        return std::nullopt;
    }
    world->set_linear_velocity(*marble, velocity);
    world->set_angular_velocity(*marble, glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, velocity) / kMarbleRadius);
    constexpr float kDt = 1.0f / 240.0f;
    const auto ticks = static_cast<int>(seconds / kDt);
    for (int tick = 0; tick < ticks; ++tick) {
        const glm::vec2 input = guided_push(level.wires, world->position(*marble), steer(world->position(*marble)));
        const bool grounded = ground_contact(*world, *marble).has_value();
        const Push p = push(input, world->mass(*marble), world->linear_velocity(*marble), world->angular_velocity(*marble),
                            grounded);
        world->add_force(*marble, p.force);
        world->add_torque(*marble, p.torque);
        world->step(kDt);
        watch(world->position(*marble), grounded);
    }
    return Rolled{.position = world->position(*marble), .velocity = world->linear_velocity(*marble)};
}
constexpr auto kNoPush = [](const glm::vec3&) { return glm::vec2{0.0f}; };
constexpr auto kUnwatched = [](const glm::vec3&, bool) {};

// Holes, twists, boards, disks and loops (PLAN 15.4d3): read back as written, and a marble falls through every kind of hole
// but rests beside it.
void test_holed_track(Checker& c)
{
    kiln::log::info("Taw self test: holes and loops");
    auto level = parse_level(std::string{kNewTrack} +
                                 "[[board]]\nposition = [0, 0, -10]\nwidth = 4\nlength = 10\ndrop = 1\nholes = [[5, -1, 0.7]]\n"
                                 "[[twist]]\nposition = [20, 0, 0]\nwidth = 3.4\nlength = 10\ndrop = 0.5\nbank = 15\nrolls = 2\n"
                                 "holes = [[5, 0.6, 0.7]]\n"
                                 "[[bend]]\nposition = [40, 0, 0]\nradius = 7\nangle = 90\nwidth = 4\nholes = [[5.5, 0.8, 0.7]]\n"
                                 "[[spinner]]\nposition = [60, 0, 0]\nlength = 2\nspeed = 200\narms = 0\n",
                             "holes");
    if (!c.expect(level, "a level with holes in a board, a twist and a bend parses")) {
        return;
    }
    const std::string text = serialize_level(*level, "");
    const auto read = parse_level(text, "holes again");
    c.check(read && serialize_level(*read, "") == text && read->boards.size() == 1 && read->twists.size() == 1 &&
                read->boards[0].holes.size() == 1 && read->twists[0].holes.size() == 1 && read->bends[0].holes.size() == 1 &&
                read->spinners[0].arms == 0,
            "boards, twists, their holes and a disk read back as written");
    // A peg on the disk turns with it: an eighth of a turn on, at 200 degrees/s, and never leaving the wood.
    Level pegged = *level;
    const Spinner& disk = pegged.spinners[0];
    pegged.pegs.push_back({.position = disk.position + glm::vec3{1.0f, 0.0f, 0.0f}});
    pegged.pegs.push_back({.position = {0.0f, 0.0f, 1.0f}});
    const LevelGeometry geometry = build_level(pegged);
    auto world = kiln::physics::World::create();
    if (!c.expect(world, "physics world created")) {
        return;
    }
    auto riding = add_disk_peg_body(*world, disk, 0, geometry);
    if (!c.expect(riding, "pegs on a disk added")) {
        return;
    }
    const auto peg_at = [&](const glm::vec3& place) {
        return world->cast_ray(place + glm::vec3{0.0f, 2.0f, 0.0f}, {0.0f, -2.0f, 0.0f}).has_value();
    };
    const glm::vec3 later = disk.position + (glm::angleAxis(glm::radians(45.0f), glm::vec3{0.0f, 1.0f, 0.0f}) * glm::vec3{1.0f, 0.0f, 0.0f});
    const bool at_first = peg_at(pegged.pegs[0].position) && !peg_at(later);
    if (*riding) {
        world->reset(**riding, disk.position, spinner_rotation(disk, 45.0 / 200.0));
    }
    c.check(geometry.pegs[0].disk == std::size_t{0} && !geometry.pegs[1].disk && at_first && peg_at(later) &&
                !peg_at(pegged.pegs[0].position),
            "a peg on a disk turns with it, and one beside it stays");
    // Over each hole, and as far on the other side of the middle.
    const Bend& bend = level->bends[0];
    const float turned = glm::degrees(5.5f / bend.radius);
    const std::array<std::pair<glm::vec3, glm::vec3>, 3> places{
        {{{-1.0f, -0.5f, -15.0f}, {1.0f, -0.5f, -15.0f}},
         {twist_place(level->twists[0], 5.0f, 0.6f), twist_place(level->twists[0], 5.0f, -0.9f)},
         {bend_place(bend, turned, 0.8f).position, bend_place(bend, turned, -1.0f).position}}};
    bool falls = true;
    bool rests = true;
    for (const auto& [over, beside] : places) {
        constexpr glm::vec3 kUp{0.0f, kMarbleRadius + 0.05f, 0.0f};
        constexpr float kSeconds = 0.8f;
        const auto through = roll(c, *level, over + kUp, glm::vec3{0.0f}, kSeconds, kNoPush, kUnwatched);
        const auto on = roll(c, *level, beside + kUp, glm::vec3{0.0f}, kSeconds, kNoPush, kUnwatched);
        falls = falls && through && through->position.y < over.y - 1.5f;
        rests = rests && on && on->position.y > beside.y - 0.5f;
    }
    c.check(falls && rests, "a marble falls through a hole in each, and not beside it");
}

// A loop moves over sideways, where nobody can steer: its lean alone must carry a marble that comes in straight.
void test_loop(Checker& c)
{
    auto level = parse_level(std::string{kNewTrack} +
                                 "[[loop]]\nposition = [0, 0, -10]\nradius = 2\nwidth = 2\nshift = 2.3\n"
                                 "[[platform]]\nposition = [0, 0, -8]\nsize = [2, 0.3, 4]\n"
                                 "[[platform]]\nposition = [2.3, 0, -13]\nsize = [2.4, 0.3, 6]\n",
                             "loop");
    if (!c.expect(level, "a level with a loop parses")) {
        return;
    }
    const std::string text = serialize_level(*level, "");
    const auto read = parse_level(text, "loop again");
    c.check(read && serialize_level(*read, "") == text, "a loop reads back as written");
    for (const float speed : {9.0f, 12.0f}) {
        float highest = 0.0f;
        std::optional<glm::vec3> out; // where it is once it is past the loop
        (void)roll(c, *level, {0.0f, kMarbleRadius, -8.0f}, {0.0f, 0.0f, -speed}, 3.0f, kNoPush,
                   [&](const glm::vec3& position, bool) {
            highest = std::max(highest, position.y);
            out = !out && highest > 3.0f && position.y < 1.0f && position.z < -11.5f ? std::optional{position} : out;
        });
        c.check(out && out->y > 0.4f && std::abs(out->x - 2.3f) < 1.0f,
                std::format("a marble at {} m/s goes round a loop unsteered and leaves it on the way on ({:.2f} m off)", speed,
                            out ? out->x - 2.3f : -1.0f));
    }
}

// Rails of two wires: they catch a marble that comes in off the middle, hold it round their curves against the hardest
// steering, and give it the speed of their drop without a bounce.
void test_wire_rail(Checker& c)
{
    auto level = parse_level(std::string{kNewTrack} +
                                 "[[wire]]\nposition = [0, 0, 0]\nyaw = 0\ndrop = 4\nbank = 24\nmouth = 2.6\n"
                                 "legs = [[6, 0], [8, 90], [2, 0], [8, -90], [3, 0]]\n"
                                 "[[platform]]\nposition = [0, 0, -1.7]\nsize = [3, 0.3, 3.4]\n",
                             "wire");
    if (!c.expect(level, "a level with a wire rail parses")) {
        return;
    }
    const std::string text = serialize_level(*level, "");
    const auto read = parse_level(text, "wire again");
    c.check(read && serialize_level(*read, "") == text && read->wires.size() == 1 && read->wires[0].legs.size() == 5,
            "a wire rail reads back as written");
    const WireRail& rail = level->wires[0];
    // What knocks as steel: the funnel's sides and posts, but not the boards between them, and a rail's end met square on (a
    // jump that fell short), where the marble is between the wires and hits neither first.
    const auto hits = [&](const glm::vec3& marble, const glm::vec3& push) {
        return hits_wire(level->wires, marble, push, 0.05f, 0.85f);
    };
    const WirePlace end = wire_place(rail, wire_length(rail));
    const glm::vec3 onward = glm::normalize(end.position - wire_place(rail, wire_length(rail) - 0.1f).position);
    const glm::vec3 before_end = end.position + glm::vec3{0.0f, kMarbleRadius, 0.0f} - (end.up * 0.41f) + (onward * 0.49f);
    c.check(hits({0.74f, kMarbleRadius, -0.05f}, {-3.0f, 0.0f, 0.0f}) && hits({1.3f, kMarbleRadius, 0.72f}, {0.0f, 0.0f, 3.0f}) &&
                hits(before_end, onward * 3.0f) && !hits(before_end, -onward * 3.0f) &&
                !hits({0.0f, kMarbleRadius, -0.05f}, {0.0f, 3.0f, 0.0f}),
            "a marble pushed off a funnel's wire, a post or a rail's end hit steel, one off the boards between didn't");
    // Ties: the first half a metre behind the funnel, then about every 1.6 m; none for a marble beside the rail.
    const auto at_tie = tie_distance(level->wires, wire_place(rail, kWireMouth + 0.5f).position + glm::vec3{0.0f, kMarbleRadius, 0.0f});
    const auto between = tie_distance(level->wires, wire_place(rail, kWireMouth + 1.3f).position + glm::vec3{0.0f, kMarbleRadius, 0.0f});
    c.check(at_tie && *at_tie < 0.05f && between && *between > 0.6f && !tie_distance(level->wires, {3.0f, kMarbleRadius, -5.0f}),
            "a marble on the wires knows how far the nearest tie is");
    // Up on one wire: 0.38 m aside, a wire's and its own radius above that wire's middle.
    const auto on_one = [&](float side, float above) {
        const WirePlace place = wire_place(rail, 5.0f);
        return place.position + (place.right * (side * 0.5f * kWireGauge)) + (place.up * (0.089f + kWireRadius + kMarbleRadius + above));
    };
    const auto on_left = wire_touch(level->wires, on_one(-1.0f, 0.0f));
    const auto on_right = wire_touch(level->wires, on_one(1.0f, 0.0f));
    c.check(on_left && on_right && on_left->normal.y > 0.95f && on_right->normal.y > 0.95f && !on_wires(level->wires, on_one(1.0f, 0.0f)) &&
                !wire_touch(level->wires, on_one(1.0f, 0.1f)) && !wire_touch(level->wires, {3.0f, kMarbleRadius, -5.0f}),
            "a marble up on one wire still touches the rail; one that hops off it or lies beside it doesn't");
    const float length = wire_length(rail);
    for (const float steer : {-1.0f, 0.0f, 1.0f}) {
        float furthest = 0.0f; // from the middle of the wires, once past the funnel
        float reached = 0.0f;
        float fastest = 0.0f;
        float airborne = 0.0f; // s without ground_contact(): much longer, and a jump would be lost
        float longest = 0.0f;
        glm::vec3 before{0.35f, kMarbleRadius, 0.5f};
        // Hard to one side of wherever it is heading, and a little on.
        const auto across = [&](const glm::vec3& position) {
            const glm::vec3 right = wire_place(rail,
                                               nearest_along_wire(rail,
                                                                  position - glm::vec3{0.0f, kMarbleRadius,
                                                                      0.0f})).right;
            const bool caught = position.z < -kWireMouth;
            return (glm::vec2{right.x, right.z} * (caught ? steer : 0.0f)) + (glm::vec2{right.z, -right.x} * 0.3f);
        };
        (void)roll(c, *level, {0.35f, kMarbleRadius, 0.5f}, {0.0f, 0.0f, -4.0f}, 6.0f, across,
                   [&](const glm::vec3& position, bool on_ground) {
            const float along = nearest_along_wire(rail, position - glm::vec3{0.0f, kMarbleRadius, 0.0f});
            const WirePlace place = wire_place(rail, along);
            if (reached < length - 0.5f && along > kWireMouth) {
                airborne = on_ground ? 0.0f : airborne + (1.0f / 240.0f);
                longest = std::max(longest, airborne);
                furthest = std::max(furthest,
                                    glm::distance(position, place.position + glm::vec3{0.0f, kMarbleRadius, 0.0f}));
                fastest = std::max(fastest, glm::distance(position, before) * 240.0f);
            }
            reached = std::max(reached, along);
            before = position;
        });
        c.check(reached > length - 0.5f && furthest < 0.12f && fastest > 6.5f && longest < 0.05f,
                std::format("a wire rail holds a marble pushed by {:+.0f} to its end, never {:.2f} m off or {:.3f} s off the "
                            "ground, at {:.1f} m/s", steer, furthest, longest, fastest));
    }
}

} // namespace

void pieces_tests(Checker& c)
{
    test_piece_limits(c);
    test_rails_and_banks(c);
    test_movers(c);
    test_spinners(c);
    test_pegs(c);
    test_bumpers(c);
    test_disk_drag(c);
    test_halfpipes(c);
    test_curves(c);
    test_holed_track(c);
    test_loop(c);
    test_wire_rail(c);
}

} // namespace taw::tests

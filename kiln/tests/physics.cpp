#include "topics.hpp"

#include "kiln/core/alloc_tracker.hpp"
#include "kiln/core/log.hpp"
#include "kiln/physics/physics.hpp"
#include "kiln/procgen/cylinder.hpp"
#include "kiln/procgen/rounded_prism.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/test_support.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace kiln::physics {
namespace {

using testing::Checker;

constexpr float kDt = 1.0f / 240.0f; // a game's tick
constexpr float kGravity = 9.81f;
// Glass on wood.
constexpr float kGlassDensity = 2500.0f;
constexpr BodyMaterial kGlass{.friction = 0.5f, .restitution = 0.3f};
constexpr BodyMaterial kWood{.friction = 0.5f, .restitution = 0.3f};

std::optional<World> make_world(Checker& c, std::string_view what)
{
    auto world = World::create();
    if (!c.expect(world, what)) {
        return std::nullopt;
    }
    return std::move(*world);
}

std::optional<BodyId> add_static(Checker& c, World& world, const Shape& shape, std::string_view what)
{
    auto body = world.add_static_body(std::span{&shape, 1}, kWood);
    if (!c.expect(body, what)) {
        return std::nullopt;
    }
    return *body;
}

std::expected<BodyId, std::string> add_ball(World& world, float radius, DynamicBodyDesc desc)
{
    const Shape ball{.kind = Shape::Kind::Sphere, .radius = radius};
    desc.shapes = {&ball, 1};
    return world.add_dynamic_body(desc);
}

// A ball dropped onto a plank bounces a little, then rests on it at exactly its radius.
void test_resting_and_bounce(Checker& c)
{
    log::info("Self test: physics, a glass sphere dropped on a box");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    constexpr float kRadius = 0.5f;
    constexpr float kDrop = 1.0f; // height of the sphere's bottom above the floor
    if (!add_static(c, *world,
                    {.kind = Shape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                     .half_extents = {3.0f, 0.1f, 3.0f}, .convex_radius = 0.02f},
                    "floor box added")) {
        return;
    }
    const auto ray = world->cast_ray({0.3f, 5.0f, 0.2f}, {0.0f, -10.0f, 0.0f});
    c.check(ray && std::abs(ray->point.y) < 1e-5f && std::abs(ray->distance - 5.0f) < 1e-5f && ray->normal.y > 0.9999f,
            "a ray cast down hits the box's top face");
    c.check(!world->cast_ray({5.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f}), "a ray beside the box misses");
    auto ball = add_ball(*world, kRadius, {.position = {0.0f, kRadius + kDrop, 0.0f}, .density = kGlassDensity,
                                             .material = kGlass});
    if (!c.expect(ball, "dynamic sphere added")) {
        return;
    }
    const float expected_mass = kGlassDensity * 4.0f / 3.0f * std::numbers::pi_v<float> * kRadius * kRadius * kRadius;
    const float mass = world->mass(*ball);
    c.check(std::abs(mass - expected_mass) < 0.001f * expected_mass,
            std::format("mass is density x volume ({:.1f} kg, expected {:.1f})", mass, expected_mass));

    // The first bounce: after the velocity turns upwards, the highest point before it falls again.
    bool bounced = false;
    bool peaked = false;
    float peak = 0.0f;
    for (int i = 0; i < 4 * 240; ++i) {
        const float vy_before = world->linear_velocity(*ball).y;
        world->step(kDt);
        const float vy = world->linear_velocity(*ball).y;
        const float y = world->position(*ball).y;
        if (!bounced && vy_before < 0.0f && vy > 0.0f) {
            bounced = true;
        } else if (bounced && !peaked) {
            peak = std::max(peak, y - kRadius);
            peaked = vy < 0.0f;
        }
    }
    // Restitution e returns e² of the drop height (Jolt applies it above 1 m/s; the impact is at ~4.4 m/s).
    constexpr float kExpectedBounce = kGlass.restitution * kGlass.restitution * kDrop;
    c.check(bounced && peak > 0.5f * kExpectedBounce && peak < 1.5f * kExpectedBounce,
            std::format("it bounces a little: {:.3f} m (restitution {} -> {:.3f} m)", peak, kGlass.restitution,
                        kExpectedBounce));
    const glm::vec3 rest = world->position(*ball);
    const float speed = glm::length(world->linear_velocity(*ball));
    c.check(std::abs(rest.y - kRadius) < 0.001f,
            std::format("it rests on the box's top at its radius (centre {:.4f} m, expected {:.4f})", rest.y, kRadius));
    c.check(speed < 0.001f, std::format("it comes to rest ({:.5f} m/s after 4 s)", speed));
}

// A deadening body takes the bounce out of an elastic ball too, where a restitution of 0 leaves the ball's own.
void test_deadening(Checker& c)
{
    constexpr float kRadius = 0.5f;
    // How high it comes back up; none if it hasn't come to lie on the floor by the end.
    const auto bounce = [&](const BodyMaterial& floor) -> std::optional<float> {
        auto world = make_world(c, "physics world created");
        const Shape box{.kind = Shape::Kind::Box, .position = {0.0f, -0.1f, 0.0f}, .half_extents = {3.0f, 0.1f, 3.0f},
                        .convex_radius = 0.02f};
        if (!world) {
            return std::nullopt;
        }
        auto body = world->add_static_body(std::span{&box, 1}, floor);
        if (!c.expect(body, "floor added")) {
            return std::nullopt;
        }
        auto ball = add_ball(*world, kRadius, {.position = {0.0f, kRadius + 1.0f, 0.0f}, .density = kGlassDensity,
                                               .material = {.friction = 0.5f, .restitution = 0.8f}});
        if (!c.expect(ball, "ball added")) {
            return std::nullopt;
        }
        bool landed = false;
        float highest = 0.0f;
        for (int tick = 0; tick < 240; ++tick) {
            world->step(kDt);
            const float height = world->position(*ball).y - kRadius;
            landed = landed || height < 0.03f; // it falls 2 cm a tick
            highest = landed ? std::max(highest, height) : highest;
        }
        const float rest = world->position(*ball).y - kRadius;
        return landed && std::abs(rest) < (floor.deadening ? 0.02f : 1.0f) ? std::optional{highest} : std::nullopt;
    };
    const auto plain = bounce({.friction = 0.5f, .restitution = 0.0f});
    const auto dead = bounce({.friction = 0.5f, .deadening = true});
    c.check(plain && dead && *plain > 0.5f && *dead < 0.04f, "nothing bounces off a deadening body");
}

// A solid sphere rolling without slipping down a slope of angle θ accelerates at 5/7 g sin θ (its rotational inertia,
// 2/5 m r², takes 2/7 of the energy), and spins at v / r.
void test_rolling_on_slope(Checker& c)
{
    log::info("Self test: physics, a sphere rolling down a slope");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    constexpr float kRadius = 0.5f;
    constexpr float kAngle = 10.0f * std::numbers::pi_v<float> / 180.0f;
    constexpr float kHalfThickness = 0.1f;
    // Tilting about +X turns the top's normal towards +Z, so +Z is downhill.
    const glm::quat tilt = glm::angleAxis(kAngle, glm::vec3{1.0f, 0.0f, 0.0f});
    const glm::vec3 normal = tilt * glm::vec3{0.0f, 1.0f, 0.0f};
    const glm::vec3 downhill = tilt * glm::vec3{0.0f, 0.0f, 1.0f};
    if (!add_static(c, *world,
                    {.kind = Shape::Kind::Box, .rotation = tilt, .half_extents = {2.0f, kHalfThickness, 30.0f},
                     .convex_radius = 0.02f},
                    "slope added")) {
        return;
    }
    auto ball = add_ball(*world, kRadius, {.position = normal * (kHalfThickness + kRadius), .density = kGlassDensity,
                                             .material = kGlass});
    if (!c.expect(ball, "sphere added on the slope")) {
        return;
    }
    constexpr int kSteps = 240; // one second
    for (int i = 0; i < kSteps; ++i) {
        world->step(kDt);
    }
    const float t = static_cast<float>(kSteps) * kDt;
    const float expected = 5.0f / 7.0f * kGravity * std::sin(kAngle) * t;
    const glm::vec3 velocity = world->linear_velocity(*ball);
    const float speed = glm::dot(velocity, downhill);
    const float spin = glm::length(world->angular_velocity(*ball));
    c.check(std::abs(speed - expected) < 0.03f * expected,
            std::format("it accelerates at 5/7 g sin θ: {:.4f} m/s after 1 s (expected {:.4f})", speed, expected));
    c.check(std::abs(glm::dot(velocity, normal)) < 0.01f, "it stays on the surface");
    c.check(std::abs((spin * kRadius) - speed) < 0.03f * expected,
            std::format("it rolls without slipping: ω r = {:.4f} m/s", spin * kRadius));
}

// The mesh's support (furthest extent) in `direction`.
float support(const MeshData& mesh, const glm::vec3& direction)
{
    float best = std::numeric_limits<float>::lowest();
    for (const Vertex& v : mesh.vertices) {
        best = std::max(best, glm::dot(v.position, direction));
    }
    return best;
}

// One rounded edge or corner of a convex shape: the core point (the sharp shape shrunk by the convex radius) and a
// direction inside its normal cone. A sphere swept at the core point along that direction stops at radius + its own
// radius from it; for the sharp shape it would stop further out.
struct RoundedFeature {
    std::string_view name;
    glm::vec3 core;
    glm::vec3 direction; // unit
};

void check_features(Checker& c, const World& world, const MeshData& mesh, float convex_radius,
                    std::span<const RoundedFeature> features, const std::string& shape)
{
    constexpr float kProbeRadius = 0.05f;
    // The mesh approximates arcs with chords of at most a quarter turn / 16 segments.
    const float chord_error = convex_radius * (1.0f - std::cos(std::numbers::pi_v<float> / 4.0f / 16.0f));
    for (const RoundedFeature& f : features) {
        // A probe sphere just off the rounded surface, then slightly into it. The sharp shape would be up to
        // (sqrt(3) - 1) x the convex radius further out at a corner, so it would read as deeply overlapping.
        for (const float gap : {0.01f, -0.005f}) {
            const glm::vec3 centre = f.core + (f.direction * (convex_radius + kProbeRadius + gap));
            const auto contact = world.collide_sphere(centre, kProbeRadius, 0.05f);
            c.check(contact && std::abs(contact->separation - gap) < 0.0005f &&
                        glm::dot(contact->normal, f.direction) > 0.999f,
                    std::format("{} {}: collision surface {:+.2f} mm from the rounded shape (probe {:+.0f} mm off)",
                                shape, f.name,
                                contact ? (gap - contact->separation) * 1000.0f
                                        : std::numeric_limits<float>::quiet_NaN(),
                                gap * 1000.0f));
        }
        const float rendered = support(mesh, f.direction) - glm::dot(f.core, f.direction) - convex_radius;
        c.check(rendered <= 1e-5f && rendered >= -chord_error - 1e-5f,
                std::format("{} {}: rendered surface {:.3f} mm from the rounded shape", shape, f.name,
                            rendered * 1000.0f));
    }
}

// Jolt's rounded box and convex hull are procgen's bevelled box and ramp: same rounded edges and corners.
void test_rounded_shapes_match_meshes(Checker& c)
{
    log::info("Self test: physics, rounded collision shapes match the rendered pieces");
    constexpr std::uint32_t kSegments = 16;
    {
        auto world = make_world(c, "physics world created");
        if (!world) {
            return;
        }
        constexpr glm::vec3 kHalf{1.0f, 0.5f, 0.75f};
        constexpr float kRadius = 0.04f; // within kMaxConvexRadius
        if (!add_static(c, *world,
                        {.kind = Shape::Kind::Box, .half_extents = kHalf, .convex_radius = kRadius},
                        "rounded box added")) {
            return;
        }
        const Shape too_round{.kind = Shape::Kind::Box, .half_extents = kHalf,
                                    .convex_radius = kMaxConvexRadius * 1.5f};
        c.check(!world->add_static_body(std::span{&too_round, 1}, kWood),
                "a convex radius Jolt would clamp is rejected");
        const MeshData mesh = procgen::bevelled_box(kHalf, kRadius, kSegments);
        const glm::vec3 core = kHalf - glm::vec3{kRadius};
        const std::array features{
            RoundedFeature{.name = "top face", .core = {0.0f, core.y, 0.0f}, .direction = {0.0f, 1.0f, 0.0f}},
            RoundedFeature{.name = "edge", .core = {core.x, core.y, 0.0f},
                           .direction = glm::normalize(glm::vec3{1.0f, 1.0f, 0.0f})},
            RoundedFeature{.name = "corner", .core = core, .direction = glm::normalize(glm::vec3{1.0f, 1.0f, 1.0f})},
            RoundedFeature{.name = "corner (off-diagonal)", .core = {-core.x, core.y, core.z},
                           .direction = glm::normalize(glm::vec3{-1.0f, 2.0f, 0.5f})},
        };
        check_features(c, *world, mesh, kRadius, features, "box");
    }
    // A rounded cylinder (a peg): its cap, rim and side, probed at one of the mesh's angles, where its vertices lie on
    // the true circle. Rims rounder than the radius or half height are rejected, not lowered.
    {
        auto world = make_world(c, "physics world created");
        if (!world) {
            return;
        }
        constexpr procgen::CylinderDesc kPeg{.radius = 0.15f, .height = 0.8f, .rim_radius = 0.02f, .segments = 48,
                                             .rim_segments = kSegments};
        if (!add_static(c, *world,
                        {.kind = Shape::Kind::Cylinder, .radius = kPeg.radius, .half_height = kPeg.height * 0.5f,
                         .convex_radius = kPeg.rim_radius},
                        "rounded cylinder added")) {
            return;
        }
        const Shape too_round{.kind = Shape::Kind::Cylinder, .radius = 0.03f, .half_height = 0.5f,
                                    .convex_radius = 0.04f};
        c.check(!world->add_static_body(std::span{&too_round, 1}, kWood),
                "a cylinder rim rounder than its radius is rejected");
        const MeshData mesh = procgen::cylinder(kPeg);
        const float angle = 2.0f * std::numbers::pi_v<float> * 5.0f / 48.0f;
        const glm::vec3 out{std::cos(angle), 0.0f, std::sin(angle)};
        const float core_radius = kPeg.radius - kPeg.rim_radius;
        const float core_y = (kPeg.height * 0.5f) - kPeg.rim_radius;
        const std::array features{
            RoundedFeature{.name = "cap", .core = {0.0f, core_y, 0.0f}, .direction = {0.0f, 1.0f, 0.0f}},
            RoundedFeature{.name = "side", .core = out * core_radius, .direction = out},
            RoundedFeature{.name = "top rim", .core = (out * core_radius) + glm::vec3{0.0f, core_y, 0.0f},
                           .direction = glm::normalize(out + glm::vec3{0.0f, 1.0f, 0.0f})},
            RoundedFeature{.name = "bottom rim", .core = (out * core_radius) - glm::vec3{0.0f, core_y, 0.0f},
                           .direction = glm::normalize((2.0f * out) - glm::vec3{0.0f, 1.0f, 0.0f})},
        };
        check_features(c, *world, mesh, kPeg.rim_radius, features, "cylinder");
    }
    // A gentle ramp, and a steep one whose acute top edge makes Jolt lower a hull's radius unless told not to.
    constexpr std::array kRamps{
        procgen::RampDesc{.width = 1.2f, .length = 2.4f, .rise = 0.6f, .low_height = 0.2f, .radius = 0.04f,
                          .segments = kSegments},
        procgen::RampDesc{.width = 1.0f, .length = 1.0f, .rise = 1.0f, .low_height = 0.2f, .radius = 0.04f,
                          .segments = kSegments},
    };
    for (const procgen::RampDesc& ramp : kRamps) {
        auto world = make_world(c, "physics world created");
        if (!world) {
            return;
        }
        const std::array corners = procgen::ramp_corners(ramp);
        if (!add_static(c, *world,
                        {.kind = Shape::Kind::ConvexHull, .points = corners, .convex_radius = ramp.radius},
                        "rounded ramp hull added")) {
            return;
        }
        const MeshData mesh = procgen::ramp(ramp);
        // The profile's faces in the YZ plane (x = 0, mid width), in order around it: outward normal and offset.
        const float half_height = (ramp.low_height + ramp.rise) * 0.5f;
        const float half_length = ramp.length * 0.5f;
        const glm::vec2 slope_normal = glm::normalize(glm::vec2{ramp.length, ramp.rise}); // (y, z)
        struct Face {
            glm::vec2 normal; // (y, z)
            float offset;
        };
        const std::array<Face, 4> faces{{
            {.normal = {-1.0f, 0.0f}, .offset = half_height},                                    // bottom
            {.normal = {0.0f, 1.0f}, .offset = half_length},                                     // low end (+Z)
            {.normal = slope_normal, .offset = glm::dot(slope_normal, {half_height, -half_length})}, // slope
            {.normal = {0.0f, -1.0f}, .offset = half_length},                                    // high end (-Z)
        }};
        constexpr std::array<std::string_view, 4> kEdgeNames{"bottom low edge", "lip top edge", "acute high edge",
                                                             "bottom high edge"};
        std::array<RoundedFeature, 4> features{};
        for (std::size_t i = 0; i < faces.size(); ++i) {
            const Face& a = faces[i];
            const Face& b = faces[(i + 1) % faces.size()];
            // The core edge: where both faces, moved in by the radius, meet (Cramer's rule).
            const float det = (a.normal.x * b.normal.y) - (a.normal.y * b.normal.x);
            const float da = a.offset - ramp.radius;
            const float db = b.offset - ramp.radius;
            const glm::vec2 core{((da * b.normal.y) - (a.normal.y * db)) / det,
                                 ((a.normal.x * db) - (da * b.normal.x)) / det};
            const glm::vec2 bisector = glm::normalize(a.normal + b.normal);
            features[i] = {.name = kEdgeNames[i], .core = {0.0f, core.x, core.y},
                           .direction = {0.0f, bisector.x, bisector.y}};
        }
        check_features(c, *world, mesh, ramp.radius, features,
                       std::format("ramp (rise {} over {})", ramp.rise, ramp.length));
    }
}

// A fast small sphere against a thin plank: continuous collision detection stops it; without it, it passes through.
void test_no_tunnelling(Checker& c)
{
    log::info("Self test: physics, a fast sphere against a thin plank");
    for (const bool continuous : {true, false}) {
        auto world = make_world(c, "physics world created");
        if (!world) {
            return;
        }
        if (!add_static(c, *world,
                        {.kind = Shape::Kind::Box, .half_extents = {2.0f, 0.01f, 2.0f}, .convex_radius = 0.005f},
                        "2 cm plank added")) {
            return;
        }
        auto ball = add_ball(*world, 0.05f, {.position = {0.0f, 1.0f, 0.0f}, .density = kGlassDensity,
                                             .material = {.restitution = 0.0f}, .continuous = continuous});
        if (!c.expect(ball, "fast sphere added")) {
            return;
        }
        world->set_linear_velocity(*ball, {0.0f, -200.0f, 0.0f}); // 0.83 m per tick
        for (int i = 0; i < 240; ++i) {
            world->step(kDt);
        }
        const float y = world->position(*ball).y;
        if (continuous) {
            c.check(y > 0.0f, std::format("with continuous collision it stops on the plank (y = {:.3f} m)", y));
        } else {
            c.check(y < 0.0f, std::format("without it, it tunnels through (y = {:.1f} m): the test is meaningful", y));
        }
    }
}

// Stepping allocates nothing once warmed up; Jolt's own allocations go through operator new (counted).
void test_step_allocations_and_time(Checker& c)
{
    log::info("Self test: physics, heap allocations and time per step");
    const std::uint64_t before_create = heap_allocation_count();
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    const std::uint64_t world_allocations = heap_allocation_count() - before_create;
    log::info("  creating a world made {} heap allocations", world_allocations);
    if (heap_tracking_enabled()) {
        c.check(world_allocations > 0, "Jolt's allocations are counted by the allocation tracker");
    }
    if (!add_static(c, *world,
                    {.kind = Shape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                     .half_extents = {50.0f, 0.1f, 50.0f}, .convex_radius = 0.02f},
                    "floor added")) {
        return;
    }
    auto ball = add_ball(*world, 0.5f, {.position = {0.0f, 0.5f, 0.0f}, .density = kGlassDensity,
                                          .material = kGlass, .allow_sleeping = false});
    if (!c.expect(ball, "rolling sphere added")) {
        return;
    }
    world->set_linear_velocity(*ball, {2.0f, 0.0f, 0.0f});
    for (int i = 0; i < 240; ++i) { // warm-up: contact caches and pools reach their size
        world->step(kDt);
    }
    constexpr int kSteps = 1000;
    bool ok = true;
    const std::uint64_t before = heap_allocation_count();
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kSteps; ++i) {
        ok = world->step(kDt) && ok;
    }
    const std::chrono::duration<double, std::micro> elapsed = std::chrono::steady_clock::now() - start;
    const std::uint64_t allocations = heap_allocation_count() - before;
    c.check(ok, "every step stayed within the world's limits");
    if (heap_tracking_enabled()) {
        c.check(allocations == 0, std::format("{} steps made {} heap allocations (expected 0)", kSteps, allocations));
    } else {
        log::info("  (allocation count not checked: tracking is off in this build; read {})", allocations);
    }
    log::info("  physics step: {:.1f} us on average over {} steps (one rolling sphere on a box)",
              elapsed.count() / kSteps, kSteps);
}

// One of three planks of a static body goes and comes back: what sleeps on it falls, the others stay.
void test_shape_switched_off(Checker& c)
{
    auto world = make_world(c, "world for a body with a shape switched off");
    if (!world) {
        return;
    }
    constexpr float kRadius = 0.25f;
    std::array<Shape, 3> planks;
    for (std::size_t i = 0; i < planks.size(); ++i) {
        planks[i] = {.position = {static_cast<float>(i) * 2.0f, -0.1f, 0.0f}, .half_extents = {1.0f, 0.1f, 1.0f}};
    }
    auto track = world->add_static_body(planks, kWood);
    auto resting = add_ball(*world, kRadius, {.position = {2.0f, kRadius, 0.0f}});
    auto beside = add_ball(*world, kRadius, {.position = {4.0f, kRadius, 0.0f}});
    if (!c.expect(track, "a track of three planks") || !c.expect(resting, "a ball") || !c.expect(beside, "another")) {
        return;
    }
    for (int i = 0; i < 480; ++i) {
        world->step(kDt);
    }
    c.check(!world->active(*resting) && !world->active(*beside), "both balls sleep on the track");
    const std::uint64_t before = heap_allocation_count();
    world->set_shape_enabled(*track, 1, false);
    for (int i = 0; i < 120; ++i) {
        world->step(kDt);
    }
    const std::uint64_t allocations = heap_allocation_count() - before;
    c.check(!heap_tracking_enabled() || allocations == 0,
            std::format("switching a shape off made {} heap allocations (expected 0)", allocations));
    const float fallen = world->position(*resting).y;
    c.check(std::abs(fallen - (kRadius - (0.5f * kGravity * 0.25f))) < 0.05f,
            std::format("the ball on the plank that went falls freely (y = {:.2f} m after 0.5 s)", fallen));
    c.check(std::abs(world->position(*beside).y - kRadius) < 0.001f, "the one on the next plank stays");
    const auto ray_hits = [&] {
        const auto hit = world->cast_ray({2.0f, 1.0f, 0.0f}, {0.0f, -1.15f, 0.0f});
        return hit && hit->body == *track; // not the ball below
    };
    const auto sphere_hits = [&] {
        const auto contact = world->collide_sphere({2.0f, kRadius, 0.0f}, kRadius, 0.01f);
        return contact && contact->body == *track;
    };
    c.check(!ray_hits() && !sphere_hits(), "queries go through where it was");
    // Fast enough to need continuous collision.
    world->reset(*resting, {2.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
    world->set_linear_velocity(*resting, {0.0f, -150.0f, 0.0f});
    world->step(kDt);
    world->step(kDt);
    c.check(world->position(*resting).y < -0.2f, "a fast ball goes through too");
    world->reset(*resting, {2.0f, 5.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}); // out of the queries' way
    world->set_shape_enabled(*track, 1, true);
    c.check(ray_hits() && sphere_hits(), "switched on again, it is there");
    world->reset(*resting, {2.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
    world->set_linear_velocity(*resting, {0.0f, -150.0f, 0.0f});
    world->step(kDt);
    world->step(kDt);
    c.check(world->position(*resting).y > 0.0f, "and stops a fast ball");
}

// Steps stay allocation-free with more moving bodies too: Jolt's per-step broadphase array grows with them (F-028).
void test_many_bodies_allocations(Checker& c)
{
    log::info("Self test: physics, heap allocations with 300 moving spheres");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    if (!add_static(c, *world,
                    {.kind = Shape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                     .half_extents = {50.0f, 0.1f, 50.0f}, .convex_radius = 0.02f},
                    "floor added")) {
        return;
    }
    constexpr int kSide = 15; // 15 x 20 = 300 spheres: past the old 1 KiB cache limit (256 bodies)
    bool added = true;
    for (int i = 0; i < kSide * 20 && added; ++i) {
        const int row = i / kSide;
        const int column = i % kSide;
        const glm::vec3 position{(static_cast<float>(column) * 2.0f) - 15.0f, 0.25f,
                                 (static_cast<float>(row) * 2.0f) - 20.0f};
        auto ball = add_ball(*world, 0.25f, {.position = position, .density = kGlassDensity, .material = kGlass,
                                             .allow_sleeping = false});
        added = ball.has_value();
        if (added) {
            world->set_linear_velocity(*ball, {1.0f, 0.0f, 0.5f});
        }
    }
    c.check(added, "300 moving spheres added");
    for (int i = 0; i < 240; ++i) {
        world->step(kDt);
    }
    constexpr int kSteps = 240;
    const std::uint64_t before = heap_allocation_count();
    for (int i = 0; i < kSteps; ++i) {
        world->step(kDt);
    }
    const std::uint64_t allocations = heap_allocation_count() - before;
    if (heap_tracking_enabled()) {
        c.check(allocations == 0, std::format("{} steps made {} heap allocations (expected 0)", kSteps, allocations));
    } else {
        log::info("  (allocation count not checked: tracking is off in this build; read {})", allocations);
    }
}

// A kinematic slab: 4 x 0.2 x 4 m with its top face at the body's origin, so body position = surface height.
std::optional<BodyId> add_slab(Checker& c, World& world, const glm::vec3& position, std::string_view what)
{
    const Shape slab{.kind = Shape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                           .half_extents = {2.0f, 0.1f, 2.0f}, .convex_radius = 0.02f};
    auto body = world.add_kinematic_body(std::span{&slab, 1}, kWood, position, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    if (!c.expect(body, what)) {
        return std::nullopt;
    }
    return *body;
}

std::optional<BodyId> add_ball(Checker& c, World& world, const glm::vec3& centre, std::string_view what)
{
    auto ball = add_ball(world, 0.5f, {.position = centre, .density = kGlassDensity, .material = kGlass});
    if (!c.expect(ball, what)) {
        return std::nullopt;
    }
    return *ball;
}

// Smoothstep from 0 to 1 over t in [0, 1]: a mover's eased travel.
float smoothstep(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - (2.0f * t));
}

// A kinematic slab moving sideways carries a sphere through friction, with the slab's real velocity: one moving with
// it stays on it, and one at rest when the slab starts (and free to roll) gets 2/7 of the slab's velocity, the rest
// rolling back across it (a solid sphere's rolling inertia), whatever the slab's speed profile. A sphere that has
// fallen asleep on it is woken when it moves.
void test_kinematic_carry(Checker& c)
{
    log::info("Self test: physics, a kinematic slab carrying a sphere sideways");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    auto slab = add_slab(c, *world, {0.0f, 0.0f, 0.0f}, "kinematic slab added");
    auto ball = slab ? add_ball(c, *world, {0.0f, 0.5f, 0.0f}, "sphere added on it") : std::nullopt;
    if (!ball) {
        return;
    }
    c.check(world->mass(*slab) == 0.0f, "a kinematic body reports no mass, like a static one");
    c.check(world->kinematic(*slab) && !world->kinematic(*ball), "kinematic() tells a kinematic body from a dynamic one");
    for (int i = 0; i < 4 * 240 && world->active(*ball); ++i) {
        world->step(kDt);
    }
    c.check(!world->active(*ball), "the sphere falls asleep on the slab at rest");

    // Eased travel of 1.5 m in 2 s (peak speed 1.125 m/s, peak acceleration 2.25 m/s²: below friction's limit).
    constexpr float kTravel = 1.5f;
    constexpr int kSteps = 2 * 240;
    bool woke = false;
    float worst_ratio_error = 0.0f;
    for (int i = 1; i <= kSteps; ++i) {
        const float x = kTravel * smoothstep(static_cast<float>(i) / kSteps);
        world->move_kinematic(*slab, {x, 0.0f, 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, kDt);
        world->step(kDt);
        woke = woke || world->active(*ball);
        const float slab_v = world->linear_velocity(*slab).x;
        if (slab_v > 0.2f) {
            const float ratio = world->linear_velocity(*ball).x / slab_v;
            worst_ratio_error = std::max(worst_ratio_error, std::abs(ratio - (2.0f / 7.0f)));
        }
    }
    c.check(woke, "moving the slab wakes the sphere asleep on it");
    c.check(worst_ratio_error < 0.02f,
            std::format("the free sphere keeps 2/7 of the slab's velocity (worst error {:.4f})", worst_ratio_error));
    const glm::vec3 ball_end = world->position(*ball);
    c.check(std::abs(ball_end.x - ((2.0f / 7.0f) * kTravel)) < 0.03f && std::abs(ball_end.y - 0.5f) < 0.005f,
            std::format("it ends 2/7 of the way ({:.3f} m of {:.3f}), still resting on the slab (y {:.4f})",
                        ball_end.x, (2.0f / 7.0f) * kTravel, ball_end.y));
    // Holding it in place for a step stops it (a body not moved keeps its velocity).
    world->move_kinematic(*slab, {kTravel, 0.0f, 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, kDt);
    world->step(kDt);
    const float slab_x = world->position(*slab).x;
    c.check(std::abs(slab_x - kTravel) < 1e-4f && glm::length(world->linear_velocity(*slab)) < 1e-6f,
            std::format("the slab arrives exactly (x {:.5f} m) and stops when held", slab_x));

    // At constant speed, a sphere moving with the slab (rolling neither way relative to it) stays put on it.
    constexpr float kSpeed = 1.0f;
    world->reset(*slab, {0.0f, 0.0f, 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    world->reset(*ball, {0.0f, 0.5f, 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    world->set_linear_velocity(*slab, {kSpeed, 0.0f, 0.0f});
    world->set_linear_velocity(*ball, {kSpeed, 0.0f, 0.0f});
    float worst_offset = 0.0f;
    float worst_height = 0.0f;
    for (int i = 1; i <= 240; ++i) {
        world->move_kinematic(*slab, {kSpeed * static_cast<float>(i) * kDt, 0.0f, 0.0f},
                              glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, kDt);
        world->step(kDt);
        const glm::vec3 offset = world->position(*ball) - world->position(*slab);
        worst_offset = std::max(worst_offset, std::abs(offset.x));
        worst_height = std::max(worst_height, std::abs(offset.y - 0.5f));
    }
    c.check(worst_offset < 0.005f && worst_height < 0.005f,
            std::format("a sphere moving with the slab stays on its spot (drift {:.4f} m, height {:.4f} m)",
                        worst_offset, worst_height));
    const glm::vec3 surface_v = world->point_velocity(*slab, world->position(*slab));
    c.check(glm::length(surface_v - glm::vec3{kSpeed, 0.0f, 0.0f}) < 1e-4f,
            std::format("point_velocity on the slab is its velocity ({:.4f}, {:.4f}, {:.4f})", surface_v.x,
                        surface_v.y, surface_v.z));
}

// A lift: a sphere resting on a kinematic slab rises and sinks with it, without bouncing or losing contact.
void test_kinematic_lift(Checker& c)
{
    log::info("Self test: physics, a kinematic lift");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    auto slab = add_slab(c, *world, {0.0f, 0.0f, 0.0f}, "kinematic slab added");
    auto ball = slab ? add_ball(c, *world, {0.0f, 0.5f, 0.0f}, "sphere added on it") : std::nullopt;
    if (!ball) {
        return;
    }
    for (int i = 0; i < 240; ++i) {
        world->step(kDt);
    }
    // Up 2 m and back down, eased, 2 s each way (peak speed 1.5 m/s, peak acceleration 3 m/s², below g).
    constexpr float kHeight = 2.0f;
    constexpr int kLeg = 2 * 240;
    float worst_gap = 0.0f;
    for (int i = 1; i <= 2 * kLeg; ++i) {
        const float t = i <= kLeg ? static_cast<float>(i) / kLeg : 2.0f - (static_cast<float>(i) / kLeg);
        world->move_kinematic(*slab, {0.0f, kHeight * smoothstep(t), 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, kDt);
        world->step(kDt);
        const float gap = world->position(*ball).y - world->position(*slab).y - 0.5f;
        worst_gap = std::max(worst_gap, std::abs(gap));
    }
    const glm::vec3 end = world->position(*ball);
    c.check(worst_gap < 0.01f,
            std::format("it rides up and down in contact (worst gap {:.4f} m)", worst_gap));
    c.check(std::abs(end.x) < 0.01f && std::abs(end.z) < 0.01f,
            std::format("and doesn't wander off its spot ({:.4f}, {:.4f})", end.x, end.z));
}

// A turntable: a kinematic slab spinning about Y has surface velocity ω × r. A sphere rolling on it without slipping
// doesn't fly off: it orbits at 2/7 of the table's spin (its centre accelerates at 2/7 of what the contact point
// does), here on a circle round the axis at its starting distance.
void test_kinematic_turntable(Checker& c)
{
    log::info("Self test: physics, a kinematic turntable");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    auto slab = add_slab(c, *world, {0.0f, 0.0f, 0.0f}, "kinematic slab added");
    constexpr float kRadius = 1.2f;
    auto ball = slab ? add_ball(c, *world, {kRadius, 0.5f, 0.0f}, "sphere added off-centre") : std::nullopt;
    if (!ball) {
        return;
    }
    constexpr float kSpin = 3.0f; // rad/s
    float worst_radius_error = 0.0f;
    for (int i = 1; i <= 4 * 240; ++i) {
        const float angle = kSpin * static_cast<float>(i) * kDt;
        world->move_kinematic(*slab, glm::vec3{0.0f}, glm::angleAxis(angle, glm::vec3{0.0f, 1.0f, 0.0f}), kDt);
        world->step(kDt);
        const glm::vec3 p = world->position(*ball);
        worst_radius_error = std::max(worst_radius_error, std::abs(std::hypot(p.x, p.z) - kRadius));
        if (i == 240) {
            const glm::vec3 v = world->point_velocity(*slab, {1.0f, 0.0f, 0.0f});
            c.check(glm::length(v - glm::vec3{0.0f, 0.0f, -kSpin}) < 1e-3f,
                    std::format("point_velocity 1 m from the axis is ω × r ({:.4f}, {:.4f}, {:.4f})", v.x, v.y, v.z));
        }
    }
    const glm::vec3 p = world->position(*ball);
    const float orbit_speed = glm::length(world->linear_velocity(*ball)) / kRadius;
    c.check(worst_radius_error < 0.05f && std::abs(p.y - 0.5f) < 0.005f,
            std::format("the sphere stays on, circling the axis (worst radius error {:.4f} m)", worst_radius_error));
    c.check(std::abs(orbit_speed - ((2.0f / 7.0f) * kSpin)) < 0.03f * kSpin,
            std::format("at 2/7 of the table's spin ({:.3f} rad/s, expected {:.3f})", orbit_speed,
                        (2.0f / 7.0f) * kSpin));
}

// A spinner: a kinematic arm sweeping over a static floor knocks a resting sphere away.
void test_kinematic_sweep(Checker& c)
{
    log::info("Self test: physics, a kinematic arm sweeping a sphere");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    if (!add_static(c, *world,
                    {.kind = Shape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                     .half_extents = {10.0f, 0.1f, 10.0f}, .convex_radius = 0.02f},
                    "floor added")) {
        return;
    }
    // An arm from the pivot (the origin) out to 3 m along its +X, 0.05 to 0.65 m above the floor, clear of it.
    const Shape arm{.kind = Shape::Kind::Box, .position = {1.5f, 0.35f, 0.0f},
                          .half_extents = {1.5f, 0.3f, 0.1f}, .convex_radius = 0.02f};
    auto spinner = world->add_kinematic_body(std::span{&arm, 1}, kWood, glm::vec3{0.0f},
                                             glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    if (!c.expect(spinner, "kinematic arm added")) {
        return;
    }
    // Turning about +Y swings the arm's +X towards -Z: the sphere is in its path, 2.24 m out, 27° ahead.
    const glm::vec3 start{2.0f, 0.5f, -1.0f};
    auto ball = add_ball(c, *world, start, "sphere added in the arm's path");
    if (!ball) {
        return;
    }
    constexpr float kSpin = 2.0f; // rad/s: the arm moves at ~4.5 m/s where it hits
    float top_speed = 0.0f;
    for (int i = 1; i <= 2 * 240; ++i) {
        const float angle = kSpin * static_cast<float>(i) * kDt;
        world->move_kinematic(*spinner, glm::vec3{0.0f}, glm::angleAxis(angle, glm::vec3{0.0f, 1.0f, 0.0f}), kDt);
        world->step(kDt);
        top_speed = std::max(top_speed, glm::length(world->linear_velocity(*ball)));
    }
    const float moved = glm::length(world->position(*ball) - start);
    c.check(top_speed > 2.0f && moved > 1.0f,
            std::format("the arm knocks it away (top speed {:.2f} m/s, moved {:.2f} m)", top_speed, moved));
}

// Moving kinematic bodies every step makes no steady-state heap allocations.
void test_kinematic_allocations(Checker& c)
{
    log::info("Self test: physics, heap allocations with moving kinematic bodies");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    auto slab = add_slab(c, *world, {0.0f, 0.0f, 0.0f}, "kinematic slab added");
    auto lift = slab ? add_slab(c, *world, {6.0f, 0.0f, 0.0f}, "second kinematic slab added") : std::nullopt;
    auto ball = lift ? add_ball(c, *world, {0.0f, 0.5f, 0.0f}, "sphere added") : std::nullopt;
    if (!ball) {
        return;
    }
    const auto move = [&](int i) {
        const float t = static_cast<float>(i) * kDt;
        world->move_kinematic(*slab, {0.5f * std::sin(t), 0.0f, 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, kDt);
        world->move_kinematic(*lift, {6.0f, std::sin(t), 0.0f}, glm::angleAxis(t, glm::vec3{0.0f, 1.0f, 0.0f}), kDt);
        world->step(kDt);
    };
    for (int i = 0; i < 240; ++i) {
        move(i);
    }
    constexpr int kSteps = 480;
    const std::uint64_t before = heap_allocation_count();
    for (int i = 240; i < 240 + kSteps; ++i) {
        move(i);
    }
    const std::uint64_t allocations = heap_allocation_count() - before;
    if (heap_tracking_enabled()) {
        c.check(allocations == 0, std::format("{} steps made {} heap allocations (expected 0)", kSteps, allocations));
    } else {
        log::info("  (allocation count not checked: tracking is off in this build; read {})", allocations);
    }
}

// Dynamic bodies of other shapes than a sphere: a box dropped tilted settles flat on a face, and a body of two pieces
// placed off its origin has their mass together and keeps its origin where the caller put it.
void test_dynamic_shapes(Checker& c)
{
    log::info("Self test: physics, dynamic boxes and compounds");
    auto world = make_world(c, "physics world created");
    if (!world || !add_static(c, *world,
                              {.kind = Shape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                               .half_extents = {5.0f, 0.1f, 5.0f}, .convex_radius = 0.02f},
                              "floor added")) {
        return;
    }
    constexpr float kHalf = 0.25f;
    constexpr float kDensity = 600.0f;
    const Shape crate{.kind = Shape::Kind::Box, .half_extents = glm::vec3{kHalf}, .convex_radius = 0.02f};
    auto box = world->add_dynamic_body({.shapes = {&crate, 1},
                                              .position = {-2.0f, 1.0f, 0.0f},
                                              .rotation = glm::angleAxis(0.3f, glm::vec3{0.0f, 0.0f, 1.0f}),
                                              .density = kDensity});
    // A dumbbell: two crates a metre apart, their middle 1 m along X from the body's origin.
    const std::array dumbbell{Shape{.kind = Shape::Kind::Box, .position = {0.5f, 0.0f, 0.0f},
                                    .half_extents = glm::vec3{kHalf}, .convex_radius = 0.02f},
                              Shape{.kind = Shape::Kind::Box, .position = {1.5f, 0.0f, 0.0f},
                                    .half_extents = glm::vec3{kHalf}, .convex_radius = 0.02f}};
    auto pair = world->add_dynamic_body(
        {.shapes = dumbbell, .position = {0.0f, kHalf + 0.01f, 0.0f}, .density = kDensity});
    if (!c.expect(box, "dynamic box added") || !c.expect(pair, "dynamic body of two boxes added")) {
        return;
    }
    // Rounding the edges takes a little of the sharp box's volume; Jolt's mass ignores it.
    constexpr float kMass = kDensity * 8.0f * kHalf * kHalf * kHalf;
    const float box_mass = world->mass(*box);
    const float pair_mass = world->mass(*pair);
    c.check(std::abs(box_mass - kMass) < 0.001f * kMass && std::abs(pair_mass - (2.0f * kMass)) < 0.002f * kMass,
            std::format("masses are density x volume ({:.1f} and {:.1f} kg)", box_mass, pair_mass));
    for (int i = 0; i < 4 * 240; ++i) {
        world->step(kDt);
    }
    const glm::vec3 up = world->rotation(*box) * glm::vec3{0.0f, 1.0f, 0.0f};
    const float height = world->position(*box).y;
    c.check(std::abs(height - kHalf) < 0.002f && std::max({std::abs(up.x), std::abs(up.y), std::abs(up.z)}) > 0.9999f,
            std::format("the box lies flat on a face (centre {:.4f} m, expected {:.4f})", height, kHalf));
    const glm::vec3 origin = world->position(*pair);
    c.check(glm::length(origin - glm::vec3{0.0f, kHalf, 0.0f}) < 0.005f,
            std::format("the pair rests with its origin under where it was placed ({:.4f}, {:.4f}, {:.4f})", origin.x,
                        origin.y, origin.z));
    // One piece off the origin: the body is still where its origin was put, not its centre of mass, also when turned.
    const Shape arm{.kind = Shape::Kind::Sphere, .position = {1.0f, 0.0f, 0.0f}, .radius = 0.1f};
    const glm::quat turned = glm::angleAxis(1.0f, glm::vec3{0.0f, 1.0f, 0.0f});
    auto off_centre = world->add_dynamic_body({.shapes = {&arm, 1}, .position = {0.0f, 5.0f, 3.0f}, .rotation = turned});
    if (!c.expect(off_centre, "dynamic body of one piece off its origin added")) {
        return;
    }
    const glm::vec3 added_at = world->position(*off_centre);
    world->reset(*off_centre, {1.0f, 6.0f, 3.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    const glm::vec3 reset_to = world->position(*off_centre);
    c.check(glm::length(added_at - glm::vec3{0.0f, 5.0f, 3.0f}) < 1e-5f &&
                glm::length(reset_to - glm::vec3{1.0f, 6.0f, 3.0f}) < 1e-5f,
            "its position is its origin's, as added and after a reset");
    const Shape flat{.kind = Shape::Kind::Box, .half_extents = {1.0f, 0.0f, 1.0f}};
    c.check(!world->add_dynamic_body({.shapes = {&flat, 1}}) && !world->add_dynamic_body({}),
            "a body without volume, or without shapes, is refused");
}

} // namespace

bool run_physics_self_test()
{
    Checker checker;
    test_resting_and_bounce(checker);
    test_deadening(checker);
    test_rolling_on_slope(checker);
    test_dynamic_shapes(checker);
    test_rounded_shapes_match_meshes(checker);
    test_no_tunnelling(checker);
    test_step_allocations_and_time(checker);
    test_shape_switched_off(checker);
    test_many_bodies_allocations(checker);
    test_kinematic_carry(checker);
    test_kinematic_lift(checker);
    test_kinematic_turntable(checker);
    test_kinematic_sweep(checker);
    test_kinematic_allocations(checker);
    if (checker.failures() == 0) {
        log::info("Physics self test: all checks passed");
        return true;
    }
    log::error("Physics self test: {} check(s) failed", checker.failures());
    return false;
}

} // namespace kiln::physics

#include "kiln/physics/self_test.hpp"

#include "kiln/core/alloc_tracker.hpp"
#include "kiln/core/log.hpp"
#include "kiln/physics/physics.hpp"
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

constexpr float kDt = 1.0f / 240.0f; // the game's tick
constexpr float kGravity = 9.81f;
// Glass on wood (PLAN Step 8): the game's starting values.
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

std::optional<BodyId> add_static(Checker& c, World& world, const StaticShape& shape, std::string_view what)
{
    auto body = world.add_static_body(std::span{&shape, 1}, kWood);
    if (!c.expect(body, what)) {
        return std::nullopt;
    }
    return *body;
}

// A marble dropped onto a plank bounces a little, then rests on it at exactly its radius.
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
                    {.kind = StaticShape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                     .half_extents = {3.0f, 0.1f, 3.0f}, .convex_radius = 0.02f},
                    "floor box added")) {
        return;
    }
    const auto ray = world->cast_ray({0.3f, 5.0f, 0.2f}, {0.0f, -10.0f, 0.0f});
    c.check(ray && std::abs(ray->point.y) < 1e-5f && std::abs(ray->distance - 5.0f) < 1e-5f && ray->normal.y > 0.9999f,
            "a ray cast down hits the box's top face");
    c.check(!world->cast_ray({5.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f}), "a ray beside the box misses");
    auto marble = world->add_dynamic_sphere({.position = {0.0f, kRadius + kDrop, 0.0f}, .radius = kRadius,
                                             .density = kGlassDensity, .material = kGlass});
    if (!c.expect(marble, "dynamic sphere added")) {
        return;
    }
    const float expected_mass = kGlassDensity * 4.0f / 3.0f * std::numbers::pi_v<float> * kRadius * kRadius * kRadius;
    const float mass = world->mass(*marble);
    c.check(std::abs(mass - expected_mass) < 0.001f * expected_mass,
            std::format("mass is density x volume ({:.1f} kg, expected {:.1f})", mass, expected_mass));

    // The first bounce: after the velocity turns upwards, the highest point before it falls again.
    bool bounced = false;
    bool peaked = false;
    float peak = 0.0f;
    for (int i = 0; i < 4 * 240; ++i) {
        const float vy_before = world->linear_velocity(*marble).y;
        world->step(kDt);
        const float vy = world->linear_velocity(*marble).y;
        const float y = world->position(*marble).y;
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
    const glm::vec3 rest = world->position(*marble);
    const float speed = glm::length(world->linear_velocity(*marble));
    c.check(std::abs(rest.y - kRadius) < 0.001f,
            std::format("it rests on the box's top at its radius (centre {:.4f} m, expected {:.4f})", rest.y, kRadius));
    c.check(speed < 0.001f, std::format("it comes to rest ({:.5f} m/s after 4 s)", speed));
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
                    {.kind = StaticShape::Kind::Box, .rotation = tilt, .half_extents = {2.0f, kHalfThickness, 30.0f},
                     .convex_radius = 0.02f},
                    "slope added")) {
        return;
    }
    auto marble = world->add_dynamic_sphere({.position = normal * (kHalfThickness + kRadius), .radius = kRadius,
                                             .density = kGlassDensity, .material = kGlass});
    if (!c.expect(marble, "sphere added on the slope")) {
        return;
    }
    constexpr int kSteps = 240; // one second
    for (int i = 0; i < kSteps; ++i) {
        world->step(kDt);
    }
    const float t = static_cast<float>(kSteps) * kDt;
    const float expected = 5.0f / 7.0f * kGravity * std::sin(kAngle) * t;
    const glm::vec3 velocity = world->linear_velocity(*marble);
    const float speed = glm::dot(velocity, downhill);
    const float spin = glm::length(world->angular_velocity(*marble));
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
                        {.kind = StaticShape::Kind::Box, .half_extents = kHalf, .convex_radius = kRadius},
                        "rounded box added")) {
            return;
        }
        const StaticShape too_round{.kind = StaticShape::Kind::Box, .half_extents = kHalf,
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
                        {.kind = StaticShape::Kind::ConvexHull, .points = corners, .convex_radius = ramp.radius},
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
                        {.kind = StaticShape::Kind::Box, .half_extents = {2.0f, 0.01f, 2.0f}, .convex_radius = 0.005f},
                        "2 cm plank added")) {
            return;
        }
        auto ball = world->add_dynamic_sphere({.position = {0.0f, 1.0f, 0.0f}, .radius = 0.05f,
                                               .density = kGlassDensity, .material = {.restitution = 0.0f},
                                               .continuous = continuous});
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
                    {.kind = StaticShape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
                     .half_extents = {50.0f, 0.1f, 50.0f}, .convex_radius = 0.02f},
                    "floor added")) {
        return;
    }
    auto marble = world->add_dynamic_sphere({.position = {0.0f, 0.5f, 0.0f}, .radius = 0.5f,
                                             .density = kGlassDensity, .material = kGlass,
                                             .allow_sleeping = false});
    if (!c.expect(marble, "rolling sphere added")) {
        return;
    }
    world->set_linear_velocity(*marble, {2.0f, 0.0f, 0.0f});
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

// Steps stay allocation-free with more moving bodies too: Jolt's per-step broadphase array grows with them (F-028).
void test_many_bodies_allocations(Checker& c)
{
    log::info("Self test: physics, heap allocations with 300 moving spheres");
    auto world = make_world(c, "physics world created");
    if (!world) {
        return;
    }
    if (!add_static(c, *world,
                    {.kind = StaticShape::Kind::Box, .position = {0.0f, -0.1f, 0.0f},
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
        auto ball = world->add_dynamic_sphere({.position = position, .radius = 0.25f, .density = kGlassDensity,
                                               .material = kGlass, .allow_sleeping = false});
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

} // namespace

bool run_physics_self_test()
{
    Checker checker;
    test_resting_and_bounce(checker);
    test_rolling_on_slope(checker);
    test_rounded_shapes_match_meshes(checker);
    test_no_tunnelling(checker);
    test_step_allocations_and_time(checker);
    test_many_bodies_allocations(checker);
    if (checker.failures() == 0) {
        log::info("Physics self test: all checks passed");
        return true;
    }
    log::error("Physics self test: {} check(s) failed", checker.failures());
    return false;
}

} // namespace kiln::physics

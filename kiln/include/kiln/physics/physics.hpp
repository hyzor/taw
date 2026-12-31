#pragma once

// Rigid body physics: a thin wrapper over Jolt Physics (HANDBOOK A-048). The public API uses GLM types
// and small handles only; Jolt's headers are included by kiln/src/physics/ alone, so users don't pay their compile
// cost. Static, kinematic and dynamic bodies are all built from boxes, spheres, cylinders and rounded convex hulls.
//
// Conventions: metres, kilograms, seconds; Y up. Rounded shapes follow the convex radius model of
// procgen::rounded_prism() (HANDBOOK A-041): the shape's sharp extents are given, and its edges and corners are rounded
// by `convex_radius` inside them, so collision and rendered geometry agree exactly.
//
// Single-threaded: a World is stepped and queried from one thread. Stepping makes no heap allocations (for up to 4096
// moving bodies, and while its scratch memory suffices); its scratch memory and limits are allocated up front
// (WorldConfig).

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace kiln::physics {

// Jolt's process-wide setup: allocation hooks (through the global operator new, so the allocation tracker sees Jolt's
// heap use), trace and assert reporting, the type factory and its registered types. Exactly one may exist at a time,
// and it must outlive every World: declare it first.
class Runtime {
public:
    Runtime();
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    Runtime(Runtime&&) = delete;
    Runtime& operator=(Runtime&&) = delete;
};

struct WorldConfig {
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
    std::uint32_t max_bodies = 1024;
    std::uint32_t max_body_pairs = 1024;          // broadphase pairs considered per step
    std::uint32_t max_contact_constraints = 1024; // contacts solved per step
    // Per-step scratch memory, allocated once. If a step needs more, the rest comes from the heap: it still works, but
    // the allocation tracker reports allocations per frame, the sign to raise this.
    std::size_t temp_allocator_bytes = std::size_t{1} << 20;
};

// A body in a World. Stays valid until the World is destroyed.
struct BodyId {
    std::uint32_t value = ~0u;

    [[nodiscard]] constexpr bool valid() const noexcept { return value != ~0u; }
    friend constexpr bool operator==(BodyId, BodyId) = default;
};

// Surface response. Jolt combines two bodies' values as the geometric mean of their frictions and the larger
// restitution, or none where either is `deadening`.
struct BodyMaterial {
    float friction = 0.5f;    // Coulomb coefficient, >= 0
    float restitution = 0.0f; // 0 = no bounce, 1 = elastic
    bool deadening = false;   // nothing bounces off it, however elastic: 0 above only keeps it from adding a bounce
};

// Largest convex radius: Jolt clamps larger ones to it (its cDefaultConvexRadius), which would make the collision
// shape sharper than the rendered piece, so adding a body with one fails (HANDBOOK F-027).
inline constexpr float kMaxConvexRadius = 0.05f;

// One piece of a body, placed in the body's space (world space for a static body).
struct Shape {
    enum class Kind : std::uint8_t { Box, Sphere, Cylinder, ConvexHull };
    Kind kind = Kind::Box;
    glm::vec3 position{0.0f}; // of the shape's local origin
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 half_extents{0.5f};       // Box: sharp extents
    float radius = 0.5f;                // Sphere, Cylinder
    float half_height = 0.5f;           // Cylinder: along its local Y axis, sharp extent
    std::span<const glm::vec3> points;  // ConvexHull: sharp corners in the shape's local space; read during the call
    float convex_radius = 0.0f;         // Box, Cylinder, ConvexHull: edge and corner rounding inside the sharp
                                        // shape, 0 to kMaxConvexRadius (a cylinder's rims become quarter circles;
                                        // at most its radius and half height)
};

// A dynamic (simulated) body.
struct DynamicBodyDesc {
    std::span<const Shape> shapes; // at least one, in the body's own space; read during the call
    glm::vec3 position{0.0f};      // of the body's origin (its shapes may put the centre of mass elsewhere)
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    float density = 1000.0f; // kg/m³: the mass is density × volume (overlapping shapes count twice)
    BodyMaterial material{};
    float linear_damping = 0.0f;  // dv/dt = -c·v
    float angular_damping = 0.0f; // dω/dt = -c·ω
    bool continuous = true;       // continuous collision detection (linear cast), so a fast body can't tunnel
    bool allow_sleeping = true;   // may come to rest and stop simulating until something touches or moves it
};

struct RayHit {
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f}; // surface normal at the hit, unit length
    float distance = 0.0f;  // from the ray's origin
    BodyId body;
};

struct SphereContact {
    glm::vec3 point{0.0f};   // on the surface touched
    glm::vec3 normal{0.0f};  // of that surface, facing the sphere, unit length
    float separation = 0.0f; // gap between the sphere and the surface; negative when they overlap
    BodyId body;
};

class World {
public:
    // Needs a live Runtime.
    [[nodiscard]] static std::expected<World, std::string> create(const WorldConfig& config = {});

    World(World&& other) noexcept;
    World& operator=(World&& other) noexcept;
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    ~World();

    // One immovable body made of `shapes` (at least one). Static bodies never move themselves, but everything collides
    // with them; making connected pieces one body lets Jolt remove ghost contacts at their seams.
    [[nodiscard]] std::expected<BodyId, std::string> add_static_body(std::span<const Shape> shapes,
                                                                     const BodyMaterial& material);
    // A simulated body: falls, collides and is pushed.
    [[nodiscard]] std::expected<BodyId, std::string> add_dynamic_body(const DynamicBodyDesc& desc);
    // A body moved by the caller (a moving platform, a spinner): made of `shapes` (at least one) in its own space,
    // placed at `position` and `rotation`. Gravity and contacts don't move it, but it pushes and carries dynamic
    // bodies, which see its real velocity (friction carries a sphere resting on it). Move it with move_kinematic().
    [[nodiscard]] std::expected<BodyId, std::string> add_kinematic_body(std::span<const Shape> shapes,
                                                                        const BodyMaterial& material,
                                                                        const glm::vec3& position,
                                                                        const glm::quat& rotation);

    // Advances the simulation by `dt` seconds in one collision step. No heap allocations up to 4096 moving bodies
    // (HANDBOOK F-028) while the scratch memory suffices. False if the step exceeded max_body_pairs or
    // max_contact_constraints (logged once); the step still happened, possibly with contacts missing.
    bool step(float dt) noexcept;

    [[nodiscard]] glm::vec3 position(BodyId body) const noexcept;
    [[nodiscard]] glm::quat rotation(BodyId body) const noexcept;
    [[nodiscard]] glm::vec3 linear_velocity(BodyId body) const noexcept;  // of the centre of mass
    [[nodiscard]] glm::vec3 angular_velocity(BodyId body) const noexcept; // radians per second, world space
    [[nodiscard]] float mass(BodyId body) const noexcept;                 // 0 for static bodies
    [[nodiscard]] bool active(BodyId body) const noexcept;                // simulating (not asleep, not static)
    [[nodiscard]] bool kinematic(BodyId body) const noexcept;             // added by add_kinematic_body()

    // Switches one shape of a body off, or on again: `shape` is its index among those the body was made of. Nothing
    // collides with a shape that is off, and queries don't see it: a piece breaks out of a level without the level
    // becoming many bodies (whose seams a rolling body would feel). Wakes what sleeps on it. No heap allocation.
    void set_shape_enabled(BodyId body, std::size_t shape, bool enabled) noexcept;
    [[nodiscard]] bool shape_enabled(BodyId body, std::size_t shape) const noexcept;

    // Moves a kinematic body so that it reaches `position` and `rotation` at the end of the next step of `dt`
    // seconds: it gets the velocity that takes it there, so what rests on it is carried. Call before each step, with
    // that step's dt; a body not moved keeps its velocity. `dt` must be positive.
    void move_kinematic(BodyId body, const glm::vec3& position, const glm::quat& rotation, float dt) noexcept;
    // The velocity of the body's material at a world-space `point` (linear plus angular): zero for static bodies.
    // What a sphere rolling on the body moves relative to.
    [[nodiscard]] glm::vec3 point_velocity(BodyId body, const glm::vec3& point) const noexcept;

    // Moves a dynamic or kinematic body there at rest (zero velocities) and wakes it: a respawn, or a kinematic
    // body's teleport (move_kinematic() would give it the velocity to jump there in one step).
    void reset(BodyId body, const glm::vec3& position, const glm::quat& rotation) noexcept;
    void set_linear_velocity(BodyId body, const glm::vec3& velocity) noexcept;
    void set_angular_velocity(BodyId body, const glm::vec3& velocity) noexcept;
    // Applied during the next step only (Newtons at the centre of mass, Newton-metres, world space), waking the body if
    // it sleeps. An awake body's sleep timer keeps running, so tiny forces every step don't keep it awake.
    void add_force(BodyId body, const glm::vec3& force) noexcept;
    void add_torque(BodyId body, const glm::vec3& torque) noexcept;

    // The closest surface hit along origin + t·direction for t in [0, 1] (`direction`'s length is the ray's length).
    // Jolt's casts (rays and swept shapes) see boxes and convex hulls sharp, ignoring their convex radius; the
    // rounding applies to contacts (collide_sphere(), and the simulation). Fine for flat faces, not for edges.
    // `ignore` (if valid) is skipped, e.g. the body casting the ray.
    [[nodiscard]] std::optional<RayHit> cast_ray(const glm::vec3& origin, const glm::vec3& direction,
                                                 BodyId ignore = {}) const noexcept;
    // The deepest contact between a sphere at `centre` and the world's bodies, if any lies within `max_separation`
    // of touching. Uses the simulation's contact generation, so rounded shapes are seen rounded.
    [[nodiscard]] std::optional<SphereContact> collide_sphere(const glm::vec3& centre, float radius,
                                                              float max_separation) const noexcept;

private:
    struct Impl;
    explicit World(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace kiln::physics

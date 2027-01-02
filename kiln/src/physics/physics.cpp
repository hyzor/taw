#include "kiln/physics/physics.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/core/log.hpp"

// Jolt.h must come first: it sets up the configuration every other Jolt header depends on.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/IssueReporting.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ShapeFilter.h>
#include <Jolt/Physics/Collision/SimShapeFilter.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <format>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::physics {
namespace {

// --- Process-wide setup --------------------------------------------------------------------------------------------

// Jolt's allocation hooks, routed through the global operator new/delete so the allocation tracker (A-032) counts
// Jolt's heap use and ASan sees it like any other C++ allocation.
//
// Small blocks are recycled (HANDBOOK F-028): Jolt's broadphase rebuilds the moving bodies' tree whenever a body's
// bounds grow, which allocates a small array and frees it again every step while a body moves. Freed blocks of up
// to kLargestCachedBlock bytes go into a bounded free list per power-of-two size class instead of back to the heap,
// so steady-state steps make no heap allocations. Every block starts with a header holding its size class (the free
// hook isn't given the size).
// The payload must stay aligned like operator new's result. That alignment is __STDCPP_DEFAULT_NEW_ALIGNMENT__,
// not alignof(max_align_t): on Windows the latter is 8 while the former is 16, and Jolt's plain Allocate()
// assumes the default-new alignment (its hash maps store 16-byte-aligned bucket arrays). A max_align_t header
// put every payload at offset 8 on Windows and tripped that assumption (HANDBOOK F-034).
constexpr std::size_t kHeaderBytes = static_cast<std::size_t>(__STDCPP_DEFAULT_NEW_ALIGNMENT__);
constexpr std::size_t kSmallestCachedBlock = 16;
// 16 B to 16 KiB: the broadphase's per-step array is 4 bytes per moving body, so steps stay allocation-free up to
// 4096 moving bodies.
constexpr std::size_t kClassCount = 11;
constexpr std::size_t kLargestCachedBlock = kSmallestCachedBlock << (kClassCount - 1);
constexpr std::size_t kCachedBlocksPerClass = 32;
constexpr std::size_t kUncached = kClassCount; // header value of a block too large to cache

struct SmallBlockCache {
    std::mutex mutex; // Jolt may allocate from job threads if a thread pool is used later
    std::array<std::byte*, kClassCount> heads{}; // free lists threaded through the payloads
    std::array<std::size_t, kClassCount> counts{};
};
// Only the Jolt hooks use it; Runtime's destructor empties it.
SmallBlockCache g_block_cache;

std::size_t size_class(std::size_t size)
{
    if (size > kLargestCachedBlock) {
        return kUncached;
    }
    std::size_t cls = 0;
    while ((kSmallestCachedBlock << cls) < size) {
        ++cls;
    }
    return cls;
}

std::byte* next_free(std::byte* payload)
{
    std::byte* next = nullptr;
    std::memcpy(static_cast<void*>(&next), payload, sizeof(next));
    return next;
}

void* jolt_allocate(std::size_t size)
{
    const std::size_t cls = size_class(size);
    if (cls != kUncached) {
        const std::scoped_lock lock{g_block_cache.mutex};
        if (std::byte* payload = g_block_cache.heads[cls]; payload != nullptr) {
            g_block_cache.heads[cls] = next_free(payload);
            --g_block_cache.counts[cls];
            return payload;
        }
    }
    const std::size_t bytes = cls != kUncached ? kSmallestCachedBlock << cls : size;
    auto* base = static_cast<std::byte*>(::operator new(kHeaderBytes + bytes));
    std::memcpy(base, &cls, sizeof(cls));
    return base + kHeaderBytes;
}

void jolt_free(void* block)
{
    if (block == nullptr) {
        return;
    }
    auto* payload = static_cast<std::byte*>(block);
    std::byte* base = payload - kHeaderBytes;
    std::size_t cls = 0;
    std::memcpy(&cls, base, sizeof(cls));
    if (cls != kUncached) {
        const std::scoped_lock lock{g_block_cache.mutex};
        if (g_block_cache.counts[cls] < kCachedBlocksPerClass) {
            std::byte* head = g_block_cache.heads[cls];
            std::memcpy(payload, static_cast<const void*>(&head), sizeof(head));
            g_block_cache.heads[cls] = payload;
            ++g_block_cache.counts[cls];
            return;
        }
    }
    ::operator delete(base);
}

// Returns every cached block to the heap.
void drain_block_cache()
{
    const std::scoped_lock lock{g_block_cache.mutex};
    for (std::size_t cls = 0; cls < kClassCount; ++cls) {
        while (std::byte* payload = g_block_cache.heads[cls]) {
            g_block_cache.heads[cls] = next_free(payload);
            ::operator delete(payload - kHeaderBytes);
        }
        g_block_cache.counts[cls] = 0;
    }
}

void* jolt_reallocate(void* block, std::size_t old_size, std::size_t new_size)
{
    void* resized = jolt_allocate(new_size);
    if (block != nullptr) {
        std::memcpy(resized, block, std::min(old_size, new_size));
        jolt_free(block);
    }
    return resized;
}

// AlignedFree() isn't given the alignment, but the aligned operator delete must get the one operator new was given.
// So the block starts with `alignment` bytes of header (keeping the payload aligned) whose last word stores it.
// Offset of that word before the payload, in bytes (the pointers here are std::byte*).
constexpr std::ptrdiff_t kAlignmentWordOffset = sizeof(std::size_t);

void* jolt_aligned_allocate(std::size_t size, std::size_t alignment)
{
    const std::size_t align = std::max(alignment, static_cast<std::size_t>(__STDCPP_DEFAULT_NEW_ALIGNMENT__));
    auto* base = static_cast<std::byte*>(::operator new(size + align, std::align_val_t{align}));
    std::byte* payload = base + align;
    std::memcpy(payload - kAlignmentWordOffset, &align, sizeof(align));
    return payload;
}

void jolt_aligned_free(void* block)
{
    if (block == nullptr) {
        return;
    }
    auto* payload = static_cast<std::byte*>(block);
    std::size_t align = 0;
    std::memcpy(&align, payload - kAlignmentWordOffset, sizeof(align));
    ::operator delete(payload - align, std::align_val_t{align});
}

// Jolt reports through a printf-style hook. (clang-cl does not define __GNUC__, hence __clang__ too.)
#if defined(__GNUC__) || defined(__clang__)
[[gnu::format(printf, 1, 2)]]
#endif
// NOLINTNEXTLINE(cert-dcl50-cpp,modernize-avoid-variadic-functions): the signature is Jolt's TraceFunction
void jolt_trace(const char* format, ...)
{
    std::array<char, 1024> message{};
    std::va_list args;
    va_start(args, format); // NOLINT(cppcoreguidelines-pro-type-vararg,cppcoreguidelines-pro-bounds-array-to-pointer-decay)
    std::vsnprintf(message.data(), message.size(), format, args); // NOLINT(cppcoreguidelines-pro-type-vararg)
    va_end(args); // NOLINT(cppcoreguidelines-pro-type-vararg,cppcoreguidelines-pro-bounds-array-to-pointer-decay)
    log::info("Jolt: {}", message.data());
}

#if defined(JPH_ENABLE_ASSERTS)
// A failed Jolt assert is a programmer error, like KILN_ASSERT: report it and stop.
bool jolt_assert_failed(const char* expression, const char* message, const char* file, JPH::uint line)
{
    log::error("Jolt assert failed: {} ({}) at {}:{}", expression, message != nullptr ? message : "", file, line);
    std::abort();
}
#endif

// Owned by the live Runtime (there is at most one).
std::unique_ptr<JPH::Factory> g_factory;

// --- Layers --------------------------------------------------------------------------------------------------------

// Object layers: static bodies never collide with each other.
constexpr JPH::ObjectLayer kStaticLayer = 0;
constexpr JPH::ObjectLayer kMovingLayer = 1;
constexpr JPH::uint kLayerCount = 2;

// Broadphase layers, one per object layer: a separate tree for static bodies keeps them out of every update.
constexpr JPH::BroadPhaseLayer kStaticBroadPhase{0};
constexpr JPH::BroadPhaseLayer kMovingBroadPhase{1};

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    [[nodiscard]] JPH::uint GetNumBroadPhaseLayers() const override { return kLayerCount; }

    [[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
    {
        KILN_ASSERT(layer < kLayerCount, "unknown object layer");
        return layer == kStaticLayer ? kStaticBroadPhase : kMovingBroadPhase;
    }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    [[nodiscard]] const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
    {
        return layer == kStaticBroadPhase ? "static" : "moving";
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad_phase) const override
    {
        return layer == kMovingLayer || broad_phase == kMovingBroadPhase;
    }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
    {
        return a == kMovingLayer || b == kMovingLayer;
    }
};

// --- Conversions ---------------------------------------------------------------------------------------------------

JPH::Vec3 to_jolt(const glm::vec3& v)
{
    return {v.x, v.y, v.z};
}

JPH::Quat to_jolt(const glm::quat& q)
{
    return JPH::Quat{q.x, q.y, q.z, q.w}.Normalized();
}

glm::vec3 to_glm(JPH::Vec3Arg v)
{
    return {v.GetX(), v.GetY(), v.GetZ()};
}

glm::quat to_glm(JPH::QuatArg q)
{
    return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()};
}

JPH::BodyID to_jolt(BodyId body)
{
    return JPH::BodyID{body.value};
}

BodyId to_kiln(const JPH::BodyID& body)
{
    return BodyId{body.GetIndexAndSequenceNumber()};
}

// Creates a Jolt shape from its settings, or the reason it failed.
std::expected<JPH::RefConst<JPH::Shape>, std::string> create_shape(const JPH::ShapeSettings& settings)
{
    const JPH::ShapeSettings::ShapeResult result = settings.Create();
    if (result.HasError()) {
        return std::unexpected(std::string{result.GetError()});
    }
    return JPH::RefConst<JPH::Shape>{result.Get()};
}

static_assert(kMaxConvexRadius == JPH::cDefaultConvexRadius, "Jolt clamps convex radii to cDefaultConvexRadius");

// `density` (kg/m³) only matters to a body with a mass. `tag`: the shape's user data (ShapeSlot).
std::expected<JPH::RefConst<JPH::Shape>, std::string> create_shape(const Shape& shape, float density, std::size_t tag)
{
    const auto create = [density, tag](auto settings) {
        settings.SetDensity(density);
        settings.mUserData = tag;
        return create_shape(settings);
    };
    // Written so that NaN is out of range too.
    const bool radius_in_range = shape.convex_radius >= 0.0f && shape.convex_radius <= kMaxConvexRadius;
    if (shape.kind != Shape::Kind::Sphere && !radius_in_range) {
        return std::unexpected(std::format("convex radius {} is outside 0 to {} m", shape.convex_radius,
                                           kMaxConvexRadius));
    }
    switch (shape.kind) {
    case Shape::Kind::Box:
        return create(JPH::BoxShapeSettings{to_jolt(shape.half_extents), shape.convex_radius});
    case Shape::Kind::Sphere:
        return create(JPH::SphereShapeSettings{shape.radius});
    case Shape::Kind::Cylinder:
        // Jolt would lower a convex radius beyond the radius or half height silently; the rendered rim wouldn't match.
        if (!(shape.radius > 0.0f) || !(shape.half_height > 0.0f) || shape.convex_radius > shape.radius ||
            shape.convex_radius > shape.half_height) {
            return std::unexpected(std::format("cylinder of radius {} m, half height {} m can't take convex radius {} m",
                                               shape.radius, shape.half_height, shape.convex_radius));
        }
        return create(JPH::CylinderShapeSettings{shape.half_height, shape.radius, shape.convex_radius});
    case Shape::Kind::ConvexHull: {
        std::vector<JPH::Vec3> points; // load time only
        points.reserve(shape.points.size());
        for (const glm::vec3& p : shape.points) {
            points.push_back(to_jolt(p));
        }
        JPH::ConvexHullShapeSettings hull{points.data(), static_cast<int>(points.size()), shape.convex_radius};
        // Jolt lowers the radius where shrinking the hull moves a corner further than this (acute edges, such as a
        // steep ramp's top). That shrinking is exact where three faces meet, as in procgen's prisms, and it is what
        // rounded_prism() renders, so keep the requested radius.
        hull.mMaxErrorConvexRadius = std::numeric_limits<float>::max();
        auto created = create(std::move(hull));
        if (created) {
            const float radius = static_cast<const JPH::ConvexHullShape&>(**created).GetConvexRadius();
            if (std::abs(radius - shape.convex_radius) > 1e-6f) {
                return std::unexpected(std::format("convex hull's radius became {} m instead of {} m", radius,
                                                   shape.convex_radius));
            }
        }
        return created;
    }
    }
    return std::unexpected("unknown shape kind");
}

// What a World keeps of each shape of its bodies, to switch it off (World::set_shape_enabled()). A Jolt shape's user data is
// its index here plus one, a body's user data the index of its first shape.
struct ShapeSlot {
    JPH::AABox bounds; // in the space the shape was given in: the world's for a static body, the body's for others
    bool enabled = true;
};

bool enabled(const std::vector<ShapeSlot>& slots, const JPH::Shape* shape) noexcept
{
    const JPH::uint64 tag = shape->GetUserData(); // 0: a compound, whose pieces are asked for next
    return tag == 0 || slots[static_cast<std::size_t>(tag - 1)].enabled;
}

// For the simulation, continuous collision included.
class SimulatedShapes final : public JPH::SimShapeFilter {
public:
    explicit SimulatedShapes(const std::vector<ShapeSlot>& slots) noexcept : slots_{&slots} {}

    bool ShouldCollide(const JPH::Body&, const JPH::Shape* a, const JPH::SubShapeID&, const JPH::Body&,
                       const JPH::Shape* b, const JPH::SubShapeID&) const override
    {
        return enabled(*slots_, a) && enabled(*slots_, b);
    }

private:
    const std::vector<ShapeSlot>* slots_;
};

// For queries: the shape asking has no slot.
class QueriedShapes final : public JPH::ShapeFilter {
public:
    explicit QueriedShapes(const std::vector<ShapeSlot>& slots) noexcept : slots_{&slots} {}

    bool ShouldCollide(const JPH::Shape* shape, const JPH::SubShapeID&) const override { return enabled(*slots_, shape); }
    bool ShouldCollide(const JPH::Shape*, const JPH::SubShapeID&, const JPH::Shape* shape,
                       const JPH::SubShapeID&) const override
    {
        return enabled(*slots_, shape);
    }

private:
    const std::vector<ShapeSlot>* slots_;
};

// Highest angular speed Jolt allows a body. Its default (15π rad/s) would cap a 0.5 m ball's rolling speed at
// ~24 m/s and a smaller ball's much lower; this only guards against numerical blow-ups.
constexpr float kMaxAngularVelocity = 200.0f * std::numbers::pi_v<float>;
// What sleeps this near a shape that is switched may rest on it, in metres: contacts keep a small gap.
constexpr float kWakeMargin = 0.05f;
// Jobs alive at once in the single-threaded job system (each is run as soon as it is added).
constexpr JPH::uint kMaxJobs = JPH::cMaxPhysicsJobs;

} // namespace

// --- Runtime -------------------------------------------------------------------------------------------------------

Runtime::Runtime()
{
    KILN_ASSERT(g_factory == nullptr, "only one physics::Runtime may exist at a time");
    JPH::Allocate = jolt_allocate;
    JPH::Reallocate = jolt_reallocate;
    JPH::Free = jolt_free;
    JPH::AlignedAllocate = jolt_aligned_allocate;
    JPH::AlignedFree = jolt_aligned_free;
    JPH::Trace = jolt_trace;
    JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = jolt_assert_failed;)
    g_factory = std::make_unique<JPH::Factory>();
    JPH::Factory::sInstance = g_factory.get();
    JPH::RegisterTypes();
    log::info("Jolt {}.{}.{}", JPH_VERSION_MAJOR, JPH_VERSION_MINOR, JPH_VERSION_PATCH);
}

Runtime::~Runtime()
{
    JPH::UnregisterTypes();
    JPH::Factory::sInstance = nullptr;
    g_factory.reset();
    drain_block_cache();
}

// --- World ---------------------------------------------------------------------------------------------------------

// Declaration order is destruction order reversed: the system references the layer objects, the allocator and
// the job system, so they are declared first.
struct World::Impl {
    explicit Impl(const WorldConfig& config) : temp_allocator{static_cast<JPH::uint>(config.temp_allocator_bytes)}, jobs{kMaxJobs} {}

    BroadPhaseLayers broad_phase_layers;
    ObjectVsBroadPhase object_vs_broad_phase;
    ObjectPairs object_pairs;
    JPH::TempAllocatorImplWithMallocFallback temp_allocator;
    JPH::JobSystemSingleThreaded jobs;
    std::vector<ShapeSlot> slots; // every body's shapes, in the order they were added
    SimulatedShapes simulated_shapes{slots};
    JPH::PhysicsSystem system;
    bool reported_step_error = false;

    [[nodiscard]] JPH::BodyInterface& bodies() noexcept { return system.GetBodyInterfaceNoLock(); }
    [[nodiscard]] const JPH::BodyInterface& bodies() const noexcept { return system.GetBodyInterfaceNoLock(); }

    [[nodiscard]] std::expected<BodyId, std::string> add_body(JPH::BodyCreationSettings& settings,
                                                              JPH::EActivation activation,
                                                              std::span<const ShapeSlot> shapes, std::string_view what)
    {
        settings.mUserData = slots.size();
        const JPH::BodyID body = bodies().CreateAndAddBody(settings, activation);
        if (body.IsInvalid()) {
            return std::unexpected(std::format("{}: the world's body limit is reached", what));
        }
        slots.insert(slots.end(), shapes.begin(), shapes.end());
        // Nothing to forget yet, but Jolt's list for it grows now rather than at a set_shape_enabled() in play.
        bodies().InvalidateContactCache(body);
        return to_kiln(body);
    }
};

std::expected<World, std::string> World::create(const WorldConfig& config)
{
    if (g_factory == nullptr) {
        return std::unexpected("physics world: no physics::Runtime exists");
    }
    if (config.max_bodies == 0 || config.max_body_pairs == 0 || config.max_contact_constraints == 0 ||
        config.temp_allocator_bytes == 0) {
        return std::unexpected("physics world: limits must be positive");
    }
    if (config.temp_allocator_bytes > std::numeric_limits<JPH::uint>::max()) {
        return std::unexpected("physics world: temp_allocator_bytes must fit 32 bits");
    }
    auto impl = std::make_unique<Impl>(config);
    impl->system.Init(config.max_bodies, 0, config.max_body_pairs, config.max_contact_constraints,
                      impl->broad_phase_layers, impl->object_vs_broad_phase, impl->object_pairs);
    impl->system.SetSimShapeFilter(&impl->simulated_shapes);
    impl->system.SetGravity(to_jolt(config.gravity));
    impl->system.SetCombineRestitution([](const JPH::Body& a, const JPH::SubShapeID&, const JPH::Body& b,
                                          const JPH::SubShapeID&) {
        const bool deadened = a.GetRestitution() < 0.0f || b.GetRestitution() < 0.0f; // to_jolt_restitution()
        return deadened ? 0.0f : std::max(a.GetRestitution(), b.GetRestitution());
    });
    return World{std::move(impl)};
}

World::World(std::unique_ptr<Impl> impl) noexcept : impl_{std::move(impl)} {}
World::World(World&& other) noexcept = default;
World& World::operator=(World&& other) noexcept = default;
// Destroying the PhysicsSystem destroys the bodies still in it.
World::~World() = default;

namespace {

// Jolt keeps one number per body and asks us to combine two: a negative one marks a deadening body.
float to_jolt_restitution(const BodyMaterial& material) noexcept
{
    return material.deadening ? -1.0f : material.restitution;
}

// One Jolt shape from a body's pieces, in the body's space.
struct BodyShape {
    JPH::RefConst<JPH::Shape> shape;
    std::vector<ShapeSlot> slots; // one per piece, for the World to keep once the body exists
    // Where the single piece's origin is in the body's space (identity for a compound, which places its pieces).
    JPH::Vec3 position = JPH::Vec3::sZero();
    JPH::Quat rotation = JPH::Quat::sIdentity();
};

// Jolt's default; bodies without a mass don't care.
constexpr float kDefaultDensity = 1000.0f;

// A compound needs two or more sub-shapes; a single shape keeps its own placement, which the caller applies.
// `first_slot`: the index its first piece gets among the World's.
std::expected<BodyShape, std::string> create_body_shape(std::span<const Shape> shapes, std::string_view what,
                                                        std::size_t first_slot, float density = kDefaultDensity)
{
    if (shapes.empty()) {
        return std::unexpected(std::format("{}: no shapes", what));
    }
    std::vector<ShapeSlot> slots;
    slots.reserve(shapes.size());
    const auto add_slot = [&](const JPH::Shape& shape, const Shape& placed) {
        slots.push_back({.bounds = shape.GetWorldSpaceBounds(
                             JPH::Mat44::sRotationTranslation(to_jolt(placed.rotation), to_jolt(placed.position)) *
                                 JPH::Mat44::sTranslation(shape.GetCenterOfMass()),
                             JPH::Vec3::sOne())});
    };
    if (shapes.size() == 1) {
        auto single = create_shape(shapes.front(), density, first_slot + 1);
        if (!single) {
            return std::unexpected(std::format("{} shape: {}", what, single.error()));
        }
        add_slot(**single, shapes.front());
        return BodyShape{.shape = *single,
                         .slots = std::move(slots),
                         .position = to_jolt(shapes.front().position),
                         .rotation = to_jolt(shapes.front().rotation)};
    }
    JPH::StaticCompoundShapeSettings compound;
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        auto sub_shape = create_shape(shapes[i], density, first_slot + i + 1);
        if (!sub_shape) {
            return std::unexpected(std::format("{} shape {}: {}", what, i, sub_shape.error()));
        }
        add_slot(**sub_shape, shapes[i]);
        compound.AddShape(to_jolt(shapes[i].position), to_jolt(shapes[i].rotation), sub_shape->GetPtr());
    }
    auto created = create_shape(compound);
    if (!created) {
        return std::unexpected(std::format("{}: {}", what, created.error()));
    }
    return BodyShape{.shape = *created, .slots = std::move(slots)};
}

// Likewise for a body that moves: its origin is where the caller places the body, so a single piece placed off that
// origin is wrapped in a rotated/translated shape to keep its offset.
std::expected<BodyShape, std::string> create_moving_shape(std::span<const Shape> shapes, std::string_view what,
                                                          std::size_t first_slot, float density = kDefaultDensity)
{
    auto shape = create_body_shape(shapes, what, first_slot, density);
    if (!shape) {
        return std::unexpected(shape.error());
    }
    if (shape->position == JPH::Vec3::sZero() && shape->rotation == JPH::Quat::sIdentity()) {
        return shape;
    }
    auto offset =
        create_shape(JPH::RotatedTranslatedShapeSettings{shape->position, shape->rotation, shape->shape.GetPtr()});
    if (!offset) {
        return std::unexpected(std::format("{}: {}", what, offset.error()));
    }
    return BodyShape{.shape = *offset, .slots = std::move(shape->slots)};
}

} // namespace

std::expected<BodyId, std::string> World::add_static_body(std::span<const Shape> shapes,
                                                          const BodyMaterial& material)
{
    auto shape = create_body_shape(shapes, "static body", impl_->slots.size());
    if (!shape) {
        return std::unexpected(shape.error());
    }
    // The body sits at the single piece's placement (or the origin for a compound).
    JPH::BodyCreationSettings settings{shape->shape, shape->position, shape->rotation, JPH::EMotionType::Static,
                                       kStaticLayer};
    settings.mFriction = material.friction;
    settings.mRestitution = to_jolt_restitution(material);
    return impl_->add_body(settings, JPH::EActivation::DontActivate, shape->slots, "static body");
}

std::expected<BodyId, std::string> World::add_kinematic_body(std::span<const Shape> shapes,
                                                             const BodyMaterial& material, const glm::vec3& position,
                                                             const glm::quat& rotation)
{
    auto shape = create_moving_shape(shapes, "kinematic body", impl_->slots.size());
    if (!shape) {
        return std::unexpected(shape.error());
    }
    JPH::BodyCreationSettings settings{shape->shape, to_jolt(position), to_jolt(rotation), JPH::EMotionType::Kinematic,
                                       kMovingLayer};
    settings.mFriction = material.friction;
    settings.mRestitution = to_jolt_restitution(material);
    settings.mMaxAngularVelocity = kMaxAngularVelocity;
    return impl_->add_body(settings, JPH::EActivation::Activate, shape->slots, "kinematic body");
}

std::expected<BodyId, std::string> World::add_dynamic_body(const DynamicBodyDesc& desc)
{
    if (!(desc.density > 0.0f)) {
        return std::unexpected("dynamic body: the density must be positive");
    }
    auto shape = create_moving_shape(desc.shapes, "dynamic body", impl_->slots.size(), desc.density);
    if (!shape) {
        return std::unexpected(shape.error());
    }
    // A flat or empty shape: Jolt would assert on the body's inertia instead.
    if (const float mass = shape->shape->GetMassProperties().mMass; !(mass > 0.0f) || !std::isfinite(mass)) {
        return std::unexpected(std::format("dynamic body: its shapes have no usable volume (mass {} kg)", mass));
    }
    JPH::BodyCreationSettings settings{shape->shape, to_jolt(desc.position), to_jolt(desc.rotation),
                                       JPH::EMotionType::Dynamic, kMovingLayer};
    settings.mFriction = desc.material.friction;
    settings.mRestitution = to_jolt_restitution(desc.material);
    settings.mLinearDamping = desc.linear_damping;
    settings.mAngularDamping = desc.angular_damping;
    settings.mMotionQuality = desc.continuous ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
    settings.mAllowSleeping = desc.allow_sleeping;
    settings.mMaxAngularVelocity = kMaxAngularVelocity;
    // Smooth rolling across the seams between a static body's pieces (no ghost contacts on internal edges).
    settings.mEnhancedInternalEdgeRemoval = true;
    return impl_->add_body(settings, JPH::EActivation::Activate, shape->slots, "dynamic body");
}

bool World::step(float dt) noexcept
{
    const JPH::EPhysicsUpdateError error = impl_->system.Update(dt, 1, &impl_->temp_allocator, &impl_->jobs);
    if (error == JPH::EPhysicsUpdateError::None) {
        return true;
    }
    if (!impl_->reported_step_error) { // once: it would repeat every tick
        impl_->reported_step_error = true;
        log::error("Physics step ran out of a limit (Jolt error flags {:#x}): raise WorldConfig's limits",
                   static_cast<unsigned>(error));
    }
    return false;
}

glm::vec3 World::position(BodyId body) const noexcept
{
    return to_glm(impl_->bodies().GetPosition(to_jolt(body)));
}

glm::quat World::rotation(BodyId body) const noexcept
{
    return to_glm(impl_->bodies().GetRotation(to_jolt(body)));
}

glm::vec3 World::linear_velocity(BodyId body) const noexcept
{
    return to_glm(impl_->bodies().GetLinearVelocity(to_jolt(body)));
}

glm::vec3 World::angular_velocity(BodyId body) const noexcept
{
    return to_glm(impl_->bodies().GetAngularVelocity(to_jolt(body)));
}

float World::mass(BodyId body) const noexcept
{
    const JPH::BodyLockRead lock{impl_->system.GetBodyLockInterfaceNoLock(), to_jolt(body)};
    if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) {
        return 0.0f;
    }
    return 1.0f / lock.GetBody().GetMotionProperties()->GetInverseMass();
}

bool World::active(BodyId body) const noexcept
{
    return impl_->bodies().IsActive(to_jolt(body));
}

bool World::kinematic(BodyId body) const noexcept
{
    return impl_->bodies().GetMotionType(to_jolt(body)) == JPH::EMotionType::Kinematic;
}

void World::set_shape_enabled(BodyId body, std::size_t shape, bool enabled) noexcept
{
    const JPH::BodyID id = to_jolt(body);
    const std::size_t slot = static_cast<std::size_t>(impl_->bodies().GetUserData(id)) + shape;
    KILN_ASSERT(slot < impl_->slots.size(), "the body has no such shape");
    ShapeSlot& changed = impl_->slots[slot];
    if (changed.enabled == enabled) {
        return;
    }
    changed.enabled = enabled;
    // A pair that hasn't moved keeps its contacts from the step before without asking the filter again, and what sleeps
    // isn't looked at.
    impl_->bodies().InvalidateContactCache(id);
    const bool in_world_space = impl_->bodies().GetMotionType(id) == JPH::EMotionType::Static;
    JPH::AABox around = in_world_space ? changed.bounds : changed.bounds.Transformed(impl_->bodies().GetWorldTransform(id));
    around.ExpandBy(JPH::Vec3::sReplicate(kWakeMargin));
    impl_->bodies().ActivateBodiesInAABox(around, {}, {});
}

bool World::shape_enabled(BodyId body, std::size_t shape) const noexcept
{
    const std::size_t slot = static_cast<std::size_t>(impl_->bodies().GetUserData(to_jolt(body))) + shape;
    KILN_ASSERT(slot < impl_->slots.size(), "the body has no such shape");
    return impl_->slots[slot].enabled;
}

void World::reset(BodyId body, const glm::vec3& position, const glm::quat& rotation) noexcept
{
    const JPH::BodyID id = to_jolt(body);
    impl_->bodies().SetPositionAndRotation(id, to_jolt(position), to_jolt(rotation), JPH::EActivation::Activate);
    impl_->bodies().SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
}

void World::move_kinematic(BodyId body, const glm::vec3& position, const glm::quat& rotation, float dt) noexcept
{
    KILN_ASSERT(dt > 0.0f, "move_kinematic needs a positive time step");
    impl_->bodies().MoveKinematic(to_jolt(body), to_jolt(position), to_jolt(rotation), dt);
}

glm::vec3 World::point_velocity(BodyId body, const glm::vec3& point) const noexcept
{
    return to_glm(impl_->bodies().GetPointVelocity(to_jolt(body), to_jolt(point)));
}

void World::set_linear_velocity(BodyId body, const glm::vec3& velocity) noexcept
{
    impl_->bodies().SetLinearVelocity(to_jolt(body), to_jolt(velocity));
}

void World::set_angular_velocity(BodyId body, const glm::vec3& velocity) noexcept
{
    impl_->bodies().SetAngularVelocity(to_jolt(body), to_jolt(velocity));
}

namespace {

// Wake a sleeping body, but don't "activate" an awake one: Jolt's ActivateBodies() also resets the sleep timer of an
// active body, so a small force applied every step (rolling resistance settling a ball) would keep it from ever
// falling asleep (HANDBOOK F-031).
JPH::EActivation wake_if_asleep(const JPH::BodyInterface& bodies, JPH::BodyID body) noexcept
{
    return bodies.IsActive(body) ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
}

} // namespace

void World::add_force(BodyId body, const glm::vec3& force) noexcept
{
    const JPH::BodyID id = to_jolt(body);
    impl_->bodies().AddForce(id, to_jolt(force), wake_if_asleep(impl_->bodies(), id));
}

void World::add_torque(BodyId body, const glm::vec3& torque) noexcept
{
    const JPH::BodyID id = to_jolt(body);
    impl_->bodies().AddTorque(id, to_jolt(torque), wake_if_asleep(impl_->bodies(), id));
}

std::optional<RayHit> World::cast_ray(const glm::vec3& origin, const glm::vec3& direction,
                                      BodyId ignore) const noexcept
{
    const JPH::RRayCast ray{to_jolt(origin), to_jolt(direction)};
    JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
    const JPH::IgnoreSingleBodyFilter filter{to_jolt(ignore)}; // an invalid ID matches no body
    impl_->system.GetNarrowPhaseQuery().CastRay(ray, {}, collector, {}, {}, filter, QueriedShapes{impl_->slots});
    if (!collector.HadHit()) {
        return std::nullopt;
    }
    const JPH::RayCastResult& result = collector.mHit;
    const JPH::RVec3 point = ray.GetPointOnRay(result.mFraction);
    const JPH::BodyLockRead lock{impl_->system.GetBodyLockInterfaceNoLock(), result.mBodyID};
    if (!lock.Succeeded()) {
        return std::nullopt;
    }
    return RayHit{.point = to_glm(point),
                  .normal = to_glm(lock.GetBody().GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point)),
                  .distance = result.mFraction * glm::length(direction),
                  .body = to_kiln(result.mBodyID)};
}

std::optional<SphereContact> World::collide_sphere(const glm::vec3& centre, float radius,
                                                  float max_separation) const noexcept
{
    JPH::SphereShape sphere{radius};
    sphere.SetEmbedded(); // on the stack: the query's reference must not delete it
    JPH::CollideShapeSettings settings;
    settings.mMaxSeparationDistance = max_separation;
    // For collide queries the "closest" hit is the deepest one.
    JPH::ClosestHitCollisionCollector<JPH::CollideShapeCollector> collector;
    impl_->system.GetNarrowPhaseQuery().CollideShape(&sphere, JPH::Vec3::sOne(),
                                                     JPH::RMat44::sTranslation(to_jolt(centre)), settings,
                                                     JPH::RVec3::sZero(), collector, {}, {}, {},
                                                     QueriedShapes{impl_->slots});
    if (!collector.HadHit()) {
        return std::nullopt;
    }
    const JPH::CollideShapeResult& hit = collector.mHit;
    // The penetration axis is the way to push the body out of the sphere, so the surface faces against it.
    return SphereContact{.point = to_glm(hit.mContactPointOn2),
                         .normal = to_glm(-hit.mPenetrationAxis.Normalized()),
                         .separation = -hit.mPenetrationDepth,
                         .body = to_kiln(hit.mBodyID2)};
}

} // namespace kiln::physics

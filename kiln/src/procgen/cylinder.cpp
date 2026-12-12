#include "kiln/procgen/cylinder.hpp"

#include "kiln/core/assert.hpp"

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace kiln::procgen {
namespace {

// A point of the profile in the (radial, y) plane, with its normal there and its arc length from the bottom centre.
struct ProfilePoint {
    glm::vec2 position;
    glm::vec2 normal;
    float v;
};

} // namespace

MeshData cylinder(const CylinderDesc& desc)
{
    const float radius = desc.radius;
    const float half_height = desc.height * 0.5f;
    const float rim = desc.rim_radius;
    // A rim as round as the radius would shrink the caps to a point, which the ring and fan topology doesn't handle.
    KILN_ASSERT(rim > 0.0f && rim < radius && rim <= half_height,
                "cylinder: rim_radius must be > 0, below the radius and at most half the height");
    const std::uint32_t around = std::clamp(desc.segments, 3U, kMaxCylinderSegments);
    const std::uint32_t rim_steps = std::clamp(desc.rim_segments, 1U, kMaxBevelSegments);

    // The profile from the bottom cap's edge, round the bottom rim, up the side and round the top rim to the top cap's
    // edge; the rims are quarter circles around the core (radius - rim, ±(half_height - rim)).
    std::vector<ProfilePoint> profile; // load time only
    profile.reserve((2 * std::size_t{rim_steps}) + 2);
    const float core_radius = radius - rim;
    const float core_y = half_height - rim;
    const float quarter = std::numbers::pi_v<float> / 2.0f;
    float v = core_radius; // the bottom cap, from the centre to its edge
    for (int side = 0; side < 2; ++side) {
        const float y = side == 0 ? -core_y : core_y;
        if (side == 1) {
            v += 2.0f * core_y; // up the side
        }
        // With no straight side (rim == half height) the top rim starts where the bottom one ended: don't repeat it.
        for (std::uint32_t k = side == 1 && core_y <= 0.0f ? 1 : 0; k <= rim_steps; ++k) {
            // From straight down to straight out (bottom), then from straight out to straight up (top).
            const float t = static_cast<float>(k) / static_cast<float>(rim_steps);
            const float phi = (side == 0 ? -quarter : 0.0f) + (t * quarter);
            const glm::vec2 normal{std::cos(phi), std::sin(phi)};
            profile.push_back({.position = glm::vec2{core_radius, y} + (rim * normal),
                               .normal = normal,
                               .v = v + (rim * t * quarter)});
        }
        v += rim * quarter;
    }

    MeshData mesh;
    const std::size_t ring_size = std::size_t{around} + 1; // the seam's vertex repeats at u = 2π radius
    mesh.vertices.reserve((profile.size() * ring_size) + 2);
    mesh.indices.reserve(((profile.size() - 1) * around * 6) + (2 * std::size_t{around} * 3));
    const float circumference = 2.0f * std::numbers::pi_v<float> * radius;
    for (const ProfilePoint& p : profile) {
        for (std::uint32_t i = 0; i <= around; ++i) {
            const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i % around) /
                                static_cast<float>(around);
            const glm::vec3 radial{std::cos(angle), 0.0f, std::sin(angle)};
            mesh.vertices.push_back({.position = (radial * p.position.x) + glm::vec3{0.0f, p.position.y, 0.0f},
                                     .normal = glm::normalize((radial * p.normal.x) +
                                                              glm::vec3{0.0f, p.normal.y, 0.0f}),
                                     .uv = {circumference * static_cast<float>(i) / static_cast<float>(around), p.v}});
        }
    }
    // Angle grows from +X towards +Z, which seen from outside runs right to left, so (lower, upper, next lower) is
    // counter-clockwise.
    for (std::size_t ring = 0; ring + 1 < profile.size(); ++ring) {
        const auto lower = static_cast<std::uint32_t>(ring * ring_size);
        const auto upper = static_cast<std::uint32_t>((ring + 1) * ring_size);
        for (std::uint32_t i = 0; i < around; ++i) {
            mesh.indices.insert(mesh.indices.end(), {lower + i, upper + i, lower + i + 1});
            mesh.indices.insert(mesh.indices.end(), {lower + i + 1, upper + i, upper + i + 1});
        }
    }
    // The caps: fans around a centre vertex. Seen from below, the bottom ring runs counter-clockwise as the angle grows.
    const auto bottom_centre = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({.position = {0.0f, -half_height, 0.0f}, .normal = {0.0f, -1.0f, 0.0f},
                             .uv = {0.0f, profile.front().v}});
    const auto top_centre = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({.position = {0.0f, half_height, 0.0f}, .normal = {0.0f, 1.0f, 0.0f},
                             .uv = {0.0f, profile.back().v}});
    const auto top_ring = static_cast<std::uint32_t>((profile.size() - 1) * ring_size);
    for (std::uint32_t i = 0; i < around; ++i) {
        mesh.indices.insert(mesh.indices.end(), {bottom_centre, i, i + 1});
        mesh.indices.insert(mesh.indices.end(), {top_centre, top_ring + i + 1, top_ring + i});
    }
    return mesh;
}

} // namespace kiln::procgen

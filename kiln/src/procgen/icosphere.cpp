#include "kiln/procgen/icosphere.hpp"

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kiln::procgen {
namespace {

using Triangle = std::array<std::uint32_t, 3>;

// Below this distance from the Y axis a vertex is a pole: its longitude is undefined.
constexpr float kPoleEpsilon = 1e-6f;

// Splits every triangle into four, adding one shared vertex per edge (on the unit sphere).
void subdivide(std::vector<glm::vec3>& positions, std::vector<Triangle>& triangles)
{
    std::unordered_map<std::uint64_t, std::uint32_t> midpoints; // edge (lower index, higher index) → new vertex
    midpoints.reserve(triangles.size() * 3 / 2);
    const auto midpoint = [&](std::uint32_t a, std::uint32_t b) {
        const std::uint64_t key = (std::uint64_t{std::min(a, b)} << 32U) | std::max(a, b);
        const auto [it, inserted] = midpoints.try_emplace(key, static_cast<std::uint32_t>(positions.size()));
        if (inserted) {
            positions.push_back(glm::normalize(positions[a] + positions[b]));
        }
        return it->second;
    };

    std::vector<Triangle> next;
    next.reserve(triangles.size() * 4);
    for (const auto [a, b, c] : triangles) {
        const std::uint32_t ab = midpoint(a, b);
        const std::uint32_t bc = midpoint(b, c);
        const std::uint32_t ca = midpoint(c, a);
        // Corners keep the parent's winding; the centre triangle (ab, bc, ca) winds the same way.
        next.push_back({a, ab, ca});
        next.push_back({b, bc, ab});
        next.push_back({c, ca, bc});
        next.push_back({ab, bc, ca});
    }
    triangles = std::move(next);
}

[[nodiscard]] bool is_pole(const glm::vec3& p) noexcept
{
    return std::abs(p.x) < kPoleEpsilon && std::abs(p.z) < kPoleEpsilon;
}

[[nodiscard]] glm::vec2 equirectangular_uv(const glm::vec3& p) noexcept
{
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    float u = std::atan2(p.z, p.x) / kTwoPi; // -0.5..0.5, 0 at +X, 0.25 at +Z
    if (u < 0.0f) {
        u += 1.0f;
    }
    const float v = std::acos(std::clamp(p.y, -1.0f, 1.0f)) / std::numbers::pi_v<float>;
    return {u, v};
}

} // namespace

MeshData icosphere(std::uint32_t subdivisions)
{
    subdivisions = std::min(subdivisions, kMaxIcosphereSubdivisions);

    // The regular icosahedron: three orthogonal golden rectangles. Faces wind counter-clockwise from outside.
    constexpr float kPhi = std::numbers::phi_v<float>;
    std::vector<glm::vec3> positions{{-1, kPhi, 0}, {1, kPhi, 0}, {-1, -kPhi, 0}, {1, -kPhi, 0},
                                     {0, -1, kPhi}, {0, 1, kPhi}, {0, -1, -kPhi}, {0, 1, -kPhi},
                                     {kPhi, 0, -1}, {kPhi, 0, 1}, {-kPhi, 0, -1}, {-kPhi, 0, 1}};
    for (glm::vec3& p : positions) {
        p = glm::normalize(p);
    }
    std::vector<Triangle> triangles{{0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11},
                                    {1, 5, 9},  {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                    {3, 9, 4},  {3, 4, 2},  {3, 2, 6},   {3, 6, 8},  {3, 8, 9},
                                    {4, 9, 5},  {2, 4, 11}, {6, 2, 10},  {8, 6, 7},  {9, 8, 1}};

    // The final vertex count is known (10 * 4^n + 2): reserve once instead of regrowing at every level.
    positions.reserve((std::size_t{10} << (2U * subdivisions)) + 2);
    for (std::uint32_t i = 0; i < subdivisions; ++i) {
        subdivide(positions, triangles);
    }

    MeshData mesh;
    // Seam and pole copies add a few vertices per subdivision level (on the order of sqrt(V)); a rough margin.
    mesh.vertices.reserve(positions.size() + (positions.size() / 8) + 16);
    for (const glm::vec3& p : positions) {
        mesh.vertices.push_back(Vertex{.position = p, .normal = p, .uv = equirectangular_uv(p)});
    }
    mesh.indices.reserve(triangles.size() * 3);

    // Triangles crossing the u seam (at +X) would interpolate u backwards across the whole texture: they use copies
    // of their low-u vertices with u + 1. Pole vertices have no longitude: each triangle gets its own copy with the
    // average u of its other two vertices, so the texture doesn't twist into the pole.
    std::unordered_map<std::uint32_t, std::uint32_t> seam_copies;
    for (Triangle triangle : triangles) {
        float min_u = 1.0f;
        float max_u = 0.0f;
        for (const std::uint32_t index : triangle) {
            if (!is_pole(positions[index])) {
                min_u = std::min(min_u, mesh.vertices[index].uv.x);
                max_u = std::max(max_u, mesh.vertices[index].uv.x);
            }
        }
        if (max_u - min_u > 0.5f) {
            for (std::uint32_t& index : triangle) {
                if (!is_pole(positions[index]) && mesh.vertices[index].uv.x < 0.5f) {
                    const auto [it, inserted] =
                        seam_copies.try_emplace(index, static_cast<std::uint32_t>(mesh.vertices.size()));
                    if (inserted) {
                        Vertex copy = mesh.vertices[index];
                        copy.uv.x += 1.0f;
                        mesh.vertices.push_back(copy);
                    }
                    index = it->second;
                }
            }
        }
        for (std::size_t corner = 0; corner < triangle.size(); ++corner) {
            const std::uint32_t index = triangle[corner];
            if (index < positions.size() && is_pole(positions[index])) { // seam copies are never poles
                const float u = 0.5f * (mesh.vertices[triangle[(corner + 1) % 3]].uv.x +
                                        mesh.vertices[triangle[(corner + 2) % 3]].uv.x);
                Vertex copy = mesh.vertices[index];
                copy.uv.x = u;
                triangle[corner] = static_cast<std::uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back(copy);
            }
        }
        mesh.indices.insert(mesh.indices.end(), triangle.begin(), triangle.end());
    }
    return mesh;
}

} // namespace kiln::procgen

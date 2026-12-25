// Generated meshes and the mesh pool.

#include "lit_support.hpp"
#include "topics.hpp"

#include "kiln/core/log.hpp"
#include "kiln/procgen/box.hpp"
#include "kiln/procgen/cylinder.hpp"
#include "kiln/procgen/icosphere.hpp"
#include "kiln/procgen/mesh_merge.hpp"
#include "kiln/procgen/rounded_prism.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/test_support.hpp"
#include "kiln/render/upload.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <numbers>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;

// procgen::box() geometry: counts, outward unit normals, counter-clockwise winding seen from outside, extents.
void test_box(Checker& c)
{
    log::info("Self test: procedural box");
    const glm::vec3 half{1.0f, 2.0f, 3.0f};
    const MeshData box = procgen::box(half);
    c.check(box.vertices.size() == 24 && box.indices.size() == 36, "box has 24 vertices and 36 indices");
    bool normals_ok = true;
    bool corners_ok = true;
    for (const Vertex& v : box.vertices) {
        normals_ok = normals_ok && std::abs(glm::length(v.normal) - 1.0f) < 1e-6f &&
                     glm::dot(v.position, v.normal) > 0.0f;
        corners_ok = corners_ok && glm::all(glm::lessThan(glm::abs(glm::abs(v.position) - half), glm::vec3{1e-6f}));
    }
    bool winding_ok = box.indices.size() % 3 == 0;
    for (std::size_t i = 0; winding_ok && i + 2 < box.indices.size(); i += 3) {
        const Vertex& a = box.vertices[box.indices[i]];
        const Vertex& b = box.vertices[box.indices[i + 1]];
        const Vertex& v2 = box.vertices[box.indices[i + 2]];
        // Counter-clockwise seen from outside: the triangle's geometric normal points along the vertex normal.
        winding_ok = glm::dot(glm::cross(b.position - a.position, v2.position - a.position), a.normal) > 0.0f;
    }
    c.check(normals_ok, "box normals are unit length and point outwards");
    c.check(corners_ok, "box corners lie at the half extents");
    c.check(winding_ok, "box triangles wind counter-clockwise seen from outside");
    c.check(pack_rgba8(glm::vec4{1.0f, 0.5f, 0.0f, 1.0f}) == 0xff0080ffu, "pack_rgba8 packs R in the lowest byte");
}

// procgen::icosphere() geometry: triangle counts, unit-radius vertices with normal = position, counter-clockwise
// winding seen from outside, a closed surface (normals sum to zero, volume close to the sphere's), and no triangle
// interpolating u across the seam.
void test_icosphere(Checker& c)
{
    log::info("Self test: procedural icosphere");
    const MeshData base = procgen::icosphere(0);
    c.check(base.indices.size() == 60, "subdivision 0 is the icosahedron (20 triangles)");
    const MeshData capped = procgen::icosphere(procgen::kMaxIcosphereSubdivisions + 5);
    c.check(capped.indices.size() == std::size_t{60} << (2U * procgen::kMaxIcosphereSubdivisions),
            "subdivisions are capped at kMaxIcosphereSubdivisions");

    const MeshData sphere = procgen::icosphere(3);
    c.check(sphere.indices.size() == std::size_t{60} * 64, "subdivision 3 has 20 * 4^3 triangles");
    bool vertices_ok = true;
    for (const Vertex& v : sphere.vertices) {
        vertices_ok = vertices_ok && std::abs(glm::length(v.position) - 1.0f) < 1e-5f &&
                      glm::length(v.normal - v.position) < 1e-6f && v.color == 0xffffffffu;
    }
    c.check(vertices_ok, "vertices lie on the unit sphere with normal = position, white");

    bool winding_ok = sphere.indices.size() % 3 == 0;
    bool seam_ok = true;
    for (std::size_t i = 0; i + 2 < sphere.indices.size(); i += 3) {
        const Vertex& a = sphere.vertices[sphere.indices[i]];
        const Vertex& b = sphere.vertices[sphere.indices[i + 1]];
        const Vertex& v2 = sphere.vertices[sphere.indices[i + 2]];
        winding_ok = winding_ok && glm::dot(glm::cross(b.position - a.position, v2.position - a.position),
                                            a.position + b.position + v2.position) > 0.0f;
        const float min_u = std::min({a.uv.x, b.uv.x, v2.uv.x});
        const float max_u = std::max({a.uv.x, b.uv.x, v2.uv.x});
        seam_ok = seam_ok && max_u - min_u < 0.5f && min_u >= 0.0f && max_u < 1.5f; // seam copies: u + 1
    }
    c.check(winding_ok, "icosphere triangles wind counter-clockwise seen from outside");
    c.check(seam_ok, "no triangle spans more than half the u range (seam and poles handled)");

    // Closed surface: an area-weighted sum of outward normals over a closed mesh is zero, and the enclosed volume
    // approaches 4/3 pi (a subdivided icosahedron is slightly smaller than the sphere).
    glm::vec3 normal_sum{0.0f};
    float volume = 0.0f;
    for (std::size_t i = 0; i + 2 < sphere.indices.size(); i += 3) {
        const glm::vec3 a = sphere.vertices[sphere.indices[i]].position;
        const glm::vec3 b = sphere.vertices[sphere.indices[i + 1]].position;
        const glm::vec3 v2 = sphere.vertices[sphere.indices[i + 2]].position;
        normal_sum += glm::cross(b - a, v2 - a);
        volume += glm::dot(a, glm::cross(b, v2)) / 6.0f;
    }
    const float sphere_volume = 4.0f / 3.0f * std::numbers::pi_v<float>;
    log::info("         {} vertices, volume {:.4f} (sphere {:.4f})", sphere.vertices.size(), volume, sphere_volume);
    c.check(glm::length(normal_sum) < 1e-4f && volume > 0.97f * sphere_volume && volume < sphere_volume,
            "the icosphere is a closed surface enclosing nearly the unit sphere's volume");
}

// A face plane of a sharp (unrounded) convex shape: dot(normal, p) <= offset inside.
struct Plane {
    glm::vec3 normal;
    float offset;
};

// Checks a rounded convex mesh against the sharp shape it rounds (given by its face planes): a closed, consistently
// wound surface (every edge, after welding equal positions, is shared by exactly two triangles in opposite
// directions), unit outward normals, white vertices, every vertex inside the sharp shape and on the sphere of `radius`
// around the shrunken shape (p - radius * normal lies inside it), each face touched, and smooth normals: vertices at
// the same position share their normal, and no triangle's vertex normals differ by more than two bevel steps (a hard
// edge would differ by a quarter turn or more), and no ring triangle interpolating u across the seam.
void check_rounded_mesh(Checker& c, std::string_view name, const MeshData& mesh, std::span<const Plane> planes,
                        float radius, std::uint32_t segments)
{
    constexpr float kTolerance = 1e-5f;
    bool vertices_ok = !mesh.vertices.empty();
    std::vector<float> reach(planes.size(), -std::numeric_limits<float>::infinity());
    for (const Vertex& v : mesh.vertices) {
        vertices_ok = vertices_ok && std::abs(glm::length(v.normal) - 1.0f) < 1e-5f && v.color == 0xffffffffu;
        const glm::vec3 core = v.position - (radius * v.normal);
        for (std::size_t i = 0; i < planes.size(); ++i) {
            const float d = glm::dot(planes[i].normal, v.position);
            reach[i] = std::max(reach[i], d);
            vertices_ok = vertices_ok && d <= planes[i].offset + kTolerance &&
                          glm::dot(planes[i].normal, core) <= planes[i].offset - radius + kTolerance;
        }
    }
    bool touches = true;
    for (std::size_t i = 0; i < planes.size(); ++i) {
        touches = touches && std::abs(reach[i] - planes[i].offset) < kTolerance;
    }
    c.check(vertices_ok, std::format("{}: unit normals, white, inside the sharp shape at `radius` from its core", name));
    c.check(touches, std::format("{}: touches every face of the sharp shape", name));

    // Weld vertices with equal positions (the seam column repeats the first one) before checking edges.
    // A hard edge would show up as split vertices: equal positions with different normals.
    std::vector<std::uint32_t> weld(mesh.vertices.size());
    bool smooth = true;
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        weld[i] = static_cast<std::uint32_t>(i);
        for (std::size_t j = 0; j < i; ++j) {
            if (mesh.vertices[j].position == mesh.vertices[i].position) {
                weld[i] = weld[j];
                smooth = smooth && mesh.vertices[j].normal == mesh.vertices[i].normal;
                break;
            }
        }
    }
    // A quad's diagonal spans one step around the outline and one along the bevel.
    const float max_step = (std::numbers::pi_v<float> / static_cast<float>(segments)) + 1e-3f;
    // u runs around the outline up to the perimeter without wrapping inside a triangle (seam copies at u = perimeter).
    float perimeter = 0.0f;
    for (const Vertex& v : mesh.vertices) {
        perimeter = std::max(perimeter, v.uv.x);
    }
    bool seam_ok = perimeter > 0.0f;
    bool winding_ok = mesh.indices.size() % 3 == 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::array<const Vertex*, 3> t{&mesh.vertices[mesh.indices[i]], &mesh.vertices[mesh.indices[i + 1]],
                                             &mesh.vertices[mesh.indices[i + 2]]};
        const glm::vec3 geometric = glm::cross(t[1]->position - t[0]->position, t[2]->position - t[0]->position);
        winding_ok = winding_ok && glm::dot(geometric, t[0]->normal + t[1]->normal + t[2]->normal) > 0.0f;
        const float min_u = std::min({t[0]->uv.x, t[1]->uv.x, t[2]->uv.x});
        const float max_u = std::max({t[0]->uv.x, t[1]->uv.x, t[2]->uv.x});
        // Cap fans (all three vertices at one v) reuse their ring's u by design: only the rings must not wrap.
        const bool cap = t[0]->uv.y == t[1]->uv.y && t[1]->uv.y == t[2]->uv.y;
        seam_ok = seam_ok && min_u >= 0.0f && (cap || max_u - min_u < 0.5f * perimeter);
        for (std::size_t k = 0; k < 3; ++k) {
            const float cosine = std::clamp(glm::dot(t[k]->normal, t[(k + 1) % 3]->normal), -1.0f, 1.0f);
            smooth = smooth && std::acos(cosine) <= max_step;
            edges.emplace_back(weld[mesh.indices[i + k]], weld[mesh.indices[i + ((k + 1) % 3)]]);
        }
    }
    std::ranges::sort(edges);
    bool closed = std::ranges::adjacent_find(edges) == edges.end(); // each directed edge once
    for (const auto& [a, b] : edges) {
        closed = closed && a != b && std::ranges::binary_search(edges, std::pair{b, a});
    }
    log::info("         {}: {} vertices, {} triangles", name, mesh.vertices.size(), mesh.indices.size() / 3);
    c.check(winding_ok, std::format("{}: triangles wind counter-clockwise seen from outside", name));
    c.check(closed, std::format("{}: closed surface, each edge shared by two triangles in opposite directions", name));
    c.check(seam_ok, std::format("{}: no triangle wraps u around the outline (seam copies at the poles too)", name));
    c.check(smooth, std::format("{}: normals continuous (no hard edges: neighbours within two bevel steps)", name));
}

// procgen::rounded_prism(), bevelled_box() and ramp(): geometry against the sharp shapes they round, including a box
// with no flat sides (depth == 2 * radius), a hexagonal prism and the ramp's orientation.
void test_rounded_prism(Checker& c)
{
    log::info("Self test: procedural rounded prisms (bevelled box, ramp)");
    const auto box_planes = [](const glm::vec3& half) {
        return std::array<Plane, 6>{{{.normal = {1, 0, 0}, .offset = half.x}, {.normal = {-1, 0, 0}, .offset = half.x}, {.normal = {0, 1, 0}, .offset = half.y},
                                     {.normal = {0, -1, 0}, .offset = half.y}, {.normal = {0, 0, 1}, .offset = half.z}, {.normal = {0, 0, -1}, .offset = half.z}}};
    };
    const glm::vec3 half{0.5f, 0.1f, 1.5f};
    check_rounded_mesh(c, "bevelled box", procgen::bevelled_box(half, 0.02f, 3), box_planes(half), 0.02f, 3);
    const glm::vec3 thin{0.3f, 0.2f, 0.05f};
    check_rounded_mesh(c, "box without flat sides", procgen::bevelled_box(thin, 0.05f, 4), box_planes(thin), 0.05f, 4);

    // A regular hexagon (corner arcs of 60°: two steps each with 4 segments per quarter turn), 0.4 deep.
    std::array<glm::vec2, 6> hexagon{};
    std::vector<Plane> hexagon_planes{{.normal = {0, 0, 1}, .offset = 0.2f}, {.normal = {0, 0, -1}, .offset = 0.2f}};
    for (std::size_t i = 0; i < hexagon.size(); ++i) {
        const float a = static_cast<float>(i) * std::numbers::pi_v<float> / 3.0f;
        hexagon[i] = glm::vec2{std::cos(a), std::sin(a)};
        const float mid = a + (std::numbers::pi_v<float> / 6.0f);
        hexagon_planes.push_back(Plane{.normal = {std::cos(mid), std::sin(mid), 0.0f},
                                       .offset = std::cos(std::numbers::pi_v<float> / 6.0f)});
    }
    check_rounded_mesh(c, "hexagonal prism", procgen::rounded_prism(hexagon, 0.4f, 0.1f, 4), hexagon_planes, 0.1f, 4);

    // Cylinders: the sharp cylinder as its caps and the tangent planes at the mesh's angles (its vertices lie on the
    // true circle, so they touch those planes). A peg-like one, and a disc whose rims meet (no straight side).
    const auto cylinder_planes = [](const procgen::CylinderDesc& d) {
        std::vector<Plane> planes{{.normal = {0, 1, 0}, .offset = d.height * 0.5f},
                                  {.normal = {0, -1, 0}, .offset = d.height * 0.5f}};
        for (std::uint32_t i = 0; i < d.segments; ++i) {
            const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(d.segments);
            planes.push_back({.normal = {std::cos(a), 0.0f, std::sin(a)}, .offset = d.radius});
        }
        return planes;
    };
    for (const procgen::CylinderDesc& d :
         {procgen::CylinderDesc{.radius = 0.15f, .height = 0.8f, .rim_radius = 0.02f, .segments = 48, .rim_segments = 4},
          procgen::CylinderDesc{.radius = 0.5f, .height = 0.1f, .rim_radius = 0.05f, .segments = 12, .rim_segments = 3}}) {
        const MeshData mesh = procgen::cylinder(d);
        const std::string name = std::format("cylinder r {} h {}", d.radius, d.height);
        check_rounded_mesh(c, name, mesh, cylinder_planes(d), d.rim_radius, d.rim_segments);
        // The straight side's two rings (at the rims' inner heights): on the circle, normals straight out.
        bool radial = true;
        std::size_t side_vertices = 0;
        for (const Vertex& v : mesh.vertices) {
            if (std::abs(std::abs(v.position.y) - ((d.height * 0.5f) - d.rim_radius)) < 1e-5f) {
                ++side_vertices;
                radial = radial && std::abs(v.normal.y) < 1e-6f &&
                         glm::length(glm::vec2{v.position.x, v.position.z} -
                                     (d.radius * glm::vec2{v.normal.x, v.normal.z})) < 1e-5f;
            }
        }
        // Two rings, or one where the rims meet (no straight side).
        const std::size_t rings = d.height > 2.0f * d.rim_radius ? 2 : 1;
        radial = radial && side_vertices >= rings * std::size_t{d.segments};
        c.check(radial, std::format("{}: side vertices on the circle with radial normals", name));
    }

    // Ramp: 1 wide, 4 long, 0.1 lip rising 1 towards -Z. Its sharp faces: bottom, back (-Z), front lip (+Z), sides,
    // and the slope from (y = -0.45, z = 2) to (y = 0.55, z = -2).
    const procgen::RampDesc ramp_desc{.width = 1.0f, .length = 4.0f, .rise = 1.0f, .low_height = 0.1f, .radius = 0.02f};
    const glm::vec3 slope = glm::normalize(glm::vec3{0.0f, 4.0f, 1.0f});
    const std::array<Plane, 6> ramp_planes{{{.normal = {0, -1, 0}, .offset = 0.55f},
                                            {.normal = {0, 0, -1}, .offset = 2.0f},
                                            {.normal = {0, 0, 1}, .offset = 2.0f},
                                            {.normal = {1, 0, 0}, .offset = 0.5f},
                                            {.normal = {-1, 0, 0}, .offset = 0.5f},
                                            {.normal = slope, .offset = glm::dot(slope, glm::vec3{0.0f, -0.45f, 2.0f})}}};
    check_rounded_mesh(c, "ramp", procgen::ramp(ramp_desc), ramp_planes, ramp_desc.radius, ramp_desc.segments);
}

// procgen::append(): vertices transformed, normals by the inverse transpose (still outward and unit length under a
// non-uniform scale), indices offset past the existing vertices, and counter-clockwise winding kept under a mirroring
// transform.
void test_mesh_merge(Checker& c)
{
    log::info("Self test: merging meshes");
    const glm::vec3 half{1.0f, 2.0f, 3.0f};
    const MeshData box = procgen::box(half);
    const auto check_merge = [&](std::string_view name, const glm::mat4& transform) {
        MeshData merged = procgen::box(half); // already holds one untransformed box
        procgen::append(merged, box, transform);
        const auto n = static_cast<std::uint32_t>(box.vertices.size());
        c.check(merged.vertices.size() == 2 * box.vertices.size() && merged.indices.size() == 2 * box.indices.size(),
                std::format("{}: vertex and index counts add up", name));
        const bool offset_ok = std::ranges::all_of(std::span{merged.indices}.subspan(box.indices.size()),
                                                   [&](std::uint32_t i) { return i >= n && i < 2 * n; });
        c.check(offset_ok, std::format("{}: appended indices point at the appended vertices", name));
        const glm::vec3 centre{transform * glm::vec4{0.0f, 0.0f, 0.0f, 1.0f}};
        bool positions_ok = true;
        bool normals_ok = true;
        for (std::uint32_t i = 0; i < n; ++i) {
            const Vertex& v = merged.vertices[n + i];
            const glm::vec3 expected{transform * glm::vec4{box.vertices[i].position, 1.0f}};
            positions_ok = positions_ok && glm::length(v.position - expected) < 1e-5f && v.uv == box.vertices[i].uv &&
                           v.color == box.vertices[i].color;
            // Outward: a box's faces all point away from its (transformed) centre.
            normals_ok = normals_ok && std::abs(glm::length(v.normal) - 1.0f) < 1e-5f &&
                         glm::dot(v.position - centre, v.normal) > 0.0f;
        }
        // The transformed normal is perpendicular to the transformed face: check against two of the face's edges.
        for (std::size_t t = box.indices.size(); normals_ok && t + 2 < merged.indices.size(); t += 3) {
            const Vertex& a = merged.vertices[merged.indices[t]];
            const Vertex& b = merged.vertices[merged.indices[t + 1]];
            const Vertex& d = merged.vertices[merged.indices[t + 2]];
            normals_ok = std::abs(glm::dot(glm::normalize(b.position - a.position), a.normal)) < 1e-4f &&
                         std::abs(glm::dot(glm::normalize(d.position - a.position), a.normal)) < 1e-4f;
        }
        bool winding_ok = true;
        for (std::size_t t = box.indices.size(); winding_ok && t + 2 < merged.indices.size(); t += 3) {
            const Vertex& a = merged.vertices[merged.indices[t]];
            const Vertex& b = merged.vertices[merged.indices[t + 1]];
            const Vertex& d = merged.vertices[merged.indices[t + 2]];
            winding_ok = glm::dot(glm::cross(b.position - a.position, d.position - a.position), a.normal) > 0.0f;
        }
        c.check(positions_ok, std::format("{}: positions are transformed, UVs and colors kept", name));
        c.check(normals_ok, std::format("{}: normals are unit length, outward and perpendicular to the faces", name));
        c.check(winding_ok, std::format("{}: triangles wind counter-clockwise seen from outside", name));
    };
    const glm::mat4 moved = glm::translate(glm::mat4{1.0f}, glm::vec3{5.0f, -1.0f, 2.0f});
    const glm::mat4 turned = glm::rotate(moved, 0.7f, glm::normalize(glm::vec3{1.0f, 2.0f, 0.5f}));
    check_merge("rotated, translated, non-uniformly scaled", glm::scale(turned, glm::vec3{2.0f, 0.5f, 1.5f}));
    check_merge("mirrored", glm::scale(turned, glm::vec3{-1.0f, 1.0f, 1.0f}));
}

// MeshPool: ranges are appended, invalid or oversized meshes are rejected without being queued, and the pool's
// buffers hold exactly the uploaded data.
void test_mesh_pool(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: mesh pool");
    auto pool = MeshPool::create(gpu, {.max_vertices = 30, .max_indices = 60});
    if (!c.expect(pool, "mesh pool created")) {
        return;
    }
    const MeshData box = procgen::box(glm::vec3{0.5f});
    const MeshData triangle{.vertices = {Vertex{}, Vertex{}, Vertex{}}, .indices = {0, 1, 2}};
    const MeshData broken{.vertices = {Vertex{}, Vertex{}, Vertex{}}, .indices = {0, 1, 3}};

    UploadBatch upload{gpu};
    auto box_range = pool->add(upload, box);
    auto triangle_range = pool->add(upload, triangle);
    if (!c.expect(box_range, "box added") || !c.expect(triangle_range, "triangle added")) {
        return;
    }
    c.check(box_range->first_index == 0 && box_range->vertex_offset == 0 && box_range->index_count == 36,
            "first mesh starts at 0");
    c.check(triangle_range->first_index == 36 && triangle_range->vertex_offset == 24 &&
                triangle_range->index_count == 3,
            "second mesh follows the first");
    c.check(!pool->add(upload, box), "a mesh that doesn't fit is rejected");
    c.check(!pool->add(upload, broken), "a mesh with an out-of-range index is rejected");
    c.check(pool->vertex_count() == 27 && pool->index_count() == 39, "rejected meshes reserve nothing");
    auto uploaded = upload.submit();
    if (!c.expect(uploaded, "meshes uploaded")) {
        return;
    }

    // Read back both buffers' used parts and compare with the source data, concatenated.
    std::vector<std::byte> expected_vertices(std::from_range, std::as_bytes(std::span{box.vertices}));
    std::ranges::copy(std::as_bytes(std::span{triangle.vertices}), std::back_inserter(expected_vertices));
    std::vector<std::byte> expected_indices(std::from_range, std::as_bytes(std::span{box.indices}));
    std::ranges::copy(std::as_bytes(std::span{triangle.indices}), std::back_inserter(expected_indices));
    const auto copy_from = [](const Buffer& src, VkDeviceSize size) {
        return [&src, size](VkCommandBuffer cmd, VkBuffer dst) {
            const VkBufferCopy region{.size = size};
            vkCmdCopyBuffer(cmd, src.handle(), dst, 1, &region);
        };
    };
    const auto vertices = read_back(gpu, c, expected_vertices.size(),
                                    copy_from(pool->vertex_buffer(), expected_vertices.size()));
    const auto indices =
        read_back(gpu, c, expected_indices.size(), copy_from(pool->index_buffer(), expected_indices.size()));
    c.check(vertices == expected_vertices, "vertex buffer holds both meshes' vertices");
    c.check(indices == expected_indices, "index buffer holds both meshes' indices");
}

} // namespace

void meshes_tests(const GpuContext& gpu, Checker& c)
{
    test_box(c);
    test_icosphere(c);
    test_rounded_prism(c);
    test_mesh_merge(c);
    test_mesh_pool(gpu, c);
}

} // namespace kiln::render_tests

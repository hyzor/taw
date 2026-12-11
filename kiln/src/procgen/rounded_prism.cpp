#include "kiln/procgen/rounded_prism.hpp"

#include "kiln/core/assert.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace kiln::procgen {
namespace {

constexpr float kQuarterTurn = std::numbers::pi_v<float> * 0.5f;

[[nodiscard]] float cross2(const glm::vec2& a, const glm::vec2& b) noexcept
{
    return (a.x * b.y) - (a.y * b.x);
}

// One column of the rings: a point on the rounded outline, given by the shrunken profile's vertex it is rounded
// around and its outward direction in the XY plane.
struct Column {
    std::uint32_t corner;
    glm::vec2 normal;
};

// One ring around the prism between the caps: every surface point is a point of the shrunken prism (its outline at
// `z_core`) plus `radius` times the unit normal (cos_phi * column normal, sin_phi).
struct Ring {
    float sin_phi;
    float cos_phi;
    float z_core;
    float v;
};

} // namespace

MeshData rounded_prism(std::span<const glm::vec2> profile, float depth, float radius, std::uint32_t segments)
{
    const auto corners = static_cast<std::uint32_t>(profile.size());
    KILN_ASSERT(corners >= 3, "rounded_prism: the profile needs at least 3 points");
    KILN_ASSERT(radius > 0.0f && depth >= 2.0f * radius, "rounded_prism: radius must be > 0 and <= depth / 2");
    segments = std::clamp(segments, 1u, kMaxBevelSegments);

    // Outward normal of edge i (from point i to point i + 1): the right side of a counter-clockwise outline.
    std::vector<glm::vec2> edge_normals(corners);
    for (std::uint32_t i = 0; i < corners; ++i) {
        const glm::vec2 edge = profile[(i + 1) % corners] - profile[i];
        KILN_ASSERT(glm::length(edge) > 0.0f, "rounded_prism: repeated profile point");
        edge_normals[i] = glm::normalize(glm::vec2{edge.y, -edge.x});
    }
    // Shrink the profile by `radius`: each corner moves inwards along its bisector, so both edges move by `radius`.
    std::vector<glm::vec2> core(corners);
    for (std::uint32_t i = 0; i < corners; ++i) {
        const glm::vec2 before = edge_normals[(i + corners - 1) % corners];
        const glm::vec2 after = edge_normals[i];
        KILN_ASSERT(cross2(before, after) > 0.0f, "rounded_prism: the profile must be strictly convex and CCW");
        core[i] = profile[i] - (radius * (before + after) / (1.0f + glm::dot(before, after)));
    }
    for (std::uint32_t i = 0; i < corners; ++i) {
        KILN_ASSERT(glm::dot(core[(i + 1) % corners] - core[i], profile[(i + 1) % corners] - profile[i]) > 0.0f,
                    "rounded_prism: radius too large for the profile");
    }

    // Columns: around each corner, an arc from the previous edge's normal to the next edge's, with segments in
    // proportion to its angle. The straight faces lie between one corner's last column and the next corner's first.
    // The first column is repeated at the end, so u can run up to the perimeter without wrapping.
    std::vector<Column> columns;
    for (std::uint32_t i = 0; i < corners; ++i) {
        const glm::vec2 before = edge_normals[(i + corners - 1) % corners];
        const glm::vec2 after = edge_normals[i];
        const float start = std::atan2(before.y, before.x);
        const float angle = std::atan2(cross2(before, after), glm::dot(before, after));
        // Rounded up (with a little slack for float noise), so no step turns more than a quarter turn / segments.
        const auto steps = std::max(
            1u, static_cast<std::uint32_t>(std::ceil((static_cast<float>(segments) * angle / kQuarterTurn) - 1e-4f)));
        for (std::uint32_t s = 0; s <= steps; ++s) {
            const float a = start + (angle * static_cast<float>(s) / static_cast<float>(steps));
            columns.push_back(Column{.corner = i, .normal = {std::cos(a), std::sin(a)}});
        }
    }
    columns.push_back(columns.front());
    const auto column_count = static_cast<std::uint32_t>(columns.size());

    // u: distance around the widest ring (phi = 0).
    std::vector<float> u(column_count, 0.0f);
    for (std::uint32_t j = 1; j < column_count; ++j) {
        const glm::vec2 a = core[columns[j - 1].corner] + (radius * columns[j - 1].normal);
        const glm::vec2 b = core[columns[j].corner] + (radius * columns[j].normal);
        u[j] = u[j - 1] + glm::length(b - a);
    }

    // Rings from the -Z cap to the +Z cap (the poles themselves are the caps' outlines, added separately). Between
    // the two phi = 0 rings lie the flat sides; they coincide when depth == 2 * radius, so the second is dropped.
    const float half_core = (depth * 0.5f) - radius;
    const float arc_step = kQuarterTurn / static_cast<float>(segments);
    const float bevel_length = radius * kQuarterTurn;
    std::vector<Ring> rings;
    for (std::uint32_t q = 1; q <= segments; ++q) {
        const float phi = -kQuarterTurn + (arc_step * static_cast<float>(q));
        rings.push_back(Ring{.sin_phi = std::sin(phi), .cos_phi = std::cos(phi), .z_core = -half_core,
                             .v = radius * arc_step * static_cast<float>(q)});
    }
    const bool has_sides = half_core > 1e-7f;
    for (std::uint32_t q = has_sides ? 0 : 1; q < segments; ++q) {
        const float phi = arc_step * static_cast<float>(q);
        rings.push_back(Ring{.sin_phi = std::sin(phi), .cos_phi = std::cos(phi), .z_core = half_core,
                             .v = bevel_length + (2.0f * half_core) + (radius * phi)});
    }
    const float v_total = (2.0f * bevel_length) + (2.0f * half_core);

    MeshData mesh;
    mesh.vertices.reserve((std::size_t{2} * (corners + 1)) + (rings.size() * column_count));
    mesh.indices.reserve(((rings.size() + 1) * column_count * 6) + (std::size_t{6} * corners));

    // Pole outlines: the shrunken profile at the caps, one vertex per corner, uv of the corner's first column, plus a
    // copy of corner 0 at u = perimeter for the closing column (as in the rings), so no triangle wraps u. The cap fans
    // use only the per-corner vertices.
    const auto add_pole = [&](float z, float normal_z, float v) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::uint32_t i = 0; i < corners; ++i) {
            const auto column = static_cast<std::size_t>(
                std::ranges::find(columns, i, &Column::corner) - columns.begin());
            mesh.vertices.push_back(Vertex{.position = {core[i], z}, .normal = {0.0f, 0.0f, normal_z},
                                           .uv = {u[column], v}});
        }
        mesh.vertices.push_back(mesh.vertices[first]);
        mesh.vertices.back().uv.x = u.back();
        std::vector<std::uint32_t> row(column_count);
        for (std::uint32_t j = 0; j < column_count; ++j) {
            row[j] = j + 1 < column_count ? first + columns[j].corner : first + corners; // last: the seam copy
        }
        return row;
    };
    const std::vector<std::uint32_t> bottom = add_pole(-depth * 0.5f, -1.0f, 0.0f);
    std::vector<std::vector<std::uint32_t>> rows{bottom};
    for (const Ring& ring : rings) {
        std::vector<std::uint32_t>& row = rows.emplace_back(column_count);
        for (std::uint32_t j = 0; j < column_count; ++j) {
            const glm::vec3 normal{ring.cos_phi * columns[j].normal, ring.sin_phi};
            row[j] = static_cast<std::uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back(Vertex{.position = glm::vec3{core[columns[j].corner], ring.z_core} + (radius * normal),
                                           .normal = normal,
                                           .uv = {u[j], ring.v}});
        }
    }
    const std::vector<std::uint32_t> top = add_pole(depth * 0.5f, 1.0f, v_total);
    rows.push_back(top);

    // Quads between consecutive rows; at the poles, the columns of one corner collapse into one vertex, so their
    // quads degenerate into triangles (zero-area triangles are dropped).
    const auto add_triangle = [&mesh](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        if (a != b && b != c && a != c) {
            mesh.indices.insert(mesh.indices.end(), {a, b, c});
        }
    };
    for (std::size_t r = 0; r + 1 < rows.size(); ++r) {
        const std::vector<std::uint32_t>& lower = rows[r];
        const std::vector<std::uint32_t>& upper = rows[r + 1];
        for (std::uint32_t j = 0; j + 1 < column_count; ++j) {
            add_triangle(lower[j], lower[j + 1], upper[j + 1]);
            add_triangle(lower[j], upper[j + 1], upper[j]);
        }
    }
    // Caps: fans over the pole outlines (convex), counter-clockwise seen from outside.
    const std::uint32_t bottom_first = bottom.front();
    const std::uint32_t top_first = top.front();
    for (std::uint32_t i = 1; i + 1 < corners; ++i) {
        add_triangle(bottom_first, bottom_first + i + 1, bottom_first + i);
        add_triangle(top_first, top_first + i, top_first + i + 1);
    }
    return mesh;
}

MeshData bevelled_box(const glm::vec3& half_extents, float radius, std::uint32_t segments)
{
    const std::array<glm::vec2, 4> profile{{{-half_extents.x, -half_extents.y},
                                            {half_extents.x, -half_extents.y},
                                            {half_extents.x, half_extents.y},
                                            {-half_extents.x, half_extents.y}}};
    return rounded_prism(profile, 2.0f * half_extents.z, radius, segments);
}

MeshData ramp(const RampDesc& desc)
{
    // Built along the prism's X (length) and Y (height), extruded along Z (width), then turned a quarter turn about
    // Y, (x, y, z) -> (z, y, -x), so the prism's +X (high end) becomes -Z (forward). A rotation keeps the winding.
    const float half_length = desc.length * 0.5f;
    const float half_height = (desc.low_height + desc.rise) * 0.5f;
    KILN_ASSERT(desc.low_height >= 2.0f * desc.radius, "ramp: low_height must be at least 2 * radius");
    const std::array<glm::vec2, 4> profile{{{-half_length, -half_height},
                                            {half_length, -half_height},
                                            {half_length, half_height},
                                            {-half_length, -half_height + desc.low_height}}};
    MeshData mesh = rounded_prism(profile, desc.width, desc.radius, desc.segments);
    for (Vertex& v : mesh.vertices) {
        v.position = {v.position.z, v.position.y, -v.position.x};
        v.normal = {v.normal.z, v.normal.y, -v.normal.x};
    }
    return mesh;
}

std::array<glm::vec3, 8> ramp_corners(const RampDesc& desc)
{
    // ramp()'s profile turned the same way: the low end at +Z, the high end at -Z.
    const float x = desc.width * 0.5f;
    const float half_length = desc.length * 0.5f;
    const float half_height = (desc.low_height + desc.rise) * 0.5f;
    const float low_top = -half_height + desc.low_height;
    return {{{-x, -half_height, half_length},
             {x, -half_height, half_length},
             {-x, -half_height, -half_length},
             {x, -half_height, -half_length},
             {-x, low_top, half_length},
             {x, low_top, half_length},
             {-x, half_height, -half_length},
             {x, half_height, -half_length}}};
}

} // namespace kiln::procgen
